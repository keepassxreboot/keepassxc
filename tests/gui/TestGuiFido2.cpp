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

#include "TestGuiFido2.h"

#include "core/Config.h"
#include "crypto/Crypto.h"
#include "crypto/CryptoHash.h"
#include "gui/Application.h"
#include "gui/ApplicationSettingsWidget.h"
#include "gui/DatabaseOpenWidget.h"
#include "gui/Fido2KeyDialog.h"
#include "gui/MessageWidget.h"
#include "gui/PasswordWidget.h"
#include "quickunlock/Fido2QuickUnlock.h"
#include "quickunlock/QuickUnlockInterface.h"
#include "util/TemporaryFile.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QLabel>
#include <QMessageAuthenticationCode>
#include <QPushButton>
#include <QTest>
#include <QUuid>

namespace
{
    class GuiMockFido2Backend final : public Fido2Backend
    {
    public:
        bool deviceConnected = true;
        bool supportsPin = true;
        bool hasPin = false;
        bool isWinHello = false;
        int pinRetries = 8;
        int minPinLength = 4;
        QString manufacturer = QStringLiteral("Yubico");
        QString product = QStringLiteral("YubiKey FIDO");
        QString expectedPin = QStringLiteral("123456");
        QByteArray knownCredentialId;

        bool hasSupportedDevice() const override
        {
            return deviceConnected;
        }

        bool queryDeviceInfo(Fido2DeviceInfo& info, QString& error) const override
        {
            info = {};
            error.clear();
            if (!deviceConnected) {
                return true;
            }
            info.connected = true;
            info.supportsHmacSecret = true;
            info.supportsPin = supportsPin;
            info.hasPin = !isWinHello && hasPin;
            info.isWinHello = isWinHello;
            info.pinRetries = info.hasPin ? pinRetries : -1;
            info.minPinLength = minPinLength;
            info.manufacturer = manufacturer;
            info.product = product;
            return true;
        }

        bool setPin(const QString& currentPin, const QString& newPin, QString& error) override
        {
            error.clear();
            if (!deviceConnected) {
                error = QStringLiteral("No device connected");
                return false;
            }
            if (isWinHello) {
                error = QStringLiteral("Managed by Windows");
                return false;
            }
            if (hasPin && currentPin != expectedPin) {
                --pinRetries;
                error = QStringLiteral("Current PIN is incorrect");
                return false;
            }
            expectedPin = newPin;
            hasPin = true;
            pinRetries = 8;
            return true;
        }

        bool createCredential(const QString& rpId,
                              const QString& rpName,
                              const QByteArray& userId,
                              const QString& userName,
                              const QString& pin,
                              QByteArray& credentialId,
                              bool& pinRequired,
                              QString& error) override
        {
            Q_UNUSED(rpName)
            Q_UNUSED(userId)
            Q_UNUSED(userName)
            pinRequired = false;
            error.clear();
            if (!deviceConnected) {
                error = QStringLiteral("No device connected");
                return false;
            }
            if (hasPin && pin != expectedPin) {
                pinRequired = true;
                error = QStringLiteral("PIN required");
                return false;
            }
            credentialId = CryptoHash::hash(rpId.toUtf8() + QByteArrayLiteral("gui-cred"), CryptoHash::Sha256);
            knownCredentialId = credentialId;
            return true;
        }

        bool evaluateHmacSecret(const QString& rpId,
                                const QByteArray& credentialId,
                                const QByteArray& salt,
                                const QString& pin,
                                QByteArray& secret,
                                bool& pinRequired,
                                bool& noCredentials,
                                QString& error) override
        {
            Q_UNUSED(rpId)
            pinRequired = false;
            noCredentials = false;
            error.clear();
            if (!deviceConnected) {
                error = QStringLiteral("No device connected");
                return false;
            }
            if (hasPin && pin != expectedPin) {
                pinRequired = true;
                error = QStringLiteral("PIN required");
                return false;
            }
            if (credentialId != knownCredentialId) {
                noCredentials = true;
                error = QStringLiteral("No credentials");
                return false;
            }
            secret = QMessageAuthenticationCode::hash(salt, credentialId, QCryptographicHash::Sha256);
            return true;
        }
    };
} // namespace

int main(int argc, char* argv[])
{
    Application app(argc, argv);
    app.setApplicationName(QStringLiteral("KeePassXC"));
    app.setQuitOnLastWindowClosed(false);
    TestGuiFido2 tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}

void TestGuiFido2::initTestCase()
{
    QVERIFY(Crypto::init());
    const auto configFile = TemporaryFile::createTempConfigFile();
    Config::createConfigFromFile(configFile, configFile);
}

void TestGuiFido2::testKeyDialogNoDevice()
{
    auto backend = std::make_unique<GuiMockFido2Backend>();
    backend->deviceConnected = false;
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    Fido2KeyDialog dialog(&quickUnlock);
    auto* deviceLabel = dialog.findChild<QLabel*>(QStringLiteral("deviceLabel"));
    auto* pinStatusLabel = dialog.findChild<QLabel*>(QStringLiteral("pinStatusLabel"));
    auto* clearButton = dialog.findChild<QPushButton*>(QStringLiteral("clearEnrollmentButton"));
    auto* applyPinButton = dialog.findChild<QPushButton*>(QStringLiteral("applyPinButton"));
    auto* newPinEdit = dialog.findChild<PasswordWidget*>(QStringLiteral("newPinEdit"));

    QVERIFY(deviceLabel && pinStatusLabel && clearButton && applyPinButton && newPinEdit);
    QVERIFY(deviceLabel->text().contains(QStringLiteral("No compatible FIDO2")));
    QVERIFY(!clearButton->isEnabled());
    QVERIFY(applyPinButton->isHidden());
    QVERIFY(newPinEdit->isHidden());
}

void TestGuiFido2::testKeyDialogSetAndChangePin()
{
    auto backend = std::make_unique<GuiMockFido2Backend>();
    auto* backendPtr = backend.get();
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    Fido2KeyDialog dialog(&quickUnlock);
    auto* deviceLabel = dialog.findChild<QLabel*>(QStringLiteral("deviceLabel"));
    auto* pinStatusLabel = dialog.findChild<QLabel*>(QStringLiteral("pinStatusLabel"));
    auto* currentPinEdit = dialog.findChild<PasswordWidget*>(QStringLiteral("currentPinEdit"));
    auto* newPinEdit = dialog.findChild<PasswordWidget*>(QStringLiteral("newPinEdit"));
    auto* confirmPinEdit = dialog.findChild<PasswordWidget*>(QStringLiteral("confirmPinEdit"));
    auto* applyPinButton = dialog.findChild<QPushButton*>(QStringLiteral("applyPinButton"));
    auto* resetInfoLabel = dialog.findChild<QLabel*>(QStringLiteral("resetInfoLabel"));
    auto* messageWidget = dialog.findChild<MessageWidget*>(QStringLiteral("messageWidget"));

    QVERIFY(deviceLabel && pinStatusLabel && currentPinEdit && newPinEdit && confirmPinEdit && applyPinButton
            && resetInfoLabel && messageWidget);
    QVERIFY(messageWidget->wordWrap());
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QCOMPARE(deviceLabel->text(), QStringLiteral("Yubico YubiKey FIDO"));
    QVERIFY(pinStatusLabel->text().contains(QStringLiteral("Not set")));
    QVERIFY(currentPinEdit->isHidden());
    QVERIFY(resetInfoLabel->isHidden());
    QCOMPARE(applyPinButton->text(), QStringLiteral("Set PIN"));
    QVERIFY(!applyPinButton->isEnabled());

    // Too short or mismatched PIN keeps Set PIN disabled
    newPinEdit->setText(QStringLiteral("123"));
    confirmPinEdit->setText(QStringLiteral("123"));
    QVERIFY(!applyPinButton->isEnabled());

    newPinEdit->setText(QStringLiteral("2468"));
    confirmPinEdit->setText(QStringLiteral("2469"));
    QVERIFY(!applyPinButton->isEnabled());

    // Matching valid PIN enables Set PIN and sets it on the key
    confirmPinEdit->setText(QStringLiteral("2468"));
    QVERIFY(applyPinButton->isEnabled());
    applyPinButton->click();

    QVERIFY(backendPtr->hasPin);
    QCOMPARE(backendPtr->expectedPin, QStringLiteral("2468"));
    QVERIFY(!currentPinEdit->isHidden());
    QVERIFY(!resetInfoLabel->isHidden());
    QCOMPARE(applyPinButton->text(), QStringLiteral("Change PIN"));
    QVERIFY(pinStatusLabel->text().contains(QStringLiteral("8")));
    QVERIFY(newPinEdit->text().isEmpty());

    // Wrong current PIN shows an error message and decrements retries
    currentPinEdit->setText(QStringLiteral("0000"));
    newPinEdit->setText(QStringLiteral("9876"));
    confirmPinEdit->setText(QStringLiteral("9876"));
    QVERIFY(applyPinButton->isEnabled());
    applyPinButton->click();
    QCOMPARE(backendPtr->expectedPin, QStringLiteral("2468"));
    QVERIFY(pinStatusLabel->text().contains(QStringLiteral("7")));

    // Correct current PIN changes the PIN and resets retries
    currentPinEdit->setText(QStringLiteral("2468"));
    newPinEdit->setText(QStringLiteral("9876"));
    confirmPinEdit->setText(QStringLiteral("9876"));
    applyPinButton->click();
    QCOMPARE(backendPtr->expectedPin, QStringLiteral("9876"));
    QVERIFY(pinStatusLabel->text().contains(QStringLiteral("8")));
    QVERIFY(currentPinEdit->text().isEmpty());

    // Ensure wrapped labels and message banner fit within their parents without clipping or horizontal overflow
    QCoreApplication::processEvents();
    const auto labels = dialog.findChildren<QLabel*>();
    for (QLabel* label : labels) {
        if (label->isVisible() && label->wordWrap() && label->width() > 0) {
            QVERIFY2(label->height() >= label->heightForWidth(label->width()),
                     qPrintable(QStringLiteral("Wrapped label clipped vertically: %1").arg(label->objectName())));
            QVERIFY2(label->geometry().right() <= label->parentWidget()->rect().right(),
                     qPrintable(QStringLiteral("Label overflowed horizontally: %1").arg(label->objectName())));
        }
    }
}

void TestGuiFido2::testKeyDialogWindowsHelloAndUnsupportedPin()
{
    auto backend = std::make_unique<GuiMockFido2Backend>();
    auto* backendPtr = backend.get();
    backendPtr->isWinHello = true;
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    Fido2KeyDialog dialog(&quickUnlock);
    auto* pinStatusLabel = dialog.findChild<QLabel*>(QStringLiteral("pinStatusLabel"));
    auto* applyPinButton = dialog.findChild<QPushButton*>(QStringLiteral("applyPinButton"));
    auto* refreshButton = dialog.findChild<QPushButton*>(QStringLiteral("refreshButton"));

    QVERIFY(pinStatusLabel && applyPinButton && refreshButton);
    QVERIFY(pinStatusLabel->text().contains(QStringLiteral("Windows Security")));
    QVERIFY(applyPinButton->isHidden());

    backendPtr->isWinHello = false;
    backendPtr->supportsPin = false;
    refreshButton->click();
    QVERIFY(pinStatusLabel->text().contains(QStringLiteral("Not supported")));
    QVERIFY(applyPinButton->isHidden());
}

void TestGuiFido2::testKeyDialogClearEnrollment()
{
    Fido2QuickUnlock quickUnlock(std::make_unique<GuiMockFido2Backend>(), false);
    const QUuid dbUuid = QUuid::createUuid();
    QVERIFY(quickUnlock.setKey(dbUuid, QByteArrayLiteral("gui-enroll-key")));

    Fido2KeyDialog dialog(&quickUnlock);
    auto* enrollmentLabel = dialog.findChild<QLabel*>(QStringLiteral("enrollmentLabel"));
    auto* clearButton = dialog.findChild<QPushButton*>(QStringLiteral("clearEnrollmentButton"));
    QVERIFY(enrollmentLabel && clearButton);
    QVERIFY(enrollmentLabel->text().contains(QStringLiteral("Enrolled")));
    QVERIFY(clearButton->isEnabled());

    clearButton->click();
    QVERIFY(quickUnlock.cachedCredentialId().isEmpty());
    QVERIFY(!quickUnlock.hasKey(dbUuid));
    QVERIFY(enrollmentLabel->text().contains(QStringLiteral("Not enrolled")));
    QVERIFY(!clearButton->isEnabled());
}

void TestGuiFido2::testPinDialog()
{
    auto backend = std::make_unique<GuiMockFido2Backend>();
    backend->hasPin = true;
    backend->pinRetries = 5;
    Fido2QuickUnlock quickUnlock(std::move(backend), false);

    Fido2PinDialog dialog(&quickUnlock, QStringLiteral("Enter the existing FIDO2 PIN:"), false);
    auto* deviceLabel = dialog.findChild<QLabel*>(QStringLiteral("deviceLabel"));
    auto* retriesLabel = dialog.findChild<QLabel*>(QStringLiteral("retriesLabel"));
    auto* pinEdit = dialog.findChild<PasswordWidget*>(QStringLiteral("pinEdit"));
    auto* buttonBox = dialog.findChild<QDialogButtonBox*>(QStringLiteral("buttonBox"));
    auto* manageButton = dialog.findChild<QPushButton*>(QStringLiteral("manageKeyButton"));

    QVERIFY(deviceLabel && retriesLabel && pinEdit && buttonBox && manageButton);
    QCOMPARE(deviceLabel->text(), QStringLiteral("Yubico YubiKey FIDO"));
    QVERIFY(!retriesLabel->isHidden());
    QVERIFY(retriesLabel->text().contains(QStringLiteral("5")));
    QVERIFY(!buttonBox->button(QDialogButtonBox::Ok)->isEnabled());

    pinEdit->setText(QStringLiteral("2468"));
    QVERIFY(buttonBox->button(QDialogButtonBox::Ok)->isEnabled());
    QCOMPARE(dialog.pin(), QStringLiteral("2468"));

    // Clicking Manage Security Key opens Fido2KeyDialog modally and refreshes status upon close
    bool managerOpened = false;
    QTimer closeModalTimer;
    closeModalTimer.setInterval(10);
    QObject::connect(&closeModalTimer, &QTimer::timeout, [&]() {
        if (auto* keyDialog = qobject_cast<Fido2KeyDialog*>(QApplication::activeModalWidget())) {
            managerOpened = true;
            closeModalTimer.stop();
            keyDialog->reject();
        }
    });
    closeModalTimer.start();
    manageButton->click();
    closeModalTimer.stop();
    QVERIFY(managerOpened);

    // Retry dialog with unknown retry count hides the remaining-attempts label
    auto backendNoRetries = std::make_unique<GuiMockFido2Backend>();
    backendNoRetries->hasPin = true;
    backendNoRetries->pinRetries = -1;
    Fido2QuickUnlock quickUnlockNoRetries(std::move(backendNoRetries), false);
    Fido2PinDialog retryDialog(&quickUnlockNoRetries, QStringLiteral("Incorrect PIN:"), true);
    auto* retryHint = retryDialog.findChild<QLabel*>(QStringLiteral("hintLabel"));
    auto* retryAttempts = retryDialog.findChild<QLabel*>(QStringLiteral("retriesLabel"));
    QVERIFY(retryHint && retryAttempts);
    QVERIFY(retryHint->text().contains(QStringLiteral("Enter the existing FIDO2 PIN")));
    QVERIFY(retryAttempts->isHidden());
}

void TestGuiFido2::testSettingsWidgetFido2Controls()
{
    config()->set(Config::Security_QuickUnlock, true);
    config()->set(Config::Security_QuickUnlockProvider, quickUnlockProviderId(QuickUnlockProvider::Fido2));
    setQuickUnlockProvider(QuickUnlockProvider::Fido2);

    ApplicationSettingsWidget settings;
    settings.loadSettings();

    auto* quickUnlockCheck = settings.findChild<QCheckBox*>(QStringLiteral("quickUnlockCheckBox"));
    auto* providerCombo = settings.findChild<QComboBox*>(QStringLiteral("quickUnlockProviderComboBox"));
    auto* manageButton = settings.findChild<QPushButton*>(QStringLiteral("manageFido2KeyButton"));

    QVERIFY(quickUnlockCheck && providerCombo && manageButton);
    QVERIFY(quickUnlockCheck->isEnabled());
    QVERIFY(quickUnlockCheck->isChecked());
    QCOMPARE(providerCombo->currentData().toString(), QStringLiteral("fido2"));
    QVERIFY(!manageButton->isHidden());
    QVERIFY(manageButton->isEnabled());

    quickUnlockCheck->setChecked(false);
    QVERIFY(!providerCombo->isEnabled());
    QVERIFY(!manageButton->isEnabled());

    quickUnlockCheck->setChecked(true);
    QVERIFY(providerCombo->isEnabled());
    QVERIFY(manageButton->isEnabled());

    // Switching away from FIDO2 hides Manage Security Key button
    const int platformIdx = providerCombo->findData(quickUnlockProviderId(QuickUnlockProvider::Platform));
    if (platformIdx >= 0) {
        providerCombo->setCurrentIndex(platformIdx);
        QVERIFY(manageButton->isHidden());

        const int fido2Idx = providerCombo->findData(quickUnlockProviderId(QuickUnlockProvider::Fido2));
        providerCombo->setCurrentIndex(fido2Idx);
        QVERIFY(!manageButton->isHidden());
    }
}

void TestGuiFido2::testDatabaseOpenWidgetPromptTransitions()
{
    DatabaseOpenWidget openWidget;
    openWidget.show();
    QVERIFY(QTest::qWaitForWindowExposed(&openWidget));

    auto* messageWidget = openWidget.findChild<MessageWidget*>(QStringLiteral("messageWidget"));
    QVERIFY(messageWidget);
    QVERIFY(!messageWidget->isVisible());

    auto* fido2 = getQuickUnlock(QuickUnlockProvider::Fido2);
    QVERIFY(fido2);

    // Emit Step 1 -> completed -> Step 2 back-to-back to ensure the Step 2 banner stays visible
    emit fido2->userInteractionRequest(QStringLiteral("Step 1 of 2: Touch key"));
    QVERIFY(messageWidget->isVisible());
    QCOMPARE(messageWidget->text(), QStringLiteral("Step 1 of 2: Touch key"));

    emit fido2->userInteractionCompleted();
    QVERIFY(!messageWidget->isVisible());

    emit fido2->userInteractionRequest(QStringLiteral("Step 2 of 2: Touch key again"));
    QVERIFY(messageWidget->isVisible());
    QCOMPARE(messageWidget->text(), QStringLiteral("Step 2 of 2: Touch key again"));

    emit fido2->userInteractionCompleted();
    QVERIFY(!messageWidget->isVisible());
}
