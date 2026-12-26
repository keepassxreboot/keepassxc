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

#ifndef KEEPASSX_USERNAMEGENERATOR_H
#define KEEPASSX_USERNAMEGENERATOR_H

#include <QString>
#include <QStringList>

class UsernameGenerator
{
public:
    enum class Type
    {
        RandomWord,
        PlusAddressedEmail,
        CatchAllEmail,
        ForwardedAlias
    };

    UsernameGenerator();

    void setType(Type type);
    Type type() const;

    void setCapitalize(bool capitalize);
    bool capitalize() const;

    void setIncludeNumber(bool includeNumber);
    bool includeNumber() const;

    void setEmail(const QString& email);
    QString email() const;

    void setCatchAllDomain(const QString& domain);
    QString catchAllDomain() const;

    void setAliasDomain(const QString& domain);
    QString aliasDomain() const;

    bool isValid() const;
    QString generateUsername() const;

private:
    QString randomAlphanumeric(int length) const;
    QString randomWord() const;

    Type m_type = Type::RandomWord;
    bool m_capitalize = false;
    bool m_includeNumber = false;
    QString m_email;
    QString m_catchAllDomain;
    QString m_aliasDomain;
    QStringList m_wordlist;
};

#endif // KEEPASSX_USERNAMEGENERATOR_H
