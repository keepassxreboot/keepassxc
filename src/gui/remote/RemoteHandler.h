/*
 *  Copyright (C) 2023 KeePassXC Team <team@keepassxc.org>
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

#ifndef KEEPASSXC_REMOTEHANDLER_H
#define KEEPASSXC_REMOTEHANDLER_H

#include <QObject>
#include <QTemporaryDir>

class RemoteProcess;
struct RemoteCommand;

class RemoteHandler : public QObject
{
    Q_OBJECT

public:
    using Callback = std::function<void(const QByteArray&, const QString&)>;
    explicit RemoteHandler(QObject* parent = nullptr);

    void
    run(const RemoteCommand& command, const QString& file, const QString& program, bool showDetails, Callback callback);
    static QByteArray parseChecksum(const QByteArray& output);
    QString download(const RemoteCommand& command, QTemporaryDir& directory, QString& error);
    static void setRemoteProcessFunc(std::function<QScopedPointer<RemoteProcess>(QObject*)> func);

private:
    static std::function<QScopedPointer<RemoteProcess>(QObject*)> m_createRemoteProcess;
};
#endif // KEEPASSXC_REMOTEHANDLER_H
