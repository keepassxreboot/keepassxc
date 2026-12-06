/*
 *  Copyright (C) 2026 KeePassXC Team <team@keepassxc.org>
 *  Copyright (C) 2011 Felix Geyer <debfx@fobos.de>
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

#include "TestKeys.h"

#include <QBuffer>
#include <QRegularExpression>
#include <QTest>

#include "config-keepassx-tests.h"

#include "core/Database.h"
#include "core/Metadata.h"
#include "crypto/Crypto.h"
#include "crypto/CryptoHash.h"
#include "crypto/kdf/AesKdf.h"
#include "format/KeePass2.h"
#include "format/KeePass2Reader.h"
#include "format/KeePass2Writer.h"
#include "keys/ChallengeResponseKey.h"
#include "keys/CompositeKey.h"
#include "keys/FileKey.h"
#include "keys/PasswordKey.h"
#include "keys/drivers/YubiKey.h"
#include "mock/MockChallengeResponseKey.h"

QTEST_GUILESS_MAIN(TestKeys)
Q_DECLARE_METATYPE(FileKey::Type);

void TestKeys::initTestCase()
{
    QVERIFY(Crypto::init());
    QLocale::setDefault(QLocale::c());
}

void TestKeys::testComposite()
{
    auto compositeKey1 = QSharedPointer<CompositeKey>::create();
    auto passwordKey1 = QSharedPointer<PasswordKey>::create();
    auto passwordKey2 = QSharedPointer<PasswordKey>::create("test");

    // make sure that addKey() creates a copy of the keys
    compositeKey1->addKey(passwordKey1);
    compositeKey1->addKey(passwordKey2);

    AesKdf kdf;
    kdf.setRounds(1);
    QByteArray transformed1;
    QVERIFY(compositeKey1->transform(kdf, transformed1));
    QCOMPARE(transformed1.size(), 32);

    QScopedPointer<CompositeKey> compositeKey3(new CompositeKey());
    QScopedPointer<CompositeKey> compositeKey4(new CompositeKey());

    // test clear()
    compositeKey3->addKey(QSharedPointer<PasswordKey>::create("test"));
    compositeKey3->clear();
    QCOMPARE(compositeKey3->rawKey(), compositeKey4->rawKey());

    // Test serialization
    auto data = compositeKey1->serialize();
    compositeKey3->deserialize(data);
    QCOMPARE(compositeKey1->rawKey(), compositeKey3->rawKey());
}

void TestKeys::testFileKey()
{
    QFETCH(FileKey::Type, type);
    QFETCH(QString, keyExt);
    QFETCH(bool, fileKeyOk);

    QString name = QString("FileKey").append(QTest::currentDataTag());

    KeePass2Reader reader;

    QString dbFilename = QString("%1/%2.kdbx").arg(QString(KEEPASSX_TEST_DATA_DIR), name);
    QString keyFilename = QString("%1/%2.%3").arg(QString(KEEPASSX_TEST_DATA_DIR), name, keyExt);

    auto compositeKey = QSharedPointer<CompositeKey>::create();
    auto fileKey = QSharedPointer<FileKey>::create();
    QString error;
    QVERIFY(fileKey->load(keyFilename, &error) == fileKeyOk);
    QVERIFY(error.isEmpty() == fileKeyOk);
    QCOMPARE(fileKey->type(), type);

    // Test for same behaviour on code path without error parameter
    auto fileKeyNoErrorParam = QSharedPointer<FileKey>::create();
    QVERIFY(fileKeyNoErrorParam->load(keyFilename) == fileKeyOk);
    QCOMPARE(fileKeyNoErrorParam->type(), type);

    QCOMPARE(fileKey->rawKey(), fileKeyNoErrorParam->rawKey());

    if (!fileKeyOk) {
        return;
    }

    QCOMPARE(fileKey->rawKey().size(), 32);

    compositeKey->addKey(fileKey);

    auto db = QSharedPointer<Database>::create();
    QVERIFY(db->open(dbFilename, compositeKey, nullptr));
    QVERIFY(!reader.hasError());
    QCOMPARE(db->metadata()->name(), QString("%1 Database").arg(name));
}

// clang-format off
void TestKeys::testFileKey_data()
{
    QTest::addColumn<FileKey::Type>("type");
    QTest::addColumn<QString>("keyExt");
    QTest::addColumn<bool>("fileKeyOk");
    QTest::newRow("Xml")             << FileKey::KeePass2XML    << QString("key")  << true;
    QTest::newRow("XmlBrokenBase64") << FileKey::KeePass2XML    << QString("key")  << false;
    QTest::newRow("XmlV2")           << FileKey::KeePass2XMLv2  << QString("keyx") << true;
    QTest::newRow("XmlV2HashFail")   << FileKey::KeePass2XMLv2  << QString("keyx") << false;
    QTest::newRow("XmlV2BrokenHex")  << FileKey::KeePass2XMLv2  << QString("keyx") << false;
    QTest::newRow("Binary")          << FileKey::FixedBinary    << QString("key")  << true;
    QTest::newRow("Hex")             << FileKey::FixedBinaryHex << QString("key")  << true;
    QTest::newRow("Hashed")          << FileKey::Hashed         << QString("key")  << true;
}
// clang-format on

void TestKeys::testCreateFileKey()
{
    QBuffer keyBuffer1;
    keyBuffer1.open(QBuffer::ReadWrite);

    FileKey::createRandom(&keyBuffer1, 128);
    QCOMPARE(keyBuffer1.size(), 128);

    QBuffer keyBuffer2;
    keyBuffer2.open(QBuffer::ReadWrite);
    FileKey::createRandom(&keyBuffer2, 64);
    QCOMPARE(keyBuffer2.size(), 64);
}

void TestKeys::testCreateAndOpenFileKey()
{
    const QString dbName("testCreateFileKey database");

    QBuffer keyBuffer;
    keyBuffer.open(QBuffer::ReadWrite);

    FileKey::createRandom(&keyBuffer);
    keyBuffer.reset();

    auto fileKey = QSharedPointer<FileKey>::create();
    QVERIFY(fileKey->load(&keyBuffer));
    auto compositeKey = QSharedPointer<CompositeKey>::create();
    compositeKey->addKey(fileKey);

    QScopedPointer<Database> dbOrg(new Database());
    QVERIFY(dbOrg->setKey(compositeKey));
    dbOrg->metadata()->setName(dbName);

    QBuffer dbBuffer;
    dbBuffer.open(QBuffer::ReadWrite);

    KeePass2Writer writer;
    writer.writeDatabase(&dbBuffer, dbOrg.data());
    bool writeSuccess = writer.writeDatabase(&dbBuffer, dbOrg.data());
    if (writer.hasError()) {
        QFAIL(writer.errorString().toUtf8().constData());
    }
    QVERIFY(writeSuccess);
    dbBuffer.reset();

    KeePass2Reader reader;
    auto dbRead = QSharedPointer<Database>::create();
    reader.readDatabase(&dbBuffer, compositeKey, dbRead.data());
    if (reader.hasError()) {
        QFAIL(reader.errorString().toUtf8().constData());
    }
    QVERIFY(dbRead);
    QCOMPARE(dbRead->metadata()->name(), dbName);
}

void TestKeys::testFileKeyHash()
{
    QBuffer keyBuffer;
    keyBuffer.open(QBuffer::ReadWrite);

    FileKey::createRandom(&keyBuffer);

    CryptoHash cryptoHash(CryptoHash::Sha256);
    cryptoHash.addData(keyBuffer.data());

    FileKey fileKey;
    fileKey.load(&keyBuffer);

    QCOMPARE(fileKey.rawKey(), cryptoHash.result());
}

void TestKeys::testFileKeyError()
{
    bool result;
    QString errorMsg;
    const QString fileName(QString(KEEPASSX_TEST_DATA_DIR).append("/does/not/exist"));

    FileKey fileKey;
    result = fileKey.load(fileName, &errorMsg);
    QVERIFY(!result);
    QVERIFY(!errorMsg.isEmpty());
    errorMsg = "";

    result = FileKey::create(fileName, &errorMsg);
    QVERIFY(!result);
    QVERIFY(!errorMsg.isEmpty());
    errorMsg = "";
}

void TestKeys::benchmarkTransformKey()
{
    QByteArray env = qgetenv("BENCHMARK");

    if (env.isEmpty() || env == "0" || env == "no") {
        QSKIP("Benchmark skipped. Set env variable BENCHMARK=1 to enable.");
    }

    auto pwKey = QSharedPointer<PasswordKey>::create();
    pwKey->setPassword("password");
    auto compositeKey = QSharedPointer<CompositeKey>::create();
    compositeKey->addKey(pwKey);

    QByteArray seed(32, '\x4B');

    QByteArray result;
    AesKdf kdf;
    kdf.setSeed(seed);
    kdf.setRounds(1e6);

    QBENCHMARK
    {
        Q_UNUSED(!compositeKey->transform(kdf, result));
    };
}

void TestKeys::testCompositeKeyComponents()
{
    auto passwordKeyEnc = QSharedPointer<PasswordKey>::create("password");
    auto fileKeyEnc = QSharedPointer<FileKey>::create();
    QString error;
    fileKeyEnc->load(QString("%1/%2").arg(QString(KEEPASSX_TEST_DATA_DIR), "FileKeyHashed.key"), &error);
    if (!error.isEmpty()) {
        QFAIL(qPrintable(error));
    }
    auto challengeResponseKeyEnc = QSharedPointer<MockChallengeResponseKey>::create(QByteArray(16, 0x10));

    auto compositeKeyEnc = QSharedPointer<CompositeKey>::create();
    compositeKeyEnc->addKey(passwordKeyEnc);
    compositeKeyEnc->addKey(fileKeyEnc);
    compositeKeyEnc->addChallengeResponseKey(challengeResponseKeyEnc);

    auto db1 = QSharedPointer<Database>::create();
    db1->setKey(compositeKeyEnc);

    KeePass2Writer writer;
    QBuffer buffer;
    buffer.open(QBuffer::ReadWrite);
    QVERIFY(writer.writeDatabase(&buffer, db1.data()));

    buffer.seek(0);
    auto db2 = QSharedPointer<Database>::create();
    KeePass2Reader reader;
    auto compositeKeyDec1 = QSharedPointer<CompositeKey>::create();

    // try decryption and subsequently add key components until decryption is successful
    QVERIFY(!reader.readDatabase(&buffer, compositeKeyDec1, db2.data()));
    QVERIFY(reader.hasError());

    compositeKeyDec1->addKey(passwordKeyEnc);
    buffer.seek(0);
    QVERIFY(!reader.readDatabase(&buffer, compositeKeyDec1, db2.data()));
    QVERIFY(reader.hasError());

    compositeKeyDec1->addKey(fileKeyEnc);
    buffer.seek(0);
    QVERIFY(!reader.readDatabase(&buffer, compositeKeyDec1, db2.data()));
    QVERIFY(reader.hasError());

    compositeKeyDec1->addChallengeResponseKey(challengeResponseKeyEnc);
    buffer.seek(0);
    QVERIFY(reader.readDatabase(&buffer, compositeKeyDec1, db2.data()));
    // now we should be able to open the database
    if (reader.hasError()) {
        QFAIL(qPrintable(reader.errorString()));
    }

    // try the same again, but this time with one wrong key component each time
    auto compositeKeyDec2 = QSharedPointer<CompositeKey>::create();
    compositeKeyDec2->addKey(QSharedPointer<PasswordKey>::create("wrong password"));
    compositeKeyDec2->addKey(fileKeyEnc);
    compositeKeyDec2->addChallengeResponseKey(challengeResponseKeyEnc);
    buffer.seek(0);
    QVERIFY(!reader.readDatabase(&buffer, compositeKeyDec2, db2.data()));
    QVERIFY(reader.hasError());

    auto compositeKeyDec3 = QSharedPointer<CompositeKey>::create();
    compositeKeyDec3->addKey(passwordKeyEnc);
    auto fileKeyWrong = QSharedPointer<FileKey>::create();
    fileKeyWrong->load(QString("%1/%2").arg(QString(KEEPASSX_TEST_DATA_DIR), "FileKeyHashed2.key"), &error);
    if (!error.isEmpty()) {
        QFAIL(qPrintable(error));
    }
    compositeKeyDec3->addKey(fileKeyWrong);
    compositeKeyDec3->addChallengeResponseKey(challengeResponseKeyEnc);
    buffer.seek(0);
    QVERIFY(!reader.readDatabase(&buffer, compositeKeyDec3, db2.data()));
    QVERIFY(reader.hasError());

    auto compositeKeyDec4 = QSharedPointer<CompositeKey>::create();
    compositeKeyDec4->addKey(passwordKeyEnc);
    compositeKeyDec4->addKey(fileKeyEnc);
    compositeKeyDec4->addChallengeResponseKey(QSharedPointer<MockChallengeResponseKey>::create(QByteArray(16, 0x20)));
    buffer.seek(0);
    QVERIFY(!reader.readDatabase(&buffer, compositeKeyDec4, db2.data()));
    QVERIFY(reader.hasError());
}

void TestKeys::testAesKdfSeedSize()
{
    QFETCH(int, seedSize);
    QFETCH(bool, valid);

    // The seed is the AES-256 key
    auto kdf = KeePass2::uuidToKdf(KeePass2::KDF_AES_KDBX4);
    QCOMPARE(kdf->setSeed(QByteArray(seedSize, '\x4B')), valid);

    // Also when it is read from the KDF parameters of a database
    auto params = kdf->writeParameters();
    params.insert(KeePass2::KDFPARAM_AES_SEED, QByteArray(seedSize, '\x4B'));
    QCOMPARE(!KeePass2::kdfFromParameters(params).isNull(), valid);

    // If an invalid seed is set anyway, the transformation fails instead of skipping the AES rounds
    AesKdf aesKdf;
    aesKdf.setRounds(1);
    // The qualified call bypasses the size check of AesKdf::setSeed()
    if (aesKdf.Kdf::setSeed(QByteArray(seedSize, '\x4B'))) {
        if (!valid) {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("^SymmetricCipher::aesKdf: "));
        }
        QByteArray result;
        QCOMPARE(aesKdf.transform(QByteArray(32, '\x7E'), result), valid);
        QCOMPARE(result.isEmpty(), !valid);
    }
}

void TestKeys::testAesKdfSeedSize_data()
{
    QTest::addColumn<int>("seedSize");
    QTest::addColumn<bool>("valid");

    QTest::newRow("8 bytes") << 8 << false;
    QTest::newRow("16 bytes") << 16 << false;
    QTest::newRow("31 bytes") << 31 << false;
    QTest::newRow("32 bytes") << 32 << true;
    QTest::newRow("33 bytes") << 33 << false;
}

void TestKeys::testBackupSlots()
{
    const YubiKeySlot original(1000, 2);

    // The original key itself is never a backup
    const QList<YubiKeySlot> availableWithOriginal{YubiKeySlot(2000, 2), original};
    QCOMPARE(YubiKey::backupSlots(original, availableWithOriginal), QList<YubiKeySlot>{YubiKeySlot(2000, 2)});

    // Nothing available
    QVERIFY(YubiKey::backupSlots(original, {}).isEmpty());

    // Only other slot numbers available
    const QList<YubiKeySlot> availableOtherSlots{YubiKeySlot(2000, 1), YubiKeySlot(3000, 1), YubiKeySlot(1000, 1)};
    QVERIFY(YubiKey::backupSlots(original, availableOtherSlots).isEmpty());

    // Mixed: only the same slot number, ordered by serial number
    const QList<YubiKeySlot> availableMixed{
        YubiKeySlot(3000, 1), YubiKeySlot(2000, 1), YubiKeySlot(3000, 2), YubiKeySlot(2000, 2)};
    const QList<YubiKeySlot> expectedMixed{YubiKeySlot(2000, 2), YubiKeySlot(3000, 2)};
    QCOMPARE(YubiKey::backupSlots(original, availableMixed), expectedMixed);

    // Duplicates are removed
    const QList<YubiKeySlot> availableDuplicates{YubiKeySlot(2000, 2), YubiKeySlot(2000, 2)};
    QCOMPARE(YubiKey::backupSlots(original, availableDuplicates), QList<YubiKeySlot>{YubiKeySlot(2000, 2)});
}

void TestKeys::testChallengeResponseKeySlotUpdate()
{
    auto crKey = QSharedPointer<ChallengeResponseKey>::create(YubiKeySlot(1000, 2));
    crKey->setSlotData(YubiKeySlot(2000, 1));
    QCOMPARE(crKey->slotData(), YubiKeySlot(2000, 1));

    auto compositeKey = QSharedPointer<CompositeKey>::create();
    compositeKey->addChallengeResponseKey(crKey);
    auto data = compositeKey->serialize();

    auto compositeKeyDeserialized = QSharedPointer<CompositeKey>::create();
    compositeKeyDeserialized->deserialize(data);
    const auto& crKeys = compositeKeyDeserialized->challengeResponseKeys();
    QCOMPARE(crKeys.size(), 1);
    QCOMPARE(crKeys.first()->slotData(), YubiKeySlot(2000, 1));
}

namespace
{
    /**
     * Challenge-response key with simulated hardware keys, to test unlocking with backup keys.
     */
    class FakeHardwareKey : public ChallengeResponseKey
    {
    public:
        using ChallengeResponseKey::ChallengeResponseKey;

        bool challenge(const QByteArray&) override
        {
            challenged.append(slotData());
            if (failing.contains(slotData())) {
                setLastResult(YubiKey::ChallengeResult::YCR_ERROR);
                setError("Hardware key error");
                return false;
            }
            if (!connected.contains(slotData())) {
                setLastResult(YubiKey::ChallengeResult::YCR_KEYNOTFOUND);
                setError("Hardware key not found");
                return false;
            }
            setLastResult(YubiKey::ChallengeResult::YCR_SUCCESS);
            return true;
        }

        /**
         * Simulate a database unlock: challenge this key and only succeed if its slot holds the right secret.
         */
        bool unlock(QString& unlockError)
        {
            if (!challenge({})) {
                unlockError = error();
                return false;
            }
            if (!sameSecret.contains(slotData())) {
                unlockError = "Invalid credentials";
                return false;
            }
            return true;
        }

        // Slots holding the secret of the database
        QList<YubiKeySlot> sameSecret;
        // Slots of the connected hardware keys
        QList<YubiKeySlot> connected;
        // Slots detected by the last scan, they may differ from the connected slots
        QList<YubiKeySlot> detected;
        // Connected slots that fail to respond (e.g., touch timeout)
        QList<YubiKeySlot> failing;
        // Slots in the order they were challenged
        QList<YubiKeySlot> challenged;
        int rescans = 0;

    protected:
        bool isDetected(const YubiKeySlot& slot) override
        {
            return detected.contains(slot);
        }

        QList<YubiKeySlot> findBackupSlots(const YubiKeySlot& slot, bool rescan) override
        {
            if (rescan) {
                ++rescans;
                detected = connected;
            }
            return YubiKey::backupSlots(slot, detected);
        }
    };
} // namespace

void TestKeys::testBackupKeyUnlockSucceeds()
{
    // A successful unlock does not change the key or try the connected backup key
    FakeHardwareKey crKey(YubiKeySlot(1000, 2));
    crKey.connected = {YubiKeySlot(1000, 2), YubiKeySlot(2000, 2)};
    crKey.detected = crKey.connected;
    int unlockCalls = 0;
    QString error = "Original error";
    QVERIFY(crKey.unlockWithBackupKeys(
        [&] {
            ++unlockCalls;
            return true;
        },
        error));
    QCOMPARE(unlockCalls, 1);
    QCOMPARE(error, QString("Original error"));
    QCOMPARE(crKey.slotData(), YubiKeySlot(1000, 2));
}

void TestKeys::testBackupKeyNoRetryWithoutMissingKey()
{
    // The key was never challenged, so the failure is unrelated to a missing hardware key
    FakeHardwareKey crKey(YubiKeySlot(1000, 2));
    crKey.connected = {YubiKeySlot(1000, 2), YubiKeySlot(2000, 2)};
    crKey.detected = crKey.connected;
    int unlockCalls = 0;
    QString error = "Original error";
    QVERIFY(!crKey.unlockWithBackupKeys(
        [&] {
            ++unlockCalls;
            return false;
        },
        error));
    QCOMPARE(unlockCalls, 1);
    QCOMPARE(error, QString("Original error"));
    QCOMPARE(crKey.slotData(), YubiKeySlot(1000, 2));
}

void TestKeys::testBackupKeyFallback()
{
    QFETCH(QList<YubiKeySlot>, detected);
    QFETCH(QList<YubiKeySlot>, connected);
    QFETCH(QList<YubiKeySlot>, failing);
    QFETCH(bool, unlocked);
    QFETCH(QList<YubiKeySlot>, challenged);
    QFETCH(YubiKeySlot, slot);
    QFETCH(int, rescans);
    QFETCH(QString, error);

    FakeHardwareKey crKey(YubiKeySlot(1000, 2));
    crKey.sameSecret = {YubiKeySlot(1000, 2), YubiKeySlot(2000, 2)};
    crKey.detected = detected;
    crKey.connected = connected;
    crKey.failing = failing;

    QString unlockError;
    QCOMPARE(crKey.unlockWithBackupKeys([&] { return crKey.unlock(unlockError); }, unlockError), unlocked);
    QCOMPARE(crKey.challenged, challenged);
    QCOMPARE(crKey.slotData(), slot);
    QCOMPARE(crKey.rescans, rescans);
    if (!unlocked) {
        QCOMPARE(unlockError, error);
    }
}

void TestKeys::testBackupKeyFallback_data()
{
    const YubiKeySlot original(1000, 2);
    const YubiKeySlot backup(2000, 2); // Same secret as the original
    const YubiKeySlot other(3000, 2); // Different secret
    const YubiKeySlot otherFirst(1500, 2); // Different secret, tried before the backup
    const QString wrongResponse("Could not unlock with any connected hardware key. Connect the hardware key with "
                                "serial number 1000 or unlock with your full credentials.");
    using Slots = QList<YubiKeySlot>;

    QTest::addColumn<Slots>("detected");
    QTest::addColumn<Slots>("connected");
    QTest::addColumn<Slots>("failing");
    QTest::addColumn<bool>("unlocked");
    QTest::addColumn<Slots>("challenged");
    QTest::addColumn<YubiKeySlot>("slot");
    QTest::addColumn<int>("rescans");
    QTest::addColumn<QString>("error");

    // clang-format off
    QTest::newRow("Backup found by rescan after missing original")
        << Slots{} << Slots{backup} << Slots{} << true << Slots{original, backup} << backup << 1 << QString();
    QTest::newRow("Detected backup tried first")
        << Slots{backup} << Slots{backup} << Slots{} << true << Slots{backup} << backup << 0 << QString();
    QTest::newRow("Backup disconnected after scan")
        << Slots{other} << Slots{backup} << Slots{} << true << Slots{other, backup} << backup << 1 << QString();
    QTest::newRow("No backup connected")
        << Slots{} << Slots{} << Slots{} << false << Slots{original} << original << 1
        << QString("Hardware key not found");
    QTest::newRow("Wrong backup after missing original")
        << Slots{} << Slots{other} << Slots{} << false << Slots{original, other} << original << 1 << wrongResponse;
    QTest::newRow("Wrong backup tried first")
        << Slots{other} << Slots{other} << Slots{} << false << Slots{other, original} << original << 0 << wrongResponse;
    QTest::newRow("Stop at backup error")
        << Slots{backup, other} << Slots{backup, other} << Slots{backup} << false << Slots{backup} << original << 0
        << QString("Hardware key error");
    QTest::newRow("No backups after original error")
        << Slots{original, backup} << Slots{original, backup} << Slots{original} << false << Slots{original}
        << original << 0 << QString("Hardware key error");
    QTest::newRow("Original disconnected after scan")
        << Slots{original, backup} << Slots{backup} << Slots{} << true << Slots{original, backup} << backup << 0
        << QString();
    QTest::newRow("Wrong backup tried before right backup")
        << Slots{otherFirst, backup} << Slots{otherFirst, backup} << Slots{} << true << Slots{otherFirst, backup}
        << backup << 0 << QString();
    QTest::newRow("Right backup not detected yet")
        << Slots{other} << Slots{other, backup} << Slots{} << false << Slots{other, original} << original << 0
        << wrongResponse;
    // clang-format on
}
