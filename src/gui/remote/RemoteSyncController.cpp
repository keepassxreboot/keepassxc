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

#include "RemoteSyncController.h"

#include "RemoteHandler.h"
#include "core/AsyncTask.h"
#include "core/Clock.h"
#include "core/Merger.h"
#include "gui/DatabaseWidget.h"
#include "gui/entry/EditEntryWidget.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QSaveFile>
#include <utility>

namespace
{
    QByteArray hashFile(const QString& path)
    {
        QFile file(path);
        QFileInfo info(file);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (!info.isFile() || info.isSymLink() || !file.open(QIODevice::ReadOnly) || !file.size()
            || !hash.addData(&file)) {
            return {};
        }
        return hash.result();
    }

    Merger::ChangeList synchronizeInto(const Database* from, Database* to)
    {
        Merger merger(from, to);
        merger.setForcedMergeMode(Group::Synchronize);
        return merger.merge();
    }

    bool conflicts(const Database& source, Database& target)
    {
        // KDBX stores modification times with second precision. The merger cannot
        // choose safely between two different versions with the same timestamp.
        const auto options = CompareItemIgnoreMilliseconds | CompareItemIgnoreHistory | CompareItemIgnoreStatistics
                             | CompareItemIgnoreLocation;
        for (auto* entry : source.rootGroup()->entriesRecursive(false)) {
            const auto* local = target.rootGroup()->findEntryByUuid(entry->uuid());
            if (!local) {
                continue;
            }
            auto versions = entry->historyItems();
            versions.append(entry);
            QMap<QDateTime, const Entry*> known;
            for (const auto* item : std::as_const(versions)) {
                known[Clock::serialized(item->timeInfo().lastModificationTime())] = item;
            }
            auto different = [&](const Entry* item) {
                auto* other = known.value(Clock::serialized(item->timeInfo().lastModificationTime()));
                return other && !item->equals(other, options);
            };
            if (different(local)) {
                return true;
            }
            const auto history = local->historyItems();
            if (std::any_of(history.cbegin(), history.cend(), different)) {
                return true;
            }
        }
        return false;
    }

    QThreadPool* cryptoPool()
    {
        // KDFs allocate substantial memory. Leave the global pool available for
        // the reader's own key transformation and other application tasks.
        static QThreadPool pool;
        static const auto init = [] {
            pool.setMaxThreadCount(2);
            return true;
        }();
        Q_UNUSED(init)
        return &pool;
    }
} // namespace

struct RemoteSyncController::Profile
{
    RemoteParams params;
    RemoteCheckpoint last;
    QString file;
    QByteArray remoteHash;
    QByteArray uploadHash;
    QString error;
    bool permanent = false;

    bool incoming(const QByteArray& local) const
    {
        if (!error.isEmpty() || params.download.command.isEmpty() || remoteHash.isEmpty() || remoteHash == local) {
            return false;
        }
        return remoteHash != last.remote || (!params.upload.command.isEmpty() && last.local != local);
    }

    bool bidirectional() const
    {
        return !params.download.command.isEmpty() && !params.upload.command.isEmpty();
    }
};

struct RemoteSyncController::Round
{
    QTemporaryDir directory;
    QList<Profile> profiles;
    QString path;
    QByteArray local;
    quint64 revision;
    bool manual;
    bool networkRestored = false;
    int outstanding = 0;
    std::atomic_bool canceled{false};
};

struct RemoteSyncController::Prepared
{
    QList<Profile> profiles;
    QSharedPointer<Database> original;
    QSharedPointer<Database> snapshot;
    QSharedPointer<QSaveFile> file;
    QSet<QUuid> affected;
    QString error;
    bool needsKey = false;
};

RemoteSyncController::RemoteSyncController(DatabaseWidget* widget)
    : QObject(widget)
    , m_widget(widget)
{
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, &RemoteSyncController::wake);
    connect(widget, &DatabaseWidget::databaseUnlocked, this, [this] {
        if (m_settings.schedule.afterUnlock) {
            request();
        }
    });
    connect(widget, &DatabaseWidget::currentModeChanged, this, [this](DatabaseWidget::Mode mode) {
        if (mode == DatabaseWidget::Mode::DatabaseSettingsMode) {
            cancel();
        } else if (mode == DatabaseWidget::Mode::ViewMode) {
            if (m_settings.profiles().isEmpty()) {
                configure();
            } else if (m_state == State::Pending && !m_timer.isActive()) {
                request();
            }
        }
    });
    connect(widget, &DatabaseWidget::databaseReplaced, this, &RemoteSyncController::configure);
    connect(widget, &DatabaseWidget::databaseLockRequested, this, &RemoteSyncController::cancel);
    connect(widget, &DatabaseWidget::reloadBegin, this, &RemoteSyncController::cancel);
    connect(widget, &DatabaseWidget::reloadEnd, this, &RemoteSyncController::configure);
    connect(widget, &DatabaseWidget::databaseFilePathChanged, this, &RemoteSyncController::configure);
    connect(qApp,
            &QGuiApplication::applicationStateChanged,
            this,
            [this, active = qApp->applicationState() == Qt::ApplicationActive](Qt::ApplicationState state) mutable {
                if (state == Qt::ApplicationActive) {
                    if (active) {
                        focusReturned();
                    }
                    active = true;
                }
            });
    configure();
}

RemoteSyncController::~RemoteSyncController()
{
    cancel();
}

RemoteSyncController::State RemoteSyncController::state() const
{
    return m_state;
}

void RemoteSyncController::setState(State state)
{
    if (m_state != state) {
        m_state = state;
        emit stateChanged(state);
    }
    emit statusChanged();
}

void RemoteSyncController::cancel()
{
    m_timer.stop();
    if (m_round) {
        m_round->canceled = true;
    }
    m_handler.reset();
    m_round.clear();
    m_failures.clear();
    m_settings.setDatabase({});
    m_periodicAt = 0;
    m_localHash.clear();
    setState(State::Idle);
}

void RemoteSyncController::configure()
{
    cancel();
    auto db = m_widget->database();
    if (!db || !db->isInitialized()) {
        return;
    }
    connect(db.data(), &Database::fileSaved, this, &RemoteSyncController::saved, Qt::UniqueConnection);
    m_settings.setDatabase(db);
    rememberFile();
    const auto profiles = m_settings.profiles();
    const auto enabled =
        m_settings.schedule.enabled() && std::any_of(profiles.cbegin(), profiles.cend(), [this](const RemoteParams& p) {
            return m_settings.approved(p);
        });
    db->setCalculateFileHash(enabled);
    if (!enabled) {
        return;
    }

    if (m_settings.schedule.onReconnect) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0)
        QNetworkInformation::loadBackendByFeatures(QNetworkInformation::Feature::Reachability);
#else
        QNetworkInformation::load(QNetworkInformation::Feature::Reachability);
#endif
        if (auto* info = QNetworkInformation::instance()) {
            m_reachability = info->reachability();
            connect(info,
                    &QNetworkInformation::reachabilityChanged,
                    this,
                    &RemoteSyncController::reachabilityChanged,
                    Qt::UniqueConnection);
        }
    }
    schedule();
    emit statusChanged();
}

void RemoteSyncController::focusReturned()
{
    if (m_settings.schedule.onFocus) {
        request();
    }
}

void RemoteSyncController::reachabilityChanged(QNetworkInformation::Reachability reachability)
{
    using Reachability = QNetworkInformation::Reachability;
    // A LAN target can be reachable before the OS confirms Internet access.
    // Ignore initialization and reductions in connectivity.
    if (reachability == Reachability::Unknown) {
        return;
    }
    const auto previous = std::exchange(m_reachability, reachability);
    if (previous != Reachability::Unknown && reachability > previous) {
        reconnected();
    }
}

void RemoteSyncController::reconnected()
{
    if (!m_settings.schedule.onReconnect) {
        return;
    }
    for (auto& failure : m_failures) {
        if (failure.retryAt > 0) {
            failure.retryAt = Clock::currentMilliSecondsSinceEpoch();
            failure.delay = 0;
        }
    }
    if (m_round) {
        // A command started offline may time out after the connection returns.
        // Let it finish. Only transient failures need another attempt.
        m_round->networkRestored = true;
    } else {
        request();
    }
}

void RemoteSyncController::saved()
{
    ++m_revision;
    rememberFile();
    if (m_settings.schedule.afterSave || (m_state == State::Pending && !m_timer.isActive())) {
        request();
    }
}

void RemoteSyncController::schedule()
{
    const auto now = Clock::currentMilliSecondsSinceEpoch();
    const auto& schedule = m_settings.schedule;
    m_periodicAt = schedule.periodic ? now + qint64(schedule.interval) * 1000 : 0;
    qint64 next = 0;
    bool retry = false;
    for (const auto& profile : m_settings.profiles()) {
        if (!m_settings.approved(profile)) {
            continue;
        }
        auto failure = m_failures.value(profile.name);
        const auto due = failure.message.isEmpty() ? m_periodicAt : failure.retryAt;
        if (due && (!next || due < next)) {
            next = due;
        }
        retry |= failure.retryAt > 0;
    }
    setState(retry ? State::Pending : State::Idle);
    if (next) {
        m_timer.start(int(std::clamp<qint64>(next - now, 0, INT_MAX)));
    }
}

void RemoteSyncController::request()
{
    if (m_round || !m_settings.schedule.enabled()) {
        return;
    }
    m_periodicAt = Clock::currentMilliSecondsSinceEpoch();
    setState(State::Pending);
    m_timer.start(0);
}

void RemoteSyncController::wake()
{
    if (m_round || m_widget->isLocked() || !m_settings.schedule.enabled()) {
        return;
    }
    const auto now = Clock::currentMilliSecondsSinceEpoch();
    QList<RemoteParams> due;
    qint64 next = 0;
    for (const auto& profile : m_settings.profiles()) {
        auto failure = m_failures.value(profile.name);
        const auto time = failure.message.isEmpty() ? m_periodicAt : failure.retryAt;
        if (!time || !m_settings.approved(profile)) {
            continue;
        }
        if (time <= now) {
            due.append(profile);
        } else if (!next || time < next) {
            next = time;
        }
    }
    if (!due.isEmpty()) {
        // A recovered source can provide new records to all previously reachable
        // targets, even if the user has only enabled the after-save trigger.
        for (const auto& p : m_settings.profiles()) {
            if (!m_failures.contains(p.name) && !due.contains(p) && m_settings.approved(p)) {
                due.append(p);
            }
        }
        std::sort(due.begin(), due.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
        start(due, false);
    } else if (next) {
        m_timer.start(int(qMin<qint64>(next - now, INT_MAX)));
    } else {
        setState(State::Idle);
    }
}

void RemoteSyncController::synchronize(const RemoteParams& profile)
{
    if (m_round) {
        emit m_widget->databaseSyncFailed(profile.name, tr("Synchronization already in progress."));
        return;
    }
    start({profile}, true);
}

void RemoteSyncController::rememberFile()
{
    const auto db = m_widget->database();
    const QFileInfo file(db->filePath());
    m_fileTime = file.lastModified();
    m_fileSize = file.size();
    m_localHash = db->fileHash();
}

bool RemoteSyncController::fileChanged() const
{
    const QFileInfo file(m_widget->database()->filePath());
    return m_fileSize != file.size() || m_fileTime != file.lastModified();
}

bool RemoteSyncController::current() const
{
    const auto db = m_widget->database();
    return m_round && db && !m_widget->isLocked() && !db->isSaving() && !m_widget->m_reloading && !fileChanged()
           && m_revision == m_round->revision && db->canonicalFilePath() == m_round->path;
}

void RemoteSyncController::defer()
{
    if (!m_widget->isSaving() && fileChanged()) {
        m_localHash.clear();
        finish(tr("The local file changed outside KeePassXC. Reload it before synchronizing."));
        return;
    }
    if (m_round->manual) {
        finish(tr("The database changed. Finish editing and try again."));
        return;
    }
    const bool saved = m_revision != m_round->revision;
    m_round->canceled = true;
    m_handler.take()->deleteLater();
    m_round.clear();
    setState(State::Pending);
    if (saved) {
        request();
    }
}

void RemoteSyncController::start(QList<RemoteParams> profiles, bool manual)
{
    m_timer.stop();
    auto db = m_widget->database();
    m_round = QSharedPointer<Round>::create();
    m_handler.reset(new RemoteHandler());
    auto round = m_round;
    round->path = db->canonicalFilePath();
    round->manual = manual;
    round->revision = m_revision;
    for (const auto& params : std::as_const(profiles)) {
        Profile profile;
        profile.params = params;
        profile.file = round->directory.filePath(QString::number(round->profiles.size()) + ".kdbx");
        profile.last = m_settings.checkpoint(params);
        round->profiles.append(profile);
    }
    if (manual) {
        emit m_widget->databaseSyncInProgress();
    }
    if (!round->directory.isValid() || round->path.isEmpty() || !QFileInfo(round->path).isFile()) {
        finish(tr("Save the database before synchronizing."));
        return;
    }
    if (!current() || m_widget->m_attemptingLock
        || m_widget->currentMode() == DatabaseWidget::Mode::DatabaseSettingsMode) {
        defer();
        return;
    }

    setState(State::Checking);
    round->local = m_localHash;
    round->outstanding = 1;
    for (int i = 0; i < round->profiles.size(); ++i) {
        auto& profile = round->profiles[i];
        if (profile.params.download.command.isEmpty()) {
            if (profile.params.upload.command.isEmpty()) {
                profile.error = tr("Configure a download or upload command.");
                profile.permanent = true;
            }
        } else if (!profile.params.check.command.isEmpty()) {
            check(i, Check::Initial);
        } else {
            download(i);
        }
    }

    if (round->local.isEmpty()) {
        AsyncTask::runThenCallback([round] { return hashFile(round->path); },
                                   m_handler.data(),
                                   [this, round](const QByteArray& hash) {
                                       round->local = hash;
                                       if (current()) {
                                           m_localHash = hash;
                                       }
                                       checked();
                                   });
    } else {
        checked();
    }
}

void RemoteSyncController::run(int index,
                               const RemoteCommand& command,
                               const QString& file,
                               std::function<void(QByteArray, QString)> done)
{
    auto& p = m_round->profiles[index];
    QString program;
    if (m_round->manual) {
        program = command.program(true);
    } else {
        RemoteSettings live(m_widget->database());
        if (!live.approved(p.params, &command, &program) || !live.profiles().contains(p.params)
            || live.schedule != m_settings.schedule || program.isEmpty()) {
            p.permanent = true;
            QTimer::singleShot(0, m_handler.data(), [done] { done({}, tr("Review and approve the commands again.")); });
            return;
        }
    }
    m_handler->run(command, file, program, m_round->manual, std::move(done));
}

void RemoteSyncController::check(int index, Check purpose)
{
    if (purpose == Check::Initial) {
        ++m_round->outstanding;
    }
    run(index,
        m_round->profiles[index].params.check,
        {},
        [this, index, purpose](const QByteArray& output, const QString& error) {
            auto& p = m_round->profiles[index];
            const auto hash = RemoteHandler::parseChecksum(output);
            if (!error.isEmpty()) {
                p.error = error;
            } else if (hash.isEmpty()) {
                p.error = tr("Check must return only the 64 hexadecimal digits of the SHA-256 checksum.");
                p.permanent = true;
            }

            switch (purpose) {
            case Check::Initial:
                if (p.error.isEmpty()) {
                    p.remoteHash = hash;
                    if (!m_round->local.isEmpty() && p.incoming(m_round->local) && current()) {
                        download(index);
                    }
                }
                checked();
                return;
            case Check::BeforeUpload:
                // Compare against the exact download used in the merge. The external
                // command still needs conditional writes to close the remaining race.
                if (p.error.isEmpty()) {
                    if (hash == p.remoteHash) {
                        sendUpload(index);
                        return;
                    }
                    p.error = tr("The remote file changed before upload. A fresh sync is required.");
                }
                break;
            case Check::AfterUpload:
                if (!p.error.isEmpty()) {
                    p.error = tr("Upload not verified. %1").arg(p.error);
                } else if (p.uploadHash != hash) {
                    p.error = tr("The remote file differs from the upload. A fresh sync is required.");
                } else {
                    p.remoteHash = hash;
                }
                break;
            }
            uploaded();
        });
}

void RemoteSyncController::download(int index)
{
    ++m_round->outstanding;
    const auto& profile = m_round->profiles[index];
    setState(State::Downloading);
    run(index, profile.params.download, profile.file, [this, index](const QByteArray&, const QString& error) {
        if (!error.isEmpty()) {
            m_round->profiles[index].error = error;
            checked();
            return;
        }
        auto round = m_round;
        AsyncTask::runThenCallback([round, file = round->profiles[index].file] { return hashFile(file); },
                                   m_handler.data(),
                                   [this, index](const QByteArray& hash) {
                                       auto& p = m_round->profiles[index];
                                       if (hash.isEmpty()) {
                                           p.error = tr("Could not read the downloaded database.");
                                       } else if (!p.remoteHash.isEmpty() && p.remoteHash != hash) {
                                           p.error = tr("The file changed during download.");
                                       } else {
                                           p.remoteHash = hash;
                                       }
                                       checked();
                                   });
    });
}

void RemoteSyncController::checked()
{
    if (--m_round->outstanding) {
        return;
    }
    if (!current()) {
        defer();
        return;
    }
    if (m_round->local.isEmpty()) {
        finish(tr("Could not read the saved database."));
        return;
    }
    const auto& profiles = std::as_const(m_round->profiles);
    const auto needed =
        std::any_of(profiles.begin(), profiles.end(), [this](const Profile& p) { return p.incoming(m_round->local); });
    if (!needed) {
        upload();
        return;
    }
    // A changed source can also change an otherwise up-to-date destination.
    for (int i = 0; i < profiles.size(); ++i) {
        const auto& p = profiles[i];
        if (p.error.isEmpty() && (p.incoming(m_round->local) || p.bidirectional()) && !QFileInfo::exists(p.file)) {
            download(i);
        }
    }
    if (m_round->outstanding == 0) {
        prepare();
    }
}

void RemoteSyncController::prepare(QSharedPointer<const CompositeKey> otherKey)
{
    const auto key = m_widget->database()->key();
    if (!key || key->isEmpty() || (!m_round->manual && !key->challengeResponseKeys().isEmpty())) {
        for (auto& p : m_round->profiles) {
            if (!p.params.download.command.isEmpty()) {
                p.error = tr("Unlock and synchronize manually with the full database key.");
                p.permanent = true;
            }
        }
        upload();
        return;
    }
    setState(State::Merging);
    auto round = m_round;
    auto owner = thread();
    const bool dirty = m_widget->database()->isModified();
    auto work = [round, key, otherKey, owner, dirty] {
        auto prepared = QSharedPointer<Prepared>::create();
        prepared->profiles = round->profiles;
        auto& profiles = prepared->profiles;
        if (round->canceled) {
            return prepared;
        }
        struct Input
        {
            QString path;
            QSharedPointer<const CompositeKey> key;
            QSharedPointer<Database> database;
        };
        QList<Input> inputs{{round->path, key, {}}};
        for (const auto& profile : std::as_const(profiles)) {
            const bool read = profile.error.isEmpty() && (profile.incoming(round->local) || profile.bidirectional());
            inputs.append(Input{read ? profile.file : QString(), otherKey ? otherKey : key, {}});
        }
        // Only independent KDBX readers run concurrently. Transfer their entire
        // object trees to this worker before entering the pairwise merger.
        auto* mergeThread = QThread::currentThread();
        QThreadPool readers;
        readers.setMaxThreadCount(key->challengeResponseKeys().isEmpty() ? 2 : 1);
        QtConcurrent::blockingMap(&readers, inputs, [round, mergeThread](Input& input) {
            if (input.path.isEmpty() || round->canceled) {
                return;
            }
            QSharedPointer<Database> db(new Database(), [](Database* database) {
                if (database->thread() == QThread::currentThread()) {
                    delete database;
                } else {
                    database->deleteLater();
                }
            });
            if (db->open(input.path, input.key)) {
                db->moveToDatabaseThread(mergeThread);
                input.database = std::move(db);
            }
        });
        auto local = inputs.takeFirst().database;
        if (!local) {
            prepared->error = tr("Could not open the saved local database.");
            return prepared;
        }
        if (dirty) {
            auto* original = new Database();
            delete original->setRootGroup(
                local->rootGroup()->clone(Entry::CloneIncludeHistory, Group::CloneIncludeEntries));
            original->moveToDatabaseThread(owner);
            prepared->original = QSharedPointer<Database>(original, &QObject::deleteLater);
        }
        QList<QSharedPointer<Database>> targets;
        for (auto& p : profiles) {
            if (round->canceled) {
                return prepared;
            }
            targets.append(QSharedPointer<Database>());
            if (!p.error.isEmpty() || (!p.incoming(round->local) && !p.bidirectional())) {
                continue;
            }
            auto remote = std::move(inputs[targets.size() - 1].database);
            if (!remote) {
                if (round->manual && !otherKey) {
                    prepared->needsKey = true;
                    return prepared;
                }
                p.error = tr("Cannot decrypt this database. Check the key and sync manually.");
                p.permanent = true;
                continue;
            }
            if (conflicts(*remote, *local)) {
                p.error = tr("Conflicting entry versions have the same timestamp. Resolve them manually.");
                p.permanent = true;
                continue;
            }
            if (p.incoming(round->local)) {
                const auto changes = synchronizeInto(remote.data(), local.data());
                for (const auto& change : changes) {
                    prepared->affected.insert(change.uuid());
                }
            }
            if (p.bidirectional()) {
                targets.last() = remote;
            }
        }

        for (int i = 0; i < targets.size(); ++i) {
            if (round->canceled) {
                return prepared;
            }
            auto& target = targets[i];
            if (!target || synchronizeInto(local.data(), target.data()).isEmpty()) {
                continue;
            }
            auto& p = profiles[i];
            QSaveFile file(p.file);
            QString error;
            if (!file.open(QIODevice::WriteOnly) || !target->writeSnapshot(&file, &error) || !file.commit()) {
                p.error = tr("Could not encrypt the remote database.");
                continue;
            }
            p.uploadHash = target->fileHash();
            target.clear();
        }
        if (!prepared->affected.isEmpty() && !round->canceled) {
            QScopedPointer<QSaveFile> file(new QSaveFile(round->path));
            QString error;
            if (!file->open(QIODevice::WriteOnly) || !local->writeSnapshot(file.data(), &error) || !file->flush()) {
                prepared->error = tr("Could not write the merged local database.");
                return prepared;
            }
            local->moveToDatabaseThread(owner);
            file->moveToThread(owner);
            prepared->snapshot = local;
            prepared->file = QSharedPointer<QSaveFile>(file.take(), &QObject::deleteLater);
        }
        return prepared;
    };
    QtConcurrent::run(cryptoPool(), work).then(m_handler.data(), [this](const QSharedPointer<Prepared>& result) {
        apply(result);
    });
}

void RemoteSyncController::unlocked(const QSharedPointer<Database>& remote)
{
    if (!m_round || !m_round->manual || m_state != State::Merging) {
        return;
    }
    if (!remote || remote->filePath() != m_round->profiles.first().file) {
        finish(tr("Remote database unlock canceled."));
        return;
    }
    prepare(remote->key());
}

void RemoteSyncController::apply(const QSharedPointer<Prepared>& result)
{
    if (!current()) {
        defer();
        return;
    }
    if (result->needsKey) {
        emit m_widget->unlockDatabaseInDialogForSync(m_round->profiles.first().file);
        return;
    }
    if (!result->error.isEmpty()) {
        finish(result->error);
        return;
    }
    m_round->profiles = result->profiles;
    if (result->snapshot) {
        auto db = m_widget->database();
        auto* editor = m_widget->m_editEntryWidget.data();
        QUuid edited;
        if (m_widget->currentMode() == DatabaseWidget::Mode::EditEntryMode && editor->currentEntry()
            && result->affected.contains(editor->currentEntry()->uuid())) {
            edited = editor->currentEntry()->uuid();
        }
        if (m_widget->isGroupEditActive() || m_widget->currentMode() == DatabaseWidget::Mode::ReportsMode
            || (!edited.isNull()
                && (!m_widget->isEntryEditActive() || !editor->canRebindEntry()
                    || !result->snapshot->rootGroup()->findEntryByUuid(edited)))
            || (m_widget->m_newParent
                && !result->snapshot->rootGroup()->findGroupByUuid(m_widget->m_newParent->uuid()))) {
            defer();
            return;
        }

        const bool dirty = db->isModified();
        if (dirty) {
            // Do not resurrect locally deleted objects or replace unsaved changes.
            for (const auto& deleted : db->deletedObjects()) {
                if (!result->snapshot->containsDeletedObject(deleted.uuid)) {
                    defer();
                    return;
                }
            }
            if (!result->original) {
                defer();
                return;
            }
            auto* original = result->original->rootGroup();
            for (const auto& uuid : std::as_const(result->affected)) {
                if (const auto* entry = db->rootGroup()->findEntryByUuid(uuid)) {
                    const auto* before = original->findEntryByUuid(uuid);
                    if (!before || entry->group()->uuid() != before->group()->uuid()
                        || !entry->equals(before,
                                          CompareItemIgnoreMilliseconds | CompareItemIgnoreStatistics
                                              | CompareItemIgnoreLocation)) {
                        defer();
                        return;
                    }
                }
                if (const auto* group = db->rootGroup()->findGroupByUuid(uuid)) {
                    auto* before = original->findGroupByUuid(uuid);
                    if (!before || group->name() != before->name() || group->notes() != before->notes()
                        || group->iconNumber() != before->iconNumber() || group->iconUuid() != before->iconUuid()) {
                        defer();
                        return;
                    }
                }
            }
        }
        setState(State::Saving);
        if (!db->commitSnapshot(*result->file, *result->snapshot, m_widget->backupFilePath())) {
            finish(tr("Could not commit the local database. No uploads were started."));
            return;
        }
        // Only the GUI thread touches the open database. Keep unsaved additions
        // in memory and leave the editor's detached new entry alone.
        if (!edited.isNull()) {
            editor->detachEntry();
        }
        Merger merger(result->snapshot.data(), db.data());
        merger.setForcedMergeMode(Group::Synchronize);
        merger.setUseSerializedDeletionTimes(true);
        merger.setSkipDatabaseCustomData(dirty);
        merger.merge();
        if (!edited.isNull()) {
            editor->rebindEntry(db->rootGroup()->findEntryByUuid(edited));
        }
        if (!dirty) {
            db->markAsClean();
        }
        m_widget->refreshSearch();
        rememberFile();
        m_round->local = m_localHash;
    }
    upload();
}

void RemoteSyncController::upload()
{
    if (!current()) {
        defer();
        return;
    }
    auto round = m_round;
    round->outstanding = 1;
    for (int i = 0; i < round->profiles.size(); ++i) {
        auto& p = round->profiles[i];
        if (!p.error.isEmpty() || p.params.upload.command.isEmpty()) {
            continue;
        }
        if (p.params.download.command.isEmpty()) {
            if (!round->manual && p.last.local == round->local) {
                continue;
            }
            setState(State::Uploading);
            ++round->outstanding;
            const auto path = p.file;
            AsyncTask::runThenCallback(
                [round, path] { return QFile::copy(round->path, path) && hashFile(path) == round->local; },
                m_handler.data(),
                [this, i](bool ok) {
                    if (ok && current()) {
                        sendUpload(i);
                    } else {
                        m_round->profiles[i].error = tr("Could not copy the saved database for upload.");
                        uploaded();
                    }
                });
        } else if (!p.uploadHash.isEmpty()) {
            setState(State::Uploading);
            ++round->outstanding;
            if (p.params.check.command.isEmpty()) {
                sendUpload(i);
            } else {
                check(i, Check::BeforeUpload);
            }
        }
    }
    uploaded();
}

// Each destination owns one outstanding operation until its entire
// check/upload/verification chain has finished.
void RemoteSyncController::sendUpload(int index)
{
    const auto& profile = m_round->profiles[index];
    run(index, profile.params.upload, profile.file, [this, index](const QByteArray&, const QString& error) {
        auto& p = m_round->profiles[index];
        if (!error.isEmpty()) {
            p.error = error;
        } else if (p.bidirectional() && !p.params.check.command.isEmpty()) {
            setState(State::Verifying);
            check(index, Check::AfterUpload);
            return;
        } else if (p.bidirectional()) {
            p.remoteHash = p.uploadHash;
        }
        uploaded();
    });
}

void RemoteSyncController::uploaded()
{
    if (--m_round->outstanding == 0) {
        finish();
    }
}

void RemoteSyncController::finish(const QString& error)
{
    const auto now = Clock::currentDateTimeUtc();
    auto round = m_round;
    QString manualError;
    for (const auto& p : std::as_const(round->profiles)) {
        const auto failure = error.isEmpty() ? p.error : error;
        if (failure.isEmpty()) {
            m_settings.record(p.params, {round->local, p.remoteHash, now});
            m_failures.remove(p.params.name);
        } else if (round->manual) {
            manualError = failure;
        } else {
            auto& f = m_failures[p.params.name];
            f.message = failure;
            f.delay = round->networkRestored ? 0 : qBound(5, f.delay * 2, 300);
            f.retryAt = p.permanent ? 0 : now.toMSecsSinceEpoch() + f.delay * 1000;
        }
    }
    m_handler.take()->deleteLater();
    m_round.clear();
    schedule();
    if (round->revision != m_revision && (!round->manual || m_settings.schedule.afterSave)) {
        request();
    }
    if (round->manual) {
        m_widget->finishSync(round->profiles.first().params.name, manualError);
    }
}

QString RemoteSyncController::status() const
{
    switch (m_state) {
    case State::Checking:
        return tr("Checking remote files…");
    case State::Downloading:
        return tr("Downloading…");
    case State::Merging:
        return tr("Merging…");
    case State::Saving:
        return tr("Saving…");
    case State::Uploading:
        return tr("Uploading…");
    case State::Verifying:
        return tr("Verifying upload…");
    default:
        break;
    }
    if (!m_failures.isEmpty()) {
        return tr("Remote sync: %n failed", "", m_failures.size());
    }
    if (m_state == State::Pending) {
        return tr("Remote sync pending");
    }
    if (!m_settings.schedule.enabled()) {
        return {};
    }
    QDateTime last;
    for (const auto& profile : m_settings.profiles()) {
        last = qMax(last, m_settings.checkpoint(profile).success);
    }
    return last.isValid() ? tr("Last sync: %1").arg(QLocale().toString(last.toLocalTime(), QLocale::ShortFormat))
                          : tr("Remote sync");
}

QString RemoteSyncController::details() const
{
    QStringList details;
    for (const auto& profile : m_settings.profiles()) {
        if (!m_settings.approved(profile)) {
            continue;
        }
        auto failure = m_failures.value(profile.name);
        auto last = m_settings.checkpoint(profile).success;
        auto time = last.isValid() ? QLocale().toString(last.toLocalTime(), QLocale::ShortFormat) : tr("Never");
        details << tr("%1 — Last sync: %2").arg(profile.name, time);
        if (!failure.message.isEmpty()) {
            details << failure.message;
            details << (failure.retryAt ? tr("Next attempt: %1")
                                              .arg(QLocale().toString(QDateTime::fromMSecsSinceEpoch(failure.retryAt),
                                                                      QLocale::ShortFormat))
                                        : tr("Automatic sync paused."));
        }
    }
    return details.join('\n');
}
