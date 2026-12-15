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

#ifndef KEEPASSXC_REMOTEPROCESS_H
#define KEEPASSXC_REMOTEPROCESS_H

#include <QProcess>
#include <QTimer>

struct RemoteCommand;

class RemoteProcess : public QObject
{
    Q_OBJECT
public:
    explicit RemoteProcess(QObject* parent);
    ~RemoteProcess() override;
    virtual void start(const RemoteCommand& command, const QString& file, const QString& program, bool showDetails);

signals:
    void finished(const QByteArray& output, const QString& error);

private:
    void readOutput();
    QProcess m_process;
    QTimer m_timer;
    QByteArray m_output;
    QByteArray m_errorOutput;
    QString m_error;
};

#endif // KEEPASSXC_REMOTEPROCESS_H
