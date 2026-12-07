# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 Dyber, Inc.
# QuantaRDP code signing hook for CPack.
#
# Runs twice: as CPACK_PRE_BUILD_SCRIPTS (signs the .exe files staged for the MSI)
# and as CPACK_POST_BUILD_SCRIPTS (signs the finished .msi). Does nothing unless
# one of these environment variables is set:
#
#   DYBER_SIGN_THUMBPRINT     SHA-1 thumbprint of a cert in the Windows cert store
#                             (incl. hardware tokens / EV certs)
#   DYBER_SIGN_PFX            path to a .pfx file, with DYBER_SIGN_PFX_PASSWORD
#
# Optional: DYBER_SIGN_TIMESTAMP_URL (default http://timestamp.digicert.com),
#           DYBER_SIGNTOOL (path to signtool.exe; default: newest Windows SDK copy)

if(DEFINED ENV{DYBER_SIGN_THUMBPRINT} AND NOT "$ENV{DYBER_SIGN_THUMBPRINT}" STREQUAL "")
  set(_id /sha1 "$ENV{DYBER_SIGN_THUMBPRINT}")
elseif(DEFINED ENV{DYBER_SIGN_PFX} AND NOT "$ENV{DYBER_SIGN_PFX}" STREQUAL "")
  set(_id /f "$ENV{DYBER_SIGN_PFX}")
  if(DEFINED ENV{DYBER_SIGN_PFX_PASSWORD})
    list(APPEND _id /p "$ENV{DYBER_SIGN_PFX_PASSWORD}")
  endif()
else()
  message(STATUS "Dyber: code signing skipped (DYBER_SIGN_THUMBPRINT / DYBER_SIGN_PFX not set)")
  return()
endif()

if(DEFINED ENV{DYBER_SIGNTOOL})
  set(_signtool "$ENV{DYBER_SIGNTOOL}")
else()
  file(GLOB _candidates "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64/signtool.exe")
  list(SORT _candidates COMPARE NATURAL ORDER DESCENDING)
  list(GET _candidates 0 _signtool)
endif()
if(NOT EXISTS "${_signtool}")
  message(FATAL_ERROR "Dyber: signtool.exe not found (set DYBER_SIGNTOOL)")
endif()

set(_ts "http://timestamp.digicert.com")
if(DEFINED ENV{DYBER_SIGN_TIMESTAMP_URL})
  set(_ts "$ENV{DYBER_SIGN_TIMESTAMP_URL}")
endif()

if(CPACK_PACKAGE_FILES)
  set(_files ${CPACK_PACKAGE_FILES}) # post-build: the .msi
else()
  file(GLOB_RECURSE _files "${CPACK_TEMPORARY_INSTALL_DIRECTORY}/*.exe") # pre-build: staged binaries
endif()

foreach(_f IN LISTS _files)
  message(STATUS "Dyber: signing ${_f}")
  execute_process(
    COMMAND "${_signtool}" sign /fd SHA256 /td SHA256 /tr "${_ts}" ${_id} /d "QuantaRDP" /du "https://dyber.org" "${_f}"
    RESULT_VARIABLE _rc
  )
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "Dyber: signing failed for ${_f} (${_rc})")
  endif()
endforeach()
