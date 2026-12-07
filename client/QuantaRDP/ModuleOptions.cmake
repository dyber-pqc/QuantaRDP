# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Dyber, Inc.
# Picked up by client/CMakeLists.txt ("Pick up other clients"). Enabled only for
# the Dyber vendor build on Windows (see quantardp/preload.cmake), so upstream
# builds are unaffected. Matching VENDOR also makes CPack use ./CMakeCPack.cmake.
set(FREERDP_CLIENT_NAME "quantardp")
set(FREERDP_CLIENT_PLATFORM "Windows")
set(FREERDP_CLIENT_VENDOR "Dyber")

if(WIN32 AND (VENDOR STREQUAL "Dyber"))
  set(FREERDP_CLIENT_ENABLED 1)
endif()
