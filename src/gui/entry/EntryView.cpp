/*
 * Copyright (C) 2025 KeePassXC Team <team@keepassxc.org>
 * Copyright (C) 2010 Felix Geyer <debfx@fobos.de>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 2 or (at your option)
 * version 3 of the License.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "EntryView.h"

#include <QAccessible>
#include <QActionGroup>
#include <QBitArray>
#include <QDataStream>
#include <QDrag>
#include <QGuiApplication>
#include <QHash>
#include <QHeaderView>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QShortcut>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QWindow>

#include "gui/Icons.h"
#include "gui/SortFilterHideProxyModel.h"

#define ICON_ONLY_SECTION_SIZE 26
#define DEFAULT_TAGS_SECTION_SIZE 140

namespace
{
constexpr int HEADER_STATE_VERSION_MARKER = 0xff;

// Reads the section count stored in a QHeaderView state blob. QHeaderViewPrivate::read()
// ignores this field for compatibility, but it is the only reliable way to distinguish a
// state saved with fewer sections from a currently compatible one.
bool readSavedSectionCount(const QByteArray& state, int& sectionCount)
{
    if (state.isEmpty()) {
        return false;
    }

    for (const auto dataStreamVersion : {QDataStream::Qt_5_0, QDataStream::Qt_6_0}) {
        QByteArray data = state;
        QDataStream stream(&data, QIODevice::ReadOnly);
        stream.setVersion(dataStreamVersion);

        int marker = 0;
        int version = 0;
        stream >> marker >> version;
        if (stream.status() != QDataStream::Ok || marker != HEADER_STATE_VERSION_MARKER || version != 0) {
            continue;
        }

        int orientation = 0;
        int sortIndicatorOrder = 0;
        int sortIndicatorSection = 0;
        bool sortIndicatorShown = false;
        QList<int> visualIndices;
        QList<int> logicalIndices;
        QBitArray hiddenSections;
        QHash<int, int> hiddenSectionSizes;
        int length = 0;
        int count = 0;

        stream >> orientation >> sortIndicatorOrder >> sortIndicatorSection >> sortIndicatorShown;
        stream >> visualIndices >> logicalIndices;
        stream >> hiddenSections >> hiddenSectionSizes;
        stream >> length >> count;

        if (stream.status() == QDataStream::Ok && length >= 0 && count > 0) {
            sectionCount = count;
            return true;
        }
    }

    return false;
}

} // namespace

class PasswordStrengthItemDelegate : public QStyledItemDelegate
{
public:
    explicit PasswordStrengthItemDelegate(QObject* parent)
        : QStyledItemDelegate(parent) {};

    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        auto value = index.data(Qt::DecorationRole);
        if (value.isValid() && value.type() == QVariant::Color && option->rect.width() > 0) {
            // Rebuild the password strength icon to add a dark border
            QColor pen(Qt::black);
            if (option->widget) {
                pen = option->widget->palette().color(QPalette::Shadow);
            }
            auto size = option->decorationSize;
            QImage image(size.width(), size.height(), QImage::Format_ARGB32_Premultiplied);
            QPainter p(&image);
            p.setBrush(value.value<QColor>());
            p.setPen(pen);
            p.drawRect(0, 0, size.width() - 1, size.height() - 1);
            option->icon = QIcon(QPixmap::fromImage(image));
        }
    }
};

EntryView::EntryView(QWidget* parent)
    : QTreeView(parent)
    , m_model(new EntryModel(this))
    , m_sortModel(new SortFilterHideProxyModel(this))
    , m_lastIndex(-1)
    , m_lastOrder(Qt::AscendingOrder)
    , m_headerMenu(new QMenu(this))
{
    m_sortModel->setSourceModel(m_model);
    m_sortModel->setDynamicSortFilter(true);
    m_sortModel->setSortLocaleAware(true);
    m_sortModel->setSortCaseSensitivity(Qt::CaseInsensitive);
    // Use Qt::UserRole as sort role, see EntryModel::data()
    m_sortModel->setSortRole(Qt::UserRole);
    QTreeView::setModel(m_sortModel);
    QTreeView::setItemDelegateForColumn(EntryModel::PasswordStrength, new PasswordStrengthItemDelegate(this));

    setUniformRowHeights(true);
    setRootIsDecorated(false);
    setAlternatingRowColors(true);
    setDragEnabled(true);
    setSortingEnabled(true);
    setSelectionMode(QAbstractItemView::ExtendedSelection);

    // QAbstractItemView::startDrag() uses this property as the default drag action
    setDefaultDropAction(Qt::MoveAction);

    connect(this, SIGNAL(doubleClicked(QModelIndex)), SLOT(emitEntryActivated(QModelIndex)));
    connect(selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        emit entrySelectionChanged(currentEntry());
    });

    new QShortcut(Qt::CTRL | Qt::Key_F10, this, SLOT(contextMenuShortcutPressed()), nullptr, Qt::WidgetShortcut);
    new QShortcut(Qt::CTRL | Qt::SHIFT | Qt::Key_J, this, SLOT(jumpToGroupShortcut()), nullptr, Qt::WidgetShortcut);

    resetViewToDefaults();

    // Actions to toggle column visibility, each carrying the corresponding
    // column index as data
    m_columnActions = new QActionGroup(this);
    m_columnActions->setExclusive(false);
    QAction* urlAction = nullptr;
    QAction* tagsAction = nullptr;
    for (int visualIndex = 0; visualIndex < header()->count(); ++visualIndex) {
        int logicalIndex = header()->logicalIndex(visualIndex);
        auto caption = m_model->headerData(logicalIndex, Qt::Horizontal, Qt::DisplayRole);
        if (!caption.isValid()) {
            caption = m_model->headerData(logicalIndex, Qt::Horizontal, Qt::ToolTipRole);
            if (!caption.isValid()) {
                // Ignored column, skip it
                continue;
            }
        }

        auto action = m_headerMenu->addAction(caption.toString());
        action->setCheckable(true);
        action->setData(logicalIndex);
        m_columnActions->addAction(action);
        if (logicalIndex == EntryModel::Url) {
            urlAction = action;
        } else if (logicalIndex == EntryModel::Tags) {
            tagsAction = action;
        }
    }

    // Keep Tags immediately after Url and before Notes in the header menu, matching the
    // default/migrated column placement without changing logical column indices.
    if (urlAction && tagsAction) {
        const auto menuActions = m_headerMenu->actions();
        const int urlPosition = menuActions.indexOf(urlAction);
        QAction* nextAction = urlPosition >= 0 && urlPosition + 1 < menuActions.size()
                                  ? menuActions.at(urlPosition + 1)
                                  : nullptr;
        if (nextAction != tagsAction) {
            m_headerMenu->removeAction(tagsAction);
            if (nextAction) {
                m_headerMenu->insertAction(nextAction, tagsAction);
            } else {
                m_headerMenu->addAction(tagsAction);
            }
        }
    }
    connect(m_columnActions, SIGNAL(triggered(QAction*)), this, SLOT(toggleColumnVisibility(QAction*)));

    m_headerMenu->addSeparator();
    m_headerMenu->addAction(tr("Fit to window"), this, SLOT(fitColumnsToWindow()));
    m_headerMenu->addAction(tr("Fit to contents"), this, SLOT(fitColumnsToContents()));
    m_headerMenu->addSeparator();
    m_headerMenu->addAction(tr("Reset to defaults"), this, SLOT(resetViewToDefaults()));

    configureHeader();
}

void EntryView::contextMenuShortcutPressed()
{
    auto index = currentIndex();
    if (hasFocus() && index.isValid()) {
        emit customContextMenuRequested(visualRect(index).bottomLeft());
    }
}

void EntryView::sortIndicatorChanged(int logicalIndex, Qt::SortOrder order)
{
    int oldIndex = m_lastIndex;
    m_lastIndex = logicalIndex;
    Qt::SortOrder oldOrder = m_lastOrder;
    m_lastOrder = order;

    if (oldIndex == logicalIndex // same index
        && oldOrder == Qt::DescendingOrder // old order is descending
        && order == Qt::AscendingOrder) // new order is ascending
    {
        // a change from descending to ascending on the same column occurred
        // this sets the header into no sort order
        header()->setSortIndicator(-1, Qt::AscendingOrder);
        // do not emit any signals,  header()->setSortIndicator recursively calls this
        // function and the signals are emitted in the else part
    } else {
        // emit entrySelectionChanged even though the selection did not really change
        // this triggers the evaluation of the menu activation and anyway, the position
        // of the selected entry within the widget did change
        emit entrySelectionChanged(currentEntry());
        emit viewStateChanged();
    }

    header()->setSortIndicatorShown(true);
    resetFixedColumns();
}

void EntryView::keyPressEvent(QKeyEvent* event)
{
    if ((event->key() == Qt::Key_Enter || event->key() == Qt::Key_Return) && currentIndex().isValid()) {
        emitEntryActivated(currentIndex());
#ifdef Q_OS_MACOS
        // Pressing return does not emit the QTreeView::activated signal on mac os
        emit activated(currentIndex());
#endif
    }

    int last = m_model->rowCount() - 1;
    if (last > 0) {
        QAccessibleEvent accessibleEvent(this, QAccessible::PageChanged);
        if (event->key() == Qt::Key_Up && currentIndex().row() == 0) {
            QModelIndex index = m_sortModel->mapToSource(m_sortModel->index(last, 0));
            setCurrentEntry(m_model->entryFromIndex(index));
            QAccessible::updateAccessibility(&accessibleEvent);
            return;
        }

        if (event->key() == Qt::Key_Down && currentIndex().row() == last) {
            QModelIndex index = m_sortModel->mapToSource(m_sortModel->index(0, 0));
            setCurrentEntry(m_model->entryFromIndex(index));
            QAccessible::updateAccessibility(&accessibleEvent);
            return;
        }
    }

    QTreeView::keyPressEvent(event);
}

void EntryView::focusInEvent(QFocusEvent* event)
{
    emit entrySelectionChanged(currentEntry());
    QTreeView::focusInEvent(event);
}

void EntryView::displayGroup(Group* group)
{
    m_model->setGroup(group);
    header()->hideSection(EntryModel::ParentGroup);
    setFirstEntryActive();
    m_inSearchMode = false;
}

void EntryView::displaySearch(const QList<Entry*>& entries)
{
    m_model->setEntries(entries);
    header()->showSection(EntryModel::ParentGroup);

    setFirstEntryActive();

    // Reset sort column to 'Group', overrides DatabaseWidgetStateSync
    m_sortModel->sort(EntryModel::ParentGroup, Qt::AscendingOrder);
    sortByColumn(EntryModel::ParentGroup, Qt::AscendingOrder);

    m_inSearchMode = true;
}

void EntryView::setFirstEntryActive()
{
    if (m_model->rowCount() > 0) {
        QModelIndex index = m_sortModel->mapToSource(m_sortModel->index(0, 0));
        setCurrentEntry(m_model->entryFromIndex(index));
    } else {
        emit entrySelectionChanged(currentEntry());
    }
}

bool EntryView::inSearchMode()
{
    return m_inSearchMode;
}

bool EntryView::isSorted()
{
    return header()->sortIndicatorSection() != -1;
}

void EntryView::emitEntryActivated(const QModelIndex& index)
{
    Entry* entry = entryFromIndex(index);
    emit entryActivated(entry, static_cast<EntryModel::ModelColumn>(m_sortModel->mapToSource(index).column()));
}

void EntryView::setModel(QAbstractItemModel* model)
{
    Q_UNUSED(model);
    Q_ASSERT(false);
}

Entry* EntryView::currentEntry()
{
    QModelIndexList list = selectionModel()->selectedRows();
    if (list.size() == 1) {
        return m_model->entryFromIndex(m_sortModel->mapToSource(list.first()));
    } else {
        return nullptr;
    }
}

QList<Entry*> EntryView::selectedEntries()
{
    QList<Entry*> list;
    for (auto row : selectionModel()->selectedRows()) {
        list.append(m_model->entryFromIndex(m_sortModel->mapToSource(row)));
    }
    return list;
}

int EntryView::numberOfSelectedEntries()
{
    return selectionModel()->selectedRows().size();
}

void EntryView::setCurrentEntry(Entry* entry)
{
    auto index = m_model->indexFromEntry(entry);
    if (index.isValid()) {
        selectionModel()->setCurrentIndex(m_sortModel->mapFromSource(index),
                                          QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    }
}

Entry* EntryView::entryFromIndex(const QModelIndex& index)
{
    if (index.isValid()) {
        return m_model->entryFromIndex(m_sortModel->mapToSource(index));
    } else {
        return nullptr;
    }
}

QModelIndex EntryView::indexFromEntry(Entry* entry)
{
    return m_sortModel->mapFromSource(m_model->indexFromEntry(entry));
}

int EntryView::currentEntryIndex()
{
    QModelIndexList list = selectionModel()->selectedRows();
    if (list.size() == 1) {
        auto index = m_sortModel->mapToSource(list.first());
        return index.row();
    } else {
        return -1;
    }
}

/**
 * Get current view state
 */
QByteArray EntryView::viewState() const
{
    return header()->saveState();
}

/**
 * Set view state
 */
bool EntryView::setViewState(const QByteArray& state)
{
    const int currentSectionCount = header()->count();
    int savedSectionCount = 0;
    if (!readSavedSectionCount(state, savedSectionCount) || savedSectionCount > currentSectionCount) {
        // Empty, malformed or newer states cannot be restored safely; fall back to clean defaults.
        resetHeaderToDefaults();
        return false;
    }

    if (savedSectionCount < currentSectionCount) {
        if (!migrateHeaderState(state, savedSectionCount)) {
            resetHeaderToDefaults();
            return false;
        }
        return true;
    }

    // Reset to unsorted first (https://bugreports.qt.io/browse/QTBUG-86694)
    header()->setSortIndicator(-1, Qt::AscendingOrder);
    bool status = header()->restoreState(state);
    if (!status) {
        resetHeaderToDefaults();
        return false;
    }
    resetFixedColumns();
    m_columnsNeedRelayout = false;
    onHeaderChanged();
    return status;
}

void EntryView::configureHeader()
{
    auto* headerView = header();
    headerView->setDefaultSectionSize(100);
    headerView->setStretchLastSection(false);
    headerView->setContextMenuPolicy(Qt::CustomContextMenu);

    connect(headerView, SIGNAL(customContextMenuRequested(QPoint)), SLOT(showHeaderMenu(QPoint)));
    connect(headerView, SIGNAL(sectionCountChanged(int, int)), SIGNAL(viewStateChanged()));
    connect(headerView, SIGNAL(sectionMoved(int, int, int)), SIGNAL(viewStateChanged()));
    connect(headerView, SIGNAL(sectionResized(int, int, int)), SIGNAL(viewStateChanged()));
    connect(headerView,
            SIGNAL(sortIndicatorChanged(int, Qt::SortOrder)),
            SLOT(sortIndicatorChanged(int, Qt::SortOrder)));
}

void EntryView::recreateHeader()
{
    auto* oldHeader = header();
    const auto alignment = oldHeader ? oldHeader->defaultAlignment() : (Qt::AlignLeft | Qt::AlignVCenter);
    auto* newHeader = new QHeaderView(Qt::Horizontal, this);
    newHeader->setDefaultAlignment(alignment);
    newHeader->setSectionsMovable(true);
    // Install an unsorted indicator before QTreeView::setSortingEnabled() runs on the new header.
    newHeader->setSortIndicator(-1, Qt::AscendingOrder);

    m_lastIndex = -1;
    m_lastOrder = Qt::AscendingOrder;
    QTreeView::setHeader(newHeader);
    configureHeader();
}

void EntryView::resetHeaderToDefaults()
{
    recreateHeader();
    resetViewToDefaults();
    resetFixedColumns();
    m_columnsNeedRelayout = true;
}

bool EntryView::applyDecodedHeaderState(QHeaderView& decodedHeader, int decodedSectionCount)
{
    if (decodedSectionCount <= 0 || decodedSectionCount > header()->count()) {
        return false;
    }

    // Force pending auto-resize layout before reading section widths and modes.
    decodedHeader.length();

    QList<int> visualToLogical;
    QList<int> widths;
    QList<QHeaderView::ResizeMode> modes;
    QList<bool> hidden;
    QBitArray seen(decodedSectionCount);
    for (int visual = 0; visual < decodedSectionCount; ++visual) {
        const int logical = decodedHeader.logicalIndex(visual);
        if (logical < 0 || logical >= decodedSectionCount || seen.testBit(logical)) {
            return false;
        }
        seen.setBit(logical);
        visualToLogical.append(logical);
    }

    int sortSection = decodedHeader.sortIndicatorSection();
    const Qt::SortOrder sortOrder = decodedHeader.sortIndicatorOrder();
    for (int logical = 0; logical < decodedSectionCount; ++logical) {
        const bool sectionHidden = decodedHeader.isSectionHidden(logical);
        if (sectionHidden) {
            decodedHeader.showSection(logical);
        }
        widths.append(decodedHeader.sectionSize(logical));
        modes.append(decodedHeader.sectionResizeMode(logical));
        hidden.append(sectionHidden);
        if (sectionHidden) {
            decodedHeader.hideSection(logical);
        }
    }

    recreateHeader();
    auto* headerView = header();
    headerView->setMinimumSectionSize(1);

    for (int visual = 0; visual < decodedSectionCount; ++visual) {
        const int logical = visualToLogical.at(visual);
        const int currentVisual = headerView->visualIndex(logical);
        if (currentVisual != visual) {
            headerView->moveSection(currentVisual, visual);
        }
    }

    for (int logical = 0; logical < decodedSectionCount; ++logical) {
        headerView->setSectionResizeMode(logical, modes.at(logical));
        if (widths.at(logical) > 0) {
            headerView->resizeSection(logical, widths.at(logical));
        }
        headerView->setSectionHidden(logical, hidden.at(logical));
    }

    // Columns absent from the saved state are hidden by default. A newly introduced Tags
    // column is placed right after Url in the saved visual order (falling back to the end
    // if Url itself is absent), with a moderate width so showing it makes it visible.
    // For a current-schema state this loop is empty, so Tags keeps its saved visibility,
    // position and width.
    const bool tagsAppended = decodedSectionCount <= EntryModel::Tags && EntryModel::Tags < headerView->count();
    for (int logical = decodedSectionCount; logical < headerView->count(); ++logical) {
        headerView->hideSection(logical);
    }
    if (tagsAppended) {
        if (EntryModel::Url < decodedSectionCount) {
            const int urlVisual = headerView->visualIndex(EntryModel::Url);
            const int tagsVisual = headerView->visualIndex(EntryModel::Tags);
            if (urlVisual >= 0 && tagsVisual >= 0) {
                headerView->moveSection(tagsVisual, urlVisual + 1);
            }
        }
        headerView->resizeSection(EntryModel::Tags, DEFAULT_TAGS_SECTION_SIZE);
    }

    if (sortSection >= 0 && sortSection < decodedSectionCount) {
        headerView->setSortIndicator(sortSection, sortOrder);
    }

    resetFixedColumns();
    m_columnsNeedRelayout = false;
    onHeaderChanged();
    headerView->length();
    return true;
}

bool EntryView::migrateHeaderState(const QByteArray& state, int savedSectionCount)
{
    if (savedSectionCount <= 0 || savedSectionCount >= header()->count()) {
        return false;
    }

    // QHeaderViewPrivate::read() appends missing sections when restoring an older state with
    // fewer sections than the model, but it fails to update length and section positions for
    // the appended sections. Decode the saved state against a matching temporary header,
    // then apply the compatible layout to a freshly created header for the current model.
    QHeaderView decodedHeader(Qt::Horizontal);
    QStandardItemModel decodedModel(0, savedSectionCount, &decodedHeader);
    decodedHeader.setModel(&decodedModel);
    decodedHeader.setStretchLastSection(false);
    decodedHeader.setSectionsMovable(true);
    if (!decodedHeader.restoreState(state)) {
        return false;
    }

    return applyDecodedHeaderState(decodedHeader, savedSectionCount);
}

/**
 * Sync checkable menu actions to current state and display header context
 * menu at specified position
 */
void EntryView::showHeaderMenu(const QPoint& position)
{
    const QList<QAction*> actions = m_columnActions->actions();
    for (auto& action : actions) {
        Q_ASSERT(static_cast<QMetaType::Type>(action->data().type()) == QMetaType::Int);
        if (static_cast<QMetaType::Type>(action->data().type()) != QMetaType::Int) {
            continue;
        }
        int columnIndex = action->data().toInt();
        action->setChecked(!isColumnHidden(columnIndex));
    }
    actions[EntryModel::ParentGroup]->setVisible(inSearchMode());

    m_headerMenu->popup(mapToGlobal(position));
}

/**
 * Toggle visibility of column referenced by triggering action
 */
void EntryView::toggleColumnVisibility(QAction* action)
{
    // Verify action carries a column index as data. Since QVariant.toInt()
    // below will accept anything that's interpretable as int, perform a type
    // check here to make sure data actually IS int
    Q_ASSERT(static_cast<QMetaType::Type>(action->data().type()) == QMetaType::Int);
    if (static_cast<QMetaType::Type>(action->data().type()) != QMetaType::Int) {
        return;
    }

    // Toggle column visibility. Visible columns will only be hidden if at
    // least one visible column remains, as the table header will disappear
    // entirely when all columns are hidden
    int columnIndex = action->data().toInt();
    if (columnIndex == EntryModel::Color) {
        m_model->setBackgroundColorVisible(!action->isChecked());
    }
    if (action->isChecked()) {
        header()->showSection(columnIndex);
        if (header()->sectionSize(columnIndex) == 0) {
            header()->resizeSection(columnIndex, header()->defaultSectionSize());
        }
        resetFixedColumns();
        return;
    }
    if ((header()->count() - header()->hiddenSectionCount()) > 1) {
        header()->hideSection(columnIndex);
        return;
    }
    action->setChecked(true);
}

/**
 * Resize columns to fit all visible columns within the available space
 *
 * NOTE:
 * If EntryView::resizeEvent() is overridden at some point in the future,
 * its implementation MUST call the corresponding parent method using
 * 'QTreeView::resizeEvent(event)'. Without this, fitting to window will
 * be broken and/or work unreliably (stumbled upon during testing)
 *
 * NOTE:
 * Testing showed that it is absolutely necessary to emit signal 'viewState
 * Changed' here. Without this, an incomplete view state might get saved by
 * 'DatabaseWidgetStateSync' (e.g. only some columns resized)
 */
void EntryView::fitColumnsToWindow()
{
    header()->setSectionResizeMode(QHeaderView::Stretch);
    resetFixedColumns();
    QCoreApplication::processEvents();
    header()->setSectionResizeMode(QHeaderView::Interactive);
    resetFixedColumns();
    emit viewStateChanged();
}

/**
 * Resize columns to fit current table contents, i.e. make all contents
 * entirely visible
 */
void EntryView::fitColumnsToContents()
{
    header()->setSectionResizeMode(QHeaderView::ResizeToContents);
    resetFixedColumns();
    QCoreApplication::processEvents();
    header()->setSectionResizeMode(QHeaderView::Interactive);
    resetFixedColumns();
    emit viewStateChanged();
}

/**
 * Mark icon-only columns as fixed and resize them to icon-only section size
 */
void EntryView::resetFixedColumns()
{
    for (const auto& col : {EntryModel::Paperclip, EntryModel::Totp, EntryModel::PasswordStrength}) {
        if (!isColumnHidden(col)) {
            header()->setSectionResizeMode(col, QHeaderView::Fixed);

            // Increase column width, if sorting, to accommodate icon and arrow
            auto width = ICON_ONLY_SECTION_SIZE;
            if (header()->sortIndicatorSection() == col
                && config()->get(Config::GUI_ApplicationTheme).toString() != "classic") {
                width += 18;
            }
            header()->resizeSection(col, width);
        }
    }
    header()->setMinimumSectionSize(1);
    header()->resizeSection(EntryModel::Color, ICON_ONLY_SECTION_SIZE);
}

/**
 * Reset item view to defaults.
 */
void EntryView::resetViewToDefaults()
{
    // Reduce number of columns that are shown by default
    if (m_inSearchMode) {
        header()->showSection(EntryModel::ParentGroup);
    } else {
        header()->hideSection(EntryModel::ParentGroup);
    }
    header()->showSection(EntryModel::Title);
    header()->showSection(EntryModel::Username);
    header()->showSection(EntryModel::Url);
    header()->showSection(EntryModel::Notes);
    header()->showSection(EntryModel::Modified);
    header()->showSection(EntryModel::Paperclip);
    header()->showSection(EntryModel::Totp);

    header()->hideSection(EntryModel::Password);
    header()->hideSection(EntryModel::Expires);
    header()->hideSection(EntryModel::Created);
    header()->hideSection(EntryModel::Attachments);
    header()->hideSection(EntryModel::Size);
    header()->hideSection(EntryModel::PasswordStrength);
    header()->hideSection(EntryModel::Color);
    header()->hideSection(EntryModel::ParentGroupPath);
    header()->hideSection(EntryModel::Tags);
    onHeaderChanged();

    // Reset column order to logical indices
    for (int i = 0; i < header()->count(); ++i) {
        header()->moveSection(header()->visualIndex(i), i);
    }

    // Reorder some columns
    header()->moveSection(header()->visualIndex(EntryModel::Paperclip), 1);
    header()->moveSection(header()->visualIndex(EntryModel::Totp), 2);

    // Place hidden Tags right after Url (same order as the entry edit form) with a moderate
    // width so showing it from the header menu makes it visible without excessive scrolling.
    header()->moveSection(header()->visualIndex(EntryModel::Tags), header()->visualIndex(EntryModel::Url) + 1);
    header()->resizeSection(EntryModel::Tags, DEFAULT_TAGS_SECTION_SIZE);

    // Sort by title or group (depending on the mode)
    m_sortModel->sort(EntryModel::Title, Qt::AscendingOrder);
    sortByColumn(EntryModel::Title, Qt::AscendingOrder);

    if (m_inSearchMode) {
        m_sortModel->sort(EntryModel::ParentGroup, Qt::AscendingOrder);
        sortByColumn(EntryModel::ParentGroup, Qt::AscendingOrder);
    }

    // The following call only relayouts reliably if the widget has been shown
    // already, so only do it if the widget is visible and let showEvent() handle
    // the initial default layout.
    if (isVisible()) {
        fitColumnsToWindow();
    }
}

void EntryView::onHeaderChanged()
{
    m_model->setBackgroundColorVisible(isColumnHidden(EntryModel::Color));
    // Force hide accessed column
    header()->hideSection(EntryModel::Accessed);
}

void EntryView::showEvent(QShowEvent* event)
{
    QTreeView::showEvent(event);

    // Check if header columns need to be resized to sensible defaults.
    // This is only needed if no previous view state has been loaded.
    if (m_columnsNeedRelayout) {
        fitColumnsToWindow();
        m_columnsNeedRelayout = false;
    }
}

void EntryView::startDrag(Qt::DropActions supportedActions)
{
    auto selectedIndexes = selectionModel()->selectedRows(EntryModel::Title);
    if (selectedIndexes.isEmpty()) {
        return;
    }

    // Create a mime data object for the selected rows
    auto mimeData = m_sortModel->mimeData(selectedIndexes);
    if (!mimeData) {
        return;
    }

    // Create a temporary list widget to display the dragged items
    int i = 0;
    QListWidget listWidget;
    for (auto& index : selectedIndexes) {
        if (++i > 4) {
            int remaining = selectedIndexes.size() - i + 1;
            listWidget.addItem(tr("+ %1 entry(s)...", "", remaining).arg(remaining));
            break;
        }

        QIcon icon;
        icon.addPixmap(m_sortModel->data(index, Qt::DecorationRole).value<QPixmap>());

        auto item = new QListWidgetItem;
        item->setText(m_sortModel->data(index, Qt::DisplayRole).toString());
        item->setIcon(icon);
        listWidget.addItem(item);
    }

    listWidget.setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    listWidget.setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    listWidget.setStyleSheet("QListWidget { background-color: palette(highlight); border: 1px solid palette(dark); "
                             "padding: 4px; color: palette(highlighted-text); }");
    auto width = listWidget.sizeHintForColumn(0) + 2 * listWidget.frameWidth();
    auto height = listWidget.sizeHintForRow(0) * listWidget.count() + 2 * listWidget.frameWidth();
    listWidget.setFixedWidth(width);
    listWidget.setFixedHeight(height);

    // Grab the screen pixel ratio where the window resides
    // TODO: Use direct call to screen() when moving to Qt 6
    auto screen = QGuiApplication::screenAt(window()->geometry().center());
    if (!screen) {
        screen = QGuiApplication::primaryScreen();
    }

    auto pixelRatio = screen->devicePixelRatio();

    // Render the list widget to a pixmap
    QPixmap pixmap(QSize(width, height) * pixelRatio);
    pixmap.fill(Qt::transparent);
    pixmap.setDevicePixelRatio(pixelRatio);
    listWidget.render(&pixmap);

    // Create a drag object and start the drag
    auto drag = new QDrag(this);
    drag->setMimeData(mimeData);
    drag->setPixmap(pixmap);
    drag->exec(supportedActions, defaultDropAction());
}

bool EntryView::isColumnHidden(int logicalIndex)
{
    return header()->isSectionHidden(logicalIndex) || header()->sectionSize(logicalIndex) == 0;
}

void EntryView::jumpToGroupShortcut()
{
    // Only allow jump to group in search mode
    if (!inSearchMode()) {
        return;
    }

    auto entry = currentEntry();
    if (entry) {
        // Emit the entryActivated signal with ParentGroup column to trigger jump to group
        emit entryActivated(entry, EntryModel::ParentGroup);
    }
}
