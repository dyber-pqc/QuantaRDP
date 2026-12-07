# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Dyber, Inc.
# QuantaRDP installer (MSI via CPack + WiX .NET tool, v4 or later).
# Selected automatically by the root CMakeLists.txt because this client's vendor
# matches VENDOR (see ModuleOptions.cmake). Build with: cpack -G WIX
#
# Prerequisites: dotnet tool install --global wix --version 6.0.2
#                wix extension add --global WixToolset.UI.wixext/6.0.2

configure_file("${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_BINARY_DIR}/LICENSE.txt" COPYONLY)

set(DYBER_PACKAGE_ICON "${PROJECT_SOURCE_DIR}/client/QuantaRDP/res/dyber.ico")
if(NOT EXISTS "${DYBER_PACKAGE_ICON}")
  set(DYBER_PACKAGE_ICON "${PROJECT_SOURCE_DIR}/resources/FreeRDP.ico")
endif()

set(CPACK_GENERATOR "WIX")
set(CPACK_PACKAGE_NAME "QuantaRDP")
set(CPACK_PACKAGE_VENDOR "Dyber, Inc.")
set(CPACK_PACKAGE_CONTACT "Dyber, Inc. <security@dyber.org>")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://dyber.org")
# MSI ProductVersion must be numeric major.minor.build
set(CPACK_PACKAGE_VERSION "${FREERDP_VERSION_MAJOR}.${FREERDP_VERSION_MINOR}.${FREERDP_VERSION_REVISION}")
set(CPACK_PACKAGE_VERSION_MAJOR ${FREERDP_VERSION_MAJOR})
set(CPACK_PACKAGE_VERSION_MINOR ${FREERDP_VERSION_MINOR})
set(CPACK_PACKAGE_VERSION_PATCH ${FREERDP_VERSION_REVISION})
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "QuantaRDP - Remote Desktop client with post-quantum TLS (based on FreeRDP)")
set(CPACK_PACKAGE_INSTALL_DIRECTORY "QuantaRDP")
set(CPACK_PACKAGE_FILE_NAME "QuantaRDP-${CPACK_PACKAGE_VERSION}-x64")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_BINARY_DIR}/LICENSE.txt")
set(CPACK_PACKAGE_EXECUTABLES "QuantaRDP" "QuantaRDP")

# Ship only the client (exe, launcher, policy files) - no static libs/headers.
set(CPACK_COMPONENTS_ALL client)
set(CPACK_COMPONENT_CLIENT_DISPLAY_NAME "QuantaRDP")
set(CPACK_COMPONENT_CLIENT_DESCRIPTION "Remote Desktop client, connection launcher and security policies")
set(CPACK_COMPONENT_CLIENT_REQUIRED ON)

set(CPACK_WIX_VERSION 4)
set(CPACK_WIX_ARCHITECTURE x64)
set(CPACK_WIX_INSTALL_SCOPE perMachine)
# Never change: lets new MSIs upgrade old installs in place.
set(CPACK_WIX_UPGRADE_GUID "89736A8C-34B9-4676-87CB-0C5B82A4B91D")
set(CPACK_WIX_PRODUCT_ICON "${DYBER_PACKAGE_ICON}")
set(CPACK_WIX_PROGRAM_MENU_FOLDER "QuantaRDP")
set(CPACK_WIX_PROPERTY_ARPCOMMENTS "Post-quantum Remote Desktop client by Dyber, Inc. (based on FreeRDP)")
set(CPACK_WIX_PROPERTY_ARPURLINFOABOUT "https://dyber.org")
set(CPACK_WIX_PROPERTY_ARPHELPLINK "https://github.com/dyber-pqc/QuantaRDP")
set(CPACK_WIX_PROPERTY_ARPURLUPDATEINFO "https://github.com/dyber-pqc/QuantaRDP/releases")
set(CPACK_WIX_PROPERTY_ARPCONTACT "security@dyber.org")
set(CPACK_WIX_PATCH_FILE "${PROJECT_SOURCE_DIR}/client/QuantaRDP/installer/wix-patch.xml")

# Code signing (no-op unless DYBER_SIGN_* environment variables are set; see quantardp/cpack-sign.cmake)
set(CPACK_PRE_BUILD_SCRIPTS "${PROJECT_SOURCE_DIR}/quantardp/cpack-sign.cmake")
set(CPACK_POST_BUILD_SCRIPTS "${PROJECT_SOURCE_DIR}/quantardp/cpack-sign.cmake")

include(CPack)
