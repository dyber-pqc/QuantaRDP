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

/* "keyboardhook" in .rdp files: where Windows key combinations (Alt+Tab, Win, ...) go. */
enum class KeyboardHook
{
	Local = 0,         // on this computer
	Remote = 1,        // on the remote computer
	FullScreenOnly = 2 // on the remote computer only when using the full screen (mstsc default)
};

/* "authentication level" in .rdp files: what to do if server authentication fails. */
enum class AuthLevel
{
	Connect = 0, // connect and don't warn me
	Deny = 1,    // do not connect
	Warn = 2     // warn me (mstsc default)
};

/* "connection type" in .rdp files (MS-RDPBCGR values, also FreeRDP's /network:<n>). */
enum class ConnectionType
{
	Modem = 1,
	BroadbandLow = 2,
	Satellite = 3,
	BroadbandHigh = 4,
	Wan = 5,
	Lan = 6,
	AutoDetect = 7
};

struct Experience
{
	bool wallpaper = true;
	bool fontSmoothing = true;
	bool desktopComposition = true;
	bool windowDrag = true;
	bool menuAnims = true;
	bool themes = true;
	bool bitmapCache = true;
};

/* mstsc's defaults for each connection speed (the checkboxes on the Experience tab). */
Experience ExperienceFor(ConnectionType t);

struct Profile
{
	std::wstring host; // host[:port]
	std::wstring user; // DOMAIN\user or user@domain

	// Display
	bool fullScreen = true;
	int width = 1600;
	int height = 900;
	int bpp = 32; // 15, 16, 24 or 32
	bool multimon = false;
	bool dynamicResolution = true;

	// Local resources
	bool clipboard = true;
	bool drives = false;
	bool printers = false;
	bool smartcards = true;
	AudioMode audio = AudioMode::Local;
	bool microphone = false;
	KeyboardHook keyboard = KeyboardHook::FullScreenOnly;

	// Experience
	ConnectionType connectionType = ConnectionType::AutoDetect;
	Experience experience;
	bool reconnect = true;

	// Gateway
	GatewayMode gatewayMode = GatewayMode::None;
	std::wstring gatewayHost; // host[:port]; gateway reuses the remote computer's credentials

	// Security / advanced
	AuthLevel authLevel = AuthLevel::Warn;
	PqcPolicy pqc = PqcPolicy::Prefer;
	std::wstring extraArgs;

	// Sign-in and administration
	bool webAccount = false;      // "Use a web account to sign in": Microsoft Entra ID (enablerdsaadauth)
	bool adminSession = false;    // the console / administrative session (mstsc /admin)
	bool restrictedAdmin = false; // Restricted Admin mode: the password is not sent to the PC
	bool runAsAdmin = false;      // start the session client elevated

	// Saved-PC metadata (QuantaRDP keys; mstsc ignores them)
	std::wstring displayName;   // friendly name shown in the home window
	std::wstring lastLog;       // session log of the last connection
	std::wstring lastConnected; // local time of the last connection, "YYYY-MM-DD HH:MM"

	// Lines from an opened .rdp file we don't model; written back unchanged on save.
	std::vector<std::wstring> passthrough;
};

bool LoadRdpFile(const std::wstring& path, Profile& p, std::wstring& error);
bool SaveRdpFile(const std::wstring& path, const Profile& p, std::wstring& error);

/* Entra ID web sign-in for this profile: asked for, or an "AzureAD\" user name. */
bool UsesWebAccount(const Profile& p);

/* Build the FreeRDP SDL client argument list (without argv[0]). */
std::vector<std::wstring> BuildClientArgs(const Profile& p, const std::wstring& forcedArgs);

/* Split a user-entered argument string using Windows command-line rules. */
std::vector<std::wstring> SplitArgs(const std::wstring& s);

/* Quote one argument for CreateProcess per MSVC CRT parsing rules. */
std::wstring QuoteArg(const std::wstring& arg);

const wchar_t* PqcPolicyName(PqcPolicy p);
