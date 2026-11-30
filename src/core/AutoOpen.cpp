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

#include "AutoOpen.h"

#include <QDir>
#include <QFileInfo>
#include <QUrl>

#include "core/Database.h"
#include "core/Entry.h"
#include "core/Group.h"

namespace
{
    QFileInfo fileFromUrl(const QString& location, const QString& ownerDatabasePath)
    {
        QFileInfo info;
        if (location.startsWith("file://")) {
            info.setFile(QUrl(location).toLocalFile());
        } else {
            info.setFile(location);
            if (info.isRelative()) {
                info.setFile(QFileInfo(ownerDatabasePath).absoluteDir(), location);
            }
        }
        return info;
    }
} // namespace

bool AutoOpen::matchesDevice(const QString& ifDevice, const QString& hostName)
{
    if (ifDevice.isEmpty()) {
        return true;
    }

    bool matches = false;
    const auto devices = ifDevice.split(",");
    for (auto device : devices) {
        device = device.trimmed();
        if (device.startsWith("!")) {
            if (device.mid(1).compare(hostName, Qt::CaseInsensitive) == 0) {
                // Machine name matched an exclusion, don't load this database
                return false;
            }
            // Not matching an exclusion allows loading on all machines
            matches = true;
        } else if (device.compare(hostName, Qt::CaseInsensitive) == 0) {
            // Explicitly named for loading
            matches = true;
        }
    }
    return matches;
}

QList<const Entry*> AutoOpen::entries(Database* db, const QString& hostName)
{
    QList<const Entry*> result;
    auto* group = db && db->rootGroup() ? db->rootGroup()->findGroupByPath("/AutoOpen") : nullptr;
    if (!group) {
        return result;
    }

    for (const auto* entry : group->entries()) {
        if (entry->isExpired() || entry->url().isEmpty()
            || (entry->password().isEmpty() && entry->username().isEmpty())) {
            continue;
        }
        if (matchesDevice(entry->attribute("IfDevice"), hostName)) {
            result.append(entry);
        }
    }
    return result;
}

AutoOpen::Target AutoOpen::resolve(const Entry* entry, const QString& ownerDatabasePath)
{
    Target target;
    const auto keyFile = entry->resolveMultiplePlaceholders(entry->username());
    target.password = entry->resolveMultiplePlaceholders(entry->password());
    target.databaseUrl = entry->resolveMultiplePlaceholders(entry->url());
    if (target.databaseUrl.startsWith("kdbx://")) {
        target.databaseUrl = target.databaseUrl.mid(7);
    }

    const auto databaseFile = fileFromUrl(target.databaseUrl, ownerDatabasePath);
    if (!databaseFile.isFile()) {
        return target;
    }
    target.databasePath = databaseFile.canonicalFilePath();

    if (!keyFile.isEmpty()) {
        target.keyFilePath = fileFromUrl(keyFile, ownerDatabasePath).canonicalFilePath();
    }
    return target;
}
