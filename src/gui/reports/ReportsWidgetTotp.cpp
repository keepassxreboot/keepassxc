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

#include "ReportsWidgetTotp.h"
#include "ui_ReportsWidgetTotp.h"

#include "core/AsyncTask.h"
#include "core/Database.h"
#include "core/Entry.h"
#include "core/Group.h"
#include "gui/Icons.h"
#include "gui/UrlTools.h"
#include "gui/styles/StateColorPalette.h"

#ifdef KPXC_FEATURE_NETWORK
#include "networking/NetworkManager.h"
#endif

#include <QAction>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHeaderView>
#include <QMenu>
#include <QSaveFile>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QUrl>

#ifdef KPXC_FEATURE_NETWORK
#include <QNetworkReply>
#include <QNetworkRequest>
#endif

#include <algorithm>

namespace
{
#ifdef KPXC_FEATURE_NETWORK
    const QString ServiceListUrl = QStringLiteral("https://twofactorauth.org/data.json");
    constexpr qint64 MaxDownloadSize = 20 * 1024 * 1024;
    constexpr qint64 CacheMaxAgeSecs = 7 * 24 * 60 * 60;

    QString serviceListCachePath()
    {
        return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/twofactor_auth.json");
    }

    // Best-effort atomic cache update; failures are ignored
    void writeServiceListCache(const QByteArray& data)
    {
        const auto cachePath = serviceListCachePath();
        QDir().mkpath(QFileInfo(cachePath).absolutePath());
        QSaveFile cacheFile(cachePath);
        if (cacheFile.open(QIODevice::WriteOnly)) {
            cacheFile.write(data);
            cacheFile.commit();
        }
    }
#endif

    struct AnalysisResult
    {
        QList<TwoFactorAuth::Service> services;
        QList<TwoFactorAuth::Match> matches;
        QString error;
    };

    // Public suffix aware registrable domain computation, shared with the
    // browser integration. Without network/browser features UrlTools does not
    // provide it; matching then falls back to exact hosts.
    TwoFactorAuth::HostKeyResolver hostKeyResolver()
    {
#if defined(KPXC_FEATURE_NETWORK) || defined(KPXC_FEATURE_BROWSER)
        return &UrlTools::getBaseDomainFromUrl;
#else
        return nullptr;
#endif
    }
} // namespace

ReportsWidgetTotp::ReportsWidgetTotp(QWidget* parent)
    : QWidget(parent)
    , m_ui(new Ui::ReportsWidgetTotp())
    , m_model(new QStandardItemModel(this))
{
    m_ui->setupUi(this);

    m_ui->totpTableView->setModel(m_model.data());
    m_ui->totpTableView->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_ui->progressBar->hide();

    connect(m_ui->analyzeButton, &QPushButton::clicked, this, &ReportsWidgetTotp::startAnalysis);
    connect(m_ui->refreshButton, &QPushButton::clicked, this, &ReportsWidgetTotp::refreshServiceList);
    connect(m_ui->showConfiguredCheckBox, &QCheckBox::toggled, this, &ReportsWidgetTotp::makeTotpTable);
    connect(m_ui->totpTableView, &QTableView::doubleClicked, this, &ReportsWidgetTotp::emitEntryActivated);
    connect(m_ui->totpTableView, &QTableView::clicked, this, &ReportsWidgetTotp::openDocumentationAt);
    connect(
        m_ui->totpTableView, &QTableView::customContextMenuRequested, this, &ReportsWidgetTotp::customMenuRequested);
}

ReportsWidgetTotp::~ReportsWidgetTotp()
{
#ifdef KPXC_FEATURE_NETWORK
    clearReply();
#endif
}

void ReportsWidgetTotp::loadSettings(QSharedPointer<Database> db)
{
    // Invalidate any analysis still running against the previous database.
    ++m_generation;

#ifdef KPXC_FEATURE_NETWORK
    clearReply();
#endif

    m_db = std::move(db);
    m_services.clear();
    m_matches.clear();
    m_rowToMatch.clear();
    m_error.clear();
    m_sourceNotice.clear();

    m_model->clear();
    m_ui->errorLabel->clear();
    m_ui->errorLabel->hide();
    m_ui->sourceLabel->clear();
    m_ui->showConfiguredCheckBox->blockSignals(true);
    m_ui->showConfiguredCheckBox->setChecked(false);
    m_ui->showConfiguredCheckBox->blockSignals(false);
    m_ui->showConfiguredCheckBox->hide();
    m_ui->progressBar->hide();
    m_ui->analyzeButton->setEnabled(true);
    m_ui->refreshButton->setEnabled(true);

#ifdef KPXC_FEATURE_NETWORK
    m_ui->stackedWidget->setCurrentWidget(m_ui->introPage);
#else
    m_ui->stackedWidget->setCurrentWidget(m_ui->noNetworkPage);
#endif
}

void ReportsWidgetTotp::saveSettings()
{
}

void ReportsWidgetTotp::startAnalysis()
{
    beginAnalysis(false);
}

void ReportsWidgetTotp::refreshServiceList()
{
#ifdef KPXC_FEATURE_NETWORK
    // Keep the existing cache; it is only replaced after the fresh download
    // has been validated, and remains available as an offline fallback.
    beginAnalysis(true);
#else
    m_ui->stackedWidget->setCurrentWidget(m_ui->noNetworkPage);
#endif
}

void ReportsWidgetTotp::beginAnalysis(bool forceNetwork)
{
#ifdef KPXC_FEATURE_NETWORK
    if (m_reply) {
        return;
    }

    m_error.clear();
    m_ui->errorLabel->clear();
    m_ui->errorLabel->hide();

    if (!forceNetwork) {
        const auto cachePath = serviceListCachePath();
        const QFileInfo cacheInfo(cachePath);
        if (cacheInfo.exists() && cacheInfo.lastModified().secsTo(QDateTime::currentDateTime()) <= CacheMaxAgeSecs) {
            QFile cacheFile(cachePath);
            if (cacheFile.open(QIODevice::ReadOnly)) {
                scanServiceList(
                    cacheFile.readAll(),
                    tr("Using cached service list from %1.").arg(cacheInfo.lastModified().toString(Qt::ISODate)),
                    false,
                    true);
                return;
            }
        }
    }

    fetchServiceList();
#else
    Q_UNUSED(forceNetwork);
    m_ui->stackedWidget->setCurrentWidget(m_ui->noNetworkPage);
#endif
}

void ReportsWidgetTotp::processServiceList(const QByteArray& jsonData, const QString& sourceNotice)
{
    scanServiceList(jsonData, sourceNotice, false, false);
}

void ReportsWidgetTotp::scanServiceList(const QByteArray& jsonData,
                                        const QString& sourceNotice,
                                        bool cacheOnSuccess,
                                        bool usedCache)
{
    Q_UNUSED(cacheOnSuccess);
    Q_UNUSED(usedCache);

    setBusy(true);
    m_error.clear();
    m_sourceNotice = sourceNotice;
    m_ui->errorLabel->clear();
    m_ui->errorLabel->hide();

    const auto resolver = hostKeyResolver();
    const auto generation = ++m_generation;
    // Detach the entry data on the GUI thread so the worker never reads the
    // database while the user may be editing it.
    const auto entryData = TwoFactorAuth::collectEntryData(m_db);
    AsyncTask::runThenCallback(
        [jsonData, cacheOnSuccess, usedCache, entryData, resolver]() {
            Q_UNUSED(cacheOnSuccess);
            Q_UNUSED(usedCache);

            AnalysisResult result;
            result.services = TwoFactorAuth::parseServiceList(jsonData, &result.error);
            const bool valid = result.error.isEmpty() && !result.services.isEmpty();
            if (valid) {
                result.matches = TwoFactorAuth::matchEntryData(entryData, result.services, resolver);
            }
#ifdef KPXC_FEATURE_NETWORK
            if (valid && cacheOnSuccess) {
                writeServiceListCache(jsonData);
            } else if (!valid && usedCache) {
                // Never keep unusable cached data around; the next attempt
                // must go back to the network instead of failing again.
                QFile::remove(serviceListCachePath());
            }
#endif
            return result;
        },
        this,
        [this, generation](const AnalysisResult& result) {
            if (generation != m_generation) {
                // A newer analysis or a different database superseded this
                // result; drop it so no stale entry pointers are rendered.
                emit analysisFinished();
                return;
            }

            setBusy(false);

            if (!result.error.isEmpty() || result.services.isEmpty()) {
                m_services.clear();
                m_matches.clear();
                const auto error = result.error.isEmpty()
                                       ? tr("The service list is empty or invalid.")
                                       : tr("The service list could not be parsed: %1").arg(result.error);
                showError(error);
                emit analysisFinished();
                return;
            }

            m_services = result.services;
            m_matches = resolveMatches(result.matches);
            makeTotpTable();
            emit analysisFinished();
        });
}

void ReportsWidgetTotp::makeTotpTable()
{
    if (!m_error.isEmpty()) {
        return;
    }

    m_model->clear();
    m_rowToMatch.clear();

    const auto showConfigured = m_ui->showConfiguredCheckBox->isChecked();
    const auto anyConfigured = std::any_of(
        m_matches.cbegin(), m_matches.cend(), [](const TwoFactorAuth::Match& match) { return match.totpConfigured; });

    m_ui->showConfiguredCheckBox->setVisible(anyConfigured);

    StateColorPalette palette;
    const auto configuredIcon = icons()->icon("dialog-ok", true, palette.color(StateColorPalette::True));
    const auto unconfiguredIcon = icons()->icon("dialog-close", true, palette.color(StateColorPalette::False));

    QList<TwoFactorAuth::Match> rows;
    for (const auto& match : m_matches) {
        if (match.totpConfigured && !showConfigured) {
            continue;
        }
        rows << match;
    }

    std::stable_sort(rows.begin(), rows.end(), [](const TwoFactorAuth::Match& lhs, const TwoFactorAuth::Match& rhs) {
        return lhs.entry->title().compare(rhs.entry->title(), Qt::CaseInsensitive) < 0;
    });

    for (const auto& match : rows) {
        const auto& service = m_services.at(match.serviceIndex);

        auto* statusItem = new QStandardItem(match.totpConfigured ? configuredIcon : unconfiguredIcon, QString());
        statusItem->setToolTip(match.totpConfigured ? tr("TOTP is already configured for this entry")
                                                    : tr("TOTP is available, but not yet configured for this entry"));
        statusItem->setData(match.totpConfigured, Qt::UserRole);
        statusItem->setEditable(false);

        auto* titleItem = new QStandardItem(Icons::entryIconPixmap(match.entry), match.entry->title());
        titleItem->setEditable(false);

        auto* serviceItem = new QStandardItem(service.name);
        serviceItem->setEditable(false);

        auto* urlItem = new QStandardItem(match.matchedUrl);
        urlItem->setToolTip(match.matchedUrl);
        urlItem->setEditable(false);

        auto* documentationItem = new QStandardItem(service.documentation);
        documentationItem->setEditable(false);
        if (!service.documentation.isEmpty()) {
            auto font = documentationItem->font();
            font.setUnderline(true);
            documentationItem->setFont(font);
            documentationItem->setForeground(m_ui->totpTableView->palette().link());
            documentationItem->setToolTip(tr("Open the documentation in your default browser"));
            documentationItem->setData(QUrl(service.documentation), Qt::UserRole);
        }

        auto* exceptionItem = new QStandardItem(service.exceptionText);
        exceptionItem->setToolTip(service.exceptionText);
        exceptionItem->setEditable(false);

        m_model->appendRow({statusItem, titleItem, serviceItem, urlItem, documentationItem, exceptionItem});
        m_rowToMatch << match;
    }

    m_ui->sourceLabel->setText(tr("Services: %1. %2").arg(m_services.size()).arg(m_sourceNotice));

    if (m_rowToMatch.isEmpty()) {
        m_model->clear();
        const auto emptyMessage = m_matches.isEmpty() ? tr("No entries found that use services with TOTP available.")
                                                      : tr("All matching entries already have TOTP configured.");
        m_model->setHorizontalHeaderLabels(QStringList() << emptyMessage);
    } else {
        m_model->setHorizontalHeaderLabels(QStringList() << QString() << tr("Title") << tr("Service") << tr("URL")
                                                         << tr("Documentation") << tr("Exception / Notes"));
        m_ui->totpTableView->resizeColumnsToContents();
        m_ui->totpTableView->resizeRowsToContents();
    }

    m_ui->stackedWidget->setCurrentWidget(m_ui->resultsPage);
}

void ReportsWidgetTotp::showError(const QString& error)
{
    m_error = error;
    m_rowToMatch.clear();
    m_model->clear();
    m_ui->errorLabel->setText(error);
    m_ui->errorLabel->show();
    m_ui->sourceLabel->clear();
    m_ui->showConfiguredCheckBox->hide();
    m_ui->stackedWidget->setCurrentWidget(m_ui->resultsPage);
}

void ReportsWidgetTotp::setBusy(bool busy)
{
    m_ui->analyzeButton->setEnabled(!busy);
    m_ui->refreshButton->setEnabled(!busy);
    m_ui->showConfiguredCheckBox->setEnabled(!busy);
    if (busy) {
        m_ui->progressBar->setRange(0, 0);
        m_ui->progressBar->show();
    } else {
        m_ui->progressBar->hide();
    }
}

void ReportsWidgetTotp::refreshAfterEdit()
{
    if (m_services.isEmpty()) {
        return;
    }

    setBusy(true);
    const auto services = m_services;
    const auto resolver = hostKeyResolver();
    const auto generation = ++m_generation;
    const auto entryData = TwoFactorAuth::collectEntryData(m_db);
    AsyncTask::runThenCallback(
        [services, entryData, resolver]() { return TwoFactorAuth::matchEntryData(entryData, services, resolver); },
        this,
        [this, generation](const QList<TwoFactorAuth::Match>& matches) {
            if (generation != m_generation) {
                emit analysisFinished();
                return;
            }

            setBusy(false);
            m_matches = resolveMatches(matches);
            makeTotpTable();
            emit analysisFinished();
        });
}

QList<TwoFactorAuth::Match> ReportsWidgetTotp::resolveMatches(const QList<TwoFactorAuth::Match>& matches) const
{
    QList<TwoFactorAuth::Match> resolved;
    if (!m_db || !m_db->rootGroup()) {
        return resolved;
    }

    for (auto match : matches) {
        auto* entry = m_db->rootGroup()->findEntryByUuid(match.entryUuid);
        if (!entry) {
            // The entry was deleted while the background matching was running
            continue;
        }
        match.entry = entry;
        resolved << match;
    }

    return resolved;
}

void ReportsWidgetTotp::emitEntryActivated(const QModelIndex& index)
{
    if (!index.isValid() || index.column() == Documentation) {
        return;
    }
    if (index.row() < 0 || index.row() >= m_rowToMatch.size()) {
        return;
    }

    auto* entry = m_rowToMatch.at(index.row()).entry;
    if (entry) {
        emit entryActivated(entry);
    }
}

void ReportsWidgetTotp::openDocumentationAt(const QModelIndex& index)
{
    if (!index.isValid() || index.column() != Documentation) {
        return;
    }

    const auto url = index.data(Qt::UserRole).toUrl();
    if (url.isValid() && !url.isEmpty()) {
        emit openDocumentation(url);
    }
}

void ReportsWidgetTotp::customMenuRequested(QPoint pos)
{
    const auto index = m_ui->totpTableView->indexAt(pos);
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rowToMatch.size()) {
        return;
    }

    const auto& match = m_rowToMatch.at(index.row());
    const auto& service = m_services.at(match.serviceIndex);

    auto* menu = new QMenu(this);

    if (!service.documentation.isEmpty()) {
        // Parent the actions to the menu so they are released together with it
        auto* openDoc = new QAction(icons()->icon("help-about"), tr("Open Documentation"), menu);
        connect(openDoc, &QAction::triggered, this, [this, documentation = service.documentation] {
            emit openDocumentation(QUrl(documentation));
        });
        menu->addAction(openDoc);
    }

    auto* editEntry = new QAction(icons()->icon("entry-edit"), tr("Edit Entry…"), menu);
    connect(editEntry, &QAction::triggered, this, [this, entry = match.entry] {
        if (entry) {
            emit entryActivated(entry);
        }
    });
    menu->addAction(editEntry);

    menu->exec(m_ui->totpTableView->viewport()->mapToGlobal(pos));
    menu->deleteLater();
}

#ifdef KPXC_FEATURE_NETWORK
void ReportsWidgetTotp::fetchServiceList()
{
    setBusy(true);
    m_bytesReceived.clear();
    m_tooLarge = false;

    QNetworkRequest request{QUrl(ServiceListUrl)};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setRawHeader("Accept", "application/json");
    request.setTransferTimeout(30000);

    m_reply = getNetMgr()->get(request);
    connect(m_reply, &QNetworkReply::finished, this, &ReportsWidgetTotp::handleFetchFinished);
    connect(m_reply, &QIODevice::readyRead, this, &ReportsWidgetTotp::handleFetchReadyRead);
}

void ReportsWidgetTotp::handleFetchReadyRead()
{
    if (!m_reply) {
        return;
    }

    m_bytesReceived += m_reply->readAll();
    if (m_bytesReceived.size() > MaxDownloadSize) {
        m_tooLarge = true;
        m_bytesReceived.clear();
        m_reply->abort();
    }
}

void ReportsWidgetTotp::handleFetchFinished()
{
    if (!m_reply) {
        return;
    }

    const auto replyError = m_reply->error();
    const auto replyErrorString = m_reply->errorString();
    const auto httpStatus = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    // Pick up any data that was not delivered through readyRead()
    auto data = m_bytesReceived + m_reply->readAll();
    if (data.size() > MaxDownloadSize) {
        m_tooLarge = true;
        data.clear();
    }

    m_reply->deleteLater();
    m_reply = nullptr;
    m_bytesReceived.clear();

    const auto downloadFailed = [this, httpStatus, replyError, replyErrorString]() {
        QString reason;
        if (m_tooLarge) {
            reason = tr("the service list is too large");
        } else if (httpStatus > 0) {
            reason = tr("HTTP error %1").arg(httpStatus);
        } else if (replyError != QNetworkReply::NoError) {
            reason = replyErrorString;
        } else {
            reason = tr("unexpected response");
        }
        m_tooLarge = false;

        const auto cachePath = serviceListCachePath();
        const QFileInfo cacheInfo(cachePath);
        QFile cacheFile(cachePath);
        if (cacheInfo.exists() && cacheFile.open(QIODevice::ReadOnly)) {
            scanServiceList(cacheFile.readAll(),
                            tr("Could not refresh the service list (%1). Using cached copy from %2.")
                                .arg(reason, cacheInfo.lastModified().toString(Qt::ISODate)),
                            false,
                            true);
            return;
        }

        setBusy(false);
        showError(tr("Unable to download the TwoFactorAuth service list: %1").arg(reason));
        emit analysisFinished();
    };

    if (m_tooLarge || replyError != QNetworkReply::NoError || httpStatus < 200 || httpStatus >= 300) {
        downloadFailed();
        return;
    }

    // The cache is only replaced once the payload has been validated
    scanServiceList(data, tr("Service list downloaded just now."), true, false);
}

void ReportsWidgetTotp::clearReply()
{
    if (m_reply) {
        m_reply->disconnect(this);
        m_reply->abort();
        m_reply->deleteLater();
        m_reply = nullptr;
    }
    m_bytesReceived.clear();
    m_tooLarge = false;
}
#endif // KPXC_FEATURE_NETWORK
