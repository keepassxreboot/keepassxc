/*
 *  Copyright (C) 2023 KeePassXC Team <team@keepassxc.org>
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

#include "RemoteSettings.h"

#include "core/Config.h"
#include "core/Database.h"
#include "core/Group.h"
#include "core/Metadata.h"

#include <QCryptographicHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>

namespace
{
    QByteArray digest(const QByteArray& data)
    {
        return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
    }

    QJsonObject serialize(const RemoteParams& profile)
    {
        QJsonObject result;
        result["name"] = profile.name;
        auto add = [&](const QString& prefix, const RemoteCommand& command) {
            result[prefix + "Command"] = command.command;
            result[prefix + "CommandInput"] = command.input;
            result[prefix + "TimeoutMsec"] = command.timeoutMsec;
        };
        add("download", profile.download);
        add("upload", profile.upload);
        if (!profile.check.command.isEmpty() || !profile.check.input.isEmpty() || profile.check.timeoutMsec != 10000) {
            add("check", profile.check);
        }
        return result;
    }

    void storeLocal(const QString& identity, const QVariantMap& local)
    {
        if (identity.isEmpty()) {
            return;
        }
        auto all = config()->get(Config::RemoteSync).toMap();
        if (local.isEmpty()) {
            all.remove(identity);
        } else {
            all.insert(identity, local);
        }
        config()->set(Config::RemoteSync, all);
    }
} // namespace

QString RemoteCommand::program(bool manual) const
{
    auto name = QProcess::splitCommand(command).value(0);
    if (manual) {
        return name;
    }
    if (name.isEmpty() || name.contains("{TEMP_DATABASE}")
        || (QFileInfo(name).isRelative() && (name.contains('/') || name.contains('\\')))) {
        return {};
    }
    const auto path = QStandardPaths::findExecutable(name);
    return path.isEmpty() ? QString() : QFileInfo(path).canonicalFilePath();
}

bool RemoteParams::valid() const
{
    if (name.isEmpty() || (download.command.isEmpty() && upload.command.isEmpty())) {
        return false;
    }
    for (const auto* cmd : {&download, &upload, &check}) {
        if (!cmd->command.isEmpty()
            && (cmd->timeoutMsec < 1 || cmd->timeoutMsec > 300000 || cmd->program().isEmpty())) {
            return false;
        }
    }
    return true;
}

QByteArray RemoteParams::fingerprint(const RemoteCommand* active, QString* program) const
{
    auto data = serialize(*this);
    auto resolve = [&](const RemoteCommand& command) {
        const auto path = command.program();
        if (program && active == &command) {
            *program = path;
        }
        return path;
    };
    data["downloadPath"] = resolve(download);
    data["uploadPath"] = resolve(upload);
    data["checkPath"] = resolve(check);
    return digest(QJsonDocument(data).toJson(QJsonDocument::Compact));
}

bool RemoteSchedule::enabled() const
{
    return afterSave || afterUnlock || onFocus || onReconnect || periodic;
}

RemoteSettings::RemoteSettings(QSharedPointer<Database> db)
{
    setDatabase(std::move(db));
}

void RemoteSettings::setDatabase(QSharedPointer<Database> db)
{
    m_db = std::move(db);
    loadSettings();
}

QString RemoteSettings::profileId(const QString& name) const
{
    return QString::fromLatin1(digest(name.toUtf8()).toHex());
}

bool RemoteSettings::approved(const RemoteParams& profile, const RemoteCommand* active, QString* program) const
{
    const auto saved = m_approvals.value(profileId(profile.name)).toMap();
    return !m_identity.isEmpty() && !saved.isEmpty() && profile.valid()
           && saved.value("fingerprint").toByteArray() == profile.fingerprint(active, program);
}

bool RemoteSettings::approve(const RemoteParams& profile)
{
    if (m_identity.isEmpty() || !profile.valid()) {
        return false;
    }
    if (!approved(profile)) {
        m_approvals.insert(profileId(profile.name), QVariantMap{{"fingerprint", profile.fingerprint()}});
    }
    return true;
}

void RemoteSettings::revoke(const QString& name)
{
    m_approvals.remove(profileId(name));
}

RemoteCheckpoint RemoteSettings::checkpoint(const RemoteParams& profile) const
{
    if (!approved(profile)) {
        return {};
    }
    const auto saved = m_approvals.value(profileId(profile.name)).toMap();
    return {
        saved.value("local").toByteArray(), saved.value("remote").toByteArray(), saved.value("success").toDateTime()};
}

void RemoteSettings::record(const RemoteParams& profile, const RemoteCheckpoint& checkpoint)
{
    if (!approved(profile)) {
        return;
    }
    const auto id = profileId(profile.name);
    auto local = config()->get(Config::RemoteSync).toMap().value(m_identity).toMap();
    auto approvals = local.value("profiles").toMap();
    auto saved = approvals.value(id).toMap();
    if (saved.value("fingerprint").toByteArray() != profile.fingerprint()) {
        return;
    }
    saved["local"] = checkpoint.local;
    saved["remote"] = checkpoint.remote;
    saved["success"] = checkpoint.success;
    approvals[id] = saved;
    m_approvals = approvals;
    local["profiles"] = approvals;
    storeLocal(m_identity, local);
}

void RemoteSettings::setProfile(const RemoteParams& params)
{
    if (!params.name.isEmpty()) {
        if (m_profiles.value(params.name) != params) {
            revoke(params.name);
        }
        m_profiles.insert(params.name, params);
    }
}

void RemoteSettings::removeProfile(const QString& name)
{
    m_profiles.remove(name);
    revoke(name);
}

QList<RemoteParams> RemoteSettings::profiles() const
{
    return m_profiles.values();
}

void RemoteSettings::loadSettings()
{
    m_profiles.clear();
    m_originalProfiles.clear();
    m_identity.clear();
    m_approvals.clear();
    schedule = {};
    if (!m_db || !m_db->isInitialized()) {
        return;
    }

    const auto data = m_db->metadata()->customData()->value(CustomData::RemoteProgramSettings);
    const auto profiles = QJsonDocument::fromJson(data.toUtf8()).array();
    for (const auto& item : profiles) {
        const auto obj = item.toObject();
        auto read = [&](const QString& prefix) {
            const auto timeout = obj.value(prefix + "TimeoutMsec");
            return RemoteCommand{obj.value(prefix + "Command").toString(),
                                 obj.value(prefix + "CommandInput").toString(),
                                 timeout.isUndefined() ? 10000 : timeout.toInt(-1)};
        };
        setProfile({obj.value("name").toString(), read("download"), read("upload"), read("check")});
    }

    m_originalProfiles = m_profiles;
    const auto path = QFileInfo(m_db->filePath()).canonicalFilePath();
    if (path.isEmpty() || m_db->isTemporaryDatabase() || m_db->rootGroup()->uuid().isNull()) {
        return;
    }
    m_identity = QString::fromLatin1(digest(m_db->rootGroup()->uuid().toRfc4122() + path.toUtf8()).toHex());
    const auto local = config()->get(Config::RemoteSync).toMap().value(m_identity).toMap();
    m_approvals = local.value("profiles").toMap();
    schedule.afterSave = local.value("save").toBool();
    schedule.afterUnlock = local.value("unlock").toBool();
    schedule.onFocus = local.value("focus").toBool();
    schedule.onReconnect = local.value("reconnect").toBool();
    bool ok;
    const auto seconds = local.value("interval", 60).toLongLong(&ok);
    if (ok && seconds >= 0 && seconds <= INT_MAX) {
        schedule.interval = int(seconds);
        schedule.periodic = local.value("periodic").toBool();
    }
}

void RemoteSettings::saveSettings() const
{
    if (!m_db) {
        return;
    }
    auto* custom = m_db->metadata()->customData();
    QJsonArray profiles;
    for (const auto& profile : m_profiles) {
        profiles.append(serialize(profile));
    }
    const auto data = QString::fromUtf8(QJsonDocument(profiles).toJson(QJsonDocument::Compact));
    if (m_profiles != m_originalProfiles) {
        custom->set(CustomData::RemoteProgramSettings, data);
    }
    QVariantMap local;
    if (!m_approvals.isEmpty() || schedule.enabled()) {
        local = {{"profiles", m_approvals},
                 {"save", schedule.afterSave},
                 {"unlock", schedule.afterUnlock},
                 {"focus", schedule.onFocus},
                 {"reconnect", schedule.onReconnect},
                 {"periodic", schedule.periodic},
                 {"interval", schedule.interval}};
    }
    storeLocal(m_identity, local);
}
