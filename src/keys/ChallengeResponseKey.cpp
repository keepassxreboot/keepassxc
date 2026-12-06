/*
 *  Copyright (C) 2019 KeePassXC Team <team@keepassxc.org>
 *  Copyright (C) 2014 Kyle Manna <kyle@kylemanna.com>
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

#include "ChallengeResponseKey.h"

#include "core/AsyncTask.h"

QUuid ChallengeResponseKey::UUID("e092495c-e77d-498b-84a1-05ae0d955508");

ChallengeResponseKey::ChallengeResponseKey(YubiKeySlot keySlot)
    : Key(UUID)
    , m_keySlot(keySlot)
{
}

QByteArray ChallengeResponseKey::rawKey() const
{
    return {m_key.data(), static_cast<int>(m_key.size())};
}

void ChallengeResponseKey::setRawKey(const QByteArray&)
{
    // Nothing to do here
}

YubiKeySlot ChallengeResponseKey::slotData() const
{
    return m_keySlot;
}

/**
 * Change the hardware key slot used for future challenges.
 *
 * Any device programmed with the same challenge-response secret produces
 * the same response, so the slot is only device selection metadata.
 * Any previously computed response is cleared.
 *
 * @param keySlot hardware key serial number and slot
 */
void ChallengeResponseKey::setSlotData(const YubiKeySlot& keySlot)
{
    if (m_keySlot != keySlot) {
        m_keySlot = keySlot;
        m_key.clear();
        m_error.clear();
        m_lastResult.reset();
    }
}

/**
 * Unlock with this key, or with a connected backup hardware key if the hardware key of this slot is not connected.
 *
 * Hardware keys with different serial numbers can be programmed with the same challenge-response
 * secret, see YubiKey::backupSlots(). A backup key with a different secret produces a different
 * response, so the unlock fails and the next backup key is tried.
 *
 * Only use this for unlocking, where a wrong response is detected. When saving, a wrong
 * response would encrypt the database with a different key.
 *
 * @param unlock unlock attempt with this key, returns true if it succeeded
 * @param error error message of the unlock, replaced if the hardware key of this slot is not connected
 *              and the connected backup keys responded, but none unlocked
 * @return true if unlocked, this key then uses the slot of the hardware key that unlocked
 */
bool ChallengeResponseKey::unlockWithBackupKeys(const std::function<bool()>& unlock, QString& error)
{
    const auto originalSlot = m_keySlot;

    // Searching for a hardware key that is not connected takes a few seconds. If the last scan did not
    // detect this hardware key, but detected backup keys, try those first.
    const bool backupsFirst = !isDetected(originalSlot) && !findBackupSlots(originalSlot, false).isEmpty();

    auto backupResult = BackupResult::NoneFound;
    if (backupsFirst) {
        backupResult = tryBackupKeys(unlock);
        if (backupResult == BackupResult::Unlocked) {
            return true;
        }
        if (backupResult == BackupResult::Aborted) {
            return false;
        }
    }

    if (unlock()) {
        return true;
    }

    // Only use the backup keys if the unlock failed because the hardware key was not connected
    if (m_lastResult != YubiKey::ChallengeResult::YCR_KEYNOTFOUND) {
        return false;
    }

    if (!backupsFirst) {
        backupResult = tryBackupKeys(unlock);
        if (backupResult == BackupResult::Unlocked) {
            return true;
        }
    }

    if (backupResult == BackupResult::WrongResponse) {
        error = YubiKey::tr("Could not unlock with any connected hardware key. Connect the hardware key with serial "
                            "number %1 or unlock with your full credentials.")
                    .arg(originalSlot.first);
    }
    return false;
}

/**
 * Try to unlock with the connected backup hardware keys, this key keeps its slot if none unlocks.
 *
 * The hardware keys detected earlier are used first, they are only scanned again if none was found or
 * one has been disconnected. The attempts stop at the first error (e.g., touch timeout) to avoid
 * repeated touch requests.
 *
 * @param unlock unlock attempt with this key, returns true if it succeeded
 * @return result of the attempts, if a backup key unlocked this key then uses its slot
 */
ChallengeResponseKey::BackupResult ChallengeResponseKey::tryBackupKeys(const std::function<bool()>& unlock)
{
    const auto originalSlot = m_keySlot;
    // Start with the hardware keys detected earlier. A scan sends a test challenge to every slot, which
    // makes a key that requires a touch wait for one. Rescan only if no key was detected or one is gone.
    QList<YubiKeySlot> responded;
    for (const bool rescan : {false, true}) {
        const auto backupSlots = findBackupSlots(originalSlot, rescan);
        bool outdated = backupSlots.isEmpty();

        for (const auto& slot : backupSlots) {
            if (responded.contains(slot)) {
                continue;
            }

            setSlotData(slot);
            if (unlock()) {
                return BackupResult::Unlocked;
            }
            if (m_lastResult == YubiKey::ChallengeResult::YCR_KEYNOTFOUND) {
                // The hardware key was disconnected after the last scan
                outdated = true;
                break;
            }
            if (m_lastResult != YubiKey::ChallengeResult::YCR_SUCCESS) {
                // Hardware key error (e.g., timeout) or a failure unrelated to the hardware key
                setSlotData(originalSlot);
                return BackupResult::Aborted;
            }
            responded.append(slot);
        }

        if (!outdated) {
            break;
        }
    }

    setSlotData(originalSlot);
    return responded.isEmpty() ? BackupResult::NoneFound : BackupResult::WrongResponse;
}

/**
 * Check if the last scan detected the hardware key of the given slot, see YubiKey::isDetected().
 *
 * @param slot slot of a hardware key
 * @return true if the slot was detected as connected and configured
 */
bool ChallengeResponseKey::isDetected(const YubiKeySlot& slot)
{
    // Waits for a running scan, so keep the event loop running
    return AsyncTask::runAndWaitForFuture([slot] { return YubiKey::instance()->isDetected(slot); });
}

/**
 * Find the connected slots that could replace the given slot, see YubiKey::findBackupSlots().
 *
 * @param slot slot of a hardware key that is not connected
 * @param rescan scan the connected hardware keys again instead of using the last scan
 * @return connected slots that could hold the same challenge-response secret
 */
QList<YubiKeySlot> ChallengeResponseKey::findBackupSlots(const YubiKeySlot& slot, bool rescan)
{
    return AsyncTask::runAndWaitForFuture(
        [slot, rescan] { return YubiKey::instance()->findBackupSlots(slot, rescan); });
}

QString ChallengeResponseKey::error() const
{
    return m_error;
}

void ChallengeResponseKey::setError(const QString& error)
{
    m_error = error;
}

/**
 * Record the result of the last challenge, for subclasses that override challenge().
 *
 * @param result result of the last challenge
 */
void ChallengeResponseKey::setLastResult(YubiKey::ChallengeResult result)
{
    m_lastResult = result;
}

bool ChallengeResponseKey::challenge(const QByteArray& challenge)
{
    m_error.clear();
    auto result =
        AsyncTask::runAndWaitForFuture([&] { return YubiKey::instance()->challenge(m_keySlot, challenge, m_key); });
    m_lastResult = result;

    if (result != YubiKey::ChallengeResult::YCR_SUCCESS) {
        // Record the error message
        m_key.clear();
        m_error = YubiKey::instance()->errorMessage();
    }

    return result == YubiKey::ChallengeResult::YCR_SUCCESS;
}

QByteArray ChallengeResponseKey::serialize() const
{
    QByteArray data;
    QDataStream stream(&data, QIODevice::WriteOnly);
    stream << uuid().toRfc4122() << m_keySlot;
    return data;
}

void ChallengeResponseKey::deserialize(const QByteArray& data)
{
    QDataStream stream(data);
    QByteArray uuidData;
    stream >> uuidData;
    if (uuid().toRfc4122() == uuidData) {
        stream >> m_keySlot;
    }
}
