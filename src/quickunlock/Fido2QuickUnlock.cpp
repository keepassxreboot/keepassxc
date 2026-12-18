/*
 *  Copyright (C) 2026 KeePassXC Team <team@keepassxc.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 2 or (at your option)
 *  version 3 of the License.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "Fido2QuickUnlock.h"

#include "config-keepassx.h"
#include "core/AsyncTask.h"
#include "core/Config.h"
#include "crypto/Random.h"
#include "crypto/SymmetricCipher.h"
#include "gui/Fido2KeyDialog.h"

#include <QApplication>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <botan/mem_ops.h>
#include <cstring>
#include <mutex>

#ifdef KPXC_FEATURE_FIDO2
#include <fido.h>
#endif

namespace
{
    const QString s_rpId = QStringLiteral("org.keepassxc.quickunlock");
    const QString s_rpName = QStringLiteral("KeePassXC");
    const QString s_userName = QStringLiteral("keepassxc-quickunlock");

    constexpr int FIDO2_USER_ID_SIZE = 16;
    constexpr int FIDO2_SALT_SIZE = 32;
    constexpr int FIDO2_HMAC_SECRET_SIZE = 32;
    constexpr int FIDO2_MAX_PIN_ATTEMPTS = 3;

    void scrubQByteArray(QByteArray& data)
    {
        if (!data.isEmpty()) {
            Botan::secure_scrub_memory(data.data(), static_cast<size_t>(data.size()));
            data.clear();
        }
    }

    void scrubQString(QString& str)
    {
        if (!str.isEmpty()) {
            Botan::secure_scrub_memory(str.data(), static_cast<size_t>(str.size()) * sizeof(QChar));
            str.clear();
        }
    }

    QString securityKeyPrompt(const QString& touchMessage)
    {
#ifdef Q_OS_WIN
        return Fido2QuickUnlock::tr("If Windows asks you to choose a passkey, select Security key first.")
               + QLatin1Char('\n') + touchMessage;
#else
        return touchMessage;
#endif
    }

#ifdef KPXC_FEATURE_FIDO2
    constexpr int FIDO2_CHALLENGE_SIZE = 32;
    constexpr size_t MAX_FIDO_DEVICES = 16;
    constexpr int FIDO2_DEVICE_TIMEOUT_MS = 30000;

    std::once_flag s_fidoInitFlag;

    void ensureFidoInitialized()
    {
        std::call_once(s_fidoInitFlag, [] { fido_init(0); });
    }

    QByteArray makeClientData(const QString& type, const QString& rpId)
    {
        const auto challenge = Random::instance()->randomArray(FIDO2_CHALLENGE_SIZE);
        const QJsonObject clientData{
            {QStringLiteral("type"), type},
            {QStringLiteral("challenge"),
             QString::fromLatin1(challenge.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals))},
            {QStringLiteral("origin"), QStringLiteral("https://") + rpId},
        };
        // Windows WebAuthn needs the JSON itself. libfido2 hashes it for direct CTAP devices.
        return QJsonDocument(clientData).toJson(QJsonDocument::Compact);
    }

    struct FidoDevInfoDeleter
    {
        size_t capacity = 0;

        void operator()(fido_dev_info_t* ptr) const
        {
            if (ptr) {
                fido_dev_info_free(&ptr, capacity);
            }
        }
    };

    struct FidoDevDeleter
    {
        void operator()(fido_dev_t* dev) const
        {
            if (dev) {
                fido_dev_close(dev);
                fido_dev_free(&dev);
            }
        }
    };

    struct FidoCborInfoDeleter
    {
        void operator()(fido_cbor_info_t* info) const
        {
            if (info) {
                fido_cbor_info_free(&info);
            }
        }
    };

    struct FidoCredDeleter
    {
        void operator()(fido_cred_t* cred) const
        {
            if (cred) {
                fido_cred_free(&cred);
            }
        }
    };

    struct FidoAssertDeleter
    {
        void operator()(fido_assert_t* assertion) const
        {
            if (assertion) {
                fido_assert_free(&assertion);
            }
        }
    };

    using FidoDevInfoPtr = std::unique_ptr<fido_dev_info_t, FidoDevInfoDeleter>;
    using FidoDevPtr = std::unique_ptr<fido_dev_t, FidoDevDeleter>;
    using FidoCborInfoPtr = std::unique_ptr<fido_cbor_info_t, FidoCborInfoDeleter>;
    using FidoCredPtr = std::unique_ptr<fido_cred_t, FidoCredDeleter>;
    using FidoAssertPtr = std::unique_ptr<fido_assert_t, FidoAssertDeleter>;

    bool isPinError(int rc)
    {
        return rc == FIDO_ERR_PIN_REQUIRED || rc == FIDO_ERR_PIN_INVALID || rc == FIDO_ERR_PIN_AUTH_INVALID;
    }

    bool deviceSupportsHmacSecret(fido_dev_t* dev, FidoCborInfoPtr& outInfo)
    {
        if (!dev || !fido_dev_is_fido2(dev)) {
            return false;
        }

        FidoCborInfoPtr info(fido_cbor_info_new());
        if (!info || fido_dev_get_cbor_info(dev, info.get()) != FIDO_OK) {
            return false;
        }

        const size_t extCount = fido_cbor_info_extensions_len(info.get());
        char* const* extensions = fido_cbor_info_extensions_ptr(info.get());
        if (!extensions) {
            return false;
        }

        for (size_t i = 0; i < extCount; ++i) {
            if (extensions[i] && std::strcmp(extensions[i], "hmac-secret") == 0) {
                outInfo = std::move(info);
                return true;
            }
        }

        return false;
    }

    int selectCoseAlgorithm(const fido_cbor_info_t* info)
    {
        if (!info) {
            return COSE_ES256;
        }

        const size_t algCount = fido_cbor_info_algorithm_count(info);
        bool hasEddsa = false;
        int firstSupported = COSE_UNSPEC;

        for (size_t i = 0; i < algCount; ++i) {
            const int alg = fido_cbor_info_algorithm_cose(info, i);
            if (alg == COSE_ES256) {
                return COSE_ES256;
            }
            if (alg == COSE_EDDSA) {
                hasEddsa = true;
            }
            if (firstSupported == COSE_UNSPEC && alg != COSE_UNSPEC) {
                firstSupported = alg;
            }
        }

        if (hasEddsa) {
            return COSE_EDDSA;
        }
        return firstSupported != COSE_UNSPEC ? firstSupported : COSE_ES256;
    }

    QStringList enumerateSupportedDevicePaths()
    {
        ensureFidoInitialized();

        QStringList paths;
        FidoDevInfoPtr devList(fido_dev_info_new(MAX_FIDO_DEVICES), FidoDevInfoDeleter{MAX_FIDO_DEVICES});
        if (!devList) {
            return paths;
        }

        size_t foundCount = 0;
        if (fido_dev_info_manifest(devList.get(), MAX_FIDO_DEVICES, &foundCount) != FIDO_OK || foundCount == 0) {
            return paths;
        }

        for (size_t i = 0; i < foundCount; ++i) {
            const fido_dev_info_t* di = fido_dev_info_ptr(devList.get(), i);
            const char* rawPath = di ? fido_dev_info_path(di) : nullptr;
            if (!rawPath || rawPath[0] == '\0') {
                continue;
            }

            FidoDevPtr dev(fido_dev_new());
            if (!dev || fido_dev_open(dev.get(), rawPath) != FIDO_OK) {
                continue;
            }

            FidoCborInfoPtr cborInfo;
            if (deviceSupportsHmacSecret(dev.get(), cborInfo)) {
                paths.append(QString::fromUtf8(rawPath));
            }
        }

        return paths;
    }

    class LibFido2Backend final : public Fido2Backend
    {
    public:
        LibFido2Backend()
        {
            ensureFidoInitialized();
        }

        bool hasSupportedDevice() const override
        {
            return !enumerateSupportedDevicePaths().isEmpty();
        }

        bool queryDeviceInfo(Fido2DeviceInfo& info, QString& error) const override
        {
            info = {};
            error.clear();
            ensureFidoInitialized();

            FidoDevInfoPtr devList(fido_dev_info_new(MAX_FIDO_DEVICES), FidoDevInfoDeleter{MAX_FIDO_DEVICES});
            if (!devList) {
                error = QObject::tr("Failed to enumerate FIDO2 devices.");
                return false;
            }

            size_t foundCount = 0;
            if (fido_dev_info_manifest(devList.get(), MAX_FIDO_DEVICES, &foundCount) != FIDO_OK || foundCount == 0) {
                return true;
            }

            for (size_t i = 0; i < foundCount; ++i) {
                const fido_dev_info_t* di = fido_dev_info_ptr(devList.get(), i);
                const char* rawPath = di ? fido_dev_info_path(di) : nullptr;
                if (!rawPath || rawPath[0] == '\0') {
                    continue;
                }

                FidoDevPtr dev(fido_dev_new());
                if (!dev || fido_dev_open(dev.get(), rawPath) != FIDO_OK) {
                    continue;
                }

                FidoCborInfoPtr cborInfo;
                if (!deviceSupportsHmacSecret(dev.get(), cborInfo)) {
                    continue;
                }

                info.connected = true;
                info.supportsHmacSecret = true;
                info.isWinHello = fido_dev_is_winhello(dev.get());
                info.supportsPin = fido_dev_supports_pin(dev.get());
                info.hasPin = !info.isWinHello && fido_dev_has_pin(dev.get());
                info.hasUv = fido_dev_has_uv(dev.get());

                if (const char* mfg = fido_dev_info_manufacturer_string(di)) {
                    info.manufacturer = QString::fromUtf8(mfg).trimmed();
                }
                if (const char* prod = fido_dev_info_product_string(di)) {
                    info.product = QString::fromUtf8(prod).trimmed();
                }

                if (cborInfo) {
                    const uint64_t minLen = fido_cbor_info_minpinlen(cborInfo.get());
                    if (minLen >= 4 && minLen <= 63) {
                        info.minPinLength = static_cast<int>(minLen);
                    }
                }

                if (info.hasPin) {
                    int retries = -1;
                    if (fido_dev_get_retry_count(dev.get(), &retries) == FIDO_OK) {
                        info.pinRetries = retries;
                    }
                }

                return true;
            }

            return true;
        }

        bool setPin(const QString& currentPin, const QString& newPin, QString& error) override
        {
            error.clear();

            const QStringList paths = enumerateSupportedDevicePaths();
            if (paths.isEmpty()) {
                error = QObject::tr("No FIDO2 security key with hmac-secret support was detected.");
                return false;
            }

            const QByteArray pathUtf8 = paths.first().toUtf8();
            FidoDevPtr dev(fido_dev_new());
            if (!dev) {
                error = QObject::tr("Failed to allocate FIDO2 device handle.");
                return false;
            }

            int rc = fido_dev_open(dev.get(), pathUtf8.constData());
            if (rc != FIDO_OK) {
                error = QObject::tr("Failed to open FIDO2 security key: %1").arg(QString::fromUtf8(fido_strerr(rc)));
                return false;
            }

            fido_dev_set_timeout(dev.get(), FIDO2_DEVICE_TIMEOUT_MS);

            if (fido_dev_is_winhello(dev.get())) {
                error = QObject::tr("On Windows, manage your security key PIN in Windows Settings.");
                return false;
            }

            if (!fido_dev_supports_pin(dev.get())) {
                error = QObject::tr("Connected FIDO2 security key does not support a client PIN.");
                return false;
            }

            QByteArray currentPinUtf8 = currentPin.toUtf8();
            QByteArray newPinUtf8 = newPin.toUtf8();
            rc = fido_dev_set_pin(
                dev.get(), newPinUtf8.constData(), currentPinUtf8.isEmpty() ? nullptr : currentPinUtf8.constData());
            scrubQByteArray(currentPinUtf8);
            scrubQByteArray(newPinUtf8);

            if (rc != FIDO_OK) {
                error = QObject::tr("Failed to update FIDO2 PIN: %1").arg(QString::fromUtf8(fido_strerr(rc)));
                return false;
            }

            return true;
        }

        bool createCredential(const QString& rpId,
                              const QString& rpName,
                              const QByteArray& userId,
                              const QString& userName,
                              const QString& pin,
                              QByteArray& credentialId,
                              bool& pinRequired,
                              QString& error) override
        {
            credentialId.clear();
            pinRequired = false;
            error.clear();

            const QStringList paths = enumerateSupportedDevicePaths();
            if (paths.isEmpty()) {
                error = QObject::tr("No FIDO2 security key with hmac-secret support was detected.");
                return false;
            }

            const QByteArray pathUtf8 = paths.first().toUtf8();
            FidoDevPtr dev(fido_dev_new());
            if (!dev) {
                error = QObject::tr("Failed to allocate FIDO2 device handle.");
                return false;
            }

            int rc = fido_dev_open(dev.get(), pathUtf8.constData());
            if (rc != FIDO_OK) {
                error = QObject::tr("Failed to open FIDO2 security key: %1").arg(QString::fromUtf8(fido_strerr(rc)));
                return false;
            }

            fido_dev_set_timeout(dev.get(), FIDO2_DEVICE_TIMEOUT_MS);

            const bool isWinHello = fido_dev_is_winhello(dev.get());

            FidoCborInfoPtr cborInfo;
            if (!deviceSupportsHmacSecret(dev.get(), cborInfo)) {
                error = QObject::tr("Connected FIDO2 security key does not support the hmac-secret extension.");
                return false;
            }

            if (!isWinHello && pin.isEmpty() && fido_dev_has_pin(dev.get()) && !fido_dev_has_uv(dev.get())) {
                pinRequired = true;
                error = QObject::tr("FIDO2 PIN is required.");
                return false;
            }

            FidoCredPtr cred(fido_cred_new());
            if (!cred) {
                error = QObject::tr("Failed to allocate FIDO2 credential request.");
                return false;
            }

            const auto clientData = makeClientData(QStringLiteral("webauthn.create"), rpId);
            const QByteArray rpIdUtf8 = rpId.toUtf8();
            const QByteArray rpNameUtf8 = rpName.toUtf8();
            const QByteArray userNameUtf8 = userName.toUtf8();

            const int coseAlg = selectCoseAlgorithm(cborInfo.get());
            rc = fido_cred_set_type(cred.get(), coseAlg);
            if (rc == FIDO_OK) {
                rc = fido_cred_set_clientdata(cred.get(),
                                              reinterpret_cast<const unsigned char*>(clientData.constData()),
                                              static_cast<size_t>(clientData.size()));
            }
            if (rc == FIDO_OK) {
                rc = fido_cred_set_rp(cred.get(), rpIdUtf8.constData(), rpNameUtf8.constData());
            }
            if (rc == FIDO_OK) {
                rc = fido_cred_set_user(cred.get(),
                                        reinterpret_cast<const unsigned char*>(userId.constData()),
                                        static_cast<size_t>(userId.size()),
                                        userNameUtf8.constData(),
                                        userNameUtf8.constData(),
                                        nullptr);
            }
            if (rc == FIDO_OK) {
                rc = fido_cred_set_extensions(cred.get(), FIDO_EXT_HMAC_SECRET);
            }
            if (rc == FIDO_OK) {
                // Windows webauthn.dll ignores hmac-secret unless a discoverable credential is requested.
                rc = fido_cred_set_rk(cred.get(), isWinHello ? FIDO_OPT_TRUE : FIDO_OPT_FALSE);
            }
            if (rc == FIDO_OK) {
                rc = fido_cred_set_uv(cred.get(), (!isWinHello && !pin.isEmpty()) ? FIDO_OPT_TRUE : FIDO_OPT_OMIT);
            }
            if (rc != FIDO_OK) {
                error = QObject::tr("Failed to prepare FIDO2 credential request: %1")
                            .arg(QString::fromUtf8(fido_strerr(rc)));
                return false;
            }

            QByteArray pinUtf8 = isWinHello ? QByteArray() : pin.toUtf8();
            rc = fido_dev_make_cred(dev.get(), cred.get(), pinUtf8.isEmpty() ? nullptr : pinUtf8.constData());
            scrubQByteArray(pinUtf8);

            if (rc != FIDO_OK) {
                if (!isWinHello && isPinError(rc)) {
                    pinRequired = true;
                }
                error = QObject::tr("Failed to enroll FIDO2 security key: %1").arg(QString::fromUtf8(fido_strerr(rc)));
                return false;
            }

            const unsigned char* idPtr = fido_cred_id_ptr(cred.get());
            const size_t idLen = fido_cred_id_len(cred.get());
            if (!idPtr || idLen == 0) {
                error = QObject::tr("FIDO2 security key returned an empty credential ID.");
                return false;
            }

            credentialId = QByteArray(reinterpret_cast<const char*>(idPtr), static_cast<int>(idLen));
            return true;
        }

        bool evaluateHmacSecret(const QString& rpId,
                                const QByteArray& credentialId,
                                const QByteArray& salt,
                                const QString& pin,
                                QByteArray& secret,
                                bool& pinRequired,
                                bool& noCredentials,
                                QString& error) override
        {
            secret.clear();
            pinRequired = false;
            noCredentials = false;
            error.clear();

            if (credentialId.isEmpty() || salt.size() != FIDO2_SALT_SIZE) {
                error = QObject::tr("Invalid FIDO2 hmac-secret parameters.");
                return false;
            }

            const QStringList paths = enumerateSupportedDevicePaths();
            if (paths.isEmpty()) {
                error = QObject::tr("No FIDO2 security key with hmac-secret support was detected.");
                return false;
            }

            const QByteArray rpIdUtf8 = rpId.toUtf8();
            bool sawNoCredentials = false;
            QString lastError;

            for (const QString& devicePath : paths) {
                const QByteArray pathUtf8 = devicePath.toUtf8();
                FidoDevPtr dev(fido_dev_new());
                if (!dev || fido_dev_open(dev.get(), pathUtf8.constData()) != FIDO_OK) {
                    continue;
                }

                fido_dev_set_timeout(dev.get(), FIDO2_DEVICE_TIMEOUT_MS);
                const bool isWinHello = fido_dev_is_winhello(dev.get());

                if (!isWinHello && pin.isEmpty() && fido_dev_has_pin(dev.get()) && !fido_dev_has_uv(dev.get())) {
                    pinRequired = true;
                    error = QObject::tr("FIDO2 PIN is required.");
                    return false;
                }

                FidoAssertPtr assertion(fido_assert_new());
                if (!assertion) {
                    error = QObject::tr("Failed to allocate FIDO2 assertion request.");
                    return false;
                }

                const auto clientData = makeClientData(QStringLiteral("webauthn.get"), rpId);
                int rc = fido_assert_set_clientdata(assertion.get(),
                                                    reinterpret_cast<const unsigned char*>(clientData.constData()),
                                                    static_cast<size_t>(clientData.size()));
                if (rc == FIDO_OK) {
                    rc = fido_assert_set_rp(assertion.get(), rpIdUtf8.constData());
                }
                if (rc == FIDO_OK) {
                    rc = fido_assert_allow_cred(assertion.get(),
                                                reinterpret_cast<const unsigned char*>(credentialId.constData()),
                                                static_cast<size_t>(credentialId.size()));
                }
                if (rc == FIDO_OK) {
                    rc = fido_assert_set_extensions(assertion.get(), FIDO_EXT_HMAC_SECRET);
                }
                if (rc == FIDO_OK) {
                    rc = fido_assert_set_hmac_salt(assertion.get(),
                                                   reinterpret_cast<const unsigned char*>(salt.constData()),
                                                   static_cast<size_t>(salt.size()));
                }
                if (rc == FIDO_OK) {
                    rc = fido_assert_set_up(assertion.get(), FIDO_OPT_TRUE);
                }
                if (rc == FIDO_OK) {
                    rc = fido_assert_set_uv(assertion.get(),
                                            (!isWinHello && !pin.isEmpty()) ? FIDO_OPT_TRUE : FIDO_OPT_OMIT);
                }
                if (rc != FIDO_OK) {
                    lastError =
                        QObject::tr("Failed to prepare FIDO2 assertion: %1").arg(QString::fromUtf8(fido_strerr(rc)));
                    continue;
                }

                QByteArray pinUtf8 = isWinHello ? QByteArray() : pin.toUtf8();
                rc = fido_dev_get_assert(dev.get(), assertion.get(), pinUtf8.isEmpty() ? nullptr : pinUtf8.constData());
                scrubQByteArray(pinUtf8);

                if (rc == FIDO_OK) {
                    if (fido_assert_count(assertion.get()) == 0) {
                        error = QObject::tr("FIDO2 security key returned no assertion.");
                        return false;
                    }
                    const unsigned char* secretPtr = fido_assert_hmac_secret_ptr(assertion.get(), 0);
                    const size_t secretLen = fido_assert_hmac_secret_len(assertion.get(), 0);
                    if (!secretPtr || secretLen < FIDO2_HMAC_SECRET_SIZE) {
                        error = QObject::tr("FIDO2 security key did not return a valid hmac-secret output.");
                        return false;
                    }
                    secret = QByteArray(reinterpret_cast<const char*>(secretPtr), FIDO2_HMAC_SECRET_SIZE);
                    return true;
                }

                if (rc == FIDO_ERR_NO_CREDENTIALS) {
                    sawNoCredentials = true;
                    lastError = QObject::tr("The connected FIDO2 security key does not match the enrolled credential.");
                    continue;
                }

                if (!isWinHello && isPinError(rc)) {
                    pinRequired = true;
                    error = QObject::tr("FIDO2 PIN is required: %1").arg(QString::fromUtf8(fido_strerr(rc)));
                    return false;
                }

                lastError = QObject::tr("FIDO2 authentication failed: %1").arg(QString::fromUtf8(fido_strerr(rc)));
            }

            noCredentials = sawNoCredentials;
            error = lastError.isEmpty() ? QObject::tr("Failed to authenticate with FIDO2 security key.") : lastError;
            return false;
        }
    };
#endif

} // namespace

Fido2QuickUnlock::Fido2QuickUnlock(QObject* parent)
    : QuickUnlockInterface(parent)
    , m_persistCredentialId(true)
{
#ifdef KPXC_FEATURE_FIDO2
    m_backend = std::make_unique<LibFido2Backend>();
#endif
    const QString cachedBase64 = config()->get(Config::Security_QuickUnlockFido2CredentialId).toString();
    if (!cachedBase64.isEmpty()) {
        m_credentialId = QByteArray::fromBase64(cachedBase64.toLatin1());
    }
}

Fido2QuickUnlock::Fido2QuickUnlock(std::unique_ptr<Fido2Backend> backend, bool persistCredentialId, QObject* parent)
    : QuickUnlockInterface(parent)
    , m_backend(std::move(backend))
    , m_persistCredentialId(persistCredentialId)
{
}

Fido2QuickUnlock::~Fido2QuickUnlock()
{
    reset();
}

bool Fido2QuickUnlock::isAvailable() const
{
    return m_backend != nullptr;
}

QString Fido2QuickUnlock::errorString() const
{
    return m_error;
}

void Fido2QuickUnlock::setPinCallback(PinCallback callback)
{
    m_pinCallback = std::move(callback);
}

QByteArray Fido2QuickUnlock::cachedCredentialId() const
{
    return m_credentialId;
}

bool Fido2QuickUnlock::queryDeviceInfo(Fido2DeviceInfo& info)
{
    m_error.clear();
    info = {};

    if (!m_backend) {
        m_error = tr("FIDO2 Quick Unlock is not available.");
        return false;
    }

    QString backendError;
    const bool ok = AsyncTask::runAndWaitForFuture([&] { return m_backend->queryDeviceInfo(info, backendError); });
    if (!ok) {
        m_error = backendError;
    }
    return ok;
}

bool Fido2QuickUnlock::setDevicePin(const QString& currentPin, const QString& newPin)
{
    m_error.clear();

    if (!m_backend) {
        m_error = tr("FIDO2 Quick Unlock is not available.");
        return false;
    }

    if (newPin.size() < 4) {
        m_error = tr("The FIDO2 PIN must be at least 4 characters long.");
        return false;
    }

    QString backendError;
    const bool ok = AsyncTask::runAndWaitForFuture([&] { return m_backend->setPin(currentPin, newPin, backendError); });
    if (!ok) {
        m_error = backendError;
    }
    return ok;
}

void Fido2QuickUnlock::clearEnrollment()
{
    m_credentialId.clear();
    if (m_persistCredentialId) {
        config()->remove(Config::Security_QuickUnlockFido2CredentialId);
    }
    reset();
}

bool Fido2QuickUnlock::requestPin(const QString& prompt, bool isRetry, QString& pin)
{
    pin.clear();
    if (m_pinCallback) {
        return m_pinCallback(prompt, pin);
    }

    if (qobject_cast<QApplication*>(QCoreApplication::instance()) != nullptr) {
        Fido2PinDialog dialog(this, prompt, isRetry, QApplication::activeWindow());
        if (dialog.exec() == QDialog::Accepted) {
            pin = dialog.pin();
            return !pin.isEmpty();
        }
    }

    return false;
}

void Fido2QuickUnlock::saveCachedCredentialId(const QByteArray& credentialId)
{
    m_credentialId = credentialId;
    if (m_persistCredentialId) {
        config()->set(Config::Security_QuickUnlockFido2CredentialId, QString::fromLatin1(credentialId.toBase64()));
    }
}

bool Fido2QuickUnlock::createCredentialWithRetry(QByteArray& credentialId, QString& verifiedPin)
{
    const QByteArray userId = Random::instance()->randomArray(FIDO2_USER_ID_SIZE);
    QString pin;
    scrubQString(verifiedPin);

    for (int attempt = 0; attempt < FIDO2_MAX_PIN_ATTEMPTS; ++attempt) {
        bool pinRequired = false;
        QString backendError;

        emit userInteractionRequest(
            securityKeyPrompt(tr("Step 1 of 2: Touch your FIDO2 security key to enroll Quick Unlock…")));
        const bool ok = AsyncTask::runAndWaitForFuture([&] {
            return m_backend->createCredential(
                s_rpId, s_rpName, userId, s_userName, pin, credentialId, pinRequired, backendError);
        });
        emit userInteractionCompleted();

        if (ok) {
            verifiedPin = pin;
            scrubQString(pin);
            return true;
        }

        scrubQString(pin);

        if (!pinRequired) {
            m_error = backendError;
            return false;
        }

        const bool isRetry = attempt > 0;
        const QString prompt = !isRetry ? tr("Enter the existing FIDO2 PIN for your security key:")
                                        : tr("Incorrect PIN. Enter the existing FIDO2 PIN for your security key:");
        if (!requestPin(prompt, isRetry, pin)) {
            m_error = tr("FIDO2 PIN entry was canceled.");
            return false;
        }
    }

    scrubQString(pin);
    m_error = tr("Too many invalid FIDO2 PIN attempts.");
    return false;
}

bool Fido2QuickUnlock::evaluateSecretWithRetry(const QByteArray& credentialId,
                                               const QByteArray& salt,
                                               QByteArray& secret,
                                               bool& noCredentials,
                                               const QString& interactionMessage,
                                               const QString& initialPin)
{
    QString pin = initialPin;
    noCredentials = false;

    for (int attempt = 0; attempt < FIDO2_MAX_PIN_ATTEMPTS; ++attempt) {
        bool pinRequired = false;
        QString backendError;

        emit userInteractionRequest(interactionMessage);
        const bool ok = AsyncTask::runAndWaitForFuture([&] {
            return m_backend->evaluateHmacSecret(
                s_rpId, credentialId, salt, pin, secret, pinRequired, noCredentials, backendError);
        });
        emit userInteractionCompleted();

        const bool hadPin = !pin.isEmpty();
        scrubQString(pin);

        if (ok) {
            return true;
        }

        if (!pinRequired) {
            m_error = backendError;
            return false;
        }

        const QString prompt = !hadPin ? tr("Enter the existing FIDO2 PIN for your security key:")
                                       : tr("Incorrect PIN. Enter the existing FIDO2 PIN for your security key:");
        if (!requestPin(prompt, hadPin, pin)) {
            m_error = tr("FIDO2 PIN entry was canceled.");
            return false;
        }
    }

    scrubQString(pin);
    m_error = tr("Too many invalid FIDO2 PIN attempts.");
    return false;
}

bool Fido2QuickUnlock::setKey(const QUuid& dbUuid, const QByteArray& key)
{
    m_error.clear();
    reset(dbUuid);

    if (!m_backend || key.isEmpty()) {
        m_error = tr("FIDO2 Quick Unlock is not available.");
        return false;
    }

    const bool hasDevice = AsyncTask::runAndWaitForFuture([&] { return m_backend->hasSupportedDevice(); });
    if (!hasDevice) {
        if (!m_credentialId.isEmpty()) {
            m_error = tr("No FIDO2 security key with hmac-secret support was detected.");
        }
        return false;
    }

    const QByteArray salt = Random::instance()->randomArray(FIDO2_SALT_SIZE);
    const QByteArray iv = Random::instance()->randomArray(SymmetricCipher::defaultIvSize(SymmetricCipher::Aes256_GCM));
    QByteArray hmacSecret;
    QByteArray credentialId = m_credentialId;
    bool evaluated = false;

    if (!credentialId.isEmpty()) {
        bool noCredentials = false;
        const auto enableMessage = securityKeyPrompt(tr("Touch your FIDO2 security key to enable Quick Unlock…"));
        evaluated = evaluateSecretWithRetry(credentialId, salt, hmacSecret, noCredentials, enableMessage);
        if (!evaluated && !noCredentials) {
            scrubQByteArray(hmacSecret);
            return false;
        }
        if (noCredentials) {
            credentialId.clear();
        }
    }

    if (!evaluated) {
        QString enrollmentPin;
        if (!createCredentialWithRetry(credentialId, enrollmentPin)) {
            scrubQString(enrollmentPin);
            scrubQByteArray(hmacSecret);
            return false;
        }

        const auto signInMessage =
            tr("Step 2 of 2: Touch your FIDO2 security key again to finish setting up Quick Unlock…");
        const auto confirmationMessage =
            tr("Security key enrolled.") + QLatin1Char('\n') + securityKeyPrompt(signInMessage);
        bool noCredentials = false;
        evaluated =
            evaluateSecretWithRetry(credentialId, salt, hmacSecret, noCredentials, confirmationMessage, enrollmentPin);
        scrubQString(enrollmentPin);
        if (!evaluated) {
            scrubQByteArray(hmacSecret);
            return false;
        }

        saveCachedCredentialId(credentialId);
    }

    if (hmacSecret.size() != SymmetricCipher::keySize(SymmetricCipher::Aes256_GCM)) {
        scrubQByteArray(hmacSecret);
        m_error = tr("FIDO2 security key returned an unexpected secret size.");
        return false;
    }

    SymmetricCipher cipher;
    if (!cipher.init(SymmetricCipher::Aes256_GCM, SymmetricCipher::Encrypt, hmacSecret, iv)) {
        scrubQByteArray(hmacSecret);
        m_error = tr("Failed to initialize encryption cipher.");
        return false;
    }

    QByteArray encrypted = key;
    const bool encryptedOk = cipher.finish(encrypted);
    scrubQByteArray(hmacSecret);

    if (!encryptedOk) {
        scrubQByteArray(encrypted);
        m_error = tr("Failed to encrypt Quick Unlock key.");
        qDebug() << "Fido2QuickUnlock: AES-GCM encrypt failed:" << cipher.errorString();
        return false;
    }

    StoredKey stored;
    stored.credentialId = credentialId;
    stored.salt = salt;
    stored.iv = iv;
    stored.encryptedKey = encrypted;
    m_encryptedKeys.insert(dbUuid, stored);
    return true;
}

bool Fido2QuickUnlock::getKey(const QUuid& dbUuid, QByteArray& key)
{
    m_error.clear();
    key.clear();

    if (!m_backend || !hasKey(dbUuid)) {
        m_error = tr("No FIDO2 Quick Unlock credential is stored for this database.");
        return false;
    }

    const StoredKey stored = m_encryptedKeys.value(dbUuid);
    QByteArray hmacSecret;
    bool noCredentials = false;
    const auto unlockMessage = securityKeyPrompt(tr("Touch your FIDO2 security key to unlock the database…"));
    if (!evaluateSecretWithRetry(stored.credentialId, stored.salt, hmacSecret, noCredentials, unlockMessage)) {
        scrubQByteArray(hmacSecret);
        return false;
    }

    if (hmacSecret.size() != SymmetricCipher::keySize(SymmetricCipher::Aes256_GCM)) {
        scrubQByteArray(hmacSecret);
        m_error = tr("FIDO2 security key returned an unexpected secret size.");
        return false;
    }

    SymmetricCipher cipher;
    if (!cipher.init(SymmetricCipher::Aes256_GCM, SymmetricCipher::Decrypt, hmacSecret, stored.iv)) {
        scrubQByteArray(hmacSecret);
        m_error = tr("Failed to initialize decryption cipher.");
        return false;
    }

    key = stored.encryptedKey;
    const bool decryptedOk = cipher.finish(key);
    scrubQByteArray(hmacSecret);

    if (!decryptedOk) {
        scrubQByteArray(key);
        m_error = tr("Failed to decrypt Quick Unlock key.");
        qDebug() << "Fido2QuickUnlock: AES-GCM decrypt failed:" << cipher.errorString();
        return false;
    }

    return true;
}

bool Fido2QuickUnlock::hasKey(const QUuid& dbUuid) const
{
    return m_encryptedKeys.contains(dbUuid);
}

void Fido2QuickUnlock::reset(const QUuid& dbUuid)
{
    auto it = m_encryptedKeys.find(dbUuid);
    if (it != m_encryptedKeys.end()) {
        scrubQByteArray(it->encryptedKey);
        scrubQByteArray(it->salt);
        scrubQByteArray(it->iv);
        m_encryptedKeys.erase(it);
    }
}

void Fido2QuickUnlock::reset()
{
    for (auto it = m_encryptedKeys.begin(); it != m_encryptedKeys.end(); ++it) {
        scrubQByteArray(it->encryptedKey);
        scrubQByteArray(it->salt);
        scrubQByteArray(it->iv);
    }
    m_encryptedKeys.clear();
}
