# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Dyber, Inc.
#
# QuantaRDP - mstsc-style connection launcher for the FreeRDP SDL3 client.
if(NOT TARGET sdl3-freerdp)
  message(FATAL_ERROR "QuantaRDP launcher requires the SDL3 client (WITH_CLIENT_SDL3=ON)")
endif()

enable_language(CXX) # the root project only enables C; CXX in sibling dirs is not visible here

set(MODULE_NAME "quantardp")

# Brand the session client too: bin\QuantaRDP-session.exe instead of sdl3-freerdp.exe.
set_target_properties(sdl3-freerdp PROPERTIES OUTPUT_NAME "QuantaRDP-session")

set(DYBER_ICON "${CMAKE_CURRENT_SOURCE_DIR}/res/dyber.ico" CACHE FILEPATH "Launcher/installer icon")
if(NOT EXISTS "${DYBER_ICON}")
  set(DYBER_ICON "${PROJECT_SOURCE_DIR}/resources/FreeRDP.ico")
endif()
file(TO_CMAKE_PATH "${DYBER_ICON}" DYBER_ICON_RC)

# Session client icon. SDL uses the exe's first icon for its window class (and Explorer
# and the taskbar show it), so an ICON resource is all the session window needs.
set(SESSION_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/session-icon.rc")
file(CONFIGURE OUTPUT "${SESSION_ICON_RC}" CONTENT "1 ICON \"${DYBER_ICON_RC}\"\n" @ONLY)
target_sources(sdl3-freerdp PRIVATE "${SESSION_ICON_RC}")

# Entra ID sign-in window (WebView2 helper): its window class loads icon IDI_APPLICATION (32512)
# from the helper's own resources, so give it the Dyber icon under that ID.
if(TARGET freerdp-webview-aad-helper)
  set(AAD_HELPER_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/aad-helper-icon.rc")
  file(CONFIGURE OUTPUT "${AAD_HELPER_ICON_RC}" CONTENT "32512 ICON \"${DYBER_ICON_RC}\"\n" @ONLY)
  target_sources(freerdp-webview-aad-helper PRIVATE "${AAD_HELPER_ICON_RC}")
endif()

# Logo in the session's SDL dialogs (connecting, certificate, credential prompts).
# Upstream compiles resources/FreeRDP_Icon.svg into client/SDL/common/res; we replace the
# generated source with our PNG under the same resource name. SDL_image detects the format
# from the data, so the dialogs load the PNG. Upstream files stay untouched.
set(DYBER_LOGO_PNG "${CMAKE_CURRENT_SOURCE_DIR}/res/dyber-logo-256.png")
file(TO_CMAKE_PATH "${DYBER_LOGO_PNG}" DYBER_LOGO_RC)
if(SDL_USE_COMPILED_RESOURCES AND WITH_SDL_IMAGE_DIALOGS AND EXISTS "${DYBER_LOGO_PNG}")
  include(ConvertFileToHexArray)
  set(FILENAME "FreeRDP_Icon.svg")
  set(CLASSNAME "FreeRDP_Icon_svg")
  set(CLASSTYPE "images")
  file_to_hex_array("${DYBER_LOGO_PNG}" FILEDATA)
  set(SDL_RES_DIR "${PROJECT_BINARY_DIR}/client/SDL/common/res")
  set(SDL_RES_TEMPLATE "${PROJECT_SOURCE_DIR}/client/SDL/common/res/resource.cpp.in")
  # cfg/ holds the per-configuration copies that the ct-* targets copy into bin/.
  set(_cfgs ${CMAKE_CONFIGURATION_TYPES})
  if(NOT _cfgs)
    set(_cfgs ${CMAKE_BUILD_TYPE})
  endif()
  foreach(_cfg ${_cfgs})
    configure_file("${SDL_RES_TEMPLATE}" "${SDL_RES_DIR}/cfg/FreeRDP_Icon_svg.cpp_${_cfg}" @ONLY)
  endforeach()
  configure_file("${SDL_RES_TEMPLATE}" "${SDL_RES_DIR}/bin/FreeRDP_Icon_svg.cpp" @ONLY)
  unset(FILEDATA)
endif()

# Native Windows dialogs in the session: the Windows Security sign-in prompt (with "Remember
# me" in Credential Manager) and task dialogs for certificates and messages, instead of the
# SDL-drawn ones. Hooked into client/SDL/SDL3/dialogs/sdl_dialogs.cpp under
# QUANTARDP_NATIVE_DIALOGS. Task dialogs need common controls v6 in the manifest.
# The hooks live in the sdl3-dialogs library, so the define and sources go on that target.
if(NOT TARGET sdl3-dialogs)
  message(FATAL_ERROR "QuantaRDP needs the SDL3 client's sdl3-dialogs library")
endif()
target_sources(sdl3-dialogs PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/session/native_dialogs.cpp
                                    ${CMAKE_CURRENT_SOURCE_DIR}/session/native_dialogs.h)
target_compile_definitions(sdl3-dialogs PRIVATE QUANTARDP_NATIVE_DIALOGS)
target_include_directories(sdl3-dialogs PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/session)
target_link_libraries(sdl3-dialogs PRIVATE credui comctl32)

# Connection bar of full-screen sessions (pin, minimize, leave full screen, disconnect), drawn
# with the launcher's Fluent theme helpers. Hooked into client/SDL/SDL3/sdl_context.cpp under
# QUANTARDP_CONNECTION_BAR.
add_library(quantardp-sessionui STATIC session/connection_bar.cpp session/connection_bar.h launcher/theme.cpp
                                       launcher/theme.hpp
)
target_compile_features(quantardp-sessionui PRIVATE cxx_std_17)
target_include_directories(quantardp-sessionui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/session
                           PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/launcher
)
target_compile_definitions(
  quantardp-sessionui PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX DYBER_VENDOR=L"${VENDOR}"
                              DYBER_PRODUCT=L"${PRODUCT}"
)
target_link_libraries(quantardp-sessionui PRIVATE comctl32 uxtheme shlwapi gdiplus dwmapi user32 gdi32 advapi32)
set_property(TARGET quantardp-sessionui PROPERTY FOLDER "Client/Dyber")
target_link_libraries(sdl3-freerdp PRIVATE quantardp-sessionui)
target_compile_definitions(sdl3-freerdp PRIVATE QUANTARDP_CONNECTION_BAR)
target_link_options(
  sdl3-freerdp PRIVATE
  "/MANIFESTDEPENDENCY:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'"
)

set(SRCS
    launcher/main.cpp
    launcher/profile.cpp
    launcher/profile.hpp
    launcher/policy.cpp
    launcher/policy.hpp
    launcher/netdiag.cpp
    launcher/netdiag.hpp
    launcher/tlsprobe.cpp
    launcher/bwtest.cpp
    launcher/wincert.cpp
    launcher/toolswnd.cpp
    launcher/toolswnd.hpp
    launcher/toolspage.cpp
    launcher/toolspage.hpp
    launcher/connectwnd.cpp
    launcher/connectwnd.hpp
    launcher/theme.cpp
    launcher/theme.hpp
    launcher/session.cpp
    launcher/session.hpp
    launcher/store.cpp
    launcher/store.hpp
    launcher/home.cpp
    launcher/home.hpp
    launcher/pcdialog.cpp
    launcher/pcdialog.hpp
    launcher/classic.hpp
    launcher/resource.h
    launcher/launcher.rc
)

add_executable(${MODULE_NAME} WIN32 ${SRCS})
target_compile_features(${MODULE_NAME} PRIVATE cxx_std_17)
target_include_directories(${MODULE_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/launcher) # rc: manifest lookup
target_compile_definitions(
  ${MODULE_NAME}
  PRIVATE UNICODE
          _UNICODE
          WIN32_LEAN_AND_MEAN
          NOMINMAX
          DYBER_CLIENT_EXE=L"$<TARGET_FILE_NAME:sdl3-freerdp>"
          DYBER_VERSION=L"${FREERDP_VERSION_FULL}"
          DYBER_VENDOR=L"${VENDOR}"
          DYBER_PRODUCT=L"${PRODUCT}"
)
set_source_files_properties(
  launcher/launcher.rc
  PROPERTIES COMPILE_DEFINITIONS
             "DYBER_ICON_PATH=\"${DYBER_ICON_RC}\";DYBER_LOGO_PATH=\"${DYBER_LOGO_RC}\";DYBER_VER_MAJOR=${FREERDP_VERSION_MAJOR};DYBER_VER_MINOR=${FREERDP_VERSION_MINOR};DYBER_VER_PATCH=${FREERDP_VERSION_REVISION};DYBER_VER_STR=\"${FREERDP_VERSION_FULL}\""
)
# Network tools: the RDP/TLS probe uses the same OpenSSL (>= 3.5, ML-KEM) as the client.
find_package(OpenSSL 3.5 REQUIRED)
target_link_libraries(
  ${MODULE_NAME}
  PRIVATE OpenSSL::SSL
          OpenSSL::Crypto
          comctl32
          shell32
          shlwapi
          uxtheme
          advapi32
          ole32
          comdlg32
          user32
          gdi32
          ws2_32
          iphlpapi
          dnsapi
          crypt32
          winhttp
          winmm
          gdiplus
          dwmapi
          msimg32
          credui
)
target_link_options(${MODULE_NAME} PRIVATE /MANIFEST:NO) # manifest embedded via launcher.rc
set_target_properties(${MODULE_NAME} PROPERTIES OUTPUT_NAME "QuantaRDP")
add_dependencies(${MODULE_NAME} sdl3-freerdp)
set_property(TARGET ${MODULE_NAME} PROPERTY FOLDER "Client/Dyber")

install(TARGETS ${MODULE_NAME} DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT client)
install(FILES quantardp.ini DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT client)
install(DIRECTORY ${PROJECT_SOURCE_DIR}/quantardp/openssl/ DESTINATION ${CMAKE_INSTALL_BINDIR}/openssl COMPONENT client
        FILES_MATCHING PATTERN "*.cnf"
)
