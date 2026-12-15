/*
 *  Copyright (C) 2025 KeePassXC Team <team@keepassxc.org>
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

#ifndef KEEPASSXC_REMOTESETTINGS_H
#define KEEPASSXC_REMOTESETTINGS_H

#include <QDateTime>
#include <QMap>
#include <QSharedPointer>
#include <QVariant>

class Database;

struct RemoteCommand
{
    QString command;
    QString input;
    int timeoutMsec = 10000;
    QString program(bool manual = false) const;
    bool operator==(const RemoteCommand&) const = default;
};

struct RemoteParams
{
    QString name;
    RemoteCommand download;
    RemoteCommand upload;
    RemoteCommand check;

    QByteArray fingerprint(const RemoteCommand* active = nullptr, QString* program = nullptr) const;
    bool valid() const;
    bool operator==(const RemoteParams&) const = default;
};

struct RemoteSchedule
{
    bool afterSave = false;
    bool afterUnlock = false;
    bool onFocus = false;
    bool onReconnect = false;
    bool periodic = false;
    int interval = 60;

    bool operator==(const RemoteSchedule&) const = default;
    bool enabled() const;
};

struct RemoteCheckpoint
{
    QByteArray local;
    QByteArray remote;
    QDateTime success;
};

class RemoteSettings
{
public:
    explicit RemoteSettings(QSharedPointer<Database> db = {});
    void setDatabase(QSharedPointer<Database> db);
    void loadSettings();
    void saveSettings() const;
    void setProfile(const RemoteParams& params);
    void removeProfile(const QString& name);
    QList<RemoteParams> profiles() const;

    bool approved(const RemoteParams& profile, const RemoteCommand* active = nullptr, QString* program = nullptr) const;
    bool approve(const RemoteParams& profile);
    void revoke(const QString& name);
    RemoteCheckpoint checkpoint(const RemoteParams& profile) const;
    void record(const RemoteParams& profile, const RemoteCheckpoint& checkpoint);

    RemoteSchedule schedule;

private:
    QString profileId(const QString& name) const;
    QMap<QString, RemoteParams> m_profiles;
    QMap<QString, RemoteParams> m_originalProfiles;
    QSharedPointer<Database> m_db;
    QString m_identity;
    QVariantMap m_approvals;
};
#endif // KEEPASSXC_REMOTESETTINGS_H
