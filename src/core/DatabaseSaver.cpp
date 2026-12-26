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

#include "DatabaseSaver.h"

#include <QDir>
#include <QFileInfo>

#include "core/Config.h"
#include "core/Database.h"
#include "core/Metadata.h"
#include "core/Tools.h"

DatabaseSaver::DatabaseSaver(QObject* parent)
    : QObject(parent)
{
    m_autoSaveTimer.setSingleShot(true);
    connect(&m_autoSaveTimer, &QTimer::timeout, this, &DatabaseSaver::autoSaveDelayTimeout);
}

void DatabaseSaver::setDatabase(const QSharedPointer<Database>& db)
{
    m_db = db;
}

/**
 * Save the database to its file.
 *
 * Failed attempts are counted until one succeeds, see safeSavesKeepFailing(). Automatic saves are blocked
 * while saving to prevent recursions and infinite save loops; after a failure the next one stays blocked.
 *
 * @return true on success
 */
bool DatabaseSaver::save(QString& error)
{
    m_blockAutoSave = true;
    ++m_failedSaves;

    if (!write(error)) {
        return false;
    }

    m_failedSaves = 0;
    m_blockAutoSave = false;
    // Stop the autosave delay to avoid triggering another save
    m_autoSaveTimer.stop();
    return true;
}

/**
 * Write the database with the configured save method, making a backup of the previous file if configured.
 *
 * @param filePath file to write and to make the database's own, or empty to write the database's file
 * @return true on success
 */
bool DatabaseSaver::write(QString& error, const QString& filePath)
{
    emit writeStarted();

    Database::SaveAction saveAction = Database::Atomic;
    if (!config()->get(Config::UseAtomicSaves).toBool()) {
        if (config()->get(Config::UseDirectWriteSaves).toBool()) {
            saveAction = Database::DirectWrite;
        } else {
            saveAction = Database::TempFile;
        }
    }

    QString backupFilePath;
    if (config()->get(Config::BackupBeforeSave).toBool()) {
        backupFilePath = config()->get(Config::BackupFilePathPattern).toString();
        // Fall back to default
        if (backupFilePath.isEmpty()) {
            backupFilePath = config()->getDefault(Config::BackupFilePathPattern).toString();
        }

        QFileInfo dbFileInfo(m_db->filePath());
        backupFilePath = Tools::substituteBackupFilePath(backupFilePath, dbFileInfo.canonicalFilePath());
        if (!backupFilePath.isNull()) {
            // Note that we cannot guarantee that backupFilePath is actually a valid filename. QT currently provides
            // no function for this. Moreover, we don't check if backupFilePath is a file and not a directory.
            // If this isn't the case, just let the backup fail.
            if (QDir::isRelativePath(backupFilePath)) {
                backupFilePath = QDir::cleanPath(dbFileInfo.absolutePath() + QDir::separator() + backupFilePath);
            }
        }
    }

    bool ok;
    if (filePath.isEmpty()) {
        ok = m_db->save(saveAction, backupFilePath, &error);
    } else {
        ok = m_db->saveAs(filePath, saveAction, backupFilePath, &error);
    }

    emit writeFinished();
    return ok;
}

/**
 * Write a copy of the database to another file. The database keeps its file and its modified state.
 *
 * @return true on success
 */
bool DatabaseSaver::writeCopy(const QString& filePath, QString& error)
{
    const QString oldFilePath = m_db->filePath();
    // Record modified state so we can restore after save
    bool modified = m_db->isModified();

    bool ok = m_db->saveAs(filePath, Database::DirectWrite, {}, &error);

    // Restore database to original state
    m_db->setFilePath(oldFilePath);
    if (modified) {
        // Source database is marked as clean when copy is saved, even if source has unsaved changes
        m_db->markAsModified();
    }

    return ok;
}

/**
 * Saving failed three times in a row with safe saves enabled. This is likely caused by file sync services
 * holding a lock on the save file.
 */
bool DatabaseSaver::safeSavesKeepFailing() const
{
    return m_failedSaves > 2 && config()->get(Config::UseAtomicSaves).toBool();
}

void DatabaseSaver::resetFailedSaves()
{
    m_failedSaves = 0;
}

void DatabaseSaver::setAutoSaveBlocked(bool blocked)
{
    m_blockAutoSave = blocked;
}

bool DatabaseSaver::isAutoSaveBlocked() const
{
    return m_blockAutoSave;
}

/**
 * The database was modified: request a save, or (re)start the autosave delay of the database.
 */
void DatabaseSaver::databaseModified()
{
    int autosaveDelayMs = m_db->metadata()->autosaveDelayMin() * 60 * 1000; // min to msec for QTimer
    bool autosaveAfterEveryChangeConfig = config()->get(Config::AutoSaveAfterEveryChange).toBool();
    if (autosaveDelayMs > 0 && autosaveAfterEveryChangeConfig) {
        // reset delay when modified
        m_autoSaveTimer.start(autosaveDelayMs);
        return;
    }
    if (autosaveAfterEveryChangeConfig) {
        requestAutoSave();
    } else {
        m_blockAutoSave = false;
    }
}

void DatabaseSaver::autoSaveDelayTimeout()
{
    const bool isAutosaveDelayEnabled = m_db->metadata()->autosaveDelayMin() > 0;
    const bool autosaveAfterEveryChangeConfig = config()->get(Config::AutoSaveAfterEveryChange).toBool();
    if (!(isAutosaveDelayEnabled && autosaveAfterEveryChangeConfig)) {
        // User might disable the delay/autosave while the timer is running
        return;
    }
    requestAutoSave();
}

/**
 * End the autosave delay now.
 */
void DatabaseSaver::triggerAutoSaveTimer()
{
    m_autoSaveTimer.stop();
    autoSaveDelayTimeout();
}

void DatabaseSaver::requestAutoSave()
{
    if (!m_blockAutoSave) {
        emit autoSaveRequested();
    } else {
        // Only block once, then reset
        m_blockAutoSave = false;
    }
}
