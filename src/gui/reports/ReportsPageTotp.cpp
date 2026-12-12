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

#include "ReportsPageTotp.h"

#include "ReportsWidgetTotp.h"
#include "gui/Icons.h"

ReportsPageTotp::ReportsPageTotp()
    : m_totpWidget(new ReportsWidgetTotp())
{
}

QString ReportsPageTotp::name()
{
    return QObject::tr("TOTP");
}

QIcon ReportsPageTotp::icon()
{
    return icons()->icon("totp");
}

QWidget* ReportsPageTotp::createWidget()
{
    return m_totpWidget;
}

void ReportsPageTotp::loadSettings(QWidget* widget, QSharedPointer<Database> db)
{
    reinterpret_cast<ReportsWidgetTotp*>(widget)->loadSettings(db);
}

void ReportsPageTotp::saveSettings(QWidget* widget)
{
    reinterpret_cast<ReportsWidgetTotp*>(widget)->saveSettings();
}
