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

#include "DomainRules.h"

#include <QRegularExpression>
#include <QUrl>

QList<QStringList> DomainRules::globalEquivalentDomains()
{
    return {
        {QStringLiteral("youtube.com"), QStringLiteral("google.com"), QStringLiteral("gmail.com")},
        {QStringLiteral("apple.com"), QStringLiteral("icloud.com")},
        {QStringLiteral("bing.com"),
         QStringLiteral("hotmail.com"),
         QStringLiteral("live.com"),
         QStringLiteral("microsoft.com"),
         QStringLiteral("msn.com"),
         QStringLiteral("passport.net"),
         QStringLiteral("windows.com"),
         QStringLiteral("microsoftonline.com"),
         QStringLiteral("office.com"),
         QStringLiteral("office365.com"),
         QStringLiteral("microsoftstore.com"),
         QStringLiteral("xbox.com"),
         QStringLiteral("azure.com"),
         QStringLiteral("cloud.microsoft")},
        {QStringLiteral("paypal.com"), QStringLiteral("paypal-search.com")},
        {QStringLiteral("amazon.com"),
         QStringLiteral("amazon.co.uk"),
         QStringLiteral("amazon.de"),
         QStringLiteral("amazon.fr"),
         QStringLiteral("amazon.in"),
         QStringLiteral("amazon.ca"),
         QStringLiteral("amazon.co.jp"),
         QStringLiteral("amazon.com.au"),
         QStringLiteral("amazon.es"),
         QStringLiteral("amazon.it")},
        {QStringLiteral("facebook.com"), QStringLiteral("messenger.com")},
        {QStringLiteral("twitter.com"), QStringLiteral("x.com")},
        {QStringLiteral("proton.me"), QStringLiteral("protonmail.com"), QStringLiteral("protonvpn.com")},
        {QStringLiteral("atlassian.com"),
         QStringLiteral("bitbucket.org"),
         QStringLiteral("trello.com"),
         QStringLiteral("jira.com")},
        {QStringLiteral("stackexchange.com"),
         QStringLiteral("superuser.com"),
         QStringLiteral("stackoverflow.com"),
         QStringLiteral("serverfault.com"),
         QStringLiteral("mathoverflow.net"),
         QStringLiteral("askubuntu.com"),
         QStringLiteral("stackapps.com")},
        {QStringLiteral("docusign.com"), QStringLiteral("docusign.net")},
        {QStringLiteral("autodesk.com"), QStringLiteral("tinkercad.com")},
    };
}

namespace
{
    bool isDisallowedEquivalentDomain(const QString& domain)
    {
        if (domain.isEmpty() || !domain.contains('.') || domain.contains('*') || domain.contains('?')
            || domain.contains('/') || domain.contains(':')) {
            return true;
        }
        if (domain.startsWith('.') || domain.endsWith('.') || domain.contains(QLatin1String(".."))) {
            return true;
        }
        static const QRegularExpression ipv4Re(QStringLiteral("^\\d{1,3}(\\.\\d{1,3}){3}$"));
        if (ipv4Re.match(domain).hasMatch()) {
            return true;
        }
        const QStringList labels = domain.split('.');
        bool tldOk = false;
        labels.last().toInt(&tldOk);
        if (tldOk) {
            return true;
        }
        static const QSet<QString> blockedSuffixes = {
            QStringLiteral("co.uk"),         QStringLiteral("org.uk"),         QStringLiteral("gov.uk"),
            QStringLiteral("ac.uk"),         QStringLiteral("com.au"),         QStringLiteral("net.au"),
            QStringLiteral("org.au"),        QStringLiteral("edu.au"),         QStringLiteral("co.jp"),
            QStringLiteral("ne.jp"),         QStringLiteral("or.jp"),          QStringLiteral("com.br"),
            QStringLiteral("co.in"),         QStringLiteral("co.nz"),          QStringLiteral("com.cn"),
            QStringLiteral("atlassian.net"), QStringLiteral("statuspage.io"),  QStringLiteral("windowsazure.com"),
            QStringLiteral("github.io"),     QStringLiteral("gitlab.io"),      QStringLiteral("herokuapp.com"),
            QStringLiteral("pages.dev"),     QStringLiteral("workers.dev"),    QStringLiteral("appspot.com"),
            QStringLiteral("s3.amazonaws.com"),
        };
        return blockedSuffixes.contains(domain);
    }
} // namespace

QList<QStringList> DomainRules::parseCustomRules(const QStringList& lines)
{
    QList<QStringList> rules;
    for (const auto& line : lines) {
        QStringList group;
        for (const auto& raw : line.split(',', Qt::SkipEmptyParts)) {
            const QString domain = normalizeDomain(raw);
            if (!isDisallowedEquivalentDomain(domain) && !group.contains(domain)) {
                group.append(domain);
            }
        }
        if (group.size() >= 2) {
            rules.append(group);
        }
    }
    return rules;
}

QString DomainRules::normalizeDomain(const QString& urlOrHost)
{
    QString trimmed = urlOrHost.trimmed().toLower();
    if (trimmed.isEmpty()) {
        return {};
    }

    QUrl url = trimmed.contains(QStringLiteral("://")) ? QUrl(trimmed) : QUrl::fromUserInput(trimmed);
    QString host = url.host().toLower();
    if (host.isEmpty()) {
        host = trimmed;
    }
    if (host.startsWith(QStringLiteral("www."))) {
        host = host.mid(4);
    }
    return host;
}

QSet<QString> DomainRules::equivalentDomains(const QString& urlOrHost, const QList<QStringList>& customRules)
{
    const QString target = normalizeDomain(urlOrHost);
    if (target.isEmpty()) {
        return {};
    }

    QSet<QString> result{target};
    auto collectFrom = [&](const QList<QStringList>& groups) {
        for (const auto& group : groups) {
            bool matches = false;
            for (const auto& d : group) {
                if (target == d || target.endsWith('.' + d)) {
                    matches = true;
                    break;
                }
            }
            if (matches) {
                for (const auto& d : group) {
                    result.insert(d);
                }
            }
        }
    };

    collectFrom(globalEquivalentDomains());
    collectFrom(customRules);
    return result;
}

bool DomainRules::areEquivalent(const QString& urlOrHostA,
                                const QString& urlOrHostB,
                                const QList<QStringList>& customRules)
{
    const QString normA = normalizeDomain(urlOrHostA);
    const QString normB = normalizeDomain(urlOrHostB);
    if (normA.isEmpty() || normB.isEmpty()) {
        return false;
    }
    if (normA == normB) {
        return true;
    }

    const QSet<QString> equivA = equivalentDomains(normA, customRules);
    for (const auto& d : equivA) {
        if (normB == d || normB.endsWith('.' + d)) {
            return true;
        }
    }
    return false;
}
