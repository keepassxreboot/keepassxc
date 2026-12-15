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

#include "MockRemoteProcess.h"

#include "gui/remote/RemoteSettings.h"

#include <QCryptographicHash>
#include <QFile>

MockRemoteProcess::MockRemoteProcess(QObject* parent, QString dbPath, int exitCode, QString errorOutput)
    : RemoteProcess(parent)
    , m_dbPath(std::move(dbPath))
    , m_exitCode(exitCode)
    , m_errorOutput(std::move(errorOutput))
{
}

void MockRemoteProcess::start(const RemoteCommand& command, const QString& file, const QString&, bool showDetails)
{
    if (m_exitCode != 0) {
        emit finished({}, showDetails ? m_errorOutput : QStringLiteral("Command failed"));
    } else if (command.command.endsWith(" --mock-check")) {
        QFile input(m_dbPath);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        emit finished(input.open(QIODevice::ReadOnly) && hash.addData(&input) ? hash.result().toHex() : QByteArray(),
                      {});
    } else {
        const auto ok = command.command == "upload" ? QFile::copy(file, m_dbPath) : QFile::copy(m_dbPath, file);
        emit finished({}, ok ? QString() : QStringLiteral("Copy failed"));
    }
}
