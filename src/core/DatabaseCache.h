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

#ifndef KEEPASSXC_DATABASECACHE_H
#define KEEPASSXC_DATABASECACHE_H

#include <QDateTime>
#include <QString>

class Database;

/**
 * Manages opt-in, encrypted local copies of database files that are stored in
 * locations that may become unavailable (e.g., NFS or SMB network shares).
 *
 * Copies are exact duplicates of the original database file and are only used
 * while the original cannot be read. Changes are never saved to either of them,
 * see Database::openLocalCopy().
 */
namespace DatabaseCache
{
    bool isEnabled(const QString& databasePath);
    bool setEnabled(const QString& databasePath, bool enabled);

    QString copyPath(const QString& databasePath);
    QDateTime lastUpdated(const QString& databasePath);
    bool hasCopy(const QString& databasePath);
    bool shouldUseCopy(const QString& databasePath);

    bool update(const Database& database, QString* error = nullptr);
} // namespace DatabaseCache

#endif // KEEPASSXC_DATABASECACHE_H
