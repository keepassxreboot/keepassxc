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

#ifndef KEEPASSXC_PASSWORDMANAGERREADER_H
#define KEEPASSXC_PASSWORDMANAGERREADER_H

#include <QSharedPointer>
#include <QString>

class Database;

/*!
 * Imports third-party JSON and XML password manager exports (Dashlane, Keeper, Enpass,
 * Avast, GNOME Keyring, Passky, Passman, Password Boss, Psono, KeePass 2 XML, SafeInCloud XML,
 * Password Safe XML, Sticky Password XML, Delinea XML, Password Depot XML, etc.).
 */
class PasswordManagerReader
{
public:
    PasswordManagerReader() = default;
    ~PasswordManagerReader() = default;

    QSharedPointer<Database> convertJson(const QString& path);
    QSharedPointer<Database> convertXml(const QString& path);

    bool hasError() const;
    QString errorString() const;

private:
    QString m_error;
};

#endif // KEEPASSXC_PASSWORDMANAGERREADER_H
