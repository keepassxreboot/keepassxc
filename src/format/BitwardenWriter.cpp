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

#include "BitwardenWriter.h"

#include "core/Database.h"
#include "core/Entry.h"
#include "core/EntryAttributes.h"
#include "core/Group.h"
#include "core/Totp.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

namespace
{
    void collectFolders(const Group* group,
                        const Group* rootGroup,
                        const QString& prefix,
                        QJsonArray& folders,
                        QMap<const Group*, QString>& groupIds)
    {
        if (!group || group->isRecycled()) {
            return;
        }
        QString pathName = group->name();
        if (group != rootGroup) {
            if (!prefix.isEmpty()) {
                pathName = prefix + QStringLiteral("/") + group->name();
            }
            const QString id = group->uuid().toString(QUuid::WithoutBraces);
            groupIds.insert(group, id);
            QJsonObject folderObj;
            folderObj.insert(QStringLiteral("id"), id);
            folderObj.insert(QStringLiteral("name"), pathName);
            folders.append(folderObj);
        }
        for (const Group* child : group->children()) {
            collectFolders(child, rootGroup, group == rootGroup ? QString() : pathName, folders, groupIds);
        }
    }
} // namespace

bool BitwardenWriter::exportDatabase(const QString& path, const QSharedPointer<const Database>& db)
{
    m_error.clear();
    if (!db || !db->rootGroup()) {
        m_error = QObject::tr("Invalid database");
        return false;
    }

    QJsonArray folders;
    QMap<const Group*, QString> groupIds;
    collectFolders(db->rootGroup(), db->rootGroup(), QString(), folders, groupIds);

    QJsonArray items;
    for (const Entry* entry : db->rootGroup()->entriesRecursive()) {
        if (!entry || entry->isRecycled()) {
            continue;
        }

        const auto* attrs = entry->attributes();
        const QString entryType = attrs->value(EntryAttributes::EntryTypeAttribute);

        int bwType = 1; // Login
        if (entryType == QLatin1String("Note")) {
            bwType = 2;
        } else if (entryType == QLatin1String("Card")) {
            bwType = 3;
        } else if (entryType == QLatin1String("Identity")) {
            bwType = 4;
        } else if (entryType == QLatin1String("SSHKey")) {
            bwType = 5;
        }

        QJsonObject itemObj;
        itemObj.insert(QStringLiteral("id"), entry->uuid().toString(QUuid::WithoutBraces));
        if (groupIds.contains(entry->group())) {
            itemObj.insert(QStringLiteral("folderId"), groupIds.value(entry->group()));
        } else {
            itemObj.insert(QStringLiteral("folderId"), QJsonValue::Null);
        }
        itemObj.insert(QStringLiteral("type"), bwType);
        itemObj.insert(QStringLiteral("name"), entry->title());
        itemObj.insert(QStringLiteral("notes"), entry->notes());
        itemObj.insert(QStringLiteral("favorite"), entry->tagList().contains(QObject::tr("Favorite")));

        if (bwType == 1) {
            QJsonObject loginObj;
            loginObj.insert(QStringLiteral("username"), entry->username());
            loginObj.insert(QStringLiteral("password"), entry->password());
            if (entry->hasTotp()) {
                loginObj.insert(QStringLiteral("totp"),
                                Totp::writeSettings(entry->totpSettings(), entry->title(), entry->username(), true));
            }
            QJsonArray uris;
            if (!entry->url().isEmpty()) {
                QJsonObject uriObj;
                uriObj.insert(QStringLiteral("uri"), entry->url());
                uris.append(uriObj);
            }
            for (const QString& key : attrs->customKeys()) {
                if (key.startsWith(EntryAttributes::AdditionalUrlAttribute)) {
                    const QString extraUrl = attrs->value(key);
                    if (!extraUrl.isEmpty()) {
                        QJsonObject uriObj;
                        uriObj.insert(QStringLiteral("uri"), extraUrl);
                        uris.append(uriObj);
                    }
                }
            }
            if (!uris.isEmpty()) {
                loginObj.insert(QStringLiteral("uris"), uris);
            }
            itemObj.insert(QStringLiteral("login"), loginObj);
        } else if (bwType == 3) {
            QJsonObject cardObj;
            for (const QString& k :
                 {QStringLiteral("cardholderName"),
                  QStringLiteral("brand"),
                  QStringLiteral("number"),
                  QStringLiteral("expMonth"),
                  QStringLiteral("expYear"),
                  QStringLiteral("code")}) {
                const QString val = attrs->value(QStringLiteral("card_") + k);
                if (!val.isEmpty()) {
                    cardObj.insert(k, val);
                }
            }
            itemObj.insert(QStringLiteral("card"), cardObj);
        } else if (bwType == 5) {
            QJsonObject sshObj;
            sshObj.insert(QStringLiteral("privateKey"), attrs->value(QStringLiteral("ssh_private_key")));
            sshObj.insert(QStringLiteral("publicKey"), attrs->value(QStringLiteral("ssh_public_key")));
            sshObj.insert(QStringLiteral("keyFingerprint"), attrs->value(QStringLiteral("ssh_fingerprint")));
            itemObj.insert(QStringLiteral("sshKey"), sshObj);
        }

        // Export remaining custom attributes as Bitwarden custom fields
        QJsonArray fields;
        for (const QString& key : attrs->customKeys()) {
            if (key == EntryAttributes::EntryTypeAttribute
                || key.startsWith(EntryAttributes::AdditionalUrlAttribute)
                || key.startsWith(QStringLiteral("card_"))
                || key.startsWith(QStringLiteral("ssh_"))) {
                continue;
            }
            QJsonObject fieldObj;
            fieldObj.insert(QStringLiteral("name"), key);
            fieldObj.insert(QStringLiteral("value"), attrs->value(key));
            fieldObj.insert(QStringLiteral("type"), attrs->isProtected(key) ? 1 : 0);
            fields.append(fieldObj);
        }
        if (!fields.isEmpty()) {
            itemObj.insert(QStringLiteral("fields"), fields);
        }

        items.append(itemObj);
    }

    QJsonObject rootObj;
    rootObj.insert(QStringLiteral("encrypted"), false);
    rootObj.insert(QStringLiteral("folders"), folders);
    rootObj.insert(QStringLiteral("items"), items);

    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        m_error = file.errorString();
        return false;
    }
    file.write(QJsonDocument(rootObj).toJson(QJsonDocument::Indented));
    file.close();
    return true;
}

QString BitwardenWriter::errorString() const
{
    return m_error;
}
