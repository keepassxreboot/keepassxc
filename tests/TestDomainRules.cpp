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

#include "TestDomainRules.h"

#include "core/DomainRules.h"

#include <QTest>

QTEST_GUILESS_MAIN(TestDomainRules)

void TestDomainRules::testGlobalEquivalentDomains()
{
    QVERIFY(DomainRules::areEquivalent(QStringLiteral("https://www.google.com/signin"),
                                       QStringLiteral("https://youtube.com")));
    QVERIFY(DomainRules::areEquivalent(QStringLiteral("accounts.google.com"), QStringLiteral("gmail.com")));
    QVERIFY(DomainRules::areEquivalent(QStringLiteral("https://twitter.com"), QStringLiteral("https://x.com")));
    QVERIFY(DomainRules::areEquivalent(QStringLiteral("https://login.live.com"), QStringLiteral("https://azure.com")));
    QVERIFY(!DomainRules::areEquivalent(QStringLiteral("https://google.com"), QStringLiteral("https://github.com")));
}

void TestDomainRules::testCustomDomainRules()
{
    const auto custom =
        DomainRules::parseCustomRules({QStringLiteral("corp.example.com, sso.example.net, portal.local")});
    QCOMPARE(custom.size(), 1);
    QVERIFY(DomainRules::areEquivalent(QStringLiteral("https://corp.example.com"),
                                       QStringLiteral("https://sso.example.net"),
                                       custom));
    QVERIFY(DomainRules::areEquivalent(QStringLiteral("portal.local"), QStringLiteral("corp.example.com"), custom));
    QVERIFY(!DomainRules::areEquivalent(QStringLiteral("portal.local"), QStringLiteral("other.com"), custom));
}

void TestDomainRules::testMultiTenantAndInvalidRulesRejected()
{
    // Multi-tenant tenant subdomains must never share credentials globally
    QVERIFY(!DomainRules::areEquivalent(QStringLiteral("victim.atlassian.net"),
                                        QStringLiteral("attacker.atlassian.net")));
    QVERIFY(!DomainRules::areEquivalent(QStringLiteral("victim.statuspage.io"),
                                        QStringLiteral("attacker.statuspage.io")));
    QVERIFY(!DomainRules::areEquivalent(QStringLiteral("victim.windowsazure.com"),
                                        QStringLiteral("attacker.windowsazure.com")));

    // Single-label TLDs, public suffixes, wildcards, and IPs must be rejected in custom rules
    const auto invalid = DomainRules::parseCustomRules({
        QStringLiteral("com, net"),
        QStringLiteral("co.uk, github.io"),
        QStringLiteral("*.example.com, evil.example.org"),
        QStringLiteral("127.0.0.1, localhost"),
    });
    QVERIFY(invalid.isEmpty());
}
