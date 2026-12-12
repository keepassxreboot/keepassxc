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

#ifndef KEEPASSXC_REPORTSWIDGETTOTP_H
#define KEEPASSXC_REPORTSWIDGETTOTP_H

#include "config-keepassx.h"
#include "core/TwoFactorAuth.h"

#include <QModelIndex>
#include <QScopedPointer>
#include <QUrl>
#include <QWidget>

#ifdef KPXC_FEATURE_NETWORK
class QNetworkReply;
#endif

class Database;
class Entry;
class QStandardItemModel;

namespace Ui
{
    class ReportsWidgetTotp;
}

class ReportsWidgetTotp : public QWidget
{
    Q_OBJECT

public:
    // Column layout of the result table. Public so that tests can reference it.
    enum Column
    {
        Status = 0,
        Title,
        Service,
        Url,
        Documentation,
        Exception,
        ColumnCount
    };

    explicit ReportsWidgetTotp(QWidget* parent = nullptr);
    ~ReportsWidgetTotp() override;

    void loadSettings(QSharedPointer<Database> db);
    void saveSettings();
    void refreshAfterEdit();

    // Parses the given service list, scans the database and fills the result
    // table. Used by the download path and by tests to bypass networking.
    void processServiceList(const QByteArray& jsonData, const QString& sourceNotice = {});

signals:
    void entryActivated(Entry*);
    void openDocumentation(const QUrl& url);
    void analysisFinished();

public slots:
    void startAnalysis();
    void refreshServiceList();
    void makeTotpTable();
    void customMenuRequested(QPoint pos);
    void emitEntryActivated(const QModelIndex& index);
    void openDocumentationAt(const QModelIndex& index);

private:
    // cacheOnSuccess: replace the on-disk cache only if the payload yields a
    // usable service list. usedCache: discard the cached data if it turns out
    // to be unusable so that the next attempt fetches it again.
    void scanServiceList(const QByteArray& jsonData, const QString& sourceNotice, bool cacheOnSuccess, bool usedCache);
    // Resolves the entry UUIDs of a detached matching result against the
    // current database; entries deleted in the meantime are dropped.
    QList<TwoFactorAuth::Match> resolveMatches(const QList<TwoFactorAuth::Match>& matches) const;
    void beginAnalysis(bool forceNetwork);
    void showError(const QString& error);
    void setBusy(bool busy);

#ifdef KPXC_FEATURE_NETWORK
    void fetchServiceList();
    void handleFetchFinished();
    void handleFetchReadyRead();
    void clearReply();
#endif

    QScopedPointer<Ui::ReportsWidgetTotp> m_ui;
    QScopedPointer<QStandardItemModel> m_model;

    QSharedPointer<Database> m_db;
    QList<TwoFactorAuth::Service> m_services;
    QList<TwoFactorAuth::Match> m_matches;
    QList<TwoFactorAuth::Match> m_rowToMatch;
    QString m_error;
    QString m_sourceNotice;

    // Bumped whenever a new analysis starts or the widget switches database.
    // Completion callbacks of outdated analyses compare their captured
    // generation and discard their result (stale entries, old database).
    quint64 m_generation = 0;

#ifdef KPXC_FEATURE_NETWORK
    QNetworkReply* m_reply = nullptr;
    QByteArray m_bytesReceived;
    bool m_tooLarge = false;
#endif
};

#endif // KEEPASSXC_REPORTSWIDGETTOTP_H
