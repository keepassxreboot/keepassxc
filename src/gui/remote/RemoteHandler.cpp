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

#include "RemoteHandler.h"

#include "RemoteProcess.h"
#include "RemoteSettings.h"

#include <QEventLoop>
#include <QFileInfo>
#include <QRegularExpression>

std::function<QScopedPointer<RemoteProcess>(QObject*)> RemoteHandler::m_createRemoteProcess;

RemoteHandler::RemoteHandler(QObject* parent)
    : QObject(parent)
{
}

void RemoteHandler::setRemoteProcessFunc(std::function<QScopedPointer<RemoteProcess>(QObject*)> func)
{
    m_createRemoteProcess = std::move(func);
}

void RemoteHandler::run(const RemoteCommand& command,
                        const QString& file,
                        const QString& program,
                        bool showDetails,
                        Callback callback)
{
    auto* process = m_createRemoteProcess ? m_createRemoteProcess(this).take() : new RemoteProcess(this);
    connect(
        process,
        &RemoteProcess::finished,
        this,
        [process, callback](const QByteArray& output, const QString& error) {
            process->deleteLater();
            callback(output, error);
        },
        Qt::QueuedConnection);
    process->start(command, file, program, showDetails);
}

QByteArray RemoteHandler::parseChecksum(const QByteArray& output)
{
    static const QRegularExpression hex(QStringLiteral("^[a-fA-F0-9]{64}$"));
    auto value = output.trimmed();
    return value.size() == 64 && hex.match(QString::fromLatin1(value)).hasMatch() ? QByteArray::fromHex(value)
                                                                                  : QByteArray();
}

QString RemoteHandler::download(const RemoteCommand& command, QTemporaryDir& directory, QString& error)
{
    // Only the interactive import wizard waits for the result.
    if (!directory.isValid()) {
        error = tr("Could not create temporary directory.");
        return {};
    }
    auto path = directory.filePath("import.kdbx");
    QEventLoop loop;
    run(command, path, command.program(true), true, [&](const QByteArray&, const QString& failure) {
        error = failure;
        loop.quit();
    });
    loop.exec();
    if (error.isEmpty() && QFileInfo(path).size() <= 0) {
        error = tr("The download did not produce a database.");
    }
    if (!error.isEmpty()) {
        return {};
    }
    return path;
}
