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

#include "TwoFactorAuth.h"

#include "core/Database.h"
#include "core/Entry.h"
#include "core/EntryAttributes.h"
#include "core/Group.h"
#include "core/Totp.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QSet>
#include <QUrl>

namespace
{
    QString hostFromUrl(const QUrl& url)
    {
        if (!url.isValid() || url.host().isEmpty()) {
            return {};
        }

        auto host = url.host().toLower();
        while (host.endsWith('.')) {
            host.chop(1);
        }
        if (host.isEmpty()) {
            return {};
        }

        const auto aceHost = QUrl::toAce(host);
        return aceHost.isEmpty() ? host : aceHost;
    }
} // namespace

QString TwoFactorAuth::normalizedHost(const QString& urlString)
{
    const auto url = QUrl::fromUserInput(urlString.trimmed());
    const auto scheme = url.scheme().toLower();
    if (!url.isValid() || (scheme != "http" && scheme != "https")) {
        return {};
    }

    return hostFromUrl(url);
}

QString TwoFactorAuth::normalizedServiceDomain(const QString& rawDomain)
{
    auto domain = rawDomain.trimmed();
    if (domain.isEmpty()) {
        return {};
    }

    if (!domain.contains("://")) {
        domain.prepend("http://");
    }

    auto host = hostFromUrl(QUrl(domain));
    if (host.startsWith("www.")) {
        host.remove(0, 4);
    }

    return host;
}

QStringList TwoFactorAuth::lookupKeys(const QString& host, HostKeyResolver resolver)
{
    QStringList keys;
    if (host.isEmpty()) {
        return keys;
    }

    keys << host;

    QString canonical;
    if (resolver) {
        canonical = resolver(host);
    } else if (host.startsWith("www.")) {
        canonical = host.mid(4);
    }
    canonical = canonical.trimmed().toLower();
    if (!canonical.isEmpty() && !keys.contains(canonical)) {
        keys << canonical;
    }

    return keys;
}

bool TwoFactorAuth::hasConfiguredTotp(const Entry* entry)
{
    if (!entry) {
        return false;
    }

    if (entry->hasTotp()) {
        return true;
    }

    // Per the feature definition an "otp" field that exists and is non-empty
    // counts as configured, even if its content cannot be parsed.
    return !entry->attributes()->value(Totp::ATTRIBUTE_OTP).trimmed().isEmpty();
}

QList<TwoFactorAuth::Service> TwoFactorAuth::parseServiceList(const QByteArray& jsonData, QString* error)
{
    if (error) {
        error->clear();
    }

    QJsonParseError parseError;
    const auto document = QJsonDocument::fromJson(jsonData, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error) {
            *error = parseError.error != QJsonParseError::NoError ? parseError.errorString()
                                                                  : QStringLiteral("Unexpected JSON root element");
        }
        return {};
    }

    QList<Service> services;
    const auto root = document.object();
    for (auto it = root.constBegin(); it != root.constEnd(); ++it) {
        if (!it.value().isObject()) {
            continue;
        }

        const auto object = it.value().toObject();

        Service service;
        service.name = it.key();

        const auto addDomain = [&service](const QString& rawDomain) {
            const auto domain = normalizedServiceDomain(rawDomain);
            if (!domain.isEmpty() && !service.domains.contains(domain)) {
                service.domains << domain;
            }
        };

        for (const auto& domain : object.value("domains").toArray()) {
            addDomain(domain.toString());
        }
        // Legacy schema used a single "domain" (sometimes "url") field
        addDomain(object.value("domain").toString());
        addDomain(object.value("url").toString());

        if (service.domains.isEmpty()) {
            continue;
        }

        for (const auto& method : object.value("tfa").toArray()) {
            const auto methodName = method.toString().toLower();
            if (methodName == "totp" || methodName == "software") {
                service.supportsSoftwareToken = true;
            }
        }

        const auto documentation = object.value("documentation").toString().trimmed();
        const QUrl documentationUrl(documentation);
        if (documentationUrl.isValid()
            && (documentationUrl.scheme() == "http" || documentationUrl.scheme() == "https")) {
            service.documentation = documentation;
        }

        const auto exceptions = object.value("exceptions");
        if (exceptions.isObject()) {
            service.exceptionText = exceptions.toObject().value("text").toString().trimmed();
        } else if (exceptions.isString()) {
            service.exceptionText = exceptions.toString().trimmed();
        }
        if (service.exceptionText.isEmpty()) {
            service.exceptionText = object.value("notes").toString().trimmed();
        }

        services << service;
    }

    return services;
}

QList<TwoFactorAuth::EntryData> TwoFactorAuth::collectEntryData(const QSharedPointer<Database>& db)
{
    QList<EntryData> entries;
    if (!db || !db->rootGroup()) {
        return entries;
    }

    for (auto* entry : db->rootGroup()->entriesRecursive()) {
        if (entry->isRecycled() || entry->excludeFromReports()) {
            continue;
        }

        EntryData data;
        data.uuid = entry->uuid();
        data.totpConfigured = hasConfiguredTotp(entry);
        for (const auto& rawUrl : entry->getAllUrls()) {
            data.urls << entry->resolveMultiplePlaceholders(rawUrl);
        }
        entries << data;
    }

    return entries;
}

QList<TwoFactorAuth::Match>
TwoFactorAuth::matchEntryData(const QList<EntryData>& entries, const QList<Service>& services, HostKeyResolver resolver)
{
    QList<Match> matches;

    QHash<QString, QList<int>> domainIndex;
    for (int i = 0; i < services.size(); ++i) {
        if (!services[i].supportsSoftwareToken) {
            continue;
        }
        for (const auto& domain : services[i].domains) {
            domainIndex[domain] << i;
        }
    }
    if (domainIndex.isEmpty()) {
        return matches;
    }

    // Hosts repeat across entries; resolve the lookup keys only once each.
    QHash<QString, QStringList> keyCache;

    QSet<QString> seen;
    for (const auto& entry : entries) {
        for (const auto& url : entry.urls) {
            const auto host = normalizedHost(url);
            if (host.isEmpty()) {
                continue;
            }

            QStringList keys;
            const auto cacheIt = keyCache.constFind(host);
            if (cacheIt != keyCache.constEnd()) {
                keys = cacheIt.value();
            } else {
                keys = lookupKeys(host, resolver);
                keyCache.insert(host, keys);
            }

            for (const auto& key : keys) {
                for (const auto serviceIndex : domainIndex.value(key)) {
                    const auto dedupKey = entry.uuid.toString() + ':' + QString::number(serviceIndex);
                    if (seen.contains(dedupKey)) {
                        continue;
                    }
                    seen.insert(dedupKey);

                    Match match;
                    match.entryUuid = entry.uuid;
                    match.matchedUrl = url;
                    match.serviceIndex = serviceIndex;
                    match.totpConfigured = entry.totpConfigured;
                    matches << match;
                }
            }
        }
    }

    return matches;
}

QList<TwoFactorAuth::Match>
TwoFactorAuth::analyze(const QSharedPointer<Database>& db, const QList<Service>& services, HostKeyResolver resolver)
{
    auto matches = matchEntryData(collectEntryData(db), services, resolver);

    if (db && db->rootGroup()) {
        for (auto& match : matches) {
            match.entry = db->rootGroup()->findEntryByUuid(match.entryUuid);
        }
    }

    return matches;
}
