// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// Starting the QuantaRDP session client, reading what each session negotiated from its log,
// and explaining failed connections the way Remote Desktop Connection does.

#include <windows.h>
#include <shlobj.h>

#include <string>

#include "profile.hpp"

/* %APPDATA% / %LOCALAPPDATA% \Dyber\QuantaRDP[\sub], created on demand. */
std::wstring AppDataDir(REFKNOWNFOLDERID base, const wchar_t* sub = nullptr);
std::wstring LogDir();
std::wstring KnownFolder(REFKNOWNFOLDERID id);

/* Start QuantaRDP.exe again with the given arguments (Network Tools, edit mode, ...). */
void StartSelf(const std::wstring& args);

struct LaunchedSession
{
	HANDLE process = nullptr; // owned by the caller (CloseHandle)
	std::wstring logPath;
};

/* Start the session client for p. Shows an error box and returns false on failure. */
bool LaunchSession(HWND owner, const Profile& p, const std::wstring& forcedArgs, LaunchedSession& out);

struct SessionOutcome
{
	enum class State
	{
		Unknown,   // no log, or the TLS handshake never happened
		PostQuantum,
		Classical,
		Failed
	};
	State state = State::Unknown;
	std::wstring protocol; // TLSv1.3
	std::wstring cipher;   // TLS_AES_256_GCM_SHA384
	std::wstring group;    // X25519MLKEM768
	std::wstring lastError; // last ERROR line of the log, for details
	bool tlsFailed = false;
};

SessionOutcome ReadSessionLog(const std::wstring& path);

/* "Post-quantum (X25519MLKEM768)" and similar, for status lines. */
std::wstring DescribeOutcome(const SessionOutcome& o);

enum class FailureAction
{
	None,
	RetryPreferred, // reconnect with PQC Mode = Preferred
	OpenTools       // run the RDP / TLS / PQC check
};

/* After the session process ends: nothing for normal disconnects; otherwise a Windows task
 * dialog that says what went wrong, with the next steps. */
FailureAction ExplainSessionExit(HWND owner, const Profile& p, DWORD exitCode, const SessionOutcome& o);

/* Wait for a session started without a window (double-clicked .rdp file) and explain a failure.
 * Handles the "Connect with PQC Preferred" retry itself. */
void WaitAndExplain(LaunchedSession s, Profile p, const std::wstring& forcedArgs);

/* "YYYY-MM-DD HH:MM" for now. */
std::wstring NowStamp();
