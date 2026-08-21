/*
 *  Copyright (C) 2026 KeePassXC Team <team@keepassxc.org>
 *  Copyright (C) 2019 Aetf <aetf@unlimitedcodeworks.xyz>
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

#include "TestGuiFdoSecrets.h"

#include "fdosecrets/ClientAuth.h"
#include "fdosecrets/FdoSecretsPlugin.h"
#include "fdosecrets/FdoSecretsSettings.h"
#include "fdosecrets/objects/Collection.h"
#include "fdosecrets/objects/Item.h"
#include "fdosecrets/objects/Service.h"
#include "fdosecrets/objects/SessionCipher.h"
#include "fdosecrets/widgets/AccessControlDialog.h"
#include "fdosecrets/widgets/ClientAuthModels.h"
#include "fdosecrets/widgets/ClientRecordDialog.h"
#include "fdosecrets/widgets/DatabaseSettingsWidgetFdoSecrets.h"
#include "fdosecrets/widgets/SettingsModels.h"
#include "gui/entry/EditEntryWidget.h"

#include "config-keepassx-tests.h"

#include "core/Clock.h"
#include "core/Entry.h"
#include "core/Global.h"
#include "core/Group.h"
#include "core/Tools.h"
#include "crypto/Crypto.h"
#include "gui/Application.h"
#include "gui/DatabaseTabWidget.h"
#include "gui/FileDialog.h"
#include "gui/MainWindow.h"
#include "gui/MessageBox.h"
#include "gui/PasswordWidget.h"
#include "gui/wizard/NewDatabaseWizard.h"
#include "util/FdoSecretsProxy.h"
#include "util/TemporaryFile.h"

#include "gui/MessageWidget.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QScreen>
#include <QSignalSpy>
#include <QTableView>
#include <QTemporaryDir>
#include <QTest>
#include <QTreeView>
#include <QTreeWidget>
#include <utility>

int main(int argc, char* argv[])
{
    QApplication::setAttribute(Qt::AA_EnableHighDpiScaling);
    QGuiApplication::setAttribute(Qt::AA_UseHighDpiPixmaps);
    Application app(argc, argv);
    app.setApplicationName("KeePassXC");
    app.setApplicationVersion(KEEPASSXC_VERSION);
    app.setQuitOnLastWindowClosed(false);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    app.applyTheme();
    TestGuiFdoSecrets tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}

#define DBUS_PATH_DEFAULT_ALIAS "/org/freedesktop/secrets/aliases/default"

// assert macros compatible with function having return values
#define VERIFY2_RET(statement, msg)                                                                                    \
    do {                                                                                                               \
        if (!QTest::qVerify(static_cast<bool>(statement), #statement, (msg), __FILE__, __LINE__))                      \
            return {};                                                                                                 \
    } while (false)

#define COMPARE_RET(actual, expected)                                                                                  \
    do {                                                                                                               \
        if (!QTest::qCompare(actual, expected, #actual, #expected, __FILE__, __LINE__))                                \
            return {};                                                                                                 \
    } while (false)

// by default use these with Qt macros
#define VERIFY QVERIFY
#define COMPARE QCOMPARE
#define VERIFY2 QVERIFY2

#define DBUS_COMPARE(actual, expected)                                                                                 \
    do {                                                                                                               \
        auto reply = (actual);                                                                                         \
        VERIFY2(reply.isValid(), reply.error().name().toLocal8Bit());                                                  \
        COMPARE(reply.value(), (expected));                                                                            \
    } while (false)

#define DBUS_VERIFY(stmt)                                                                                              \
    do {                                                                                                               \
        auto reply = (stmt);                                                                                           \
        VERIFY2(reply.isValid(), reply.error().name().toLocal8Bit());                                                  \
    } while (false)

#define DBUS_GET(var, stmt)                                                                                            \
    std::remove_cv<decltype((stmt).argumentAt<0>())>::type var;                                                        \
    do {                                                                                                               \
        const auto rep = (stmt);                                                                                       \
        VERIFY2(rep.isValid(), rep.error().name().toLocal8Bit());                                                      \
        var = rep.argumentAt<0>();                                                                                     \
    } while (false)

#define DBUS_GET2(name1, name2, stmt)                                                                                  \
    std::remove_cv<decltype((stmt).argumentAt<0>())>::type name1;                                                      \
    std::remove_cv<decltype((stmt).argumentAt<1>())>::type name2;                                                      \
    do {                                                                                                               \
        const auto rep = (stmt);                                                                                       \
        VERIFY2(rep.isValid(), rep.error().name().toLocal8Bit());                                                      \
        name1 = rep.argumentAt<0>();                                                                                   \
        name2 = rep.argumentAt<1>();                                                                                   \
    } while (false)

using namespace FdoSecrets;

class FakeClient : public DBusClient
{
public:
    explicit FakeClient(DBusMgr* dbus)
        : DBusClient(
              dbus,
              {QStringLiteral("local"), 0, true, {ProcInfo{0, 0, QStringLiteral("fake-client"), QString{}, QString{}}}})
    {
    }

    FakeClient(DBusMgr* dbus, FdoSecrets::PeerInfo info)
        : DBusClient(dbus, std::move(info))
    {
    }

    // the fake processes do not exist, so executable hashes are scripted
    QString exeHash(int depth, const QString& algo) override
    {
        return algo == FdoSecrets::DefaultExeHashAlgo ? hashes.value(depth) : QString();
    }

    QHash<int, QString> hashes;
};

// pretty print QDBusObjectPath in QCOMPARE
char* toString(const QDBusObjectPath& path)
{
    return QTest::toString("ObjectPath(" + path.path() + ")");
}

TestGuiFdoSecrets::TestGuiFdoSecrets() = default;
TestGuiFdoSecrets::~TestGuiFdoSecrets() = default;

void TestGuiFdoSecrets::initTestCase()
{
    VERIFY(Crypto::init());
    // Create temporary config file
    const auto configFile = TemporaryFile::createTempConfigFile();
    Config::createConfigFromFile(configFile, configFile);
    config()->set(Config::AutoSaveAfterEveryChange, false);
    config()->set(Config::AutoSaveOnExit, false);
    config()->set(Config::GUI_ShowTrayIcon, true);
    config()->set(Config::UpdateCheckMessageShown, true);
    // Disable quick unlock
    config()->set(Config::Security_QuickUnlock, false);
    // Disable secret service integration (activate within individual tests to test the plugin)
    FdoSecrets::settings()->setEnabled(false);
    // activate within individual tests
    FdoSecrets::settings()->setShowNotification(false);

    Application::bootstrap();

    m_mainWindow.reset(new MainWindow());
    m_tabWidget = m_mainWindow->findChild<DatabaseTabWidget*>("tabWidget");
    VERIFY(m_tabWidget);
    m_plugin = FdoSecretsPlugin::getPlugin();
    VERIFY(m_plugin);
    m_mainWindow->show();

    auto key = QByteArray::fromHex("e407997e8b918419cf851cf3345358fdf"
                                   "ffb9564a220ac9c3934efd277cea20d17"
                                   "467ecdc56e817f75ac39501f38a4a04ff"
                                   "64d627e16c09981c7ad876da255b61c8e"
                                   "6a8408236c2a4523cfe6961c26dbdfc77"
                                   "c1a27a5b425ca71a019e829fae32c0b42"
                                   "0e1b3096b48bc2ce9ccab1d1ff13a5eb4"
                                   "b263cee30bdb1a57af9bfa93f");
    m_clientCipher.reset(new DhIetf1024Sha256Aes128CbcPkcs7(key));

    // Load the NewDatabase.kdbx file into temporary storage
    QFile sourceDbFile(QStringLiteral(KEEPASSX_TEST_DATA_DIR "/NewDatabase.kdbx"));
    VERIFY(sourceDbFile.open(QIODevice::ReadOnly));
    VERIFY(Tools::readAllFromDevice(&sourceDbFile, m_dbData));
    sourceDbFile.close();

    // set a fake dbus client all the time so we can freely access DBusMgr anywhere
    m_client.reset(new FakeClient(m_plugin->dbus().data()));
    m_plugin->dbus()->overrideClient(m_client);

    QLocale::setDefault(QLocale::c());
}

// Every test starts with opening the temp database
void TestGuiFdoSecrets::init()
{
    m_dbFile.reset(new TemporaryFile());
    // Write the temp storage to a temp database file for use in our tests
    VERIFY(m_dbFile->open());
    COMPARE(m_dbFile->write(m_dbData), static_cast<qint64>(m_dbData.size()));
    m_dbFile->close();

    // make sure window is activated or focus tests may fail
    m_mainWindow->activateWindow();
    processEvents();

    // open and unlock the database
    m_tabWidget->addDatabaseTab(m_dbFile->fileName(), false, "a");
    m_dbWidget = m_tabWidget->currentDatabaseWidget();
    m_db = m_dbWidget->database();

    // by default expose the root group
    FdoSecrets::settings()->setExposedGroup(m_db, m_db->rootGroup()->uuid());
    VERIFY(m_dbWidget->save());

    // enforce consistent default settings at the beginning
    FdoSecrets::settings()->setUnlockBeforeSearch(false);
    FdoSecrets::settings()->setShowNotification(false);
    FdoSecrets::settings()->setConfirmAccessItem(false);
    FdoSecrets::settings()->setEnabled(false);
}

// Every test ends with closing the temp database without saving
void TestGuiFdoSecrets::cleanup()
{
    // restore to default settings
    FdoSecrets::settings()->setUnlockBeforeSearch(false);
    FdoSecrets::settings()->setShowNotification(false);
    FdoSecrets::settings()->setConfirmAccessItem(false);
    FdoSecrets::settings()->setEnabled(false);
    if (m_plugin) {
        m_plugin->updateServiceState();
    }

    // DO NOT save the database
    for (int i = 0; i != m_tabWidget->count(); ++i) {
        m_tabWidget->databaseWidgetFromIndex(i)->database()->markAsClean();
    }

    // Close any dialogs
    while (auto w = QApplication::activeModalWidget()) {
        w->close();
    }

    VERIFY(m_tabWidget->closeAllDatabaseTabs());
    processEvents();

    if (m_dbFile) {
        m_dbFile->remove();
    }

    m_client->clearAuthorization();
    m_client.staticCast<FakeClient>()->hashes.clear();
    // in case a test overrode the calling client and failed before restoring it
    m_plugin->dbus()->overrideClient(m_client);
}

void TestGuiFdoSecrets::cleanupTestCase()
{
    m_plugin->dbus()->overrideClient({});
    if (m_dbFile) {
        m_dbFile->remove();
    }
}

void TestGuiFdoSecrets::testServiceEnable()
{
    QSignalSpy sigError(m_plugin, SIGNAL(error(QString)));
    VERIFY(sigError.isValid());

    QSignalSpy sigStarted(m_plugin, SIGNAL(secretServiceStarted()));
    VERIFY(sigStarted.isValid());

    // make sure no one else is holding the service
    VERIFY(!QDBusConnection::sessionBus().interface()->isServiceRegistered(DBUS_SERVICE_SECRET));

    // enable the service
    auto service = enableService();
    VERIFY(service);

    // service started without error
    VERIFY(sigError.isEmpty());
    COMPARE(sigStarted.size(), 1);

    processEvents();

    VERIFY(QDBusConnection::sessionBus().interface()->isServiceRegistered(DBUS_SERVICE_SECRET));

    // there will be one default collection
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    DBUS_COMPARE(coll->locked(), false);
    DBUS_COMPARE(coll->label(), m_db->metadata()->name());

    DBUS_COMPARE(coll->created(),
                 static_cast<qulonglong>(m_db->rootGroup()->timeInfo().creationTime().toMSecsSinceEpoch() / 1000));
    DBUS_COMPARE(
        coll->modified(),
        static_cast<qulonglong>(m_db->rootGroup()->timeInfo().lastModificationTime().toMSecsSinceEpoch() / 1000));
}

void TestGuiFdoSecrets::testServiceEnableNoExposedDatabase()
{
    // reset the exposed group and then enable the service
    FdoSecrets::settings()->setExposedGroup(m_db, {});
    auto service = enableService();
    VERIFY(service);

    // no collections
    DBUS_COMPARE(service->collections(), QList<QDBusObjectPath>{});
}

void TestGuiFdoSecrets::testServiceSearch()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);

    auto itemObj = m_plugin->dbus()->pathToObject<Item>(QDBusObjectPath(item->path()));
    VERIFY(itemObj);
    auto entry = itemObj->backend();
    VERIFY(entry);

    entry->attributes()->set("fdosecrets-test", "1");
    entry->attributes()->set("fdosecrets-test-protected", "2", true);
    const QString crazyKey = "_a:bc&-+'-e%12df_d";
    const QString crazyValue = "[v]al@-ue";
    entry->attributes()->set(crazyKey, crazyValue);

    // search by title
    {
        DBUS_GET2(unlocked, locked, service->SearchItems({{"Title", entry->title()}}));
        COMPARE(locked, {});
        COMPARE(unlocked, {QDBusObjectPath(item->path())});
    }

    // search by attribute
    {
        DBUS_GET2(unlocked, locked, service->SearchItems({{"fdosecrets-test", "1"}}));
        COMPARE(locked, {});
        COMPARE(unlocked, {QDBusObjectPath(item->path())});
    }
    {
        DBUS_GET2(unlocked, locked, service->SearchItems({{crazyKey, crazyValue}}));
        COMPARE(locked, {});
        COMPARE(unlocked, {QDBusObjectPath(item->path())});
    }

    // searching using empty terms returns nothing
    {
        DBUS_GET2(unlocked, locked, service->SearchItems({}));
        COMPARE(locked, {});
        COMPARE(unlocked, {});
    }

    // searching using protected attributes or password returns nothing
    {
        DBUS_GET2(unlocked, locked, service->SearchItems({{"Password", entry->password()}}));
        COMPARE(locked, {});
        COMPARE(unlocked, {});
    }
    {
        DBUS_GET2(unlocked, locked, service->SearchItems({{"fdosecrets-test-protected", "2"}}));
        COMPARE(locked, {});
        COMPARE(unlocked, {});
    }
}

void TestGuiFdoSecrets::testServiceSearchBlockingUnlock()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    auto entries = m_db->rootGroup()->entriesRecursive();
    VERIFY(!entries.isEmpty());
    // assumes the db is not empty
    auto title = entries.first()->title();

    // NOTE: entries are no longer valid after locking
    lockDatabaseInBackend();

    // when database is locked, nothing is returned
    FdoSecrets::settings()->setUnlockBeforeSearch(false);
    {
        DBUS_GET2(unlocked, locked, service->SearchItems({{"Title", title}}));
        COMPARE(locked, {});
        COMPARE(unlocked, {});
    }

    // when database is locked, nothing is returned
    FdoSecrets::settings()->setUnlockBeforeSearch(true);
    {
        // SearchItems will block because the blocking wait is implemented
        // using a local QEventLoop.
        // so we do a little trick here to get the return value back
        bool unlockDialogWorks = false;
        QTimer::singleShot(50, [&]() { unlockDialogWorks = driveUnlockDialog(); });

        DBUS_GET2(unlocked, locked, service->SearchItems({{"Title", title}}));
        VERIFY(unlockDialogWorks);
        COMPARE(locked, {});
        COMPARE(unlocked.size(), 1);
        auto item = getProxy<ItemProxy>(unlocked.first());
        DBUS_COMPARE(item->label(), title);
    }
}

void TestGuiFdoSecrets::testServiceSearchBlockingUnlockMultiple()
{
    // setup: two databases, both locked, one with exposed db, the other not.

    // add another database tab with a database with no exposed group
    // to avoid modify the original, copy to a temp file first
    QFile sourceDbFile(QStringLiteral(KEEPASSX_TEST_DATA_DIR "/NewDatabase2.kdbx"));
    QByteArray dbData;
    VERIFY(sourceDbFile.open(QIODevice::ReadOnly));
    VERIFY(Tools::readAllFromDevice(&sourceDbFile, dbData));
    sourceDbFile.close();

    QTemporaryFile anotherFile;
    VERIFY(anotherFile.open());
    COMPARE(anotherFile.write(dbData), static_cast<qint64>(dbData.size()));
    anotherFile.close();

    m_tabWidget->addDatabaseTab(anotherFile.fileName(), false);
    auto anotherWidget = m_tabWidget->currentDatabaseWidget();

    auto service = enableService();
    VERIFY(service);

    // when there are multiple locked databases,
    // repeatedly show the dialog until there is at least one unlocked collection
    FdoSecrets::settings()->setUnlockBeforeSearch(true);

    // when only unlocking the one with no exposed group, a second dialog is shown
    lockDatabaseInBackend();
    {
        bool unlockDialogWorks = false;
        QTimer::singleShot(50, [&]() {
            unlockDialogWorks = driveUnlockDialog(anotherWidget);
            QTimer::singleShot(50, [&]() { unlockDialogWorks &= driveUnlockDialog(); });
        });

        DBUS_GET2(unlocked, locked, service->SearchItems({{"Title", "Sample Entry"}}));
        VERIFY(unlockDialogWorks);
        COMPARE(locked, {});
        COMPARE(unlocked.size(), 1);
    }

    // when unlocking the one with exposed group, the other one remains locked
    lockDatabaseInBackend();
    {
        bool unlockDialogWorks = false;
        QTimer::singleShot(50, [&]() { unlockDialogWorks = driveUnlockDialog(m_dbWidget); });

        DBUS_GET2(unlocked, locked, service->SearchItems({{"Title", "Sample Entry"}}));
        VERIFY(unlockDialogWorks);
        COMPARE(locked, {});
        COMPARE(unlocked.size(), 1);
        VERIFY(anotherWidget->isLocked());
    }
}

void TestGuiFdoSecrets::testServiceSearchForce()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);

    auto itemObj = m_plugin->dbus()->pathToObject<Item>(QDBusObjectPath(item->path()));
    VERIFY(itemObj);
    auto entry = itemObj->backend();
    VERIFY(entry);

    // fdosecrets should still find the item even if searching is disabled
    entry->group()->setSearchingEnabled(Group::Disable);

    // search by title
    {
        DBUS_GET2(unlocked, locked, service->SearchItems({{"Title", entry->title()}}));
        COMPARE(locked, {});
        COMPARE(unlocked, {QDBusObjectPath(item->path())});
    }
}

void TestGuiFdoSecrets::testServiceUnlock()
{
    lockDatabaseInBackend();

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    QSignalSpy spyCollectionCreated(service.data(), SIGNAL(CollectionCreated(QDBusObjectPath)));
    VERIFY(spyCollectionCreated.isValid());
    QSignalSpy spyCollectionDeleted(service.data(), SIGNAL(CollectionDeleted(QDBusObjectPath)));
    VERIFY(spyCollectionDeleted.isValid());
    QSignalSpy spyCollectionChanged(service.data(), SIGNAL(CollectionChanged(QDBusObjectPath)));
    VERIFY(spyCollectionChanged.isValid());

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(coll->path())}));
    // nothing is unlocked immediately without user's action
    COMPARE(unlocked, {});

    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());

    // nothing is unlocked yet
    VERIFY(waitForSignal(spyPromptCompleted, 0));
    DBUS_COMPARE(coll->locked(), true);

    // show the prompt
    DBUS_VERIFY(prompt->Prompt(""));

    // still not unlocked before user action
    VERIFY(waitForSignal(spyPromptCompleted, 0));
    DBUS_COMPARE(coll->locked(), true);

    VERIFY(driveUnlockDialog());

    VERIFY(waitForSignal(spyPromptCompleted, 1));
    {
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.size(), 2);
        COMPARE(args.at(0).toBool(), false);
        COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {QDBusObjectPath(coll->path())});
    }

    // check unlocked *AFTER* the prompt signal
    DBUS_COMPARE(coll->locked(), false);

    VERIFY(waitForSignal(spyCollectionCreated, 0));
    QTRY_VERIFY(!spyCollectionChanged.isEmpty());
    for (const auto& args : spyCollectionChanged) {
        COMPARE(args.size(), 1);
        COMPARE(args.at(0).value<QDBusObjectPath>().path(), coll->path());
    }
    VERIFY(waitForSignal(spyCollectionDeleted, 0));
}

void TestGuiFdoSecrets::testServiceUnlockDatabaseConcurrent()
{
    lockDatabaseInBackend();

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(coll->path())}));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    // while the first prompt is running, another request come in
    DBUS_GET2(unlocked2, promptPath2, service->Unlock({QDBusObjectPath(coll->path())}));
    auto prompt2 = getProxy<PromptProxy>(promptPath2);
    VERIFY(prompt2);
    QSignalSpy spyPromptCompleted2(prompt2.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted2.isValid());
    DBUS_VERIFY(prompt2->Prompt(""));

    // there should be only one unlock dialog
    VERIFY(driveUnlockDialog());

    // both prompts should complete
    VERIFY(waitForSignal(spyPromptCompleted, 1));
    {
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.size(), 2);
        COMPARE(args.at(0).toBool(), false);
        COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {QDBusObjectPath(coll->path())});
    }
    VERIFY(waitForSignal(spyPromptCompleted2, 1));
    {
        auto args = spyPromptCompleted2.takeFirst();
        COMPARE(args.size(), 2);
        COMPARE(args.at(0).toBool(), false);
        COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {QDBusObjectPath(coll->path())});
    }

    // check unlocked *AFTER* prompt signal
    DBUS_COMPARE(coll->locked(), false);
}

void TestGuiFdoSecrets::testServiceUnlockConcurrentDelete()
{
    lockDatabaseInBackend();

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(coll->path())}));
    COMPARE(unlocked, {});

    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());

    // show the unlock dialog, but do not interact with it
    DBUS_VERIFY(prompt->Prompt(""));
    VERIFY(waitForSignal(spyPromptCompleted, 0));

    // while the unlock prompt is waiting for the user, the collection gets deleted
    DBUS_GET(deletePromptPath, coll->Delete());
    auto deletePrompt = getProxy<PromptProxy>(deletePromptPath);
    VERIFY(deletePrompt);
    QSignalSpy spyDeletePromptCompleted(deletePrompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyDeletePromptCompleted.isValid());
    DBUS_VERIFY(deletePrompt->Prompt(""));

    // the deletion completes
    VERIFY(waitForSignal(spyDeletePromptCompleted, 1));
    {
        auto args = spyDeletePromptCompleted.takeFirst();
        COMPARE(args.count(), 2);
        COMPARE(args.at(0).toBool(), false);
    }

    // the unlock prompt completes as dismissed with nothing unlocked, instead of
    // waiting forever for a collection that no longer exists
    VERIFY(waitForSignal(spyPromptCompleted, 1));
    {
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.count(), 2);
        COMPARE(args.at(0).toBool(), true);
        auto unlockedResult = getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1));
        VERIFY(unlockedResult.isEmpty());
    }

    // dismiss the leftover unlock dialog so it does not interfere with other tests
    auto dbOpenDlg = m_tabWidget->findChild<DatabaseOpenDialog*>();
    if (dbOpenDlg && dbOpenDlg->isVisible()) {
        dbOpenDlg->reject();
        processEvents();
    }

    // reopen the database; the service must still be able to show unlock dialogs.
    // A stale Service::m_unlockingDb entry keyed by the destroyed widget used to
    // block the unlock-any-database dialog forever.
    m_tabWidget->addDatabaseTab(m_dbFile->fileName(), false, "a");
    m_dbWidget = m_tabWidget->currentDatabaseWidget();
    m_db = m_dbWidget->database();
    processEvents();

    auto entries = m_db->rootGroup()->entriesRecursive();
    VERIFY(!entries.isEmpty());
    auto title = entries.first()->title();

    lockDatabaseInBackend();

    FdoSecrets::settings()->setUnlockBeforeSearch(true);
    bool unlockDialogWorks = false;
    QTimer::singleShot(50, [&]() { unlockDialogWorks = driveUnlockDialog(); });
    DBUS_GET2(unlockedItems, lockedItems, service->SearchItems({{"Title", title}}));
    VERIFY(unlockDialogWorks);
    COMPARE(lockedItems, {});
    COMPARE(unlockedItems.size(), 1);
}

void TestGuiFdoSecrets::testServiceUnlockItems()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);

    DBUS_COMPARE(item->locked(), true);

    {
        DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
        // nothing is unlocked immediately without user's action
        COMPARE(unlocked, {});

        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());

        // nothing is unlocked yet
        COMPARE(spyPromptCompleted.count(), 0);
        DBUS_COMPARE(item->locked(), true);

        // drive the prompt
        DBUS_VERIFY(prompt->Prompt(""));
        // only allow once
        VERIFY(driveAccessControlDialog(false));

        VERIFY(waitForSignal(spyPromptCompleted, 1));
        {
            auto args = spyPromptCompleted.takeFirst();
            COMPARE(args.size(), 2);
            COMPARE(args.at(0).toBool(), false);
            COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {QDBusObjectPath(item->path())});
        }

        // unlocked
        DBUS_COMPARE(item->locked(), false);
    }

    // access the secret should reset the locking state
    {
        DBUS_GET(ss, item->GetSecret(QDBusObjectPath(sess->path())));
    }
    DBUS_COMPARE(item->locked(), true);

    // unlock again with remember
    {
        DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
        // nothing is unlocked immediately without user's action
        COMPARE(unlocked, {});

        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());

        // nothing is unlocked yet
        COMPARE(spyPromptCompleted.count(), 0);
        DBUS_COMPARE(item->locked(), true);

        // drive the prompt
        DBUS_VERIFY(prompt->Prompt(""));
        // only allow and remember
        VERIFY(driveAccessControlDialog(true));

        VERIFY(waitForSignal(spyPromptCompleted, 1));
        {
            auto args = spyPromptCompleted.takeFirst();
            COMPARE(args.size(), 2);
            COMPARE(args.at(0).toBool(), false);
            COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {QDBusObjectPath(item->path())});
        }

        // unlocked
        DBUS_COMPARE(item->locked(), false);
    }

    // access the secret does not reset the locking state
    {
        DBUS_GET(ss, item->GetSecret(QDBusObjectPath(sess->path())));
    }
    DBUS_COMPARE(item->locked(), false);
}

void TestGuiFdoSecrets::testServiceUnlockItemsIncludeFutureEntries()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);

    DBUS_COMPARE(item->locked(), true);

    {
        DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
        // nothing is unlocked immediately without user's action
        COMPARE(unlocked, {});

        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());

        // nothing is unlocked yet
        COMPARE(spyPromptCompleted.count(), 0);
        DBUS_COMPARE(item->locked(), true);

        // drive the prompt
        DBUS_VERIFY(prompt->Prompt(""));
        // remember and include future entries
        VERIFY(driveAccessControlDialog(true, true));

        VERIFY(waitForSignal(spyPromptCompleted, 1));
        {
            auto args = spyPromptCompleted.takeFirst();
            COMPARE(args.size(), 2);
            COMPARE(args.at(0).toBool(), false);
            COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {QDBusObjectPath(item->path())});
        }

        // unlocked
        DBUS_COMPARE(item->locked(), false);
    }

    // check other entries are also unlocked
    {
        DBUS_GET(itemPaths, coll->items());
        VERIFY(itemPaths.size() > 1);
        auto anotherItem = getProxy<ItemProxy>(itemPaths.last());
        VERIFY(anotherItem);
        DBUS_COMPARE(anotherItem->locked(), false);
    }
}

void TestGuiFdoSecrets::testServiceUnlockItemsConcurrentLock()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);

    DBUS_COMPARE(item->locked(), true);

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
    // nothing is unlocked immediately without user's action
    COMPARE(unlocked, {});

    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());

    // drive the prompt to show the access confirmation dialog, but do not answer it
    DBUS_VERIFY(prompt->Prompt(""));
    processEvents();

    QPointer<AccessControlDialog> dlg;
    for (auto w : QApplication::topLevelWidgets()) {
        auto acd = qobject_cast<AccessControlDialog*>(w);
        if (acd && acd->isVisible()) {
            dlg = acd;
            break;
        }
    }
    VERIFY(dlg);

    // while the dialog is open, the database locks, destroying the entries
    // the dialog was asking about
    lockDatabaseInBackend();

    // the dialog should have withdrawn itself, as the entries it was asking
    // about no longer exist
    bool dialogWithdrawn = !dlg || !dlg->isVisible();

    // canceling whatever remains of the dialog must not crash
    if (dlg) {
        dlg->reject();
        processEvents();
    }
    VERIFY(dialogWithdrawn);

    // the prompt completes as dismissed with nothing unlocked
    VERIFY(waitForSignal(spyPromptCompleted, 1));
    {
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.count(), 2);
        COMPARE(args.at(0).toBool(), true);
        auto unlockedResult = getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1));
        VERIFY(unlockedResult.isEmpty());
    }
}

void TestGuiFdoSecrets::testServicePersistedAuthorization()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);
    auto entry = entryForItem(item);
    VERIFY(entry);

    // never asked during this connection, and nothing persisted yet
    DBUS_COMPARE(item->locked(), true);

    // persist an identity record matching the fake client by path, allowing this entry
    ClientRecord record;
    record.id = QUuid::createUuid();
    record.name = QStringLiteral("fake-client");
    record.created = Clock::currentDateTimeUtc();
    record.rules << MatchRule{{RuleCondition{0, RuleCondition::Kind::Path, QStringLiteral("fake-client"), {}}}};
    saveClientRecord(m_db.data(), record);
    setEntryClientDecision(entry, record.id, AuthDecision::Allowed);

    // the persisted decision applies without any prompt...
    DBUS_COMPARE(item->locked(), false);
    DBUS_VERIFY(item->GetSecret(QDBusObjectPath(sess->path())));
    // ...and unlike a once decision it is not consumed by the access
    DBUS_COMPARE(item->locked(), false);

    // a fresh connection (no runtime state) still sees the persisted decision
    m_client->clearAuthorization();
    DBUS_COMPARE(item->locked(), false);

    // Unlock completes immediately without a prompt
    {
        DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
        COMPARE(unlocked, {QDBusObjectPath(item->path())});
        COMPARE(promptPath, QDBusObjectPath("/"));
    }

    // runtime once decisions take precedence over the persisted allow
    m_client->setConnectionDecision(entry, AuthDecision::DeniedOnce);
    DBUS_COMPARE(item->locked(), true);
    {
        auto reply = item->GetSecret(QDBusObjectPath(sess->path()));
        VERIFY(reply.isError());
        COMPARE(reply.error().name(), DBUS_ERROR_SECRET_IS_LOCKED);
    }
    // the once denial is consumed by the access: the persisted allow shows through again
    DBUS_COMPARE(item->locked(), false);

    // flip the persisted decision to deny: denied without prompting
    setEntryClientDecision(entry, record.id, AuthDecision::Denied);
    m_client->clearAuthorization();
    DBUS_COMPARE(item->locked(), true);
    {
        DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
        COMPARE(unlocked, {});

        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());
        DBUS_VERIFY(prompt->Prompt(""));

        // no dialog shows up: the persisted denial answers the prompt
        VERIFY(!driveAccessControlDialog());
        VERIFY(waitForSignal(spyPromptCompleted, 1));
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.at(0).toBool(), true);
    }
}

void TestGuiFdoSecrets::testServicePersistedAllEntries()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto entry = entryForItem(item);
    VERIFY(entry);

    // persist a catch-all allow for the fake client
    ClientRecord record;
    record.id = QUuid::createUuid();
    record.name = QStringLiteral("fake-client");
    record.created = Clock::currentDateTimeUtc();
    record.rules << MatchRule{{RuleCondition{0, RuleCondition::Kind::Path, QStringLiteral("fake-client"), {}}}};
    record.allEntries = AuthDecision::Allowed;
    saveClientRecord(m_db.data(), record);

    // every item in the collection is unlocked without prompting
    DBUS_GET(itemPaths, coll->items());
    VERIFY(itemPaths.size() > 1);
    for (const auto& itemPath : asConst(itemPaths)) {
        auto itemProxy = getProxy<ItemProxy>(itemPath);
        VERIFY(itemProxy);
        DBUS_COMPARE(itemProxy->locked(), false);
    }

    // the entry's own denial overrides the catch-all, while others stay allowed
    setEntryClientDecision(entry, record.id, AuthDecision::Denied);
    DBUS_COMPARE(item->locked(), true);
    auto otherItem = getProxy<ItemProxy>(itemPaths.last());
    VERIFY(otherItem);
    DBUS_COMPARE(otherItem->locked(), false);

    // a record whose rules do not match the client has no effect
    setEntryClientDecision(entry, record.id, AuthDecision::Undecided);
    record.rules = {MatchRule{{RuleCondition{0, RuleCondition::Kind::Path, QStringLiteral("someone-else"), {}}}}};
    saveClientRecord(m_db.data(), record);
    DBUS_COMPARE(item->locked(), true);
}

void TestGuiFdoSecrets::testAccessControlPersist()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);
    auto entry = entryForItem(item);
    VERIFY(entry);

    // allow with remember: the decision is written into the database
    {
        DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());
        DBUS_VERIFY(prompt->Prompt(""));
        VERIFY(driveAccessControlDialog(true));
        VERIFY(waitForSignal(spyPromptCompleted, 1));
    }

    // a new identity record anchoring the client by path was created
    const auto records = loadClientRecords(m_db.data());
    COMPARE(records.size(), 1);
    const auto& record = records.first();
    COMPARE(record.name, QStringLiteral("fake-client"));
    COMPARE(record.rules.size(), 1);
    COMPARE(record.rules.first().conditions,
            (QList<RuleCondition>{{0, RuleCondition::Kind::Path, QStringLiteral("fake-client"), {}}}));
    COMPARE(record.allEntries, AuthDecision::Undecided);
    COMPARE(entryClientDecisions(entry).value(record.id), AuthDecision::Allowed);

    // a fresh connection is authorized by the stored decision without prompting
    m_client->clearAuthorization();
    DBUS_COMPARE(item->locked(), false);
    DBUS_VERIFY(item->GetSecret(QDBusObjectPath(sess->path())));

    // without remember nothing is written
    m_db->metadata()->customData()->remove(record.customDataKey());
    setEntryClientDecision(entry, record.id, AuthDecision::Undecided);
    m_client->clearAuthorization();
    {
        DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());
        DBUS_VERIFY(prompt->Prompt(""));
        VERIFY(driveAccessControlDialog(false));
        VERIFY(waitForSignal(spyPromptCompleted, 1));
    }
    VERIFY(loadClientRecords(m_db.data()).isEmpty());
    VERIFY(entryClientDecisions(entry).isEmpty());
}

void TestGuiFdoSecrets::testAccessControlPersistAllEntries()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto entry = entryForItem(item);
    VERIFY(entry);

    // allow all with remember: the catch-all lands in the identity record
    {
        DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());
        DBUS_VERIFY(prompt->Prompt(""));
        VERIFY(driveAccessControlDialog(true, true));
        VERIFY(waitForSignal(spyPromptCompleted, 1));
    }

    const auto records = loadClientRecords(m_db.data());
    COMPARE(records.size(), 1);
    COMPARE(records.first().allEntries, AuthDecision::Allowed);
    COMPARE(entryClientDecisions(entry).value(records.first().id), AuthDecision::Allowed);

    // a fresh connection may access every entry, including ones never shown
    m_client->clearAuthorization();
    DBUS_GET(itemPaths, coll->items());
    VERIFY(itemPaths.size() > 1);
    auto otherItem = getProxy<ItemProxy>(itemPaths.last());
    VERIFY(otherItem);
    DBUS_COMPARE(otherItem->locked(), false);
}

void TestGuiFdoSecrets::testAccessControlInterpreter()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto entry = entryForItem(item);
    VERIFY(entry);

    // a script run by an interpreter inside a terminal
    auto client = QSharedPointer<FakeClient>::create(
        m_plugin->dbus().data(),
        PeerInfo{QStringLiteral("local"),
                 0,
                 true,
                 {
                     ProcInfo{0,
                              0,
                              QStringLiteral("/usr/bin/python3"),
                              QStringLiteral("python3"),
                              QStringLiteral("python3 secret.py")},
                     ProcInfo{0, 0, QStringLiteral("/usr/bin/zsh"), QStringLiteral("zsh"), QString{}},
                     ProcInfo{0, 0, QStringLiteral("/usr/bin/kitty"), QStringLiteral("kitty"), QString{}},
                 }});
    m_plugin->dbus()->overrideClient(client);

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    auto dlg = findAccessControlDialog();
    VERIFY(dlg);
    // the warning shows and nothing is remembered unless asked for
    auto genericFact = dlg->findChild<QWidget*>("genericFact");
    VERIFY(genericFact);
    VERIFY(genericFact->isVisible());
    auto rememberCheck = dlg->findChild<QCheckBox*>("rememberCheck");
    VERIFY(rememberCheck);
    VERIFY(!rememberCheck->isChecked());

    // nothing gets stored, so there is nothing to match on either
    auto tree = dlg->findChild<QTreeWidget*>("procTree");
    VERIFY(tree);
    COMPARE(tree->topLevelItemCount(), 1);
    VERIFY(tree->isColumnHidden(1));
    auto recognitionNote = dlg->findChild<QWidget*>("recognitionNote");
    VERIFY(recognitionNote);
    VERIFY(recognitionNote->isHidden());

    // the user overrides the warning: remembering proposes the calling process
    // alone, since anchoring on the shell or the terminal identifies nothing
    // and the dialog does not suggest it
    rememberCheck->setChecked(true);
    VERIFY(!tree->isColumnHidden(1));
    VERIFY(!recognitionNote->isHidden());
    // the details are open already, so its link points out the match in them
    VERIFY(tree->isVisible());
    VERIFY(!tree->currentItem() || tree->currentColumn() != 1);
    emit dlg->findChild<QLabel*>("recognitionNote")->linkActivated(QStringLiteral("#details"));
    COMPARE(tree->currentColumn(), 1);
    VERIFY(tree->currentItem() && tree->currentItem()->childCount() == 0);
    // and says what storing a decision for an interpreter means
    VERIFY(dlg->findChild<QWidget*>("genericNote")->isVisible());
    auto node = tree->topLevelItem(0); // kitty, then zsh, then python3
    int levels = 0;
    while (node) {
        ++levels;
        const auto isCaller = node->childCount() == 0;
        COMPARE(node->checkState(1), isCaller ? Qt::Checked : Qt::Unchecked);
        node = node->childCount() ? node->child(0) : nullptr;
    }
    COMPARE(levels, 3);

    // and anchors the terminal as well by hand
    tree->topLevelItem(0)->setCheckState(1, Qt::Checked);
    dlg->done(AccessControlDialog::Allow);
    VERIFY(waitForSignal(spyPromptCompleted, 1));

    // the stored rule anchors what was ticked (no hashes: fake processes)
    const auto records = loadClientRecords(m_db.data());
    COMPARE(records.size(), 1);
    COMPARE(records.first().rules.size(), 1);
    COMPARE(records.first().rules.first().conditions,
            (QList<RuleCondition>{{0, RuleCondition::Kind::Path, QStringLiteral("/usr/bin/python3"), {}},
                                  {2, RuleCondition::Kind::Path, QStringLiteral("/usr/bin/kitty"), {}}}));
    COMPARE(entryClientDecisions(entry).value(records.first().id), AuthDecision::Allowed);

    m_plugin->dbus()->overrideClient(m_client);
}

void TestGuiFdoSecrets::testAccessControlFingerprintChanged()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto entry = entryForItem(item);
    VERIFY(entry);

    m_client.staticCast<FakeClient>()->hashes.insert(0, QStringLiteral("newhash"));

    // a stored authorization whose hash no longer matches the client executable
    ClientRecord record;
    record.id = QUuid::createUuid();
    record.name = QStringLiteral("fake-client");
    record.created = Clock::currentDateTimeUtc();
    record.rules << MatchRule{
        {RuleCondition{0, RuleCondition::Kind::Path, QStringLiteral("fake-client"), {}},
         RuleCondition{0, RuleCondition::Kind::Hash, QStringLiteral("stalehash"), QStringLiteral("sha256")}}};
    saveClientRecord(m_db.data(), record);
    setEntryClientDecision(entry, record.id, AuthDecision::Allowed);

    // the changed fingerprint invalidates the stored allow: back to prompting
    DBUS_COMPARE(item->locked(), true);

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    auto dlg = findAccessControlDialog();
    VERIFY(dlg);
    // the change warning shows and the changed process is marked in the tree
    auto changedFact = dlg->findChild<QWidget*>("changedFact");
    VERIFY(changedFact);
    VERIFY(changedFact->isVisible());
    auto tree = dlg->findChild<QTreeWidget*>("procTree");
    VERIFY(tree);
    COMPARE(tree->topLevelItemCount(), 1);
    VERIFY(!tree->topLevelItem(0)->icon(3).isNull());

    // remembering defaults to off while a warning shows; opt back in to re-anchor
    auto rememberCheck = dlg->findChild<QCheckBox*>("rememberCheck");
    VERIFY(rememberCheck);
    VERIFY(!rememberCheck->isChecked());
    // what remembering does to the stored fingerprint is said next to it
    auto acceptChangeNote = dlg->findChild<QWidget*>("acceptChangeNote");
    VERIFY(acceptChangeNote);
    VERIFY(acceptChangeNote->isHidden());
    rememberCheck->setChecked(true);
    VERIFY(!acceptChangeNote->isHidden());

    dlg->done(AccessControlDialog::Allow);
    VERIFY(waitForSignal(spyPromptCompleted, 1));

    // the stale hash was re-anchored in place instead of creating a second record
    const auto records = loadClientRecords(m_db.data());
    COMPARE(records.size(), 1);
    COMPARE(records.first().id, record.id);
    COMPARE(records.first().rules.first().conditions.at(1).value, QStringLiteral("newhash"));

    // the record matches again: a fresh connection is authorized without prompting
    m_client->clearAuthorization();
    DBUS_COMPARE(item->locked(), false);
}

void TestGuiFdoSecrets::testAccessControlUncheckedEntry()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    DBUS_GET(itemPaths, coll->items());
    VERIFY(itemPaths.size() > 1);
    auto itemA = getProxy<ItemProxy>(itemPaths.first());
    VERIFY(itemA);
    auto itemB = getProxy<ItemProxy>(itemPaths.last());
    VERIFY(itemB);
    auto entryA = entryForItem(itemA);
    VERIFY(entryA);
    auto entryB = entryForItem(itemB);
    VERIFY(entryB);

    {
        DBUS_GET2(
            unlocked, promptPath, service->Unlock({QDBusObjectPath(itemA->path()), QDBusObjectPath(itemB->path())}));
        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());
        DBUS_VERIFY(prompt->Prompt(""));

        auto dlg = findAccessControlDialog();
        VERIFY(dlg);
        // a clean client that nothing is stored for yet
        auto rememberCheck = dlg->findChild<QCheckBox*>("rememberCheck");
        VERIFY(rememberCheck);
        VERIFY(rememberCheck->isChecked());
        VERIFY(!dlg->findChild<QWidget*>("recognitionNote")->isHidden());

        // leave one entry out of a remembered denial
        VERIFY(clickAccessControlRow(dlg, entryA->uuid()));
        dlg->done(AccessControlDialog::Deny);
        VERIFY(waitForSignal(spyPromptCompleted, 1));
    }

    // the verdict is stored for the checked entry only
    const auto records = loadClientRecords(m_db.data());
    COMPARE(records.size(), 1);
    const auto id = records.first().id;
    COMPARE(entryClientDecisions(entryB).value(id), AuthDecision::Denied);
    VERIFY(!entryClientDecisions(entryA).contains(id));
    // the client editor suggests what the client asked for, answered or not
    COMPARE(m_plugin->serviceInstance()->requestedEntries(m_db.data(), id),
            (QSet<QUuid>{entryA->uuid(), entryB->uuid()}));

    // so a fresh connection is asked about the other one again
    m_client->clearAuthorization();
    {
        DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(itemA->path())}));
        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());
        DBUS_VERIFY(prompt->Prompt(""));

        auto dlg = findAccessControlDialog();
        VERIFY(dlg);
        // by now the client is known: the dialog names its record and shows
        // what the record matches on without offering to change it
        VERIFY(!dlg->findChild<QWidget*>("knownFact")->isHidden());
        VERIFY(dlg->findChild<QWidget*>("recognitionNote")->isHidden());
        auto tree = dlg->findChild<QTreeWidget*>("procTree");
        VERIFY(tree);
        VERIFY(!tree->isColumnHidden(1));
        auto caller = tree->topLevelItem(0);
        VERIFY(caller);
        while (caller->childCount()) {
            caller = caller->child(0);
        }
        VERIFY(!caller->text(1).isEmpty());
        VERIFY(!caller->data(1, Qt::CheckStateRole).isValid());

        dlg->done(AccessControlDialog::Allow);
        VERIFY(waitForSignal(spyPromptCompleted, 1));
    }

    // the decision joined the existing record
    COMPARE(loadClientRecords(m_db.data()).size(), 1);
    COMPARE(entryClientDecisions(entryA).value(id), AuthDecision::Allowed);
    m_client->clearAuthorization();
    DBUS_COMPARE(itemA->locked(), false);
    DBUS_COMPARE(itemB->locked(), true);
}

void TestGuiFdoSecrets::testAccessControlFutureCoversAll()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    DBUS_GET(itemPaths, coll->items());
    VERIFY(itemPaths.size() > 1);
    auto itemA = getProxy<ItemProxy>(itemPaths.first());
    VERIFY(itemA);
    auto itemB = getProxy<ItemProxy>(itemPaths.last());
    VERIFY(itemB);
    auto entryA = entryForItem(itemA);
    VERIFY(entryA);
    auto entryB = entryForItem(itemB);
    VERIFY(entryB);

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(itemA->path()), QDBusObjectPath(itemB->path())}));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    auto dlg = findAccessControlDialog();
    VERIFY(dlg);
    auto rememberCheck = dlg->findChild<QCheckBox*>("rememberCheck");
    VERIFY(rememberCheck);
    auto table = dlg->findChild<QTableView*>("itemsTable");
    VERIFY(table);
    auto model = table->model();
    auto futureCheck = dlg->findChild<QCheckBox*>("futureCheck");
    VERIFY(futureCheck);
    QModelIndex rowA;
    for (int row = 0; row != model->rowCount(); ++row) {
        if (model->index(row, 0).data(Qt::UserRole).toUuid() == entryA->uuid()) {
            rowA = model->index(row, 0);
        }
    }
    VERIFY(rowA.isValid());

    // start from one entry left out and nothing remembered
    rememberCheck->setChecked(false);
    VERIFY(clickAccessControlRow(dlg, entryA->uuid()));
    COMPARE(rowA.data(Qt::CheckStateRole).value<Qt::CheckState>(), Qt::Unchecked);

    // a decision about future entries covers every entry and is always stored
    futureCheck->click();
    COMPARE(rowA.data(Qt::CheckStateRole).value<Qt::CheckState>(), Qt::Checked);
    VERIFY(!(rowA.flags() & Qt::ItemIsEnabled));
    VERIFY(rememberCheck->isChecked());
    VERIFY(!rememberCheck->isEnabled());

    // and taking it back restores what was chosen before
    futureCheck->click();
    COMPARE(rowA.data(Qt::CheckStateRole).value<Qt::CheckState>(), Qt::Unchecked);
    VERIFY(rowA.flags() & Qt::ItemIsEnabled);
    VERIFY(!rememberCheck->isChecked());
    VERIFY(rememberCheck->isEnabled());

    futureCheck->click();
    dlg->done(AccessControlDialog::Allow);
    VERIFY(waitForSignal(spyPromptCompleted, 1));

    const auto records = loadClientRecords(m_db.data());
    COMPARE(records.size(), 1);
    COMPARE(records.first().allEntries, AuthDecision::Allowed);
    COMPARE(entryClientDecisions(entryA).value(records.first().id), AuthDecision::Allowed);
    COMPARE(entryClientDecisions(entryB).value(records.first().id), AuthDecision::Allowed);

    // a fresh connection sees exactly that
    m_client->clearAuthorization();
    DBUS_COMPARE(itemA->locked(), false);
    DBUS_COMPARE(itemB->locked(), false);

    // as does an entry created after the decision
    auto laterEntry = new Entry();
    laterEntry->setUuid(QUuid::createUuid());
    laterEntry->setTitle(QStringLiteral("created later"));
    laterEntry->setGroup(m_db->rootGroup());
    processEvents();
    DBUS_GET(pathsAfter, coll->items());
    COMPARE(pathsAfter.size(), itemPaths.size() + 1);
    QSharedPointer<ItemProxy> laterItem;
    for (const auto& path : pathsAfter) {
        if (!itemPaths.contains(path)) {
            laterItem = getProxy<ItemProxy>(path);
        }
    }
    VERIFY(laterItem);
    DBUS_COMPARE(laterItem->locked(), false);
}

void TestGuiFdoSecrets::testAccessControlPerDatabase()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    // a second database holding the same entries, uuids included
    QTemporaryDir dir;
    VERIFY(dir.isValid());
    const QString otherFile = dir.path() + QStringLiteral("/other-database.kdbx");
    VERIFY(m_dbFile->copy(otherFile));
    m_tabWidget->addDatabaseTab(otherFile, false, "a");
    auto otherDb = m_tabWidget->currentDatabaseWidget()->database();
    VERIFY(otherDb != m_db);

    // the client is known in the first database only
    ClientRecord record;
    record.id = QUuid::createUuid();
    record.name = QStringLiteral("fake-client");
    record.created = Clock::currentDateTimeUtc();
    record.rules << MatchRule{{RuleCondition{0, RuleCondition::Kind::Path, QStringLiteral("fake-client"), {}}}};
    saveClientRecord(m_db.data(), record);

    auto service = enableService();
    VERIFY(service);
    DBUS_GET(colls, service->collections());
    COMPARE(colls.size(), 2);
    QList<QDBusObjectPath> itemPaths;
    for (const auto& collPath : asConst(colls)) {
        auto item = getFirstItem(getProxy<CollectionProxy>(collPath));
        VERIFY(item);
        itemPaths << QDBusObjectPath(item->path());
    }
    const auto entry = entryForItem(getProxy<ItemProxy>(itemPaths.first()));
    VERIFY(entry);
    const auto otherEntry = otherDb->rootGroup()->findEntryByUuid(entry->uuid());
    VERIFY(otherEntry);

    // one request for an entry of each
    DBUS_GET2(unlocked, promptPath, service->Unlock(itemPaths));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    // is asked about one database at a time
    int knownDialogs = 0;
    int newDialogs = 0;
    for (int i = 0; i != 2; ++i) {
        auto dlg = findAccessControlDialog();
        VERIFY(dlg);
        COMPARE(spyPromptCompleted.count(), 0);
        auto table = dlg->findChild<QTableView*>("itemsTable");
        VERIFY(table);
        COMPARE(table->model()->rowCount(), 1);
        auto appLabel = dlg->findChild<QLabel*>("appLabel");
        VERIFY(appLabel);

        // and each dialog speaks for its own database
        if (appLabel->text().contains(QStringLiteral("other-database"))) {
            ++newDialogs;
            VERIFY(dlg->findChild<QWidget*>("knownFact")->isHidden());
            auto futureCheck = dlg->findChild<QCheckBox*>("futureCheck");
            VERIFY(futureCheck);
            futureCheck->setChecked(true);
        } else {
            ++knownDialogs;
            VERIFY(!dlg->findChild<QWidget*>("knownFact")->isHidden());
            dlg->findChild<QCheckBox*>("rememberCheck")->setChecked(true);
        }
        dlg->done(AccessControlDialog::Allow);
        processEvents();
    }
    COMPARE(knownDialogs, 1);
    COMPARE(newDialogs, 1);
    VERIFY(waitForSignal(spyPromptCompleted, 1));
    VERIFY(!findAccessControlDialog());

    // the first database stored the decision under the record it had
    auto records = loadClientRecords(m_db.data());
    COMPARE(records.size(), 1);
    COMPARE(records.first().id, record.id);
    COMPARE(records.first().allEntries, AuthDecision::Undecided);
    COMPARE(entryClientDecisions(entry).value(record.id), AuthDecision::Allowed);

    // the second got a record of its own, with the catch-all asked for there
    records = loadClientRecords(otherDb.data());
    COMPARE(records.size(), 1);
    VERIFY(records.first().id != record.id);
    COMPARE(records.first().allEntries, AuthDecision::Allowed);
    COMPARE(entryClientDecisions(otherEntry).value(records.first().id), AuthDecision::Allowed);
}

void TestGuiFdoSecrets::testAccessControlPerDatabaseDismissed()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    QTemporaryDir dir;
    VERIFY(dir.isValid());
    const QString otherFile = dir.path() + QStringLiteral("/other-database.kdbx");
    VERIFY(m_dbFile->copy(otherFile));
    m_tabWidget->addDatabaseTab(otherFile, false, "a");

    auto service = enableService();
    VERIFY(service);
    DBUS_GET(colls, service->collections());
    COMPARE(colls.size(), 2);
    QList<QDBusObjectPath> itemPaths;
    for (const auto& collPath : asConst(colls)) {
        auto item = getFirstItem(getProxy<CollectionProxy>(collPath));
        VERIFY(item);
        itemPaths << QDBusObjectPath(item->path());
    }

    DBUS_GET2(unlocked, promptPath, service->Unlock(itemPaths));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    // dismissing the question about one database
    QPointer<AccessControlDialog> first = findAccessControlDialog();
    VERIFY(first);
    first->reject();
    processEvents();

    // does not withdraw the one about the other
    QPointer<AccessControlDialog> second = findAccessControlDialog();
    VERIFY(second);
    VERIFY(second != first);
    COMPARE(spyPromptCompleted.count(), 0);
    second->findChild<QCheckBox*>("rememberCheck")->setChecked(false);
    second->done(AccessControlDialog::Allow);

    // the prompt reports what was unlocked, and that not everything was
    VERIFY(waitForSignal(spyPromptCompleted, 1));
    auto args = spyPromptCompleted.takeFirst();
    COMPARE(args.count(), 2);
    COMPARE(args.at(0).toBool(), true);
    COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)).size(), 1);
}

void TestGuiFdoSecrets::testAccessControlPerDatabaseLocked()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    QTemporaryDir dir;
    VERIFY(dir.isValid());
    const QString otherFile = dir.path() + QStringLiteral("/other-database.kdbx");
    VERIFY(m_dbFile->copy(otherFile));
    m_tabWidget->addDatabaseTab(otherFile, false, "a");
    QPointer<DatabaseWidget> otherWidget = m_tabWidget->currentDatabaseWidget();
    VERIFY(otherWidget != m_dbWidget);

    auto service = enableService();
    VERIFY(service);
    DBUS_GET(colls, service->collections());
    COMPARE(colls.size(), 2);
    QList<QDBusObjectPath> itemPaths;
    for (const auto& collPath : asConst(colls)) {
        auto item = getFirstItem(getProxy<CollectionProxy>(collPath));
        VERIFY(item);
        itemPaths << QDBusObjectPath(item->path());
    }

    DBUS_GET2(unlocked, promptPath, service->Unlock(itemPaths));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    QPointer<AccessControlDialog> first = findAccessControlDialog();
    VERIFY(first);
    // databases are asked about in the order of their names
    const auto askingOther = QStringLiteral("other-database") < QFileInfo(m_dbFile->fileName()).completeBaseName();

    // the database still waiting for its turn locks
    if (askingOther) {
        VERIFY(m_dbWidget->lock());
        m_db.reset();
    } else {
        VERIFY(otherWidget->lock());
    }
    processEvents();

    // the open question is unaffected
    VERIFY(first);
    VERIFY(first->isVisible());
    first->findChild<QCheckBox*>("rememberCheck")->setChecked(false);
    first->done(AccessControlDialog::Allow);
    processEvents();

    // and nothing is asked about entries that are gone
    VERIFY(!findAccessControlDialog());
    VERIFY(waitForSignal(spyPromptCompleted, 1));
    auto args = spyPromptCompleted.takeFirst();
    COMPARE(args.count(), 2);
    COMPARE(args.at(0).toBool(), true);
    COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)).size(), 1);
}

void TestGuiFdoSecrets::testAccessControlPerDatabaseSameEntry()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    // two databases holding entries with the same uuids
    QTemporaryDir dir;
    VERIFY(dir.isValid());
    const QString otherFile = dir.path() + QStringLiteral("/other-database.kdbx");
    VERIFY(m_dbFile->copy(otherFile));
    m_tabWidget->addDatabaseTab(otherFile, false, "a");

    auto service = enableService();
    VERIFY(service);
    DBUS_GET(colls, service->collections());
    COMPARE(colls.size(), 2);
    QList<QSharedPointer<ItemProxy>> items;
    QList<QDBusObjectPath> itemPaths;
    for (const auto& collPath : asConst(colls)) {
        auto item = getFirstItem(getProxy<CollectionProxy>(collPath));
        VERIFY(item);
        items << item;
        itemPaths << QDBusObjectPath(item->path());
    }

    DBUS_GET2(unlocked, promptPath, service->Unlock(itemPaths));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    // allow the entry once in the database asked about first, deny it once in the other
    QPointer<AccessControlDialog> first = findAccessControlDialog();
    VERIFY(first);
    first->findChild<QCheckBox*>("rememberCheck")->setChecked(false);
    first->done(AccessControlDialog::Allow);
    processEvents();
    QPointer<AccessControlDialog> second = findAccessControlDialog();
    VERIFY(second);
    VERIFY(second != first);
    second->findChild<QCheckBox*>("rememberCheck")->setChecked(false);
    second->done(AccessControlDialog::Deny);
    VERIFY(waitForSignal(spyPromptCompleted, 1));

    // each answer holds for its own entry only
    auto args = spyPromptCompleted.takeFirst();
    const auto unlockedPaths = getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1));
    COMPARE(unlockedPaths.size(), 1);
    for (const auto& item : asConst(items)) {
        DBUS_COMPARE(item->locked(), item->path() != unlockedPaths.first().path());
    }
}

void TestGuiFdoSecrets::testAccessControlClientDisconnects()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    QPointer<AccessControlDialog> dlg = findAccessControlDialog();
    VERIFY(dlg);

    // the client goes away while the user is being asked
    m_client->disconnectDBus();
    processEvents();

    // the question is withdrawn and the prompt ends as dismissed
    VERIFY(!dlg || !dlg->isVisible());
    VERIFY(waitForSignal(spyPromptCompleted, 1));
    auto args = spyPromptCompleted.takeFirst();
    COMPARE(args.at(0).toBool(), true);
    VERIFY(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)).isEmpty());

    m_plugin->dbus()->overrideClient(m_client);
}

void TestGuiFdoSecrets::testAccessControlLongCommandLine()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);

    // an interpreter started by a process with a command line of thousands of characters
    auto client = QSharedPointer<FakeClient>::create(
        m_plugin->dbus().data(),
        PeerInfo{QStringLiteral("local"),
                 0,
                 true,
                 {
                     ProcInfo{0, 0, QStringLiteral("/usr/bin/python3"), QStringLiteral("python3"), QString{}},
                     ProcInfo{0,
                              0,
                              QStringLiteral("/usr/lib/electron/electron"),
                              QStringLiteral("electron"),
                              QStringLiteral("electron --type=renderer ") + QString(4000, QLatin1Char('x'))},
                 }});
    m_plugin->dbus()->overrideClient(client);

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    auto dlg = findAccessControlDialog();
    VERIFY(dlg);
    const auto available = dlg->screen()->availableGeometry().width();
    VERIFY(dlg->width() <= available);

    // remembering shows more of the process details, and the dialog grows for
    // it, but no further than the screen
    dlg->findChild<QCheckBox*>("futureCheck")->click();
    processEvents();
    VERIFY(dlg->width() <= available);

    dlg->reject();
    VERIFY(waitForSignal(spyPromptCompleted, 1));
    m_plugin->dbus()->overrideClient(m_client);
}

void TestGuiFdoSecrets::testAccessControlRememberWithoutExecutable()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);

    // a client whose executable is not known, by path or by content
    auto client = QSharedPointer<FakeClient>::create(
        m_plugin->dbus().data(),
        PeerInfo{QStringLiteral("local"), 0, false, {ProcInfo{0, 0, QString{}, QString{}, QString{}}}});
    m_plugin->dbus()->overrideClient(client);

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(item->path())}));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    auto dlg = findAccessControlDialog();
    VERIFY(dlg);
    dlg->findChild<QCheckBox*>("rememberCheck")->setChecked(true);
    dlg->done(AccessControlDialog::Allow);
    VERIFY(waitForSignal(spyPromptCompleted, 1));

    // with nothing to recognize the client by, the answer holds for this request only
    VERIFY(loadClientRecords(m_db.data()).isEmpty());
    DBUS_COMPARE(item->locked(), false);
    client->clearAuthorization();
    DBUS_COMPARE(item->locked(), true);

    m_plugin->dbus()->overrideClient(m_client);
}

void TestGuiFdoSecrets::testAccessControlEntryRemovedWhileAsking()
{
    FdoSecrets::settings()->setConfirmAccessItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    DBUS_GET(itemPaths, coll->items());
    VERIFY(itemPaths.size() > 1);
    auto itemA = getProxy<ItemProxy>(itemPaths.first());
    VERIFY(itemA);
    auto itemB = getProxy<ItemProxy>(itemPaths.last());
    VERIFY(itemB);
    auto entryA = entryForItem(itemA);
    VERIFY(entryA);
    const auto pathB = itemB->path();

    DBUS_GET2(unlocked, promptPath, service->Unlock({QDBusObjectPath(itemA->path()), QDBusObjectPath(pathB)}));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());
    DBUS_VERIFY(prompt->Prompt(""));

    auto dlg = findAccessControlDialog();
    VERIFY(dlg);

    // one of the entries leaves the database while the user is being asked
    m_db->recycleEntry(entryA);
    processEvents();

    dlg->findChild<QCheckBox*>("rememberCheck")->setChecked(false);
    dlg->done(AccessControlDialog::Allow);
    VERIFY(waitForSignal(spyPromptCompleted, 1));

    // the other one is unlocked, and the prompt reports that not everything was
    auto args = spyPromptCompleted.takeFirst();
    COMPARE(args.at(0).toBool(), true);
    const auto unlockedPaths = getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1));
    COMPARE(unlockedPaths.size(), 1);
    COMPARE(unlockedPaths.first().path(), pathB);
}

void TestGuiFdoSecrets::testServiceLock()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    QSignalSpy spyCollectionCreated(service.data(), SIGNAL(CollectionCreated(QDBusObjectPath)));
    VERIFY(spyCollectionCreated.isValid());
    QSignalSpy spyCollectionDeleted(service.data(), SIGNAL(CollectionDeleted(QDBusObjectPath)));
    VERIFY(spyCollectionDeleted.isValid());
    QSignalSpy spyCollectionChanged(service.data(), SIGNAL(CollectionChanged(QDBusObjectPath)));
    VERIFY(spyCollectionChanged.isValid());

    // if the db is modified, prompt user
    m_db->markAsModified();
    {
        DBUS_GET2(locked, promptPath, service->Lock({QDBusObjectPath(coll->path())}));
        COMPARE(locked, {});
        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());

        // prompt and click cancel
        MessageBox::setNextAnswer(MessageBox::Cancel);
        DBUS_VERIFY(prompt->Prompt(""));
        processEvents();

        VERIFY(waitForSignal(spyPromptCompleted, 1));
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.count(), 2);
        COMPARE(args.at(0).toBool(), true);
        COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {});

        DBUS_COMPARE(coll->locked(), false);
    }
    {
        DBUS_GET2(locked, promptPath, service->Lock({QDBusObjectPath(coll->path())}));
        COMPARE(locked, {});
        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);
        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());

        // prompt and click save
        MessageBox::setNextAnswer(MessageBox::Save);
        DBUS_VERIFY(prompt->Prompt(""));
        processEvents();

        VERIFY(waitForSignal(spyPromptCompleted, 1));
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.count(), 2);
        COMPARE(args.at(0).toBool(), false);
        COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {QDBusObjectPath(coll->path())});

        DBUS_COMPARE(coll->locked(), true);
    }

    VERIFY(waitForSignal(spyCollectionCreated, 0));
    QTRY_VERIFY(!spyCollectionChanged.isEmpty());
    for (const auto& args : spyCollectionChanged) {
        COMPARE(args.size(), 1);
        COMPARE(args.at(0).value<QDBusObjectPath>().path(), coll->path());
    }
    VERIFY(waitForSignal(spyCollectionDeleted, 0));

    // locking item locks the whole db
    unlockDatabaseInBackend();
    {
        auto item = getFirstItem(coll);
        DBUS_GET2(locked, promptPath, service->Lock({QDBusObjectPath(item->path())}));
        COMPARE(locked, {});
        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);

        MessageBox::setNextAnswer(MessageBox::Save);
        DBUS_VERIFY(prompt->Prompt(""));
        processEvents();

        DBUS_COMPARE(coll->locked(), true);
    }
}

void TestGuiFdoSecrets::testServiceLockConcurrent()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    m_db->markAsModified();

    DBUS_GET2(locked, promptPath, service->Lock({QDBusObjectPath(coll->path())}));
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());

    DBUS_GET2(locked2, promptPath2, service->Lock({QDBusObjectPath(coll->path())}));
    auto prompt2 = getProxy<PromptProxy>(promptPath2);
    VERIFY(prompt2);
    QSignalSpy spyPromptCompleted2(prompt2.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted2.isValid());

    // prompt and click save
    MessageBox::setNextAnswer(MessageBox::Save);
    DBUS_VERIFY(prompt->Prompt(""));

    // second prompt should not show dialog
    DBUS_VERIFY(prompt2->Prompt(""));

    VERIFY(waitForSignal(spyPromptCompleted, 1));
    {
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.count(), 2);
        COMPARE(args.at(0).toBool(), false);
        COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {QDBusObjectPath(coll->path())});
    }

    VERIFY(waitForSignal(spyPromptCompleted2, 1));
    {
        auto args = spyPromptCompleted2.takeFirst();
        COMPARE(args.count(), 2);
        COMPARE(args.at(0).toBool(), false);
        COMPARE(getSignalVariantArgument<QList<QDBusObjectPath>>(args.at(1)), {QDBusObjectPath(coll->path())});
    }

    DBUS_COMPARE(coll->locked(), true);
}

void TestGuiFdoSecrets::testSessionOpen()
{
    auto service = enableService();
    VERIFY(service);

    auto sess = openSession(service, PlainCipher::Algorithm);
    VERIFY(sess);

    sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);
}

void TestGuiFdoSecrets::testSessionClose()
{
    auto service = enableService();
    VERIFY(service);

    auto sess = openSession(service, PlainCipher::Algorithm);
    VERIFY(sess);

    DBUS_VERIFY(sess->Close());
}

void TestGuiFdoSecrets::testCollectionCreate()
{
    auto service = enableService();
    VERIFY(service);

    QSignalSpy spyCollectionCreated(service.data(), SIGNAL(CollectionCreated(QDBusObjectPath)));
    VERIFY(spyCollectionCreated.isValid());

    // returns existing if alias is nonempty and exists
    {
        auto existing = getDefaultCollection(service);
        DBUS_GET2(collPath,
                  promptPath,
                  service->CreateCollection({{DBUS_INTERFACE_SECRET_COLLECTION + ".Label", "NewDB"}}, "default"));
        COMPARE(promptPath, QDBusObjectPath("/"));
        COMPARE(collPath.path(), existing->path());
    }
    VERIFY(waitForSignal(spyCollectionCreated, 0));

    // create new one and set properties
    {
        DBUS_GET2(collPath,
                  promptPath,
                  service->CreateCollection({{DBUS_INTERFACE_SECRET_COLLECTION + ".Label", "Test NewDB"}}, "mydatadb"));
        COMPARE(collPath, QDBusObjectPath("/"));
        auto prompt = getProxy<PromptProxy>(promptPath);
        VERIFY(prompt);

        QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
        VERIFY(spyPromptCompleted.isValid());

        DBUS_VERIFY(prompt->Prompt(""));
        VERIFY(driveNewDatabaseWizard());

        VERIFY(waitForSignal(spyPromptCompleted, 1));
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.size(), 2);
        COMPARE(args.at(0).toBool(), false);
        auto coll = getProxy<CollectionProxy>(getSignalVariantArgument<QDBusObjectPath>(args.at(1)));
        VERIFY(coll);

        DBUS_COMPARE(coll->label(), QStringLiteral("Test NewDB"));

        VERIFY(waitForSignal(spyCollectionCreated, 1));
        {
            args = spyCollectionCreated.takeFirst();
            COMPARE(args.size(), 1);
            COMPARE(args.at(0).value<QDBusObjectPath>().path(), coll->path());
        }
    }
}

void TestGuiFdoSecrets::testCollectionDelete()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    // save the path which will be gone after the deletion.
    auto collPath = coll->path();

    QSignalSpy spyCollectionDeleted(service.data(), SIGNAL(CollectionDeleted(QDBusObjectPath)));
    VERIFY(spyCollectionDeleted.isValid());

    m_db->markAsModified();
    DBUS_GET(promptPath, coll->Delete());
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());

    // prompt and click save
    MessageBox::setNextAnswer(MessageBox::Save);
    DBUS_VERIFY(prompt->Prompt(""));

    // closing the tab should have deleted the database if not in testing
    // but deleteLater is not processed in QApplication::processEvent
    // see https://doc.qt.io/qt-5/qcoreapplication.html#processEvents

    VERIFY(waitForSignal(spyPromptCompleted, 1));
    auto args = spyPromptCompleted.takeFirst();
    COMPARE(args.count(), 2);
    COMPARE(args.at(0).toBool(), false);
    COMPARE(args.at(1).value<QDBusVariant>().variant().toString(), QStringLiteral(""));

    // however, the object should already be taken down from dbus
    {
        auto reply = coll->locked();
        VERIFY(reply.isFinished() && reply.isError());
        COMPARE(reply.error().type(), QDBusError::UnknownObject);
    }

    VERIFY(waitForSignal(spyCollectionDeleted, 1));
    {
        args = spyCollectionDeleted.takeFirst();
        COMPARE(args.size(), 1);
        COMPARE(args.at(0).value<QDBusObjectPath>().path(), collPath);
    }
}

void TestGuiFdoSecrets::testCollectionDeleteConcurrent()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    m_db->markAsModified();
    DBUS_GET(promptPath, coll->Delete());
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());

    // before interacting with the prompt, another request come in
    DBUS_GET(promptPath2, coll->Delete());
    auto prompt2 = getProxy<PromptProxy>(promptPath2);
    VERIFY(prompt2);
    QSignalSpy spyPromptCompleted2(prompt2.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted2.isValid());

    // prompt and click save
    MessageBox::setNextAnswer(MessageBox::Save);
    DBUS_VERIFY(prompt->Prompt(""));

    // there should be no prompt
    DBUS_VERIFY(prompt2->Prompt(""));

    // the first prompt completes the deletion
    VERIFY(waitForSignal(spyPromptCompleted, 1));
    {
        auto args = spyPromptCompleted.takeFirst();
        COMPARE(args.count(), 2);
        COMPARE(args.at(0).toBool(), false);
        COMPARE(args.at(1).value<QDBusVariant>().variant().toString(), QStringLiteral(""));
    }

    // the second prompt fails fast as the deletion is still in progress,
    // and is reported as dismissed
    VERIFY(waitForSignal(spyPromptCompleted2, 1));
    {
        auto args = spyPromptCompleted2.takeFirst();
        COMPARE(args.count(), 2);
        COMPARE(args.at(0).toBool(), true);
        COMPARE(args.at(1).value<QDBusVariant>().variant().toString(), QStringLiteral(""));
    }

    {
        auto reply = coll->locked();
        VERIFY(reply.isFinished() && reply.isError());
        COMPARE(reply.error().type(), QDBusError::UnknownObject);
    }
}

void TestGuiFdoSecrets::testCollectionChange()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    QSignalSpy spyCollectionChanged(service.data(), SIGNAL(CollectionChanged(QDBusObjectPath)));
    VERIFY(spyCollectionChanged.isValid());

    DBUS_VERIFY(coll->setLabel("anotherLabel"));
    COMPARE(m_db->metadata()->name(), QStringLiteral("anotherLabel"));
    QTRY_COMPARE(spyCollectionChanged.size(), 1);
    {
        auto args = spyCollectionChanged.takeFirst();
        COMPARE(args.size(), 1);
        COMPARE(args.at(0).value<QDBusObjectPath>().path(), coll->path());
    }
}

void TestGuiFdoSecrets::testHiddenFilename()
{
    // when file name contains leading dot, all parts excepting the last should be used
    // for collection name, and the registration should success
    VERIFY(m_dbFile->rename(QFileInfo(*m_dbFile).path() + "/.Name.kdbx"));

    // reset is necessary to not hold database longer and cause connections
    // not cleaned up when the database tab is closed.
    m_db.reset();
    VERIFY(m_tabWidget->closeAllDatabaseTabs());
    m_tabWidget->addDatabaseTab(m_dbFile->fileName(), false, "a");
    m_dbWidget = m_tabWidget->currentDatabaseWidget();
    m_db = m_dbWidget->database();

    // enable the service
    auto service = enableService();
    VERIFY(service);

    // collection is properly registered
    auto coll = getDefaultCollection(service);
    auto collObj = m_plugin->dbus()->pathToObject<Collection>(QDBusObjectPath(coll->path()));
    VERIFY(collObj);
    COMPARE(collObj->name(), QStringLiteral(".Name"));
}

void TestGuiFdoSecrets::testDuplicateName()
{
    QTemporaryDir dir;
    VERIFY(dir.isValid());
    // create another file under different path but with the same filename
    QString anotherFile = dir.path() + "/" + QFileInfo(*m_dbFile).fileName();
    m_dbFile->copy(anotherFile);
    m_tabWidget->addDatabaseTab(anotherFile, false, "a");

    auto service = enableService();
    VERIFY(service);

    // when two databases have the same name, one of it will have part of its uuid suffixed
    const QString pathNoSuffix = QStringLiteral("/org/freedesktop/secrets/collection/KeePassXC");
    DBUS_GET(colls, service->collections());
    COMPARE(colls.size(), 2);
    COMPARE(colls[0].path(), pathNoSuffix);
    VERIFY(colls[1].path() != pathNoSuffix);
}

void TestGuiFdoSecrets::testItemCreate()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);

    QSignalSpy spyItemCreated(coll.data(), SIGNAL(ItemCreated(QDBusObjectPath)));
    VERIFY(spyItemCreated.isValid());

    // create item
    StringStringMap attributes{
        {"application", "fdosecrets-test"},
        {"attr-i[bute]", "![some] -value*"},
    };

    auto item = createItem(sess, coll, "abc", "Password", attributes, false);
    VERIFY(item);

    // signals
    {
        VERIFY(waitForSignal(spyItemCreated, 1));
        auto args = spyItemCreated.takeFirst();
        COMPARE(args.size(), 1);
        COMPARE(args.at(0).value<QDBusObjectPath>().path(), item->path());
    }

    // attributes
    {
        DBUS_GET(actual, item->attributes());
        for (const auto& key : attributes.keys()) {
            COMPARE(actual[key], attributes[key]);
        }
    }

    // label
    DBUS_COMPARE(item->label(), QStringLiteral("abc"));

    // secrets
    {
        DBUS_GET(ss, item->GetSecret(QDBusObjectPath(sess->path())));
        auto decrypted = m_clientCipher->decrypt(ss.unmarshal(m_plugin->dbus()));
        COMPARE(decrypted.value, QByteArrayLiteral("Password"));
    }

    // searchable
    {
        DBUS_GET2(unlocked, locked, service->SearchItems(attributes));
        COMPARE(locked, {});
        COMPARE(unlocked, {QDBusObjectPath(item->path())});
    }
    {
        DBUS_GET(unlocked, coll->SearchItems(attributes));
        VERIFY(unlocked.contains(QDBusObjectPath(item->path())));
    }
}

void TestGuiFdoSecrets::testItemCreateUnlock()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);

    // NOTE: entries are no longer valid after locking
    lockDatabaseInBackend();

    QSignalSpy spyItemCreated(coll.data(), SIGNAL(ItemCreated(QDBusObjectPath)));
    VERIFY(spyItemCreated.isValid());

    // create item
    StringStringMap attributes{
        {"application", "fdosecrets-test"},
        {"attr-i[bute]", "![some] -value*"},
    };

    auto item = createItem(sess, coll, "abc", "Password", attributes, false, false, true);
    VERIFY(item);
}

void TestGuiFdoSecrets::testItemChange()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto itemObj = m_plugin->dbus()->pathToObject<Item>(QDBusObjectPath(item->path()));
    VERIFY(itemObj);
    auto entry = itemObj->backend();
    VERIFY(entry);

    QSignalSpy spyItemChanged(coll.data(), SIGNAL(ItemChanged(QDBusObjectPath)));
    VERIFY(spyItemChanged.isValid());

    DBUS_VERIFY(item->setLabel("anotherLabel"));
    COMPARE(entry->title(), QStringLiteral("anotherLabel"));
    QTRY_VERIFY(!spyItemChanged.isEmpty());
    for (const auto& args : spyItemChanged) {
        COMPARE(args.size(), 1);
        COMPARE(args.at(0).value<QDBusObjectPath>().path(), item->path());
    }

    spyItemChanged.clear();
    DBUS_VERIFY(item->setAttributes({
        {"abc", "def"},
    }));
    COMPARE(entry->attributes()->value("abc"), QStringLiteral("def"));
    QTRY_VERIFY(!spyItemChanged.isEmpty());
    for (const auto& args : spyItemChanged) {
        COMPARE(args.size(), 1);
        COMPARE(args.at(0).value<QDBusObjectPath>().path(), item->path());
    }
}

void TestGuiFdoSecrets::testItemReplace()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);

    // create item
    StringStringMap attr1{
        {"application", "fdosecrets-test"},
        {"attr-i[bute]", "![some] -value*"},
        {"fdosecrets-attr", "1"},
    };
    StringStringMap attr2{
        {"application", "fdosecrets-test"},
        {"attr-i[bute]", "![some] -value*"},
        {"fdosecrets-attr", "2"},
    };

    auto item1 = createItem(sess, coll, "abc1", "Password", attr1, false);
    VERIFY(item1);
    auto item2 = createItem(sess, coll, "abc2", "Password", attr2, false);
    VERIFY(item2);

    {
        DBUS_GET2(unlocked, locked, service->SearchItems({{"application", "fdosecrets-test"}}));
        QSet<QDBusObjectPath> expected{QDBusObjectPath(item1->path()), QDBusObjectPath(item2->path())};
        COMPARE(Tools::asSet(unlocked), expected);
    }

    QSignalSpy spyItemCreated(coll.data(), SIGNAL(ItemCreated(QDBusObjectPath)));
    VERIFY(spyItemCreated.isValid());
    QSignalSpy spyItemChanged(coll.data(), SIGNAL(ItemChanged(QDBusObjectPath)));
    VERIFY(spyItemChanged.isValid());

    {
        // when replace, existing item with matching attr is updated
        auto item3 = createItem(sess, coll, "abc3", "Password", attr2, true);
        VERIFY(item3);
        COMPARE(item2->path(), item3->path());
        DBUS_COMPARE(item3->label(), QStringLiteral("abc3"));
        // there are still 2 entries
        DBUS_GET2(unlocked, locked, service->SearchItems({{"application", "fdosecrets-test"}}));
        QSet<QDBusObjectPath> expected{QDBusObjectPath(item1->path()), QDBusObjectPath(item2->path())};
        COMPARE(Tools::asSet(unlocked), expected);

        VERIFY(waitForSignal(spyItemCreated, 0));
        // there may be multiple changed signals, due to each item attribute is set separately
        QTRY_VERIFY(!spyItemChanged.isEmpty());
        for (const auto& args : spyItemChanged) {
            COMPARE(args.size(), 1);
            COMPARE(args.at(0).value<QDBusObjectPath>().path(), item3->path());
        }
    }

    spyItemCreated.clear();
    spyItemChanged.clear();
    {
        // when NOT replace, another entry is created
        auto item4 = createItem(sess, coll, "abc4", "Password", attr2, false);
        VERIFY(item4);
        DBUS_COMPARE(item2->label(), QStringLiteral("abc3"));
        DBUS_COMPARE(item4->label(), QStringLiteral("abc4"));
        // there are 3 entries
        DBUS_GET2(unlocked, locked, service->SearchItems({{"application", "fdosecrets-test"}}));
        QSet<QDBusObjectPath> expected{
            QDBusObjectPath(item1->path()),
            QDBusObjectPath(item2->path()),
            QDBusObjectPath(item4->path()),
        };
        COMPARE(Tools::asSet(unlocked), expected);

        VERIFY(waitForSignal(spyItemCreated, 1));
        {
            auto args = spyItemCreated.takeFirst();
            COMPARE(args.size(), 1);
            COMPARE(args.at(0).value<QDBusObjectPath>().path(), item4->path());
        }
        // there may be multiple changed signals, due to each item attribute is set separately
        VERIFY(!spyItemChanged.isEmpty());
        for (const auto& args : spyItemChanged) {
            COMPARE(args.size(), 1);
            COMPARE(args.at(0).value<QDBusObjectPath>().path(), item4->path());
        }
    }
}

void TestGuiFdoSecrets::testItemReplaceExistingLocked()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);

    // create item
    StringStringMap attr1{
        {"application", "fdosecrets-test"},
        {"attr-i[bute]", "![some] -value*"},
        {"fdosecrets-attr", "1"},
    };

    auto item = createItem(sess, coll, "abc1", "Password", attr1, false);
    VERIFY(item);

    // make sure the item is locked
    {
        auto itemObj = m_plugin->dbus()->pathToObject<Item>(QDBusObjectPath(item->path()));
        VERIFY(itemObj);
        auto entry = itemObj->backend();
        VERIFY(entry);
        FdoSecrets::settings()->setConfirmAccessItem(true);
        m_client->setConnectionDecision(entry, AuthDecision::Undecided);
        DBUS_COMPARE(item->locked(), true);
    }

    // when replace with a locked item, there will be a prompt
    auto item2 = createItem(sess, coll, "abc2", "PasswordUpdated", attr1, true, true);
    VERIFY(item2);
    COMPARE(item2->path(), item->path());
    DBUS_COMPARE(item2->label(), QStringLiteral("abc2"));
}

void TestGuiFdoSecrets::testItemSecret()
{
    const QString TEXT_PLAIN = "text/plain";
    const QString APPLICATION_OCTET_STREAM = "application/octet-stream";

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);

    auto itemObj = m_plugin->dbus()->pathToObject<Item>(QDBusObjectPath(item->path()));
    VERIFY(itemObj);
    auto entry = itemObj->backend();
    VERIFY(entry);

    // plain text secret
    {
        DBUS_GET(encrypted, item->GetSecret(QDBusObjectPath(sess->path())));
        auto ss = m_clientCipher->decrypt(encrypted.unmarshal(m_plugin->dbus()));
        COMPARE(ss.contentType, TEXT_PLAIN);
        COMPARE(ss.value, entry->password().toUtf8());
    }

    // get secret with notification
    FdoSecrets::settings()->setShowNotification(true);
    {
        QSignalSpy spyShowNotification(m_plugin, SIGNAL(requestShowNotification(QString, QString, int)));
        VERIFY(spyShowNotification.isValid());

        DBUS_GET(encrypted, item->GetSecret(QDBusObjectPath(sess->path())));
        auto ss = m_clientCipher->decrypt(encrypted.unmarshal(m_plugin->dbus()));
        COMPARE(ss.contentType, TEXT_PLAIN);
        COMPARE(ss.value, entry->password().toUtf8());

        COMPARE(ss.contentType, TEXT_PLAIN);
        COMPARE(ss.value, entry->password().toUtf8());

        VERIFY(waitForSignal(spyShowNotification, 1));
    }
    FdoSecrets::settings()->setShowNotification(false);

    // set secret with plain text
    {
        // first create Secret in wire format,
        // then convert to internal format and encrypt
        // finally convert encrypted internal format back to wire format to pass to SetSecret
        const QByteArray expected = QByteArrayLiteral("NewPassword");
        auto encrypted = encryptPassword(expected, TEXT_PLAIN, sess);
        DBUS_VERIFY(item->SetSecret(encrypted));
        COMPARE(entry->password().toUtf8(), expected);
    }

    // set secret with something else is saved as attachment
    const QByteArray expected = QByteArrayLiteral("NewPasswordBinary");
    {
        auto encrypted = encryptPassword(expected, APPLICATION_OCTET_STREAM, sess);
        DBUS_VERIFY(item->SetSecret(encrypted));
        COMPARE(entry->password(), QStringLiteral(""));
    }
    {
        DBUS_GET(encrypted, item->GetSecret(QDBusObjectPath(sess->path())));
        auto ss = m_clientCipher->decrypt(encrypted.unmarshal(m_plugin->dbus()));
        COMPARE(ss.contentType, APPLICATION_OCTET_STREAM);
        COMPARE(ss.value, expected);
    }
}

void TestGuiFdoSecrets::testItemDelete()
{
    FdoSecrets::settings()->setConfirmDeleteItem(true);

    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    // save the path which will be gone after the deletion.
    auto itemPath = item->path();

    QSignalSpy spyItemDeleted(coll.data(), SIGNAL(ItemDeleted(QDBusObjectPath)));
    VERIFY(spyItemDeleted.isValid());

    DBUS_GET(promptPath, item->Delete());
    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);

    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());

    // prompt and click save
    auto itemObj = m_plugin->dbus()->pathToObject<Item>(QDBusObjectPath(item->path()));
    VERIFY(itemObj);
    MessageBox::setNextAnswer(MessageBox::Delete);
    DBUS_VERIFY(prompt->Prompt(""));

    VERIFY(waitForSignal(spyPromptCompleted, 1));
    auto args = spyPromptCompleted.takeFirst();
    COMPARE(args.count(), 2);
    COMPARE(args.at(0).toBool(), false);
    COMPARE(args.at(1).toString(), QStringLiteral(""));

    VERIFY(waitForSignal(spyItemDeleted, 1));
    args = spyItemDeleted.takeFirst();
    COMPARE(args.size(), 1);
    COMPARE(args.at(0).value<QDBusObjectPath>().path(), itemPath);
}

void TestGuiFdoSecrets::testItemLockState()
{
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);
    auto itemObj = m_plugin->dbus()->pathToObject<Item>(QDBusObjectPath(item->path()));
    VERIFY(itemObj);
    auto entry = itemObj->backend();
    VERIFY(entry);

    auto secret =
        wire::Secret{
            QDBusObjectPath(sess->path()),
            {},
            "NewPassword",
            "text/plain",
        }
            .unmarshal(m_plugin->dbus());
    auto encrypted = m_clientCipher->encrypt(secret).marshal();

    // when access confirmation is disabled, item is unlocked when the collection is unlocked
    FdoSecrets::settings()->setConfirmAccessItem(false);
    DBUS_COMPARE(item->locked(), false);

    // when access confirmation is enabled, item is locked if the client has no authorization
    FdoSecrets::settings()->setConfirmAccessItem(true);
    DBUS_COMPARE(item->locked(), true);
    // however, item properties are still accessible as long as the collection is unlocked
    DBUS_VERIFY(item->attributes());
    DBUS_VERIFY(item->setAttributes({}));
    DBUS_VERIFY(item->label());
    DBUS_VERIFY(item->setLabel("abc"));
    DBUS_VERIFY(item->created());
    DBUS_VERIFY(item->modified());
    // except secret, which is locked
    {
        auto reply = item->GetSecret(QDBusObjectPath(sess->path()));
        VERIFY(reply.isError());
        COMPARE(reply.error().name(), DBUS_ERROR_SECRET_IS_LOCKED);
    }
    {
        auto reply = item->SetSecret(encrypted);
        VERIFY(reply.isError());
        COMPARE(reply.error().name(), DBUS_ERROR_SECRET_IS_LOCKED);
    }

    // item is unlocked if the client is authorized
    m_client->setConnectionDecision(entry, AuthDecision::Allowed);
    DBUS_COMPARE(item->locked(), false);
    DBUS_VERIFY(item->GetSecret(QDBusObjectPath(sess->path())));
    DBUS_VERIFY(item->SetSecret(encrypted));
}

void TestGuiFdoSecrets::testItemRejectSetReferenceFields()
{
    // expose a subgroup, entries in it should not be able to retrieve data from entries outside it
    auto rootEntry = m_db->rootGroup()->entries().first();
    VERIFY(rootEntry);
    auto subgroup = m_db->rootGroup()->findGroupByPath("/Homebanking/Subgroup");
    VERIFY(subgroup);
    FdoSecrets::settings()->setExposedGroup(m_db, subgroup->uuid());
    auto service = enableService();
    VERIFY(service);
    auto coll = getDefaultCollection(service);
    VERIFY(coll);
    auto item = getFirstItem(coll);
    VERIFY(item);
    auto sess = openSession(service, DhIetf1024Sha256Aes128CbcPkcs7::Algorithm);
    VERIFY(sess);

    const auto refText = QStringLiteral("{REF:P@T:%1}").arg(rootEntry->title());

    // reject ref in label
    {
        auto reply = item->setLabel(refText);
        VERIFY(reply.isFinished() && reply.isError());
        COMPARE(reply.error().type(), QDBusError::InvalidArgs);
    }
    // reject ref in custom attributes
    {
        auto reply = item->setAttributes({{"steal", refText}});
        VERIFY(reply.isFinished() && reply.isError());
        COMPARE(reply.error().type(), QDBusError::InvalidArgs);
    }
    // reject ref in password
    {
        auto reply = item->SetSecret(encryptPassword(refText.toUtf8(), "text/plain", sess));
        VERIFY(reply.isFinished() && reply.isError());
        COMPARE(reply.error().type(), QDBusError::InvalidArgs);
    }
    // reject ref in content type
    {
        auto reply = item->SetSecret(encryptPassword("dummy", refText, sess));
        VERIFY(reply.isFinished() && reply.isError());
        COMPARE(reply.error().type(), QDBusError::InvalidArgs);
    }
}

void TestGuiFdoSecrets::testAlias()
{
    auto service = enableService();
    VERIFY(service);

    // read default alias
    DBUS_GET(collPath, service->ReadAlias("default"));
    auto coll = getProxy<CollectionProxy>(collPath);
    VERIFY(coll);

    // set extra alias
    DBUS_VERIFY(service->SetAlias("another", QDBusObjectPath(collPath)));

    // get using extra alias
    DBUS_GET(collPath2, service->ReadAlias("another"));
    COMPARE(collPath2, collPath);
}

void TestGuiFdoSecrets::testDefaultAliasAlwaysPresent()
{
    auto service = enableService();
    VERIFY(service);

    // one collection, which is default alias
    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    // after locking, the collection is still there, but locked
    lockDatabaseInBackend();

    coll = getDefaultCollection(service);
    VERIFY(coll);
    DBUS_COMPARE(coll->locked(), true);

    // unlock the database, the alias and collection is present
    unlockDatabaseInBackend();

    coll = getDefaultCollection(service);
    VERIFY(coll);
    DBUS_COMPARE(coll->locked(), false);
}

void TestGuiFdoSecrets::testExposeSubgroup()
{
    auto subgroup = m_db->rootGroup()->findGroupByPath("/Homebanking/Subgroup");
    VERIFY(subgroup);
    FdoSecrets::settings()->setExposedGroup(m_db, subgroup->uuid());
    auto service = enableService();
    VERIFY(service);

    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    // exposing subgroup does not expose entries in other groups
    DBUS_GET(itemPaths, coll->items());
    QSet<Entry*> exposedEntries;
    for (const auto& itemPath : itemPaths) {
        exposedEntries << m_plugin->dbus()->pathToObject<Item>(itemPath)->backend();
    }
    COMPARE(exposedEntries, Tools::asSet(subgroup->entries()));
}

void TestGuiFdoSecrets::testModifyingExposedGroup()
{
    // test when exposed group is removed the collection is not exposed anymore
    auto subgroup = m_db->rootGroup()->findGroupByPath("/Homebanking");
    VERIFY(subgroup);
    FdoSecrets::settings()->setExposedGroup(m_db, subgroup->uuid());
    auto service = enableService();
    VERIFY(service);

    {
        DBUS_GET(collPaths, service->collections());
        COMPARE(collPaths.size(), 1);
    }

    m_db->metadata()->setRecycleBinEnabled(true);
    m_db->recycleGroup(subgroup);
    processEvents();

    {
        DBUS_GET(collPaths, service->collections());
        COMPARE(collPaths, {});
    }

    // test setting another exposed group, the collection will be exposed again
    FdoSecrets::settings()->setExposedGroup(m_db, m_db->rootGroup()->uuid());
    processEvents();
    {
        DBUS_GET(collPaths, service->collections());
        COMPARE(collPaths.size(), 1);
    }
}

void TestGuiFdoSecrets::testNoExposeRecycleBin()
{
    // when the recycle bin is underneath the exposed group
    // be careful not to expose entries in there

    FdoSecrets::settings()->setExposedGroup(m_db, m_db->rootGroup()->uuid());
    m_db->metadata()->setRecycleBinEnabled(true);

    auto entry = m_db->rootGroup()->entries().first();
    VERIFY(entry);
    m_db->recycleEntry(entry);
    processEvents();

    auto service = enableService();
    VERIFY(service);

    auto coll = getDefaultCollection(service);
    VERIFY(coll);

    // exposing subgroup does not expose entries in other groups
    DBUS_GET(itemPaths, coll->items());
    QSet<Entry*> exposedEntries;
    for (const auto& itemPath : itemPaths) {
        exposedEntries << m_plugin->dbus()->pathToObject<Item>(itemPath)->backend();
    }
    VERIFY(!exposedEntries.contains(entry));

    // searching should not return the entry
    DBUS_GET2(unlocked, locked, service->SearchItems({{"Title", entry->title()}}));
    COMPARE(locked, {});
    COMPARE(unlocked, {});
}

void TestGuiFdoSecrets::lockDatabaseInBackend()
{
    m_tabWidget->lockDatabases();
    m_db.reset();
    processEvents();
}

void TestGuiFdoSecrets::unlockDatabaseInBackend()
{
    m_dbWidget->performUnlockDatabase("a");
    m_db = m_dbWidget->database();
    processEvents();
}

void TestGuiFdoSecrets::processEvents()
{
    // Couldn't use QApplication::processEvents, because per Qt documentation:
    //     events that are posted while the function runs will be queued until a later round of event processing.
    // and we may post QTimer single shot events during event handling to achieve async method.
    // So we directly call event dispatcher in a loop until no events can be handled
    while (QAbstractEventDispatcher::instance()->processEvents(QEventLoop::AllEvents)) {
        // pass
    }
}

// the following functions have return value, switch macros to the version supporting that
namespace
{
    // A record anchored on the given path, created far enough in the past that
    // tests can order records by creation without waiting.
    ClientRecord makeRecord(const QString& name, const QString& path, int agoSeconds)
    {
        ClientRecord record;
        record.id = QUuid::createUuid();
        record.name = name;
        record.created = Clock::currentDateTimeUtc().addSecs(-agoSeconds);
        record.rules << MatchRule{{{0, RuleCondition::Kind::Path, path, {}}}};
        return record;
    }

    // Run @a drive on the next client editor. The editor blocks in exec(), so
    // this has to be set up before opening it.
    void driveClientRecordDialog(std::function<void(FdoSecrets::ClientRecordDialog*)> drive)
    {
        QTimer::singleShot(0, qApp, [drive = std::move(drive)]() {
            for (auto widget : QApplication::topLevelWidgets()) {
                if (auto dlg = qobject_cast<FdoSecrets::ClientRecordDialog*>(widget)) {
                    drive(dlg);
                    // a failed check must not leave the editor open
                    if (dlg->isVisible()) {
                        dlg->reject();
                    }
                    return;
                }
            }
            QFAIL("no client editor");
        });
    }
} // namespace

void TestGuiFdoSecrets::testDbSettingsRecordList()
{
    FdoSecrets::settings()->setEnabled(true);
    auto firefox = makeRecord(QStringLiteral("firefox"), QStringLiteral("/usr/bin/firefox"), 120);
    firefox.allEntries = AuthDecision::Allowed;
    auto secretTool = makeRecord(QStringLiteral("secret-tool"), QStringLiteral("/usr/bin/secret-tool"), 60);
    saveClientRecord(m_db.data(), firefox);
    saveClientRecord(m_db.data(), secretTool);

    auto entries = m_db->rootGroup()->entriesRecursive();
    VERIFY(entries.size() >= 2);
    setEntryClientDecision(entries[0], firefox.id, AuthDecision::Allowed);
    setEntryClientDecision(entries[1], firefox.id, AuthDecision::Denied);

    DatabaseSettingsWidgetFdoSecrets widget;
    widget.loadSettings(m_db);
    auto view = widget.findChild<QTableView*>("recordsView");
    VERIFY(view);
    auto model = view->model();
    VERIFY(model);

    // ordered by creation, oldest first
    COMPARE(model->rowCount(), 2);
    using Model = FdoSecrets::ClientRecordsModel;
    COMPARE(model->index(0, Model::ColumnName).data().toString(), QStringLiteral("firefox"));
    COMPARE(model->index(1, Model::ColumnName).data().toString(), QStringLiteral("secret-tool"));
    COMPARE(model->index(0, Model::ColumnRules).data().toString(), QStringLiteral("path: /usr/bin/firefox"));
    COMPARE(model->index(0, Model::ColumnDecisions).data().toString(),
            QStringLiteral("Allowed: 1, Denied: 1, Others: allow"));
    COMPARE(model->index(1, Model::ColumnDecisions).data().toString(),
            QStringLiteral("Allowed: 0, Denied: 0, Others: ask"));
}

void TestGuiFdoSecrets::testDbSettingsRecordEdit()
{
    FdoSecrets::settings()->setEnabled(true);
    auto record = makeRecord(QStringLiteral("firefox"), QStringLiteral("/usr/bin/firefox"), 60);
    saveClientRecord(m_db.data(), record);
    // creation times are stored with second precision, so compare against the
    // record as the database has it
    record = loadClientRecord(m_db.data(), record.id);
    auto entry = m_db->rootGroup()->entriesRecursive().first();
    setEntryClientDecision(entry, record.id, AuthDecision::Allowed);

    DatabaseSettingsWidgetFdoSecrets widget;
    widget.loadSettings(m_db);
    auto view = widget.findChild<QTableView*>("recordsView");
    VERIFY(view);
    view->setCurrentIndex(view->model()->index(0, 0));

    // the modal dialog blocks in exec(), so drive it from the event loop
    QTimer::singleShot(0, this, [this]() {
        auto dlg = m_mainWindow->findChild<FdoSecrets::ClientRecordDialog*>();
        if (!dlg) {
            for (auto w : QApplication::topLevelWidgets()) {
                dlg = qobject_cast<FdoSecrets::ClientRecordDialog*>(w);
                if (dlg) {
                    break;
                }
            }
        }
        QVERIFY(dlg);

        auto nameEdit = dlg->findChild<QLineEdit*>("nameEdit");
        QVERIFY(nameEdit);
        nameEdit->setText(QStringLiteral("firefox-esr"));

        auto allEntries = dlg->findChild<QComboBox*>("allEntriesCombo");
        QVERIFY(allEntries);
        allEntries->setCurrentIndex(allEntries->findData(static_cast<int>(AuthDecision::Denied)));

        auto decisions = dlg->findChild<QTableView*>("decisionsView");
        QVERIFY(decisions);
        QCOMPARE(decisions->model()->rowCount(), 1);
        decisions->setCurrentIndex(decisions->model()->index(0, 0));
        auto removeButton = decisions->parent()->findChild<QPushButton*>("removeButton");
        QVERIFY(removeButton);
        QVERIFY(removeButton->isEnabled());
        removeButton->click();
        QCOMPARE(decisions->model()->rowCount(), 0);

        dlg->accept();
    });
    widget.findChild<QPushButton*>("recordEditButton")->click();
    processEvents();

    // staged only: the database still holds the record as it was
    COMPARE(loadClientRecord(m_db.data(), record.id), record);
    COMPARE(entryClientDecisions(entry).value(record.id), AuthDecision::Allowed);

    widget.saveSettings();
    const auto stored = loadClientRecord(m_db.data(), record.id);
    VERIFY(stored.isValid());
    COMPARE(stored.name, QStringLiteral("firefox-esr"));
    COMPARE(stored.allEntries, AuthDecision::Denied);
    COMPARE(stored.rules, record.rules);
    VERIFY(!entryClientDecisions(entry).contains(record.id));
}

namespace
{
    /// The combo box choosing what a new row of a decisions table is about
    QComboBox* subjectCombo(const QTableView* view)
    {
        for (auto combo : view->viewport()->findChildren<QComboBox*>()) {
            if (combo->isEditable()) {
                return combo;
            }
        }
        return nullptr;
    }

    /// What the completer of @a combo offers for @a text
    QStringList completions(const QComboBox* combo, const QString& text)
    {
        auto completer = combo->completer();
        completer->setCompletionPrefix(text);
        QStringList labels;
        for (int row = 0; row < completer->completionCount(); ++row) {
            labels << completer->completionModel()->index(row, 0).data().toString();
        }
        return labels;
    }
} // namespace

void TestGuiFdoSecrets::testDbSettingsDecisionEdit()
{
    FdoSecrets::settings()->setEnabled(true);
    FdoSecrets::settings()->setExposedGroup(m_db, m_db->rootGroup()->uuid());
    auto record = makeRecord(QStringLiteral("firefox"), QStringLiteral("/usr/bin/firefox"), 60);
    saveClientRecord(m_db.data(), record);
    const auto entries = m_db->rootGroup()->entriesRecursive();
    VERIFY(entries.size() >= 2);
    auto decided = entries[0];
    auto undecided = entries[1];
    setEntryClientDecision(decided, record.id, AuthDecision::Allowed);

    DatabaseSettingsWidgetFdoSecrets widget;
    widget.loadSettings(m_db);
    widget.findChild<QTableView*>("recordsView")->selectRow(0);

    driveClientRecordDialog([&](FdoSecrets::ClientRecordDialog* dlg) {
        auto view = dlg->findChild<QTableView*>("decisionsView");
        auto model = view->model();
        QCOMPARE(model->rowCount(), 1);
        // every decision keeps its combo box open
        auto combo = view->viewport()->findChild<QComboBox*>();
        QVERIFY(combo);
        combo->setCurrentIndex(combo->findData(static_cast<int>(AuthDecision::AlwaysAsk)));
        QCOMPARE(model->index(0, 1).data().toString(), QStringLiteral("Always ask"));

        // a new row asks for its entry first
        auto addButton = view->parent()->findChild<QPushButton*>("addButton");
        addButton->click();
        QCOMPARE(model->rowCount(), 2);
        QVERIFY(!addButton->isEnabled());
        dlg->accept();
        QVERIFY(dlg->isVisible());

        auto entryCombo = subjectCombo(view);
        QVERIFY(entryCombo);
        // only entries without a decision are offered
        QCOMPARE(entryCombo->findData(decided->uuid()), -1);
        const auto choice = entryCombo->findData(undecided->uuid());
        QVERIFY(choice >= 0);
        entryCombo->setCurrentIndex(choice);
        emit entryCombo->activated(choice);
        QVERIFY(model->index(1, 0).data().toString().startsWith(undecided->title()));
        QVERIFY(addButton->isEnabled() || entries.size() == 2);
        model->setData(model->index(1, 1), static_cast<int>(AuthDecision::Denied), Qt::EditRole);
        dlg->accept();
    });
    widget.findChild<QPushButton*>("recordEditButton")->click();
    processEvents();

    // entries are found by their own texts, not by the mark on requested ones
    FdoSecrets::ClientRecordDialog dlg(m_db, record, {}, {undecided->uuid()}, {});
    dlg.findChild<QPushButton*>("addButton")->click();
    auto combo = subjectCombo(dlg.findChild<QTableView*>("decisionsView"));
    VERIFY(combo);
    COMPARE(combo->itemData(0).toUuid(), undecided->uuid());
    VERIFY(completions(combo, undecided->title()).contains(combo->itemText(0)));
    VERIFY(combo->itemText(0).contains(QStringLiteral("requested")));
    VERIFY(completions(combo, QStringLiteral("requested")).isEmpty());

    // staged only
    COMPARE(entryClientDecisions(decided).value(record.id), AuthDecision::Allowed);
    VERIFY(!entryClientDecisions(undecided).contains(record.id));

    widget.saveSettings();
    COMPARE(entryClientDecisions(decided).value(record.id), AuthDecision::AlwaysAsk);
    COMPARE(entryClientDecisions(undecided).value(record.id), AuthDecision::Denied);
}

void TestGuiFdoSecrets::testDbSettingsChangedMeanwhile()
{
    FdoSecrets::settings()->setEnabled(true);
    auto edited = makeRecord(QStringLiteral("edited"), QStringLiteral("/usr/bin/edited"), 120);
    auto untouched = makeRecord(QStringLiteral("untouched"), QStringLiteral("/usr/bin/untouched"), 60);
    saveClientRecord(m_db.data(), edited);
    saveClientRecord(m_db.data(), untouched);
    auto entry = m_db->rootGroup()->entriesRecursive().first();

    DatabaseSettingsWidgetFdoSecrets widget;
    widget.loadSettings(m_db);
    auto view = widget.findChild<QTableView*>("recordsView");
    auto warning = widget.findChild<MessageWidget*>("conflictWarning");
    VERIFY(warning);
    view->selectRow(0);
    driveClientRecordDialog([](FdoSecrets::ClientRecordDialog* dlg) {
        dlg->findChild<QLineEdit*>("nameEdit")->setText(QStringLiteral("renamed"));
        dlg->accept();
    });
    widget.findChild<QPushButton*>("recordEditButton")->click();
    processEvents();

    // stored while the page is open, as an answered access request does
    QSignalSpy modified(m_db.data(), &Database::modified);
    untouched.allEntries = AuthDecision::Denied;
    saveClientRecord(m_db.data(), untouched);
    setEntryClientDecision(entry, edited.id, AuthDecision::Allowed);
    VERIFY(waitForSignal(modified, 1));

    // the page follows, and nothing the edit would overwrite has changed
    using Model = FdoSecrets::ClientRecordsModel;
    const auto decisionsAt = [&](int row) {
        return view->model()->index(row, Model::ColumnDecisions).data().toString();
    };
    COMPARE(decisionsAt(0), QStringLiteral("Allowed: 1, Denied: 0, Others: ask"));
    COMPARE(decisionsAt(1), QStringLiteral("Allowed: 0, Denied: 0, Others: deny"));
    VERIFY(warning->isHidden());

    // the edited record itself changes: saving would undo that
    edited.allEntries = AuthDecision::Denied;
    saveClientRecord(m_db.data(), edited);
    modified.clear();
    VERIFY(waitForSignal(modified, 1));
    VERIFY(!warning->isHidden());
    VERIFY(warning->text().contains(QStringLiteral("edited")));

    widget.saveSettings();
    // the edit wins for the record it was made on, everything else is kept
    COMPARE(loadClientRecord(m_db.data(), edited.id).name, QStringLiteral("renamed"));
    COMPARE(loadClientRecord(m_db.data(), edited.id).allEntries, AuthDecision::Undecided);
    COMPARE(loadClientRecord(m_db.data(), untouched.id).allEntries, AuthDecision::Denied);
    COMPARE(entryClientDecisions(entry).value(edited.id), AuthDecision::Allowed);
}

void TestGuiFdoSecrets::testDbSettingsRecordRemove()
{
    FdoSecrets::settings()->setEnabled(true);
    auto record = makeRecord(QStringLiteral("firefox"), QStringLiteral("/usr/bin/firefox"), 60);
    saveClientRecord(m_db.data(), record);
    auto entry = m_db->rootGroup()->entriesRecursive().first();
    setEntryClientDecision(entry, record.id, AuthDecision::Allowed);

    DatabaseSettingsWidgetFdoSecrets widget;
    widget.loadSettings(m_db);
    auto view = widget.findChild<QTableView*>("recordsView");
    VERIFY(view);
    view->setCurrentIndex(view->model()->index(0, 0));

    widget.findChild<QPushButton*>("recordRemoveButton")->click();
    processEvents();
    COMPARE(view->model()->rowCount(), 0);
    // the row is gone from the page, but the database keeps it until saved
    VERIFY(loadClientRecord(m_db.data(), record.id).isValid());

    widget.saveSettings();
    VERIFY(!loadClientRecord(m_db.data(), record.id).isValid());
    // the removal sweeps the decisions referencing the record
    VERIFY(entryClientDecisions(entry).isEmpty());
}

void TestGuiFdoSecrets::testDbSettingsOverlapWarning()
{
    FdoSecrets::settings()->setEnabled(true);
    saveClientRecord(m_db.data(), makeRecord(QStringLiteral("firefox"), QStringLiteral("/usr/bin/firefox"), 120));

    DatabaseSettingsWidgetFdoSecrets widget;
    widget.loadSettings(m_db);
    auto warning = widget.findChild<MessageWidget*>("authzWarning");
    VERIFY(warning);
    // the page itself is never shown here, so only explicit hiding is observable
    VERIFY(warning->isHidden());

    // a second record anchored on the same path can match the same client
    saveClientRecord(m_db.data(), makeRecord(QStringLiteral("firefox-copy"), QStringLiteral("/usr/bin/firefox"), 60));
    widget.loadSettings(m_db);
    VERIFY(!warning->isHidden());
    VERIFY(warning->text().contains(QStringLiteral("firefox-copy")));

    // a record for a different executable does not overlap
    removeClientRecord(m_db.data(), loadClientRecords(m_db.data()).last().id);
    saveClientRecord(m_db.data(), makeRecord(QStringLiteral("pinentry"), QStringLiteral("/usr/bin/pinentry"), 30));
    widget.loadSettings(m_db);
    VERIFY(warning->isHidden());
}

void TestGuiFdoSecrets::testEntryEditorDecisions()
{
    FdoSecrets::settings()->setEnabled(true);
    auto firefox = makeRecord(QStringLiteral("firefox"), QStringLiteral("/usr/bin/firefox"), 120);
    auto secretTool = makeRecord(QStringLiteral("secret-tool"), QStringLiteral("/usr/bin/secret-tool"), 60);
    saveClientRecord(m_db.data(), firefox);
    saveClientRecord(m_db.data(), secretTool);

    auto entry = m_db->rootGroup()->entriesRecursive().first();
    setEntryClientDecision(entry, firefox.id, AuthDecision::Allowed);
    const auto stale = QUuid::createUuid();
    setEntryClientDecision(entry, stale, AuthDecision::Denied);

    EditEntryWidget editor;
    editor.loadEntry(entry, false, false, QStringLiteral("group"), m_db);

    auto view = editor.findChild<QTableView*>("decisionsView");
    VERIFY(view);
    auto model = view->model();
    using Model = FdoSecrets::EntryClientDecisionsModel;

    // known records first, then decisions whose record was removed
    COMPARE(model->rowCount(), 2);
    VERIFY(model->index(0, Model::ColumnSubject).data().toString().startsWith(QStringLiteral("firefox")));
    COMPARE(model->index(0, Model::ColumnAccess).data().toString(), QStringLiteral("Allow"));
    COMPARE(model->index(1, Model::ColumnSubject).data().toString(),
            QStringLiteral("Unknown client (removed from database)"));

    // only records without a decision here can be added
    auto addButton = editor.findChild<QWidget*>("decisionsEditor")->findChild<QPushButton*>("addButton");
    VERIFY(addButton);
    VERIFY(addButton->isEnabled());
    addButton->click();
    COMPARE(model->rowCount(), 3);
    VERIFY(!addButton->isEnabled());
    auto addCombo = subjectCombo(view);
    VERIFY(addCombo);
    COMPARE(addCombo->count(), 1);
    VERIFY(addCombo->itemText(0).startsWith(QStringLiteral("secret-tool")));

    // found by name and by path, not by how the label words the rule
    COMPARE(completions(addCombo, QStringLiteral("SECRET")).size(), 1);
    COMPARE(completions(addCombo, QStringLiteral("usr/bin")).size(), 1);
    COMPARE(completions(addCombo, QStringLiteral("path")).size(), 0);

    // nothing is saved while the row has no client
    auto buttonBox = editor.findChild<QDialogButtonBox*>();
    VERIFY(buttonBox);
    buttonBox->button(QDialogButtonBox::Apply)->click();
    COMPARE(entryClientDecisions(entry).size(), 2);
    COMPARE(model->rowCount(), 3);

    addCombo->setCurrentIndex(0);
    emit addCombo->activated(0);
    model->setData(model->index(2, Model::ColumnAccess), static_cast<int>(AuthDecision::Denied), Qt::EditRole);
    VERIFY(!addButton->isEnabled()); // every client has a decision now

    // a stored decision is edited in place: every row keeps its combo open
    const auto accessIndex = model->index(0, Model::ColumnAccess);
    VERIFY(model->flags(accessIndex).testFlag(Qt::ItemIsEditable));
    auto combo = qobject_cast<QComboBox*>(view->indexWidget(accessIndex));
    if (!combo) {
        // persistent editors are not index widgets, find it among the children
        for (auto* candidate : view->viewport()->findChildren<QComboBox*>()) {
            if (view->visualRect(accessIndex).contains(candidate->geometry().center())) {
                combo = candidate;
                break;
            }
        }
    }
    VERIFY(combo);
    combo->setCurrentIndex(combo->findData(static_cast<int>(AuthDecision::Denied)));
    COMPARE(accessIndex.data().toString(), QStringLiteral("Deny"));

    // the change is staged, and Apply writes it without closing the editor
    COMPARE(entryClientDecisions(entry).value(firefox.id), AuthDecision::Allowed);
    auto applyButton = buttonBox->button(QDialogButtonBox::Apply);
    VERIFY(applyButton);
    VERIFY(applyButton->isEnabled());
    applyButton->click();
    processEvents();
    COMPARE(entryClientDecisions(entry).value(firefox.id), AuthDecision::Denied);

    auto removeButton = editor.findChild<QWidget*>("decisionsEditor")->findChild<QPushButton*>("removeButton");
    VERIFY(removeButton);
    // the row just added is the current one
    COMPARE(view->currentIndex().row(), 2);
    view->setCurrentIndex(model->index(0, 0));
    VERIFY(removeButton->isEnabled());
    removeButton->click();
    COMPARE(model->rowCount(), 2);
    // the freed record can be assigned again
    VERIFY(addButton->isEnabled());

    // the removal is staged: the entry still carries what Apply wrote above
    COMPARE(entryClientDecisions(entry).value(firefox.id), AuthDecision::Denied);
    COMPARE(entryClientDecisions(entry).value(secretTool.id), AuthDecision::Denied);

    QSignalSpy finished(&editor, SIGNAL(editFinished(bool)));
    buttonBox->button(QDialogButtonBox::Ok)->click();
    VERIFY(waitForSignal(finished, 1));

    const auto decisions = entryClientDecisions(entry);
    VERIFY(!decisions.contains(firefox.id)); // removed above, so the flip is gone with it
    COMPARE(decisions.value(secretTool.id), AuthDecision::Denied);
    // an unknown record id is left alone rather than swept
    COMPARE(decisions.value(stale), AuthDecision::Denied);
}

void TestGuiFdoSecrets::testEntryEditorChangedMeanwhile()
{
    FdoSecrets::settings()->setEnabled(true);
    auto edited = makeRecord(QStringLiteral("edited"), QStringLiteral("/usr/bin/edited"), 120);
    auto requesting = makeRecord(QStringLiteral("requesting"), QStringLiteral("/usr/bin/requesting"), 60);
    saveClientRecord(m_db.data(), edited);
    saveClientRecord(m_db.data(), requesting);
    auto entry = m_db->rootGroup()->entriesRecursive().first();
    setEntryClientDecision(entry, edited.id, AuthDecision::Allowed);

    // never shown, as when the window is in the tray: the editor does not
    // reload when the entry changes
    EditEntryWidget editor;
    editor.loadEntry(entry, false, false, QStringLiteral("group"), m_db);
    auto model = editor.findChild<QTableView*>("decisionsView")->model();
    using Model = FdoSecrets::EntryClientDecisionsModel;
    model->setData(model->index(0, Model::ColumnAccess), static_cast<int>(AuthDecision::Denied), Qt::EditRole);

    // an answered access request stores its decision
    setEntryClientDecision(entry, requesting.id, AuthDecision::Allowed);

    auto buttonBox = editor.findChild<QDialogButtonBox*>();
    buttonBox->button(QDialogButtonBox::Apply)->click();
    COMPARE(entryClientDecisions(entry).value(edited.id), AuthDecision::Denied);
    COMPARE(entryClientDecisions(entry).value(requesting.id), AuthDecision::Allowed);
    COMPARE(model->rowCount(), 2);

    // and once more after Apply, which leaves the editor open
    setEntryClientDecision(entry, requesting.id, AuthDecision::Denied);
    QSignalSpy finished(&editor, SIGNAL(editFinished(bool)));
    buttonBox->button(QDialogButtonBox::Ok)->click();
    VERIFY(waitForSignal(finished, 1));
    COMPARE(entryClientDecisions(entry).value(edited.id), AuthDecision::Denied);
    COMPARE(entryClientDecisions(entry).value(requesting.id), AuthDecision::Denied);
}

void TestGuiFdoSecrets::testEntryEditorHistoryReadOnly()
{
    FdoSecrets::settings()->setEnabled(true);
    auto record = makeRecord(QStringLiteral("firefox"), QStringLiteral("/usr/bin/firefox"), 60);
    saveClientRecord(m_db.data(), record);
    auto entry = m_db->rootGroup()->entriesRecursive().first();
    setEntryClientDecision(entry, record.id, AuthDecision::Allowed);

    EditEntryWidget editor;
    editor.loadEntry(entry, false, true, QStringLiteral("group"), m_db);

    auto view = editor.findChild<QTableView*>("decisionsView");
    VERIFY(view);
    COMPARE(view->model()->rowCount(), 1);
    view->setCurrentIndex(view->model()->index(0, 0));
    VERIFY(!editor.findChild<QWidget*>("decisionsEditor")->findChild<QPushButton*>("removeButton")->isEnabled());
    VERIFY(!view->model()->flags(view->model()->index(0, 1)).testFlag(Qt::ItemIsEditable));
    VERIFY(!editor.findChild<QWidget*>("decisionsEditor")->findChild<QPushButton*>("addButton")->isEnabled());
}

void TestGuiFdoSecrets::testEntryEditorHistoryRevert()
{
    FdoSecrets::settings()->setEnabled(true);
    auto record = makeRecord(QStringLiteral("firefox"), QStringLiteral("/usr/bin/firefox"), 60);
    saveClientRecord(m_db.data(), record);
    auto entry = m_db->rootGroup()->entriesRecursive().first();
    setEntryClientDecision(entry, record.id, AuthDecision::Allowed);

    // snapshot the authorized state into the entry history
    const auto originalTitle = entry->title();
    const auto historyBefore = entry->historyItems().size();
    entry->beginUpdate();
    entry->setTitle(QStringLiteral("renamed"));
    entry->endUpdate();
    COMPARE(entry->historyItems().size(), historyBefore + 1);
    COMPARE(entryClientDecisions(entry->historyItems().last()).value(record.id), AuthDecision::Allowed);

    setEntryClientDecision(entry, record.id, AuthDecision::Undecided);

    EditEntryWidget editor;
    editor.loadEntry(entry, false, false, QStringLiteral("group"), m_db);
    editor.switchToPage(EditEntryWidget::Page::History);
    auto historyView = editor.findChild<QTreeView*>("historyView");
    VERIFY(historyView);
    // newest first, with the entry's current state occupying row 0, so the
    // snapshot just taken is row 1
    historyView->setCurrentIndex(historyView->model()->index(1, 0));
    auto restoreButton = editor.findChild<QPushButton*>("restoreButton");
    VERIFY(restoreButton->isEnabled());
    restoreButton->click();

    // decisions live in the entry's customData like the browser integration
    // settings do, so a revert restores them along with everything else
    COMPARE(editor.findChild<QLineEdit*>("titleEdit")->text(), originalTitle);
    auto view = editor.findChild<QTableView*>("decisionsView");
    VERIFY(view);
    COMPARE(view->model()->rowCount(), 1);

    QSignalSpy finished(&editor, SIGNAL(editFinished(bool)));
    auto buttonBox = editor.findChild<QDialogButtonBox*>();
    VERIFY(buttonBox);
    buttonBox->button(QDialogButtonBox::Ok)->click();
    VERIFY(waitForSignal(finished, 1));
    COMPARE(entryClientDecisions(entry).value(record.id), AuthDecision::Allowed);
}

void TestGuiFdoSecrets::testAppSettingsAuthorizationColumn()
{
    FdoSecrets::settings()->setEnabled(true);
    auto service = enableService();
    VERIFY(service);

    SettingsClientModel model(*m_plugin->dbus(), m_plugin->dbTabs());
    COMPARE(model.rowCount({}), 1);
    const auto authzIndex = model.index(0, SettingsClientModel::ColumnAuthorization);
    const auto exePath = m_client->processInfo().exePath();
    VERIFY(!exePath.isEmpty());

    // an unknown client shows no authorization at all
    COMPARE(authzIndex.data().toString(), QStringLiteral("none"));

    // a record matching the connected client names the database it lives in
    auto record = makeRecord(QStringLiteral("fake"), exePath, 60);
    saveClientRecord(m_db.data(), record);
    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
    VERIFY(waitForSignal(changed, 1));
    const auto dbName = QFileInfo(m_db->filePath()).fileName();
    COMPARE(authzIndex.data().toString(), QStringLiteral("%1: fake").arg(dbName));

    // an executable whose content no longer matches must be re-authorized
    m_client.staticCast<FakeClient>()->hashes.insert(0, QStringLiteral("current"));
    record.rules.first().conditions << RuleCondition{
        0, RuleCondition::Kind::Hash, QStringLiteral("stale"), FdoSecrets::DefaultExeHashAlgo};
    saveClientRecord(m_db.data(), record);
    changed.clear();
    VERIFY(waitForSignal(changed, 1));
    COMPARE(authzIndex.data().toString(), QStringLiteral("%1: fake (executable changed)").arg(dbName));

    // a locked database cannot be consulted. Saving already dropped the cached
    // resolution, so the lock has nothing left to invalidate and the value is
    // recomputed on the next read.
    VERIFY(m_dbWidget->save());
    lockDatabaseInBackend();
    COMPARE(authzIndex.data().toString(), QStringLiteral("none"));
}

#undef VERIFY
#undef VERIFY2
#undef COMPARE
#define VERIFY(stmt) VERIFY2_RET(stmt, "")
#define VERIFY2 VERIFY2_RET
#define COMPARE COMPARE_RET

QSharedPointer<ServiceProxy> TestGuiFdoSecrets::enableService()
{
    FdoSecrets::settings()->setEnabled(true);
    VERIFY(m_plugin);
    m_plugin->updateServiceState();
    return getProxy<ServiceProxy>(QDBusObjectPath(DBUS_PATH_SECRETS));
}

QSharedPointer<SessionProxy> TestGuiFdoSecrets::openSession(const QSharedPointer<ServiceProxy>& service,
                                                            const QString& algo)
{
    VERIFY(service);

    if (algo == PlainCipher::Algorithm) {
        DBUS_GET2(output, sessPath, service->OpenSession(algo, QDBusVariant("")));

        return getProxy<SessionProxy>(sessPath);
    } else if (algo == DhIetf1024Sha256Aes128CbcPkcs7::Algorithm) {
        DBUS_GET2(output, sessPath, service->OpenSession(algo, QDBusVariant(m_clientCipher->negotiationOutput())));
        m_clientCipher->updateClientPublicKey(output.variant().toByteArray());
        return getProxy<SessionProxy>(sessPath);
    }
    QTest::qFail("Unsupported algorithm", __FILE__, __LINE__);
    return {};
}

QSharedPointer<CollectionProxy> TestGuiFdoSecrets::getDefaultCollection(const QSharedPointer<ServiceProxy>& service)
{
    VERIFY(service);
    DBUS_GET(collPath, service->ReadAlias("default"));
    return getProxy<CollectionProxy>(collPath);
}

QSharedPointer<ItemProxy> TestGuiFdoSecrets::getFirstItem(const QSharedPointer<CollectionProxy>& coll)
{
    VERIFY(coll);
    DBUS_GET(itemPaths, coll->items());
    VERIFY(!itemPaths.isEmpty());
    return getProxy<ItemProxy>(itemPaths.first());
}

Entry* TestGuiFdoSecrets::entryForItem(const QSharedPointer<ItemProxy>& item)
{
    VERIFY(item);
    DBUS_GET(attrs, item->attributes());
    const auto uuid = QUuid::fromRfc4122(QByteArray::fromHex(attrs.value(ItemAttributes::UuidKey).toLatin1()));
    VERIFY(!uuid.isNull());
    auto entry = m_db->rootGroup()->findEntryByUuid(uuid);
    VERIFY(entry);
    return entry;
}

QSharedPointer<ItemProxy> TestGuiFdoSecrets::createItem(const QSharedPointer<SessionProxy>& sess,
                                                        const QSharedPointer<CollectionProxy>& coll,
                                                        const QString& label,
                                                        const QString& pass,
                                                        const StringStringMap& attr,
                                                        bool replace,
                                                        bool expectPrompt,
                                                        bool expectUnlockPrompt)
{
    VERIFY(sess);
    VERIFY(coll);

    QVariantMap properties{
        {DBUS_INTERFACE_SECRET_ITEM + ".Label", QVariant::fromValue(label)},
        {DBUS_INTERFACE_SECRET_ITEM + ".Attributes", QVariant::fromValue(attr)},
    };

    wire::Secret ss;
    ss.session = QDBusObjectPath(sess->path());
    ss.value = pass.toLocal8Bit();
    ss.contentType = "plain/text";
    auto encrypted = m_clientCipher->encrypt(ss.unmarshal(m_plugin->dbus())).marshal();

    DBUS_GET2(itemPath, promptPath, coll->CreateItem(properties, encrypted, replace));

    auto prompt = getProxy<PromptProxy>(promptPath);
    VERIFY(prompt);
    QSignalSpy spyPromptCompleted(prompt.data(), SIGNAL(Completed(bool, QDBusVariant)));
    VERIFY(spyPromptCompleted.isValid());

    // drive the prompt
    DBUS_VERIFY(prompt->Prompt(""));

    bool unlockFound = driveUnlockDialog();
    COMPARE(unlockFound, expectUnlockPrompt);

    bool found = driveAccessControlDialog();
    COMPARE(found, expectPrompt);

    VERIFY(waitForSignal(spyPromptCompleted, 1));
    auto args = spyPromptCompleted.takeFirst();
    COMPARE(args.size(), 2);
    COMPARE(args.at(0).toBool(), false);
    itemPath = getSignalVariantArgument<QDBusObjectPath>(args.at(1));

    return getProxy<ItemProxy>(itemPath);
}

FdoSecrets::wire::Secret
TestGuiFdoSecrets::encryptPassword(QByteArray value, QString contentType, const QSharedPointer<SessionProxy>& sess)
{
    wire::Secret ss;
    ss.contentType = std::move(contentType);
    ss.value = std::move(value);
    ss.session = QDBusObjectPath(sess->path());
    return m_clientCipher->encrypt(ss.unmarshal(m_plugin->dbus())).marshal();
}

AccessControlDialog* TestGuiFdoSecrets::findAccessControlDialog()
{
    processEvents();
    for (auto w : QApplication::topLevelWidgets()) {
        if (!w->isWindow()) {
            continue;
        }
        auto dlg = qobject_cast<AccessControlDialog*>(w);
        if (dlg && dlg->isVisible()) {
            return dlg;
        }
    }
    return nullptr;
}

bool TestGuiFdoSecrets::clickAccessControlRow(AccessControlDialog* dlg, const QUuid& uuid)
{
    auto table = dlg->findChild<QTableView*>("itemsTable");
    VERIFY(table);
    auto model = table->model();
    for (int row = 0; row != model->rowCount(); ++row) {
        const auto index = model->index(row, 0);
        if (index.data(Qt::UserRole).toUuid() == uuid) {
            emit table->clicked(index);
            return true;
        }
    }
    return false;
}

bool TestGuiFdoSecrets::driveAccessControlDialog(bool remember, bool includeFutureEntries)
{
    processEvents();
    for (auto w : QApplication::topLevelWidgets()) {
        if (!w->isWindow()) {
            continue;
        }
        auto dlg = qobject_cast<AccessControlDialog*>(w);
        if (dlg && dlg->isVisible()) {
            auto rememberCheck = dlg->findChild<QCheckBox*>("rememberCheck");
            VERIFY(rememberCheck);
            rememberCheck->setChecked(remember);
            if (includeFutureEntries) {
                auto futureCheck = dlg->findChild<QCheckBox*>("futureCheck");
                VERIFY(futureCheck);
                futureCheck->setChecked(true);
            }

            dlg->done(AccessControlDialog::Allow);

            processEvents();
            VERIFY(dlg->isHidden());
            return true;
        }
    }
    return false;
}

bool TestGuiFdoSecrets::driveNewDatabaseWizard()
{
    // processEvents will block because the NewDatabaseWizard is shown using exec
    // which creates a local QEventLoop.
    // so we do a little trick here to get the return value back
    bool ret = false;
    QTimer::singleShot(0, this, [this, &ret]() {
        ret = [this]() -> bool {
            auto wizard = m_tabWidget->findChild<NewDatabaseWizard*>();
            VERIFY(wizard);

            COMPARE(wizard->currentId(), 0);
            wizard->next();
            wizard->next();
            COMPARE(wizard->currentId(), 2);

            // enter password
            auto* passwordEdit =
                wizard->findChild<PasswordWidget*>("enterPasswordEdit")->findChild<QLineEdit*>("passwordEdit");
            auto* passwordRepeatEdit =
                wizard->findChild<PasswordWidget*>("repeatPasswordEdit")->findChild<QLineEdit*>("passwordEdit");
            VERIFY(passwordEdit);
            VERIFY(passwordRepeatEdit);
            QTest::keyClicks(passwordEdit, "test");
            QTest::keyClick(passwordEdit, Qt::Key::Key_Tab);
            QTest::keyClicks(passwordRepeatEdit, "test");

            // save database to temporary file
            TemporaryFile tmpFile;
            VERIFY(tmpFile.open());
            tmpFile.close();
            fileDialog()->setNextFileName(tmpFile.fileName());

            // click Continue on the warning due to weak password
            MessageBox::setNextAnswer(MessageBox::ContinueWithWeakPass);
            wizard->accept();

            tmpFile.remove();
            return true;
        }();
    });
    processEvents();
    return ret;
}

bool TestGuiFdoSecrets::driveUnlockDialog(DatabaseWidget* target)
{
    processEvents();
    auto dbOpenDlg = m_tabWidget->findChild<DatabaseOpenDialog*>();
    VERIFY(dbOpenDlg);
    if (!dbOpenDlg->isVisible()) {
        return false;
    }
    dbOpenDlg->setActiveDatabaseTab(target);

    auto editPassword = dbOpenDlg->findChild<PasswordWidget*>("editPassword")->findChild<QLineEdit*>("passwordEdit");
    VERIFY(editPassword);
    editPassword->setFocus();
    QTest::keyClicks(editPassword, "a");
    QTest::keyClick(editPassword, Qt::Key_Enter);
    processEvents();
    return true;
}

bool TestGuiFdoSecrets::waitForSignal(QSignalSpy& spy, int expectedCount)
{
    processEvents();
    // If already expected count, do not wait and return immediately
    if (spy.count() == expectedCount) {
        return true;
    } else if (spy.count() > expectedCount) {
        return false;
    }
    spy.wait();
    COMPARE(spy.count(), expectedCount);
    return true;
}

#undef VERIFY
#define VERIFY QVERIFY
#undef COMPARE
#define COMPARE QCOMPARE
