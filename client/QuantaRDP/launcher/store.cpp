// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#include "store.hpp"

#include <windows.h>
#include <shlwapi.h>
#include <wincred.h>

#include <algorithm>

std::wstring ConnectionsDir()
{
	return AppDataDir(FOLDERID_RoamingAppData, L"Connections");
}

std::vector<SavedPc> LoadSavedPcs()
{
	std::vector<SavedPc> out;
	const std::wstring dir = ConnectionsDir();
	WIN32_FIND_DATAW fd{};
	HANDLE h = FindFirstFileW((dir + L"\\*.rdp").c_str(), &fd);
	if (h == INVALID_HANDLE_VALUE)
		return out;
	do
	{
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		SavedPc pc;
		pc.path = dir + L"\\" + fd.cFileName;
		std::wstring err;
		if (!LoadRdpFile(pc.path, pc.profile, err) || pc.profile.host.empty())
			continue;
		pc.last = ReadSessionLog(pc.profile.lastLog);
		out.push_back(std::move(pc));
	} while (FindNextFileW(h, &fd));
	FindClose(h);
	std::sort(out.begin(), out.end(),
	          [](const SavedPc& a, const SavedPc& b) { return _wcsicmp(a.Name().c_str(), b.Name().c_str()) < 0; });
	return out;
}

std::wstring NewPcPath(const std::wstring& name)
{
	std::wstring base = name.empty() ? L"PC" : name;
	for (auto& c : base)
		if (wcschr(L"\\/:*?\"<>|", c) || c < 32)
			c = L'_';
	if (base.size() > 64)
		base.resize(64);
	const std::wstring dir = ConnectionsDir();
	std::wstring path = dir + L"\\" + base + L".rdp";
	for (int i = 2; PathFileExistsW(path.c_str()); i++)
		path = dir + L"\\" + base + L" (" + std::to_wstring(i) + L").rdp";
	return path;
}

// Must match the session's sign-in prompt (client/QuantaRDP/session/native_dialogs.cpp), which
// gets it through QUANTARDP_CRED_TARGET: the address, with ":port" only when it is not 3389.
std::wstring CredentialTarget(const std::wstring& hostIn)
{
	std::wstring host = hostIn;
	if (host.size() > 5 && host.compare(host.size() - 5, 5, L":3389") == 0)
		host.resize(host.size() - 5);
	return host;
}

namespace
{
std::wstring CredTarget(const std::wstring& host)
{
	return L"QuantaRDP/TERMSRV/" + CredentialTarget(host);
}
} // namespace

bool HasSavedCredentials(const std::wstring& host)
{
	PCREDENTIALW cred = nullptr;
	if (!CredReadW(CredTarget(host).c_str(), CRED_TYPE_GENERIC, 0, &cred))
		return false;
	CredFree(cred);
	return true;
}

void ForgetCredentials(const std::wstring& host)
{
	CredDeleteW(CredTarget(host).c_str(), CRED_TYPE_GENERIC, 0);
}
