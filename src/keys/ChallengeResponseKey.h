/*
 *  Copyright (C) 2014 Kyle Manna <kyle@kylemanna.com>
 *  Copyright (C) 2017 KeePassXC Team <team@keepassxc.org>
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

#ifndef KPXC_CHALLENGE_RESPONSE_KEY_H
#define KPXC_CHALLENGE_RESPONSE_KEY_H

#include "Key.h"
#include "drivers/YubiKey.h"

#include <functional>
#include <optional>

class ChallengeResponseKey : public Key
{
public:
    explicit ChallengeResponseKey(YubiKeySlot keySlot = {});
    ~ChallengeResponseKey() override = default;

    QByteArray rawKey() const override;
    void setRawKey(const QByteArray&) override;
    YubiKeySlot slotData() const;
    void setSlotData(const YubiKeySlot& keySlot);

    virtual bool challenge(const QByteArray& challenge);
    bool unlockWithBackupKeys(const std::function<bool()>& unlock, QString& error);
    QString error() const;

    QByteArray serialize() const override;
    void deserialize(const QByteArray& data) override;

    static QUuid UUID;

protected:
    void setError(const QString& error);
    void setLastResult(YubiKey::ChallengeResult result);

    // Access the hardware keys, virtual to simulate hardware keys in tests
    virtual bool isDetected(const YubiKeySlot& slot);
    virtual QList<YubiKeySlot> findBackupSlots(const YubiKeySlot& slot, bool rescan);

private:
    Q_DISABLE_COPY(ChallengeResponseKey);

    enum class BackupResult
    {
        Unlocked, // A backup key unlocked
        WrongResponse, // Backup keys responded, but none unlocked
        NoneFound, // No backup key responded
        Aborted, // An error stopped the attempts
    };

    BackupResult tryBackupKeys(const std::function<bool()>& unlock);

    QString m_error;
    Botan::secure_vector<char> m_key;
    YubiKeySlot m_keySlot;
    std::optional<YubiKey::ChallengeResult> m_lastResult;
};

#endif // KPXC_CHALLENGE_RESPONSE_KEY_H
