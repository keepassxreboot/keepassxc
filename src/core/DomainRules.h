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

#ifndef KEEPASSX_DOMAINRULES_H
#define KEEPASSX_DOMAINRULES_H

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

class DomainRules
{
public:
    static QList<QStringList> globalEquivalentDomains();
    static QList<QStringList> parseCustomRules(const QStringList& lines);

    static QString normalizeDomain(const QString& urlOrHost);
    static bool areEquivalent(const QString& urlOrHostA,
                              const QString& urlOrHostB,
                              const QList<QStringList>& customRules = {});
    static QSet<QString> equivalentDomains(const QString& urlOrHost,
                                           const QList<QStringList>& customRules = {});
};

#endif // KEEPASSX_DOMAINRULES_H
