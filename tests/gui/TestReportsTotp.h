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

#ifndef KEEPASSXC_TESTREPORTSTOTP_H
#define KEEPASSXC_TESTREPORTSTOTP_H

#include "config-keepassx.h"

#include <QObject>
#include <QSharedPointer>

class Database;
class Entry;

class TestReportsTotp : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void testTableContents();
    void testEntryActivation();
    void testDocumentationClick();
    void testShowConfigured();
    void testUnparseableOtpCountsAsConfigured();
    void testAllConfiguredEmptyState();
    void testStaleAnalysisDiscarded();
    void testEntryDeletedDuringScan();
    void testInvalidData();
    void testEmptyMatches();
#if defined(KPXC_FEATURE_NETWORK) || defined(KPXC_FEATURE_BROWSER)
    void testGithubPagesNotMatched();
#endif
#ifdef KPXC_FEATURE_NETWORK
    void testFreshCacheUse();
    void testInvalidCacheDiscarded();
#endif

private:
    Entry* addEntry(const QString& title, const QString& url, bool withTotp = false);

    QSharedPointer<Database> m_db;
};

#endif // KEEPASSXC_TESTREPORTSTOTP_H
