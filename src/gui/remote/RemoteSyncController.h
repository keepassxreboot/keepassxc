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

#ifndef KEEPASSXC_REMOTESYNCCONTROLLER_H
#define KEEPASSXC_REMOTESYNCCONTROLLER_H

#include "RemoteSettings.h"

#include <QNetworkInformation>
#include <QTimer>

class DatabaseWidget;
class RemoteHandler;
class CompositeKey;

class RemoteSyncController : public QObject
{
    Q_OBJECT
public:
    enum class State
    {
        Idle,
        Pending,
        Checking,
        Downloading,
        Merging,
        Saving,
        Uploading,
        Verifying
    };
    Q_ENUM(State)
    explicit RemoteSyncController(DatabaseWidget* widget);
    ~RemoteSyncController() override;
    State state() const;
    QString status() const;
    QString details() const;
    void configure();
    void cancel();
    void synchronize(const RemoteParams& profile);
    void unlocked(const QSharedPointer<Database>& remote);

signals:
    void statusChanged();
    void stateChanged(State state);

private slots:
    void saved();
    void focusReturned();
    void reachabilityChanged(QNetworkInformation::Reachability reachability);
    void reconnected();
    void wake();

private:
    enum class Check
    {
        Initial,
        BeforeUpload,
        AfterUpload
    };
    struct Profile;
    struct Round;
    struct Prepared;
    struct Failure
    {
        QString message;
        qint64 retryAt = 0;
        int delay = 0;
    };
    void setState(State state);
    void schedule();
    void request();
    void start(QList<RemoteParams> profiles, bool manual);
    void download(int index);
    void check(int index, Check purpose);
    void checked();
    void prepare(QSharedPointer<const CompositeKey> otherKey = {});
    void apply(const QSharedPointer<Prepared>& result);
    void upload();
    void sendUpload(int index);
    void uploaded();
    void finish(const QString& error = {});
    void
    run(int index, const RemoteCommand& command, const QString& file, std::function<void(QByteArray, QString)> done);
    bool current() const;
    void rememberFile();
    bool fileChanged() const;
    void defer();

    DatabaseWidget* const m_widget;
    RemoteSettings m_settings;
    State m_state = State::Idle;
    QTimer m_timer;
    QNetworkInformation::Reachability m_reachability = QNetworkInformation::Reachability::Unknown;
    qint64 m_periodicAt = 0;
    quint64 m_revision = 0;
    QByteArray m_localHash;
    QDateTime m_fileTime;
    qint64 m_fileSize = -1;
    QMap<QString, Failure> m_failures;
    QSharedPointer<Round> m_round;
    QScopedPointer<RemoteHandler> m_handler;
};
#endif // KEEPASSXC_REMOTESYNCCONTROLLER_H
