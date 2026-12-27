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

#include "TestSecureSend.h"

#include "core/Entry.h"
#include "core/EntryAttributes.h"
#include "core/SecureSend.h"
#include "crypto/Crypto.h"

#include <QTest>

QTEST_GUILESS_MAIN(TestSecureSend)

void TestSecureSend::initTestCase()
{
    QVERIFY(Crypto::init());
    QLocale::setDefault(QLocale::c());
}

void TestSecureSend::testEncryptAndDecrypt()
{
    const QDateTime expiry = QDateTime::currentDateTimeUtc().addDays(7);
    const auto res = SecureSend::createEncryptedSend(
        QStringLiteral("API Key"), QStringLiteral("secret-value-12345"), expiry);
    QVERIFY2(res.ok, qPrintable(res.error));
    QVERIFY(res.shareUrl.startsWith(QStringLiteral("data:text/html")));
    QVERIFY(res.shareUrl.contains(QStringLiteral("#key=")));
    QVERIFY(res.htmlDocument.contains(QStringLiteral("Content-Security-Policy")));
    QVERIFY(res.htmlDocument.contains(QStringLiteral("connect-src 'none'")));
    QVERIFY(!res.shareUrl.contains(QStringLiteral("secret-value-12345")));

    QString outTitle;
    QString outText;
    QDateTime outExpiry;
    QString err;
    QVERIFY2(SecureSend::decryptSendPayload(
                 res.ciphertextBase64Url, res.ivBase64Url, res.keyBase64Url, outTitle, outText, outExpiry, &err),
             qPrintable(err));
    QCOMPARE(outTitle, QStringLiteral("API Key"));
    QCOMPARE(outText, QStringLiteral("secret-value-12345"));
    QVERIFY(outExpiry.isValid());
}

void TestSecureSend::testTamperAndWrongKeyFail()
{
    const auto res = SecureSend::createEncryptedSend(QStringLiteral("Secret"), QStringLiteral("top-secret"));
    QVERIFY(res.ok);

    QString title;
    QString text;
    QDateTime expiry;
    QString wrongKey = res.keyBase64Url;
    wrongKey[0] = (wrongKey[0] == 'A') ? 'B' : 'A';

    QVERIFY(!SecureSend::decryptSendPayload(
        res.ciphertextBase64Url, res.ivBase64Url, wrongKey, title, text, expiry));
}

void TestSecureSend::testExpiredAndMalformedKeyFail()
{
    const QDateTime past = QDateTime::currentDateTimeUtc().addSecs(-60);
    const auto expired = SecureSend::createEncryptedSend(QStringLiteral("Expired"), QStringLiteral("old"), past);
    QVERIFY(expired.ok);

    QString outTitle;
    QString outText;
    QDateTime outExpiry;
    QString err;
    QVERIFY(!SecureSend::decryptSendPayload(expired.ciphertextBase64Url,
                                            expired.ivBase64Url,
                                            expired.keyBase64Url,
                                            outTitle,
                                            outText,
                                            outExpiry,
                                            &err));
    QVERIFY(err.contains(QStringLiteral("expired"), Qt::CaseInsensitive));

    QVERIFY(!SecureSend::decryptSendPayload(
        expired.ciphertextBase64Url, QStringLiteral("short"), expired.keyBase64Url, outTitle, outText, outExpiry));
}

void TestSecureSend::testFormatEntryRedactsSensitiveAuthAttributes()
{
    Entry entry;
    entry.setTitle(QStringLiteral("Example"));
    entry.setUsername(QStringLiteral("alice"));
    entry.setPassword(QStringLiteral("Pass123"));
    entry.attributes()->set(QStringLiteral("otp"), QStringLiteral("otpauth://totp/Example?secret=SECRETKEY"), true);
    entry.attributes()->set(EntryAttributes::KPEX_PASSKEY_PRIVATE_KEY_PEM, QStringLiteral("PRIVATE-KEY-DATA"), true);
    entry.attributes()->set(QStringLiteral("Department"), QStringLiteral("Engineering"));

    const QString formatted = SecureSend::formatEntryForSend(&entry, true);
    QVERIFY(formatted.contains(QStringLiteral("Username: alice")));
    QVERIFY(formatted.contains(QStringLiteral("Department: Engineering")));
    QVERIFY(!formatted.contains(QStringLiteral("SECRETKEY")));
    QVERIFY(!formatted.contains(QStringLiteral("PRIVATE-KEY-DATA")));
}
