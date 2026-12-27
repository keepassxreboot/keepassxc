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

#include "TestUsernameGenerator.h"

#include "core/UsernameGenerator.h"

#include <QRegularExpression>
#include <QTest>

QTEST_GUILESS_MAIN(TestUsernameGenerator)

void TestUsernameGenerator::initTestCase()
{
    QLocale::setDefault(QLocale::c());
}

void TestUsernameGenerator::testRandomWord()
{
    UsernameGenerator gen;
    gen.setType(UsernameGenerator::Type::RandomWord);
    QVERIFY(gen.isValid());

    const QString u1 = gen.generateUsername();
    QVERIFY(!u1.isEmpty());
    QCOMPARE(u1, u1.toLower());

    gen.setCapitalize(true);
    gen.setIncludeNumber(true);
    const QString u2 = gen.generateUsername();
    QVERIFY(u2.at(0).isUpper());
    QVERIFY(QRegularExpression(QStringLiteral("\\d{4}$")).match(u2).hasMatch());
}

void TestUsernameGenerator::testPlusAddressedEmail()
{
    UsernameGenerator gen;
    gen.setType(UsernameGenerator::Type::PlusAddressedEmail);
    QVERIFY(!gen.isValid());

    gen.setEmail(QStringLiteral("alice@example.com"));
    QVERIFY(gen.isValid());

    const QString u = gen.generateUsername();
    QVERIFY(QRegularExpression(QStringLiteral("^alice\\+[a-z0-9]{8}@example\\.com$")).match(u).hasMatch());
}

void TestUsernameGenerator::testCatchAllEmail()
{
    UsernameGenerator gen;
    gen.setType(UsernameGenerator::Type::CatchAllEmail);
    QVERIFY(!gen.isValid());

    gen.setCatchAllDomain(QStringLiteral("mydomain.org"));
    QVERIFY(gen.isValid());

    const QString u = gen.generateUsername();
    QVERIFY(QRegularExpression(QStringLiteral("^[a-z0-9]{8}@mydomain\\.org$")).match(u).hasMatch());
}

void TestUsernameGenerator::testForwardedAlias()
{
    UsernameGenerator gen;
    gen.setType(UsernameGenerator::Type::ForwardedAlias);
    QVERIFY(!gen.isValid());

    gen.setAliasDomain(QStringLiteral("simplelogin.com"));
    QVERIFY(gen.isValid());

    const QString u = gen.generateUsername();
    QVERIFY(QRegularExpression(QStringLiteral("^[a-z0-9]+\\.[a-z0-9]{4}@simplelogin\\.com$")).match(u).hasMatch());

    // Reject malformed email/domain inputs (whitespace, multiple @, path)
    gen.setType(UsernameGenerator::Type::PlusAddressedEmail);
    gen.setEmail(QStringLiteral("bad@user@example.com"));
    QVERIFY(!gen.isValid());
    gen.setEmail(QStringLiteral("user name@example.com"));
    QVERIFY(!gen.isValid());

    gen.setType(UsernameGenerator::Type::CatchAllEmail);
    gen.setCatchAllDomain(QStringLiteral("user@example.com"));
    QVERIFY(!gen.isValid());
    gen.setCatchAllDomain(QStringLiteral("example.com/evil"));
    QVERIFY(!gen.isValid());
}
