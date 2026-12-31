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

#ifndef KEEPASSXC_DATABASESETTINGSWIDGETFDOSECRETS_H
#define KEEPASSXC_DATABASESETTINGSWIDGETFDOSECRETS_H

#include <QHash>
#include <QScopedPointer>
#include <QSharedPointer>
#include <QUuid>
#include <QWidget>

#include "fdosecrets/ClientAuth.h"

namespace Ui
{
    class DatabaseSettingsWidgetFdoSecrets;
}

namespace FdoSecrets
{
    class ClientRecordsModel;
}

class Database;
class DatabaseSettingsWidgetFdoSecrets : public QWidget
{
    Q_OBJECT
public:
    explicit DatabaseSettingsWidgetFdoSecrets(QWidget* parent = nullptr);
    ~DatabaseSettingsWidgetFdoSecrets() override;

    void loadSettings(QSharedPointer<Database> db);
    void saveSettings();
    /// Drop everything staged and stop following the database.
    void discard();

private slots:
    void addClientRecord();
    void editClientRecord();
    void removeClientRecord();
    void updateRecordButtons();

private:
    void settingsWarning();
    void updateOverlapWarning();
    /// Show the client authorizations as they are in the database, with the staged edits applied
    void refreshRecords();

    /// A client as it is stored: its record and its decisions by entry uuid.
    struct ClientState
    {
        FdoSecrets::ClientRecord record;
        QHash<QUuid, AuthDecision> decisions;
    };
    /// What was edited about one client. Only this is written on save, so
    /// answers to access requests given meanwhile are kept.
    struct StagedClient
    {
        /// The stored state the edits were made on.
        ClientState base;
        /// The edited record; invalid when only decisions changed.
        FdoSecrets::ClientRecord record;
        /// Changed decisions by entry uuid, Undecided for a removed one.
        QHash<QUuid, AuthDecision> decisions;
        bool removed = false;
    };

    ClientState storedState(const FdoSecrets::DBusClientId& id) const;
    /// @a stored with the edits staged for the client applied.
    ClientState editedState(const FdoSecrets::DBusClientId& id, ClientState stored) const;
    /// Whether saving would overwrite something stored after the edit was made.
    bool hasConflict(const StagedClient& staged, const ClientState& stored) const;

private:
    QScopedPointer<Ui::DatabaseSettingsWidgetFdoSecrets> m_ui;

    QSharedPointer<Database> m_db;

    class GroupModelNoRecycle;
    QScopedPointer<GroupModelNoRecycle> m_model;

    FdoSecrets::ClientRecordsModel* m_recordsModel = nullptr;

    // staged until the settings are saved, like every other page of the dialog
    QHash<FdoSecrets::DBusClientId, StagedClient> m_staged;
    QMetaObject::Connection m_databaseModified;
};

#endif // KEEPASSXC_DATABASESETTINGSWIDGETFDOSECRETS_H
