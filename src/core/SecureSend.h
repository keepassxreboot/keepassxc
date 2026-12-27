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

#ifndef KEEPASSXC_SECURESEND_H
#define KEEPASSXC_SECURESEND_H

#include <QDateTime>
#include <QString>

class Entry;

class SecureSend
{
public:
    struct SendResult
    {
        bool ok = false;
        QString shareUrl;
        QString htmlDocument;
        QString keyBase64Url;
        QString ivBase64Url;
        QString ciphertextBase64Url;
        QString error;
    };

    static SendResult createEncryptedSend(const QString& title,
                                          const QString& plaintext,
                                          const QDateTime& expiryUtc = {});

    static QString formatEntryForSend(const Entry* entry, bool includePassword = true);

    static bool decryptSendPayload(const QString& ciphertextBase64Url,
                                   const QString& ivBase64Url,
                                   const QString& keyBase64Url,
                                   QString& outTitle,
                                   QString& outPlaintext,
                                   QDateTime& outExpiryUtc,
                                   QString* error = nullptr);
};

#endif // KEEPASSXC_SECURESEND_H
