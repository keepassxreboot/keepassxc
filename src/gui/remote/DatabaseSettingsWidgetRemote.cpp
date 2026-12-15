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

#include "DatabaseSettingsWidgetRemote.h"
#include "ui_DatabaseSettingsWidgetRemote.h"

#include "core/Global.h"
#include "core/Metadata.h"

#include "RemoteHandler.h"
#include "RemoteSettings.h"
#include "gui/MessageBox.h"

#include <QFile>

DatabaseSettingsWidgetRemote::DatabaseSettingsWidgetRemote(QWidget* parent)
    : DatabaseSettingsWidget(parent)
    , m_remoteSettings(new RemoteSettings())
    , m_ui(new Ui::DatabaseSettingsWidgetRemote())
{
    m_ui->setupUi(this);
    m_ui->messageWidget->setHidden(true);

    connect(m_ui->saveSettingsButton, &QPushButton::clicked, this, &DatabaseSettingsWidgetRemote::saveCurrentSettings);
    connect(
        m_ui->removeSettingsButton, &QPushButton::clicked, this, &DatabaseSettingsWidgetRemote::removeCurrentSettings);
    connect(m_ui->settingsListWidget,
            &QListWidget::itemSelectionChanged,
            this,
            &DatabaseSettingsWidgetRemote::editCurrentSettings);
    connect(m_ui->testDownloadCommandButton, &QPushButton::clicked, this, &DatabaseSettingsWidgetRemote::testDownload);

    connect(m_ui->testCheckCommandButton, &QPushButton::clicked, this, &DatabaseSettingsWidgetRemote::testCheck);
    connect(m_ui->syncPeriodically, &QCheckBox::toggled, m_ui->syncInterval, &QWidget::setEnabled);

    auto setModified = [this]() { m_modified = true; };
    connect(m_ui->nameLineEdit, &QLineEdit::textChanged, setModified);
    connect(m_ui->downloadCommand, &QLineEdit::textChanged, setModified);
    connect(m_ui->inputForDownload, &QPlainTextEdit::textChanged, setModified);
    connect(m_ui->downloadTimeoutSec, QOverload<int>::of(&QSpinBox::valueChanged), setModified);
    connect(m_ui->checkCommand, &QLineEdit::textChanged, setModified);
    connect(m_ui->inputForCheck, &QPlainTextEdit::textChanged, setModified);
    connect(m_ui->checkTimeoutSec, &QSpinBox::valueChanged, setModified);
    connect(m_ui->uploadCommand, &QLineEdit::textChanged, setModified);
    connect(m_ui->inputForUpload, &QPlainTextEdit::textChanged, setModified);
    connect(m_ui->uploadTimeoutSec, QOverload<int>::of(&QSpinBox::valueChanged), setModified);
}

DatabaseSettingsWidgetRemote::~DatabaseSettingsWidgetRemote() = default;

void DatabaseSettingsWidgetRemote::initialize()
{
    clearFields();
    {
        const QSignalBlocker blocker(m_ui->settingsListWidget);
        m_ui->settingsListWidget->clear();
    }
    m_remoteSettings->setDatabase(m_db);
    const auto& schedule = m_remoteSettings->schedule;
    m_ui->syncAfterSave->setChecked(schedule.afterSave);
    m_ui->syncAfterUnlock->setChecked(schedule.afterUnlock);
    m_ui->syncOnFocus->setChecked(schedule.onFocus);
    m_ui->syncOnReconnect->setChecked(schedule.onReconnect);
    m_ui->syncPeriodically->setChecked(schedule.periodic);
    m_ui->syncInterval->setValue(schedule.interval);
    m_ui->syncInterval->setEnabled(schedule.periodic);
    updateSettingsList();
    if (m_ui->settingsListWidget->count() > 0) {
        m_ui->settingsListWidget->setCurrentRow(0);
        m_ui->removeSettingsButton->setEnabled(true);
    } else {
        m_ui->removeSettingsButton->setDisabled(true);
    }
}

void DatabaseSettingsWidgetRemote::uninitialize()
{
    qDeleteAll(findChildren<RemoteHandler*>());
    m_ui->testDownloadCommandButton->setEnabled(true);
    m_ui->testCheckCommandButton->setEnabled(true);
    m_ui->messageWidget->hideMessage();
    m_remoteSettings->setDatabase({});
    const QSignalBlocker blocker(m_ui->settingsListWidget);
    m_ui->settingsListWidget->clear();
    clearFields();
}

bool DatabaseSettingsWidgetRemote::saveSettings()
{
    if (m_modified) {
        auto ans = MessageBox::question(this,
                                        tr("Save Remote Settings"),
                                        tr("You have unsaved changes. Do you want to save them?"),
                                        MessageBox::Save | MessageBox::Discard | MessageBox::Cancel,
                                        MessageBox::Save);
        if (ans == MessageBox::Save) {
            saveCurrentSettings();
            if (m_modified) {
                return false;
            }
        } else if (ans == MessageBox::Cancel) {
            return false;
        }
    }

    auto profiles = m_remoteSettings->profiles();
    for (int i = 0; i < profiles.size(); ++i) {
        const auto& p = profiles.at(i);
        auto* item = m_ui->settingsListWidget->item(i);
        if (item->checkState() != Qt::Checked) {
            m_remoteSettings->revoke(p.name);
        } else if (!m_remoteSettings->approved(p)) {
            if (!p.valid()) {
                m_ui->messageWidget->showMessage(tr("Check that each selected profile has a valid download or upload "
                                                    "command and all programs are installed."),
                                                 MessageWidget::Warning);
                return false;
            }
            const auto fingerprint = p.fingerprint();
            QStringList commands;
            for (const auto* command : {&p.download, &p.upload, &p.check}) {
                if (!command->command.isEmpty()) {
                    commands << tr("Program: %1\nCommand: %2\nInput: %3")
                                    .arg(command->program(), command->command, command->input)
                                    .toHtmlEscaped();
                }
            }
            if (MessageBox::warning(
                    this,
                    tr("Allow Automatic Synchronization?"),
                    tr("Allow KeePassXC to run these commands automatically for %1 on this computer? Only approve "
                       "programs and inputs you trust. Uploads can include entries from all profiles.")
                            .arg(p.name.toHtmlEscaped())
                        + "\n\n" + commands.join("\n\n"),
                    MessageBox::Yes | MessageBox::Cancel,
                    MessageBox::Cancel)
                != MessageBox::Yes) {
                return false;
            }
            if (p.fingerprint() != fingerprint || !m_remoteSettings->approve(p)) {
                m_ui->messageWidget->showMessage(
                    tr("Save the database locally and review the commands before enabling automatic sync."),
                    MessageWidget::Warning);
                return false;
            }
        }
    }
    m_remoteSettings->schedule = {m_ui->syncAfterSave->isChecked(),
                                  m_ui->syncAfterUnlock->isChecked(),
                                  m_ui->syncOnFocus->isChecked(),
                                  m_ui->syncOnReconnect->isChecked(),
                                  m_ui->syncPeriodically->isChecked(),
                                  m_ui->syncInterval->value()};
    m_remoteSettings->saveSettings();
    return true;
}

void DatabaseSettingsWidgetRemote::saveCurrentSettings()
{
    QString name = m_ui->nameLineEdit->text();
    if (name.isEmpty()) {
        m_ui->messageWidget->showMessage(tr("Name cannot be empty."), MessageWidget::Warning);
        return;
    }

    RemoteParams params;
    params.name = name;
    params.download = {
        m_ui->downloadCommand->text(), m_ui->inputForDownload->toPlainText(), m_ui->downloadTimeoutSec->value() * 1000};
    params.upload = {
        m_ui->uploadCommand->text(), m_ui->inputForUpload->toPlainText(), m_ui->uploadTimeoutSec->value() * 1000};
    params.check = {
        m_ui->checkCommand->text(), m_ui->inputForCheck->toPlainText(), m_ui->checkTimeoutSec->value() * 1000};
    if (params.download.command.isEmpty() && params.upload.command.isEmpty()) {
        m_ui->messageWidget->showMessage(tr("Configure a download or upload command."), MessageWidget::Warning);
        return;
    }
    const auto unchanged = m_remoteSettings->profiles().contains(params);
    m_remoteSettings->setProfile(params);
    updateSettingsList(unchanged ? QString() : name);

    auto item = findItemByName(name);
    m_ui->settingsListWidget->setCurrentItem(item);
    m_ui->removeSettingsButton->setEnabled(true);
    m_modified = false;
}

QListWidgetItem* DatabaseSettingsWidgetRemote::findItemByName(const QString& name)
{
    return m_ui->settingsListWidget->findItems(name, Qt::MatchExactly).first();
}

void DatabaseSettingsWidgetRemote::removeCurrentSettings()
{
    auto* current = m_ui->settingsListWidget->currentItem();
    if (!current) {
        return;
    }
    m_remoteSettings->removeProfile(current->text());
    updateSettingsList();
    if (!m_remoteSettings->profiles().empty()) {
        m_ui->settingsListWidget->setCurrentRow(0);
        m_ui->removeSettingsButton->setEnabled(true);
    } else {
        clearFields();
        m_ui->removeSettingsButton->setDisabled(true);
    }
}

void DatabaseSettingsWidgetRemote::editCurrentSettings()
{
    if (!m_ui->settingsListWidget->currentItem()) {
        return;
    }

    auto params = m_remoteSettings->profiles().at(m_ui->settingsListWidget->currentRow());
    m_ui->nameLineEdit->setText(params.name);
    m_ui->downloadCommand->setText(params.download.command);
    m_ui->inputForDownload->setPlainText(params.download.input);
    m_ui->downloadTimeoutSec->setValue(params.download.timeoutMsec / 1000);
    m_ui->uploadCommand->setText(params.upload.command);
    m_ui->inputForUpload->setPlainText(params.upload.input);
    m_ui->uploadTimeoutSec->setValue(params.upload.timeoutMsec / 1000);
    m_ui->checkCommand->setText(params.check.command);
    m_ui->inputForCheck->setPlainText(params.check.input);
    m_ui->checkTimeoutSec->setValue(params.check.timeoutMsec / 1000);
    m_modified = false;
}

void DatabaseSettingsWidgetRemote::updateSettingsList(const QString& changed)
{
    QMap<QString, Qt::CheckState> selection;
    auto* list = m_ui->settingsListWidget;
    for (int i = 0; i < list->count(); ++i) {
        auto* item = list->item(i);
        selection[item->text()] = item->checkState();
    }
    const QSignalBlocker blocker(list);
    list->clear();
    for (const auto& profile : m_remoteSettings->profiles()) {
        auto* item = new QListWidgetItem(profile.name, list);
        auto state = m_remoteSettings->approved(profile) ? Qt::Checked : Qt::Unchecked;
        item->setCheckState(profile.name == changed ? Qt::Unchecked : selection.value(profile.name, state));
    }
}

void DatabaseSettingsWidgetRemote::clearFields()
{
    m_ui->nameLineEdit->setText("");
    m_ui->downloadCommand->setText("");
    m_ui->inputForDownload->setPlainText("");
    m_ui->downloadTimeoutSec->setValue(10);
    m_ui->uploadCommand->setText("");
    m_ui->inputForUpload->setPlainText("");
    m_ui->uploadTimeoutSec->setValue(10);
    m_ui->checkCommand->clear();
    m_ui->inputForCheck->clear();
    m_ui->checkTimeoutSec->setValue(10);
    m_modified = false;
}

void DatabaseSettingsWidgetRemote::testDownload()
{
    RemoteCommand command{
        m_ui->downloadCommand->text(), m_ui->inputForDownload->toPlainText(), m_ui->downloadTimeoutSec->value() * 1000};
    auto directory = QSharedPointer<QTemporaryDir>::create();
    if (!directory->isValid()) {
        m_ui->messageWidget->showMessage(tr("Could not create temporary directory."), MessageWidget::Error);
        return;
    }
    auto file = directory->filePath("download.kdbx");
    auto* handler = new RemoteHandler(this);
    m_ui->testDownloadCommandButton->setEnabled(false);
    handler->run(command,
                 file,
                 command.program(true),
                 true,
                 [this, handler, directory, file](const QByteArray&, const QString& error) {
                     handler->deleteLater();
                     m_ui->testDownloadCommandButton->setEnabled(true);
                     if (!error.isEmpty() || QFileInfo(file).size() <= 0) {
                         m_ui->messageWidget->showMessage(tr("Download failed. %1").arg(error.toHtmlEscaped()),
                                                          MessageWidget::Error);
                     } else {
                         m_ui->messageWidget->showMessage(tr("Download successful."), MessageWidget::Positive);
                     }
                 });
}

void DatabaseSettingsWidgetRemote::testCheck()
{
    RemoteCommand command{
        m_ui->checkCommand->text(), m_ui->inputForCheck->toPlainText(), m_ui->checkTimeoutSec->value() * 1000};
    auto* handler = new RemoteHandler(this);
    m_ui->testCheckCommandButton->setEnabled(false);
    handler->run(
        command, {}, command.program(true), true, [this, handler](const QByteArray& output, const QString& error) {
            handler->deleteLater();
            m_ui->testCheckCommandButton->setEnabled(true);
            if (!error.isEmpty()) {
                m_ui->messageWidget->showMessage(error.toHtmlEscaped(), MessageWidget::Error);
            } else if (RemoteHandler::parseChecksum(output).isEmpty()) {
                m_ui->messageWidget->showMessage(tr("Expected a SHA-256 checksum with 64 hexadecimal characters."),
                                                 MessageWidget::Error);
            } else {
                m_ui->messageWidget->showMessage(tr("Valid SHA-256 checksum."), MessageWidget::Positive);
            }
        });
}
