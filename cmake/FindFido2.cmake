#  Copyright (C) 2026 KeePassXC Team <team@keepassxc.org>
#
#  This program is free software: you can redistribute it and/or modify
#  it under the terms of the GNU General Public License as published by
#  the Free Software Foundation, either version 2 or (at your option)
#  version 3 of the License.
#
#  This program is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with this program.  If not, see <http://www.gnu.org/licenses/>.

find_package(PkgConfig QUIET)
if(PkgConfig_FOUND)
    pkg_check_modules(PC_FIDO2 QUIET libfido2)
endif()

find_path(FIDO2_INCLUDE_DIRS fido.h
    HINTS
        ${PC_FIDO2_INCLUDE_DIRS}
        ${CMAKE_C_IMPLICIT_INCLUDE_DIRECTORIES}
        /usr/local/include
        /opt/homebrew/include)

find_library(FIDO2_LIBRARY NAMES fido2 fido2_static libfido2
    HINTS
        ${PC_FIDO2_LIBRARY_DIRS}
        ${CMAKE_C_IMPLICIT_LINK_DIRECTORIES}
        /usr/local/lib
        /opt/homebrew/lib)

if(FIDO2_LIBRARY)
    set(FIDO2_LIBRARIES ${FIDO2_LIBRARY})

    # Resolve transitive dependencies when linking libfido2 statically (e.g. Windows/macOS via vcpkg).
    find_library(FIDO2_CBOR_LIBRARY NAMES cbor libcbor
        HINTS
            ${PC_FIDO2_LIBRARY_DIRS}
            ${CMAKE_C_IMPLICIT_LINK_DIRECTORIES}
            /usr/local/lib
            /opt/homebrew/lib)
    if(FIDO2_CBOR_LIBRARY)
        list(APPEND FIDO2_LIBRARIES ${FIDO2_CBOR_LIBRARY})
    endif()

    find_package(OpenSSL QUIET)
    if(TARGET OpenSSL::Crypto)
        list(APPEND FIDO2_LIBRARIES OpenSSL::Crypto)
    elseif(OPENSSL_CRYPTO_LIBRARY)
        list(APPEND FIDO2_LIBRARIES ${OPENSSL_CRYPTO_LIBRARY})
    endif()

    if(WIN32)
        list(APPEND FIDO2_LIBRARIES wsock32 ws2_32 bcrypt setupapi hid)
    elseif(APPLE)
        list(APPEND FIDO2_LIBRARIES "-framework CoreFoundation" "-framework IOKit")
    endif()
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(Fido2 DEFAULT_MSG FIDO2_LIBRARIES FIDO2_INCLUDE_DIRS)

mark_as_advanced(FIDO2_LIBRARIES FIDO2_LIBRARY FIDO2_CBOR_LIBRARY FIDO2_INCLUDE_DIRS)
