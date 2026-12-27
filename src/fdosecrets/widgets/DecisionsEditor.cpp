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

#include "DecisionsEditor.h"
#include "ui_DecisionsEditor.h"

#include "fdosecrets/widgets/ClientAuthModels.h"

#include <QComboBox>
#include <QCompleter>
#include <QLineEdit>

#include <algorithm>

namespace FdoSecrets
{
    namespace
    {
        constexpr int SearchRole = Qt::UserRole + 1;

        /**
         * Matches on the search text of an item and completes to its label.
         */
        class ChoiceCompleter : public QCompleter
        {
            Q_OBJECT

        public:
            using QCompleter::QCompleter;

            QString pathFromIndex(const QModelIndex& index) const override
            {
                return index.data(Qt::DisplayRole).toString();
            }
        };

        /**
         * Chooses the subject of a new row from a combo box that is searched by
         * typing.
         */
        class SubjectDelegate : public QStyledItemDelegate
        {
            Q_OBJECT

        public:
            using QStyledItemDelegate::QStyledItemDelegate;

            QWidget*
            createEditor(QWidget* parent, const QStyleOptionViewItem& option, const QModelIndex& index) const override
            {
                Q_UNUSED(option);
                const auto model = qobject_cast<const DecisionsModel*>(index.model());
                Q_ASSERT(model);

                auto editor = new QComboBox(parent);
                for (const auto& choice : model->choices()) {
                    editor->addItem(choice.label, choice.id);
                    // on lines of their own, so nothing matches across two texts
                    editor->setItemData(editor->count() - 1, choice.searchTexts.join(QLatin1Char('\n')), SearchRole);
                }
                editor->setCurrentIndex(-1);
                editor->setEditable(true);
                editor->setInsertPolicy(QComboBox::NoInsert);
                auto completer = new ChoiceCompleter(editor->model(), editor);
                completer->setCompletionRole(SearchRole);
                completer->setCaseSensitivity(Qt::CaseInsensitive);
                completer->setFilterMode(Qt::MatchContains);
                completer->setCompletionMode(QCompleter::PopupCompletion);
                editor->setCompleter(completer);
                editor->lineEdit()->setPlaceholderText(model->choicePrompt());
                connect(editor, &QComboBox::activated, this, [this, editor]() {
                    emit const_cast<SubjectDelegate*>(this)->commitData(editor);
                });
                return editor;
            }

            void setEditorData(QWidget* editor, const QModelIndex& index) const override
            {
                // a row being edited has no subject yet, so there is nothing to show
                Q_UNUSED(editor);
                Q_UNUSED(index);
            }

            void setModelData(QWidget* editor, QAbstractItemModel* model, const QModelIndex& index) const override
            {
                model->setData(index, static_cast<QComboBox*>(editor)->currentData(), Qt::EditRole);
            }
        };
    } // namespace

    void DecisionsModel::addRow()
    {
        beginInsertRows({}, m_rows.size(), m_rows.size());
        m_rows.append({QUuid(), AuthDecision::Allowed});
        endInsertRows();
    }

    void DecisionsModel::removeRow(int row)
    {
        if (row < 0 || row >= m_rows.size()) {
            return;
        }
        beginRemoveRows({}, row, row);
        const auto id = m_rows.takeAt(row).first;
        endRemoveRows();
        if (!id.isNull()) {
            decisionEdited(id, AuthDecision::Undecided);
        }
    }

    bool DecisionsModel::hasPendingRow() const
    {
        return std::any_of(m_rows.cbegin(), m_rows.cend(), [](const auto& row) { return row.first.isNull(); });
    }

    bool DecisionsModel::isReadOnly() const
    {
        return m_readOnly;
    }

    void DecisionsModel::setReadOnly(bool readOnly)
    {
        m_readOnly = readOnly;
    }

    int DecisionsModel::rowCount(const QModelIndex& parent) const
    {
        return parent.isValid() ? 0 : m_rows.size();
    }

    int DecisionsModel::columnCount(const QModelIndex& parent) const
    {
        return parent.isValid() ? 0 : 2;
    }

    QVariant DecisionsModel::data(const QModelIndex& index, int role) const
    {
        if (!index.isValid() || index.row() >= m_rows.size()) {
            return {};
        }
        const auto& row = m_rows.at(index.row());
        if (index.column() == ColumnSubject) {
            return row.first.isNull() ? QVariant() : subjectData(row.first, role);
        }
        if (role == Qt::DisplayRole) {
            return AuthDecisionDelegate::decisionLabel(row.second);
        }
        if (role == Qt::EditRole) {
            return static_cast<int>(row.second);
        }
        return {};
    }

    Qt::ItemFlags DecisionsModel::flags(const QModelIndex& index) const
    {
        auto flags = QAbstractTableModel::flags(index);
        if (index.isValid() && !m_readOnly
            && (index.column() == ColumnAccess || m_rows.at(index.row()).first.isNull())) {
            flags |= Qt::ItemIsEditable;
        }
        return flags;
    }

    bool DecisionsModel::setData(const QModelIndex& index, const QVariant& value, int role)
    {
        if (role != Qt::EditRole || !flags(index).testFlag(Qt::ItemIsEditable)) {
            return false;
        }
        auto& row = m_rows[index.row()];
        if (index.column() == ColumnAccess) {
            const auto decision = static_cast<AuthDecision>(value.toInt());
            if (decision == row.second) {
                return true;
            }
            row.second = decision;
        } else if (!value.toUuid().isNull()) {
            row.first = value.toUuid();
        } else {
            return false;
        }
        if (!row.first.isNull()) {
            decisionEdited(row.first, row.second);
        }
        emit dataChanged(index, index);
        return true;
    }

    void DecisionsModel::decisionEdited(const QUuid& id, AuthDecision decision)
    {
        Q_UNUSED(id);
        Q_UNUSED(decision);
    }

    DecisionsEditor::DecisionsEditor(QWidget* parent)
        : QWidget(parent)
        , m_ui(new Ui::DecisionsEditor())
    {
        m_ui->setupUi(this);
    }

    DecisionsEditor::~DecisionsEditor() = default;

    void DecisionsEditor::setModel(DecisionsModel* model)
    {
        Q_ASSERT(!m_model);
        m_model = model;
        const auto view = m_ui->decisionsView;
        view->setModel(model);
        view->setItemDelegateForColumn(DecisionsModel::ColumnSubject, new SubjectDelegate(view));
        view->setItemDelegateForColumn(DecisionsModel::ColumnAccess, new AuthDecisionDelegate(view));
        view->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
        view->horizontalHeader()->setSectionResizeMode(DecisionsModel::ColumnSubject, QHeaderView::Stretch);

        connect(m_ui->addButton, &QPushButton::clicked, this, &DecisionsEditor::addRow);
        connect(m_ui->removeButton, &QPushButton::clicked, this, [this]() {
            m_model->removeRow(m_ui->decisionsView->currentIndex().row());
        });
        connect(model, &QAbstractItemModel::dataChanged, this, [this](const QModelIndex& index) {
            // the subject is chosen once, a different one is a different decision
            if (index.column() == DecisionsModel::ColumnSubject) {
                m_ui->decisionsView->closePersistentEditor(index);
            }
            updateButtons();
        });
        connect(model, &QAbstractItemModel::modelReset, this, &DecisionsEditor::openEditors);
        connect(model, &QAbstractItemModel::rowsInserted, this, &DecisionsEditor::openEditors);
        connect(model, &QAbstractItemModel::rowsRemoved, this, &DecisionsEditor::updateButtons);
        connect(view->selectionModel(), &QItemSelectionModel::currentRowChanged, this, &DecisionsEditor::updateButtons);
        openEditors();
    }

    void DecisionsEditor::addRow()
    {
        m_model->addRow();
        const auto index = m_model->index(m_model->rowCount() - 1, DecisionsModel::ColumnSubject);
        m_ui->decisionsView->setCurrentIndex(index);
        m_ui->decisionsView->scrollTo(index);
        // the editor is open already, this moves the focus to it
        m_ui->decisionsView->edit(index);
    }

    void DecisionsEditor::openEditors()
    {
        // the combo boxes stay open: a decision one has to discover by double
        // clicking might as well be read-only
        for (int row = 0; row < m_model->rowCount(); ++row) {
            for (const auto column : {DecisionsModel::ColumnSubject, DecisionsModel::ColumnAccess}) {
                const auto index = m_model->index(row, column);
                if (m_model->flags(index).testFlag(Qt::ItemIsEditable)) {
                    m_ui->decisionsView->openPersistentEditor(index);
                }
            }
        }
        updateButtons();
    }

    void DecisionsEditor::updateButtons()
    {
        const auto editable = !m_model->isReadOnly();
        // one new row at a time: the choices of a second one depend on the first
        m_ui->addButton->setEnabled(editable && !m_model->hasPendingRow() && !m_model->choices().isEmpty());
        m_ui->removeButton->setEnabled(editable && m_ui->decisionsView->currentIndex().isValid());
    }
} // namespace FdoSecrets

#include "DecisionsEditor.moc"
