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

#ifndef KEEPASSXC_FDOSECRETS_CLIENTAUTHMODELS_H
#define KEEPASSXC_FDOSECRETS_CLIENTAUTHMODELS_H

#include "core/Global.h"

#include <QStyledItemDelegate>

class QComboBox;

namespace FdoSecrets
{
    /// Make @a combo ask for enough room to show its longest item in full,
    /// which the size hint of the application style falls just short of.
    void fitToItems(QComboBox* combo);

    /**
     * Edits the decision about one entry through a combo box, so a stored
     * decision is changed the same way a new one is chosen.
     */
    class AuthDecisionDelegate : public QStyledItemDelegate
    {
        Q_OBJECT

    public:
        using QStyledItemDelegate::QStyledItemDelegate;

        /// Fill @a combo with the decisions an entry can have, as item data.
        static void addDecisions(QComboBox* combo);
        /// Display text of a decision addDecisions() offers.
        static QString decisionLabel(AuthDecision decision);
        /// The decision selected in a combo filled by addDecisions().
        static AuthDecision currentDecision(const QComboBox* combo);

        QWidget*
        createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override;
        void setEditorData(QWidget* editor, const QModelIndex& index) const override;
        void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override;
    };
} // namespace FdoSecrets

#endif // KEEPASSXC_FDOSECRETS_CLIENTAUTHMODELS_H
