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
             "DYBER_ICON_PATH=\"${DYBER_ICON_RC}\";DYBER_VER_MAJOR=${FREERDP_VERSION_MAJOR};DYBER_VER_MINOR=${FREERDP_VERSION_MINOR};DYBER_VER_PATCH=${FREERDP_VERSION_REVISION};DYBER_VER_STR=\"${FREERDP_VERSION_FULL}\""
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
