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

#ifndef KEEPASSXC_TESTDATABASECACHE_H
#define KEEPASSXC_TESTDATABASECACHE_H

#include <QObject>
#include <QScopedPointer>
#include <QTemporaryDir>

class TestDatabaseCache : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();
    void cleanup();
    void testDisabledByDefault();
    void testUpdate();
    void testUpdateFailureKeepsCopy();
    void testDisableRemovesCopy();
    void testShouldUseCopy();
    void testOpenLocalCopy();

private:
    QScopedPointer<QTemporaryDir> m_dir;
    QString m_dbPath;
};

#endif // KEEPASSXC_TESTDATABASECACHE_H
