/*
 *  Copyright (C) 2019 Aetf <aetf@unlimitedcodeworks.xyz>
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

#include "DatabaseSettingsWidgetFdoSecrets.h"
#include "ui_DatabaseSettingsWidgetFdoSecrets.h"

#include "fdosecrets/ClientAuth.h"
#include "fdosecrets/FdoSecretsPlugin.h"
#include "fdosecrets/FdoSecretsSettings.h"
#include "fdosecrets/objects/Service.h"
#include "fdosecrets/widgets/ClientAuthModels.h"
#include "fdosecrets/widgets/ClientRecordDialog.h"

#include "core/Entry.h"
#include "core/Group.h"
#include "core/Metadata.h"
#include "gui/group/GroupModel.h"

#include <QHeaderView>
#include <QSortFilterProxyModel>

namespace
{
    enum class ExposedGroup
    {
        None,
        Expose
    };
} // namespace

class DatabaseSettingsWidgetFdoSecrets::GroupModelNoRecycle : public QSortFilterProxyModel
{
    Q_OBJECT

    Database* m_db;

public:
    explicit GroupModelNoRecycle(Database* db)
        : m_db(db)
    {
        Q_ASSERT(db);
        setSourceModel(new GroupModel(m_db, this));
    }

    Group* groupFromIndex(const QModelIndex& index) const
    {
        return groupFromSourceIndex(mapToSource(index));
    }

    Group* groupFromSourceIndex(const QModelIndex& index) const
    {
        auto groupModel = qobject_cast<GroupModel*>(sourceModel());
        Q_ASSERT(groupModel);
        return groupModel->groupFromIndex(index);
    }

    QModelIndex indexFromGroup(Group* group) const
    {
        auto groupModel = qobject_cast<GroupModel*>(sourceModel());
        Q_ASSERT(groupModel);
        return mapFromSource(groupModel->index(group));
    }

protected:
    bool filterAcceptsRow(int source_row, const QModelIndex& source_parent) const override
    {
        auto source_idx = sourceModel()->index(source_row, 0, source_parent);
        if (!source_idx.isValid()) {
            return false;
        }

        auto recycleBin = m_db->metadata()->recycleBin();
        if (!recycleBin) {
            return true;
        }

        // can not call mapFromSource, which internally calls filterAcceptsRow
        auto group = groupFromSourceIndex(source_idx);

        return group && !group->isRecycled() && group->uuid() != recycleBin->uuid();
    }
};

DatabaseSettingsWidgetFdoSecrets::DatabaseSettingsWidgetFdoSecrets(QWidget* parent)
    : QWidget(parent)
    , m_ui(new Ui::DatabaseSettingsWidgetFdoSecrets)
{
    m_ui->setupUi(this);
    m_ui->buttonGroup->setId(m_ui->radioDonotExpose, static_cast<int>(ExposedGroup::None));
    m_ui->buttonGroup->setId(m_ui->radioExpose, static_cast<int>(ExposedGroup::Expose));

    // make sure there is at least a selection
    connect(m_ui->radioExpose, &QRadioButton::toggled, this, [this](bool checked) {
        if (checked && !m_ui->selectGroup->selectionModel()->hasSelection()) {
            auto model = m_ui->selectGroup->model();
            if (model) {
                auto idx = model->index(0, 0);
                m_ui->selectGroup->selectionModel()->select(idx, QItemSelectionModel::SelectCurrent);
            }
        }
    });

    m_ui->conflictWarning->setHidden(true);
    m_ui->conflictWarning->setCloseButtonVisible(false);
    m_ui->conflictWarning->setAutoHideTimeout(MessageWidget::DisableAutoHide);

    m_ui->authzWarning->setHidden(true);
    m_ui->authzWarning->setCloseButtonVisible(false);
    m_ui->authzWarning->setAutoHideTimeout(MessageWidget::DisableAutoHide);

    m_recordsModel = new FdoSecrets::ClientRecordsModel(this);
    m_ui->recordsView->setModel(m_recordsModel);
    // the name and the decisions get the width they need, the rules the rest
    using Model = FdoSecrets::ClientRecordsModel;
    m_ui->recordsView->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_ui->recordsView->horizontalHeader()->setSectionResizeMode(Model::ColumnRules, QHeaderView::Stretch);

    connect(m_ui->recordAddButton, &QPushButton::clicked, this, &DatabaseSettingsWidgetFdoSecrets::addClientRecord);
    connect(m_ui->recordEditButton, &QPushButton::clicked, this, &DatabaseSettingsWidgetFdoSecrets::editClientRecord);
    connect(
        m_ui->recordRemoveButton, &QPushButton::clicked, this, &DatabaseSettingsWidgetFdoSecrets::removeClientRecord);
    connect(m_ui->recordsView, &QTableView::doubleClicked, this, &DatabaseSettingsWidgetFdoSecrets::editClientRecord);
    connect(m_ui->recordsView->selectionModel(),
            &QItemSelectionModel::currentRowChanged,
            this,
            &DatabaseSettingsWidgetFdoSecrets::updateRecordButtons);
    connect(
        m_recordsModel, &QAbstractItemModel::modelReset, this, &DatabaseSettingsWidgetFdoSecrets::updateOverlapWarning);
    connect(
        m_recordsModel, &QAbstractItemModel::modelReset, this, &DatabaseSettingsWidgetFdoSecrets::updateRecordButtons);
}

DatabaseSettingsWidgetFdoSecrets::~DatabaseSettingsWidgetFdoSecrets() = default;

void DatabaseSettingsWidgetFdoSecrets::loadSettings(QSharedPointer<Database> db)
{
    m_db = std::move(db);

    m_model.reset(new GroupModelNoRecycle(m_db.data()));
    m_ui->selectGroup->setModel(m_model.data());

    Group* recycleBin = nullptr;
    if (m_db->metadata() && m_db->metadata()->recycleBin()) {
        recycleBin = m_db->metadata()->recycleBin();
    }

    auto group = m_db->rootGroup()->findGroupByUuid(FdoSecrets::settings()->exposedGroup(m_db));
    if (!group || group->isRecycled() || (recycleBin && group->uuid() == recycleBin->uuid())) {
        m_ui->radioDonotExpose->setChecked(true);
    } else {
        auto idx = m_model->indexFromGroup(group);
        m_ui->selectGroup->selectionModel()->select(idx, QItemSelectionModel::SelectCurrent);
        // expand all its parents
        idx = idx.parent();
        while (idx.isValid()) {
            m_ui->selectGroup->expand(idx);
            idx = idx.parent();
        }
        m_ui->radioExpose->setChecked(true);
    }

    discard();
    // access requests store decisions while the page is open
    m_databaseModified =
        connect(m_db.data(), &Database::modified, this, &DatabaseSettingsWidgetFdoSecrets::refreshRecords);
    // the initial warning belongs to the page as it appears; only warnings
    // appearing later, as records are edited, are worth animating
    m_ui->authzWarning->setAnimate(false);
    refreshRecords();
    m_ui->authzWarning->setAnimate(true);

    settingsWarning();
    updateRecordButtons();
}

void DatabaseSettingsWidgetFdoSecrets::saveSettings()
{
    Q_ASSERT(m_db);
    Q_ASSERT(m_model);

    QUuid exposedGroup;
    switch (static_cast<ExposedGroup>(m_ui->buttonGroup->checkedId())) {
    case ExposedGroup::None:
        break;
    case ExposedGroup::Expose: {
        auto idx = m_ui->selectGroup->selectionModel()->selectedIndexes().takeFirst();
        Q_ASSERT(idx.isValid());
        exposedGroup = m_model->groupFromIndex(idx)->uuid();
        break;
    }
    }

    FdoSecrets::settings()->setExposedGroup(m_db, exposedGroup);

    for (auto it = m_staged.constBegin(); it != m_staged.constEnd(); ++it) {
        if (it->removed) {
            FdoSecrets::removeClientRecord(m_db.data(), it.key());
            continue;
        }
        if (it->record.isValid()) {
            FdoSecrets::saveClientRecord(m_db.data(), it->record);
        }
        for (auto decision = it->decisions.constBegin(); decision != it->decisions.constEnd(); ++decision) {
            if (auto entry = m_db->rootGroup()->findEntryByUuid(decision.key())) {
                FdoSecrets::setEntryClientDecision(entry, it.key(), decision.value());
            }
        }
    }
    discard();
}

void DatabaseSettingsWidgetFdoSecrets::discard()
{
    disconnect(m_databaseModified);
    m_staged.clear();
}

DatabaseSettingsWidgetFdoSecrets::ClientState
DatabaseSettingsWidgetFdoSecrets::storedState(const FdoSecrets::DBusClientId& id) const
{
    ClientState state{FdoSecrets::loadClientRecord(m_db.data(), id), {}};
    for (const auto* entry : m_db->rootGroup()->entriesRecursive()) {
        const auto decisions = FdoSecrets::entryClientDecisions(entry);
        const auto it = decisions.constFind(id);
        if (it != decisions.constEnd()) {
            state.decisions.insert(entry->uuid(), it.value());
        }
    }
    return state;
}

DatabaseSettingsWidgetFdoSecrets::ClientState
DatabaseSettingsWidgetFdoSecrets::editedState(const FdoSecrets::DBusClientId& id, ClientState stored) const
{
    const auto staged = m_staged.constFind(id);
    if (staged == m_staged.constEnd()) {
        return stored;
    }
    if (staged->removed) {
        return {};
    }
    if (staged->record.isValid()) {
        stored.record = staged->record;
    }
    for (auto it = staged->decisions.constBegin(); it != staged->decisions.constEnd(); ++it) {
        if (it.value() == AuthDecision::Undecided) {
            stored.decisions.remove(it.key());
        } else {
            stored.decisions.insert(it.key(), it.value());
        }
    }
    return stored;
}

bool DatabaseSettingsWidgetFdoSecrets::hasConflict(const StagedClient& staged, const ClientState& stored) const
{
    const auto& base = staged.base;
    if (staged.removed) {
        return stored.record != base.record || stored.decisions != base.decisions;
    }
    if (staged.record.isValid() && stored.record != base.record) {
        return true;
    }
    for (auto it = staged.decisions.constBegin(); it != staged.decisions.constEnd(); ++it) {
        if (stored.decisions.value(it.key()) != base.decisions.value(it.key())) {
            return true;
        }
    }
    return false;
}

void DatabaseSettingsWidgetFdoSecrets::addClientRecord()
{
    FdoSecrets::ClientRecordDialog dlg(m_db, {}, {}, {}, m_recordsModel->records(), this);
    if (dlg.exec() == QDialog::Accepted) {
        m_staged.insert(dlg.record().id, StagedClient{{}, dlg.record(), dlg.decisions(), false});
        refreshRecords();
    }
}

void DatabaseSettingsWidgetFdoSecrets::editClientRecord()
{
    const auto id = m_recordsModel->recordAt(m_ui->recordsView->currentIndex().row()).id;
    if (id.isNull()) {
        return;
    }
    // taken before the dialog opens: an access request answered while it is
    // open is not something the user has seen in it
    const auto stored = storedState(id);
    const auto shown = editedState(id, stored);
    const auto plugin = FdoSecretsPlugin::getPlugin();
    const auto service = plugin ? plugin->serviceInstance() : nullptr;
    const auto requested = service ? service->requestedEntries(m_db.data(), id) : QSet<QUuid>{};
    FdoSecrets::ClientRecordDialog dlg(m_db, shown.record, shown.decisions, requested, m_recordsModel->records(), this);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    auto staged = m_staged.value(id, StagedClient{stored, {}, {}, false});
    if (dlg.record() != shown.record) {
        staged.record = dlg.record();
    }
    const auto decisions = dlg.decisions();
    for (auto it = decisions.constBegin(); it != decisions.constEnd(); ++it) {
        if (it.value() != shown.decisions.value(it.key())) {
            staged.decisions.insert(it.key(), it.value());
        }
    }
    for (auto it = shown.decisions.constBegin(); it != shown.decisions.constEnd(); ++it) {
        if (!decisions.contains(it.key())) {
            staged.decisions.insert(it.key(), AuthDecision::Undecided);
        }
    }
    if (staged.record.isValid() || !staged.decisions.isEmpty()) {
        m_staged.insert(id, staged);
    }
    refreshRecords();
}

void DatabaseSettingsWidgetFdoSecrets::removeClientRecord()
{
    const auto id = m_recordsModel->recordAt(m_ui->recordsView->currentIndex().row()).id;
    if (id.isNull()) {
        return;
    }
    // no confirmation: nothing is written before the settings are saved, and
    // the dialog can still be cancelled
    const auto stored = storedState(id);
    if (stored.record.isValid()) {
        m_staged.insert(id, StagedClient{stored, {}, {}, true});
    } else {
        // never saved, so there is nothing to remove from the database
        m_staged.remove(id);
    }
    refreshRecords();
}

void DatabaseSettingsWidgetFdoSecrets::refreshRecords()
{
    if (!m_db || !m_db->rootGroup()) {
        return;
    }

    QHash<FdoSecrets::DBusClientId, ClientState> clients;
    for (const auto& record : FdoSecrets::loadClientRecords(m_db.data())) {
        clients[record.id].record = record;
    }
    for (const auto* entry : m_db->rootGroup()->entriesRecursive()) {
        const auto decisions = FdoSecrets::entryClientDecisions(entry);
        for (auto it = decisions.constBegin(); it != decisions.constEnd(); ++it) {
            clients[it.key()].decisions.insert(entry->uuid(), it.value());
        }
    }

    QStringList conflicts;
    for (auto it = m_staged.constBegin(); it != m_staged.constEnd(); ++it) {
        const auto stored = clients.value(it.key());
        if (hasConflict(it.value(), stored)) {
            conflicts << QStringLiteral("\"%1\"").arg(it->base.record.name);
        }
        clients.insert(it.key(), editedState(it.key(), stored));
    }

    QList<FdoSecrets::ClientRecord> records;
    FdoSecrets::ClientRecordsModel::DecisionCounts counts;
    for (auto it = clients.constBegin(); it != clients.constEnd(); ++it) {
        // removed here, or decisions left behind by a record that is gone
        if (!it->record.isValid()) {
            continue;
        }
        records << it->record;
        for (const auto decision : it->decisions) {
            counts[it.key()][decision] += 1;
        }
    }

    // keep the selection where it was, the update may come from the database
    const auto selected = m_recordsModel->recordAt(m_ui->recordsView->currentIndex().row()).id;
    m_recordsModel->setRecords(records, counts);
    for (int row = 0; row < m_recordsModel->rowCount(); ++row) {
        if (m_recordsModel->recordAt(row).id == selected) {
            m_ui->recordsView->setCurrentIndex(m_recordsModel->index(row, 0));
            break;
        }
    }

    conflicts.sort();
    if (conflicts.isEmpty()) {
        m_ui->conflictWarning->hideMessage();
    } else {
        m_ui->conflictWarning->showMessage(
            tr("%1 changed in the database while being edited here. Press OK to overwrite those changes with your "
               "edits, or Cancel to keep them.")
                .arg(conflicts.join(tr(", "))),
            MessageWidget::Warning);
    }
}

void DatabaseSettingsWidgetFdoSecrets::updateRecordButtons()
{
    const auto hasSelection = m_recordsModel->recordAt(m_ui->recordsView->currentIndex().row()).isValid();
    m_ui->recordEditButton->setEnabled(hasSelection);
    m_ui->recordRemoveButton->setEnabled(hasSelection);
}

void DatabaseSettingsWidgetFdoSecrets::updateOverlapWarning()
{
    const auto& records = m_recordsModel->records();
    QStringList overlapping;
    for (int i = 0; i < records.size(); ++i) {
        for (int j = i + 1; j < records.size(); ++j) {
            if (FdoSecrets::recordsOverlap(records.at(i), records.at(j))) {
                overlapping << tr("\"%1\" and \"%2\"").arg(records.at(i).name, records.at(j).name);
            }
        }
    }
    if (overlapping.isEmpty()) {
        m_ui->authzWarning->hideMessage();
    } else {
        m_ui->authzWarning->showMessage(tr("%1 can match the same client. Overlaps resolve to the denying record "
                                           "first, then the earliest created one.")
                                            .arg(overlapping.join(tr(", "))),
                                        MessageWidget::Warning);
    }
}

void DatabaseSettingsWidgetFdoSecrets::settingsWarning()
{
    if (FdoSecrets::settings()->isEnabled()) {
        m_ui->groupBox->setEnabled(true);
        m_ui->authzBox->setEnabled(true);
        m_ui->warningWidget->hideMessage();
    } else {
        m_ui->groupBox->setEnabled(false);
        m_ui->authzBox->setEnabled(false);
        m_ui->warningWidget->showMessage(tr("Enable Secret Service to access these settings."), MessageWidget::Warning);
        m_ui->warningWidget->setCloseButtonVisible(false);
        m_ui->warningWidget->setAutoHideTimeout(-1);
    }
}

#include "DatabaseSettingsWidgetFdoSecrets.moc"
