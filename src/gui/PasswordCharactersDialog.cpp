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

#include "PasswordCharactersDialog.h"
#include "ui_PasswordCharactersDialog.h"

#include "gui/Clipboard.h"
#include "gui/Font.h"
#include "gui/GuiTools.h"

#include <QLabel>
#include <QScrollBar>
#include <QToolButton>

namespace
{
    // Far beyond any site asking for individual characters, but stops huge values from stalling the UI
    constexpr int MaximumCharacters = 256;
} // namespace

PasswordCharactersDialog::PasswordCharactersDialog(const QString& password, QWidget* parent)
    : QDialog(parent)
    , m_ui(new Ui::PasswordCharactersDialog())
{
    m_ui->setupUi(this);

    // Count code points rather than UTF-16 units so that e.g. emoji take a single position
    int position = 0;
    const auto codePoints = password.toUcs4();
    for (const auto codePoint : codePoints.mid(0, MaximumCharacters)) {
        m_ui->charactersLayout->addWidget(createCharacterCell(++position, codePoint));
    }
    if (codePoints.size() > MaximumCharacters) {
        m_ui->hintLabel->setText(tr("Only the first %1 characters are shown.").arg(MaximumCharacters) + " "
                                 + m_ui->hintLabel->text());
    }
    // Keep short passwords packed to the left
    m_ui->charactersLayout->addStretch();

    connect(m_ui->buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

PasswordCharactersDialog::~PasswordCharactersDialog() = default;

QWidget* PasswordCharactersDialog::createCharacterCell(int position, uint codePoint)
{
    auto cell = new QWidget();
    auto layout = new QVBoxLayout(cell);
    layout->setContentsMargins(0, 0, 0, 0);

    auto positionLabel = new QLabel(QString::number(position), cell);
    positionLabel->setAlignment(Qt::AlignCenter);

    const char32_t ucs4 = codePoint;
    const auto character = QString::fromUcs4(&ucs4, 1);

    auto button = new QToolButton(cell);
    button->setObjectName(QString("characterButton%1").arg(position));
    // Make invisible characters tell-tale: a symbol for a plain space, the code point for anything else
    auto text = character;
    if (codePoint == ' ') {
        text = QString(QChar(0x2423));
    } else if (QChar::isSpace(codePoint) || !QChar::isPrint(codePoint)) {
        text = QString("U+%1").arg(codePoint, 4, 16, QChar('0')).toUpper();
    }
    // Stop "&" from being treated as a mnemonic marker
    button->setText(text.replace("&", "&&"));

    auto font = Font::fixedFont();
    font.setPointSize(font.pointSize() * 2);
    button->setFont(font);
    button->setMinimumSize(button->sizeHint().height(), button->sizeHint().height());

    // A style sheet is needed here, the application style sheet overrides palette changes
    const auto color = GuiTools::passwordCharacterColor(codePoint);
    button->setStyleSheet(QString("QToolButton { color: %1; }").arg(color.name()));

    const auto type = characterType(codePoint);
    button->setToolTip(tr("Copy character %1").arg(position));
    button->setAccessibleName(tr("Character %1: %2 %3").arg(QString::number(position), type, character));
    connect(button, &QToolButton::clicked, this, [character] { clipboard()->setText(character); });

    auto typeLabel = new QLabel(type, cell);
    typeLabel->setObjectName(QString("typeLabel%1").arg(position));
    typeLabel->setAlignment(Qt::AlignCenter);

    layout->addWidget(positionLabel);
    layout->addWidget(button, 0, Qt::AlignCenter);
    layout->addWidget(typeLabel);

    return cell;
}

QString PasswordCharactersDialog::characterType(uint codePoint)
{
    if (QChar::isDigit(codePoint)) {
        return tr("digit", "Type of a password character");
    }
    if (QChar::isUpper(codePoint)) {
        return tr("upper", "Type of a password character: upper case letter");
    }
    if (QChar::isLower(codePoint)) {
        return tr("lower", "Type of a password character: lower case letter");
    }
    if (QChar::isLetter(codePoint)) {
        return tr("letter", "Type of a password character: letter without case");
    }
    if (codePoint == ' ') {
        return tr("space", "Type of a password character");
    }
    if (QChar::isSpace(codePoint) || !QChar::isPrint(codePoint)) {
        return tr("other", "Type of a password character: invisible or control character");
    }
    return tr("symbol", "Type of a password character");
}

void PasswordCharactersDialog::showEvent(QShowEvent* event)
{
    // Widen to fit the password, up to a limit after which the characters scroll horizontally
    constexpr int maximumWidth = 800;
    const auto content = m_ui->scrollArea->widget()->sizeHint();
    m_ui->scrollArea->setMinimumHeight(content.height() + m_ui->scrollArea->horizontalScrollBar()->sizeHint().height());
    const auto margins = layout()->contentsMargins();
    const int fittedWidth = content.width() + margins.left() + margins.right();
    // Not qBound: with large fonts the minimum width can exceed the maximum
    resize(qMax(sizeHint().width(), qMin(fittedWidth, maximumWidth)), sizeHint().height());

    QDialog::showEvent(event);
}
