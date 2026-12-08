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

#include "autotype/mac/MacVirtualKeyboard.h"
#include <QTest>

class TestMacVirtualKeyboard : public QObject
{
    Q_OBJECT

private slots:
    void testPrintableAscii_data();
    void testPrintableAscii();
    void testUnsupportedCharacters();
};

void TestMacVirtualKeyboard::testPrintableAscii_data()
{
    QTest::addColumn<QChar>("character");
    QTest::addColumn<int>("expectedKeyCode");
    QTest::addColumn<bool>("expectedShift");

    // Expected physical key codes, indexed by ASCII value starting at space.
    // These are independent of the production mapping tables.
    static constexpr int expectedCodes[] = {49, 18, 39, 20, 21, 23, 26, 39, 25, 29, 28, 24, 43, 27, 47, 44, 29, 18, 19,
                                            20, 21, 23, 22, 26, 28, 25, 41, 41, 43, 24, 47, 44, 19, 0,  11, 8,  2,  14,
                                            3,  5,  4,  34, 38, 40, 37, 46, 45, 31, 35, 12, 15, 1,  17, 32, 9,  13, 7,
                                            16, 6,  33, 42, 30, 22, 27, 50, 0,  11, 8,  2,  14, 3,  5,  4,  34, 38, 40,
                                            37, 46, 45, 31, 35, 12, 15, 1,  17, 32, 9,  13, 7,  16, 6,  33, 42, 30, 50};
    static_assert(sizeof(expectedCodes) / sizeof(expectedCodes[0]) == 95);

    const QString shiftedSymbols = QStringLiteral("!@#$%^&*()_+{}|:\"<>?~");
    for (int ascii = 32; ascii <= 126; ++ascii) {
        const QChar character(static_cast<ushort>(ascii));
        const bool shift = (ascii >= 'A' && ascii <= 'Z') || shiftedSymbols.contains(character);
        const auto rowName = QByteArray::number(ascii);
        QTest::newRow(rowName.constData()) << character << expectedCodes[ascii - 32] << shift;
    }
}

void TestMacVirtualKeyboard::testPrintableAscii()
{
    QFETCH(QChar, character);
    QFETCH(int, expectedKeyCode);
    QFETCH(bool, expectedShift);
    CGKeyCode keyCode = 0;
    bool shift = false;
    QVERIFY(MacVirtualKeyboard::mapCharacter(character, keyCode, shift));
    QCOMPARE(static_cast<int>(keyCode), expectedKeyCode);
    QCOMPARE(shift, expectedShift);
}

void TestMacVirtualKeyboard::testUnsupportedCharacters()
{
    const ushort unsupported[] = {0, 9, 10, 13, 31, 127, 0x00E4, 0x20AC, 0x4E2D, 0xD83D, 0xDE00};
    for (auto value : unsupported) {
        CGKeyCode keyCode = 0;
        bool shift = false;
        QVERIFY(!MacVirtualKeyboard::mapCharacter(QChar(value), keyCode, shift));
    }
}

QTEST_GUILESS_MAIN(TestMacVirtualKeyboard)
#include "TestMacVirtualKeyboard.moc"
