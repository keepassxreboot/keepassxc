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

#ifndef KEEPASSXC_DATABASESAVER_H
#define KEEPASSXC_DATABASESAVER_H

#include <QObject>
#include <QSharedPointer>
#include <QTimer>

class Database;

/**
 * Writes a database to disk the way the application is configured to (save method, backup before save)
 * and decides when a modified database is saved on its own.
 *
 * It has no user interface: it never asks and never shows anything. Whoever owns it decides what to do when
 * a save fails and performs the automatic saves it requests.
 */
class DatabaseSaver : public QObject
{
    Q_OBJECT

public:
    explicit DatabaseSaver(QObject* parent = nullptr);

    void setDatabase(const QSharedPointer<Database>& db);

    bool save(QString& error);
    bool write(QString& error, const QString& filePath = {});
    bool writeCopy(const QString& filePath, QString& error);

    bool safeSavesKeepFailing() const;
    void resetFailedSaves();

    void setAutoSaveBlocked(bool blocked);
    bool isAutoSaveBlocked() const;
    void triggerAutoSaveTimer();

public slots:
    void databaseModified();

signals:
    // Around every write of save() and write(); the database must not be changed in between
    void writeStarted();
    void writeFinished();
    // The database was modified and has to be saved now
    void autoSaveRequested();

private slots:
    void autoSaveDelayTimeout();

private:
    void requestAutoSave();

    QSharedPointer<Database> m_db;
    int m_failedSaves = 0;
    bool m_blockAutoSave = false;
    QTimer m_autoSaveTimer;
};

#endif // KEEPASSXC_DATABASESAVER_H
