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

#include "Fido2KeyDialog.h"

#include "gui/MessageWidget.h"
#include "gui/PasswordWidget.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

#include <botan/mem_ops.h>

namespace
{
    void scrubPin(QString& pin)
    {
        if (!pin.isEmpty()) {
            Botan::secure_scrub_memory(pin.data(), static_cast<size_t>(pin.size()) * sizeof(QChar));
            pin.clear();
        }
    }
    void configureWrappedLabel(QLabel* label)
    {
        label->setWordWrap(true);
        QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Minimum);
        policy.setHeightForWidth(true);
        label->setSizePolicy(policy);
    }
} // namespace

Fido2KeyDialog::Fido2KeyDialog(Fido2QuickUnlock* quickUnlock, QWidget* parent)
    : QDialog(parent)
    , m_quickUnlock(quickUnlock)
{
    setWindowTitle(tr("Manage FIDO2 Security Key"));
    setMinimumWidth(480);

    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setSpacing(12);
    mainLayout->setSizeConstraint(QLayout::SetMinimumSize);

    m_messageWidget = new MessageWidget(this);
    m_messageWidget->setObjectName(QStringLiteral("messageWidget"));
    m_messageWidget->setWordWrap(true);
    m_messageWidget->setAnimate(false);
    m_messageWidget->setHidden(true);
    mainLayout->addWidget(m_messageWidget);

    // Device & enrollment status section
    auto* statusGroup = new QGroupBox(tr("Security Key Status"), this);
    auto* statusLayout = new QVBoxLayout(statusGroup);
    auto* statusForm = new QFormLayout();
    statusForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);
    statusForm->setRowWrapPolicy(QFormLayout::DontWrapRows);

    m_deviceLabel = new QLabel(statusGroup);
    m_deviceLabel->setObjectName(QStringLiteral("deviceLabel"));
    configureWrappedLabel(m_deviceLabel);
    m_pinStatusLabel = new QLabel(statusGroup);
    m_pinStatusLabel->setObjectName(QStringLiteral("pinStatusLabel"));
    configureWrappedLabel(m_pinStatusLabel);
    m_enrollmentLabel = new QLabel(statusGroup);
    m_enrollmentLabel->setObjectName(QStringLiteral("enrollmentLabel"));
    configureWrappedLabel(m_enrollmentLabel);

    statusForm->addRow(tr("Detected key:"), m_deviceLabel);
    statusForm->addRow(tr("FIDO2 PIN:"), m_pinStatusLabel);
    statusForm->addRow(tr("Quick Unlock:"), m_enrollmentLabel);
    statusLayout->addLayout(statusForm);

    auto* statusButtonsLayout = new QHBoxLayout();
    m_refreshButton = new QPushButton(tr("Refresh"), statusGroup);
    m_refreshButton->setObjectName(QStringLiteral("refreshButton"));
    m_clearEnrollmentButton = new QPushButton(tr("Clear Saved Enrollment"), statusGroup);
    m_clearEnrollmentButton->setObjectName(QStringLiteral("clearEnrollmentButton"));
    statusButtonsLayout->addWidget(m_refreshButton);
    statusButtonsLayout->addWidget(m_clearEnrollmentButton);
    statusButtonsLayout->addStretch();
    statusLayout->addLayout(statusButtonsLayout);

    mainLayout->addWidget(statusGroup);

    // PIN management section
    m_pinGroupBox = new QGroupBox(tr("Security Key PIN"), this);
    auto* pinLayout = new QVBoxLayout(m_pinGroupBox);

    m_pinDescriptionLabel = new QLabel(m_pinGroupBox);
    m_pinDescriptionLabel->setObjectName(QStringLiteral("pinDescriptionLabel"));
    configureWrappedLabel(m_pinDescriptionLabel);
    pinLayout->addWidget(m_pinDescriptionLabel);

    auto* pinForm = new QFormLayout();
    pinForm->setFieldGrowthPolicy(QFormLayout::ExpandingFieldsGrow);

    m_currentPinLabel = new QLabel(tr("Current PIN:"), m_pinGroupBox);
    m_currentPinEdit = new PasswordWidget(m_pinGroupBox);
    m_currentPinEdit->setObjectName(QStringLiteral("currentPinEdit"));
    m_currentPinEdit->setQualityVisible(false);

    m_newPinLabel = new QLabel(tr("New PIN:"), m_pinGroupBox);
    m_newPinEdit = new PasswordWidget(m_pinGroupBox);
    m_newPinEdit->setObjectName(QStringLiteral("newPinEdit"));
    m_newPinEdit->setQualityVisible(false);

    m_confirmPinLabel = new QLabel(tr("Confirm PIN:"), m_pinGroupBox);
    m_confirmPinEdit = new PasswordWidget(m_pinGroupBox);
    m_confirmPinEdit->setObjectName(QStringLiteral("confirmPinEdit"));
    m_confirmPinEdit->setQualityVisible(false);
    m_newPinEdit->setRepeatPartner(m_confirmPinEdit);

    pinForm->addRow(m_currentPinLabel, m_currentPinEdit);
    pinForm->addRow(m_newPinLabel, m_newPinEdit);
    pinForm->addRow(m_confirmPinLabel, m_confirmPinEdit);
    pinLayout->addLayout(pinForm);

    auto* pinButtonLayout = new QHBoxLayout();
    m_applyPinButton = new QPushButton(tr("Set PIN"), m_pinGroupBox);
    m_applyPinButton->setObjectName(QStringLiteral("applyPinButton"));
    pinButtonLayout->addWidget(m_applyPinButton);
    pinButtonLayout->addStretch();
    pinLayout->addLayout(pinButtonLayout);

    m_resetInfoLabel = new QLabel(
        tr("Note: Per the FIDO2 standard, removing an existing PIN requires resetting FIDO2 on the security key "
           "using your key vendor's tool (for example, ykman fido reset), which erases all FIDO2 credentials "
           "stored on the key."),
        m_pinGroupBox);
    m_resetInfoLabel->setObjectName(QStringLiteral("resetInfoLabel"));
    configureWrappedLabel(m_resetInfoLabel);
    pinLayout->addWidget(m_resetInfoLabel);

    mainLayout->addWidget(m_pinGroupBox);

    auto* buttonBox = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    mainLayout->addWidget(buttonBox);

    connect(m_refreshButton, &QPushButton::clicked, this, &Fido2KeyDialog::refreshDeviceInfo);
    connect(m_clearEnrollmentButton, &QPushButton::clicked, this, &Fido2KeyDialog::clearEnrollment);
    connect(m_applyPinButton, &QPushButton::clicked, this, &Fido2KeyDialog::applyPinChange);
    connect(m_currentPinEdit, &PasswordWidget::textChanged, this, &Fido2KeyDialog::updatePinButtonState);
    connect(m_newPinEdit, &PasswordWidget::textChanged, this, &Fido2KeyDialog::updatePinButtonState);
    connect(m_confirmPinEdit, &PasswordWidget::textChanged, this, &Fido2KeyDialog::updatePinButtonState);

    refreshDeviceInfo();
}

Fido2KeyDialog::~Fido2KeyDialog()
{
    clearPinFields();
}

void Fido2KeyDialog::clearPinFields()
{
    if (m_currentPinEdit) {
        m_currentPinEdit->clear();
        m_currentPinEdit->setShowPassword(false);
    }
    if (m_newPinEdit) {
        m_newPinEdit->clear();
        m_newPinEdit->setShowPassword(false);
    }
    if (m_confirmPinEdit) {
        m_confirmPinEdit->clear();
        m_confirmPinEdit->setShowPassword(false);
    }
}

void Fido2KeyDialog::refreshDeviceInfo()
{
    m_deviceInfo = {};
    if (m_quickUnlock) {
        m_quickUnlock->queryDeviceInfo(m_deviceInfo);
    }

    const bool hasEnrollment = m_quickUnlock && !m_quickUnlock->cachedCredentialId().isEmpty();
    m_enrollmentLabel->setText(hasEnrollment ? tr("Enrolled (cached credential ready)") : tr("Not enrolled"));
    m_clearEnrollmentButton->setEnabled(hasEnrollment);

    if (!m_deviceInfo.connected) {
        m_deviceLabel->setText(tr("No compatible FIDO2 security key detected"));
        m_pinStatusLabel->setText(tr("Unavailable"));
        m_pinDescriptionLabel->setText(
            tr("Connect a FIDO2 security key with hmac-secret support and click Refresh to view or manage its PIN."));
    } else {
        const QString name = m_deviceInfo.displayName();
        m_deviceLabel->setText(name.isEmpty() ? tr("FIDO2 Security Key") : name);

        if (m_deviceInfo.isWinHello) {
            m_pinStatusLabel->setText(tr("Managed by Windows Security"));
            m_pinDescriptionLabel->setText(
                tr("On Windows, security key PINs are managed in Windows Settings → Accounts → Sign-in options → "
                   "Security key."));
        } else if (!m_deviceInfo.supportsPin) {
            m_pinStatusLabel->setText(tr("Not supported by this key"));
            m_pinDescriptionLabel->setText(tr("This security key does not support a FIDO2 client PIN."));
        } else if (m_deviceInfo.hasPin) {
            if (m_deviceInfo.pinRetries >= 0) {
                m_pinStatusLabel->setText(tr("Set (%n attempt(s) remaining)", "", m_deviceInfo.pinRetries));
            } else {
                m_pinStatusLabel->setText(tr("Set"));
            }
            m_pinDescriptionLabel->setText(
                tr("A FIDO2 PIN is set on this key. Quick Unlock will require your FIDO2 PIN and a touch. "
                   "You can change the existing PIN below (minimum %n character(s)).",
                   "",
                   m_deviceInfo.minPinLength));
        } else {
            m_pinStatusLabel->setText(tr("Not set (touch-only unlock)"));
            m_pinDescriptionLabel->setText(tr("No FIDO2 PIN is set on this key. Quick Unlock uses touch only. "
                                              "You can optionally set a PIN below (minimum %n character(s)).",
                                              "",
                                              m_deviceInfo.minPinLength));
        }
    }

    const bool canManagePin = m_deviceInfo.connected && !m_deviceInfo.isWinHello && m_deviceInfo.supportsPin;
    m_currentPinLabel->setVisible(canManagePin && m_deviceInfo.hasPin);
    m_currentPinEdit->setVisible(canManagePin && m_deviceInfo.hasPin);
    m_newPinLabel->setVisible(canManagePin);
    m_newPinEdit->setVisible(canManagePin);
    m_confirmPinLabel->setVisible(canManagePin);
    m_confirmPinEdit->setVisible(canManagePin);
    m_applyPinButton->setVisible(canManagePin);
    m_applyPinButton->setText(m_deviceInfo.hasPin ? tr("Change PIN") : tr("Set PIN"));
    m_resetInfoLabel->setVisible(canManagePin && m_deviceInfo.hasPin);

    updatePinButtonState();
    adjustSize();
}

void Fido2KeyDialog::updatePinButtonState()
{
    const bool canManagePin = m_deviceInfo.connected && !m_deviceInfo.isWinHello && m_deviceInfo.supportsPin;
    if (!canManagePin) {
        m_applyPinButton->setEnabled(false);
        return;
    }

    const QString currentPin = m_currentPinEdit->text();
    const QString newPin = m_newPinEdit->text();
    const QString confirmPin = m_confirmPinEdit->text();

    const bool hasCurrent = !m_deviceInfo.hasPin || !currentPin.isEmpty();
    const bool validNew = newPin.size() >= m_deviceInfo.minPinLength && newPin == confirmPin;
    m_applyPinButton->setEnabled(hasCurrent && validNew);
}

void Fido2KeyDialog::applyPinChange()
{
    if (!m_quickUnlock) {
        return;
    }

    QString currentPin = m_deviceInfo.hasPin ? m_currentPinEdit->text() : QString();
    QString newPin = m_newPinEdit->text();
    QString confirmPin = m_confirmPinEdit->text();

    if (newPin != confirmPin) {
        scrubPin(currentPin);
        scrubPin(newPin);
        scrubPin(confirmPin);
        m_messageWidget->showMessage(tr("New PIN entries do not match."), MessageWidget::Error);
        return;
    }

    m_applyPinButton->setEnabled(false);
    const bool ok = m_quickUnlock->setDevicePin(currentPin, newPin);
    scrubPin(currentPin);
    scrubPin(newPin);
    scrubPin(confirmPin);

    if (ok) {
        clearPinFields();
        m_messageWidget->showMessage(m_deviceInfo.hasPin ? tr("Security key FIDO2 PIN changed successfully.")
                                                         : tr("Security key FIDO2 PIN set successfully."),
                                     MessageWidget::Positive);
    } else {
        m_messageWidget->showMessage(m_quickUnlock->errorString(), MessageWidget::Error);
    }

    refreshDeviceInfo();
}

void Fido2KeyDialog::clearEnrollment()
{
    if (!m_quickUnlock) {
        return;
    }

    m_quickUnlock->clearEnrollment();
    m_messageWidget->showMessage(
        tr("Saved FIDO2 Quick Unlock enrollment cleared. Your key will re-enroll on the next database unlock."),
        MessageWidget::Information);
    refreshDeviceInfo();
}

Fido2PinDialog::Fido2PinDialog(Fido2QuickUnlock* quickUnlock, const QString& prompt, bool isRetry, QWidget* parent)
    : QDialog(parent)
    , m_quickUnlock(quickUnlock)
{
    setWindowTitle(tr("FIDO2 Security Key PIN"));
    setMinimumWidth(440);

    auto* layout = new QVBoxLayout(this);
    layout->setSpacing(10);
    layout->setSizeConstraint(QLayout::SetMinimumSize);

    m_deviceLabel = new QLabel(this);
    m_deviceLabel->setObjectName(QStringLiteral("deviceLabel"));
    QFont boldFont = m_deviceLabel->font();
    boldFont.setBold(true);
    m_deviceLabel->setFont(boldFont);
    configureWrappedLabel(m_deviceLabel);
    layout->addWidget(m_deviceLabel);

    auto* promptLabel = new QLabel(prompt, this);
    promptLabel->setObjectName(QStringLiteral("promptLabel"));
    configureWrappedLabel(promptLabel);
    layout->addWidget(promptLabel);

    auto* hintLabel = new QLabel(
        isRetry ? tr("Enter the existing FIDO2 PIN configured on this security key (not your database password).")
                : tr("This security key has a FIDO2 PIN set on the hardware (not your database password)."),
        this);
    hintLabel->setObjectName(QStringLiteral("hintLabel"));
    configureWrappedLabel(hintLabel);
    layout->addWidget(hintLabel);

    m_retriesLabel = new QLabel(this);
    m_retriesLabel->setObjectName(QStringLiteral("retriesLabel"));
    configureWrappedLabel(m_retriesLabel);
    layout->addWidget(m_retriesLabel);

    m_pinEdit = new PasswordWidget(this);
    m_pinEdit->setObjectName(QStringLiteral("pinEdit"));
    m_pinEdit->setQualityVisible(false);
    layout->addWidget(m_pinEdit);

    m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttonBox->setObjectName(QStringLiteral("buttonBox"));
    auto* manageButton = m_buttonBox->addButton(tr("Manage Security Key…"), QDialogButtonBox::ActionRole);
    manageButton->setObjectName(QStringLiteral("manageKeyButton"));
    m_buttonBox->button(QDialogButtonBox::Ok)->setEnabled(false);

    connect(m_pinEdit, &PasswordWidget::textChanged, this, [this](const QString& text) {
        m_buttonBox->button(QDialogButtonBox::Ok)->setEnabled(!text.isEmpty());
    });
    connect(m_buttonBox, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(manageButton, &QPushButton::clicked, this, &Fido2PinDialog::openKeyManager);

    layout->addWidget(m_buttonBox);

    refreshDeviceStatus();
    m_pinEdit->setFocus();
}

Fido2PinDialog::~Fido2PinDialog()
{
    if (m_pinEdit) {
        m_pinEdit->clear();
        m_pinEdit->setShowPassword(false);
    }
}

QString Fido2PinDialog::pin() const
{
    return m_pinEdit ? m_pinEdit->text() : QString();
}

void Fido2PinDialog::openKeyManager()
{
    if (!m_quickUnlock) {
        return;
    }

    Fido2KeyDialog dialog(m_quickUnlock, this);
    dialog.exec();
    refreshDeviceStatus();
    m_pinEdit->setFocus();
}

void Fido2PinDialog::refreshDeviceStatus()
{
    Fido2DeviceInfo info;
    if (m_quickUnlock) {
        m_quickUnlock->queryDeviceInfo(info);
    }

    const QString name = info.displayName();
    m_deviceLabel->setText(name.isEmpty() ? tr("FIDO2 Security Key") : name);

    if (info.connected && info.pinRetries >= 0) {
        m_retriesLabel->setVisible(true);
        m_retriesLabel->setText(tr("Remaining PIN attempts: %n", "", info.pinRetries));
    } else {
        m_retriesLabel->setVisible(false);
    }
    adjustSize();
}
