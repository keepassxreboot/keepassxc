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

#include "TestFido2QuickUnlock.h"

#include "core/Config.h"
#include "crypto/Crypto.h"
#include "crypto/CryptoHash.h"
#include "keys/CompositeKey.h"
#include "keys/PasswordKey.h"
#include "quickunlock/Fido2QuickUnlock.h"
#include "quickunlock/QuickUnlockInterface.h"
#include "util/TemporaryFile.h"

#include <QMessageAuthenticationCode>
#include <QSignalSpy>
#include <QTest>
#include <QUuid>

QTEST_GUILESS_MAIN(TestFido2QuickUnlock)

namespace
{
    class MockFido2Backend final : public Fido2Backend
    {
    public:
        bool deviceConnected = true;
        bool requirePin = false;
        bool requirePinOnEvaluate = true;
        bool failQueryDeviceInfo = false;
        bool failCreateCredential = false;
        bool failEvaluate = false;
        int secretSizeOverride = -1;
        QString expectedPin = QStringLiteral("123456");
        QByteArray deviceSecret = QByteArrayLiteral("mock-fido2-hardware-root-secret");
        QByteArray knownCredentialId;
        int createCalls = 0;
        int evaluateCalls = 0;
        int nextCredentialSeq = 1;

        bool hasSupportedDevice() const override
        {
            return deviceConnected;
        }

        bool queryDeviceInfo(Fido2DeviceInfo& info, QString& error) const override
        {
            info = {};
            error.clear();
            if (failQueryDeviceInfo) {
                error = QStringLiteral("Device enumeration failed");
                return false;
            }
            if (!deviceConnected) {
                return true;
            }
            info.connected = true;
            info.supportsHmacSecret = true;
            info.supportsPin = true;
            info.hasPin = requirePin;
            info.pinRetries = requirePin ? 8 : -1;
            info.minPinLength = 4;
            info.manufacturer = QStringLiteral("Mock");
            info.product = QStringLiteral("Security Key");
            return true;
        }

        bool setPin(const QString& currentPin, const QString& newPin, QString& error) override
        {
            error.clear();
            if (!deviceConnected) {
                error = QStringLiteral("No device connected");
                return false;
            }
            if (requirePin && currentPin != expectedPin) {
                error = QStringLiteral("Invalid current PIN");
                return false;
            }
            expectedPin = newPin;
            requirePin = true;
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
            Q_UNUSED(rpName)
            Q_UNUSED(userId)
            Q_UNUSED(userName)
            ++createCalls;
            pinRequired = false;
            error.clear();

            if (!deviceConnected) {
                error = QStringLiteral("No device connected");
                return false;
            }

            if (failCreateCredential) {
                error = QStringLiteral("Authenticator rejected credential creation");
                return false;
            }

            if (requirePin && pin != expectedPin) {
                pinRequired = true;
                error = QStringLiteral("PIN required");
                return false;
            }

            const QByteArray material = rpId.toUtf8() + QByteArray::number(nextCredentialSeq++) + deviceSecret;
            credentialId = CryptoHash::hash(material, CryptoHash::Sha256);
            knownCredentialId = credentialId;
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
            Q_UNUSED(rpId)
            ++evaluateCalls;
            pinRequired = false;
            noCredentials = false;
            error.clear();

            if (!deviceConnected) {
                error = QStringLiteral("No device connected");
                return false;
            }

            if (failEvaluate) {
                error = QStringLiteral("Authenticator timed out");
                return false;
            }

            if (requirePin && requirePinOnEvaluate && pin != expectedPin) {
                pinRequired = true;
                error = QStringLiteral("PIN required");
                return false;
            }

            if (knownCredentialId.isEmpty() || credentialId != knownCredentialId) {
                noCredentials = true;
                error = QStringLiteral("Credential not found");
                return false;
            }

            secret = QMessageAuthenticationCode::hash(salt, deviceSecret + credentialId, QCryptographicHash::Sha256);
            if (secretSizeOverride >= 0) {
                secret.truncate(secretSizeOverride);
            }
            return true;
        }
    };
} // namespace

void TestFido2QuickUnlock::initTestCase()
{
    QVERIFY(Crypto::init());
    const auto configFile = TemporaryFile::createTempConfigFile();
    Config::createConfigFromFile(configFile, configFile);
}

void TestFido2QuickUnlock::testAvailability()
{
    Fido2QuickUnlock unavailable(nullptr, false);
    QVERIFY(!unavailable.isAvailable());

    const QUuid dbUuid = QUuid::createUuid();
    QVERIFY(!unavailable.setKey(dbUuid, QByteArrayLiteral("k")));
    QVERIFY(!unavailable.errorString().isEmpty());

    QByteArray out = QByteArrayLiteral("stale");
    QVERIFY(!unavailable.getKey(dbUuid, out));
    QVERIFY(out.isEmpty());
    QVERIFY(!unavailable.errorString().isEmpty());

    Fido2DeviceInfo info;
    QVERIFY(!unavailable.queryDeviceInfo(info));
    QVERIFY(!unavailable.errorString().isEmpty());

    QVERIFY(!unavailable.setDevicePin(QString(), QStringLiteral("1234")));
    QVERIFY(!unavailable.errorString().isEmpty());

    Fido2QuickUnlock available(std::make_unique<MockFido2Backend>(), false);
    QVERIFY(available.isAvailable());
}

void TestFido2QuickUnlock::testDeviceInfoDisplayName()
{
    Fido2DeviceInfo info;
    QVERIFY(info.displayName().isEmpty());

    info.manufacturer = QStringLiteral("Yubico");
    QCOMPARE(info.displayName(), QStringLiteral("Yubico"));

    info.product = QStringLiteral("YubiKey FIDO");
    QCOMPARE(info.displayName(), QStringLiteral("Yubico YubiKey FIDO"));

    info.product = QStringLiteral("Yubico Security Key");
    QCOMPARE(info.displayName(), QStringLiteral("Yubico Security Key"));

    info.manufacturer.clear();
    QCOMPARE(info.displayName(), QStringLiteral("Yubico Security Key"));
}

void TestFido2QuickUnlock::testSetAndGetKey()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    const QUuid dbUuid = QUuid::createUuid();

    // Empty key must be rejected
    QVERIFY(!quickUnlock.setKey(dbUuid, QByteArray()));
    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(!quickUnlock.errorString().isEmpty());

    // Getting a key that was never stored clears output and sets error
    QByteArray missingOut = QByteArrayLiteral("preexisting");
    QVERIFY(!quickUnlock.getKey(dbUuid, missingOut));
    QVERIFY(missingOut.isEmpty());
    QVERIFY(!quickUnlock.errorString().isEmpty());

    CompositeKey originalKey;
    originalKey.addKey(QSharedPointer<PasswordKey>::create(QStringLiteral("correct-horse-battery-staple")));
    const QByteArray serialized = originalKey.serialize();

    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(quickUnlock.setKey(dbUuid, serialized));
    QVERIFY(quickUnlock.hasKey(dbUuid));
    QCOMPARE(backendPtr->createCalls, 1);
    QCOMPARE(backendPtr->evaluateCalls, 1);

    QByteArray restoredData;
    QVERIFY(quickUnlock.getKey(dbUuid, restoredData));
    QCOMPARE(restoredData, serialized);
    QCOMPARE(backendPtr->evaluateCalls, 2);

    CompositeKey restoredKey;
    restoredKey.setRawKey(restoredData);
    QCOMPARE(restoredKey.rawKey(), originalKey.rawKey());

    // Updating the key for the same database replaces the previous entry cleanly
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("rotated-master-key")));
    QVERIFY(quickUnlock.getKey(dbUuid, restoredData));
    QCOMPARE(restoredData, QByteArrayLiteral("rotated-master-key"));
}

void TestFido2QuickUnlock::testReusesCachedCredential()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    const QUuid db1 = QUuid::createUuid();
    const QUuid db2 = QUuid::createUuid();

    QVERIFY(quickUnlock.setKey(db1, QByteArrayLiteral("secret-key-one")));
    const QByteArray firstCredId = quickUnlock.cachedCredentialId();
    QVERIFY(!firstCredId.isEmpty());
    QCOMPARE(backendPtr->createCalls, 1);
    QCOMPARE(backendPtr->evaluateCalls, 1);

    QVERIFY(quickUnlock.setKey(db2, QByteArrayLiteral("secret-key-two")));
    QCOMPARE(quickUnlock.cachedCredentialId(), firstCredId);
    QCOMPARE(backendPtr->createCalls, 1);
    QCOMPARE(backendPtr->evaluateCalls, 2);

    QByteArray out1;
    QByteArray out2;
    QVERIFY(quickUnlock.getKey(db1, out1));
    QVERIFY(quickUnlock.getKey(db2, out2));
    QCOMPARE(out1, QByteArrayLiteral("secret-key-one"));
    QCOMPARE(out2, QByteArrayLiteral("secret-key-two"));
}

void TestFido2QuickUnlock::testReenrollsWhenKeyChanges()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    const QUuid db1 = QUuid::createUuid();
    const QUuid db2 = QUuid::createUuid();

    QVERIFY(quickUnlock.setKey(db1, QByteArrayLiteral("first-db-key")));
    const QByteArray firstCredId = quickUnlock.cachedCredentialId();

    // Simulate swapping to a different physical FIDO2 key
    backendPtr->deviceSecret = QByteArrayLiteral("second-fido2-hardware-root-secret");
    backendPtr->knownCredentialId.clear();

    QVERIFY(quickUnlock.setKey(db2, QByteArrayLiteral("second-db-key")));
    QVERIFY(quickUnlock.cachedCredentialId() != firstCredId);
    QCOMPARE(backendPtr->createCalls, 2);

    QByteArray out2;
    QVERIFY(quickUnlock.getKey(db2, out2));
    QCOMPARE(out2, QByteArrayLiteral("second-db-key"));
}

void TestFido2QuickUnlock::testPersistsCredentialIdInConfig()
{
    config()->remove(Config::Security_QuickUnlockFido2CredentialId);

    Fido2QuickUnlock quickUnlock(std::make_unique<MockFido2Backend>(), true);
    const QUuid dbUuid = QUuid::createUuid();

    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("persisted-cred-key")));
    const QByteArray credId = quickUnlock.cachedCredentialId();
    QVERIFY(!credId.isEmpty());
    QCOMPARE(config()->get(Config::Security_QuickUnlockFido2CredentialId).toString(),
             QString::fromLatin1(credId.toBase64()));

    quickUnlock.clearEnrollment();
    QVERIFY(quickUnlock.cachedCredentialId().isEmpty());
    QVERIFY(config()->get(Config::Security_QuickUnlockFido2CredentialId).toString().isEmpty());
}

void TestFido2QuickUnlock::testNoDeviceConnected()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    backendPtr->deviceConnected = false;
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    // Before onboarding any FIDO2 key, missing hardware should stay silent
    const QUuid dbUuid = QUuid::createUuid();
    QVERIFY(!quickUnlock.setKey(dbUuid, QByteArrayLiteral("my-key")));
    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(quickUnlock.errorString().isEmpty());

    // After a key has been onboarded, a missing device should report an error
    backendPtr->deviceConnected = true;
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("my-key")));
    QVERIFY(!quickUnlock.cachedCredentialId().isEmpty());

    backendPtr->deviceConnected = false;
    const QUuid dbUuid2 = QUuid::createUuid();
    QVERIFY(!quickUnlock.setKey(dbUuid2, QByteArrayLiteral("my-key-2")));
    QVERIFY(!quickUnlock.hasKey(dbUuid2));
    QVERIFY(!quickUnlock.errorString().isEmpty());

    // Unlocking an already-armed database while unplugged fails with an error
    QByteArray out;
    QVERIFY(!quickUnlock.getKey(dbUuid, out));
    QVERIFY(out.isEmpty());
    QVERIFY(!quickUnlock.errorString().isEmpty());
}

void TestFido2QuickUnlock::testBackendFailurePaths()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    // queryDeviceInfo backend failure
    backendPtr->failQueryDeviceInfo = true;
    Fido2DeviceInfo info;
    QVERIFY(!quickUnlock.queryDeviceInfo(info));
    QVERIFY(!quickUnlock.errorString().isEmpty());
    backendPtr->failQueryDeviceInfo = false;

    const QUuid dbUuid = QUuid::createUuid();

    // Step 1 createCredential fails
    backendPtr->failCreateCredential = true;
    QVERIFY(!quickUnlock.setKey(dbUuid, QByteArrayLiteral("key")));
    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(quickUnlock.cachedCredentialId().isEmpty());
    QVERIFY(!quickUnlock.errorString().isEmpty());
    backendPtr->failCreateCredential = false;

    // Step 2 evaluateHmacSecret fails: credential must not be cached
    backendPtr->failEvaluate = true;
    QVERIFY(!quickUnlock.setKey(dbUuid, QByteArrayLiteral("key")));
    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(quickUnlock.cachedCredentialId().isEmpty());
    QVERIFY(!quickUnlock.errorString().isEmpty());
    backendPtr->failEvaluate = false;

    // Enroll cleanly, then test cached-credential non-noCredentials error during setKey
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("key")));
    backendPtr->failEvaluate = true;
    const QUuid dbUuid2 = QUuid::createUuid();
    QVERIFY(!quickUnlock.setKey(dbUuid2, QByteArrayLiteral("key-2")));
    QVERIFY(!quickUnlock.hasKey(dbUuid2));
    QVERIFY(!quickUnlock.errorString().isEmpty());

    // And test evaluate failure during getKey
    QByteArray out = QByteArrayLiteral("old");
    QVERIFY(!quickUnlock.getKey(dbUuid, out));
    QVERIFY(out.isEmpty());
    QVERIFY(!quickUnlock.errorString().isEmpty());
}

void TestFido2QuickUnlock::testUnexpectedSecretSize()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    const QUuid dbUuid = QUuid::createUuid();
    backendPtr->secretSizeOverride = 16;
    QVERIFY(!quickUnlock.setKey(dbUuid, QByteArrayLiteral("short-secret-key")));
    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(!quickUnlock.errorString().isEmpty());

    // Enroll validly, then return truncated secret during getKey
    backendPtr->secretSizeOverride = -1;
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("valid-secret-key")));

    backendPtr->secretSizeOverride = 16;
    QByteArray out = QByteArrayLiteral("stale");
    QVERIFY(!quickUnlock.getKey(dbUuid, out));
    QVERIFY(out.isEmpty());
    QVERIFY(!quickUnlock.errorString().isEmpty());
}

void TestFido2QuickUnlock::testWrongSecretFailsDecrypt()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    const QUuid dbUuid = QUuid::createUuid();
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("sensitive-master-key")));

    // Alter the hardware secret while keeping the same credential ID to force an AES-GCM auth failure
    backendPtr->deviceSecret = QByteArrayLiteral("corrupted-secret-material");

    QByteArray out = QByteArrayLiteral("preexisting");
    QVERIFY(!quickUnlock.getKey(dbUuid, out));
    QVERIFY(out.isEmpty());
    QVERIFY(!quickUnlock.errorString().isEmpty());
}

void TestFido2QuickUnlock::testPinRequiredAndRetry()
{
    auto backend = std::make_unique<MockFido2Backend>();
    backend->requirePin = true;
    backend->expectedPin = QStringLiteral("654321");
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    int pinPrompts = 0;
    quickUnlock.setPinCallback([&](const QString& prompt, QString& pin) {
        Q_UNUSED(prompt)
        ++pinPrompts;
        // Supply wrong PIN on first prompt, then correct PIN on retry
        pin = (pinPrompts == 1) ? QStringLiteral("000000") : QStringLiteral("654321");
        return true;
    });

    const QUuid dbUuid = QUuid::createUuid();
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("pin-protected-key")));
    // First prompt supplies wrong PIN, second supplies valid PIN and is reused for Step 2
    QCOMPARE(pinPrompts, 2);

    QByteArray restored;
    QVERIFY(quickUnlock.getKey(dbUuid, restored));
    QCOMPARE(restored, QByteArrayLiteral("pin-protected-key"));
    QCOMPARE(pinPrompts, 3);
}

void TestFido2QuickUnlock::testPinCanceled()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    backendPtr->requirePin = true;
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    // Cancel during Step 1 enrollment
    quickUnlock.setPinCallback([](const QString&, QString&) { return false; });

    const QUuid dbUuid = QUuid::createUuid();
    QVERIFY(!quickUnlock.setKey(dbUuid, QByteArrayLiteral("key-data")));
    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(!quickUnlock.errorString().isEmpty());

    // Enroll validly, then cancel PIN prompt during getKey
    quickUnlock.setPinCallback([](const QString&, QString& pin) {
        pin = QStringLiteral("123456");
        return true;
    });
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("key-data")));

    quickUnlock.setPinCallback([](const QString&, QString&) { return false; });
    QByteArray out;
    QVERIFY(!quickUnlock.getKey(dbUuid, out));
    QVERIFY(out.isEmpty());
    QVERIFY(!quickUnlock.errorString().isEmpty());
}

void TestFido2QuickUnlock::testPinMaxAttemptsExceeded()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    backendPtr->requirePin = true;
    backendPtr->expectedPin = QStringLiteral("654321");
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    // Exhaust retries during Step 1 createCredential
    quickUnlock.setPinCallback([](const QString&, QString& pin) {
        pin = QStringLiteral("000000");
        return true;
    });

    const QUuid dbUuid = QUuid::createUuid();
    QVERIFY(!quickUnlock.setKey(dbUuid, QByteArrayLiteral("pin-exhaust-key")));
    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(!quickUnlock.errorString().isEmpty());

    // Enroll validly, then exhaust retries during getKey
    quickUnlock.setPinCallback([](const QString&, QString& pin) {
        pin = QStringLiteral("654321");
        return true;
    });
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("pin-exhaust-key")));

    quickUnlock.setPinCallback([](const QString&, QString& pin) {
        pin = QStringLiteral("999999");
        return true;
    });
    QByteArray out;
    QVERIFY(!quickUnlock.getKey(dbUuid, out));
    QVERIFY(out.isEmpty());
    QVERIFY(!quickUnlock.errorString().isEmpty());
}

void TestFido2QuickUnlock::testReset()
{
    Fido2QuickUnlock quickUnlock(std::make_unique<MockFido2Backend>(), false);
    const QUuid db1 = QUuid::createUuid();
    const QUuid db2 = QUuid::createUuid();

    QVERIFY(quickUnlock.setKey(db1, QByteArrayLiteral("k1")));
    QVERIFY(quickUnlock.setKey(db2, QByteArrayLiteral("k2")));
    QVERIFY(quickUnlock.hasKey(db1));
    QVERIFY(quickUnlock.hasKey(db2));

    quickUnlock.reset(db1);
    QVERIFY(!quickUnlock.hasKey(db1));
    QVERIFY(quickUnlock.hasKey(db2));

    quickUnlock.reset();
    QVERIFY(!quickUnlock.hasKey(db2));
}

void TestFido2QuickUnlock::testDeviceInfoAndSetPin()
{
    auto backend = std::make_unique<MockFido2Backend>();
    auto* backendPtr = backend.get();
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    Fido2DeviceInfo info;
    QVERIFY(quickUnlock.queryDeviceInfo(info));
    QVERIFY(info.connected);
    QVERIFY(info.supportsPin);
    QVERIFY(!info.hasPin);
    QCOMPARE(info.displayName(), QStringLiteral("Mock Security Key"));

    // Reject too-short PIN
    QVERIFY(!quickUnlock.setDevicePin(QString(), QStringLiteral("123")));
    QVERIFY(!quickUnlock.errorString().isEmpty());

    // Set initial PIN
    QVERIFY(quickUnlock.setDevicePin(QString(), QStringLiteral("2468")));
    QVERIFY(quickUnlock.queryDeviceInfo(info));
    QVERIFY(info.hasPin);
    QCOMPARE(info.pinRetries, 8);

    // Wrong current PIN fails
    QVERIFY(!quickUnlock.setDevicePin(QStringLiteral("0000"), QStringLiteral("9999")));
    QVERIFY(!quickUnlock.errorString().isEmpty());

    // Valid current PIN updates to new PIN
    QVERIFY(quickUnlock.setDevicePin(QStringLiteral("2468"), QStringLiteral("987654")));
    QCOMPARE(backendPtr->expectedPin, QStringLiteral("987654"));

    // Disconnected key fails setDevicePin and reports disconnected info
    backendPtr->deviceConnected = false;
    QVERIFY(quickUnlock.queryDeviceInfo(info));
    QVERIFY(!info.connected);
    QVERIFY(!quickUnlock.setDevicePin(QStringLiteral("987654"), QStringLiteral("1111")));
    QVERIFY(!quickUnlock.errorString().isEmpty());
}

void TestFido2QuickUnlock::testClearEnrollment()
{
    Fido2QuickUnlock quickUnlock(std::make_unique<MockFido2Backend>(), false);
    const QUuid dbUuid = QUuid::createUuid();

    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("enroll-test-key")));
    QVERIFY(quickUnlock.hasKey(dbUuid));
    QVERIFY(!quickUnlock.cachedCredentialId().isEmpty());

    quickUnlock.clearEnrollment();
    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(quickUnlock.cachedCredentialId().isEmpty());
}

void TestFido2QuickUnlock::testUserInteractionSignals()
{
    Fido2QuickUnlock quickUnlock(std::make_unique<MockFido2Backend>(), false);
    QSignalSpy requestSpy(&quickUnlock, &QuickUnlockInterface::userInteractionRequest);
    QSignalSpy completedSpy(&quickUnlock, &QuickUnlockInterface::userInteractionCompleted);

    const QUuid dbUuid = QUuid::createUuid();
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("signal-test-key")));
    QCOMPARE(requestSpy.count(), 2);
    QCOMPARE(completedSpy.count(), 2);
    const auto enrollMessage = requestSpy.at(0).at(0).toString();
    QVERIFY(enrollMessage.contains(
        Fido2QuickUnlock::tr("Step 1 of 2: Touch your FIDO2 security key to enroll Quick Unlock…")));
    const auto confirmationMessage = requestSpy.at(1).at(0).toString();
    QVERIFY(confirmationMessage.startsWith(Fido2QuickUnlock::tr("Security key enrolled.")));
    QVERIFY(confirmationMessage.contains(
        Fido2QuickUnlock::tr("Step 2 of 2: Touch your FIDO2 security key again to finish setting up Quick Unlock…")));

    QByteArray restored;
    QVERIFY(quickUnlock.getKey(dbUuid, restored));
    QCOMPARE(requestSpy.count(), 3);
    QCOMPARE(completedSpy.count(), 3);
}

void TestFido2QuickUnlock::testProviderHelpers()
{
    QCOMPARE(quickUnlockProviderId(QuickUnlockProvider::Platform), QStringLiteral("default"));
    QCOMPARE(quickUnlockProviderId(QuickUnlockProvider::Fido2), QStringLiteral("fido2"));
    QCOMPARE(quickUnlockProviderFromId(QStringLiteral("fido2")), QuickUnlockProvider::Fido2);
    QCOMPARE(quickUnlockProviderFromId(QStringLiteral("FIDO2")), QuickUnlockProvider::Fido2);
    QCOMPARE(quickUnlockProviderFromId(QStringLiteral("default")), QuickUnlockProvider::Platform);
    QCOMPARE(quickUnlockProviderFromId(QStringLiteral("unknown")), QuickUnlockProvider::Platform);
    QVERIFY(!quickUnlockProviderDisplayName(QuickUnlockProvider::Fido2).isEmpty());
    QVERIFY(!quickUnlockProviderDisplayName(QuickUnlockProvider::Platform).isEmpty());

    QVERIFY(isQuickUnlockProviderAvailable(QuickUnlockProvider::Fido2));
    QVERIFY(isAnyQuickUnlockAvailable());

    setQuickUnlockProvider(QuickUnlockProvider::Fido2);
    QCOMPARE(activeQuickUnlockProvider(), QuickUnlockProvider::Fido2);
    QCOMPARE(getQuickUnlock(), getQuickUnlock(QuickUnlockProvider::Fido2));

    if (isQuickUnlockProviderAvailable(QuickUnlockProvider::Platform)) {
        setQuickUnlockProvider(QuickUnlockProvider::Platform);
        QCOMPARE(activeQuickUnlockProvider(), QuickUnlockProvider::Platform);
        QCOMPARE(getQuickUnlock(), getQuickUnlock(QuickUnlockProvider::Platform));
    }

    NoQuickUnlock noQuickUnlock;
    const QUuid dbUuid = QUuid::createUuid();
    QByteArray keyOut;
    QVERIFY(!noQuickUnlock.isAvailable());
    QVERIFY(!noQuickUnlock.errorString().isEmpty());
    QVERIFY(!noQuickUnlock.setKey(dbUuid, QByteArrayLiteral("k")));
    QVERIFY(!noQuickUnlock.getKey(dbUuid, keyOut));
    QVERIFY(!noQuickUnlock.hasKey(dbUuid));
    noQuickUnlock.reset(dbUuid);
    noQuickUnlock.reset();
}
