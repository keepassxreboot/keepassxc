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

#include "DatabaseCache.h"

#include "core/Config.h"
#include "core/Database.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSaveFile>
#include <QStandardPaths>

namespace
{
    // The canonical path cannot be used as it is not resolvable while the file is unavailable
    QString normalizedPath(const QString& databasePath)
    {
        if (databasePath.isEmpty()) {
            return {};
        }
        return QDir::cleanPath(QFileInfo(QDir::fromNativeSeparators(databasePath)).absoluteFilePath());
    }

    QString copyDirectory()
    {
        const auto base = Config::isPortable() ? Config::portableConfigDir()
                                               : QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        return base + QStringLiteral("/local_copies");
    }

    bool isReadable(const QString& databasePath)
    {
        // Read a byte since opening a file on a stale mount can succeed
        QFile file(databasePath);
        if (!file.open(QIODevice::ReadOnly)) {
            return false;
        }
        file.read(1);
        return file.error() == QFileDevice::NoError;
    }

    bool fail(QString* error, const QString& message)
    {
        if (error) {
            *error = message;
        }
        return false;
    }
} // namespace

bool DatabaseCache::isEnabled(const QString& databasePath)
{
    const auto path = normalizedPath(databasePath);
    return !path.isEmpty() && config()->get(Config::LocalCopyDatabases).toStringList().contains(path);
}

/**
 * Enable or disable the local copy of a database. Disabling deletes an existing copy.
 *
 * @return false if an existing copy could not be deleted
 */
bool DatabaseCache::setEnabled(const QString& databasePath, bool enabled)
{
    const auto path = normalizedPath(databasePath);
    if (path.isEmpty() || isEnabled(path) == enabled) {
        return true;
    }

    auto databases = config()->get(Config::LocalCopyDatabases).toStringList();
    if (enabled) {
        databases.append(path);
    } else {
        // Keep the setting if deletion fails so that the user can try again
        const auto copy = copyPath(path);
        if (QFile::exists(copy) && !QFile::remove(copy)) {
            return false;
        }
        databases.removeAll(path);
    }
    config()->set(Config::LocalCopyDatabases, databases);
    return true;
}

QString DatabaseCache::copyPath(const QString& databasePath)
{
    const auto hash = QCryptographicHash::hash(normalizedPath(databasePath).toUtf8(), QCryptographicHash::Sha256);
    return QStringLiteral("%1/%2.kdbx").arg(copyDirectory(), QString::fromLatin1(hash.toHex()));
}

QDateTime DatabaseCache::lastUpdated(const QString& databasePath)
{
    return QFileInfo(copyPath(databasePath)).lastModified();
}

bool DatabaseCache::hasCopy(const QString& databasePath)
{
    return isEnabled(databasePath) && QFileInfo(copyPath(databasePath)).isFile();
}

/**
 * @return true if the database file cannot be read, but a local copy of it exists
 */
bool DatabaseCache::shouldUseCopy(const QString& databasePath)
{
    return hasCopy(databasePath) && !isReadable(databasePath);
}

/**
 * Replace the local copy with the current file of an opened database. The previous
 * copy is retained if the file cannot be read completely or if it does not match
 * the version of the database that was last opened or saved.
 */
bool DatabaseCache::update(const Database& database, QString* error)
{
    QFile source(database.filePath());
    if (!source.open(QIODevice::ReadOnly)) {
        return fail(error, source.errorString());
    }
    const auto data = source.readAll();
    if (source.error() != QFileDevice::NoError) {
        return fail(error, source.errorString());
    }

    const auto blockHash =
        QCryptographicHash::hash(data.left(Database::kFileBlockToHashSizeBytes), QCryptographicHash::Md5);
    if (data.isEmpty() || data.size() != source.size()
        || (!database.fileBlockHash().isEmpty() && blockHash != database.fileBlockHash())) {
        return fail(error, QObject::tr("The database file changed while it was being copied."));
    }

    const auto copy = copyPath(database.filePath());
    const auto directory = QFileInfo(copy).absolutePath();
    if (!QDir().mkpath(directory)) {
        return fail(error, QObject::tr("Unable to create directory %1.").arg(directory));
    }
    QFile::setPermissions(directory, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);

    QSaveFile target(copy);
    if (!target.open(QIODevice::WriteOnly)) {
        return fail(error, target.errorString());
    }
    target.setPermissions(QFile::ReadOwner | QFile::WriteOwner);
    if (target.write(data) != data.size() || !target.commit()) {
        return fail(error, target.errorString());
    }
    return true;
}
