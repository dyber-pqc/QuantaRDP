# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Dyber, Inc.
#
# QuantaRDP - CMake cache preload for the Windows client build.
# Usage: cmake -C quantardp/preload.cmake ...  (see quantardp/build.ps1)
message("PRELOADING QuantaRDP windows cache")

# Branding: drives version resources, FREERDP_VENDOR/PRODUCT strings and the
# per-user config directory (%APPDATA%\Dyber\QuantaRDP).
set(VENDOR "Dyber" CACHE STRING "package vendor")
set(PRODUCT "QuantaRDP" CACHE STRING "package name")
set(PROJECT_URL "https://dyber.org" CACHE STRING "package url")
set(FREERDP_USE_VENDOR_PRODUCT_CONFIG_DIR ON CACHE BOOL "dyber")
set(WINPR_USE_VENDOR_PRODUCT_CONFIG_DIR ON CACHE BOOL "dyber")
set(SDL_USE_VENDOR_PRODUCT_CONFIG_DIR ON CACHE BOOL "dyber")

# Toolchain / linkage: one self-contained static exe, static CRT.
set(CMAKE_BUILD_TYPE "Release" CACHE STRING "build type")
set(CMAKE_WINDOWS_VERSION "WIN10" CACHE STRING "windows build version")
set(BUILD_SHARED_LIBS OFF CACHE BOOL "static")
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded" CACHE STRING "static CRT")
set(VCPKG_TARGET_TRIPLET "x64-windows-static" CACHE STRING "vcpkg triplet")
set(OPENSSL_USE_STATIC_LIBS ON CACHE BOOL "static OpenSSL")
set(ZLIB_USE_STATIC_LIBS ON CACHE BOOL "static zlib")
set(WITHOUT_WINPR_3x_DEPRECATED ON CACHE BOOL "no deprecated API")
set(WITHOUT_FREERDP_3x_DEPRECATED ON CACHE BOOL "no deprecated API")
# Release builds: no verbose assert backtraces (a debugging aid; costs size and speed).
set(WITH_VERBOSE_WINPR_ASSERT OFF CACHE BOOL "dyber" FORCE)

# Client: maintained SDL3 client only; no servers, proxy, samples or tests.
set(WITH_CLIENT ON CACHE BOOL "dyber")
set(WITH_CLIENT_SDL ON CACHE BOOL "dyber")
set(WITH_CLIENT_SDL2 OFF CACHE BOOL "dyber")
set(WITH_CLIENT_SDL3 ON CACHE BOOL "dyber")
set(WITH_SDL_IMAGE_DIALOGS ON CACHE BOOL "dyber")
set(SDL_USE_COMPILED_RESOURCES ON CACHE BOOL "dyber")
set(WITH_SDL_LINK_SHARED OFF CACHE BOOL "dyber")
# The session client is started by the launcher, not from a console: build it as a Windows GUI
# program. As a console program Windows gave it a console window at every start, which a
# default terminal such as Windows Terminal left open as an empty window. Logs go to a file.
set(WITH_WIN_CONSOLE OFF CACHE BOOL "dyber" FORCE)
set(WITH_SERVER OFF CACHE BOOL "dyber")
set(WITH_SHADOW OFF CACHE BOOL "dyber")
set(WITH_PROXY OFF CACHE BOOL "dyber")
set(WITH_PLATFORM_SERVER OFF CACHE BOOL "dyber")
set(WITH_SAMPLE OFF CACHE BOOL "dyber")
set(BUILD_TESTING OFF CACHE BOOL "dyber")
set(WITH_MANPAGES OFF CACHE BOOL "dyber")

# Features (mstsc parity): drives, clipboard, printers, audio, smartcard,
# multi-monitor/dynamic resolution are built-in channels on Windows.
set(WITH_CHANNELS ON CACHE BOOL "dyber")
set(WITH_CLIENT_CHANNELS ON CACHE BOOL "dyber")
set(CHANNEL_URBDRC OFF CACHE BOOL "no libusb")
set(WITH_MEDIA_FOUNDATION ON CACHE BOOL "H.264 via Media Foundation")
set(WITH_WINMM ON CACHE BOOL "audio")
set(WITH_FFMPEG OFF CACHE BOOL "dyber")
set(WITH_SWSCALE OFF CACHE BOOL "dyber")
set(WITH_WEBVIEW_AAD_AUTH_HELPER ON CACHE BOOL "Entra ID web sign-in (WebView2) for /sec:aad")

# Crypto: MD4/MD5/RC4 needed by NTLM come from internal code, so the OpenSSL
# legacy provider is not required. OpenSSL >= 3.5 supplies ML-KEM (FIPS 203),
# ML-DSA (FIPS 204) and SLH-DSA (FIPS 205); TLS 1.3 hybrid X25519MLKEM768 is
# OpenSSL's default first key-exchange group. Policy: quantardp/openssl/*.cnf
set(WITH_INTERNAL_MD4 ON CACHE BOOL "dyber")
set(WITH_INTERNAL_MD5 ON CACHE BOOL "dyber")
set(WITH_INTERNAL_RC4 ON CACHE BOOL "dyber")
