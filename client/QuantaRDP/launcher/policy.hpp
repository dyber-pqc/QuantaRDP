// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// Admin-managed defaults and locks for QuantaRDP, read from quantardp.ini.
//
// Lookup order (first file found wins):
//   1. %ProgramData%\Dyber\QuantaRDP\quantardp.ini   (deploy via GPO/Intune without repackaging)
//   2. <install dir>\quantardp.ini                    (shipped in the MSI)

#include <string>
#include <vector>

#include "profile.hpp"

struct PresetServer
{
	std::wstring name; // friendly name shown in the Computer list
	std::wstring host; // host[:port]
};

struct Policy
{
	std::wstring sourcePath;            // ini actually used (empty if none)
	Profile defaults;                   // starting values for a new connection
	std::vector<PresetServer> servers;  // [Servers] section
	bool lockGateway = false;           // user cannot change gateway settings
	bool lockPqc = false;               // user cannot change PQC policy
	bool lockExtraArgs = false;         // hide "additional arguments" field
	bool allowSavePassword = false;     // reserved; passwords are never written to .rdp files
	bool allowSavedCredentials = true;  // "Remember me" (Windows Credential Manager); [Lock] SavedCredentials=1 turns it off
	std::wstring forcedArgs;            // always appended after user args (admin only)

	// [Tools] - Network Tools speed / bandwidth test endpoints
	std::wstring speedDownUrl = L"https://speed.cloudflare.com/__down?bytes={bytes}";
	std::wstring speedUpUrl = L"https://speed.cloudflare.com/__up";
	int speedStreams = 4;
	int bandwidthPort = 5201;

	/* Apply locked values on top of a user profile (e.g. one loaded from an .rdp file). */
	void enforce(Profile& p) const;
};

Policy LoadPolicy();

/* Directory containing QuantaRDP.exe (with trailing backslash). */
std::wstring ExeDirectory();
