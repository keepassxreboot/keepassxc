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

#include "TestAutoOpen.h"

#include <QTemporaryDir>
#include <QTest>
#include <QUrl>

#include "core/AutoOpen.h"
#include "core/Clock.h"
#include "core/Database.h"
#include "core/Entry.h"
#include "core/Group.h"
#include "crypto/Crypto.h"

QTEST_GUILESS_MAIN(TestAutoOpen)

namespace
{
    Entry* addEntry(Group* group, const QString& title, const QString& url, const QString& password)
    {
        auto* entry = new Entry();
        entry->setGroup(group);
        entry->setUuid(QUuid::createUuid());
        entry->setTitle(title);
        entry->setUrl(url);
        entry->setPassword(password);
        return entry;
    }

    bool touch(const QString& filePath)
    {
        QFile file(filePath);
        return file.open(QIODevice::WriteOnly) && file.write("x") == 1;
    }
} // namespace

void TestAutoOpen::initTestCase()
{
    QVERIFY(Crypto::init());
}

void TestAutoOpen::testMatchesDevice_data()
{
    QTest::addColumn<QString>("ifDevice");
    QTest::addColumn<bool>("matches");

    QTest::newRow("No restriction") << "" << true;
    QTest::newRow("Named") << "laptop" << true;
    QTest::newRow("Named, other case") << "LAPTOP" << true;
    QTest::newRow("Another one named") << "desktop" << false;
    QTest::newRow("Named in a list") << "desktop, laptop ,server" << true;
    QTest::newRow("Not in the list") << "desktop,server" << false;
    QTest::newRow("Excluded") << "!laptop" << false;
    QTest::newRow("Another one excluded") << "!desktop" << true;
    QTest::newRow("Excluded after being named") << "laptop,!laptop" << false;
    QTest::newRow("Excluded in a list of exclusions") << "!desktop, !laptop" << false;
    QTest::newRow("Named and another one excluded") << "laptop,!desktop" << true;
    QTest::newRow("Only separators") << " , " << false;
}

void TestAutoOpen::testMatchesDevice()
{
    QFETCH(QString, ifDevice);
    QFETCH(bool, matches);
    QCOMPARE(AutoOpen::matchesDevice(ifDevice, "laptop"), matches);
}

void TestAutoOpen::testEntries()
{
    Database db;
    QVERIFY(AutoOpen::entries(&db, "laptop").isEmpty());
    QVERIFY(AutoOpen::entries(nullptr, "laptop").isEmpty());

    // Entries elsewhere are not opened
    addEntry(db.rootGroup(), "Root", "other.kdbx", "secret");
    auto* nested = new Group();
    nested->setParent(db.rootGroup());
    nested->setName("Nested");
    auto* notTopLevel = new Group();
    notTopLevel->setParent(nested);
    notTopLevel->setName("AutoOpen");
    addEntry(notTopLevel, "Nested", "other.kdbx", "secret");
    QVERIFY(AutoOpen::entries(&db, "laptop").isEmpty());

    auto* group = new Group();
    group->setParent(db.rootGroup());
    group->setName("AutoOpen");

    auto* plain = addEntry(group, "Plain", "plain.kdbx", "secret");
    addEntry(group, "No URL", "", "secret");
    addEntry(group, "No credentials", "nocredentials.kdbx", "");
    auto* keyFileOnly = addEntry(group, "Key file only", "keyfile.kdbx", "");
    keyFileOnly->setUsername("database.key");
    auto* here = addEntry(group, "Here", "here.kdbx", "secret");
    here->attributes()->set("IfDevice", "laptop");
    auto* elsewhere = addEntry(group, "Elsewhere", "elsewhere.kdbx", "secret");
    elsewhere->attributes()->set("IfDevice", "desktop");
    auto* notHere = addEntry(group, "Not here", "nothere.kdbx", "secret");
    notHere->attributes()->set("IfDevice", "!laptop");
    auto* expired = addEntry(group, "Expired", "expired.kdbx", "secret");
    expired->setExpires(true);
    expired->setExpiryTime(Clock::currentDateTimeUtc().addDays(-1));
    auto* expiresLater = addEntry(group, "Expires later", "later.kdbx", "secret");
    expiresLater->setExpires(true);
    expiresLater->setExpiryTime(Clock::currentDateTimeUtc().addDays(1));

    QCOMPARE(AutoOpen::entries(&db, "laptop"), QList<const Entry*>({plain, keyFileOnly, here, expiresLater}));
    QCOMPARE(AutoOpen::entries(&db, "desktop"),
             QList<const Entry*>({plain, keyFileOnly, elsewhere, notHere, expiresLater}));
}

void TestAutoOpen::testResolve()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkdir("keys"));
    const auto root = QFileInfo(dir.path()).canonicalFilePath();
    const auto owner = root + "/owner.kdbx";
    const auto other = root + "/other.kdbx";
    const auto keyFile = root + "/keys/other.key";
    QVERIFY(touch(other));
    QVERIFY(touch(keyFile));

    Database db;
    auto* entry = addEntry(db.rootGroup(), "Other", "other.kdbx", "secret");

    // Relative to the folder of the database the entry is in
    auto target = AutoOpen::resolve(entry, owner);
    QVERIFY(target.isValid());
    QCOMPARE(target.databasePath, other);
    QCOMPARE(target.databaseUrl, QString("other.kdbx"));
    QCOMPARE(target.password, QString("secret"));
    QVERIFY(target.keyFilePath.isEmpty());

    entry->setUsername("keys/other.key");
    target = AutoOpen::resolve(entry, owner);
    QCOMPARE(target.databasePath, other);
    QCOMPARE(target.keyFilePath, keyFile);

    // Absolute paths, kdbx:// and file:// URLs
    entry->setUrl(other);
    entry->setUsername(keyFile);
    target = AutoOpen::resolve(entry, owner);
    QCOMPARE(target.databasePath, other);
    QCOMPARE(target.keyFilePath, keyFile);

    entry->setUrl("kdbx://other.kdbx");
    target = AutoOpen::resolve(entry, owner);
    QCOMPARE(target.databasePath, other);
    QCOMPARE(target.databaseUrl, QString("other.kdbx"));

    entry->setUrl(QUrl::fromLocalFile(other).toString());
    entry->setUsername(QUrl::fromLocalFile(keyFile).toString());
    target = AutoOpen::resolve(entry, owner);
    QCOMPARE(target.databasePath, other);
    QCOMPARE(target.keyFilePath, keyFile);

    // Placeholders are resolved
    entry->setTitle("other");
    entry->setUrl("{TITLE}.kdbx");
    entry->setUsername("keys/{TITLE}.key");
    entry->setPassword("{TITLE}-secret");
    target = AutoOpen::resolve(entry, owner);
    QCOMPARE(target.databasePath, other);
    QCOMPARE(target.keyFilePath, keyFile);
    QCOMPARE(target.password, QString("other-secret"));
}

void TestAutoOpen::testResolveMissingFiles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto root = QFileInfo(dir.path()).canonicalFilePath();
    const auto owner = root + "/owner.kdbx";
    QVERIFY(touch(root + "/other.kdbx"));

    Database db;
    auto* entry = addEntry(db.rootGroup(), "Missing", "missing.kdbx", "secret");

    // No such database: nothing to open, and what the entry names is kept for the error message
    auto target = AutoOpen::resolve(entry, owner);
    QVERIFY(!target.isValid());
    QVERIFY(target.databasePath.isEmpty());
    QCOMPARE(target.databaseUrl, QString("missing.kdbx"));

    // A folder is not a database
    entry->setUrl(root);
    QVERIFY(!AutoOpen::resolve(entry, owner).isValid());

    // A key file that does not exist is left out; the database is still opened
    entry->setUrl("other.kdbx");
    entry->setUsername("missing.key");
    target = AutoOpen::resolve(entry, owner);
    QVERIFY(target.isValid());
    QVERIFY(target.keyFilePath.isEmpty());
}
