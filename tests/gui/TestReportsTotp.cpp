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

#include "TestReportsTotp.h"

#include "core/Database.h"
#include "core/Entry.h"
#include "core/Group.h"
#include "core/Totp.h"
#include "crypto/Crypto.h"
#include "gui/reports/ReportsWidgetTotp.h"

#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QIcon>
#include <QLabel>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTableView>
#include <QTest>
#include <QUrl>

QTEST_MAIN(TestReportsTotp)

namespace
{
    const char* TestServiceListJson = R"JSON(
{
    "ExampleSite": {
        "tfa": ["totp"],
        "documentation": "https://example.com/docs",
        "domains": ["example.com"],
        "exceptions": { "text": "Some note" }
    }
}
)JSON";

    void processAndWait(ReportsWidgetTotp& widget, const QByteArray& jsonData)
    {
        QSignalSpy spy(&widget, &ReportsWidgetTotp::analysisFinished);
        widget.processServiceList(jsonData);
        if (spy.isEmpty()) {
            QVERIFY(spy.wait(10000));
        }
        QCOMPARE(spy.count(), 1);
    }

    void showWidget(QWidget& widget)
    {
        widget.resize(1000, 600);
        widget.show();
        QVERIFY(QTest::qWaitForWindowExposed(&widget));
        QCoreApplication::processEvents();
    }

    QModelIndex cellIndex(const QTableView* table, int row, ReportsWidgetTotp::Column column)
    {
        return table->model()->index(row, column);
    }

#ifdef KPXC_FEATURE_NETWORK
    QString serviceListCacheFilePath()
    {
        return QStandardPaths::writableLocation(QStandardPaths::CacheLocation) + QStringLiteral("/twofactor_auth.json");
    }

    void writeCacheFile(const QByteArray& data)
    {
        const auto path = serviceListCacheFilePath();
        QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(data);
    }

    void startAnalysisAndWait(ReportsWidgetTotp& widget)
    {
        QSignalSpy spy(&widget, &ReportsWidgetTotp::analysisFinished);
        widget.startAnalysis();
        if (spy.isEmpty()) {
            QVERIFY(spy.wait(10000));
        }
        QCOMPARE(spy.count(), 1);
    }
#endif
} // namespace

void TestReportsTotp::initTestCase()
{
    QVERIFY(Crypto::init());
    QLocale::setDefault(QLocale::c());
    QStandardPaths::setTestModeEnabled(true);
}

void TestReportsTotp::init()
{
    m_db.reset(new Database());
}

Entry* TestReportsTotp::addEntry(const QString& title, const QString& url, bool withTotp)
{
    auto* entry = new Entry();
    entry->setGroup(m_db->rootGroup());
    entry->setTitle(title);
    entry->setUrl(url);
    if (withTotp) {
        entry->attributes()->set(Totp::ATTRIBUTE_OTP,
                                 QStringLiteral("otpauth://totp/Example:user?secret=JBSWY3DPEHPK3PXP&issuer=Example"));
    }
    return entry;
}

void TestReportsTotp::testTableContents()
{
    addEntry("Alpha", "https://example.com/alpha");

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    processAndWait(widget, TestServiceListJson);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);
    auto* model = table->model();
    QVERIFY(model);

    QCOMPARE(model->rowCount(), 1);

    const auto statusIndex = cellIndex(table, 0, ReportsWidgetTotp::Status);
    QCOMPARE(statusIndex.data(Qt::UserRole).toBool(), false);
    QVERIFY(!qvariant_cast<QIcon>(statusIndex.data(Qt::DecorationRole)).isNull());

    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Title).data().toString(), QString("Alpha"));
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Service).data().toString(), QString("ExampleSite"));
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Url).data().toString(), QString("https://example.com/alpha"));
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Documentation).data().toString(),
             QString("https://example.com/docs"));
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Exception).data().toString(), QString("Some note"));

    // Documentation is rendered as a blue, underlined link
    QVERIFY(qvariant_cast<QFont>(cellIndex(table, 0, ReportsWidgetTotp::Documentation).data(Qt::FontRole)).underline());
    QCOMPARE(qvariant_cast<QUrl>(cellIndex(table, 0, ReportsWidgetTotp::Documentation).data(Qt::UserRole)),
             QUrl("https://example.com/docs"));

    QCOMPARE(model->headerData(ReportsWidgetTotp::Title, Qt::Horizontal).toString(), QString("Title"));
    QCOMPARE(model->headerData(ReportsWidgetTotp::Documentation, Qt::Horizontal).toString(), QString("Documentation"));

    auto* sourceLabel = widget.findChild<QLabel*>("sourceLabel");
    QVERIFY(sourceLabel);
    QVERIFY(sourceLabel->text().startsWith("Services: 1"));
}

void TestReportsTotp::testEntryActivation()
{
    auto* entry = addEntry("Alpha", "https://example.com/alpha");

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    processAndWait(widget, TestServiceListJson);
    showWidget(widget);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);

    Entry* activated = nullptr;
    connect(&widget, &ReportsWidgetTotp::entryActivated, &widget, [&activated](Entry* e) { activated = e; });

    const auto titleIndex = cellIndex(table, 0, ReportsWidgetTotp::Title);
    table->scrollTo(titleIndex);
    const auto rect = table->visualRect(titleIndex);
    QVERIFY(rect.isValid());
    QTest::mouseDClick(table->viewport(), Qt::LeftButton, Qt::KeyboardModifiers(), rect.center());

    QCOMPARE(activated, entry);
}

void TestReportsTotp::testDocumentationClick()
{
    addEntry("Alpha", "https://example.com/alpha");

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    processAndWait(widget, TestServiceListJson);
    showWidget(widget);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);

    QSignalSpy docSpy(&widget, &ReportsWidgetTotp::openDocumentation);

    const auto docsIndex = cellIndex(table, 0, ReportsWidgetTotp::Documentation);
    table->scrollTo(docsIndex);
    const auto rect = table->visualRect(docsIndex);
    QVERIFY(rect.isValid());
    QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::KeyboardModifiers(), rect.center());

    QCOMPARE(docSpy.count(), 1);
    QCOMPARE(docSpy.takeFirst().at(0).toUrl(), QUrl("https://example.com/docs"));
}

void TestReportsTotp::testShowConfigured()
{
    addEntry("Alpha", "https://example.com/alpha");
    addEntry("Beta", "https://example.com/beta", true);

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    processAndWait(widget, TestServiceListJson);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);
    auto* checkbox = widget.findChild<QCheckBox*>("showConfiguredCheckBox");
    QVERIFY(checkbox);
    QVERIFY(!checkbox->isHidden());

    // Configured entries are hidden by default
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Title).data().toString(), QString("Alpha"));

    checkbox->setChecked(true);
    QCOMPARE(table->model()->rowCount(), 2);
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Title).data().toString(), QString("Alpha"));
    QCOMPARE(cellIndex(table, 1, ReportsWidgetTotp::Title).data().toString(), QString("Beta"));
    QCOMPARE(cellIndex(table, 1, ReportsWidgetTotp::Status).data(Qt::UserRole).toBool(), true);
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Status).data(Qt::UserRole).toBool(), false);

    checkbox->setChecked(false);
    QCOMPARE(table->model()->rowCount(), 1);
}

void TestReportsTotp::testUnparseableOtpCountsAsConfigured()
{
    addEntry("Alpha", "https://example.com/alpha");
    auto* gamma = addEntry("Gamma", "https://example.com/gamma");
    gamma->attributes()->set(Totp::ATTRIBUTE_OTP, QStringLiteral("garbage"));

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    processAndWait(widget, TestServiceListJson);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);
    auto* checkbox = widget.findChild<QCheckBox*>("showConfiguredCheckBox");
    QVERIFY(checkbox);
    QVERIFY(!checkbox->isHidden());

    // A present, non-empty otp field counts as configured even when its
    // content cannot be parsed into TOTP settings.
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Title).data().toString(), QString("Alpha"));

    checkbox->setChecked(true);
    QCOMPARE(table->model()->rowCount(), 2);
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Title).data().toString(), QString("Alpha"));
    QCOMPARE(cellIndex(table, 1, ReportsWidgetTotp::Title).data().toString(), QString("Gamma"));
    QCOMPARE(cellIndex(table, 1, ReportsWidgetTotp::Status).data(Qt::UserRole).toBool(), true);
}

void TestReportsTotp::testAllConfiguredEmptyState()
{
    addEntry("Beta", "https://example.com/beta", true);

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    processAndWait(widget, TestServiceListJson);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);
    QCOMPARE(table->model()->rowCount(), 0);
    QVERIFY(table->model()->headerData(0, Qt::Horizontal).toString().contains("already have TOTP configured"));

    // The toggle stays available so the configured entries can be revealed
    auto* checkbox = widget.findChild<QCheckBox*>("showConfiguredCheckBox");
    QVERIFY(checkbox);
    QVERIFY(!checkbox->isHidden());

    checkbox->setChecked(true);
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Title).data().toString(), QString("Beta"));
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Status).data(Qt::UserRole).toBool(), true);
}

void TestReportsTotp::testStaleAnalysisDiscarded()
{
    auto dbA = QSharedPointer<Database>::create();
    auto* alpha = new Entry();
    alpha->setGroup(dbA->rootGroup());
    alpha->setTitle("Alpha");
    alpha->setUrl("https://example.com/alpha");

    auto dbB = QSharedPointer<Database>::create();
    auto* beta = new Entry();
    beta->setGroup(dbB->rootGroup());
    beta->setTitle("Beta");
    beta->setUrl("https://example.com/beta");

    ReportsWidgetTotp widget;
    widget.loadSettings(dbA);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);

    QSignalSpy spy(&widget, &ReportsWidgetTotp::analysisFinished);
    widget.processServiceList(TestServiceListJson);

    // Switch to another database before the background scan of dbA finishes
    widget.loadSettings(dbB);
    QCOMPARE(table->model()->rowCount(), 0);

    // The stale result must be dropped: no rows, no error, no stale pointers
    if (spy.isEmpty()) {
        QVERIFY(spy.wait(10000));
    }
    QCOMPARE(table->model()->rowCount(), 0);
    auto* errorLabel = widget.findChild<QLabel*>("errorLabel");
    QVERIFY(errorLabel);
    QVERIFY(errorLabel->isHidden());

    // A fresh analysis against the new database works normally
    processAndWait(widget, TestServiceListJson);
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Title).data().toString(), QString("Beta"));
}

void TestReportsTotp::testEntryDeletedDuringScan()
{
    auto* alpha = addEntry("Alpha", "https://example.com/alpha");

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);

    QSignalSpy spy(&widget, &ReportsWidgetTotp::analysisFinished);
    widget.processServiceList(TestServiceListJson);

    // The entry data was snapshotted, so the entry can be deleted while the
    // background matching is still running
    delete alpha;

    if (spy.isEmpty()) {
        QVERIFY(spy.wait(10000));
    }
    QCOMPARE(table->model()->rowCount(), 0);

    auto* errorLabel = widget.findChild<QLabel*>("errorLabel");
    QVERIFY(errorLabel);
    QVERIFY(errorLabel->isHidden());
}

void TestReportsTotp::testInvalidData()
{
    addEntry("Alpha", "https://example.com/alpha");

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    processAndWait(widget, "this is not json");

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);
    QCOMPARE(table->model()->rowCount(), 0);

    auto* errorLabel = widget.findChild<QLabel*>("errorLabel");
    QVERIFY(errorLabel);
    QVERIFY(!errorLabel->isHidden());
    QVERIFY(!errorLabel->text().isEmpty());
}

void TestReportsTotp::testEmptyMatches()
{
    addEntry("Unrelated", "https://unrelated.example.org");

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    processAndWait(widget, TestServiceListJson);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);
    QCOMPARE(table->model()->rowCount(), 0);
    QVERIFY(table->model()->headerData(0, Qt::Horizontal).toString().contains("No entries found"));

    auto* sourceLabel = widget.findChild<QLabel*>("sourceLabel");
    QVERIFY(sourceLabel);
    QVERIFY(sourceLabel->text().startsWith("Services: 1"));

    auto* checkbox = widget.findChild<QCheckBox*>("showConfiguredCheckBox");
    QVERIFY(checkbox);
    QVERIFY(checkbox->isHidden());
}

#if defined(KPXC_FEATURE_NETWORK) || defined(KPXC_FEATURE_BROWSER)
void TestReportsTotp::testGithubPagesNotMatched()
{
    // Uses the production resolver (UrlTools::getBaseDomainFromUrl), so this
    // exercises the real public suffix data bundled with Qt.
    const char* json = R"JSON(
{
    "GitHub": {
        "tfa": ["totp"],
        "documentation": "https://docs.github.com/2fa",
        "domains": ["github.com", "github.io"]
    }
}
)JSON";

    addEntry("Account", "https://github.com/login");
    addEntry("PagesSite", "https://alice.github.io");

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    processAndWait(widget, json);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Title).data().toString(), QString("Account"));
}
#endif

#ifdef KPXC_FEATURE_NETWORK
void TestReportsTotp::testFreshCacheUse()
{
    addEntry("Alpha", "https://example.com/alpha");

    const auto cachePath = serviceListCacheFilePath();
    writeCacheFile(TestServiceListJson);

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    startAnalysisAndWait(widget);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);
    QCOMPARE(table->model()->rowCount(), 1);
    QCOMPARE(cellIndex(table, 0, ReportsWidgetTotp::Title).data().toString(), QString("Alpha"));

    auto* errorLabel = widget.findChild<QLabel*>("errorLabel");
    QVERIFY(errorLabel);
    QVERIFY(errorLabel->isHidden());

    // A fresh valid cache is used without networking and stays in place
    QVERIFY(QFile::exists(cachePath));
}

void TestReportsTotp::testInvalidCacheDiscarded()
{
    addEntry("Alpha", "https://example.com/alpha");

    writeCacheFile("this is not json");

    ReportsWidgetTotp widget;
    widget.loadSettings(m_db);
    startAnalysisAndWait(widget);

    auto* table = widget.findChild<QTableView*>("totpTableView");
    QVERIFY(table);
    QCOMPARE(table->model()->rowCount(), 0);

    auto* errorLabel = widget.findChild<QLabel*>("errorLabel");
    QVERIFY(errorLabel);
    QVERIFY(!errorLabel->isHidden());

    // Unusable cached data is discarded so the next attempt downloads again
    QVERIFY(!QFile::exists(serviceListCacheFilePath()));
}
#endif
