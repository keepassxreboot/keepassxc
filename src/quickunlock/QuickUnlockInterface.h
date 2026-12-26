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

#ifndef KEEPASSXC_QUICKUNLOCKINTERFACE_H
#define KEEPASSXC_QUICKUNLOCKINTERFACE_H

#include <QObject>
#include <QUuid>

enum class QuickUnlockProvider
{
    Platform,
    Fido2,
};

class QuickUnlockInterface : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(QuickUnlockInterface)

public:
    explicit QuickUnlockInterface(QObject* parent = nullptr)
        : QObject(parent)
    {
    }
    ~QuickUnlockInterface() override = default;

    virtual bool isAvailable() const = 0;
    virtual QString errorString() const = 0;

    virtual bool setKey(const QUuid& dbUuid, const QByteArray& key) = 0;
    virtual bool getKey(const QUuid& dbUuid, QByteArray& key) = 0;
    virtual bool hasKey(const QUuid& dbUuid) const = 0;

    virtual void reset(const QUuid& dbUuid) = 0;
    virtual void reset() = 0;

signals:
    void userInteractionRequest(const QString& message);
    void userInteractionCompleted();
};

class NoQuickUnlock : public QuickUnlockInterface
{
public:
    bool isAvailable() const override;
    QString errorString() const override;

    bool setKey(const QUuid& dbUuid, const QByteArray& key) override;
    bool getKey(const QUuid& dbUuid, QByteArray& key) override;
    bool hasKey(const QUuid& dbUuid) const override;

    void reset(const QUuid& dbUuid) override;
    void reset() override;
};

QuickUnlockInterface* getQuickUnlock();
QuickUnlockInterface* getQuickUnlock(QuickUnlockProvider provider);
QuickUnlockProvider activeQuickUnlockProvider();
void setQuickUnlockProvider(QuickUnlockProvider provider);
bool isQuickUnlockProviderAvailable(QuickUnlockProvider provider);
bool isAnyQuickUnlockAvailable();
QString quickUnlockProviderId(QuickUnlockProvider provider);
QuickUnlockProvider quickUnlockProviderFromId(const QString& id);
QString quickUnlockProviderDisplayName(QuickUnlockProvider provider);

#endif // KEEPASSXC_QUICKUNLOCKINTERFACE_H
