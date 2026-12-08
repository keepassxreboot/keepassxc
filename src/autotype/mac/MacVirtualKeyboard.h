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

#ifndef KEEPASSXC_MACVIRTUALKEYBOARD_H
#define KEEPASSXC_MACVIRTUALKEYBOARD_H

#include <Carbon/Carbon.h>
#include <QString>

namespace MacVirtualKeyboard
{
    // Translate printable US ANSI ASCII to a physical key and Shift state.
    inline bool mapCharacter(QChar character, CGKeyCode& keyCode, bool& shift)
    {
        const auto ch = character.unicode();
        keyCode = 0xFFFF;
        shift = false;

        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z')) {
            shift = ch >= 'A' && ch <= 'Z';
            static constexpr CGKeyCode letterCodes[] = {
                kVK_ANSI_A, kVK_ANSI_B, kVK_ANSI_C, kVK_ANSI_D, kVK_ANSI_E, kVK_ANSI_F, kVK_ANSI_G,
                kVK_ANSI_H, kVK_ANSI_I, kVK_ANSI_J, kVK_ANSI_K, kVK_ANSI_L, kVK_ANSI_M, kVK_ANSI_N,
                kVK_ANSI_O, kVK_ANSI_P, kVK_ANSI_Q, kVK_ANSI_R, kVK_ANSI_S, kVK_ANSI_T, kVK_ANSI_U,
                kVK_ANSI_V, kVK_ANSI_W, kVK_ANSI_X, kVK_ANSI_Y, kVK_ANSI_Z};
            keyCode = letterCodes[character.toUpper().unicode() - 'A'];
        } else if (ch == ' ') {
            keyCode = kVK_Space;
        } else {
            static const QString unshifted = QStringLiteral("`1234567890-=[]\\;',./");
            static const QString shifted = QStringLiteral("~!@#$%^&*()_+{}|:\"<>?");
            static constexpr CGKeyCode keyCodes[] = {
                kVK_ANSI_Grave,     kVK_ANSI_1,         kVK_ANSI_2,     kVK_ANSI_3,           kVK_ANSI_4,
                kVK_ANSI_5,         kVK_ANSI_6,         kVK_ANSI_7,     kVK_ANSI_8,           kVK_ANSI_9,
                kVK_ANSI_0,         kVK_ANSI_Minus,     kVK_ANSI_Equal, kVK_ANSI_LeftBracket, kVK_ANSI_RightBracket,
                kVK_ANSI_Backslash, kVK_ANSI_Semicolon, kVK_ANSI_Quote, kVK_ANSI_Comma,       kVK_ANSI_Period,
                kVK_ANSI_Slash};

            auto index = unshifted.indexOf(character);
            if (index < 0) {
                index = shifted.indexOf(character);
                shift = true;
            }
            if (index >= 0) {
                keyCode = keyCodes[index];
            }
        }

        return keyCode != 0xFFFF;
    }
} // namespace MacVirtualKeyboard

#endif // KEEPASSXC_MACVIRTUALKEYBOARD_H
