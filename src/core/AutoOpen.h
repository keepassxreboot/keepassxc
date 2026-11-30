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

#ifndef KEEPASSXC_AUTOOPEN_H
#define KEEPASSXC_AUTOOPEN_H

#include <QList>
#include <QString>

class Database;
class Entry;

/**
 * Databases a database asks to open along with it: the entries of its "AutoOpen" group. The URL of an entry
 * is the database file, its password the password and its user name the key file. The "IfDevice" attribute
 * limits an entry to some computers.
 */
namespace AutoOpen
{
    struct Target
    {
        // The database the entry names, as written in it (placeholders resolved)
        QString databaseUrl;
        // Canonical path of that database; empty when the file does not exist
        QString databasePath;
        QString password;
        // Canonical path of the key file; empty without one or when it does not exist
        QString keyFilePath;

        bool isValid() const
        {
            return !databasePath.isEmpty();
        }
    };

    // ifDevice: comma separated computer names; a leading '!' excludes one. Naming a computer limits the
    // entry to the named ones; excluding one allows all the others.
    bool matchesDevice(const QString& ifDevice, const QString& hostName);

    // The entries of the AutoOpen group that apply to this computer, skipping expired ones
    QList<const Entry*> entries(Database* db, const QString& hostName);

    // Relative paths are relative to the folder of the database the entry is in
    Target resolve(const Entry* entry, const QString& ownerDatabasePath);
} // namespace AutoOpen

#endif // KEEPASSXC_AUTOOPEN_H
