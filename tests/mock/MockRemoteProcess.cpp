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

#include <QFile>

#include "MockRemoteProcess.h"

MockRemoteProcess::MockRemoteProcess(QObject* parent, QString dbPath, int exitCode, QString errorOutput)
    : RemoteProcess(parent)
    , m_dbPath(std::move(dbPath))
    , m_exitCode(exitCode)
    , m_errorOutput(std::move(errorOutput))
{
}

void MockRemoteProcess::start(const QString& command)
{
    if (m_exitCode == 0) {
        if (command == "upload") {
            if (!QFile::copy(m_tempFileLocation, m_dbPath)) {
                m_exitCode = 1;
            }
        } else {
            QFile::copy(m_dbPath, m_tempFileLocation);
        }
    }
}

qint64 MockRemoteProcess::write(const QString& data)
{
    m_data.append(data.toUtf8());
    return data.length();
}

bool MockRemoteProcess::waitForBytesWritten()
{
    return true;
}

void MockRemoteProcess::closeWriteChannel()
{
    // nothing to do
}

bool MockRemoteProcess::waitForFinished(int)
{
    return true; // no need to wait
}

int MockRemoteProcess::exitCode() const
{
    return m_exitCode;
}

QString MockRemoteProcess::readOutput()
{
    return {};
}

QString MockRemoteProcess::readError()
{
    return m_errorOutput;
}
