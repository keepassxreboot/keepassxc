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

#include "TestTwoFactorAuth.h"

#include "core/Database.h"
#include "core/Entry.h"
#include "core/EntryAttributes.h"
#include "core/Group.h"
#include "core/Metadata.h"
#include "core/Totp.h"
#include "core/TwoFactorAuth.h"
#include "crypto/Crypto.h"

#include <QHash>
#include <QTest>

QTEST_GUILESS_MAIN(TestTwoFactorAuth)

namespace
{
    const char* TestServiceListJson = R"JSON(
{
    "ExampleService": {
        "tfa": ["totp"],
        "documentation": "https://example.com/docs",
        "domains": ["example.com", "example.co.uk"],
        "exceptions": { "text": "Requires the vendor app." }
    },
    "LegacySoftwareSite": {
        "tfa": ["software"],
        "documentation": "https://legacy.example/docs",
        "domain": "legacy-example.com"
    },
    "SteamLike": {
        "tfa": ["custom-software"],
        "custom-software": ["SteamLike App"],
        "documentation": "https://steamlike.example/docs",
        "domains": ["steamlike.example"]
    },
    "NoFields": {
        "domains": ["nofields.example"]
    },
    "NotesOnly": {
        "tfa": ["totp"],
        "notes": "Recovery codes are provided.",
        "domain": "notes.example"
    },
    "Malformed": "not-an-object"
}
)JSON";

    const TwoFactorAuth::Service* findService(const QList<TwoFactorAuth::Service>& services, const QString& name)
    {
        for (const auto& service : services) {
            if (service.name == name) {
                return &service;
            }
        }
        return nullptr;
    }

    // Minimal public suffix model for tests: "github.io" behaves like a
    // public suffix (as in the private section of the real PSL), so hosts
    // below it are registrable domains themselves. "co.uk" is a multi-label
    // suffix and "com" a single-label one.
    QString stubBaseDomain(const QString& host)
    {
        static const QStringList suffixes{"co.uk", "github.io", "com"};
        for (const auto& suffix : suffixes) {
            if (host == suffix) {
                return host;
            }
            if (host.endsWith("." + suffix)) {
                const auto prefix = host.left(host.size() - suffix.size() - 1);
                return prefix.section('.', -1) + "." + suffix;
            }
        }
        return host;
    }
} // namespace

void TestTwoFactorAuth::initTestCase()
{
    QVERIFY(Crypto::init());
    QLocale::setDefault(QLocale::c());
}

void TestTwoFactorAuth::init()
{
    m_db.reset(new Database());
}

Entry* TestTwoFactorAuth::addEntry(const QString& title, const QString& url)
{
    auto* entry = new Entry();
    entry->setGroup(m_db->rootGroup());
    entry->setTitle(title);
    entry->setUrl(url);
    return entry;
}

void TestTwoFactorAuth::testParseServiceList()
{
    QString error;
    const auto services = TwoFactorAuth::parseServiceList(TestServiceListJson, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(services.size(), 5);

    const auto* example = findService(services, "ExampleService");
    QVERIFY(example);
    QVERIFY(example->supportsSoftwareToken);
    QCOMPARE(example->domains.join(','), QString("example.com,example.co.uk"));
    QCOMPARE(example->documentation, QString("https://example.com/docs"));
    QCOMPARE(example->exceptionText, QString("Requires the vendor app."));

    // Legacy "domain" field and "software" TFA method
    const auto* legacy = findService(services, "LegacySoftwareSite");
    QVERIFY(legacy);
    QVERIFY(legacy->supportsSoftwareToken);
    QCOMPARE(legacy->domains.join(','), QString("legacy-example.com"));

    const auto* steamLike = findService(services, "SteamLike");
    QVERIFY(steamLike);
    QVERIFY(!steamLike->supportsSoftwareToken);
    QVERIFY(steamLike->exceptionText.isEmpty());

    const auto* noFields = findService(services, "NoFields");
    QVERIFY(noFields);
    QVERIFY(!noFields->supportsSoftwareToken);
    QVERIFY(noFields->documentation.isEmpty());

    // "exceptions" fallback to "notes"
    const auto* notesOnly = findService(services, "NotesOnly");
    QVERIFY(notesOnly);
    QCOMPARE(notesOnly->exceptionText, QString("Recovery codes are provided."));

    QVERIFY(!findService(services, "Malformed"));
}

void TestTwoFactorAuth::testParseInvalidJson()
{
    QString error;
    auto services = TwoFactorAuth::parseServiceList("this is not json", &error);
    QVERIFY(!error.isEmpty());
    QVERIFY(services.isEmpty());

    error.clear();
    services = TwoFactorAuth::parseServiceList("[1, 2, 3]", &error);
    QVERIFY(!error.isEmpty());
    QVERIFY(services.isEmpty());

    error.clear();
    services = TwoFactorAuth::parseServiceList("{}", &error);
    QVERIFY(error.isEmpty());
    QVERIFY(services.isEmpty());

    // No error pointer must not crash
    QVERIFY(TwoFactorAuth::parseServiceList("garbage").isEmpty());
}

void TestTwoFactorAuth::testNormalizeDomain()
{
    QCOMPARE(TwoFactorAuth::normalizedServiceDomain("https://WWW.Example.COM:8443/path?q=1"), QString("example.com"));
    QCOMPARE(TwoFactorAuth::normalizedServiceDomain("example.com"), QString("example.com"));
    QCOMPARE(TwoFactorAuth::normalizedServiceDomain("http://sub.example.com"), QString("sub.example.com"));
    QCOMPARE(TwoFactorAuth::normalizedServiceDomain("www.example.com."), QString("example.com"));
    QVERIFY(TwoFactorAuth::normalizedServiceDomain(QString()).isEmpty());
    QVERIFY(TwoFactorAuth::normalizedServiceDomain("   ").isEmpty());

    QCOMPARE(TwoFactorAuth::normalizedHost("https://login.EXAMPLE.com:8443/x"), QString("login.example.com"));
    QCOMPARE(TwoFactorAuth::normalizedHost("example.com"), QString("example.com"));
    QCOMPARE(TwoFactorAuth::normalizedHost("https://example.com."), QString("example.com"));
    QVERIFY(TwoFactorAuth::normalizedHost(QString()).isEmpty());
    QVERIFY(TwoFactorAuth::normalizedHost("   ").isEmpty());
    QVERIFY(TwoFactorAuth::normalizedHost("cmd://run-example").isEmpty());
    QVERIFY(TwoFactorAuth::normalizedHost("ftp://example.com").isEmpty());
}

void TestTwoFactorAuth::testLookupKeys()
{
    // Without a resolver: exact host plus a leading "www." stripped only
    QCOMPARE(TwoFactorAuth::lookupKeys("www.example.com"), QStringList() << "www.example.com" << "example.com");
    QCOMPARE(TwoFactorAuth::lookupKeys("login.example.com"), QStringList() << "login.example.com");
    QCOMPARE(TwoFactorAuth::lookupKeys("192.168.0.1"), QStringList() << "192.168.0.1");
    QVERIFY(TwoFactorAuth::lookupKeys(QString()).isEmpty());

    // With a PSL resolver: the registrable domain is added as second key
    QCOMPARE(TwoFactorAuth::lookupKeys("login.example.co.uk", &stubBaseDomain),
             QStringList() << "login.example.co.uk" << "example.co.uk");
    QCOMPARE(TwoFactorAuth::lookupKeys("www.example.com", &stubBaseDomain),
             QStringList() << "www.example.com" << "example.com");
    // github.io is a public suffix: no parent key is generated at all
    QCOMPARE(TwoFactorAuth::lookupKeys("alice.github.io", &stubBaseDomain), QStringList() << "alice.github.io");
    QCOMPARE(TwoFactorAuth::lookupKeys("github.io", &stubBaseDomain), QStringList() << "github.io");
}

void TestTwoFactorAuth::testUrlMatching()
{
    const auto services = TwoFactorAuth::parseServiceList(TestServiceListJson);

    addEntry("Plain", "https://example.com/login");
    addEntry("Bare", "example.com");
    addEntry("Www", "http://www.EXAMPLE.com:8080/x");
    addEntry("Sub", "https://login.example.com");
    addEntry("Tld", "https://example.co.uk");
    addEntry("EvilSuffix", "https://example.com.evil.com");
    addEntry("NotExample", "https://notexample.com");

    const auto matches = TwoFactorAuth::analyze(m_db, services, &stubBaseDomain);
    QStringList matchTitles;
    for (const auto& match : matches) {
        matchTitles << match.entry->title();
    }
    matchTitles.sort();
    QCOMPARE(matchTitles, QStringList() << "Bare" << "Plain" << "Sub" << "Tld" << "Www");
}

void TestTwoFactorAuth::testPublicSuffixMatching()
{
    const char* json = R"JSON(
{
    "GitHub": {
        "tfa": ["totp"],
        "documentation": "https://docs.github.com/2fa",
        "domains": ["github.com", "github.io"]
    }
}
)JSON";
    const auto services = TwoFactorAuth::parseServiceList(json);
    QCOMPARE(services.size(), 1);

    addEntry("Account", "https://github.com/login");
    addEntry("SubAccount", "https://login.github.com");
    addEntry("PagesRoot", "https://github.io");
    addEntry("PagesSub", "https://alice.github.io");

    // PSL aware: subdomains of account services match, GitHub Pages sites
    // hosted below the github.io public suffix do not.
    auto matches = TwoFactorAuth::analyze(m_db, services, &stubBaseDomain);
    QStringList titles;
    for (const auto& match : matches) {
        titles << match.entry->title();
    }
    titles.sort();
    QCOMPARE(titles, QStringList() << "Account" << "PagesRoot" << "SubAccount");

    // Without a resolver only exact hosts match; no parent label is ever
    // tried, so the GitHub Pages false positive cannot happen either.
    matches = TwoFactorAuth::analyze(m_db, services);
    titles.clear();
    for (const auto& match : matches) {
        titles << match.entry->title();
    }
    titles.sort();
    QCOMPARE(titles, QStringList() << "Account" << "PagesRoot");
}

void TestTwoFactorAuth::testAdditionalUrlMatching()
{
    const auto services = TwoFactorAuth::parseServiceList(TestServiceListJson);

    auto* entry = addEntry("Additional", "https://notexample.com");
    entry->attributes()->set(EntryAttributes::AdditionalUrlAttribute, "https://example.com/x");

    auto* multi = addEntry("Multi", "https://example.com");
    multi->attributes()->set(EntryAttributes::AdditionalUrlAttribute, "https://www.example.co.uk/y");
    multi->attributes()->set("KP2A_URL_1", "https://sub.example.com/z");

    const auto matches = TwoFactorAuth::analyze(m_db, services, &stubBaseDomain);
    QCOMPARE(matches.size(), 2);

    auto findMatch = [&matches](const Entry* entry) -> const TwoFactorAuth::Match* {
        for (const auto& match : matches) {
            if (match.entry == entry) {
                return &match;
            }
        }
        return nullptr;
    };

    const auto* additionalMatch = findMatch(entry);
    QVERIFY(additionalMatch);
    QCOMPARE(additionalMatch->matchedUrl, QString("https://example.com/x"));

    // Multiple matching URLs for the same service are only reported once
    QVERIFY(findMatch(multi));
}

void TestTwoFactorAuth::testSoftwareTokenFiltering()
{
    const auto services = TwoFactorAuth::parseServiceList(TestServiceListJson);

    auto* totpEntry = addEntry("TotpService", "https://example.com");
    addEntry("CustomService", "https://steamlike.example");
    addEntry("NoFieldsService", "https://nofields.example");

    const auto matches = TwoFactorAuth::analyze(m_db, services, &stubBaseDomain);
    QCOMPARE(matches.size(), 1);
    QCOMPARE(matches[0].entry, totpEntry);
}

void TestTwoFactorAuth::testTotpConfiguredStates()
{
    const auto services = TwoFactorAuth::parseServiceList(TestServiceListJson);

    auto* missing = addEntry("Missing", "https://example.com/missing");

    auto* empty = addEntry("Empty", "https://example.com/empty");
    empty->attributes()->set(Totp::ATTRIBUTE_OTP, QString());

    auto* blank = addEntry("Blank", "https://example.com/blank");
    blank->attributes()->set(Totp::ATTRIBUTE_OTP, QStringLiteral("   "));

    auto* garbage = addEntry("Garbage", "https://example.com/garbage");
    garbage->attributes()->set(Totp::ATTRIBUTE_OTP, QStringLiteral("garbage"));

    auto* configured = addEntry("Configured", "https://example.com/configured");
    configured->attributes()->set(Totp::ATTRIBUTE_OTP,
                                  QStringLiteral("otpauth://totp/Example:user?secret=JBSWY3DPEHPK3PXP&issuer=Example"));

    auto* modern = addEntry("Modern", "https://example.com/modern");
    modern->attributes()->set(Totp::ATTRIBUTE_SEED, QStringLiteral("JBSWY3DPEHPK3PXP"));
    modern->attributes()->set(Totp::ATTRIBUTE_SETTINGS, QStringLiteral("30;6"));

    QVERIFY(!missing->hasTotp());
    QVERIFY(!empty->hasTotp());
    QVERIFY(!blank->hasTotp());
    // Unparseable content: Entry::hasTotp() says no, the report definition says yes
    QVERIFY(!garbage->hasTotp());
    QVERIFY(configured->hasTotp());
    QVERIFY(modern->hasTotp());

    const auto matches = TwoFactorAuth::analyze(m_db, services, &stubBaseDomain);
    QCOMPARE(matches.size(), 6);

    QHash<QString, bool> states;
    for (const auto& match : matches) {
        states.insert(match.entry->title(), match.totpConfigured);
    }
    QCOMPARE(states.value("Missing", true), false);
    QCOMPARE(states.value("Empty", true), false);
    QCOMPARE(states.value("Blank", true), false);
    QCOMPARE(states.value("Garbage", false), true);
    QCOMPARE(states.value("Configured", false), true);
    QCOMPARE(states.value("Modern", false), true);
}

void TestTwoFactorAuth::testHasConfiguredTotp()
{
    auto* missing = addEntry("Missing", "https://example.com/missing");

    auto* empty = addEntry("Empty", "https://example.com/empty");
    empty->attributes()->set(Totp::ATTRIBUTE_OTP, QString());

    auto* blank = addEntry("Blank", "https://example.com/blank");
    blank->attributes()->set(Totp::ATTRIBUTE_OTP, QStringLiteral("  \t "));

    auto* garbage = addEntry("Garbage", "https://example.com/garbage");
    garbage->attributes()->set(Totp::ATTRIBUTE_OTP, QStringLiteral("garbage"));

    auto* otpUrl = addEntry("OtpUrl", "https://example.com/otpurl");
    otpUrl->attributes()->set(Totp::ATTRIBUTE_OTP,
                              QStringLiteral("otpauth://totp/Example:user?secret=JBSWY3DPEHPK3PXP&issuer=Example"));

    auto* seed = addEntry("Seed", "https://example.com/seed");
    seed->attributes()->set(Totp::ATTRIBUTE_SEED, QStringLiteral("JBSWY3DPEHPK3PXP"));
    seed->attributes()->set(Totp::ATTRIBUTE_SETTINGS, QStringLiteral("30;6"));

    auto* keepass2 = addEntry("Keepass2", "https://example.com/keepass2");
    keepass2->attributes()->set(Totp::KP2_TOTP_SECRET, QStringLiteral("JBSWY3DPEHPK3PXP"));

    QVERIFY(!TwoFactorAuth::hasConfiguredTotp(nullptr));
    QVERIFY(!TwoFactorAuth::hasConfiguredTotp(missing));
    QVERIFY(!TwoFactorAuth::hasConfiguredTotp(empty));
    QVERIFY(!TwoFactorAuth::hasConfiguredTotp(blank));
    QVERIFY(TwoFactorAuth::hasConfiguredTotp(garbage));
    QVERIFY(TwoFactorAuth::hasConfiguredTotp(otpUrl));
    QVERIFY(TwoFactorAuth::hasConfiguredTotp(seed));
    QVERIFY(TwoFactorAuth::hasConfiguredTotp(keepass2));
}

void TestTwoFactorAuth::testEntrySnapshot()
{
    const auto services = TwoFactorAuth::parseServiceList(TestServiceListJson);

    auto* plain = addEntry("Plain", "https://login.example.com/x");
    auto* configured = addEntry("Configured", "https://example.com/configured");
    configured->attributes()->set(Totp::ATTRIBUTE_OTP, QStringLiteral("garbage"));

    auto* excluded = addEntry("Excluded", "https://example.com/b");
    excluded->setExcludeFromReports(true);

    // The snapshot carries detached plain data only, no entry pointers
    const auto entryData = TwoFactorAuth::collectEntryData(m_db);
    QCOMPARE(entryData.size(), 2);

    const auto matches = TwoFactorAuth::matchEntryData(entryData, services, &stubBaseDomain);
    QCOMPARE(matches.size(), 2);

    QHash<QUuid, TwoFactorAuth::Match> byUuid;
    for (const auto& match : matches) {
        QVERIFY(!match.entry);
        QVERIFY(!byUuid.contains(match.entryUuid));
        byUuid.insert(match.entryUuid, match);
    }
    QVERIFY(!byUuid.contains(excluded->uuid()));

    const auto plainMatch = byUuid.value(plain->uuid());
    QCOMPARE(services[plainMatch.serviceIndex].name, QString("ExampleService"));
    QCOMPARE(plainMatch.matchedUrl, QString("https://login.example.com/x"));
    QCOMPARE(plainMatch.totpConfigured, false);

    const auto configuredMatch = byUuid.value(configured->uuid());
    QCOMPARE(configuredMatch.totpConfigured, true);

    // analyze() is the synchronous convenience wrapper: it resolves the UUIDs
    // of the same matches back to the entry pointers
    const auto analyzed = TwoFactorAuth::analyze(m_db, services, &stubBaseDomain);
    QCOMPARE(analyzed.size(), 2);
    for (const auto& match : analyzed) {
        QVERIFY(match.entry == plain || match.entry == configured);
        QCOMPARE(match.entryUuid, match.entry->uuid());
    }
}

void TestTwoFactorAuth::testMatchContents()
{
    const auto services = TwoFactorAuth::parseServiceList(TestServiceListJson);

    auto* entry = addEntry("Docs Entry", "https://example.com/login");

    const auto matches = TwoFactorAuth::analyze(m_db, services, &stubBaseDomain);
    QCOMPARE(matches.size(), 1);

    const auto& match = matches[0];
    QCOMPARE(match.entry, entry);
    QCOMPARE(match.matchedUrl, QString("https://example.com/login"));
    QVERIFY(match.serviceIndex >= 0);
    QVERIFY(match.serviceIndex < services.size());

    const auto& service = services[match.serviceIndex];
    QCOMPARE(service.name, QString("ExampleService"));
    QCOMPARE(service.documentation, QString("https://example.com/docs"));
    QCOMPARE(service.exceptionText, QString("Requires the vendor app."));
}

void TestTwoFactorAuth::testExcludedAndRecycled()
{
    const auto services = TwoFactorAuth::parseServiceList(TestServiceListJson);

    auto* normal = addEntry("Normal", "https://example.com/a");

    auto* excluded = addEntry("Excluded", "https://example.com/b");
    excluded->setExcludeFromReports(true);

    auto* recycleBin = new Group();
    recycleBin->setTitle(QStringLiteral("Recycle Bin"));
    recycleBin->setParent(m_db->rootGroup());
    m_db->metadata()->setRecycleBin(recycleBin);
    auto* recycled = addEntry("Recycled", "https://example.com/c");
    recycled->setGroup(recycleBin);
    QVERIFY(recycled->isRecycled());

    const auto matches = TwoFactorAuth::analyze(m_db, services, &stubBaseDomain);
    QCOMPARE(matches.size(), 1);
    QCOMPARE(matches[0].entry, normal);
}

void TestTwoFactorAuth::testEmptyData()
{
    QString error;
    auto services = TwoFactorAuth::parseServiceList("{}", &error);
    QVERIFY(error.isEmpty());
    QVERIFY(services.isEmpty());

    addEntry("Example", "https://example.com");
    QVERIFY(TwoFactorAuth::analyze(m_db, services).isEmpty());

    // Services without domains are skipped entirely
    services = TwoFactorAuth::parseServiceList(R"({"Broken": {"tfa": ["totp"]}})", &error);
    QVERIFY(error.isEmpty());
    QVERIFY(services.isEmpty());
    QVERIFY(TwoFactorAuth::analyze(m_db, services).isEmpty());

    QVERIFY(TwoFactorAuth::analyze(m_db, {}).isEmpty());
    QVERIFY(TwoFactorAuth::analyze({}, {}).isEmpty());
}

void TestTwoFactorAuth::testRealSchemaSnippet()
{
    const char* realJson = R"JSON(
{
    "GitHub": {
        "tfa": ["totp"],
        "documentation": "https://docs.github.com/en/authentication/securing-your-account-with-two-factor-authentication-2fa",
        "recovery": "https://github.com/settings/security",
        "domains": ["github.com", "github.io"]
    },
    "Steam": {
        "tfa": ["custom-software"],
        "custom-software": ["Steam Mobile App"],
        "documentation": "https://help.steampowered.com/en/faqs/view/06B0-26E6-2CF8-CEDE",
        "notes": "Only the Steam Mobile app can be used as a software token.",
        "domains": ["steampowered.com", "steamcommunity.com"]
    }
}
)JSON";

    QString error;
    const auto services = TwoFactorAuth::parseServiceList(realJson, &error);
    QVERIFY2(error.isEmpty(), qPrintable(error));
    QCOMPARE(services.size(), 2);

    const auto* github = findService(services, "GitHub");
    QVERIFY(github);
    QVERIFY(github->supportsSoftwareToken);
    QVERIFY(github->documentation.startsWith("https://docs.github.com/"));

    const auto* steam = findService(services, "Steam");
    QVERIFY(steam);
    QVERIFY(!steam->supportsSoftwareToken);
    QCOMPARE(steam->exceptionText, QString("Only the Steam Mobile app can be used as a software token."));

    addEntry("GitHub Account", "https://github.com/login");
    addEntry("GitHub Login Subdomain", "https://login.github.com");
    addEntry("GitHub Pages Site", "https://alice.github.io");
    addEntry("Steam", "https://store.steampowered.com");

    const auto matches = TwoFactorAuth::analyze(m_db, services, &stubBaseDomain);
    QCOMPARE(matches.size(), 2);

    QStringList matchTitles;
    for (const auto& match : matches) {
        QCOMPARE(services[match.serviceIndex].name, QString("GitHub"));
        QCOMPARE(match.totpConfigured, false);
        matchTitles << match.entry->title();
    }
    matchTitles.sort();
    QCOMPARE(matchTitles, QStringList() << "GitHub Account" << "GitHub Login Subdomain");
}
