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

#ifndef KEEPASSXC_FIDO2QUICKUNLOCK_H
#define KEEPASSXC_FIDO2QUICKUNLOCK_H

#include "QuickUnlockInterface.h"

#include <QByteArray>
#include <QHash>
#include <QString>
#include <functional>
#include <memory>

struct Fido2DeviceInfo
{
    bool connected = false;
    bool supportsHmacSecret = false;
    bool supportsPin = false;
    bool hasPin = false;
    bool hasUv = false;
    bool isWinHello = false;
    int pinRetries = -1;
    int minPinLength = 4;
    QString manufacturer;
    QString product;

    QString displayName() const
    {
        if (!manufacturer.isEmpty() && !product.isEmpty() && !product.startsWith(manufacturer, Qt::CaseInsensitive)) {
            return manufacturer + QLatin1Char(' ') + product;
        }
        return !product.isEmpty() ? product : manufacturer;
    }
};

class Fido2Backend
{
public:
    virtual ~Fido2Backend() = default;

    virtual bool hasSupportedDevice() const = 0;

    virtual bool queryDeviceInfo(Fido2DeviceInfo& info, QString& error) const = 0;

    virtual bool setPin(const QString& currentPin, const QString& newPin, QString& error) = 0;

    virtual bool createCredential(const QString& rpId,
                                  const QString& rpName,
                                  const QByteArray& userId,
                                  const QString& userName,
                                  const QString& pin,
                                  QByteArray& credentialId,
                                  bool& pinRequired,
                                  QString& error) = 0;

    virtual bool evaluateHmacSecret(const QString& rpId,
                                    const QByteArray& credentialId,
                                    const QByteArray& salt,
                                    const QString& pin,
                                    QByteArray& secret,
                                    bool& pinRequired,
                                    bool& noCredentials,
                                    QString& error) = 0;
};

class Fido2QuickUnlock : public QuickUnlockInterface
{
    Q_OBJECT
    Q_DISABLE_COPY(Fido2QuickUnlock)

public:
    using PinCallback = std::function<bool(const QString& prompt, QString& pin)>;

    explicit Fido2QuickUnlock(QObject* parent = nullptr);
    explicit Fido2QuickUnlock(std::unique_ptr<Fido2Backend> backend,
                              bool persistCredentialId = false,
                              QObject* parent = nullptr);
    ~Fido2QuickUnlock() override;

    bool isAvailable() const override;
    QString errorString() const override;

    bool setKey(const QUuid& dbUuid, const QByteArray& key) override;
    bool getKey(const QUuid& dbUuid, QByteArray& key) override;
    bool hasKey(const QUuid& dbUuid) const override;

    void reset(const QUuid& dbUuid) override;
    void reset() override;

    bool queryDeviceInfo(Fido2DeviceInfo& info);
    bool setDevicePin(const QString& currentPin, const QString& newPin);
    void clearEnrollment();

    void setPinCallback(PinCallback callback);
    QByteArray cachedCredentialId() const;

private:
    struct StoredKey
    {
        QByteArray credentialId;
        QByteArray salt;
        QByteArray iv;
        QByteArray encryptedKey;
    };

    bool requestPin(const QString& prompt, bool isRetry, QString& pin);
    bool createCredentialWithRetry(QByteArray& credentialId, QString& verifiedPin);
    bool evaluateSecretWithRetry(const QByteArray& credentialId,
                                 const QByteArray& salt,
                                 QByteArray& secret,
                                 bool& noCredentials,
                                 const QString& interactionMessage,
                                 const QString& initialPin = {});
    void saveCachedCredentialId(const QByteArray& credentialId);

    std::unique_ptr<Fido2Backend> m_backend;
    PinCallback m_pinCallback;
    bool m_persistCredentialId = true;
    QByteArray m_credentialId;
    QHash<QUuid, StoredKey> m_encryptedKeys;
    QString m_error;
};

#endif // KEEPASSXC_FIDO2QUICKUNLOCK_H
