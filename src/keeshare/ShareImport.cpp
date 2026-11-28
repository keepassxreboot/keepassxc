/*
 *  Copyright (C) 2019 KeePassXC Team <team@keepassxc.org>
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
#include "ShareImport.h"
#include "core/EntryAttributes.h"
#include "core/EntryPlaceholders.h"
#include "core/Group.h"
#include "core/Merger.h"
#include "format/KeePass2Reader.h"
#include "keeshare/KeeShare.h"
#include "keys/PasswordKey.h"

#include <../minizip/unzip.h>
#include <QBuffer>

namespace
{
    QByteArray readZipFile(void* uf)
    {
        QByteArray data;
        char buffer[8192];
        unzOpenCurrentFile(uf);
        while (true) {
            int bytes = unzReadCurrentFile(uf, buffer, sizeof(buffer));
            if (bytes <= 0) {
                break;
            }
            data.append(buffer, bytes);
        }
        unzCloseCurrentFile(uf);
        return data;
    }

    /**
     * Replace field references ({REF:...}) inside an attribute value.
     *
     * References are resolved against the share container only, using the
     * given entry as context. A reference that cannot be resolved within the
     * container is replaced by an empty string. If the entry has no group
     * (history items) all references are removed.
     *
     * @return the sanitized value
     */
    QString neutralizeReferences(const Entry* context, QString value)
    {
        constexpr int maxIterations = 10;
        for (int i = 0; i < maxIterations; ++i) {
            const auto match = EntryPlaceholders::matchReference(value);
            if (!match.hasMatch()) {
                return value;
            }
            QString resolved;
            if (context && context->group()) {
                resolved = context->resolvePlaceholder(match.captured(0));
                if (resolved == match.captured(0)) {
                    resolved.clear();
                }
            }
            value.replace(match.capturedStart(0), match.capturedLength(0), resolved);
        }
        // Still references left (e.g. self-reproducing values): drop the value
        return EntryPlaceholders::matchReference(value).hasMatch() ? QString() : value;
    }

    /**
     * Field references in a share container are resolved by KeePassXC against the
     * database the share is merged into. A share participant could therefore inject
     * entries like {REF:P@T:Bank} that reveal private entries of the importing user
     * (e.g. through browser integration, auto-type or a re-export of the share).
     * Resolve all references within the container itself before merging.
     *
     * @return number of attribute values that contained references
     */
    int neutralizeReferencesInContainer(Database* sourceDb)
    {
        int changed = 0;

        // Resolve all values first, then write them: resolving must see the original container content.
        // History items have no group, their references are removed.
        QList<QPair<Entry*, QHash<QString, QString>>> pending;
        for (auto* entry : sourceDb->rootGroup()->entriesRecursive(true)) {
            QHash<QString, QString> values;
            for (const auto& key : entry->attributes()->keys()) {
                const auto value = entry->attributes()->value(key);
                if (EntryPlaceholders::matchReference(value).hasMatch()) {
                    values.insert(key, neutralizeReferences(entry, value));
                }
            }
            if (!values.isEmpty()) {
                pending.append({entry, values});
            }
        }
        for (const auto& item : pending) {
            auto* attributes = item.first->attributes();
            for (auto it = item.second.constBegin(); it != item.second.constEnd(); ++it) {
                attributes->set(it.key(), it.value(), attributes->isProtected(it.key()));
                ++changed;
            }
        }

        return changed;
    }
} // namespace

ShareObserver::Result ShareImport::containerInto(const QString& resolvedPath,
                                                 const KeeShareSettings::Reference& reference,
                                                 Group* targetGroup)
{
    QByteArray dbData;

    auto uf = unzOpen64(resolvedPath.toLatin1().constData());
    if (uf) {
        // Open zip share, extract database portion, ignore signature file
        char zipFileName[256];
        auto err = unzGoToFirstFile(uf);
        while (err == UNZ_OK) {
            unzGetCurrentFileInfo64(uf, nullptr, zipFileName, sizeof(zipFileName), nullptr, 0, nullptr, 0);
            if (QString(zipFileName).compare(KeeShare::containerFileName()) == 0) {
                dbData = readZipFile(uf);
            }
            err = unzGoToNextFile(uf);
        }
        unzClose(uf);
    } else {
        // Open KDBX file directly
        QFile file(resolvedPath);
        if (!file.open(QIODevice::ReadOnly)) {
            qCritical("Unable to open file %s.", qPrintable(reference.path));
            return {reference.path, ShareObserver::Result::Error, file.errorString()};
        }
        dbData = file.readAll();
        file.close();
    }

    QBuffer buffer(&dbData);
    buffer.open(QIODevice::ReadOnly);

    KeePass2Reader reader;
    auto key = QSharedPointer<CompositeKey>::create();
    key->addKey(QSharedPointer<PasswordKey>::create(reference.password));
    auto sourceDb = QSharedPointer<Database>::create();
    sourceDb->setEmitModified(false);
    if (!reader.readDatabase(&buffer, key, sourceDb.data())) {
        qCritical("Error while parsing the database: %s", qPrintable(reader.errorString()));
        return {reference.path, ShareObserver::Result::Error, reader.errorString()};
    }
    const int neutralized = neutralizeReferencesInContainer(sourceDb.data());
    if (neutralized > 0) {
        qWarning("KeeShare: neutralized %d field reference(s) in %s", neutralized, qPrintable(reference.path));
    }
    sourceDb->setEmitModified(true);

    qDebug("Synchronize %s %s with %s",
           qPrintable(reference.path),
           qPrintable(targetGroup->name()),
           qPrintable(sourceDb->rootGroup()->name()));

    Merger merger(sourceDb->rootGroup(), targetGroup);
    merger.setForcedMergeMode(Group::Synchronize);
    merger.setSkipDatabaseCustomData(true);
    auto changelist = merger.merge();
    if (!changelist.isEmpty()) {
        return {reference.path, ShareObserver::Result::Success, ShareImport::tr("Successful import")};
    }

    return {};
}
