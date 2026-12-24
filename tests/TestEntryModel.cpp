/*
 *  Copyright (C) 2026 KeePassXC Team <team@keepassxc.org>
 *  Copyright (C) 2010 Felix Geyer <debfx@fobos.de>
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

#include "TestEntryModel.h"

#include <QAction>
#include <QHeaderView>
#include <QMenu>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>
#include <QVector>

#include "core/Config.h"
#include "core/Entry.h"
#include "core/Group.h"
#include "crypto/Crypto.h"
#include "gui/DatabaseIcons.h"
#include "gui/IconModels.h"
#include "gui/SortFilterHideProxyModel.h"
#include "gui/entry/AutoTypeAssociationsModel.h"
#include "gui/entry/EntryAttachmentsModel.h"
#include "gui/entry/EntryAttributesModel.h"
#include "gui/entry/EntryModel.h"
#include "gui/entry/EntryView.h"
#include "modeltest.h"
#include "util/TemporaryFile.h"

const auto restoreDefaultLocale = qScopeGuard([prior = QLocale::c()] { QLocale::setDefault(prior); });

namespace
{
QByteArray makeHeaderState(int columns, bool legacyLayout)
{
    QHeaderView header(Qt::Horizontal);
    QStandardItemModel model(0, columns, &header);
    header.setModel(&model);
    header.setStretchLastSection(false);
    header.setSectionsMovable(true);
    header.setSectionsClickable(true);
    header.setSortIndicatorShown(true);
    header.setDefaultSectionSize(100);

    if (legacyLayout) {
        for (int column = 0; column < columns; ++column) {
            header.resizeSection(column, 50 + column * 9);
        }
        header.setSectionResizeMode(EntryModel::Title, QHeaderView::Fixed);
        header.hideSection(EntryModel::Password);
        header.hideSection(EntryModel::Expires);
        header.moveSection(header.visualIndex(EntryModel::ParentGroupPath), 0);
        header.moveSection(header.visualIndex(EntryModel::Url), 2);
        header.setSortIndicator(EntryModel::Modified, Qt::DescendingOrder);
    } else {
        for (int column = 0; column < columns; ++column) {
            if (column == EntryModel::Paperclip || column == EntryModel::Totp
                || column == EntryModel::PasswordStrength || column == EntryModel::Color) {
                header.setSectionResizeMode(column, QHeaderView::Fixed);
                header.resizeSection(column, 26);
            } else {
                header.resizeSection(column, 70 + column * 3);
            }
        }
        header.resizeSection(EntryModel::Tags, 211);
        header.hideSection(EntryModel::Notes);
        header.moveSection(header.visualIndex(EntryModel::Tags), 2);
        header.setSortIndicator(EntryModel::Url, Qt::AscendingOrder);
    }

    return header.saveState();
}

QByteArray makeAutoResizeHeaderState()
{
    QHeaderView header(Qt::Horizontal);
    QStandardItemModel model(0, 18, &header);
    header.setModel(&model);
    header.setStretchLastSection(false);
    header.setSectionsMovable(true);
    header.setSectionsClickable(true);
    header.setSortIndicatorShown(true);
    header.setDefaultSectionSize(100);
    header.setMinimumSectionSize(1);

    for (int column = 0; column < 18; ++column) {
        header.resizeSection(column, 80 + column * 2);
    }
    header.setSectionResizeMode(EntryModel::Paperclip, QHeaderView::Fixed);
    header.resizeSection(EntryModel::Paperclip, 26);
    header.setSectionResizeMode(EntryModel::Url, QHeaderView::ResizeToContents);
    header.setSectionResizeMode(EntryModel::Notes, QHeaderView::Stretch);
    header.resizeSection(EntryModel::Tags, 123);
    header.moveSection(header.visualIndex(EntryModel::Tags), 3);
    header.hideSection(EntryModel::Created);
    header.setSortIndicator(EntryModel::Modified, Qt::DescendingOrder);
    QCoreApplication::processEvents();
    return header.saveState();
}

bool isHeaderGeometryConsistent(QHeaderView* header)
{
    if (!header || header->count() <= 0) {
        return false;
    }

    const int count = header->count();
    QVector<bool> seen(count, false);
    int expectedPosition = 0;
    for (int visual = 0; visual < count; ++visual) {
        const int logical = header->logicalIndex(visual);
        if (logical < 0 || logical >= count || seen.at(logical)) {
            return false;
        }
        seen[logical] = true;
        if (header->isSectionHidden(logical)) {
            continue;
        }
        if (header->sectionPosition(logical) != expectedPosition) {
            return false;
        }
        expectedPosition += header->sectionSize(logical);
    }
    return header->length() == expectedPosition;
}

QMenu* findHeaderMenu(EntryView& view)
{
    for (auto* menu : view.findChildren<QMenu*>()) {
        for (auto* action : menu->actions()) {
            if (action->data().type() == QMetaType::Int && action->data().toInt() == EntryModel::Tags) {
                return menu;
            }
        }
    }
    return nullptr;
}

QAction* findHeaderMenuColumnAction(QMenu* menu, int column)
{
    if (!menu) {
        return nullptr;
    }
    for (auto* action : menu->actions()) {
        if (action->data().type() == QMetaType::Int && action->data().toInt() == column) {
            return action;
        }
    }
    return nullptr;
}

void syncHeaderMenu(EntryView& view)
{
    QMetaObject::invokeMethod(&view, "showHeaderMenu", Q_ARG(QPoint, QPoint(0, 0)));
    for (auto* menu : view.findChildren<QMenu*>()) {
        menu->hide();
    }
}
} // namespace

QTEST_MAIN(TestEntryModel)

void TestEntryModel::initTestCase()
{
    QLocale::setDefault(QLocale::c());
    qRegisterMetaType<QModelIndex>("QModelIndex");
    QVERIFY(Crypto::init());
    Config::createConfigFromFile(TemporaryFile::createTempConfigFile(), {});
}

void TestEntryModel::test()
{
    auto group1 = new Group();
    auto group2 = new Group();

    auto entry1 = new Entry();
    entry1->setGroup(group1);
    entry1->setTitle("testTitle1");

    auto entry2 = new Entry();
    entry2->setGroup(group1);
    entry2->setTitle("testTitle2");

    auto model = new EntryModel(this);

    QSignalSpy spyAboutToBeMoved(model, SIGNAL(rowsAboutToBeMoved(QModelIndex, int, int, QModelIndex, int)));
    QSignalSpy spyMoved(model, SIGNAL(rowsMoved(QModelIndex, int, int, QModelIndex, int)));

    auto modelTest = new ModelTest(model, this);

    model->setGroup(group1);

    QCOMPARE(model->rowCount(), 2);

    QSignalSpy spyDataChanged(model, SIGNAL(dataChanged(QModelIndex, QModelIndex)));
    entry1->setTitle("changed");
    QCOMPARE(spyDataChanged.count(), 1);

    QModelIndex index1 = model->index(0, 1);
    QModelIndex index2 = model->index(1, 1);

    QCOMPARE(model->data(index1).toString(), entry1->title());
    QCOMPARE(model->data(index2).toString(), entry2->title());

    QSignalSpy spyAboutToAdd(model, SIGNAL(rowsAboutToBeInserted(QModelIndex, int, int)));
    QSignalSpy spyAdded(model, SIGNAL(rowsInserted(QModelIndex, int, int)));
    QSignalSpy spyAboutToRemove(model, SIGNAL(rowsAboutToBeRemoved(QModelIndex, int, int)));
    QSignalSpy spyRemoved(model, SIGNAL(rowsRemoved(QModelIndex, int, int)));

    auto entry3 = new Entry();
    entry3->setGroup(group1);

    QCOMPARE(spyAboutToBeMoved.count(), 0);
    QCOMPARE(spyMoved.count(), 0);

    entry1->moveDown();
    QCOMPARE(spyAboutToBeMoved.count(), 1);
    QCOMPARE(spyMoved.count(), 1);

    entry1->moveDown();
    QCOMPARE(spyAboutToBeMoved.count(), 2);
    QCOMPARE(spyMoved.count(), 2);

    entry1->moveDown();
    QCOMPARE(spyAboutToBeMoved.count(), 2);
    QCOMPARE(spyMoved.count(), 2);

    entry3->moveUp();
    QCOMPARE(spyAboutToBeMoved.count(), 3);
    QCOMPARE(spyMoved.count(), 3);

    entry3->moveUp();
    QCOMPARE(spyAboutToBeMoved.count(), 3);
    QCOMPARE(spyMoved.count(), 3);

    QCOMPARE(spyAboutToAdd.count(), 1);
    QCOMPARE(spyAdded.count(), 1);
    QCOMPARE(spyAboutToRemove.count(), 0);
    QCOMPARE(spyRemoved.count(), 0);

    entry2->setGroup(group2);

    QCOMPARE(spyAboutToAdd.count(), 1);
    QCOMPARE(spyAdded.count(), 1);
    QCOMPARE(spyAboutToRemove.count(), 1);
    QCOMPARE(spyRemoved.count(), 1);

    QSignalSpy spyReset(model, SIGNAL(modelReset()));
    model->setGroup(group2);
    QCOMPARE(spyReset.count(), 1);

    delete group1;
    delete group2;

    delete modelTest;
    delete model;
}

void TestEntryModel::testAttachmentsModel()
{
    auto entryAttachments = new EntryAttachments(this);

    auto model = new EntryAttachmentsModel(this);
    auto modelTest = new ModelTest(model, this);

    QCOMPARE(model->rowCount(), 0);
    model->setEntryAttachments(entryAttachments);
    QCOMPARE(model->rowCount(), 0);

    QSignalSpy spyDataChanged(model, SIGNAL(dataChanged(QModelIndex, QModelIndex)));
    QSignalSpy spyAboutToAdd(model, SIGNAL(rowsAboutToBeInserted(QModelIndex, int, int)));
    QSignalSpy spyAdded(model, SIGNAL(rowsInserted(QModelIndex, int, int)));
    QSignalSpy spyAboutToRemove(model, SIGNAL(rowsAboutToBeRemoved(QModelIndex, int, int)));
    QSignalSpy spyRemoved(model, SIGNAL(rowsRemoved(QModelIndex, int, int)));

    entryAttachments->set("first", QByteArray("123"));

    entryAttachments->set("2nd", QByteArray("456"));
    entryAttachments->set("2nd", QByteArray("7890"));

    const int firstRow = 0;
    QCOMPARE(model->data(model->index(firstRow, EntryAttachmentsModel::NameColumn)).toString(), QString("2nd"));
    QCOMPARE(model->data(model->index(firstRow, EntryAttachmentsModel::SizeColumn), Qt::EditRole).toInt(), 4);

    entryAttachments->remove("first");

    QCOMPARE(spyDataChanged.count(), 1);
    QCOMPARE(spyAboutToAdd.count(), 2);
    QCOMPARE(spyAdded.count(), 2);
    QCOMPARE(spyAboutToRemove.count(), 1);
    QCOMPARE(spyRemoved.count(), 1);

    QSignalSpy spyReset(model, SIGNAL(modelReset()));
    entryAttachments->clear();
    model->setEntryAttachments(nullptr);
    QCOMPARE(spyReset.count(), 2);
    QCOMPARE(model->rowCount(), 0);

    delete modelTest;
    delete model;
    delete entryAttachments;
}

void TestEntryModel::testAttributesModel()
{
    auto entryAttributes = new EntryAttributes(this);

    auto model = new EntryAttributesModel(this);
    auto modelTest = new ModelTest(model, this);

    QCOMPARE(model->rowCount(), 0);
    model->setEntryAttributes(entryAttributes);
    QCOMPARE(model->rowCount(), 0);

    QSignalSpy spyDataChanged(model, SIGNAL(dataChanged(QModelIndex, QModelIndex)));
    QSignalSpy spyAboutToAdd(model, SIGNAL(rowsAboutToBeInserted(QModelIndex, int, int)));
    QSignalSpy spyAdded(model, SIGNAL(rowsInserted(QModelIndex, int, int)));
    QSignalSpy spyAboutToRemove(model, SIGNAL(rowsAboutToBeRemoved(QModelIndex, int, int)));
    QSignalSpy spyRemoved(model, SIGNAL(rowsRemoved(QModelIndex, int, int)));

    entryAttributes->set("first", "123");

    entryAttributes->set("2nd", "456");
    entryAttributes->set("2nd", "789");

    QCOMPARE(model->data(model->index(0, 0)).toString(), QString("2nd"));

    entryAttributes->remove("first");

    // make sure these don't generate messages
    entryAttributes->set("Title", "test");
    entryAttributes->set("UserName", "test");
    entryAttributes->set("Password", "test");
    entryAttributes->set("URL", "test");
    entryAttributes->set("Notes", "test");

    QCOMPARE(spyDataChanged.count(), 1);
    QCOMPARE(spyAboutToAdd.count(), 2);
    QCOMPARE(spyAdded.count(), 2);
    QCOMPARE(spyAboutToRemove.count(), 1);
    QCOMPARE(spyRemoved.count(), 1);

    // test attribute protection
    QString value = entryAttributes->value("2nd");
    entryAttributes->set("2nd", value, true);
    QVERIFY(entryAttributes->isProtected("2nd"));
    QCOMPARE(entryAttributes->value("2nd"), value);
    entryAttributes->clear();

    // test attribute sorting (ASCII)
    entryAttributes->set("Test1", "1");
    entryAttributes->set("Test2", "2");
    entryAttributes->set("Test11", "11");
    QCOMPARE(model->rowCount(), 3);
    QCOMPARE(model->data(model->index(0, 0)).toString(), QString("Test1"));
    QCOMPARE(model->data(model->index(1, 0)).toString(), QString("Test11"));
    QCOMPARE(model->data(model->index(2, 0)).toString(), QString("Test2"));

    QSignalSpy spyReset(model, SIGNAL(modelReset()));
    entryAttributes->clear();
    model->setEntryAttributes(nullptr);
    QCOMPARE(spyReset.count(), 2);
    QCOMPARE(model->rowCount(), 0);

    delete modelTest;
    delete model;
}

void TestEntryModel::testDefaultIconModel()
{
    auto model = new DefaultIconModel(this);
    auto modelTest = new ModelTest(model, this);

    QCOMPARE(model->rowCount(), databaseIcons()->count());

    delete modelTest;
    delete model;
}

void TestEntryModel::testCustomIconModel()
{
    auto model = new CustomIconModel(this);
    auto modelTest = new ModelTest(model, this);

    QCOMPARE(model->rowCount(), 0);

    QHash<QUuid, QPixmap> icons;
    QList<QUuid> iconsOrder;

    QUuid iconUuid = QUuid::fromRfc4122(QByteArray(16, '2'));
    icons.insert(iconUuid, QPixmap());
    iconsOrder << iconUuid;

    QUuid iconUuid2 = QUuid::fromRfc4122(QByteArray(16, '1'));
    icons.insert(iconUuid2, QPixmap());
    iconsOrder << iconUuid2;

    model->setIcons(icons, iconsOrder);
    QCOMPARE(model->uuidFromIndex(model->index(0, 0)), iconUuid);
    QCOMPARE(model->uuidFromIndex(model->index(1, 0)), iconUuid2);

    delete modelTest;
    delete model;
}

void TestEntryModel::testAutoTypeAssociationsModel()
{
    auto model = new AutoTypeAssociationsModel(this);
    auto modelTest = new ModelTest(model, this);

    QCOMPARE(model->rowCount(), 0);

    auto associations = new AutoTypeAssociations(this);
    model->setAutoTypeAssociations(associations);

    QCOMPARE(model->rowCount(), 0);

    AutoTypeAssociations::Association assoc;
    assoc.window = "1";
    assoc.sequence = "2";
    associations->add(assoc);

    QCOMPARE(model->rowCount(), 1);
    QCOMPARE(model->data(model->index(0, 0)).toString(), QString("1"));
    QCOMPARE(model->data(model->index(0, 1)).toString(), QString("2"));

    assoc.window = "3";
    assoc.sequence = "4";
    associations->update(0, assoc);
    QCOMPARE(model->data(model->index(0, 0)).toString(), QString("3"));
    QCOMPARE(model->data(model->index(0, 1)).toString(), QString("4"));

    associations->add(assoc);
    associations->remove(0);
    QCOMPARE(model->rowCount(), 1);

    delete modelTest;
    delete model;
    delete associations;
}

void TestEntryModel::testProxyModel()
{
    auto modelSource = new EntryModel(this);
    auto modelProxy = new SortFilterHideProxyModel(this);
    modelProxy->setSourceModel(modelSource);

    auto modelTest = new ModelTest(modelProxy, this);

    auto db = new Database();
    auto entry = new Entry();
    entry->setTitle("Test Title");
    entry->setGroup(db->rootGroup());

    modelSource->setGroup(db->rootGroup());

    // Test hiding and showing a column
    auto columnCount = modelProxy->columnCount();
    QSignalSpy spyColumnRemove(modelProxy, SIGNAL(columnsAboutToBeRemoved(QModelIndex, int, int)));
    modelProxy->hideColumn(0, true);
    QCOMPARE(modelProxy->columnCount(), columnCount - 1);
    QVERIFY(!spyColumnRemove.isEmpty());

    int oldSpyColumnRemoveSize = spyColumnRemove.size();
    modelProxy->hideColumn(0, true);
    QCOMPARE(spyColumnRemove.size(), oldSpyColumnRemoveSize);

    modelProxy->hideColumn(100, true);
    QCOMPARE(spyColumnRemove.size(), oldSpyColumnRemoveSize);

    QList<Entry*> entryList;
    entryList << entry;
    modelSource->setEntries(entryList);

    QSignalSpy spyColumnInsert(modelProxy, SIGNAL(columnsAboutToBeInserted(QModelIndex, int, int)));
    modelProxy->hideColumn(0, false);
    QCOMPARE(modelProxy->columnCount(), columnCount);
    QVERIFY(!spyColumnInsert.isEmpty());

    int oldSpyColumnInsertSize = spyColumnInsert.size();
    modelProxy->hideColumn(0, false);
    QCOMPARE(spyColumnInsert.size(), oldSpyColumnInsertSize);

    delete modelTest;
    delete modelProxy;
    delete modelSource;
    delete db;
}

void TestEntryModel::testDatabaseDelete()
{
    auto model = new EntryModel(this);
    auto modelTest = new ModelTest(model, this);

    auto db1 = new Database();
    auto group1 = new Group();
    group1->setParent(db1->rootGroup());

    auto entry1 = new Entry();
    entry1->setGroup(group1);

    auto db2 = new Database();
    auto entry2 = new Entry();
    entry2->setGroup(db2->rootGroup());

    model->setEntries(QList<Entry*>() << entry1 << entry2);

    QCOMPARE(model->rowCount(), 2);

    delete db1;
    QCOMPARE(model->rowCount(), 1);

    delete entry2;
    QCOMPARE(model->rowCount(), 0);

    delete db2;
    delete modelTest;
    delete model;
}

void TestEntryModel::testTagsColumn()
{
    auto group = new Group();

    auto taggedEntry = new Entry();
    taggedEntry->setGroup(group);
    taggedEntry->setTags("tag1, tag2");

    auto untaggedEntry = new Entry();
    untaggedEntry->setGroup(group);

    auto model = new EntryModel(this);
    model->setGroup(group);

    QCOMPARE(model->columnCount(), 18);
    QCOMPARE(model->headerData(EntryModel::Tags, Qt::Horizontal, Qt::DisplayRole).toString(), QString("Tags"));
    QCOMPARE(model->headerData(EntryModel::Tags, Qt::Horizontal, Qt::ToolTipRole).toString(), QString("Entry tags"));

    const QString expectedTags = taggedEntry->tagList().join(", ");
    QCOMPARE(expectedTags, QString("tag1, tag2"));

    const QModelIndex taggedIndex = model->index(0, EntryModel::Tags);
    QCOMPARE(model->data(taggedIndex, Qt::DisplayRole).toString(), expectedTags);
    QCOMPARE(model->data(taggedIndex, Qt::ToolTipRole).toString(), expectedTags);

    const QModelIndex untaggedIndex = model->index(1, EntryModel::Tags);
    QVERIFY(model->data(untaggedIndex, Qt::DisplayRole).toString().isEmpty());
    QVERIFY(model->data(untaggedIndex, Qt::ToolTipRole).toString().isEmpty());

    delete group;
    delete model;
}

void TestEntryModel::testDefaultTagsPlacement()
{
    EntryView view;
    view.resize(1200, 400);
    auto* header = view.header();

    QVERIFY(header->isSectionHidden(EntryModel::Tags));
    QCOMPARE(header->visualIndex(EntryModel::Tags), header->visualIndex(EntryModel::Url) + 1);
    QVERIFY(header->visualIndex(EntryModel::Tags) < header->visualIndex(EntryModel::Notes));
    QCOMPARE(header->visualIndex(EntryModel::Paperclip), 1);
    QCOMPARE(header->visualIndex(EntryModel::Totp), 2);

    // Reset must restore Tags placement and width even after the user moved, resized and showed it.
    header->showSection(EntryModel::Tags);
    header->moveSection(header->visualIndex(EntryModel::Tags), header->count() - 1);
    header->resizeSection(EntryModel::Tags, 333);
    QVERIFY(QMetaObject::invokeMethod(&view, "resetViewToDefaults"));
    QVERIFY(header->isSectionHidden(EntryModel::Tags));
    QCOMPARE(header->visualIndex(EntryModel::Tags), header->visualIndex(EntryModel::Url) + 1);
    QVERIFY(header->visualIndex(EntryModel::Tags) < header->visualIndex(EntryModel::Notes));
    QCOMPARE(header->visualIndex(EntryModel::Paperclip), 1);
    QCOMPARE(header->visualIndex(EntryModel::Totp), 2);

    view.show();
    QCoreApplication::processEvents();
    header->showSection(EntryModel::Tags);
    QCoreApplication::processEvents();

    QVERIFY(!header->isSectionHidden(EntryModel::Tags));
    QCOMPARE(header->visualIndex(EntryModel::Tags), header->visualIndex(EntryModel::Url) + 1);
    QVERIFY(header->visualIndex(EntryModel::Tags) < header->visualIndex(EntryModel::Notes));
    QCOMPARE(header->sectionSize(EntryModel::Tags), 140);
    QVERIFY(isHeaderGeometryConsistent(header));
    const int tagsCenter = header->sectionPosition(EntryModel::Tags) + header->sectionSize(EntryModel::Tags) / 2;
    QCOMPARE(header->logicalIndexAt(tagsCenter), int(EntryModel::Tags));
}

void TestEntryModel::testHeaderMenuColumnOrder()
{
    EntryView view;
    view.resize(1200, 400);
    view.show();
    QCoreApplication::processEvents();

    QMenu* menu = findHeaderMenu(view);
    QVERIFY(menu);
    auto* urlAction = findHeaderMenuColumnAction(menu, EntryModel::Url);
    auto* tagsAction = findHeaderMenuColumnAction(menu, EntryModel::Tags);
    auto* notesAction = findHeaderMenuColumnAction(menu, EntryModel::Notes);
    QVERIFY(urlAction);
    QVERIFY(tagsAction);
    QVERIFY(notesAction);

    const auto checkMenuOrder = [&]() {
        const auto actions = menu->actions();
        const int urlPosition = actions.indexOf(urlAction);
        const int tagsPosition = actions.indexOf(tagsAction);
        const int notesPosition = actions.indexOf(notesAction);
        QVERIFY(urlPosition >= 0);
        QVERIFY(tagsPosition == urlPosition + 1);
        QVERIFY(notesPosition == tagsPosition + 1);
    };
    checkMenuOrder();

    syncHeaderMenu(view);
    QVERIFY(urlAction->isChecked());
    QVERIFY(!tagsAction->isChecked());
    QVERIFY(notesAction->isChecked());

    tagsAction->trigger();
    auto* header = view.header();
    QVERIFY(!header->isSectionHidden(EntryModel::Tags));
    QCOMPARE(header->visualIndex(EntryModel::Tags), header->visualIndex(EntryModel::Url) + 1);
    QCOMPARE(header->sectionSize(EntryModel::Tags), 140);
    QVERIFY(isHeaderGeometryConsistent(header));
    const int tagsCenter = header->sectionPosition(EntryModel::Tags) + header->sectionSize(EntryModel::Tags) / 2;
    QCOMPARE(header->logicalIndexAt(tagsCenter), int(EntryModel::Tags));
    syncHeaderMenu(view);
    QVERIFY(tagsAction->isChecked());

    tagsAction->trigger();
    QVERIFY(header->isSectionHidden(EntryModel::Tags));
    syncHeaderMenu(view);
    QVERIFY(!tagsAction->isChecked());
    QVERIFY(isHeaderGeometryConsistent(header));

    // Migration from a 17-column state keeps Tags hidden but toggleable from the menu.
    const QByteArray legacyState = makeHeaderState(17, true);
    QVERIFY(view.setViewState(legacyState));
    QCoreApplication::processEvents();
    auto* migratedHeader = view.header();
    QVERIFY(migratedHeader->isSectionHidden(EntryModel::Tags));
    syncHeaderMenu(view);
    QVERIFY(!tagsAction->isChecked());
    tagsAction->trigger();
    QVERIFY(!migratedHeader->isSectionHidden(EntryModel::Tags));
    QCOMPARE(migratedHeader->visualIndex(EntryModel::Tags), migratedHeader->visualIndex(EntryModel::Url) + 1);
    QCOMPARE(migratedHeader->sectionSize(EntryModel::Tags), 140);
    QVERIFY(isHeaderGeometryConsistent(migratedHeader));
    syncHeaderMenu(view);
    QVERIFY(tagsAction->isChecked());

    // A saved migrated state restores Tags visibility and the fresh menu reflects it.
    const QByteArray migratedState = view.viewState();
    EntryView restartedView;
    restartedView.resize(1200, 400);
    QVERIFY(restartedView.setViewState(migratedState));
    restartedView.show();
    QCoreApplication::processEvents();
    QMenu* restartedMenu = findHeaderMenu(restartedView);
    QVERIFY(restartedMenu);
    auto* restartedUrlAction = findHeaderMenuColumnAction(restartedMenu, EntryModel::Url);
    auto* restartedTagsAction = findHeaderMenuColumnAction(restartedMenu, EntryModel::Tags);
    auto* restartedNotesAction = findHeaderMenuColumnAction(restartedMenu, EntryModel::Notes);
    QVERIFY(restartedUrlAction);
    QVERIFY(restartedTagsAction);
    QVERIFY(restartedNotesAction);
    const auto restartedActions = restartedMenu->actions();
    QCOMPARE(restartedActions.indexOf(restartedTagsAction), restartedActions.indexOf(restartedUrlAction) + 1);
    QCOMPARE(restartedActions.indexOf(restartedNotesAction), restartedActions.indexOf(restartedTagsAction) + 1);
    syncHeaderMenu(restartedView);
    QVERIFY(restartedTagsAction->isChecked());
    QVERIFY(!restartedView.header()->isSectionHidden(EntryModel::Tags));
    QVERIFY(isHeaderGeometryConsistent(restartedView.header()));
    restartedTagsAction->trigger();
    QVERIFY(restartedView.header()->isSectionHidden(EntryModel::Tags));
    syncHeaderMenu(restartedView);
    QVERIFY(!restartedTagsAction->isChecked());
}

void TestEntryModel::testViewStateMigrationFrom17Columns()
{
    const QByteArray legacyState = makeHeaderState(17, true);

    EntryView view;
    view.resize(1200, 400);

    // Simulate a header left corrupted by a direct restore of the legacy state.
    QVERIFY(view.header()->restoreState(legacyState));
    auto* previousHeader = view.header();

    QVERIFY(view.setViewState(legacyState));
    auto* header = view.header();
    QVERIFY(header != previousHeader);
    QCOMPARE(header->count(), 18);

    const QVector<int> expectedOrder = {16, 0, 4, 17, 1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    for (int visual = 0; visual < expectedOrder.size(); ++visual) {
        QCOMPARE(header->logicalIndex(visual), expectedOrder.at(visual));
    }
    QCOMPARE(header->visualIndex(EntryModel::Tags), header->visualIndex(EntryModel::Url) + 1);
    QVERIFY(header->visualIndex(EntryModel::Tags) < header->visualIndex(EntryModel::Notes));

    QVERIFY(header->isSectionHidden(EntryModel::Password));
    QVERIFY(header->isSectionHidden(EntryModel::Expires));
    QVERIFY(header->isSectionHidden(EntryModel::Accessed));
    QVERIFY(header->isSectionHidden(EntryModel::Tags));
    QVERIFY(!header->isSectionHidden(EntryModel::Title));

    const QVector<int> preservedColumns = {EntryModel::ParentGroup,
                                           EntryModel::Title,
                                           EntryModel::Username,
                                           EntryModel::Url,
                                           EntryModel::Notes,
                                           EntryModel::Created,
                                           EntryModel::Modified,
                                           EntryModel::Attachments,
                                           EntryModel::Size,
                                           EntryModel::ParentGroupPath};
    for (int column : preservedColumns) {
        QCOMPARE(header->sectionSize(column), 50 + column * 9);
    }
    QCOMPARE(header->sectionResizeMode(EntryModel::Title), QHeaderView::Fixed);
    QCOMPARE(header->sectionResizeMode(EntryModel::Username), QHeaderView::Interactive);
    QCOMPARE(header->sortIndicatorSection(), int(EntryModel::Modified));
    QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);
    QVERIFY(isHeaderGeometryConsistent(header));

    // The stored widths of hidden legacy columns survive the migration.
    header->showSection(EntryModel::Password);
    QCOMPARE(header->sectionSize(EntryModel::Password), 50 + EntryModel::Password * 9);
    QVERIFY(isHeaderGeometryConsistent(header));
    header->hideSection(EntryModel::Password);
    QVERIFY(isHeaderGeometryConsistent(header));

    auto* group = new Group();
    auto* entry = new Entry();
    entry->setGroup(group);
    entry->setTitle("Tagged entry");
    entry->setTags("tag1, tag2");
    auto* entryModel = view.findChild<EntryModel*>();
    QVERIFY(entryModel);
    entryModel->setGroup(group);

    view.show();
    QCoreApplication::processEvents();

    header->showSection(EntryModel::Tags);
    QCoreApplication::processEvents();
    QVERIFY(!header->isSectionHidden(EntryModel::Tags));
    QCOMPARE(header->visualIndex(EntryModel::Tags), header->visualIndex(EntryModel::Url) + 1);
    QVERIFY(header->visualIndex(EntryModel::Tags) < header->visualIndex(EntryModel::Notes));
    QCOMPARE(header->sectionSize(EntryModel::Tags), 140);
    QVERIFY(header->sectionPosition(EntryModel::Tags) >= 0);
    QVERIFY(header->sectionSize(EntryModel::Tags) > 0);
    QVERIFY(isHeaderGeometryConsistent(header));

    const int tagsCenter = header->sectionPosition(EntryModel::Tags) + header->sectionSize(EntryModel::Tags) / 2;
    QCOMPARE(header->logicalIndexAt(tagsCenter), int(EntryModel::Tags));
    QVERIFY(header->sectionsClickable());
    QVERIFY(header->sectionsMovable());
    QCOMPARE(header->sectionResizeMode(EntryModel::Tags), QHeaderView::Interactive);

    const QModelIndex tagsIndex = view.model()->index(0, EntryModel::Tags);
    QVERIFY(tagsIndex.isValid());
    view.scrollTo(tagsIndex);
    QCoreApplication::processEvents();
    const QRect tagsRect = view.visualRect(tagsIndex);
    QVERIFY(tagsRect.isValid());
    QVERIFY(view.viewport()->rect().contains(tagsRect.center()));
    QCOMPARE(view.indexAt(tagsRect.center()).column(), int(EntryModel::Tags));
    QCOMPARE(view.model()->data(tagsIndex, Qt::ToolTipRole).toString(), QString("tag1, tag2"));

    view.activateWindow();
    view.setFocus();
    QCoreApplication::processEvents();

    bool entryActivated = false;
    Entry* activatedEntry = nullptr;
    EntryModel::ModelColumn activatedColumn = EntryModel::Title;
    QObject::connect(&view, &EntryView::entryActivated, [&](Entry* activated, EntryModel::ModelColumn column) {
        entryActivated = true;
        activatedEntry = activated;
        activatedColumn = column;
    });
    QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, tagsRect.center());
    QTest::mouseDClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, tagsRect.center());
    QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, tagsRect.center());
    QCoreApplication::processEvents();
    QVERIFY(entryActivated);
    QCOMPARE(activatedEntry, entry);
    QCOMPARE(int(activatedColumn), int(EntryModel::Tags));

    // Sorting by clicking the Tags header must work after migration.
    const QPoint headerPoint(header->sectionViewportPosition(EntryModel::Tags) + header->sectionSize(EntryModel::Tags) / 2,
                             header->height() / 2);
    QVERIFY(header->viewport()->rect().contains(headerPoint));
    QTest::mouseClick(header->viewport(), Qt::LeftButton, Qt::NoModifier, headerPoint);
    QCoreApplication::processEvents();
    QCOMPARE(header->sortIndicatorSection(), int(EntryModel::Tags));
    QVERIFY(header->isSortIndicatorShown());
    QCOMPARE(header->contextMenuPolicy(), Qt::CustomContextMenu);
    QVERIFY(isHeaderGeometryConsistent(header));

    // Resize/move interactions and their viewStateChanged notifications still work.
    QSignalSpy viewStateSpy(&view, &EntryView::viewStateChanged);
    header->resizeSection(EntryModel::Tags, 180);
    QCOMPARE(header->sectionSize(EntryModel::Tags), 180);
    QTRY_VERIFY(viewStateSpy.count() > 0);
    viewStateSpy.clear();

    header->moveSection(header->visualIndex(EntryModel::Tags), 0);
    QCOMPARE(header->logicalIndex(0), int(EntryModel::Tags));
    QTRY_VERIFY(viewStateSpy.count() > 0);
    QVERIFY(isHeaderGeometryConsistent(header));

    delete group;
}

void TestEntryModel::testViewStateRestoresCurrentSchema()
{
    const QByteArray currentState = makeHeaderState(18, false);

    EntryView view;
    view.resize(1200, 400);
    auto* previousHeader = view.header();

    QVERIFY(view.setViewState(currentState));
    auto* header = view.header();
    QCOMPARE(header, previousHeader);
    QCOMPARE(header->count(), 18);
    QVERIFY(!header->isSectionHidden(EntryModel::Tags));
    QCOMPARE(header->visualIndex(EntryModel::Tags), 2);
    QCOMPARE(header->sectionSize(EntryModel::Tags), 211);
    QVERIFY(header->isSectionHidden(EntryModel::Notes));
    QVERIFY(header->isSectionHidden(EntryModel::Accessed));
    QCOMPARE(header->sectionSize(EntryModel::Url), 70 + EntryModel::Url * 3);
    for (int column : {EntryModel::Paperclip,
                        EntryModel::Totp,
                        EntryModel::PasswordStrength,
                        EntryModel::Color}) {
        QCOMPARE(header->sectionResizeMode(column), QHeaderView::Fixed);
        QCOMPARE(header->sectionSize(column), 26);
    }
    QCOMPARE(header->sortIndicatorSection(), int(EntryModel::Url));
    QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
    QVERIFY(isHeaderGeometryConsistent(header));
}

void TestEntryModel::testViewStateRestoresAutoResizeSchema()
{
    const QByteArray autoState = makeAutoResizeHeaderState();

    EntryView view;
    view.resize(1200, 400);
    auto* previousHeader = view.header();

    QVERIFY(view.setViewState(autoState));
    auto* header = view.header();
    QCOMPARE(header, previousHeader);
    QCOMPARE(header->count(), 18);
    QVERIFY(!header->isSectionHidden(EntryModel::Tags));
    QCOMPARE(header->visualIndex(EntryModel::Tags), 3);
    QCOMPARE(header->sectionSize(EntryModel::Tags), 123);
    QVERIFY(header->isSectionHidden(EntryModel::Created));
    QCOMPARE(header->sectionResizeMode(EntryModel::Url), QHeaderView::ResizeToContents);
    QCOMPARE(header->sectionResizeMode(EntryModel::Notes), QHeaderView::Stretch);
    QCOMPARE(header->sectionResizeMode(EntryModel::Paperclip), QHeaderView::Fixed);
    QCOMPARE(header->sortIndicatorSection(), int(EntryModel::Modified));
    QCOMPARE(header->sortIndicatorOrder(), Qt::DescendingOrder);

    view.show();
    QCoreApplication::processEvents();
    QVERIFY(isHeaderGeometryConsistent(header));
    const int tagsCenter = header->sectionPosition(EntryModel::Tags) + header->sectionSize(EntryModel::Tags) / 2;
    QCOMPARE(header->logicalIndexAt(tagsCenter), int(EntryModel::Tags));
}

void TestEntryModel::testInvalidViewStateFallsBackToDefaults()
{
    const QByteArray legacyState = makeHeaderState(17, true);
    const QByteArray futureState = makeHeaderState(19, false);

    EntryView view;
    view.resize(1200, 400);
    view.show();
    QCoreApplication::processEvents();

    const QList<QByteArray> invalidStates = {
        QByteArray(),
        QByteArray("not a QHeaderView state"),
        legacyState.left(legacyState.size() / 2),
        futureState,
    };

    for (const auto& state : invalidStates) {
        auto* previousHeader = view.header();
        QVERIFY(previousHeader->restoreState(legacyState));

        QVERIFY(!view.setViewState(state));
        auto* header = view.header();
        QVERIFY(header != previousHeader);
        QCoreApplication::processEvents();

        QCOMPARE(header->count(), 18);
        QVERIFY(header->isSectionHidden(EntryModel::ParentGroup));
        QVERIFY(header->isSectionHidden(EntryModel::Password));
        QVERIFY(header->isSectionHidden(EntryModel::Expires));
        QVERIFY(header->isSectionHidden(EntryModel::Created));
        QVERIFY(header->isSectionHidden(EntryModel::Attachments));
        QVERIFY(header->isSectionHidden(EntryModel::Size));
        QVERIFY(header->isSectionHidden(EntryModel::Accessed));
        QVERIFY(header->isSectionHidden(EntryModel::PasswordStrength));
        QVERIFY(header->isSectionHidden(EntryModel::Color));
        QVERIFY(header->isSectionHidden(EntryModel::ParentGroupPath));
        QVERIFY(header->isSectionHidden(EntryModel::Tags));
        QVERIFY(!header->isSectionHidden(EntryModel::Title));
        QVERIFY(!header->isSectionHidden(EntryModel::Username));
        QVERIFY(!header->isSectionHidden(EntryModel::Url));
        QVERIFY(!header->isSectionHidden(EntryModel::Notes));
        QVERIFY(!header->isSectionHidden(EntryModel::Modified));
        QVERIFY(!header->isSectionHidden(EntryModel::Paperclip));
        QVERIFY(!header->isSectionHidden(EntryModel::Totp));
        QCOMPARE(header->visualIndex(EntryModel::Paperclip), 1);
        QCOMPARE(header->visualIndex(EntryModel::Totp), 2);
        QCOMPARE(header->sortIndicatorSection(), int(EntryModel::Title));
        QCOMPARE(header->sortIndicatorOrder(), Qt::AscendingOrder);
        QVERIFY(isHeaderGeometryConsistent(header));
    }
}
