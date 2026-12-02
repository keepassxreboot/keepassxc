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

#include "TestDatabaseSaver.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include "config-keepassx-tests.h"
#include "core/Config.h"
#include "core/Database.h"
#include "core/DatabaseSaver.h"
#include "core/Metadata.h"
#include "crypto/Crypto.h"
#include "keys/PasswordKey.h"
#include "util/TemporaryFile.h"

QTEST_GUILESS_MAIN(TestDatabaseSaver)

static QString dbFileName = QStringLiteral(KEEPASSX_TEST_DATA_DIR).append("/NewDatabase.kdbx");

void TestDatabaseSaver::initTestCase()
{
    QVERIFY(Crypto::init());
    QLocale::setDefault(QLocale::c());
}

void TestDatabaseSaver::init()
{
    // Every test starts from the default settings
    Config::createConfigFromFile(TemporaryFile::createTempConfigFile(), {});
}

QSharedPointer<Database> TestDatabaseSaver::openDatabase(const QString& filePath)
{
    auto db = QSharedPointer<Database>::create();
    auto key = QSharedPointer<CompositeKey>::create();
    key->addKey(QSharedPointer<PasswordKey>::create("a"));
    if (!db->open(filePath, key)) {
        return {};
    }
    return db;
}

void TestDatabaseSaver::testWrite()
{
    TemporaryFile tempFile;
    QVERIFY(tempFile.copyFromFile(dbFileName));
    auto db = openDatabase(tempFile.fileName());
    QVERIFY(db);

    DatabaseSaver saver;
    saver.setDatabase(db);
    QSignalSpy started(&saver, &DatabaseSaver::writeStarted);
    QSignalSpy finished(&saver, &DatabaseSaver::writeFinished);
    QString error;

    // Safe saves
    db->metadata()->setName("test");
    QVERIFY(db->isModified());
    QVERIFY2(saver.write(error), error.toLatin1());
    QVERIFY(!db->isModified());

    // Temp-file saves
    config()->set(Config::UseAtomicSaves, false);
    db->metadata()->setName("test2");
    QVERIFY2(saver.write(error), error.toLatin1());
    QVERIFY(!db->isModified());

    // Direct-write saves
    config()->set(Config::UseDirectWriteSaves, true);
    db->metadata()->setName("test3");
    QVERIFY2(saver.write(error), error.toLatin1());
    QVERIFY(!db->isModified());

    QCOMPARE(started.count(), 3);
    QCOMPARE(finished.count(), 3);

    auto saved = openDatabase(tempFile.fileName());
    QVERIFY(saved);
    QCOMPARE(saved->metadata()->name(), QString("test3"));
}

void TestDatabaseSaver::testWriteBackup()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto filePath = dir.filePath("Passwords.kdbx");
    QVERIFY(QFile::copy(dbFileName, filePath));
    QVERIFY(QFile::setPermissions(filePath, QFile::ReadUser | QFile::WriteUser));
    auto db = openDatabase(filePath);
    QVERIFY(db);

    DatabaseSaver saver;
    saver.setDatabase(db);
    QString error;

    // No backup unless configured
    db->metadata()->setName("test");
    QVERIFY2(saver.write(error), error.toLatin1());
    QCOMPARE(QDir(dir.path()).entryList(QDir::Files).size(), 1);

    // The default pattern is relative to the database
    config()->set(Config::BackupBeforeSave, true);
    db->metadata()->setName("test2");
    QVERIFY2(saver.write(error), error.toLatin1());
    QVERIFY(QFile::exists(dir.filePath("Passwords.old.kdbx")));

    // An empty pattern falls back to the default one
    QVERIFY(QFile::remove(dir.filePath("Passwords.old.kdbx")));
    config()->set(Config::BackupFilePathPattern, QString());
    db->metadata()->setName("test3");
    QVERIFY2(saver.write(error), error.toLatin1());
    QVERIFY(QFile::exists(dir.filePath("Passwords.old.kdbx")));

    // The backup is the file as it was before the save
    auto backup = openDatabase(dir.filePath("Passwords.old.kdbx"));
    QVERIFY(backup);
    QCOMPARE(backup->metadata()->name(), QString("test2"));
}

void TestDatabaseSaver::testWriteAs()
{
    TemporaryFile tempFile;
    QVERIFY(tempFile.copyFromFile(dbFileName));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto db = openDatabase(tempFile.fileName());
    QVERIFY(db);

    DatabaseSaver saver;
    saver.setDatabase(db);
    QString error;

    const auto newFilePath = dir.filePath("Other.kdbx");
    db->metadata()->setName("test");
    QVERIFY2(saver.write(error, newFilePath), error.toLatin1());
    QVERIFY(!db->isModified());
    QCOMPARE(db->filePath(), newFilePath);
    QVERIFY(QFile::exists(newFilePath));
}

void TestDatabaseSaver::testWriteCopy()
{
    TemporaryFile tempFile;
    QVERIFY(tempFile.copyFromFile(dbFileName));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto db = openDatabase(tempFile.fileName());
    QVERIFY(db);
    const auto filePath = db->filePath();

    DatabaseSaver saver;
    saver.setDatabase(db);
    QSignalSpy started(&saver, &DatabaseSaver::writeStarted);
    QString error;

    // An unmodified database stays unmodified
    QVERIFY2(saver.writeCopy(dir.filePath("Copy.kdbx"), error), error.toLatin1());
    QVERIFY(QFile::exists(dir.filePath("Copy.kdbx")));
    QCOMPARE(db->filePath(), filePath);
    QVERIFY(!db->isModified());

    // A modified one keeps its unsaved changes, and the copy has them
    db->metadata()->setName("test");
    QVERIFY2(saver.writeCopy(dir.filePath("Copy2.kdbx"), error), error.toLatin1());
    QCOMPARE(db->filePath(), filePath);
    QVERIFY(db->isModified());
    auto copy = openDatabase(dir.filePath("Copy2.kdbx"));
    QVERIFY(copy);
    QCOMPARE(copy->metadata()->name(), QString("test"));

    // A failed copy changes nothing either
    QVERIFY(!saver.writeCopy(dir.filePath("missing/Copy.kdbx"), error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(db->filePath(), filePath);
    QVERIFY(db->isModified());

    QCOMPARE(started.count(), 0);
}

void TestDatabaseSaver::testFailedSaves()
{
    TemporaryFile tempFile;
    QVERIFY(tempFile.copyFromFile(dbFileName));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    auto db = openDatabase(tempFile.fileName());
    QVERIFY(db);
    const auto filePath = db->filePath();

    DatabaseSaver saver;
    saver.setDatabase(db);
    QString error;

    // A save that works leaves nothing behind
    db->metadata()->setName("test");
    QVERIFY2(saver.save(error), error.toLatin1());
    QVERIFY(!saver.safeSavesKeepFailing());
    QVERIFY(!saver.isAutoSaveBlocked());

    // Saving to a folder that does not exist fails
    db->setFilePath(dir.filePath("missing/Passwords.kdbx"));
    db->metadata()->setName("test2");
    QVERIFY(!saver.save(error));
    QVERIFY(!error.isEmpty());
    QVERIFY(saver.isAutoSaveBlocked());
    QVERIFY(!saver.save(error));
    QVERIFY(!saver.safeSavesKeepFailing());
    QVERIFY(!saver.save(error));
    QVERIFY(saver.safeSavesKeepFailing());

    // Only safe saves are worth disabling
    config()->set(Config::UseAtomicSaves, false);
    QVERIFY(!saver.safeSavesKeepFailing());
    config()->set(Config::UseAtomicSaves, true);
    QVERIFY(saver.safeSavesKeepFailing());

    saver.resetFailedSaves();
    QVERIFY(!saver.safeSavesKeepFailing());

    // A save that works starts the count again
    QVERIFY(!saver.save(error));
    QVERIFY(!saver.save(error));
    db->setFilePath(filePath);
    QVERIFY2(saver.save(error), error.toLatin1());
    QVERIFY(!saver.isAutoSaveBlocked());
    db->setFilePath(dir.filePath("missing/Passwords.kdbx"));
    QVERIFY(!saver.save(error));
    QVERIFY(!saver.safeSavesKeepFailing());
}

void TestDatabaseSaver::testAutoSave()
{
    TemporaryFile tempFile;
    QVERIFY(tempFile.copyFromFile(dbFileName));
    auto db = openDatabase(tempFile.fileName());
    QVERIFY(db);

    DatabaseSaver saver;
    saver.setDatabase(db);
    QSignalSpy requested(&saver, &DatabaseSaver::autoSaveRequested);

    config()->set(Config::AutoSaveAfterEveryChange, true);
    saver.databaseModified();
    QCOMPARE(requested.count(), 1);

    // Blocked once, then reset
    saver.setAutoSaveBlocked(true);
    saver.databaseModified();
    QCOMPARE(requested.count(), 1);
    QVERIFY(!saver.isAutoSaveBlocked());
    saver.databaseModified();
    QCOMPARE(requested.count(), 2);

    // Nothing is requested unless configured, and the block is reset all the same
    config()->set(Config::AutoSaveAfterEveryChange, false);
    saver.databaseModified();
    QCOMPARE(requested.count(), 2);
    saver.setAutoSaveBlocked(true);
    saver.databaseModified();
    QVERIFY(!saver.isAutoSaveBlocked());
    QCOMPARE(requested.count(), 2);
}

void TestDatabaseSaver::testAutoSaveDelay()
{
    TemporaryFile tempFile;
    QVERIFY(tempFile.copyFromFile(dbFileName));
    auto db = openDatabase(tempFile.fileName());
    QVERIFY(db);
    db->metadata()->setAutosaveDelayMin(5);

    DatabaseSaver saver;
    saver.setDatabase(db);
    QSignalSpy requested(&saver, &DatabaseSaver::autoSaveRequested);
    config()->set(Config::AutoSaveAfterEveryChange, true);

    // The save waits for the delay of the database
    saver.databaseModified();
    QCOMPARE(requested.count(), 0);
    saver.triggerAutoSaveTimer();
    QCOMPARE(requested.count(), 1);

    // A block set while waiting is spent by the delayed save
    saver.databaseModified();
    saver.setAutoSaveBlocked(true);
    saver.triggerAutoSaveTimer();
    QCOMPARE(requested.count(), 1);
    QVERIFY(!saver.isAutoSaveBlocked());

    // Autosave disabled while waiting
    saver.databaseModified();
    config()->set(Config::AutoSaveAfterEveryChange, false);
    saver.triggerAutoSaveTimer();
    QCOMPARE(requested.count(), 1);

    // A save ends the wait
    config()->set(Config::AutoSaveAfterEveryChange, true);
    saver.databaseModified();
    QString error;
    QVERIFY2(saver.save(error), error.toLatin1());
    QTest::qWait(50);
    QCOMPARE(requested.count(), 1);
}
