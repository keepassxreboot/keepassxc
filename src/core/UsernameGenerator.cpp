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

#include "UsernameGenerator.h"

#include "core/PassphraseGenerator.h"
#include "core/Resources.h"
#include "crypto/Random.h"

#include <QFile>
#include <QRegularExpression>
#include <QTextStream>

namespace
{
    const QString ALPHANUM = QStringLiteral("abcdefghijklmnopqrstuvwxyz0123456789");
} // namespace

UsernameGenerator::UsernameGenerator()
{
    const QString path = resources()->wordlistPath(PassphraseGenerator::DefaultWordList);
    QFile file(path);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream in(&file);
        static const QRegularExpression re(QStringLiteral("^\\d*\\s*"));
        while (!in.atEnd()) {
            QString word = in.readLine().trimmed();
            word.remove(re);
            if (!word.isEmpty()) {
                m_wordlist.append(word);
            }
        }
    }
}

void UsernameGenerator::setType(Type type)
{
    m_type = type;
}

UsernameGenerator::Type UsernameGenerator::type() const
{
    return m_type;
}

void UsernameGenerator::setCapitalize(bool capitalize)
{
    m_capitalize = capitalize;
}

bool UsernameGenerator::capitalize() const
{
    return m_capitalize;
}

void UsernameGenerator::setIncludeNumber(bool includeNumber)
{
    m_includeNumber = includeNumber;
}

bool UsernameGenerator::includeNumber() const
{
    return m_includeNumber;
}

void UsernameGenerator::setEmail(const QString& email)
{
    m_email = email.trimmed();
}

QString UsernameGenerator::email() const
{
    return m_email;
}

void UsernameGenerator::setCatchAllDomain(const QString& domain)
{
    m_catchAllDomain = domain.trimmed();
}

QString UsernameGenerator::catchAllDomain() const
{
    return m_catchAllDomain;
}

void UsernameGenerator::setAliasDomain(const QString& domain)
{
    m_aliasDomain = domain.trimmed();
}

QString UsernameGenerator::aliasDomain() const
{
    return m_aliasDomain;
}

bool UsernameGenerator::isValid() const
{
    switch (m_type) {
    case Type::RandomWord:
        return true;
    case Type::PlusAddressedEmail: {
        const int atIdx = m_email.indexOf('@');
        return atIdx > 0 && atIdx < m_email.length() - 1;
    }
    case Type::CatchAllEmail:
        return !m_catchAllDomain.isEmpty() && m_catchAllDomain.contains('.');
    case Type::ForwardedAlias:
        return !m_aliasDomain.isEmpty() && m_aliasDomain.contains('.');
    }
    return false;
}

QString UsernameGenerator::randomAlphanumeric(int length) const
{
    QString result;
    result.reserve(length);
    for (int i = 0; i < length; ++i) {
        result.append(ALPHANUM.at(randomGen()->randomUInt(ALPHANUM.length())));
    }
    return result;
}

QString UsernameGenerator::randomWord() const
{
    if (m_wordlist.isEmpty()) {
        return randomAlphanumeric(8);
    }
    QString word = m_wordlist.at(randomGen()->randomUInt(m_wordlist.size()));
    if (m_capitalize && !word.isEmpty()) {
        word[0] = word[0].toUpper();
    }
    if (m_includeNumber) {
        word.append(QString::number(randomGen()->randomUInt(10000)).rightJustified(4, '0'));
    }
    return word;
}

QString UsernameGenerator::generateUsername() const
{
    switch (m_type) {
    case Type::RandomWord:
        return randomWord();
    case Type::PlusAddressedEmail: {
        const int atIdx = m_email.indexOf('@');
        if (atIdx <= 0 || atIdx >= m_email.length() - 1) {
            return {};
        }
        const QString local = m_email.left(atIdx);
        const QString domain = m_email.mid(atIdx + 1);
        return QStringLiteral("%1+%2@%3").arg(local, randomAlphanumeric(8), domain);
    }
    case Type::CatchAllEmail:
        if (m_catchAllDomain.isEmpty()) {
            return {};
        }
        return QStringLiteral("%1@%2").arg(randomAlphanumeric(8), m_catchAllDomain);
    case Type::ForwardedAlias:
        if (m_aliasDomain.isEmpty()) {
            return {};
        }
        return QStringLiteral("%1.%2@%3").arg(randomWord().toLower(), randomAlphanumeric(4), m_aliasDomain);
    }
    return {};
}
