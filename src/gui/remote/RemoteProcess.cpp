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

#include "RemoteProcess.h"

#include "RemoteSettings.h"

#include <QDir>

RemoteProcess::RemoteProcess(QObject* parent)
    : QObject(parent)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        m_error = tr("Command timed out.");
        m_process.kill();
    });
    connect(&m_process, &QProcess::readyReadStandardOutput, this, &RemoteProcess::readOutput);
    connect(&m_process, &QProcess::readyReadStandardError, this, &RemoteProcess::readOutput);
    connect(&m_process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            m_timer.stop();
            emit finished({}, tr("Could not start the command."));
        } else if (error != QProcess::Crashed && m_error.isEmpty()) {
            m_error = tr("Command input or output failed.");
            m_process.kill();
        }
    });
}

RemoteProcess::~RemoteProcess()
{
    m_process.disconnect(this);
    if (m_process.state() != QProcess::NotRunning) {
        m_process.kill();
        m_process.waitForFinished();
    }
}

void RemoteProcess::readOutput()
{
    constexpr auto limit = 64 * 1024;
    const auto out = m_process.readAllStandardOutput();
    const auto err = m_process.readAllStandardError();
    if (m_output.size() + m_errorOutput.size() + out.size() + err.size() > limit) {
        m_error = tr("Command output exceeded the limit.");
        m_process.kill();
        return;
    }
    m_output.append(out);
    m_errorOutput.append(err);
}

void RemoteProcess::start(const RemoteCommand& command, const QString& file, const QString& program, bool showDetails)
{
    auto args = QProcess::splitCommand(command.command);
    if (program.isEmpty() || args.isEmpty() || command.timeoutMsec < 1 || command.timeoutMsec > 300000) {
        emit finished({}, tr("Invalid command or timeout."));
        return;
    }
    args.removeFirst();
    const auto nativePath = QDir::toNativeSeparators(file);
    for (auto& arg : args) {
        arg.replace("{TEMP_DATABASE}", nativePath);
    }
    connect(&m_process, &QProcess::finished, this, [this, showDetails](int code, QProcess::ExitStatus status) {
        m_timer.stop();
        readOutput();
        if (m_error.isEmpty() && status == QProcess::CrashExit) {
            m_error = tr("Command crashed.");
        } else if (m_error.isEmpty() && code != 0) {
            m_error = tr("Command exited with status code %1.").arg(code);
            if (showDetails) {
                const auto detail = m_errorOutput.trimmed().isEmpty() ? m_output : m_errorOutput;
                m_error += "\n" + QString::fromUtf8(detail.trimmed().left(500));
            }
        }
        emit finished(m_output, m_error);
    });
    if (!showDetails) {
        m_process.setWorkingDirectory(QDir::homePath());
    }
    m_timer.start(command.timeoutMsec);
    m_process.start(program, args);
    if (!command.input.isEmpty()) {
        auto input = command.input;
        m_process.write(input.replace("{TEMP_DATABASE}", nativePath).toUtf8() + '\n');
    }
    m_process.closeWriteChannel();
}
