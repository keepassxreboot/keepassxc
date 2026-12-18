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

#include "QuickUnlockInterface.h"

#include "config-keepassx.h"
#include "core/Config.h"

#ifdef KPXC_FEATURE_FIDO2
#include "Fido2QuickUnlock.h"
#endif

#if defined(Q_OS_MACOS)
#include "TouchID.h"
#define QUICKUNLOCK_IMPLEMENTATION TouchID
#elif defined(Q_CC_MSVC)
#include "WindowsHello.h"
#define QUICKUNLOCK_IMPLEMENTATION WindowsHello
#elif defined(Q_OS_LINUX)
#include "Polkit.h"
#define QUICKUNLOCK_IMPLEMENTATION Polkit
#else
#define QUICKUNLOCK_IMPLEMENTATION NoQuickUnlock
#endif

namespace
{
    QUICKUNLOCK_IMPLEMENTATION* platformQuickUnlockInstance = nullptr;
#ifdef KPXC_FEATURE_FIDO2
    Fido2QuickUnlock* fido2QuickUnlockInstance = nullptr;
#else
    QuickUnlockInterface* noQuickUnlockInstance = nullptr;
#endif
    QuickUnlockProvider currentProvider = QuickUnlockProvider::Platform;
    bool providerInitialized = false;

    QuickUnlockInterface* getPlatformQuickUnlock()
    {
        if (!platformQuickUnlockInstance) {
            platformQuickUnlockInstance = new QUICKUNLOCK_IMPLEMENTATION();
        }
        return platformQuickUnlockInstance;
    }

    QuickUnlockInterface* getFido2QuickUnlock()
    {
#ifdef KPXC_FEATURE_FIDO2
        if (!fido2QuickUnlockInstance) {
            fido2QuickUnlockInstance = new Fido2QuickUnlock();
        }
        return fido2QuickUnlockInstance;
#else
        if (!noQuickUnlockInstance) {
            noQuickUnlockInstance = new NoQuickUnlock();
        }
        return noQuickUnlockInstance;
#endif
    }

    void ensureProviderInitialized()
    {
        if (providerInitialized) {
            return;
        }
        providerInitialized = true;

        const QString configuredId = config()->get(Config::Security_QuickUnlockProvider).toString();
        QuickUnlockProvider requested = quickUnlockProviderFromId(configuredId);

        if (requested == QuickUnlockProvider::Fido2 && isQuickUnlockProviderAvailable(QuickUnlockProvider::Fido2)) {
            currentProvider = QuickUnlockProvider::Fido2;
        } else if (isQuickUnlockProviderAvailable(QuickUnlockProvider::Platform)) {
            currentProvider = QuickUnlockProvider::Platform;
        } else if (isQuickUnlockProviderAvailable(QuickUnlockProvider::Fido2)) {
            currentProvider = QuickUnlockProvider::Fido2;
        } else {
            currentProvider = QuickUnlockProvider::Platform;
        }
    }
} // namespace

QuickUnlockInterface* getQuickUnlock()
{
    ensureProviderInitialized();
    return getQuickUnlock(currentProvider);
}

QuickUnlockInterface* getQuickUnlock(QuickUnlockProvider provider)
{
    if (provider == QuickUnlockProvider::Fido2) {
        return getFido2QuickUnlock();
    }
    return getPlatformQuickUnlock();
}

QuickUnlockProvider activeQuickUnlockProvider()
{
    ensureProviderInitialized();
    return currentProvider;
}

void setQuickUnlockProvider(QuickUnlockProvider provider)
{
    ensureProviderInitialized();

    QuickUnlockProvider target = provider;
    if (target == QuickUnlockProvider::Fido2 && !isQuickUnlockProviderAvailable(QuickUnlockProvider::Fido2)) {
        target = QuickUnlockProvider::Platform;
    } else if (target == QuickUnlockProvider::Platform && !isQuickUnlockProviderAvailable(QuickUnlockProvider::Platform)
               && isQuickUnlockProviderAvailable(QuickUnlockProvider::Fido2)) {
        target = QuickUnlockProvider::Fido2;
    }

    if (currentProvider != target) {
        getQuickUnlock(currentProvider)->reset();
        currentProvider = target;
    }
}

bool isQuickUnlockProviderAvailable(QuickUnlockProvider provider)
{
    return getQuickUnlock(provider)->isAvailable();
}

bool isAnyQuickUnlockAvailable()
{
    return isQuickUnlockProviderAvailable(QuickUnlockProvider::Platform)
           || isQuickUnlockProviderAvailable(QuickUnlockProvider::Fido2);
}

QString quickUnlockProviderId(QuickUnlockProvider provider)
{
    if (provider == QuickUnlockProvider::Fido2) {
        return QStringLiteral("fido2");
    }
    return QStringLiteral("default");
}

QuickUnlockProvider quickUnlockProviderFromId(const QString& id)
{
    if (id.compare(QStringLiteral("fido2"), Qt::CaseInsensitive) == 0) {
        return QuickUnlockProvider::Fido2;
    }
    return QuickUnlockProvider::Platform;
}

QString quickUnlockProviderDisplayName(QuickUnlockProvider provider)
{
    if (provider == QuickUnlockProvider::Fido2) {
        return QObject::tr("FIDO2 Security Key");
    }

#if defined(Q_OS_MACOS)
    return QObject::tr("Touch ID");
#elif defined(Q_CC_MSVC)
    return QObject::tr("Windows Hello");
#elif defined(Q_OS_LINUX)
    return QObject::tr("Polkit");
#else
    return QObject::tr("System Default");
#endif
}

bool NoQuickUnlock::isAvailable() const
{
    return false;
}

QString NoQuickUnlock::errorString() const
{
    return QObject::tr("No Quick Unlock provider is available");
}

void NoQuickUnlock::reset()
{
}

bool NoQuickUnlock::setKey(const QUuid& dbUuid, const QByteArray& key)
{
    Q_UNUSED(dbUuid)
    Q_UNUSED(key)
    return false;
}

bool NoQuickUnlock::getKey(const QUuid& dbUuid, QByteArray& key)
{
    Q_UNUSED(dbUuid)
    Q_UNUSED(key)
    return false;
}

bool NoQuickUnlock::hasKey(const QUuid& dbUuid) const
{
    Q_UNUSED(dbUuid)
    return false;
}

void NoQuickUnlock::reset(const QUuid& dbUuid)
{
    Q_UNUSED(dbUuid)
}
