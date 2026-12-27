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

#include "ClientAuthModels.h"

#include <QComboBox>

namespace FdoSecrets
{
    void fitToItems(QComboBox* combo)
    {
        int length = 0;
        for (int i = 0; i < combo->count(); ++i) {
            length = qMax(length, static_cast<int>(combo->itemText(i).size()));
        }
        // one to spare, for items of wide characters
        combo->setMinimumContentsLength(length + 1);
    }

    void AuthDecisionDelegate::addDecisions(QComboBox* combo)
    {
        for (const auto decision : {AuthDecision::Allowed, AuthDecision::Denied, AuthDecision::AlwaysAsk}) {
            combo->addItem(decisionLabel(decision), static_cast<int>(decision));
        }
        fitToItems(combo);
    }

    QString AuthDecisionDelegate::decisionLabel(AuthDecision decision)
    {
        switch (decision) {
        case AuthDecision::Allowed:
            return tr("Allow");
        case AuthDecision::Denied:
            return tr("Deny");
        case AuthDecision::AlwaysAsk:
            return tr("Always ask");
        default:
            return {};
        }
    }

    AuthDecision AuthDecisionDelegate::currentDecision(const QComboBox* combo)
    {
        return static_cast<AuthDecision>(combo->currentData().toInt());
    }

    QWidget* AuthDecisionDelegate::createEditor(QWidget* parent,
                                                const QStyleOptionViewItem& option,
                                                const QModelIndex& index) const
    {
        Q_UNUSED(option);
        Q_UNUSED(index);
        auto editor = new QComboBox(parent);
        addDecisions(editor);
        // the editors are kept open, so nothing ever closes them to commit:
        // write the choice through as soon as it changes. Setting the initial
        // value commits the value that is already there, which the model
        // ignores.
        connect(editor, &QComboBox::currentIndexChanged, this, [this, editor]() {
            emit const_cast<AuthDecisionDelegate*>(this)->commitData(editor);
        });
        return editor;
    }

    void AuthDecisionDelegate::setEditorData(QWidget* editor, const QModelIndex& index) const
    {
        auto combo = static_cast<QComboBox*>(editor);
        combo->setCurrentIndex(combo->findData(index.data(Qt::EditRole).toInt()));
    }

    void AuthDecisionDelegate::setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const
    {
        model->setData(index, static_cast<QComboBox*>(editor)->currentData(), Qt::EditRole);
    }
} // namespace FdoSecrets
