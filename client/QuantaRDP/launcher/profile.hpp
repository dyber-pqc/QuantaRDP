// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// A connection profile, stored in mstsc-compatible .rdp files.

#include <string>
#include <vector>

enum class PqcPolicy
{
	Prefer = 0,  // offer ML-KEM hybrid first, fall back to classical ECDHE
	Require = 1, // TLS 1.3 + ML-KEM hybrid only; fail otherwise
	Off = 2      // classical key exchange only
};

enum class GatewayMode
{
	None = 0,   // connect directly
	Always = 1, // always go through the RD Gateway
	Detect = 2  // use gateway only if a direct connection fails
};

enum class AudioMode
{
	Local = 0,  // play on this computer
	Remote = 1, // leave at remote computer
	None = 2    // do not play
};

struct Profile
{
	std::wstring host; // host[:port]
	std::wstring user; // DOMAIN\user or user@domain

	// Display
	bool fullScreen = true;
	int width = 1600;
	int height = 900;
	bool multimon = false;
	bool dynamicResolution = true;

	// Local resources
	bool clipboard = true;
	bool drives = false;
	bool printers = false;
	bool smartcards = true;
	AudioMode audio = AudioMode::Local;
	bool microphone = false;

	// Gateway
	GatewayMode gatewayMode = GatewayMode::None;
	std::wstring gatewayHost; // host[:port]; gateway reuses the remote computer's credentials

	// Security / advanced
	PqcPolicy pqc = PqcPolicy::Prefer;
	std::wstring extraArgs;

	// Lines from an opened .rdp file we don't model; written back unchanged on save.
	std::vector<std::wstring> passthrough;
};

bool LoadRdpFile(const std::wstring& path, Profile& p, std::wstring& error);
bool SaveRdpFile(const std::wstring& path, const Profile& p, std::wstring& error);

/* Build the FreeRDP SDL client argument list (without argv[0]). */
std::vector<std::wstring> BuildClientArgs(const Profile& p, const std::wstring& forcedArgs);

/* Split a user-entered argument string using Windows command-line rules. */
std::vector<std::wstring> SplitArgs(const std::wstring& s);

/* Quote one argument for CreateProcess per MSVC CRT parsing rules. */
std::wstring QuoteArg(const std::wstring& arg);

const wchar_t* PqcPolicyName(PqcPolicy p);
