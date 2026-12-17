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

#include "core/Clock.h"
#include "core/Config.h"
#include "core/Database.h"
#include "core/Group.h"
#include "core/Metadata.h"
#include "crypto/Crypto.h"
#include "gui/Application.h"
#include "gui/DatabaseTabWidget.h"
#include "gui/DatabaseWidget.h"
#include "gui/MessageBox.h"
#include "gui/entry/EditEntryWidget.h"
#include "gui/remote/DatabaseSettingsWidgetRemote.h"
#include "gui/remote/RemoteHandler.h"
#include "gui/remote/RemoteProcess.h"
#include "gui/remote/RemoteSyncController.h"
#include "keeshare/KeeShare.h"
#include "mock/MockClock.h"
#include "util/TemporaryFile.h"

#include <QCheckBox>
#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalSpy>
#include <QSpinBox>
#include <QTest>
#include <random>

using State = RemoteSyncController::State;

namespace
{
    QByteArray hashFile(const QString& path)
    {
        QFile file(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        return file.open(QIODevice::ReadOnly) && hash.addData(&file) ? hash.result() : QByteArray();
    }

    // Child process for the integration tests. No shell, network or platform-specific utilities.
    int helper(const QStringList& args)
    {
        auto action = args.value(2);
        if (action == "approval") {
            if (args.size() != 5 || !Crypto::init()) {
                return 1;
            }
            const QDir dir(args.at(3));
            const auto operation = args.at(4);
            const auto local = operation == "other" ? "other.ini" : "local.ini";
            Config::createConfigFromFile(dir.filePath("shared.ini"), dir.filePath(local));
            auto db = QSharedPointer<Database>::create();
            auto key = QSharedPointer<CompositeKey>::create();
            key->addKey(QSharedPointer<PasswordKey>::create("fixture"));
            if (!db->open(dir.filePath("local.kdbx"), key)) {
                return 2;
            }
            RemoteSettings settings(db);
            if (settings.profiles().size() != 1) {
                return 3;
            }
            const auto p = settings.profiles().first();
            if (operation == "approve") {
                if (settings.approved(p) || !settings.approve(p)) {
                    return 4;
                }
                settings.schedule.afterUnlock = true;
                settings.saveSettings();
                config()->sync();
                return 0;
            }
            const bool expected = operation == "restart";
            return settings.approved(p) == expected && settings.schedule.afterUnlock == expected ? 0 : 5;
        }
        if (action == "excess") {
            fputs(QByteArray(72000, 'a').constData(), stdout);
            return 0;
        }
        if (action == "echo") {
            QFile input;
            input.open(stdin, QIODevice::ReadOnly);
            fputs(input.readAll().constData(), stdout);
            return 0;
        }
        if (action == "wait") {
            QThread::sleep(30);
            return 0;
        }
        if (action == "fail") {
            fprintf(stderr, "private command output");
            return 7;
        }
        auto path = args.value(3);
        if (action == "hash") {
            auto result = hashFile(path);
            if (result.isEmpty()) {
                return 1;
            }
            printf("  %s\n", result.toHex().toUpper().constData());
            return 0;
        }
        if (action == "invalid") {
            printf("version 42\n");
            return 0;
        }
        if (args.size() != 5) {
            return 2;
        }
        if (action == "get") {
            return QFile::copy(path, args.at(4)) ? 0 : 1;
        }
        if (action == "put") {
            QFile::remove(path);
            return QFile::copy(args.at(4), path) ? 0 : 1;
        }
        return 3;
    }

    QString command(const QString& action, const QString& path = {})
    {
        auto text = QStringLiteral("\"%1\" --helper %2").arg(QCoreApplication::applicationFilePath(), action);
        if (!path.isEmpty()) {
            text += QStringLiteral(" \"%1\"").arg(path);
        }
        if (action == "get" || action == "put") {
            text += " {TEMP_DATABASE}";
        }
        return text;
    }

    RemoteParams profile(const QString& name, const QString& path)
    {
        return {name, {command("get", path), {}}, {command("put", path), {}}, {command("hash", path), {}}};
    }

    Entry* add(Database* db, const QString& title)
    {
        auto* entry = new Entry();
        entry->setUuid(QUuid::createUuid());
        entry->setTitle(title);
        entry->attributes()->set(EntryAttributes::PasswordKey, "synthetic", true);
        entry->setGroup(db->rootGroup());
        return entry;
    }

    QSharedPointer<Database> createDatabase(const QString& name)
    {
        auto db = QSharedPointer<Database>::create();
        auto key = QSharedPointer<CompositeKey>::create();
        key->addKey(QSharedPointer<PasswordKey>::create("fixture"));
        db->setKdf(QSharedPointer<AesKdf>::create(false));
        db->kdf()->setRounds(100);
        db->setKey(key, true, true);
        db->metadata()->setName(name);
        db->rootGroup()->setName("Root");
        return db;
    }

    bool contains(Database* db, const QString& title)
    {
        for (auto* entry : db->rootGroup()->entriesRecursive()) {
            if (entry->title() == title) {
                return true;
            }
        }
        return false;
    }

    bool entered(const QSignalSpy& spy, State state)
    {
        return std::any_of(spy.cbegin(), spy.cend(), [state](const auto& args) {
            return args.first().template value<State>() == state;
        });
    }

    class ControlledProcess : public RemoteProcess
    {
    public:
        using RemoteProcess::RemoteProcess;
        std::function<void(ControlledProcess*, QString)> onStart;

        QString temporaryPath;
        void start(const RemoteCommand& cmd, const QString& file, const QString&, bool) override
        {
            temporaryPath = file;
            onStart(this, cmd.command);
        }
    };
} // namespace

class TestRemoteSync : public QObject
{
    Q_OBJECT
private slots:
    void initTestCase()
    {
        QVERIFY(Crypto::init());
        const auto configFile = TemporaryFile::createTempConfigFile();
        Config::createConfigFromFile(configFile, configFile);
        Application::bootstrap();
        KeeShare::init(this);
        m_tabs.reset(new DatabaseTabWidget());
    }

    void init()
    {
        config()->resetToDefaults();
        config()->set(Config::AutoSaveAfterEveryChange, false);
        config()->set(Config::AutoSaveOnExit, false);
        m_dir.reset(new QTemporaryDir(QDir::tempPath() + "/test remote XXXXXX"));
        QVERIFY(m_dir->isValid());
        m_db = createDatabase("Local");
        add(m_db.data(), "Netflix");
        QVERIFY(m_db->saveAs(m_dir->filePath("local.kdbx")));
    }

    void cleanup()
    {
        m_widget.reset();
        m_db.clear();
        RemoteHandler::setRemoteProcessFunc({});
        m_dir.reset();
    }

    void checksums()
    {
        const auto hash = hashFile(m_db->filePath());
        QCOMPARE(hash.size(), 32);
        QCOMPARE(RemoteHandler::parseChecksum(" \n" + hash.toHex().toUpper() + "\t"), hash);
        for (const auto& invalid : QList<QByteArray>{
                 {}, "84", hash.toHex().left(63), hash.toHex() + "  file", QByteArray(64, 'x'), hash.toHex() + '\0'}) {
            QVERIFY(RemoteHandler::parseChecksum(invalid).isEmpty());
        }
    }

    void settings()
    {
        auto p = profile("Test", m_dir->filePath("target"));
        RemoteSettings settings(m_db);
        QVERIFY(!settings.schedule.enabled());
        QCOMPARE(settings.schedule.interval, 60);
        settings.setProfile(p);
        settings.saveSettings();
        QVERIFY(!RemoteSettings(m_db).approved(p));
        settings.schedule.afterSave = true;
        QVERIFY(settings.approve(p));
        settings.saveSettings();
        QVERIFY(m_db->save());
        RemoteSettings loaded(m_db);
        QVERIFY(loaded.approved(p));
        QVERIFY(loaded.schedule.afterSave);
        QCOMPARE(loaded.profiles().size(), 1);
        QVERIFY(loaded.profiles().first() == p);
        for (auto member : {&RemoteParams::check, &RemoteParams::download, &RemoteParams::upload}) {
            auto changed = p;
            (changed.*member).command += " --other";
            QVERIFY(!loaded.approved(changed));
            changed = p;
            (changed.*member).input = "extra";
            QVERIFY(!loaded.approved(changed));
            changed = p;
            (changed.*member).timeoutMsec++;
            QVERIFY(loaded.approved(changed));
            (changed.*member).timeoutMsec = -1;
            QVERIFY(!loaded.approved(changed));
        }
        auto copy = m_dir->filePath("copy.kdbx");
        QVERIFY(QFile::copy(m_db->filePath(), copy));
        auto imported = QSharedPointer<Database>::create();
        QVERIFY(imported->open(copy, m_db->key()));
        QVERIFY(!RemoteSettings(imported).approved(p));
        QVERIFY(!RemoteSettings(imported).schedule.enabled());
        loaded.revoke(p.name);
        loaded.saveSettings();
        QVERIFY(!RemoteSettings(m_db).approved(p));
        m_db->metadata()->customData()->set(CustomData::RemoteProgramSettings,
                                            R"([{"name":"old","uploadCommand":"legacy"}])");
        const auto old = RemoteSettings(m_db).profiles().first();
        QCOMPARE(old.upload.timeoutMsec, 10000);
        QVERIFY(old.check.command.isEmpty());
    }

    void restart()
    {
        RemoteSettings settings(m_db);
        settings.setProfile(profile("Test", m_dir->filePath("target")));
        settings.saveSettings();
        QVERIFY(m_db->save());
        const auto initial = hashFile(m_db->filePath());
        // Separate processes avoid sharing QSettings' in-process cache. All
        // three read the same KDBX and roaming settings file.
        for (const auto* operation : {"approve", "restart", "other"}) {
            QCOMPARE(QProcess::execute(QCoreApplication::applicationFilePath(),
                                       {"--helper", "approval", m_dir->path(), operation}),
                     0);
            QCOMPARE(hashFile(m_db->filePath()), initial);
        }
    }

    void existingApproval()
    {
        auto p = profile("Test", m_dir->filePath("target"));
        p.check = {};
        p.upload.timeoutMsec = 23000;
        RemoteSettings settings(m_db);
        settings.setProfile(p);
        settings.saveSettings();
        QVERIFY(m_db->save());

        // Recreate the previous local format using the original JSON and paths.
        auto json = m_db->metadata()->customData()->value(CustomData::RemoteProgramSettings);
        auto commands = QJsonDocument::fromJson(json.toUtf8()).array().first().toObject();
        commands["downloadPath"] = p.download.program();
        commands["uploadPath"] = p.upload.program();
        commands["checkPath"] = p.check.program();
        const auto sha = [](const QByteArray& data) {
            return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
        };
        const auto identity = QString::fromLatin1(
            sha(m_db->rootGroup()->uuid().toRfc4122() + m_db->canonicalFilePath().toUtf8()).toHex());
        const auto id = QString::fromLatin1(sha(p.name.toUtf8()).toHex());
        const auto oldHash = sha(QJsonDocument(commands).toJson(QJsonDocument::Compact));
        const auto last = hashFile(m_db->filePath());
        QVariantMap approval{{"fingerprint", oldHash}, {"local", last}};
        QVariantMap local{{"profiles", QVariantMap{{id, approval}}}};
        config()->set(Config::RemoteSync, QVariantMap{{identity, local}});
        auto modified = p;
        modified.upload.input = "different";
        commands["uploadCommandInput"] = modified.upload.input;
        m_db->metadata()->customData()->set(CustomData::RemoteProgramSettings,
                                            QString::fromUtf8(QJsonDocument(QJsonArray{commands}).toJson()));
        QVERIFY(!RemoteSettings(m_db).approved(modified));
        m_db->metadata()->customData()->set(CustomData::RemoteProgramSettings, json);
        RemoteSettings migrated(m_db);
        QVERIFY(migrated.approved(p));
        p.upload.timeoutMsec = 7000;
        p.check.timeoutMsec = 17000;
        migrated.setProfile(p);
        migrated.saveSettings();
        RemoteSettings reopened(m_db);
        QVERIFY(reopened.approved(p));
        QCOMPARE(reopened.checkpoint(p).local, last);
    }

    void settingsPage()
    {
        auto p = profile("Example", m_dir->filePath("target"));
        RemoteSettings settings(m_db);
        settings.setProfile(p);
        settings.saveSettings();
        DatabaseSettingsWidgetRemote page;
        page.loadSettings(m_db);
        auto* list = page.findChild<QListWidget*>("settingsListWidget");
        auto* interval = page.findChild<QSpinBox*>("syncInterval");
        auto* periodic = page.findChild<QCheckBox*>("syncPeriodically");
        QVERIFY(list && interval && periodic);
        QCOMPARE(list->item(0)->checkState(), Qt::Unchecked);
        QCOMPARE(interval->value(), 60);
        QVERIFY(!interval->isEnabled());
        periodic->setChecked(true);
        QVERIFY(interval->isEnabled());
        for (auto seconds : {1, 10, 30, 60, INT_MAX, 0}) {
            interval->setValue(seconds);
            QCOMPARE(interval->value(), seconds);
        }
        list->item(0)->setCheckState(Qt::Checked);
        MessageBox::setNextAnswer(MessageBox::Cancel);
        QVERIFY(!page.saveSettings());
        QVERIFY(!RemoteSettings(m_db).approved(p));
        MessageBox::setNextAnswer(MessageBox::Yes);
        QVERIFY(page.saveSettings());
        QVERIFY(RemoteSettings(m_db).approved(p));
        QCOMPARE(RemoteSettings(m_db).schedule.interval, 0);
        page.loadSettings(m_db);
        QCOMPARE(list->item(0)->checkState(), Qt::Checked);
        page.findChild<QLineEdit*>("checkCommand")->setText(command("invalid"));
        page.findChild<QPushButton*>("saveSettingsButton")->click();
        QCOMPARE(list->item(0)->checkState(), Qt::Checked);
        MessageBox::setNextAnswer(MessageBox::Cancel);
        QVERIFY(!page.saveSettings());
        QVERIFY(RemoteSettings(m_db).approved(p));
        MessageBox::setNextAnswer(MessageBox::Yes);
        QVERIFY(page.saveSettings());
        QVERIFY(!RemoteSettings(m_db).approved(p));
        p.check.command = command("invalid");
        QVERIFY(RemoteSettings(m_db).approved(p));
        page.loadSettings(m_db);
        QCOMPARE(list->item(0)->checkState(), Qt::Checked);
        page.findChild<QSpinBox*>("checkTimeoutSec")->setValue(17);
        page.findChild<QPushButton*>("saveSettingsButton")->click();
        periodic->setChecked(false);
        interval->setValue(15);
        page.findChild<QCheckBox*>("syncAfterSave")->setChecked(true);
        MessageBox::setNextAnswer(MessageBox::Cancel);
        QVERIFY(page.saveSettings());
        p.check.timeoutMsec = 17000;
        QVERIFY(RemoteSettings(m_db).approved(p));
        page.findChild<QPlainTextEdit*>("inputForUpload")->setPlainText("changed input");
        page.findChild<QPushButton*>("saveSettingsButton")->click();
        QCOMPARE(list->item(0)->checkState(), Qt::Checked);
        QVERIFY(!page.saveSettings());
        MessageBox::setNextAnswer(MessageBox::Yes);
        QVERIFY(page.saveSettings());
        p.upload.input = "changed input";
        QVERIFY(RemoteSettings(m_db).approved(p));
        page.findChild<QPushButton*>("removeSettingsButton")->click();
        QCOMPARE(list->count(), 0);
        QVERIFY(page.saveSettings());
        QVERIFY(RemoteSettings(m_db).profiles().isEmpty());
    }

    void mixed()
    {
        QList<RemoteParams> profiles;
        QStringList paths;
        const auto tombstone = QUuid::createUuid();
        for (int i = 0; i < 4; ++i) {
            const QString name = QString::number(i);
            const auto path = m_dir->filePath(name + " remote.kdbx");
            paths << path;
            auto db = createDatabase(name);
            auto* entry = add(db.data(), name);
            auto p = profile(name, path);
            if (i == 1) {
                p.check = {};
                auto* group = new Group();
                group->setUuid(QUuid::createUuid());
                group->setName("Group");
                group->setParent(db->rootGroup());
                entry->setGroup(group);
                db->setCompressionAlgorithm(Database::CompressionNone);
            }
            if (i == 2) {
                db->setCipher(KeePass2::CIPHER_CHACHA20);
                entry->attachments()->set("test", QByteArray(4096, 'z'));
                db->addDeletedObject(tombstone);
            }
            if (i == 3) {
                p.upload = {};
            }
            profiles << p;
            db->metadata()->customData()->set(CustomData::RemoteProgramSettings, "private-" + name);
            QVERIFY(db->saveAs(path));
        }
        auto backup = profile("backup", m_dir->filePath("backup.kdbx"));
        backup.download = {};
        profiles << backup;
        auto failed = profile("timeout", {});
        failed.check = {command("wait"), {}, 150};
        profiles << failed;
        const auto sourceHash = hashFile(paths.last());
        configure(profiles);
        QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY_WITH_TIMEOUT(entered(states, State::Uploading), 15000);
        QTRY_COMPARE_WITH_TIMEOUT(m_sync->state(), State::Pending, 15000);
        QVERIFY(m_sync->details().contains("timed out"));
        QVERIFY(entered(states, State::Saving));
        QVERIFY(entered(states, State::Verifying));
        QCOMPARE(hashFile(m_dir->filePath("backup.kdbx")), hashFile(m_db->filePath()));
        QCOMPARE(hashFile(paths.last()), sourceHash);
        QVERIFY(!m_db->isModified());
        QVERIFY(m_db->containsDeletedObject(tombstone));
        for (int i = 0; i < 3; ++i) {
            Database db;
            QVERIFY(db.open(paths[i], m_db->key()));
            QCOMPARE(db.metadata()->name(), QString::number(i));
            QCOMPARE(db.metadata()->customData()->value(CustomData::RemoteProgramSettings),
                     "private-" + QString::number(i));
            QCOMPARE(db.rootGroup()->entriesRecursive().size(), 5);
            QVERIFY(contains(&db, "Netflix"));
            QVERIFY(contains(&db, "3"));
            QVERIFY(db.rootGroup()->findChildByName("Group"));
            QVERIFY(db.containsDeletedObject(tombstone));
            QCOMPARE(db.cipher(), i == 2 ? KeePass2::CIPHER_CHACHA20 : KeePass2::CIPHER_AES256);
            QCOMPARE(db.compressionAlgorithm(), i == 1 ? Database::CompressionNone : Database::CompressionGZip);
            QCOMPARE(RemoteSettings(m_db).checkpoint(profiles[i]).remote, hashFile(paths[i]));
        }
        states.clear();
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(entered(states, State::Downloading));
        QTRY_COMPARE(m_sync->state(), State::Pending);
        QVERIFY(!entered(states, State::Merging));
        QVERIFY(!entered(states, State::Uploading));
    }

    void savedOnly()
    {
        const auto remote = m_dir->filePath("remote.kdbx");
        auto phone = createDatabase("Phone");
        add(phone.data(), "Amazon");
        QVERIFY(phone->saveAs(remote));
        auto p = profile("Phone", remote);
        configure({p});
        m_widget->createEntry();
        auto* editor = m_widget->findChild<EditEntryWidget*>("editEntryWidget");
        QVERIFY(editor);
        auto* title = editor->findChild<QLineEdit*>("titleEdit");
        QVERIFY(title);
        title->setText("Crunchyroll");
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY_WITH_TIMEOUT(RemoteSettings(m_db).checkpoint(p).success.isValid(), 10000);
        QCOMPARE(title->text(), "Crunchyroll");
        QVERIFY(m_widget->isEntryEditActive());
        QVERIFY(contains(m_db.data(), "Amazon"));
        for (const auto& path : {remote, m_db->filePath()}) {
            Database db;
            QVERIFY(db.open(path, m_db->key()));
            QVERIFY(contains(&db, "Amazon"));
            QVERIFY(contains(&db, "Netflix"));
            QVERIFY(!contains(&db, "Crunchyroll"));
        }
    }

    void uploadOnly()
    {
        auto backup = m_dir->filePath("backup.kdbx");
        auto p = profile("Backup", backup);
        p.download = {};
        p.check.command = command("fail");
        configure({p});
        QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
        add(m_db.data(), "Unsaved");
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(RemoteSettings(m_db).checkpoint(p).success.isValid());
        QCOMPARE(hashFile(backup), hashFile(m_db->filePath()));
        QVERIFY(!entered(states, State::Merging));
        QVERIFY(!entered(states, State::Downloading));
        states.clear();
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(entered(states, State::Idle));
        QVERIFY(!entered(states, State::Uploading));
        QVERIFY(m_db->save());
        QTRY_VERIFY(entered(states, State::Uploading));
        QTRY_COMPARE(m_sync->state(), State::Idle);
        Database db;
        QVERIFY(db.open(backup, m_db->key()));
        QVERIFY(contains(&db, "Unsaved"));
    }

    void downloadOnly()
    {
        auto remote = m_dir->filePath("source.kdbx");
        auto phone = createDatabase("Phone");
        add(phone.data(), "Incoming");
        QVERIFY(phone->saveAs(remote));
        const auto initial = hashFile(remote);
        auto p = profile("Source", remote);
        p.upload = {};
        configure({p});
        QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(RemoteSettings(m_db).checkpoint(p).success.isValid());
        QVERIFY(contains(m_db.data(), "Incoming"));
        QCOMPARE(hashFile(remote), initial);
        QVERIFY(!entered(states, State::Uploading));
        states.clear();
        add(m_db.data(), "Another");
        QVERIFY(m_db->save());
        QTRY_VERIFY(entered(states, State::Idle));
        QVERIFY(!entered(states, State::Downloading));
        QVERIFY(!entered(states, State::Merging));
        QVERIFY(!entered(states, State::Uploading));
    }

    void conflict_data()
    {
        QTest::addColumn<int>("choice");
        QTest::newRow("keep") << int(MessageBox::Save);
        QTest::newRow("use-remote") << int(MessageBox::Discard);
        QTest::newRow("cancel") << int(MessageBox::Cancel);
    }

    void conflict()
    {
        QFETCH(int, choice);
        auto path = m_dir->filePath("phone.kdbx");
        auto phone = createDatabase("Phone");
        auto* local = m_db->rootGroup()->entries().first();
        auto* entry = add(phone.data(), "Updated");
        entry->setUuid(local->uuid());
        auto info = local->timeInfo();
        info.setLastModificationTime(info.lastModificationTime().addSecs(60));
        entry->setTimeInfo(info);
        QVERIFY(phone->saveAs(path));
        auto p = profile("Phone", path);
        configure({p});
        QVERIFY(QMetaObject::invokeMethod(m_widget.data(), "switchToEntryEdit", Q_ARG(Entry*, local)));
        auto* editor = m_widget->findChild<EditEntryWidget*>("editEntryWidget");
        auto* title = editor->findChild<QLineEdit*>("titleEdit");
        title->selectAll();
        QTest::keyClicks(title, "Draft");
        QVERIFY(editor->isModified());
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(RemoteSettings(m_db).checkpoint(p).success.isValid());
        QCOMPARE(title->text(), "Draft");
        QVERIFY(contains(m_db.data(), "Updated"));
        MessageBox::setNextAnswer(MessageBox::Button(choice));
        bool accepted = false;
        QVERIFY(QMetaObject::invokeMethod(editor, "commitEntry", Q_RETURN_ARG(bool, accepted)));
        QCOMPARE(accepted, choice != MessageBox::Cancel);
        QCOMPARE(title->text(), choice == MessageBox::Discard ? "Updated" : "Draft");
        QVERIFY(contains(m_db.data(), choice == MessageBox::Save ? "Draft" : "Updated"));
        Database saved;
        QVERIFY(saved.open(m_db->filePath(), m_db->key()));
        QVERIFY(contains(&saved, "Updated"));
        QVERIFY(!contains(&saved, "Draft"));
        if (choice == MessageBox::Save) {
            QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
            QVERIFY(m_db->save());
            QTRY_VERIFY(entered(states, State::Idle));
            QVERIFY(entered(states, State::Verifying));
            Database verified;
            QVERIFY(verified.open(path, m_db->key()));
            QVERIFY(contains(&verified, "Draft"));
            const auto history = verified.rootGroup()->entries().first()->historyItems();
            QVERIFY(std::any_of(
                history.cbegin(), history.cend(), [](const Entry* item) { return item->title() == "Updated"; }));
        }
    }

    void changedRemote()
    {
        const auto path = m_dir->filePath("other.kdbx");
        auto p = profile("Remote", path);
        configure({p});
        QVERIFY(QFile::copy(m_db->filePath(), path));
        QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(entered(states, State::Idle));
        QVERIFY(!entered(states, State::Downloading));
        QVERIFY(!entered(states, State::Merging));
        states.clear();
        add(m_db.data(), "New");
        QVERIFY(m_db->save());
        QTRY_VERIFY(entered(states, State::Idle));
        QVERIFY(entered(states, State::Uploading));
        QVERIFY(entered(states, State::Verifying));
        QVERIFY(!entered(states, State::Saving));
        const auto before = RemoteSettings(m_db).checkpoint(p);
        QCOMPARE(before.remote, hashFile(path));
        QCOMPARE(before.local, hashFile(m_db->filePath()));
        QVERIFY(before.remote != before.local);
        Database remote;
        QVERIFY(remote.open(path, m_db->key()));
        QVERIFY(contains(&remote, "New"));
        auto* old = remote.rootGroup()->entries().first();
        auto uuid = old->uuid();
        delete old;
        add(&remote, "From phone");
        QVERIFY(remote.save());
        config()->set(Config::AutoSaveAfterEveryChange, true);
        QSignalSpy saved(m_db.data(), &Database::fileSaved);
        states.clear();
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(entered(states, State::Idle));
        QVERIFY(entered(states, State::Saving));
        QVERIFY(!m_db->rootGroup()->findEntryByUuid(uuid));
        QVERIFY(m_db->containsDeletedObject(uuid));
        QVERIFY(contains(m_db.data(), "From phone"));
        // Allow the database's 150 ms modification timer to fire. The merge
        // must not cause another autosave and trigger a second sync.
        QVERIFY(!saved.wait(300));
        QVERIFY(saved.isEmpty());
        QVERIFY(!m_db->isModified());
        QCOMPARE(states.count({QVariant::fromValue(State::Checking)}), 1);
    }

    void invalidCommand()
    {
        auto path = m_dir->filePath("remote");
        auto bad = profile("bad", path);
        bad.check.command = command("invalid");
        auto failed = profile("failed", path);
        failed.check = {};
        failed.download.command = command("fail");
        configure({bad, failed});
        QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
        QSignalSpy manual(m_widget.data(), &DatabaseWidget::databaseSyncFailed);
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(m_sync->details().contains("SHA-256"));
        QVERIFY(m_sync->details().contains("status code 7"));
        QVERIFY(!m_sync->details().contains("private command output"));
        QVERIFY(!QFileInfo::exists(path));
        QVERIFY(!entered(states, State::Uploading));
        QVERIFY(!entered(states, State::Merging));
        QCOMPARE(manual.size(), 0);
    }

    void stress()
    {
        const auto p = profile("test", m_dir->filePath("remote"));
        int checks = 0;
        const auto digest = hashFile(m_db->filePath());
        auto* clock = new MockClock();
        MockClock::setup(clock);
        const auto teardown = qScopeGuard([] { MockClock::teardown(); });
        QPointer<ControlledProcess> held;
        mock([&](ControlledProcess* process, const QString& cmd) {
            QCOMPARE(cmd, p.check.command);
            checks++;
            if (checks == 1) {
                held = process;
            } else {
                emit process->finished(hashFile(m_db->filePath()).toHex(), {});
            }
        });
        configure({p}, {true, true, true, true, true, 1});
        QCoreApplication::processEvents();
        QCOMPARE(checks, 0);
        emit m_widget->databaseUnlocked();
        QTRY_COMPARE(checks, 1);
        for (int i = 0; i < 1000; ++i) {
            emit m_widget->databaseUnlocked();
        }
        for (int i = 0; i < 30; ++i) {
            clock->advanceSecond(1);
            QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
        }
        QCOMPARE(checks, 1);
        for (int i = 0; i < 100; ++i) {
            m_db->metadata()->setName(QString::number(i));
            QVERIFY(m_db->save());
        }
        QCOMPARE(checks, 1);
        emit held->finished(digest.toHex(), {});
        QTRY_COMPARE(checks, 2);
        QTRY_COMPARE(m_sync->state(), State::Idle);
        QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
        for (int i = 0; i < 1000; ++i) {
            clock->advanceSecond(1);
            QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
            QCoreApplication::processEvents();
        }
        QCOMPARE(checks, 1002);
        QVERIFY(!entered(states, State::Merging));
        QVERIFY(!entered(states, State::Downloading));
        QVERIFY(!entered(states, State::Saving));
        QVERIFY(!entered(states, State::Uploading));
        QVERIFY(QMetaObject::invokeMethod(m_sync, "focusReturned"));
        QTRY_COMPARE(checks, 1003);
        QTRY_COMPARE(m_sync->state(), State::Idle);
        QVERIFY(QMetaObject::invokeMethod(m_sync, "reconnected"));
        QTRY_COMPARE(checks, 1004);
    }

    void offline()
    {
        auto p = profile("remote", m_dir->filePath("missing"));
        auto* clock = new MockClock();
        MockClock::setup(clock);
        const auto teardown = qScopeGuard([] { MockClock::teardown(); });
        int checks = 0;
        mock([&](ControlledProcess* process, const QString&) {
            ++checks;
            if (checks < 4) {
                emit process->finished({}, "offline");
            } else {
                emit process->finished(hashFile(m_db->filePath()).toHex(), {});
            }
        });
        configure({p}, {true, false, false, true, true, 0});
        QTRY_COMPARE(checks, 1);
        QTRY_COMPARE(m_sync->state(), State::Pending);
        add(m_db.data(), "Offline");
        QVERIFY(m_db->save());
        for (int i = 1; i <= 30; ++i) {
            clock->advanceSecond(1);
            QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
            QCoreApplication::processEvents();
            QCOMPARE(checks, i < 5 ? 1 : i < 15 ? 2 : 3);
        }
        QVERIFY(QMetaObject::invokeMethod(m_sync, "reconnected"));
        QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
        QCOMPARE(checks, 4);
        m_sync->cancel();
        Database saved;
        QVERIFY(saved.open(m_db->filePath(), m_db->key()));
        QVERIFY(contains(&saved, "Offline"));
    }

    void reachability()
    {
        using Reachability = QNetworkInformation::Reachability;
        const auto p = profile("Test", m_dir->filePath("remote"));
        auto* clock = new MockClock();
        MockClock::setup(clock);
        const auto teardown = qScopeGuard([] { MockClock::teardown(); });
        int calls = 0;
        mock([&](ControlledProcess* process, const QString&) {
            ++calls;
            emit process->finished({}, "offline");
        });
        configure({p}, {false, true, false, true, true, 5});
        auto notify = [this](Reachability next) {
            QVERIFY(QMetaObject::invokeMethod(
                m_sync, "reachabilityChanged", Q_ARG(QNetworkInformation::Reachability, next)));
        };
        notify(Reachability::Disconnected);
        notify(Reachability::Unknown);
        QCoreApplication::processEvents();
        QCOMPARE(calls, 0);
        emit m_widget->databaseUnlocked();
        QTRY_COMPARE(calls, 1);
        QTRY_COMPARE(m_sync->state(), State::Pending);

        // A reachable intranet or LAN might be enough for the configured command.
        for (auto next : {Reachability::Local, Reachability::Site, Reachability::Online}) {
            const int expected = calls + 1;
            notify(next);
            QTRY_COMPARE(calls, expected);
            QTRY_COMPARE(m_sync->state(), State::Pending);
            notify(next);
            QCoreApplication::processEvents();
            QCOMPARE(calls, expected);
        }
        notify(Reachability::Site);
        QCoreApplication::processEvents();
        QCOMPARE(calls, 4);
        notify(Reachability::Online);
        QTRY_COMPARE(calls, 5);
        QTRY_COMPARE(m_sync->state(), State::Pending);
        clock->advanceSecond(4);
        QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
        QCOMPARE(calls, 5);
        clock->advanceSecond(1);
        QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
        QCOMPARE(calls, 6);
    }

    void transferFailure_data()
    {
        QTest::addColumn<QString>("failure");
        for (const auto* failure : {"check", "before upload", "upload", "after upload", "close", "lock"}) {
            QTest::newRow(failure) << QString::fromLatin1(failure);
        }
    }

    void transferFailure()
    {
        QFETCH(QString, failure);
        const auto path = m_dir->filePath("target.kdbx");
        const auto p = profile("remote", path);
        configure({p});
        QVERIFY(QFile::copy(m_db->filePath(), path));
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(RemoteSettings(m_db).checkpoint(p).success.isValid());
        const auto last = RemoteSettings(m_db).checkpoint(p);
        int checks = 0;
        int uploads = 0;
        int downloads = 0;
        QPointer<ControlledProcess> held;
        mock([&](ControlledProcess* process, const QString& cmd) {
            if (cmd == p.check.command) {
                ++checks;
                const bool fail = (failure == "check" && checks == 1) || (failure == "before upload" && checks == 2)
                                  || (failure == "after upload" && checks == 3);
                // Even valid output is unusable if the command failed.
                emit process->finished(hashFile(path).toHex(), fail ? "check failed" : QString());
            } else if (cmd == p.download.command) {
                ++downloads;
                QVERIFY(QFile::copy(path, process->temporaryPath));
                emit process->finished({}, {});
            } else {
                QCOMPARE(cmd, p.upload.command);
                ++uploads;
                if (failure == "lock" || failure == "close") {
                    held = process;
                } else if (failure == "upload") {
                    emit process->finished({}, "upload failed");
                } else {
                    QVERIFY(QFile::remove(path));
                    QVERIFY(QFile::copy(process->temporaryPath, path));
                    emit process->finished({}, {});
                }
            }
        });
        add(m_db.data(), "Offline");
        QVERIFY(m_db->save());
        const auto localPath = m_db->filePath();
        auto key = m_db->key();
        if (failure == "lock" || failure == "close") {
            QTRY_VERIFY(held);
            const auto directory = QFileInfo(held->temporaryPath).absoluteDir();
            QVERIFY(failure == "lock" ? m_widget->lock() : m_widget->close());
            QVERIFY(!held);
            QTRY_VERIFY(!directory.exists());
        } else {
            QTRY_VERIFY(checks > 0);
            QTRY_COMPARE(m_sync->state(), State::Pending);
        }
        QCOMPARE(downloads, failure == "check" ? 0 : 1);
        QCOMPARE(uploads, failure == "check" || failure == "before upload" ? 0 : 1);
        auto reopened = QSharedPointer<Database>::create();
        QVERIFY(reopened->open(localPath, key));
        QVERIFY(contains(reopened.data(), "Offline"));
        const auto after = RemoteSettings(reopened).checkpoint(p);
        QCOMPARE(after.local, last.local);
        QCOMPARE(after.remote, last.remote);
        QCOMPARE(after.success, last.success);
    }

    void saveDuringUpload()
    {
        auto p = profile("backup", m_dir->filePath("backup.kdbx"));
        p.download = {};
        QList<QPointer<ControlledProcess>> pending;
        mock([&](ControlledProcess* process, const QString& cmd) {
            QCOMPARE(cmd, p.upload.command);
            pending << process;
        });
        configure({p});
        auto initial = hashFile(m_db->filePath());
        emit m_widget->databaseUnlocked();
        QTRY_COMPARE(pending.size(), 1);
        add(m_db.data(), "Later change");
        QVERIFY(m_db->save());
        auto latest = hashFile(m_db->filePath());
        QVERIFY(initial != latest);
        emit m_widget->databaseUnlocked();
        QVERIFY(QMetaObject::invokeMethod(m_sync, "focusReturned"));
        QVERIFY(QMetaObject::invokeMethod(m_sync, "reconnected"));
        QCoreApplication::processEvents();
        QCOMPARE(pending.size(), 1);
        QCOMPARE(hashFile(pending.first()->temporaryPath), initial);
        emit pending.first()->finished({}, {});
        QTRY_COMPARE(pending.size(), 2);
        QCOMPARE(hashFile(pending.last()->temporaryPath), latest);
        QCOMPARE(RemoteSettings(m_db).checkpoint(p).local, initial);
        emit pending.last()->finished({}, {});
        QTRY_COMPARE(m_sync->state(), State::Idle);
        QCOMPARE(RemoteSettings(m_db).checkpoint(p).local, latest);
        QCOMPARE(pending.size(), 2);
    }

    void timeoutAfterReconnect()
    {
        const auto p = profile("Test", m_dir->filePath("remote"));
        auto* clock = new MockClock();
        MockClock::setup(clock);
        const auto teardown = qScopeGuard([] { MockClock::teardown(); });
        QList<QPointer<ControlledProcess>> calls;
        mock([&](ControlledProcess* process, const QString&) { calls << process; });
        configure({p}, {false, true, false, true, true, 5});
        emit m_widget->databaseUnlocked();
        QTRY_COMPARE(calls.size(), 1);
        for (int delay : {5, 10, 20, 40}) {
            emit calls.last()->finished({}, "offline");
            QTRY_COMPARE(m_sync->state(), State::Pending);
            clock->advanceSecond(delay);
            QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
        }
        QCOMPARE(calls.size(), 5);
        QVERIFY(QMetaObject::invokeMethod(m_sync, "reconnected"));
        QCoreApplication::processEvents();
        QCOMPARE(calls.size(), 5);
        emit calls.last()->finished({}, "timed out");
        QTRY_COMPARE_WITH_TIMEOUT(calls.size(), 6, 1000);
        // A slow successful retry must still get a full interval after completion.
        clock->advanceSecond(12);
        emit calls.last()->finished(hashFile(m_db->filePath()).toHex(), {});
        QTRY_COMPARE(m_sync->state(), State::Idle);
        clock->advanceSecond(4);
        QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
        QCOMPARE(calls.size(), 6);
        clock->advanceSecond(1);
        QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
        QCOMPARE(calls.size(), 7);
    }

    void interveningRemoteWrite()
    {
        auto path = m_dir->filePath("remote.kdbx");
        auto remote = createDatabase("Phone");
        add(remote.data(), "From phone");
        QVERIFY(remote->saveAs(path));
        add(remote.data(), "Concurrent change");
        const auto next = m_dir->filePath("concurrent.kdbx");
        QVERIFY(remote->saveAs(next));
        const auto p = profile("Test", path);
        configure({p});
        int uploads = 0;
        int downloads = 0;
        int checksBeforeUpload = 0;
        mock([&](ControlledProcess* process, const QString& cmd) {
            if (cmd == p.check.command) {
                if (downloads > 0 && uploads == 0) {
                    ++checksBeforeUpload;
                }
                emit process->finished(hashFile(path).toHex(), {});
                return;
            }
            if (cmd == p.download.command) {
                QVERIFY(QFile::copy(path, process->temporaryPath));
                if (++downloads == 1) {
                    QVERIFY(QFile::remove(path));
                    QVERIFY(QFile::copy(next, path));
                }
            } else {
                QCOMPARE(cmd, p.upload.command);
                ++uploads;
                QVERIFY(QFile::remove(path));
                QVERIFY(QFile::copy(process->temporaryPath, path));
            }
            emit process->finished({}, {});
        });
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(checksBeforeUpload > 0);
        QTRY_COMPARE(m_sync->state(), State::Pending);
        QCOMPARE(uploads, 0);
        QCOMPARE(hashFile(path), hashFile(next));
        QVERIFY(!RemoteSettings(m_db).checkpoint(p).success.isValid());
        QVERIFY(QMetaObject::invokeMethod(m_sync, "reconnected"));
        QTRY_COMPARE(m_sync->state(), State::Idle);
        QCOMPARE(downloads, 2);
        QCOMPARE(uploads, 1);
        QVERIFY(contains(m_db.data(), "Concurrent change"));
        Database saved;
        QVERIFY(saved.open(path, m_db->key()));
        QVERIFY(contains(&saved, "Concurrent change"));
        QVERIFY(contains(&saved, "Netflix"));
        QCOMPARE(RemoteSettings(m_db).checkpoint(p).remote, hashFile(path));
    }

    void periodic()
    {
        auto p = profile("remote", m_dir->filePath("test"));
        int checks = 0;
        mock([&](ControlledProcess* process, const QString&) {
            checks++;
            emit process->finished(hashFile(m_db->filePath()).toHex(), {});
        });
        configure({p}, {false, false, false, false, true, 1});
        emit m_widget->databaseUnlocked();
        QVERIFY(m_db->save());
        QCoreApplication::processEvents();
        QCOMPARE(checks, 0);
        QTRY_COMPARE_WITH_TIMEOUT(checks, 1, 3000);
    }

    void disabled()
    {
        auto p = profile("remote", m_dir->filePath("test"));
        int checks = 0;
        mock([&](ControlledProcess*, const QString&) { ++checks; });
        configure({p}, {});
        emit m_widget->databaseUnlocked();
        QVERIFY(m_db->save());
        QVERIFY(QMetaObject::invokeMethod(m_sync, "focusReturned"));
        QVERIFY(QMetaObject::invokeMethod(m_sync, "reconnected"));
        QCoreApplication::processEvents();
        QCOMPARE(checks, 0);
    }

    void parallelAndCancel()
    {
        QList<QPointer<ControlledProcess>> pending;
        mock([&](ControlledProcess* process, const QString&) { pending.append(process); });
        auto p = profile("remote", m_dir->filePath("test"));
        configure({p});
        auto other = createDatabase("Second");
        QVERIFY(other->saveAs(m_dir->filePath("second.kdbx")));
        RemoteSettings options(other);
        options.setProfile(p);
        QVERIFY(options.approve(p));
        options.schedule.afterUnlock = true;
        options.saveSettings();
        QVERIFY(other->save());
        DatabaseWidget second(other, m_tabs.data());
        emit m_widget->databaseUnlocked();
        emit second.databaseUnlocked();
        QTRY_COMPARE(pending.size(), 2);
        m_widget->replaceDatabase(createDatabase("replacement"));
        QTRY_VERIFY(pending.first().isNull());
        QVERIFY(!pending.last().isNull());
        QVERIFY(second.lock());
        QTRY_VERIFY(pending.last().isNull());
        QVERIFY(!RemoteSettings(m_db).checkpoint(p).success.isValid());
        QCOMPARE(m_sync->state(), State::Idle);
    }

    void tampered()
    {
        auto p = profile("Test", m_dir->filePath("target"));
        int starts = 0;
        mock([&](ControlledProcess*, const QString&) { ++starts; });
        configure({p});
        RemoteSettings altered(m_db);
        p.check.input = "different input";
        altered.setProfile(p);
        altered.saveSettings();
        emit m_widget->databaseUnlocked();
        QTRY_COMPARE(m_sync->state(), State::Idle);
        QVERIFY(m_sync->details().contains("approve"));
        QCOMPARE(starts, 0);
        QVERIFY(!RemoteSettings(m_db).approved(p));
    }

    void verifyUpload()
    {
        const auto path = m_dir->filePath("target.kdbx");
        auto remote = createDatabase("Target");
        add(remote.data(), "From phone");
        QVERIFY(remote->saveAs(path));
        auto p = profile("Test", path);
        // The helper reports success without replacing the file. The checksum
        // after upload must detect this even when no periodic timer is enabled.
        p.upload.command = command("hash", path);
        configure({p}, {true, false, false, false, false, 60});
        QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
        QVERIFY(m_db->save());
        QTRY_VERIFY(entered(states, State::Verifying));
        QTRY_COMPARE(m_sync->state(), State::Pending);
        QVERIFY(m_sync->details().contains("differs"));
        QVERIFY(!RemoteSettings(m_db).checkpoint(p).success.isValid());
        QVERIFY(contains(m_db.data(), "From phone"));
        QVERIFY(!contains(remote.data(), "Netflix"));
        QCOMPARE(states.count({QVariant::fromValue(State::Checking)}), 1);
    }

    void wrongKey()
    {
        auto phone = createDatabase("Remote");
        auto path = m_dir->filePath("target.kdbx");
        auto different = QSharedPointer<CompositeKey>::create();
        different->addKey(QSharedPointer<PasswordKey>::create("alternate fixture"));
        QVERIFY(phone->setKey(different));
        QVERIFY(phone->saveAs(path));
        const auto hash = hashFile(path);
        auto p = profile("test", path);
        configure({p});
        QSignalSpy unlock(m_widget.data(), &DatabaseWidget::unlockDatabaseInDialogForSync);
        QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(entered(states, State::Idle));
        QVERIFY(m_sync->details().contains("decrypt"));
        QVERIFY(!entered(states, State::Uploading));
        QCOMPARE(unlock.size(), 0);
        QCOMPARE(hashFile(path), hash);
        states.clear();
        emit m_widget->databaseUnlocked();
        QTRY_COMPARE(m_sync->state(), State::Idle);
        QVERIFY(!entered(states, State::Checking));
    }

    void continuous()
    {
        auto p = profile("remote", m_dir->filePath("remote"));
        int checks = 0;
        QPointer<ControlledProcess> held;
        mock([&](ControlledProcess* process, const QString&) {
            if (++checks == 10) {
                held = process;
            } else {
                emit process->finished(hashFile(m_db->filePath()).toHex(), {});
            }
        });
        configure({p}, {false, false, false, false, true, 0});
        QTRY_COMPARE(checks, 10);
        QVERIFY(held);
        for (int i = 0; i < 10; ++i) {
            QVERIFY(QMetaObject::invokeMethod(m_sync, "wake"));
        }
        QCOMPARE(checks, 10);
        emit m_widget->reloadBegin();
        QVERIFY(!held);
        QCOMPARE(m_sync->state(), State::Idle);
        emit m_widget->reloadEnd();
        QTRY_VERIFY(checks > 10);
        QVERIFY(m_widget->close());
        QCOMPARE(m_sync->state(), State::Idle);
    }

    void profileOrder()
    {
        QList<RemoteParams> profiles;
        QList<QPointer<ControlledProcess>> commands;
        for (int i = 0; i < 5; ++i) {
            profiles.prepend(profile(QString::number(i), m_dir->filePath(QString::number(i))));
        }
        mock([&](ControlledProcess* process, const QString&) { commands << process; });
        configure(profiles);
        emit m_widget->databaseUnlocked();
        QTRY_COMPARE(commands.size(), 5);
        const auto hash = hashFile(m_db->filePath());
        for (int i : {0, 2, 1, 3}) {
            emit commands[i]->finished(hash.toHex(), {});
        }
        QCoreApplication::processEvents();
        QCOMPARE(m_sync->state(), State::Checking);
        emit commands[4]->finished({}, "timeout");
        QTRY_COMPARE(m_sync->state(), State::Pending);
        for (const auto& p : std::as_const(profiles)) {
            QCOMPARE(RemoteSettings(m_db).checkpoint(p).success.isValid(), p.name != "4");
        }
        QVERIFY(QMetaObject::invokeMethod(m_sync, "reconnected"));
        QTRY_COMPARE(commands.size(), 10);
        for (int i = 9; i >= 5; --i) {
            emit commands[i]->finished(hash.toHex(), {});
        }
        QTRY_COMPARE(m_sync->state(), State::Idle);
        QVERIFY(RemoteSettings(m_db).checkpoint(profiles.first()).success.isValid());
    }

    void interruptedMerge()
    {
        auto path = m_dir->filePath("remote.kdbx");
        auto remote = createDatabase("Remote");
        add(remote.data(), "From phone");
        QVERIFY(remote->saveAs(path));
        auto p = profile("remote", path);
        configure({p});
        auto original = hashFile(m_db->filePath());
        auto remoteHash = hashFile(path);
        connect(m_sync, &RemoteSyncController::stateChanged, this, [this](State state) {
            if (state == State::Merging) {
                QTimer::singleShot(0, m_widget.data(), [this] { QVERIFY(m_widget->lock()); });
            }
        });
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY(m_widget->isLocked());
        QCOMPARE(m_sync->state(), State::Idle);
        auto locked = m_widget->database();
        QTRY_COMPARE(hashFile(locked->filePath()), original);
        QCOMPARE(hashFile(path), remoteHash);
        QVERIFY(!locked->isInitialized());
    }

    void processLimits()
    {
        RemoteHandler handler;
        int finished = 0;
        QString error;
        auto result = [&](const QByteArray&, const QString& reason) {
            error = reason;
            ++finished;
        };
        RemoteCommand cmd{command("wait"), {}, 100};
        handler.run(cmd, {}, cmd.program(), false, result);
        QTRY_COMPARE(finished, 1);
        QVERIFY(error.contains("timed out"));
        handler.run(cmd, {}, m_dir->filePath("nonexistent"), false, result);
        QTRY_COMPARE(finished, 2);
        QVERIFY(error.contains("start"));
        cmd.command = command("excess");
        cmd.timeoutMsec = 10000;
        handler.run(cmd, {}, cmd.program(), false, result);
        QTRY_COMPARE(finished, 3);
        QVERIFY(error.contains("limit"));
        cmd.command = command("echo");
        cmd.input = "{TEMP_DATABASE}";
        QByteArray output;
        const auto name = m_dir->filePath("a b.kdbx");
        handler.run(cmd, name, cmd.program(), false, [&](const QByteArray& data, const QString& reason) {
            output = data.trimmed();
            result(data, reason);
        });
        QTRY_COMPARE(finished, 4);
        QVERIFY(error.isEmpty());
        QCOMPARE(output, QDir::toNativeSeparators(name).toUtf8());
    }

    void attachment()
    {
        const bool large = qEnvironmentVariableIntValue("KPXC_TEST_LARGE_SYNC") == 1;
        const int size = large ? 512 * 1024 * 1024 : 64 * 1024;
        auto remote = m_dir->filePath("source.kdbx");
        auto phone = createDatabase("Remote");
        phone->setCompressionAlgorithm(Database::CompressionNone);
        m_db->setCompressionAlgorithm(Database::CompressionNone);
        QByteArray payload(size, Qt::Uninitialized);
        std::mt19937 random(42);
        for (int i = 0; i < size; i += 4) {
            const quint32 value = random();
            memcpy(payload.data() + i, &value, 4);
        }
        const auto digest = QCryptographicHash::hash(payload, QCryptographicHash::Sha256);
        auto* entry = add(phone.data(), "Attachment");
        auto uuid = entry->uuid();
        entry->attachments()->set("data", payload);
        payload.clear();
        QVERIFY(phone->saveAs(remote));
        phone.clear();
        const auto p = profile("remote", remote);
        configure({p});
        QSignalSpy states(m_sync, &RemoteSyncController::stateChanged);
        QElapsedTimer elapsed;
        elapsed.start();
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY_WITH_TIMEOUT(RemoteSettings(m_db).checkpoint(p).success.isValid(), 120000);
        qInfo() << "Attachment bytes:" << size << "Sync (ms):" << elapsed.restart();
        states.clear();
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY_WITH_TIMEOUT(entered(states, State::Idle), 30000);
        QVERIFY(!entered(states, State::Downloading));
        QVERIFY(!entered(states, State::Merging));
        QVERIFY(!entered(states, State::Uploading));
        qInfo() << "Unchanged check (ms):" << elapsed.elapsed();
        for (const auto& path : {remote, m_db->filePath()}) {
            Database db;
            QVERIFY(db.open(path, m_db->key()));
            auto* stored = db.rootGroup()->findEntryByUuid(uuid);
            QVERIFY(stored);
            QCOMPARE(QCryptographicHash::hash(stored->attachments()->value("data"), QCryptographicHash::Sha256),
                     digest);
            QVERIFY(contains(&db, "Netflix"));
        }

        // Interrupt an upload while its encrypted working copy is still in use.
        RemoteSettings options(m_db);
        auto backup = profile("backup", m_dir->filePath("copy.kdbx"));
        backup.download = {};
        options.removeProfile(p.name);
        options.setProfile(backup);
        QVERIFY(options.approve(backup));
        options.saveSettings();
        m_sync->configure();
        QPointer<ControlledProcess> held;
        mock([&](ControlledProcess* process, const QString&) { held = process; });
        emit m_widget->databaseUnlocked();
        QTRY_VERIFY_WITH_TIMEOUT(held, 30000);
        const auto temporary = held->temporaryPath;
        QVERIFY(QFileInfo(temporary).size() >= size);
        const auto directory = QFileInfo(temporary).absoluteDir();
#ifndef Q_OS_WIN
        QVERIFY(!(QFileInfo(directory.path()).permissions() & (QFile::ReadGroup | QFile::ReadOther)));
#endif
        m_sync->cancel();
        QVERIFY(!held);
        QTRY_VERIFY(!directory.exists());
    }

private:
    void mock(std::function<void(ControlledProcess*, const QString&)> callback)
    {
        RemoteHandler::setRemoteProcessFunc([callback](QObject* parent) {
            auto* process = new ControlledProcess(parent);
            process->onStart = callback;
            return QScopedPointer<RemoteProcess>(process);
        });
    }

    void configure(const QList<RemoteParams>& profiles, RemoteSchedule schedule = {true, true, true, true, false, 60})
    {
        RemoteSettings settings(m_db);
        settings.schedule = schedule;
        for (const auto& profile : profiles) {
            settings.setProfile(profile);
            QVERIFY(settings.approve(profile));
        }
        settings.saveSettings();
        QVERIFY(m_db->save());
        m_widget.reset(new DatabaseWidget(m_db, m_tabs.data()));
        m_sync = m_widget->remoteSync();
        QCOMPARE(m_sync->state(), State::Idle);
    }

    QScopedPointer<DatabaseTabWidget> m_tabs;
    QScopedPointer<QTemporaryDir> m_dir;
    QSharedPointer<Database> m_db;
    QScopedPointer<DatabaseWidget> m_widget;
    RemoteSyncController* m_sync = nullptr;
};

int main(int argc, char** argv)
{
    if (argc > 1 && QByteArray(argv[1]) == "--helper") {
        QCoreApplication app(argc, argv);
        return helper(app.arguments());
    }
    Application app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    TestRemoteSync test;
    return QTest::qExec(&test, argc, argv);
}

#include "TestRemoteSync.moc"
