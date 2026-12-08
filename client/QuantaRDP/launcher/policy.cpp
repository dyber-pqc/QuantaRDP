// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#include "policy.hpp"

#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>

#include <algorithm>
#include <cwctype>

namespace
{
std::wstring Lower(std::wstring s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
	return s;
}

std::wstring IniString(const std::wstring& file, const wchar_t* section, const wchar_t* key,
                       const std::wstring& def)
{
	wchar_t buf[2048] = {};
	GetPrivateProfileStringW(section, key, def.c_str(), buf, ARRAYSIZE(buf), file.c_str());
	return buf;
}

bool IniBool(const std::wstring& file, const wchar_t* section, const wchar_t* key, bool def)
{
	const auto v = Lower(IniString(file, section, key, def ? L"1" : L"0"));
	return v == L"1" || v == L"true" || v == L"yes" || v == L"on";
}

int IniInt(const std::wstring& file, const wchar_t* section, const wchar_t* key, int def)
{
	return (int)GetPrivateProfileIntW(section, key, def, file.c_str());
}

std::wstring FindPolicyFile()
{
	PWSTR programData = nullptr;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &programData)))
	{
		std::wstring p = std::wstring(programData) + L"\\" DYBER_VENDOR L"\\" DYBER_PRODUCT L"\\quantardp.ini";
		CoTaskMemFree(programData);
		if (PathFileExistsW(p.c_str()))
			return p;
	}
	const std::wstring local = ExeDirectory() + L"quantardp.ini";
	if (PathFileExistsW(local.c_str()))
		return local;
	return {};
}
} // namespace

std::wstring ExeDirectory()
{
	wchar_t path[MAX_PATH * 2] = {};
	GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
	PathRemoveFileSpecW(path);
	std::wstring dir = path;
	if (!dir.empty() && dir.back() != L'\\')
		dir.push_back(L'\\');
	return dir;
}

void Policy::enforce(Profile& p) const
{
	if (lockGateway)
	{
		p.gatewayMode = defaults.gatewayMode;
		p.gatewayHost = defaults.gatewayHost;
	}
	if (lockPqc)
		p.pqc = defaults.pqc;
	if (lockExtraArgs)
		p.extraArgs.clear();
}

Policy LoadPolicy()
{
	Policy pol;
	const std::wstring f = FindPolicyFile();
	pol.sourcePath = f;
	if (f.empty())
		return pol;

	Profile& d = pol.defaults;
	const wchar_t* S = L"Defaults";
	d.host = IniString(f, S, L"Host", L"");
	d.user = IniString(f, S, L"User", L"");
	d.fullScreen = IniBool(f, S, L"FullScreen", d.fullScreen);
	d.width = IniInt(f, S, L"Width", d.width);
	d.height = IniInt(f, S, L"Height", d.height);
	d.multimon = IniBool(f, S, L"Multimon", d.multimon);
	d.dynamicResolution = IniBool(f, S, L"DynamicResolution", d.dynamicResolution);
	d.clipboard = IniBool(f, S, L"Clipboard", d.clipboard);
	d.drives = IniBool(f, S, L"Drives", d.drives);
	d.printers = IniBool(f, S, L"Printers", d.printers);
	d.smartcards = IniBool(f, S, L"Smartcards", d.smartcards);
	d.microphone = IniBool(f, S, L"Microphone", d.microphone);
	d.extraArgs = IniString(f, S, L"ExtraArgs", L"");

	const auto audio = Lower(IniString(f, S, L"Audio", L"local"));
	d.audio = (audio == L"remote") ? AudioMode::Remote : (audio == L"none") ? AudioMode::None : AudioMode::Local;

	d.gatewayHost = IniString(f, S, L"Gateway", L"");
	const auto gwm = Lower(IniString(f, S, L"GatewayMode", d.gatewayHost.empty() ? L"none" : L"always"));
	d.gatewayMode = d.gatewayHost.empty()  ? GatewayMode::None
	                : (gwm == L"detect")   ? GatewayMode::Detect
	                : (gwm == L"always")   ? GatewayMode::Always
	                                       : GatewayMode::None;

	const auto pqc = Lower(IniString(f, S, L"PQCMode", IniString(f, S, L"PqcPolicy", L"preferred")));
	d.pqc = (pqc == L"required" || pqc == L"require") ? PqcPolicy::Require : (pqc == L"off") ? PqcPolicy::Off : PqcPolicy::Prefer;

	const wchar_t* L_ = L"Lock";
	pol.lockGateway = IniBool(f, L_, L"Gateway", false);
	pol.lockPqc = IniBool(f, L_, L"PQCMode", IniBool(f, L_, L"PqcPolicy", false));
	pol.lockExtraArgs = IniBool(f, L_, L"ExtraArgs", false);
	pol.forcedArgs = IniString(f, L_, L"ForcedArgs", L"");
	// Windows Credential Manager ("Remember me" in the sign-in prompt), on unless disabled.
	pol.allowSavedCredentials = !IniBool(f, L_, L"SavedCredentials", false);

	const wchar_t* T = L"Tools";
	pol.speedDownUrl = IniString(f, T, L"SpeedDownloadUrl", pol.speedDownUrl);
	pol.speedUpUrl = IniString(f, T, L"SpeedUploadUrl", pol.speedUpUrl);
	pol.speedStreams = std::clamp(IniInt(f, T, L"SpeedStreams", pol.speedStreams), 1, 16);
	pol.bandwidthPort = std::clamp(IniInt(f, T, L"BandwidthPort", pol.bandwidthPort), 1, 65535);

	// [Servers]  Friendly Name=host[:port]
	std::wstring buf(32768, L'\0');
	const DWORD n = GetPrivateProfileSectionW(L"Servers", buf.data(), (DWORD)buf.size(), f.c_str());
	for (const wchar_t* p = buf.c_str(); p < buf.c_str() + n && *p; p += wcslen(p) + 1)
	{
		std::wstring entry = p;
		if (entry.empty() || entry[0] == L';' || entry[0] == L'#')
			continue;
		const auto eq = entry.find(L'=');
		if (eq == std::wstring::npos)
			pol.servers.push_back({ entry, entry });
		else if (eq + 1 < entry.size())
			pol.servers.push_back({ entry.substr(0, eq), entry.substr(eq + 1) });
	}
	return pol;
}
