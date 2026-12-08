// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// Saved PCs: one mstsc-compatible .rdp file each in %APPDATA%\Dyber\QuantaRDP\Connections.

#include <string>
#include <vector>

#include "profile.hpp"
#include "session.hpp"

struct SavedPc
{
	std::wstring path; // .rdp file
	Profile profile;
	SessionOutcome last; // what the last session negotiated (from its log)

	std::wstring Name() const
	{
		return profile.displayName.empty() ? profile.host : profile.displayName;
	}
};

std::wstring ConnectionsDir();

/* All saved PCs, sorted by name. */
std::vector<SavedPc> LoadSavedPcs();

/* A new, unused file name in ConnectionsDir() for a PC called name. */
std::wstring NewPcPath(const std::wstring& name);

/* Saved credentials in Windows Credential Manager ("Remember me"); target QuantaRDP/TERMSRV/<host>. */
std::wstring CredentialTarget(const std::wstring& host); // address part, without the QuantaRDP/TERMSRV/ prefix
bool HasSavedCredentials(const std::wstring& host);
void ForgetCredentials(const std::wstring& host);
