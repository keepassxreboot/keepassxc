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

#ifndef TEST_IMPORTS_H
#define TEST_IMPORTS_H

#include <QObject>

class TestImports : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void testOPUX();
    void testOPVault();
    void testOpData01_data();
    void testOpData01();
    void testOpData01Invalid_data();
    void testOpData01Invalid();
    void testOpData01Truncated();
    void testBitwarden();
    void testBitwardenEncrypted();
    void testBitwardenPasskey();
    void testBitwardenNestedFolders();
    void testBitwardenExportRoundTrip();
    void testBitwardenEncryptedExportRoundTrip();
    void testPasswordManagerJsonImports();
    void testPasswordManagerXmlAndXxeGuard();
    void testProtonPass();
};

#endif /* TEST_IMPORTS_H */
