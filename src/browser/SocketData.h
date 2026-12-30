/*
 *  Copyright (C) 2026 KeePassXC Team <team@keepassxc.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef KEEPASSXC_SOCKETDATA_H
#define KEEPASSXC_SOCKETDATA_H

#include "BrowserShared.h"

#include <QByteArray>
#include <QJsonObject>
#include <QList>

class SocketData
{
public:
    explicit SocketData() = default;
    ~SocketData() = default;

    QList<QJsonObject> parseSocketData(const QByteArray& socketData,
                                       const int socketDesc,
                                       const qsizetype maxLength = BrowserShared::SOCKET_BUFFER_SIZE);
    QJsonObject parseMessage(const QByteArray& socketData,
                             const int socketDesc,
                             const qsizetype maxLength = BrowserShared::SOCKET_BUFFER_SIZE);
    QJsonObject parseFragmentedMessage(const QByteArray& message,
                                       const int socketDesc,
                                       const qsizetype maxLength = BrowserShared::SOCKET_BUFFER_SIZE);

private:
    QMap<int, QByteArray> m_messageBuffer;
};

#endif // KEEPASSXC_SOCKETDATA_H
