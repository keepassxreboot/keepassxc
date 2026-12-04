/*
 *  Copyright (C) 2025 KeePassXC Team <team@keepassxc.org>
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

#include "MergeDialog.h"
#include "ui_MergeDialog.h"

#include "core/Clock.h"
#include "core/Database.h"

#include <QPushButton>
#include <QShortcut>

namespace
{
    // Role holding the date a date cell is sorted by
    constexpr int SortDateRole = Qt::UserRole;
    // Role holding the row's index into the change list, which stays valid after sorting
    constexpr int ChangeIndexRole = Qt::UserRole + 1;

    // Sorts date cells by their date instead of their text, with empty dates always at the bottom
    class ChangeTableItem : public QTableWidgetItem
    {
    public:
        using QTableWidgetItem::QTableWidgetItem;

        bool operator<(const QTableWidgetItem& other) const override
        {
            const auto date = data(SortDateRole);
            const auto otherDate = other.data(SortDateRole);
            if (!date.canConvert<QDateTime>() || !otherDate.canConvert<QDateTime>()) {
                return QTableWidgetItem::operator<(other);
            }

            const auto dateTime = date.toDateTime();
            const auto otherDateTime = otherDate.toDateTime();
            if (dateTime.isValid() != otherDateTime.isValid()) {
                // Qt reverses this comparison for a descending sort, so take the order into account
                // to keep the empty dates at the bottom in both directions
                const bool ascending =
                    !tableWidget() || tableWidget()->horizontalHeader()->sortIndicatorOrder() == Qt::AscendingOrder;
                return dateTime.isValid() == ascending;
            }
            return dateTime < otherDateTime;
        }
    };
} // namespace

MergeDialog::MergeDialog(QSharedPointer<Database> source, QSharedPointer<Database> target, QWidget* parent)
    : QDialog(parent)
    , m_ui(new Ui::MergeDialog())
    , m_headerContextMenu(new QMenu())
    , m_sourceDatabase(std::move(source))
    , m_targetDatabase(std::move(target))
{
    setAttribute(Qt::WA_DeleteOnClose);
    // block input to other windows since other interactions can lead to unexpected merge results
    setWindowModality(Qt::WindowModality::ApplicationModal);

    m_ui->setupUi(this);

    m_ui->buttonBox->button(QDialogButtonBox::Ok)->setText(tr("Merge"));
    m_ui->buttonBox->button(QDialogButtonBox::Ok)->setFocus();

    connect(m_ui->buttonBox, &QDialogButtonBox::rejected, this, &MergeDialog::cancelMerge);
    connect(m_ui->buttonBox, &QDialogButtonBox::accepted, this, &MergeDialog::performMerge);

    setupChangeTable();
    updateChangeTable();
}

MergeDialog::MergeDialog(const Merger::ChangeList& changes, QWidget* parent)
    : QDialog(parent)
    , m_ui(new Ui::MergeDialog())
    , m_headerContextMenu(new QMenu())
    , m_changes(changes)
{
    setAttribute(Qt::WA_DeleteOnClose);

    m_ui->setupUi(this);

    m_ui->buttonBox->button(QDialogButtonBox::Ok)->setFocus();
    m_ui->buttonBox->button(QDialogButtonBox::Abort)->hide();

    connect(m_ui->buttonBox, &QDialogButtonBox::accepted, this, &MergeDialog::close);

    setupChangeTable();
}

MergeDialog::~MergeDialog() = default;

QVector<MergeDialog::MergeDialogColumns> MergeDialog::columns()
{
    return {MergeDialogColumns::Group,
            MergeDialogColumns::Title,
            MergeDialogColumns::Uuid,
            MergeDialogColumns::Type,
            MergeDialogColumns::Outcome,
            MergeDialogColumns::TargetTime,
            MergeDialogColumns::SourceTime,
            MergeDialogColumns::Details};
}

int MergeDialog::columnIndex(MergeDialogColumns column)
{
    return columns().indexOf(column);
}

QString MergeDialog::columnName(MergeDialogColumns column)
{
    switch (column) {
    case MergeDialogColumns::Group:
        return tr("Group");
    case MergeDialogColumns::Title:
        return tr("Title");
    case MergeDialogColumns::Uuid:
        return tr("UUID");
    case MergeDialogColumns::Type:
        return tr("Change");
    case MergeDialogColumns::Outcome:
        return tr("Outcome");
    case MergeDialogColumns::TargetTime:
        return tr("Yours modified");
    case MergeDialogColumns::SourceTime:
        return tr("Incoming modified");
    case MergeDialogColumns::Details:
        return tr("Details");
    }
    return {};
}

QString MergeDialog::cellValue(const Merger::Change& change, MergeDialogColumns column)
{
    switch (column) {
    case MergeDialogColumns::Group:
        return change.group();
    case MergeDialogColumns::Title:
        return change.title();
    case MergeDialogColumns::Uuid:
        if (!change.uuid().isNull()) {
            return change.uuid().toString();
        }
        break;
    case MergeDialogColumns::Type:
        return change.typeString();
    case MergeDialogColumns::Outcome:
        return change.outcomeString();
    case MergeDialogColumns::TargetTime:
        if (change.targetTime().isValid()) {
            return Clock::toString(change.targetTime().toLocalTime());
        }
        break;
    case MergeDialogColumns::SourceTime:
        if (change.sourceTime().isValid()) {
            return Clock::toString(change.sourceTime().toLocalTime());
        }
        break;
    case MergeDialogColumns::Details:
        return change.details();
    }
    return {};
}

bool MergeDialog::isColumnHiddenByDefault(MergeDialogColumns column)
{
    return column == MergeDialogColumns::Uuid;
}

void MergeDialog::setupChangeTable()
{
    Q_ASSERT(m_ui);
    Q_ASSERT(m_ui->changeTable);

    m_ui->changeTable->verticalHeader()->setVisible(false);
    m_ui->changeTable->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeMode::Interactive);
    m_ui->changeTable->horizontalHeader()->setContextMenuPolicy(Qt::ActionsContextMenu);

    m_ui->changeTable->setShowGrid(false);
    m_ui->changeTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_ui->changeTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_ui->changeTable->setSelectionMode(QAbstractItemView::SingleSelection);

    // Create the header context menu
    for (auto column : columns()) {
        auto* action = new QAction(columnName(column), this);
        action->setCheckable(true);
        action->setChecked(!isColumnHiddenByDefault(column));
        connect(action, &QAction::toggled, [this, column](bool checked) {
            m_ui->changeTable->setColumnHidden(columnIndex(column), !checked);
            m_ui->changeTable->horizontalHeader()->resizeSections(QHeaderView::ResizeMode::ResizeToContents);
        });
        m_ui->changeTable->horizontalHeader()->addAction(action);
    }
}

void MergeDialog::updateChangeTable()
{
    Q_ASSERT(m_ui);
    Q_ASSERT(m_ui->changeTable);
    Q_ASSERT(m_sourceDatabase.get());
    Q_ASSERT(m_targetDatabase.get());

    m_changes = Merger(m_sourceDatabase.data(), m_targetDatabase.get()).merge(true);

    // Fill the table unsorted, otherwise rows move while they are being added
    m_ui->changeTable->setSortingEnabled(false);
    m_ui->changeTable->clear();

    auto allColumns = columns();
    m_ui->changeTable->setColumnCount(allColumns.size());
    m_ui->changeTable->setRowCount(m_changes.size());
    for (auto column : allColumns) {
        auto name = columnName(column);
        auto index = columnIndex(column);

        m_ui->changeTable->setHorizontalHeaderItem(index, new QTableWidgetItem(name));
        m_ui->changeTable->setColumnHidden(index, isColumnHiddenByDefault(column));
    }
    for (int row = 0; row < m_changes.size(); ++row) {
        const auto& change = m_changes[row];
        for (auto column : allColumns) {
            auto* item = new ChangeTableItem(cellValue(change, column));
            item->setData(ChangeIndexRole, row);
            if (column == MergeDialogColumns::TargetTime) {
                item->setData(SortDateRole, change.targetTime());
            } else if (column == MergeDialogColumns::SourceTime) {
                item->setData(SortDateRole, change.sourceTime());
            }
            m_ui->changeTable->setItem(row, columnIndex(column), item);
        }
        // Mark the newer of the two modification times in bold
        if (change.targetTime().isValid() && change.sourceTime().isValid()
            && change.targetTime() != change.sourceTime()) {
            const auto newerColumn = change.targetTime() > change.sourceTime() ? MergeDialogColumns::TargetTime
                                                                               : MergeDialogColumns::SourceTime;
            auto* item = m_ui->changeTable->item(row, columnIndex(newerColumn));
            auto font = item->font();
            font.setBold(true);
            item->setFont(font);
        }
    }

    // Start in merge order; clicking a column header sorts by it
    m_ui->changeTable->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
    m_ui->changeTable->setSortingEnabled(true);
    m_ui->changeTable->horizontalHeader()->resizeSections(QHeaderView::ResizeMode::ResizeToContents);
}

void MergeDialog::performMerge()
{
    auto changes = Merger(m_sourceDatabase.data(), m_targetDatabase.data()).merge();
    if (changes != m_changes) {
        qWarning("Merge results differed from the expected changes. Expected: %lld, Actual: %lld",
                 m_changes.size(),
                 changes.size());
    }

    emit databaseMerged(!changes.isEmpty());
    done(QDialog::Accepted);
}

void MergeDialog::cancelMerge()
{
    done(QDialog::Rejected);
}
