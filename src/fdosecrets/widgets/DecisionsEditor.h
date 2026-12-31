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

#ifndef KEEPASSXC_FDOSECRETS_DECISIONSEDITOR_H
#define KEEPASSXC_FDOSECRETS_DECISIONSEDITOR_H

#include "core/Global.h"

#include <QAbstractTableModel>
#include <QScopedPointer>
#include <QUuid>
#include <QWidget>

namespace Ui
{
    class DecisionsEditor;
}

namespace FdoSecrets
{
    /**
     * Access decisions, one row per subject: what the decision is about, named
     * by its uuid. A row added by the user has no subject until one is chosen
     * in it.
     */
    class DecisionsModel : public QAbstractTableModel
    {
        Q_OBJECT

    public:
        enum Column
        {
            ColumnSubject,
            ColumnAccess,
        };

        /// A subject that can be chosen for a new row.
        struct Choice
        {
            QUuid id;
            QString label;
            /// what typing is matched against, which leaves out any wording
            /// the label adds
            QStringList searchTexts;
        };

        using QAbstractTableModel::QAbstractTableModel;

        /// The subjects without a row, in the order to offer them.
        virtual QList<Choice> choices() const = 0;
        /// Prompt of the field a subject is searched in.
        virtual QString choicePrompt() const = 0;

        /// Append a row whose subject is to be chosen.
        void addRow();
        void removeRow(int row);
        /// Whether a row is still waiting for its subject to be chosen.
        bool hasPendingRow() const;

        /// Whether decisions can only be looked at.
        bool isReadOnly() const;
        void setReadOnly(bool readOnly);

        int rowCount(const QModelIndex& parent = {}) const override;
        int columnCount(const QModelIndex& parent = {}) const override;
        QVariant data(const QModelIndex& index, int role) const override;
        Qt::ItemFlags flags(const QModelIndex& index) const override;
        bool setData(const QModelIndex& index, const QVariant& value, int role) override;

    protected:
        /// Data of the subject column for @a id.
        virtual QVariant subjectData(const QUuid& id, int role) const = 0;
        /// Called for every edit, with Undecided for a removed decision.
        virtual void decisionEdited(const QUuid& id, AuthDecision decision);

        QList<QPair<QUuid, AuthDecision>> m_rows;

    private:
        bool m_readOnly = false;
    };

    /**
     * Table of access decisions with buttons to add and remove them. Decisions
     * are changed in place, and a new row has its subject chosen in it, from a
     * list that is searched by typing.
     */
    class DecisionsEditor : public QWidget
    {
        Q_OBJECT

    public:
        explicit DecisionsEditor(QWidget* parent = nullptr);
        ~DecisionsEditor() override;

        void setModel(DecisionsModel* model);

    private slots:
        void addRow();
        void openEditors();
        void updateButtons();

    private:
        QScopedPointer<Ui::DecisionsEditor> m_ui;
        DecisionsModel* m_model = nullptr;
    };
} // namespace FdoSecrets

#endif // KEEPASSXC_FDOSECRETS_DECISIONSEDITOR_H
