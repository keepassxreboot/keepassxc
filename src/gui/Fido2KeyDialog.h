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

#ifndef KEEPASSXC_FIDO2KEYDIALOG_H
#define KEEPASSXC_FIDO2KEYDIALOG_H

#include "quickunlock/Fido2QuickUnlock.h"

#include <QDialog>
#include <QString>

class MessageWidget;
class PasswordWidget;
class QDialogButtonBox;
class QGroupBox;
class QLabel;
class QPushButton;

class Fido2KeyDialog : public QDialog
{
    Q_OBJECT
    Q_DISABLE_COPY(Fido2KeyDialog)

public:
    explicit Fido2KeyDialog(Fido2QuickUnlock* quickUnlock, QWidget* parent = nullptr);
    ~Fido2KeyDialog() override;

private slots:
    void refreshDeviceInfo();
    void applyPinChange();
    void clearEnrollment();
    void updatePinButtonState();

private:
    void clearPinFields();

    Fido2QuickUnlock* m_quickUnlock = nullptr;
    Fido2DeviceInfo m_deviceInfo;

    MessageWidget* m_messageWidget = nullptr;
    QLabel* m_deviceLabel = nullptr;
    QLabel* m_pinStatusLabel = nullptr;
    QLabel* m_enrollmentLabel = nullptr;
    QPushButton* m_refreshButton = nullptr;
    QPushButton* m_clearEnrollmentButton = nullptr;

    QGroupBox* m_pinGroupBox = nullptr;
    QLabel* m_pinDescriptionLabel = nullptr;
    QLabel* m_currentPinLabel = nullptr;
    PasswordWidget* m_currentPinEdit = nullptr;
    QLabel* m_newPinLabel = nullptr;
    PasswordWidget* m_newPinEdit = nullptr;
    QLabel* m_confirmPinLabel = nullptr;
    PasswordWidget* m_confirmPinEdit = nullptr;
    QPushButton* m_applyPinButton = nullptr;
    QLabel* m_resetInfoLabel = nullptr;
};

class Fido2PinDialog : public QDialog
{
    Q_OBJECT
    Q_DISABLE_COPY(Fido2PinDialog)

public:
    explicit Fido2PinDialog(Fido2QuickUnlock* quickUnlock,
                            const QString& prompt,
                            bool isRetry,
                            QWidget* parent = nullptr);
    ~Fido2PinDialog() override;

    QString pin() const;

private slots:
    void openKeyManager();

private:
    void refreshDeviceStatus();

    Fido2QuickUnlock* m_quickUnlock = nullptr;
    QLabel* m_deviceLabel = nullptr;
    QLabel* m_retriesLabel = nullptr;
    PasswordWidget* m_pinEdit = nullptr;
    QDialogButtonBox* m_buttonBox = nullptr;
};

#endif // KEEPASSXC_FIDO2KEYDIALOG_H
