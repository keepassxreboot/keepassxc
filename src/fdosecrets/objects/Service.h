/*
 *  Copyright (C) 2018 Aetf <aetf@unlimitedcodeworks.xyz>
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

#ifndef KEEPASSXC_FDOSECRETS_SERVICE_H
#define KEEPASSXC_FDOSECRETS_SERVICE_H

#include "fdosecrets/ClientAuth.h"
#include "fdosecrets/dbus/DBusClient.h"
#include "fdosecrets/dbus/DBusObject.h"

class DatabaseTabWidget;
class DatabaseWidget;
class Group;

class FdoSecretsPlugin;

namespace FdoSecrets
{

    class Collection;
    class Item;
    class PromptBase;
    class Session;

    class Service : public DBusObject // clazy: exclude=ctor-missing-parent-argument
    {
        Q_OBJECT
        Q_CLASSINFO("D-Bus Interface", DBUS_INTERFACE_SECRET_SERVICE_LITERAL)

        explicit Service(FdoSecretsPlugin* plugin, QPointer<DatabaseTabWidget> dbTabs, QSharedPointer<DBusMgr> dbus);

    public:
        /**
         * @brief Create a new instance of `Service`. Its parent is set to `null`
         * @return pointer to newly created Service, or nullptr if error
         * This may be caused by
         *   - failed initialization
         */
        static QSharedPointer<Service>
        Create(FdoSecretsPlugin* plugin, QPointer<DatabaseTabWidget> dbTabs, QSharedPointer<DBusMgr> dbus);
        ~Service() override;

        Q_INVOKABLE DBusResult openSession(const DBusClientPtr& client,
                                           const QString& algorithm,
                                           const QVariant& input,
                                           QVariant& output,
                                           Session*& result);
        Q_INVOKABLE DBusResult createCollection(const QVariantMap& properties,
                                                const QString& alias,
                                                Collection*& collection,
                                                PromptBase*& prompt);
        Q_INVOKABLE DBusResult searchItems(const DBusClientPtr& client,
                                           const StringStringMap& attributes,
                                           QList<Item*>& unlocked,
                                           QList<Item*>& locked);

        Q_INVOKABLE DBusResult unlock(const DBusClientPtr& client,
                                      const QList<DBusObject*>& objects,
                                      QList<DBusObject*>& unlocked,
                                      PromptBase*& prompt);

        Q_INVOKABLE DBusResult lock(const QList<DBusObject*>& objects, QList<DBusObject*>& locked, PromptBase*& prompt);

        Q_INVOKABLE DBusResult getSecrets(const DBusClientPtr& client,
                                          const QList<Item*>& items,
                                          Session* session,
                                          ItemSecretMap& secrets) const;

        Q_INVOKABLE DBusResult readAlias(const QString& name, Collection*& collection) const;

        Q_INVOKABLE DBusResult setAlias(const QString& name, Collection* collection);

        /**
         * List of collections
         * @return
         */
        Q_INVOKABLE DBUS_PROPERTY DBusResult collections(QList<Collection*>& collections) const;

    signals:
        void collectionCreated(Collection* collection);
        void collectionDeleted(Collection* collection);
        void collectionChanged(Collection* collection);

        /**
         * Finish signal for async action doUnlockDatabaseInDialog
         * @param accepted If false, the action is cancelled by the user
         * @param dbWidget The dbWidget the action is on
         */
        void doneUnlockDatabaseInDialog(bool accepted, DatabaseWidget* dbWidget);

    public:
        /**
         * List of sessions
         * @return
         */
        QList<Session*> sessions() const;

        FdoSecretsPlugin* plugin() const
        {
            return m_plugin;
        }

        /**
         * The authorization decision of @a client for @a entry, the only place
         * where all its sources combine: everyone is Allowed while the
         * confirmAccessItem setting is off; otherwise the client's decision for
         * this connection wins, falling back to the decision persisted in the
         * entry's database. Undecided means the user has to be asked.
         */
        AuthDecision authDecision(const DBusClientPtr& client, const Entry* entry);

        /**
         * Remember that @a client asked for @a entry, for the client editor to
         * suggest. Does nothing while the client has no record in the entry's
         * database.
         */
        void noteRequest(const DBusClientPtr& client, const Entry* entry);

        /**
         * Entries the client with the record @a id asked for since KeePassXC
         * started. Kept in memory only.
         */
        QSet<QUuid> requestedEntries(const Database* db, const DBusClientId& id) const;

        /**
         * Same as authDecision(), also consuming any once decision. Called when
         * the client accesses the entry, so the request is noted.
         */
        AuthDecision consumeAuthDecision(const DBusClientPtr& client, const Entry* entry);

    public slots:
        bool doLockDatabase(DatabaseWidget* dbWidget);
        bool doCloseDatabase(DatabaseWidget* dbWidget);
        Collection* doNewDatabase();
        void doSwitchToDatabaseSettings(DatabaseWidget* dbWidget);

        /**
         * Async, connect to signal doneUnlockDatabaseInDialog for finish notification
         * @param dbWidget
         */
        void doUnlockDatabaseInDialog(DatabaseWidget* dbWidget);

        /**
         * Async, connect to signal doneUnlockDatabaseInDialog for finish notification
         * @param dbWidget
         */
        void doUnlockAnyDatabaseInDialog();

    private slots:
        void ensureDefaultAlias();

        void onDatabaseUnlockDialogFinished(bool accepted, DatabaseWidget* dbWidget);
        void onDatabaseTabOpened(DatabaseWidget* dbWidget, bool emitSignal);
        void monitorDatabaseExposedGroup(DatabaseWidget* dbWidget);

        void onCollectionAliasAboutToAdd(const QString& alias);
        void onCollectionAliasAdded(const QString& alias);

        void onCollectionAliasRemoved(const QString& alias);

    private:
        bool initialize();

        /**
         * Find collection by alias name
         * @param alias
         * @return the collection under alias
         */
        Collection* findCollection(const QString& alias) const;

        /**
         * Find collection by dbWidget
         * @param db
         * @return the collection corresponding to the db
         */
        Collection* findCollection(const DatabaseWidget* db) const;

        DBusResult unlockedCollections(QList<Collection*>& unlocked) const;

    private:
        FdoSecretsPlugin* m_plugin{nullptr};
        QPointer<DatabaseTabWidget> m_databases{};

        QHash<QString, Collection*> m_aliases{};
        QList<Collection*> m_collections{};
        QHash<const DatabaseWidget*, Collection*> m_dbToCollection{};

        QList<Session*> m_sessions{};

        /// uuids of requested entries, by database uuid and client record
        QHash<QPair<QUuid, DBusClientId>, QSet<QUuid>> m_requestedEntries{};

        bool m_insideEnsureDefaultAlias{false};
        bool m_unlockingAnyDatabase{false};
        // list of db currently has unlock dialog shown
        struct UnlockingDbEntry
        {
            // oneshot connection on databaseUnlocked, delaying the done signal
            // until the database has actually finished unlocking
            QMetaObject::Connection unlockedConn;
            // cleanup in case the widget is destroyed while its dialog is open,
            // otherwise the stale entry would block unlock dialogs forever
            QMetaObject::Connection destroyedConn;
        };
        QHash<const DatabaseWidget*, UnlockingDbEntry> m_unlockingDb{};
        QSet<const DatabaseWidget*> m_lockingDb{}; // list of db being locking
    };

} // namespace FdoSecrets

#endif // KEEPASSXC_FDOSECRETS_SERVICE_H
