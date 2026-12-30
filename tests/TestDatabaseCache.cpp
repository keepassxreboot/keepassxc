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

#include "TestDatabaseCache.h"

#include <QFileInfo>
#include <QStandardPaths>
#include <QTest>

#include "config-keepassx-tests.h"
#include "core/Config.h"
#include "core/Database.h"
#include "core/DatabaseCache.h"
#include "core/Metadata.h"
#include "crypto/Crypto.h"
#include "keys/PasswordKey.h"
#include "util/TemporaryFile.h"

QTEST_GUILESS_MAIN(TestDatabaseCache)

namespace
{
    QSharedPointer<CompositeKey> testKey()
    {
        auto key = QSharedPointer<CompositeKey>::create();
        key->addKey(QSharedPointer<PasswordKey>::create("a"));
        return key;
    }

    QByteArray readFile(const QString& path)
    {
        QFile file(path);
        return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
    }
} // namespace

void TestDatabaseCache::initTestCase()
{
    // Never touch the local copies of the current user
    QStandardPaths::setTestModeEnabled(true);
    QVERIFY(Crypto::init());

    const auto configFile = TemporaryFile::createTempConfigFile();
    Config::createConfigFromFile(configFile, configFile);
}

void TestDatabaseCache::init()
{
    m_dir.reset(new QTemporaryDir());
    QVERIFY(m_dir->isValid());
    m_dbPath = m_dir->filePath("Network.kdbx");
    QVERIFY(QFile::copy(QStringLiteral(KEEPASSX_TEST_DATA_DIR "/NewDatabase.kdbx"), m_dbPath));
    QVERIFY(QFile::setPermissions(m_dbPath, QFile::ReadOwner | QFile::WriteOwner));
}

void TestDatabaseCache::cleanup()
{
    QVERIFY(DatabaseCache::setEnabled(m_dbPath, false));
    m_dir.reset();
}

void TestDatabaseCache::testDisabledByDefault()
{
    QVERIFY(!DatabaseCache::isEnabled(m_dbPath));
    QVERIFY(!DatabaseCache::isEnabled({}));
    QVERIFY(!DatabaseCache::hasCopy(m_dbPath));

    QFile::remove(m_dbPath);
    QVERIFY(!DatabaseCache::shouldUseCopy(m_dbPath));
}

void TestDatabaseCache::testUpdate()
{
    QVERIFY(DatabaseCache::setEnabled(m_dbPath, true));
    QVERIFY(DatabaseCache::isEnabled(m_dbPath));
    QVERIFY(!DatabaseCache::hasCopy(m_dbPath));

    Database db;
    QVERIFY(db.open(m_dbPath, testKey()));
    QString error;
    QVERIFY2(DatabaseCache::update(db, &error), qPrintable(error));
    QVERIFY(DatabaseCache::hasCopy(m_dbPath));
    const auto copyPath = DatabaseCache::copyPath(m_dbPath);
    QCOMPARE(readFile(copyPath), readFile(m_dbPath));
#ifndef Q_OS_WIN
    const auto otherPermissions = QFile::ReadGroup | QFile::WriteGroup | QFile::ReadOther | QFile::WriteOther;
    QVERIFY(!(QFileInfo(copyPath).permissions() & otherPermissions));
#endif

    // The copy follows changes to the database
    const auto oldData = readFile(copyPath);
    db.metadata()->setName("Changed");
    QVERIFY(db.save());
    QVERIFY(DatabaseCache::update(db));
    QVERIFY(readFile(copyPath) != oldData);
    QCOMPARE(readFile(copyPath), readFile(m_dbPath));
}

void TestDatabaseCache::testUpdateFailureKeepsCopy()
{
    QVERIFY(DatabaseCache::setEnabled(m_dbPath, true));
    Database db;
    QVERIFY(db.open(m_dbPath, testKey()));
    QVERIFY(DatabaseCache::update(db));
    const auto data = readFile(DatabaseCache::copyPath(m_dbPath));

    // File contents that were not opened or saved by us must not replace the copy
    QFile file(m_dbPath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(QByteArray(4096, 'x'));
    file.close();
    QString error;
    QVERIFY(!DatabaseCache::update(db, &error));
    QVERIFY(!error.isEmpty());
    QCOMPARE(readFile(DatabaseCache::copyPath(m_dbPath)), data);

    // Neither must an unavailable file
    QVERIFY(QFile::remove(m_dbPath));
    QVERIFY(!DatabaseCache::update(db));
    QCOMPARE(readFile(DatabaseCache::copyPath(m_dbPath)), data);
}

void TestDatabaseCache::testDisableRemovesCopy()
{
    QVERIFY(DatabaseCache::setEnabled(m_dbPath, true));
    Database db;
    QVERIFY(db.open(m_dbPath, testKey()));
    QVERIFY(DatabaseCache::update(db));
    const auto copyPath = DatabaseCache::copyPath(m_dbPath);
    QVERIFY(QFile::exists(copyPath));

    QVERIFY(DatabaseCache::setEnabled(m_dbPath, false));
    QVERIFY(!DatabaseCache::isEnabled(m_dbPath));
    QVERIFY(!QFile::exists(copyPath));
    QVERIFY(QFile::exists(m_dbPath));
}

void TestDatabaseCache::testShouldUseCopy()
{
    QVERIFY(DatabaseCache::setEnabled(m_dbPath, true));
    Database db;
    QVERIFY(db.open(m_dbPath, testKey()));
    QVERIFY(DatabaseCache::update(db));
    QVERIFY(!DatabaseCache::shouldUseCopy(m_dbPath));

    QVERIFY(QFile::rename(m_dbPath, m_dbPath + ".offline"));
    QVERIFY(DatabaseCache::shouldUseCopy(m_dbPath));

    QVERIFY(QFile::rename(m_dbPath + ".offline", m_dbPath));
    QVERIFY(!DatabaseCache::shouldUseCopy(m_dbPath));
}

void TestDatabaseCache::testOpenLocalCopy()
{
    const auto copyPath = m_dir->filePath("Copy.kdbx");
    QVERIFY(QFile::rename(m_dbPath, copyPath));
    const auto data = readFile(copyPath);

    Database db;
    QVERIFY(db.openLocalCopy(copyPath, m_dbPath, testKey()));
    QVERIFY(db.isReadOnly());
    QCOMPARE(db.filePath(), m_dbPath);

    // The original must not be written, even if it is available again
    db.metadata()->setName("Changed");
    QString error;
    QVERIFY(!db.save(Database::Atomic, {}, &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(db.isModified());
    QVERIFY(!QFile::exists(m_dbPath));
    QVERIFY(QFile::copy(copyPath, m_dbPath));
    QVERIFY(!db.save());
    QCOMPARE(readFile(m_dbPath), data);
    QCOMPARE(readFile(copyPath), data);

    // Saving to a different location makes the database writable, but still protects the original
    const auto newPath = m_dir->filePath("New.kdbx");
    QVERIFY(db.saveAs(newPath));
    QVERIFY(!db.isReadOnly());
    QCOMPARE(db.filePath(), newPath);
    db.metadata()->setName("Changed again");
    QVERIFY(db.save());
    QVERIFY(!db.saveAs(m_dbPath));
    QCOMPARE(readFile(m_dbPath), data);
}
