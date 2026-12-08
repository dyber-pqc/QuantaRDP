// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// The classic Remote Desktop Connection (mstsc) dialog: Quick Connect, and the full settings
// editor for a saved PC.

#include <windows.h>

#include <string>

#include "policy.hpp"
#include "profile.hpp"

enum class ClassicResult
{
	Cancel,
	Connect, // result holds the profile to connect with (also saved to Default.rdp)
	Saved    // editPath was written
};

/* editPath empty: Quick Connect. Otherwise the dialog edits that .rdp file and its main button
 * saves it. */
ClassicResult RunClassicDialog(HWND owner, const Profile& initial, const std::wstring& editPath, Profile& result);

/* Admin presets (quantardp.ini) loaded at startup. */
const Policy& AppPolicy();

/* The last Quick Connect settings (Default.rdp), or the admin defaults. */
Profile DefaultProfile();
