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

#include "SecureSend.h"

#include "core/Entry.h"
#include "core/EntryAttributes.h"
#include "crypto/Random.h"
#include "crypto/SymmetricCipher.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>

QString SecureSend::formatEntryForSend(const Entry* entry, bool includePassword)
{
    if (!entry) {
        return {};
    }
    QStringList lines;
    if (!entry->title().isEmpty()) {
        lines << QObject::tr("Title: %1").arg(entry->title());
    }
    if (!entry->username().isEmpty()) {
        lines << QObject::tr("Username: %1").arg(entry->username());
    }
    if (includePassword && !entry->password().isEmpty()) {
        const bool isPin =
            entry->attributes()->value(EntryAttributes::SecretTypeAttribute) == EntryAttributes::SecretTypePin;
        lines << QObject::tr("%1: %2").arg(isPin ? QObject::tr("PIN") : QObject::tr("Password"), entry->password());
    }
    if (!entry->url().isEmpty()) {
        lines << QObject::tr("URL: %1").arg(entry->url());
    }
    if (!entry->notes().isEmpty()) {
        lines << QObject::tr("Notes:\n%1").arg(entry->notes());
    }
    for (const QString& key : entry->attributes()->customKeys()) {
        if (key == EntryAttributes::EntryTypeAttribute || key == EntryAttributes::SecretTypeAttribute
            || key.compare(QLatin1String("otp"), Qt::CaseInsensitive) == 0
            || key.startsWith(QLatin1String("KPEX_PASSKEY_"))) {
            continue;
        }
        const QString val = entry->attributes()->value(key);
        if (!val.isEmpty()) {
            lines << QStringLiteral("%1: %2").arg(key, val);
        }
    }
    return lines.join(QStringLiteral("\n"));
}

SecureSend::SendResult SecureSend::createEncryptedSend(const QString& title,
                                                       const QString& plaintext,
                                                       const QDateTime& expiryUtc)
{
    SendResult result;
    QJsonObject payload;
    payload.insert(QStringLiteral("title"), title);
    payload.insert(QStringLiteral("text"), plaintext);
    if (expiryUtc.isValid()) {
        payload.insert(QStringLiteral("expiry"), expiryUtc.toUTC().toString(Qt::ISODate));
    }

    QByteArray data = QJsonDocument(payload).toJson(QJsonDocument::Compact);
    const QByteArray key = randomGen()->randomArray(32);
    const QByteArray iv = randomGen()->randomArray(12);

    SymmetricCipher cipher;
    if (!cipher.init(SymmetricCipher::Aes256_GCM, SymmetricCipher::Encrypt, key, iv) || !cipher.finish(data)) {
        result.error = cipher.errorString();
        return result;
    }

    const auto b64url = QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals;
    result.keyBase64Url = QString::fromLatin1(key.toBase64(b64url));
    result.ivBase64Url = QString::fromLatin1(iv.toBase64(b64url));
    result.ciphertextBase64Url = QString::fromLatin1(data.toBase64(b64url));

    // Self-contained zero-knowledge decryptor HTML; key stays strictly in URL fragment (#...)
    const QString html = QStringLiteral(
                             "<!doctype html><html><head><meta charset='utf-8'>"
                             "<meta http-equiv='Content-Security-Policy' "
                             "content=\"default-src 'none'; script-src 'unsafe-inline'; style-src 'unsafe-inline'; "
                             "connect-src 'none'; form-action 'none'; base-uri 'none'\">"
                             "<title>KeePassXC Secure Send</title>"
                             "<style>body{font-family:system-ui,sans-serif;max-width:640px;margin:40px auto;padding:16px;"
                             "background:#111827;color:#f3f4f6}pre{background:#1f2937;padding:12px;border-radius:8px;"
                             "white-space:pre-wrap;word-break:break-word}</style></head><body>"
                             "<h2>KeePassXC Secure Send</h2><div id='status'>Decrypting...</div><pre id='out' hidden></pre>"
                             "<script>(async()=>{"
                             "const b64u=s=>{s=s.replace(/-/g,'+').replace(/_/g,'/');"
                             "while(s.length%4)s+='=';return Uint8Array.from(atob(s),c=>c.charCodeAt(0));};"
                             "try{const k=location.hash.match(/key=([^&]+)/);"
                             "if(!k)throw new Error('Missing decryption key in URL fragment');"
                             "const ck=await crypto.subtle.importKey('raw',b64u(k[1]),'AES-GCM',false,['decrypt']);"
                             "const pt=await crypto.subtle.decrypt({name:'AES-GCM',iv:b64u('%1')},ck,b64u('%2'));"
                             "const obj=JSON.parse(new TextDecoder().decode(pt));"
                             "if(obj.expiry&&Date.now()>Date.parse(obj.expiry))throw new Error('This Send has expired.');"
                             "document.getElementById('status').textContent=obj.title||'Shared Secret';"
                             "const o=document.getElementById('out');o.textContent=obj.text;o.hidden=false;"
                             "}catch(e){document.getElementById('status').textContent='Error: '+e.message;}"
                             "})();</script></body></html>")
                             .arg(result.ivBase64Url, result.ciphertextBase64Url);

    result.htmlDocument = html;
    result.shareUrl = QStringLiteral("data:text/html;charset=utf-8,%1#key=%2")
                          .arg(QString::fromLatin1(QUrl::toPercentEncoding(html)), result.keyBase64Url);
    result.ok = true;
    return result;
}

bool SecureSend::decryptSendPayload(const QString& ciphertextBase64Url,
                                    const QString& ivBase64Url,
                                    const QString& keyBase64Url,
                                    QString& outTitle,
                                    QString& outPlaintext,
                                    QDateTime& outExpiryUtc,
                                    QString* error)
{
    const QByteArray key = QByteArray::fromBase64(keyBase64Url.toLatin1(), QByteArray::Base64UrlEncoding);
    const QByteArray iv = QByteArray::fromBase64(ivBase64Url.toLatin1(), QByteArray::Base64UrlEncoding);
    if (key.size() != 32 || iv.size() != 12) {
        if (error) {
            *error = QObject::tr("Invalid encryption key or IV length.");
        }
        return false;
    }
    QByteArray data = QByteArray::fromBase64(ciphertextBase64Url.toLatin1(), QByteArray::Base64UrlEncoding);

    SymmetricCipher cipher;
    if (!cipher.init(SymmetricCipher::Aes256_GCM, SymmetricCipher::Decrypt, key, iv) || !cipher.finish(data)) {
        if (error) {
            *error = cipher.errorString();
        }
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        if (error) {
            *error = parseError.errorString();
        }
        return false;
    }

    const QJsonObject obj = doc.object();
    outTitle = obj.value(QStringLiteral("title")).toString();
    outPlaintext = obj.value(QStringLiteral("text")).toString();
    const QString expStr = obj.value(QStringLiteral("expiry")).toString();
    outExpiryUtc = expStr.isEmpty() ? QDateTime() : QDateTime::fromString(expStr, Qt::ISODate);
    if (outExpiryUtc.isValid() && QDateTime::currentDateTimeUtc() > outExpiryUtc) {
        if (error) {
            *error = QObject::tr("This Send has expired.");
        }
        return false;
    }
    return true;
}
