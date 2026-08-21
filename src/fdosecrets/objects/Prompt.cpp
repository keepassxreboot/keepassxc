/*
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

#include "Prompt.h"

#include "fdosecrets/objects/Collection.h"
#include "fdosecrets/objects/Item.h"
#include "fdosecrets/objects/Service.h"
#include "fdosecrets/objects/Session.h"
#include "fdosecrets/widgets/AccessControlDialog.h"

#include "FdoSecretsSettings.h"
#include "core/Entry.h"
#include "fdosecrets/ClientAuth.h"
#include "gui/MessageBox.h"

#include <QThread>
#include <QTimer>
#include <QWindow>

#include <algorithm>

namespace FdoSecrets
{
    const PromptResult PromptResult::Pending{PromptResult::AsyncPending};

    PromptBase::PromptBase(Service* parent)
        : DBusObject(parent)
    {
        connect(this, &PromptBase::completed, this, &PromptBase::deleteLater);
    }

    QWindow* PromptBase::findWindow(const QString& windowId)
    {
        // find parent window, or nullptr if not found
        bool ok = false;
        WId wid = windowId.toULongLong(&ok, 0);
        QWindow* parent = nullptr;
        if (ok) {
            parent = QWindow::fromWinId(wid);
        }
        if (parent) {
            // parent is not the child of any object, so make sure it gets deleted at some point
            QObject::connect(this, &QObject::destroyed, parent, &QObject::deleteLater);
        }
        return parent;
    }

    Service* PromptBase::service() const
    {
        return qobject_cast<Service*>(parent());
    }

    DBusResult PromptBase::prompt(const DBusClientPtr& client, const QString& windowId)
    {
        if (thread() != QThread::currentThread()) {
            DBusResult ret;
            QMetaObject::invokeMethod(
                this, "prompt", Qt::BlockingQueuedConnection, Q_ARG(QString, windowId), Q_RETURN_ARG(DBusResult, ret));
            return ret;
        }

        // the prompt is already being processed, do not schedule another run.
        // the ongoing one will emit the completed signal.
        if (m_signalSent || m_scheduled) {
            return {};
        }
        m_scheduled = true;

        QWeakPointer<DBusClient> weak = client;
        // nobody is left to answer once the client is gone
        connect(dbus().data(), &DBusMgr::clientDisconnected, this, [this, weak](const DBusClientPtr& gone) {
            if (gone == weak.lock()) {
                finishPrompt(true);
            }
        });
        // execute the actual prompt method in event loop to avoid block this method
        QTimer::singleShot(0, this, [this, weak, windowId]() {
            auto c = weak.lock();
            if (!c) {
                return;
            }
            if (m_signalSent) {
                return;
            }
            auto res = promptSync(c, windowId);
            if (!res.isPending()) {
                finishPrompt(res.isDismiss());
            }
        });
        return {};
    }

    DBusResult PromptBase::dismiss()
    {
        finishPrompt(true);
        return {};
    }

    QVariant PromptBase::currentResult() const
    {
        return "";
    }

    bool PromptBase::isFinished() const
    {
        return m_signalSent;
    }

    void PromptBase::finishPrompt(bool dismissed)
    {
        if (m_signalSent) {
            return;
        }
        m_signalSent = true;
        emit completed(dismissed, currentResult());
    }

    DeleteCollectionPrompt::DeleteCollectionPrompt(Service* parent, Collection* coll)
        : PromptBase(parent)
        , m_collection(coll)
    {
        // The QPointer alone is not enough: after Collection::removeFromDBus the
        // collection lingers until its deleteLater is delivered, with m_backend
        // already reset. Clear our reference as soon as the collection retires so
        // that a non-null m_collection always implies a usable backend, which
        // Collection::doDelete asserts on.
        connect(coll, &Collection::collectionAboutToDelete, this, [this]() { m_collection = nullptr; });
    }

    PromptResult DeleteCollectionPrompt::promptSync(const DBusClientPtr&, const QString& windowId)
    {
        MessageBox::OverrideParent override(findWindow(windowId));

        // if m_collection is already gone then treat as deletion accepted
        auto accepted = true;
        if (m_collection) {
            accepted = m_collection->doDelete();
        }
        return PromptResult::accepted(accepted);
    }

    CreateCollectionPrompt::CreateCollectionPrompt(Service* parent, QVariantMap properties, QString alias)
        : PromptBase(parent)
        , m_properties(std::move(properties))
        , m_alias(std::move(alias))
    {
    }

    QVariant CreateCollectionPrompt::currentResult() const
    {
        return QVariant::fromValue(DBusMgr::objectPathSafe(m_coll));
    }

    PromptResult CreateCollectionPrompt::promptSync(const DBusClientPtr&, const QString& windowId)
    {
        MessageBox::OverrideParent override(findWindow(windowId));

        bool created = false;
        // collection with the alias may be created since the prompt was created
        auto ret = service()->readAlias(m_alias, m_coll);
        if (ret.err()) {
            return ret;
        }
        if (!m_coll) {
            created = true;
            m_coll = service()->doNewDatabase();
            if (!m_coll) {
                return PromptResult::accepted(false);
            }
        }
        ret = m_coll->setProperties(m_properties);
        if (ret.err()) {
            if (created) {
                m_coll->removeFromDBus();
            }
            return ret;
        }
        if (!m_alias.isEmpty()) {
            ret = m_coll->addAlias(m_alias);
            if (ret.err()) {
                if (created) {
                    m_coll->removeFromDBus();
                }
                return ret;
            }
        }

        return {};
    }

    LockCollectionsPrompt::LockCollectionsPrompt(Service* parent, const QList<Collection*>& colls)
        : PromptBase(parent)
    {
        m_collections.reserve(colls.size());
        for (const auto& c : asConst(colls)) {
            m_collections << c;
            // clear the reference as soon as the collection retires, so promptSync
            // never calls into a collection whose backend is already gone.
            // A retired collection is skipped just like a destroyed one.
            connect(c, &Collection::collectionAboutToDelete, this, [this, c]() {
                for (auto& p : m_collections) {
                    if (p == c) {
                        p = nullptr;
                    }
                }
            });
        }
    }

    QVariant LockCollectionsPrompt::currentResult() const
    {
        return QVariant::fromValue(m_locked);
    }

    PromptResult LockCollectionsPrompt::promptSync(const DBusClientPtr&, const QString& windowId)
    {
        MessageBox::OverrideParent override(findWindow(windowId));

        for (const auto& c : asConst(m_collections)) {
            if (c) {
                auto accepted = c->doLock();
                if (accepted) {
                    m_locked << c->objectPath();
                }
            }
        }
        return PromptResult::accepted(m_locked.size() == m_collections.size());
    }

    UnlockPrompt::UnlockPrompt(Service* parent, const QSet<Collection*>& colls, const QSet<Item*>& items)
        : PromptBase(parent)
    {
        m_collections.reserve(colls.size());
        for (const auto& coll : asConst(colls)) {
            m_collections << coll;
            // a collection may retire while we are waiting for its unlock outcome,
            // in which case doneUnlockCollection will never fire for it.
            connect(coll, &Collection::collectionAboutToDelete, this, [this, coll]() { collectionRetired(coll); });
        }
        for (const auto& item : asConst(items)) {
            m_items[item->collection()] << item;
            // an item may retire (its database locking or closing) while the prompt
            // is pending. Clear our references right away: a retired item lingers
            // until its deleteLater is delivered, with its backend entry already
            // gone, so a non-null item must always imply a usable backend.
            connect(item, &Item::itemAboutToDelete, this, [this, item]() { itemRetired(item); });
        }
    }

    QVariant UnlockPrompt::currentResult() const
    {
        return QVariant::fromValue(m_unlocked);
    }

    PromptResult UnlockPrompt::promptSync(const DBusClientPtr& client, const QString& windowId)
    {
        MessageBox::OverrideParent override(findWindow(windowId));

        // for use in unlockItems
        m_windowId = windowId;
        m_client = client;

        // first unlock any collections.
        // register everything we will wait for upfront: doUnlock may complete
        // synchronously (already unlocked database), and the completion handler
        // must not conclude that all collections are done while some have not
        // even been issued yet.
        for (const auto& c : asConst(m_collections)) {
            if (c) {
                m_pendingCollections << c.data();
            } else {
                // the collection retired or was destroyed since the prompt was created
                m_numRejected += 1;
            }
        }
        for (const auto& c : asConst(m_collections)) {
            // skip entries that already resolved synchronously or retired mid-loop
            if (c && m_pendingCollections.contains(c.data())) {
                connect(c, &Collection::doneUnlockCollection, this, &UnlockPrompt::collectionUnlockFinished);
                // doUnlock is nonblocking, execution will continue in collectionUnlockFinished
                // it is ok to call doUnlock multiple times before it's actually unlocked by the user
                c->doUnlock();
            }
        }

        // unlock items directly if no collection unlocking pending
        // o.w. doing it in collectionUnlockFinished or collectionRetired
        if (m_pendingCollections.isEmpty()) {
            unlockItems();
        }

        return PromptResult::Pending;
    }

    void UnlockPrompt::collectionUnlockFinished(bool accepted)
    {
        auto coll = qobject_cast<Collection*>(sender());
        if (!coll) {
            return;
        }

        // one shot
        coll->disconnect(this);

        if (!m_pendingCollections.remove(coll)) {
            // not awaiting this collection (already resolved or retired)
            return;
        }

        if (accepted) {
            m_unlocked << coll->objectPath();
        } else {
            m_numRejected += 1;
            // no longer need to unlock the item if its containing collection didn't unlock.
            m_items.remove(coll);
        }

        // if we got response for all collections
        if (m_pendingCollections.isEmpty()) {
            // next step is to unlock items
            unlockItems();
        }
    }

    void UnlockPrompt::collectionRetired(Collection* coll)
    {
        // the collection is going away (already removed from DBus, backend reset);
        // stop referencing it so no doUnlock/doneUnlockCollection is attempted on it
        for (auto& p : m_collections) {
            if (p == coll) {
                p = nullptr;
            }
        }
        m_items.remove(coll);

        if (!m_pendingCollections.remove(coll)) {
            // nothing was issued for it yet (promptSync not run) or it already resolved;
            // promptSync accounts for cleared entries itself
            return;
        }

        // treat as if the collection rejected the unlock
        m_numRejected += 1;
        if (m_pendingCollections.isEmpty()) {
            unlockItems();
        }
    }

    void UnlockPrompt::itemRetired(Item* item)
    {
        // the item is going away (already removed from DBus, backend about to reset);
        // stop referencing it. A null item is treated as rejected, same as a destroyed one.
        for (auto& items : m_items) {
            for (auto& p : items) {
                if (p == item) {
                    p = nullptr;
                }
            }
        }
        for (auto& p : m_entryToItems) {
            if (p == item) {
                p = nullptr;
            }
        }
        for (auto& request : m_accessRequests) {
            for (auto& p : request.items) {
                if (p == item) {
                    p = nullptr;
                }
            }
        }
    }

    void UnlockPrompt::unlockItems()
    {
        // may be reached from multiple paths (last collection resolving vs retiring)
        if (m_unlockItemsStarted) {
            return;
        }
        m_unlockItemsStarted = true;

        auto client = m_client.lock();
        if (!client) {
            // client already gone
            return;
        }

        // sort out which entries the user has to be asked about, per collection:
        // decisions are stored in the database an entry belongs to, and whether
        // the client is known is a per database fact, so each database gets a
        // dialog of its own
        for (auto collIt = m_items.constBegin(); collIt != m_items.constEnd(); ++collIt) {
            AccessRequest request{collIt.key(), {}};
            for (const auto& item : collIt.value()) {
                if (!item) {
                    m_numRejected += 1;
                    continue;
                }
                auto entry = item->backend();
                const auto decision = service()->authDecision(client, entry);
                if (decision == AuthDecision::Undecided) {
                    request.items.insert(entry->uuid(), item);
                } else if (!decisionAllows(decision)) {
                    m_numRejected += 1;
                }
            }
            if (!request.items.isEmpty()) {
                m_accessRequests << request;
            }
        }
        // a stable order for the user, whatever order the client named the items in
        std::sort(m_accessRequests.begin(), m_accessRequests.end(), [](const auto& lhs, const auto& rhs) {
            return lhs.collection->name() < rhs.collection->name();
        });
        askNextAccessRequest();
    }

    void UnlockPrompt::askNextAccessRequest()
    {
        auto client = m_client.lock();
        if (!client) {
            // client already gone
            return;
        }

        // one dialog at a time; the next one is shown when this one concludes,
        // unless the prompt was dismissed meanwhile
        while (!isFinished() && !m_accessRequests.isEmpty()) {
            const auto request = m_accessRequests.takeFirst();
            // entries may have retired while earlier dialogs were open
            m_entryToItems.clear();
            QList<Entry*> entries;
            for (auto it = request.items.constBegin(); it != request.items.constEnd(); ++it) {
                if (!it.value()) {
                    m_numRejected += 1;
                    continue;
                }
                m_entryToItems.insert(it.key(), it.value());
                entries << it.value()->backend();
            }
            if (!request.collection || entries.isEmpty()) {
                continue;
            }

            // A record whose hash no longer matches identifies the client but
            // must be decided again; the dialog shows the change. Either way a
            // remembered decision is stored under that record.
            const auto res = resolveClient(entries.first()->database(), *client);
            FingerprintChangeInfo fingerprintChange;
            if (res.fingerprintChanged) {
                fingerprintChange.mismatchedDepths = res.mismatchedDepths;
                fingerprintChange.authorizedOn = res.changed.created;
            }
            KnownClientInfo known;
            const auto& record = res.record.isValid() ? res.record : res.changed;
            if (const auto rule = record.isValid() ? record.identifyingRule(*client) : nullptr) {
                known = KnownClientInfo{record.name, record.created, *rule};
            }

            auto ac = new AccessControlDialog(findWindow(m_windowId),
                                              entries,
                                              request.collection->name(),
                                              client->name(),
                                              client->processInfo(),
                                              AuthOption::Persist,
                                              fingerprintChange,
                                              known);
            connect(ac, &AccessControlDialog::finished, this, &UnlockPrompt::itemUnlockFinished);
            connect(ac, &AccessControlDialog::finished, ac, &AccessControlDialog::deleteLater);
            // a dismissed prompt takes its question back
            connect(this, &PromptBase::completed, ac, [ac]() {
                if (ac->isVisible()) {
                    ac->reject();
                }
            });
            // the dialog is asking about entries that do not survive the database
            // locking or closing. Withdraw the question in that case, as if the
            // user rejected it.
            connect(request.collection, &Collection::collectionLockChanged, ac, [ac](bool locked) {
                if (locked) {
                    ac->reject();
                }
            });
            connect(request.collection, &Collection::collectionAboutToDelete, ac, &AccessControlDialog::reject);
            ac->open();
            return;
        }

        // if anything is not unlocked, treat the whole prompt as dismissed
        // so the client has a chance to handle the error
        finishPrompt(m_numRejected > 0);
    }

    void UnlockPrompt::itemUnlockFinished(const QHash<QUuid, AuthDecision>& decisions,
                                          AuthDecision forFutureEntries,
                                          bool persist,
                                          const QSet<int>& matchDepths)
    {
        if (isFinished()) {
            // dismissed while the dialog was open: its answer is void
            return;
        }
        auto client = m_client.lock();
        if (!client) {
            // client already gone
            qDebug() << "DBus client gone before item unlocking finish";
            return;
        }
        // one identity record per involved database, created or updated on first use
        QHash<Database*, DBusClientId> recordIds;
        const auto ensureRecord = [&](Database* db) {
            auto idIt = recordIds.find(db);
            if (idIt == recordIds.end()) {
                idIt = recordIds.insert(db, upsertClientRecord(db, *client, matchDepths));
            }
            return idIt.value();
        };
        for (auto it = decisions.constBegin(); it != decisions.constEnd(); ++it) {
            const auto& uuid = it.key();
            // get back the corresponding item
            auto item = m_entryToItems.value(uuid);
            if (!item) {
                // the item retired while the dialog was open, it can no longer be unlocked
                m_numRejected += 1;
                continue;
            }

            auto decision = it.value();
            auto entry = item->backend();
            if (persist && (decision == AuthDecision::Allowed || decision == AuthDecision::Denied)) {
                const auto id = ensureRecord(entry->database());
                if (!id.isNull()) {
                    // stored in the database; the read path finds it there, no
                    // connection local state needed
                    setEntryClientDecision(entry, id, decision);
                } else {
                    // nothing to anchor an identity record on: degrade to a once
                    // decision instead of inventing a connection lifetime tier
                    decision = decision == AuthDecision::Allowed ? AuthDecision::AllowedOnce : AuthDecision::DeniedOnce;
                    client->setConnectionDecision(entry, decision);
                }
            } else {
                client->setConnectionDecision(entry, decision);
            }

            if (decisionAllows(decision)) {
                m_unlocked += item->objectPath();
            } else {
                m_numRejected += 1;
            }
        }
        if (forFutureEntries != AuthDecision::Undecided && persist) {
            // the catch-all lives in the identity record of each involved database
            for (auto dbIt = recordIds.constBegin(); dbIt != recordIds.constEnd(); ++dbIt) {
                auto record = loadClientRecord(dbIt.key(), dbIt.value());
                if (record.isValid()) {
                    record.allEntries = forFutureEntries;
                    saveClientRecord(dbIt.key(), record);
                }
            }
        }
        // only now: remembering the answer is what gives a new client its record
        for (const auto& item : asConst(m_entryToItems)) {
            if (item) {
                service()->noteRequest(client, item->backend());
            }
        }
        askNextAccessRequest();
    }

    DeleteItemPrompt::DeleteItemPrompt(Service* parent, Item* item)
        : PromptBase(parent)
        , m_item(item)
    {
    }

    PromptResult DeleteItemPrompt::promptSync(const DBusClientPtr&, const QString& windowId)
    {
        MessageBox::OverrideParent override(findWindow(windowId));

        // if m_item is gone, assume it's already deleted
        bool deleted = true;
        if (m_item) {
            deleted = m_item->doDelete();
        }
        return PromptResult::accepted(deleted);
    }

    CreateItemPrompt::CreateItemPrompt(Service* parent,
                                       Collection* coll,
                                       QVariantMap properties,
                                       Secret secret,
                                       bool replace)
        : PromptBase(parent)
        , m_coll(coll)
        , m_properties(std::move(properties))
        , m_secret(std::move(secret))
        , m_replace(replace)
        , m_item(nullptr)
        // session aliveness also need to be tracked, for potential use later in updateItem
        , m_sess(m_secret.session)
    {
    }

    QVariant CreateItemPrompt::currentResult() const
    {
        return QVariant::fromValue(DBusMgr::objectPathSafe(m_item));
    }

    PromptResult CreateItemPrompt::promptSync(const DBusClientPtr& client, const QString& windowId)
    {
        if (!m_coll) {
            return PromptResult::accepted(false);
        }

        // save a weak reference to the client which may be used asynchronously later
        m_client = client;

        // give the user a chance to unlock the collection
        // UnlockPrompt will handle the case of collection already unlocked
        auto prompt = PromptBase::Create<UnlockPrompt>(service(), QSet<Collection*>{m_coll.data()}, QSet<Item*>{});
        if (!prompt) {
            return DBusResult{QDBusError::InternalError};
        }
        // postpone anything after the prompt
        connect(prompt, &PromptBase::completed, this, [this, windowId](bool dismissed) {
            if (dismissed) {
                finishPrompt(dismissed);
            } else {
                auto res = createItem(windowId);
                if (res.err()) {
                    qWarning() << "FdoSecrets:" << res;
                    finishPrompt(true);
                }
            }
        });

        auto ret = prompt->prompt(client, windowId);
        if (ret.err()) {
            return ret;
        }
        return PromptResult::Pending;
    }

    DBusResult CreateItemPrompt::createItem(const QString& windowId)
    {
        auto client = m_client.lock();
        if (!client) {
            // client already gone
            return {};
        }

        if (!m_coll) {
            return DBusResult{DBUS_ERROR_SECRET_NO_SUCH_OBJECT};
        }

        // get itemPath to create item and
        // try to find an existing item using attributes
        QString itemPath{};
        auto iterAttr = m_properties.find(DBUS_INTERFACE_SECRET_ITEM + ".Attributes");
        if (iterAttr != m_properties.end()) {
            // the actual value in iterAttr.value() is QDBusArgument, which represents a structure
            // and qt has no idea what this corresponds to.
            // we thus force a conversion to StringStringMap here. The conversion is registered in
            // DBusTypes.cpp
            auto attributes = iterAttr.value().value<StringStringMap>();

            itemPath = attributes.value(ItemAttributes::PathKey);

            // check existing item using attributes
            QList<Item*> existing;
            auto ret = m_coll->searchItems(client, attributes, existing);
            if (ret.err()) {
                return ret;
            }
            if (!existing.isEmpty() && m_replace) {
                m_item = existing.front();
            }
        }

        if (!m_item) {
            // the item doesn't exist yet, create it
            m_item = m_coll->doNewItem(client, itemPath);
            if (!m_item) {
                // may happen if entry somehow ends up in recycle bin
                return DBusResult{DBUS_ERROR_SECRET_NO_SUCH_OBJECT};
            }
        }

        // the item may be locked due to authorization
        // give the user a chance to unlock the item
        auto prompt = PromptBase::Create<UnlockPrompt>(service(), QSet<Collection*>{}, QSet<Item*>{m_item});
        if (!prompt) {
            return DBusResult{QDBusError::InternalError};
        }
        // postpone anything after the confirmation
        connect(prompt, &PromptBase::completed, this, [this](bool dismissed) {
            if (dismissed) {
                finishPrompt(dismissed);
            } else {
                auto res = updateItem();
                if (res.err()) {
                    qWarning() << "FdoSecrets:" << res;
                    finishPrompt(true);
                }
            }
        });

        auto ret = prompt->prompt(client, windowId);
        if (ret.err()) {
            return ret;
        }
        return {};
    }

    DBusResult CreateItemPrompt::updateItem()
    {
        auto client = m_client.lock();
        if (!client) {
            // client already gone
            return {};
        }

        if (!m_sess || m_sess != m_secret.session) {
            return DBusResult(DBUS_ERROR_SECRET_NO_SESSION);
        }
        if (!m_item) {
            return {};
        }
        auto ret = m_item->setProperties(m_properties);
        if (ret.err()) {
            return ret;
        }
        ret = m_item->setSecret(client, m_secret);
        if (ret.err()) {
            return ret;
        }

        // finally can finish the prompt without dismissing it
        finishPrompt(false);
        return {};
    }
} // namespace FdoSecrets
