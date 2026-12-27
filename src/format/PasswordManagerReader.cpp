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

#include "PasswordManagerReader.h"

#include "core/Database.h"
#include "core/Entry.h"
#include "core/EntryAttributes.h"
#include "core/Group.h"
#include "core/Totp.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QMap>
#include <QStack>
#include <QUrl>
#include <QXmlStreamReader>

namespace
{
    constexpr qint64 MAX_IMPORT_BYTES = 100LL * 1024 * 1024;

    Group* ensureGroupPath(Database* db, const QString& rawPath)
    {
        Group* group = db->rootGroup();
        const QString normalized = QString(rawPath).replace('\\', '/');
        for (const QString& segment : normalized.split('/', Qt::SkipEmptyParts)) {
            const QString trimmed = segment.trimmed();
            if (trimmed.isEmpty()) {
                continue;
            }
            Group* child = group->findChildByName(trimmed);
            if (!child) {
                child = new Group();
                child->setUuid(QUuid::createUuid());
                child->setName(trimmed);
                child->setParent(group);
            }
            group = child;
        }
        return group;
    }

    QString firstString(const QJsonObject& obj, std::initializer_list<const char*> keys)
    {
        for (const char* k : keys) {
            const QJsonValue v = obj.value(QLatin1String(k));
            if (v.isString()) {
                const QString s = v.toString();
                if (!s.isEmpty()) {
                    return s;
                }
            }
        }
        return {};
    }

    void applyTotpString(Entry* entry, const QString& rawTotp)
    {
        if (rawTotp.isEmpty()) {
            return;
        }
        QString otpStr = rawTotp.trimmed();
        if (!otpStr.startsWith(QLatin1String("otpauth://"), Qt::CaseInsensitive)) {
            QUrl url(QStringLiteral("otpauth://totp/%1:%2?secret=%3")
                         .arg(QString::fromLatin1(QUrl::toPercentEncoding(entry->title().isEmpty() ? QStringLiteral("Entry") : entry->title())),
                              QString::fromLatin1(QUrl::toPercentEncoding(entry->username())),
                              QString::fromLatin1(QUrl::toPercentEncoding(otpStr))));
            otpStr = url.toString(QUrl::FullyEncoded);
        }
        if (auto settings = Totp::parseSettings(otpStr)) {
            entry->setTotp(settings);
        }
    }

    void appendEntryUrl(Entry* entry, const QString& candidate)
    {
        const QString url = candidate.trimmed();
        if (url.isEmpty()) {
            return;
        }
        if (entry->url().isEmpty()) {
            entry->setUrl(url);
            return;
        }
        if (entry->url() == url) {
            return;
        }
        QString attrName(EntryAttributes::AdditionalUrlAttribute);
        int idx = 1;
        while (entry->attributes()->hasKey(attrName)) {
            if (entry->attributes()->value(attrName) == url) {
                return;
            }
            attrName = QStringLiteral("%1_%2").arg(EntryAttributes::AdditionalUrlAttribute, QString::number(idx++));
        }
        entry->attributes()->set(attrName, url);
    }

    void populateEntryFromJsonObject(const QJsonObject& item,
                                     Database* db,
                                     const QMap<QString, QString>& folderMap)
    {
        QString groupPath = firstString(item, {"group", "folder", "folderName", "category", "categoryName", "collection"});
        if (groupPath.isEmpty()) {
            const QString folderId = firstString(item, {"folderUuid", "folderId", "categoryUuid", "categoryId", "parent"});
            if (!folderId.isEmpty() && folderMap.contains(folderId)) {
                groupPath = folderMap.value(folderId);
            }
        }
        if (groupPath.isEmpty() && item.value(QLatin1String("folders")).isArray()) {
            const QJsonArray arr = item.value(QLatin1String("folders")).toArray();
            if (!arr.isEmpty() && arr.first().isString()) {
                groupPath = arr.first().toString();
            }
        }

        Group* targetGroup = groupPath.isEmpty() ? db->rootGroup() : ensureGroupPath(db, groupPath);
        auto* entry = new Entry();
        entry->setUuid(QUuid::createUuid());
        entry->setGroup(targetGroup);

        QString title = firstString(item, {"title", "name", "label", "service", "display_name"});
        QString username = firstString(item, {"username", "login", "email", "user", "userName", "secondaryLogin", "account"});
        QString password = firstString(item, {"password", "pass", "secret", "secondaryPassword"});
        QString notes = firstString(item, {"notes", "note", "memo", "description", "comment", "extra"});
        QString totp = firstString(item, {"totp", "otp", "otpauth", "otpSecret", "totpSecret", "otp_secret"});

        appendEntryUrl(entry, firstString(item, {"url", "domain", "website", "uri", "link", "origin", "login_url"}));
        for (const char* arrKey : {"urls", "uris", "websites"}) {
            const QJsonValue arrVal = item.value(QLatin1String(arrKey));
            if (arrVal.isArray()) {
                for (const QJsonValue& u : arrVal.toArray()) {
                    if (u.isString()) {
                        appendEntryUrl(entry, u.toString());
                    } else if (u.isObject()) {
                        appendEntryUrl(entry, firstString(u.toObject(), {"uri", "url", "value", "domain"}));
                    }
                }
            }
        }

        // Enpass / Password Boss / structured fields array
        if (item.value(QLatin1String("fields")).isArray()) {
            for (const QJsonValue& fv : item.value(QLatin1String("fields")).toArray()) {
                if (!fv.isObject()) {
                    continue;
                }
                const QJsonObject fObj = fv.toObject();
                const QString fName = firstString(fObj, {"label", "name", "type"});
                const QString fType = firstString(fObj, {"type"}).toLower();
                const QString fVal = fObj.value(QLatin1String("value")).toString();
                if (fVal.isEmpty()) {
                    continue;
                }
                if ((fType == QLatin1String("username") || fType == QLatin1String("email")) && username.isEmpty()) {
                    username = fVal;
                } else if (fType == QLatin1String("password") && password.isEmpty()) {
                    password = fVal;
                } else if (fType == QLatin1String("url")) {
                    appendEntryUrl(entry, fVal);
                } else if (fType == QLatin1String("totp") && totp.isEmpty()) {
                    totp = fVal;
                } else if (!fName.isEmpty()) {
                    const bool isSensitive = fObj.value(QLatin1String("sensitive")).toInt() == 1
                                             || fObj.value(QLatin1String("sensitive")).toBool()
                                             || fType == QLatin1String("password")
                                             || fName.contains(QLatin1String("secret"), Qt::CaseInsensitive)
                                             || fName.contains(QLatin1String("pin"), Qt::CaseInsensitive);
                    entry->attributes()->set(fName, fVal, isSensitive);
                }
            }
        }

        // Custom / generic fields object (e.g., Keeper custom_fields or JSON maps)
        for (const char* cfKey : {"custom", "custom_fields", "attributes"}) {
            if (item.value(QLatin1String(cfKey)).isArray()) {
                for (const QJsonValue& fv : item.value(QLatin1String(cfKey)).toArray()) {
                    if (!fv.isObject()) {
                        continue;
                    }
                    const QJsonObject fObj = fv.toObject();
                    const QString fName = firstString(fObj, {"name", "label", "key"});
                    const QString fVal = firstString(fObj, {"value"});
                    if (!fName.isEmpty() && !fVal.isEmpty()) {
                        entry->attributes()->set(fName, fVal, fName.contains(QLatin1String("secret"), Qt::CaseInsensitive));
                    }
                }
            }
        }

        if (title.isEmpty()) {
            title = !entry->url().isEmpty() ? QUrl::fromUserInput(entry->url()).host() : username;
        }
        entry->setTitle(title);
        entry->setUsername(username);
        entry->setPassword(password);
        entry->setNotes(notes);
        applyTotpString(entry, totp);

        if (item.value(QLatin1String("tags")).isArray()) {
            QStringList tags;
            for (const QJsonValue& tv : item.value(QLatin1String("tags")).toArray()) {
                if (tv.isString() && !tv.toString().isEmpty()) {
                    tags.append(tv.toString());
                }
            }
            if (!tags.isEmpty()) {
                entry->setTags(tags.join(';'));
            }
        }
    }

    QByteArray readBoundedFile(const QString& path, QString& errOut)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            errOut = file.errorString();
            return {};
        }
        if (file.size() > MAX_IMPORT_BYTES) {
            errOut = QObject::tr("Import file exceeds maximum allowed size (100 MB).");
            return {};
        }
        return file.read(MAX_IMPORT_BYTES);
    }
} // namespace

QSharedPointer<Database> PasswordManagerReader::convertJson(const QString& path)
{
    m_error.clear();
    const QByteArray bytes = readBoundedFile(path, m_error);
    if (!m_error.isEmpty()) {
        return {};
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        m_error = QObject::tr("Invalid JSON: %1").arg(parseError.errorString());
        return {};
    }

    auto db = QSharedPointer<Database>::create();
    QMap<QString, QString> folderMap;
    QJsonArray itemList;

    if (doc.isArray()) {
        itemList = doc.array();
    } else if (doc.isObject()) {
        const QJsonObject root = doc.object();

        // Build folder/category lookup table when present
        for (const char* folderArrKey : {"folders", "categories", "labels"}) {
            const QJsonValue fv = root.value(QLatin1String(folderArrKey));
            if (fv.isArray()) {
                for (const QJsonValue& v : fv.toArray()) {
                    if (!v.isObject()) {
                        continue;
                    }
                    const QJsonObject fo = v.toObject();
                    const QString id = firstString(fo, {"uuid", "id"});
                    const QString name = firstString(fo, {"title", "name", "label"});
                    if (!id.isEmpty() && !name.isEmpty()) {
                        folderMap.insert(id, name);
                    }
                }
            }
        }

        // Collect records from standard third-party password manager root arrays
        for (const char* arrKey :
             {"AUTHENTIFIANT", "records", "items", "entries", "passwords", "logins", "secrets", "accounts", "credentials"}) {
            const QJsonValue v = root.value(QLatin1String(arrKey));
            if (v.isArray()) {
                for (const QJsonValue& item : v.toArray()) {
                    itemList.append(item);
                }
            }
        }

        // If root itself is a map of collections (e.g., Dashlane sections or folder->items)
        if (itemList.isEmpty()) {
            for (auto it = root.begin(); it != root.end(); ++it) {
                if (it.value().isArray()) {
                    for (const QJsonValue& elem : it.value().toArray()) {
                        if (elem.isObject()) {
                            QJsonObject obj = elem.toObject();
                            if (!obj.contains(QLatin1String("group")) && !obj.contains(QLatin1String("folder"))) {
                                obj.insert(QLatin1String("group"), it.key());
                            }
                            itemList.append(obj);
                        }
                    }
                }
            }
        }
    }

    for (const QJsonValue& val : itemList) {
        if (val.isObject()) {
            populateEntryFromJsonObject(val.toObject(), db.data(), folderMap);
        }
    }

    return db;
}

QSharedPointer<Database> PasswordManagerReader::convertXml(const QString& path)
{
    m_error.clear();
    const QByteArray bytes = readBoundedFile(path, m_error);
    if (!m_error.isEmpty()) {
        return {};
    }

    // QXmlStreamReader never resolves external entities/DTDs (XXE-safe)
    QXmlStreamReader xml(bytes);
    auto db = QSharedPointer<Database>::create();

    QStack<Group*> groupStack;
    groupStack.push(db->rootGroup());

    Entry* currentEntry = nullptr;
    QString currentStringKey;
    QString currentStringValue;
    bool currentStringProtected = false;
    bool inEntryHistory = false;
    QString safeInCloudFieldName;
    QString safeInCloudFieldType;
    QMap<QString, QString> labelIdToName;

    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()) {
            const QString tag = xml.name().toString();
            const QString lower = tag.toLower();

            if (lower == QLatin1String("history")) {
                inEntryHistory = true;
                continue;
            }
            if (inEntryHistory) {
                continue;
            }

            if (lower == QLatin1String("group") || lower == QLatin1String("folder")
                || lower == QLatin1String("category")) {
                if (currentEntry) {
                    const QString grpText = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                    if (!grpText.isEmpty()) {
                        Group* movedGroup = ensureGroupPath(db.data(), grpText);
                        currentEntry->setGroup(movedGroup);
                    }
                } else {
                    const QString nameAttr = xml.attributes().value(QLatin1String("name")).toString().trimmed();
                    const QString titleAttr = xml.attributes().value(QLatin1String("title")).toString().trimmed();
                    auto* g = new Group();
                    g->setUuid(QUuid::createUuid());
                    g->setName(!nameAttr.isEmpty() ? nameAttr : titleAttr);
                    g->setParent(groupStack.top());
                    groupStack.push(g);
                }
            } else if (lower == QLatin1String("label")) {
                // SafeInCloud label definition
                const QString id = xml.attributes().value(QLatin1String("id")).toString();
                const QString name = xml.attributes().value(QLatin1String("name")).toString().trimmed();
                if (!id.isEmpty() && !name.isEmpty()) {
                    labelIdToName.insert(id, name);
                    ensureGroupPath(db.data(), name);
                }
            } else if (lower == QLatin1String("entry") || lower == QLatin1String("card")
                       || lower == QLatin1String("record") || lower == QLatin1String("account")
                       || lower == QLatin1String("login")) {
                if (!currentEntry) {
                    currentEntry = new Entry();
                    currentEntry->setUuid(QUuid::createUuid());
                    currentEntry->setGroup(groupStack.top());
                    const QString attrTitle = xml.attributes().value(QLatin1String("title")).toString().trimmed();
                    if (!attrTitle.isEmpty()) {
                        currentEntry->setTitle(attrTitle);
                    }
                }
            } else if (currentEntry && lower == QLatin1String("string")) {
                currentStringKey.clear();
                currentStringValue.clear();
                currentStringProtected = false;
            } else if (currentEntry && lower == QLatin1String("key")) {
                currentStringKey = xml.readElementText(QXmlStreamReader::SkipChildElements);
            } else if (currentEntry && lower == QLatin1String("value")) {
                currentStringProtected =
                    xml.attributes().value(QLatin1String("ProtectInMemory")).toString().compare(
                        QLatin1String("true"), Qt::CaseInsensitive)
                    == 0;
                currentStringValue = xml.readElementText(QXmlStreamReader::SkipChildElements);
            } else if (currentEntry && lower == QLatin1String("field")) {
                // SafeInCloud <field name="..." type="...">value</field>
                safeInCloudFieldName = xml.attributes().value(QLatin1String("name")).toString().trimmed();
                safeInCloudFieldType = xml.attributes().value(QLatin1String("type")).toString().toLower();
                const QString val = xml.readElementText(QXmlStreamReader::SkipChildElements);
                if (!val.isEmpty()) {
                    if (safeInCloudFieldType == QLatin1String("login") && currentEntry->username().isEmpty()) {
                        currentEntry->setUsername(val);
                    } else if (safeInCloudFieldType == QLatin1String("password") && currentEntry->password().isEmpty()) {
                        currentEntry->setPassword(val);
                    } else if (safeInCloudFieldType == QLatin1String("website")) {
                        appendEntryUrl(currentEntry, val);
                    } else if (safeInCloudFieldType == QLatin1String("notes")) {
                        currentEntry->setNotes(val);
                    } else if (safeInCloudFieldType == QLatin1String("one_time_password")) {
                        applyTotpString(currentEntry, val);
                    } else if (!safeInCloudFieldName.isEmpty()) {
                        currentEntry->attributes()->set(
                            safeInCloudFieldName,
                            val,
                            safeInCloudFieldType == QLatin1String("secret")
                                || safeInCloudFieldType == QLatin1String("password")
                                || safeInCloudFieldType == QLatin1String("pin"));
                    }
                }
            } else if (currentEntry && lower == QLatin1String("label_id")) {
                const QString lid = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                if (labelIdToName.contains(lid)) {
                    currentEntry->setGroup(ensureGroupPath(db.data(), labelIdToName.value(lid)));
                }
            } else if (currentEntry) {
                if (lower == QLatin1String("name") && !groupStack.isEmpty() && groupStack.top() != db->rootGroup()
                    && groupStack.top()->name().isEmpty()) {
                    groupStack.top()->setName(xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed());
                } else if (lower == QLatin1String("title") || lower == QLatin1String("name")) {
                    const QString t = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                    if (currentEntry->title().isEmpty()) {
                        currentEntry->setTitle(t);
                    }
                } else if (lower == QLatin1String("username") || lower == QLatin1String("user")
                           || lower == QLatin1String("login")) {
                    const QString u = xml.readElementText(QXmlStreamReader::SkipChildElements);
                    if (currentEntry->username().isEmpty()) {
                        currentEntry->setUsername(u);
                    }
                } else if (lower == QLatin1String("password") || lower == QLatin1String("pass")) {
                    const QString p = xml.readElementText(QXmlStreamReader::SkipChildElements);
                    if (currentEntry->password().isEmpty()) {
                        currentEntry->setPassword(p);
                    }
                } else if (lower == QLatin1String("url") || lower == QLatin1String("website")
                           || lower == QLatin1String("uri")) {
                    appendEntryUrl(currentEntry, xml.readElementText(QXmlStreamReader::SkipChildElements));
                } else if (lower == QLatin1String("notes") || lower == QLatin1String("note")
                           || lower == QLatin1String("comment") || lower == QLatin1String("comments")) {
                    currentEntry->setNotes(xml.readElementText(QXmlStreamReader::SkipChildElements));
                }
            } else if (!groupStack.isEmpty() && lower == QLatin1String("name") && groupStack.top() != db->rootGroup()
                       && groupStack.top()->name().isEmpty()) {
                groupStack.top()->setName(xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed());
            }
        } else if (xml.isEndElement()) {
            const QString lower = xml.name().toString().toLower();
            if (lower == QLatin1String("history")) {
                inEntryHistory = false;
                continue;
            }
            if (inEntryHistory) {
                continue;
            }
            if (currentEntry && lower == QLatin1String("string")) {
                if (currentStringKey == QLatin1String("Title")) {
                    currentEntry->setTitle(currentStringValue);
                } else if (currentStringKey == QLatin1String("UserName")) {
                    currentEntry->setUsername(currentStringValue);
                } else if (currentStringKey == QLatin1String("Password")) {
                    currentEntry->setPassword(currentStringValue);
                } else if (currentStringKey == QLatin1String("URL")) {
                    appendEntryUrl(currentEntry, currentStringValue);
                } else if (currentStringKey == QLatin1String("Notes")) {
                    currentEntry->setNotes(currentStringValue);
                } else if (currentStringKey.compare(QLatin1String("otp"), Qt::CaseInsensitive) == 0) {
                    applyTotpString(currentEntry, currentStringValue);
                } else if (!currentStringKey.isEmpty() && !currentStringValue.isEmpty()) {
                    currentEntry->attributes()->set(currentStringKey, currentStringValue, currentStringProtected);
                }
            } else if (currentEntry
                       && (lower == QLatin1String("entry") || lower == QLatin1String("card")
                           || lower == QLatin1String("record") || lower == QLatin1String("account")
                           || lower == QLatin1String("login"))) {
                currentEntry = nullptr;
            } else if (!currentEntry
                       && (lower == QLatin1String("group") || lower == QLatin1String("folder")
                           || lower == QLatin1String("category"))
                       && groupStack.size() > 1) {
                groupStack.pop();
            }
        }
    }

    if (xml.hasError()) {
        m_error = QObject::tr("Invalid XML: %1").arg(xml.errorString());
        return {};
    }

    return db;
}

bool PasswordManagerReader::hasError() const
{
    return !m_error.isEmpty();
}

QString PasswordManagerReader::errorString() const
{
    return m_error;
}
