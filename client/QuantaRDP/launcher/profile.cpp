// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#include "profile.hpp"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cwctype>
#include <fstream>
#include <map>
#include <sstream>

namespace
{
std::wstring Lower(std::wstring s)
{
	std::transform(s.begin(), s.end(), s.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
	return s;
}

std::wstring Trim(const std::wstring& s)
{
	const auto b = s.find_first_not_of(L" \t\r\n");
	if (b == std::wstring::npos)
		return {};
	const auto e = s.find_last_not_of(L" \t\r\n");
	return s.substr(b, e - b + 1);
}

/* Keys this launcher models; everything else in an .rdp file is passed through. */
const wchar_t* const kModeledKeys[] = {
	L"full address",       L"username",           L"screen mode id",      L"desktopwidth",
	L"desktopheight",      L"use multimon",       L"dynamic resolution",  L"redirectclipboard",
	L"drivestoredirect",   L"redirectprinters",   L"redirectsmartcards",  L"audiomode",
	L"audiocapturemode",   L"gatewayhostname",    L"gatewayusagemethod",  L"quantardp pqc mode",
	L"quantardp extra args", L"session bpp",      L"keyboardhook",        L"connection type",
	L"networkautodetect",  L"disable wallpaper",  L"allow font smoothing", L"allow desktop composition",
	L"disable full window drag", L"disable menu anims", L"disable themes", L"bitmapcachepersistenable",
	L"autoreconnection enabled", L"authentication level", L"quantardp display name",
	L"quantardp last log", L"quantardp last connected", L"enablerdsaadauth", L"administrative session",
	L"quantardp restricted admin", L"quantardp run as administrator",
	L"password 51" /* never kept: passwords are not stored */
};

bool IsModeledKey(const std::wstring& key)
{
	for (const auto* k : kModeledKeys)
		if (key == k)
			return true;
	return false;
}

/* Read an .rdp file as text: UTF-16LE (mstsc default, with BOM), UTF-8 (BOM optional) or ANSI. */
bool ReadTextFile(const std::wstring& path, std::wstring& out)
{
	std::ifstream f(path, std::ios::binary);
	if (!f)
		return false;
	std::string raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

	if (raw.size() >= 2 && (unsigned char)raw[0] == 0xFF && (unsigned char)raw[1] == 0xFE)
	{
		out.assign(reinterpret_cast<const wchar_t*>(raw.data() + 2), (raw.size() - 2) / 2);
		return true;
	}
	size_t off = 0;
	UINT cp = CP_ACP;
	if (raw.size() >= 3 && (unsigned char)raw[0] == 0xEF && (unsigned char)raw[1] == 0xBB &&
	    (unsigned char)raw[2] == 0xBF)
	{
		off = 3;
		cp = CP_UTF8;
	}
	else if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, raw.data(), (int)raw.size(), nullptr,
	                             0) > 0)
		cp = CP_UTF8;

	const int n = MultiByteToWideChar(cp, 0, raw.data() + off, (int)(raw.size() - off), nullptr, 0);
	out.resize((size_t)std::max(n, 0));
	if (n > 0)
		MultiByteToWideChar(cp, 0, raw.data() + off, (int)(raw.size() - off), out.data(), n);
	return true;
}

int ToInt(const std::wstring& s, int def)
{
	try
	{
		return std::stoi(s);
	}
	catch (...)
	{
		return def;
	}
}
} // namespace

Experience ExperienceFor(ConnectionType t)
{
	Experience e; // WAN, LAN and auto-detect: everything on
	switch (t)
	{
		case ConnectionType::Modem:
			e = { false, false, false, false, false, false, true };
			break;
		case ConnectionType::BroadbandLow:
			e = { false, false, false, false, false, true, true };
			break;
		case ConnectionType::Satellite:
			e = { false, false, true, false, false, true, true };
			break;
		case ConnectionType::BroadbandHigh:
			e = { false, false, true, true, true, true, true };
			break;
		default:
			break;
	}
	return e;
}

const wchar_t* PqcPolicyName(PqcPolicy p)
{
	switch (p)
	{
		case PqcPolicy::Require:
			return L"required";
		case PqcPolicy::Off:
			return L"off";
		case PqcPolicy::Prefer:
		default:
			return L"preferred";
	}
}

bool LoadRdpFile(const std::wstring& path, Profile& p, std::wstring& error)
{
	std::wstring text;
	if (!ReadTextFile(path, text))
	{
		error = L"Unable to read " + path;
		return false;
	}

	p.passthrough.clear();
	bool autoDetect = false;
	std::wistringstream in(text);
	std::wstring line;
	while (std::getline(in, line))
	{
		line = Trim(line);
		if (line.empty())
			continue;

		// key:type:value  (value may itself contain ':')
		const auto c1 = line.find(L':');
		const auto c2 = (c1 == std::wstring::npos) ? std::wstring::npos : line.find(L':', c1 + 1);
		if (c2 == std::wstring::npos)
			continue;

		const std::wstring key = Lower(Trim(line.substr(0, c1)));
		const std::wstring val = line.substr(c2 + 1);
		const int ival = ToInt(val, 0);

		if (!IsModeledKey(key))
			p.passthrough.push_back(line);
		else if (key == L"full address")
			p.host = val;
		else if (key == L"username")
			p.user = val;
		else if (key == L"screen mode id")
			p.fullScreen = (ival == 2);
		else if (key == L"desktopwidth")
			p.width = ToInt(val, p.width);
		else if (key == L"desktopheight")
			p.height = ToInt(val, p.height);
		else if (key == L"use multimon")
			p.multimon = ival != 0;
		else if (key == L"dynamic resolution")
			p.dynamicResolution = ival != 0;
		else if (key == L"redirectclipboard")
			p.clipboard = ival != 0;
		else if (key == L"drivestoredirect")
			p.drives = !Trim(val).empty();
		else if (key == L"redirectprinters")
			p.printers = ival != 0;
		else if (key == L"redirectsmartcards")
			p.smartcards = ival != 0;
		else if (key == L"audiomode")
			p.audio = (ival == 1) ? AudioMode::Remote : (ival == 2) ? AudioMode::None : AudioMode::Local;
		else if (key == L"audiocapturemode")
			p.microphone = ival != 0;
		else if (key == L"gatewayhostname")
			p.gatewayHost = val;
		else if (key == L"gatewayusagemethod")
			p.gatewayMode =
			    (ival == 1) ? GatewayMode::Always : (ival == 2) ? GatewayMode::Detect : GatewayMode::None;
		else if (key == L"quantardp pqc mode")
		{
			const auto v = Lower(Trim(val));
			p.pqc = (v == L"required" || v == L"require") ? PqcPolicy::Require
			        : (v == L"off")   ? PqcPolicy::Off
			                          : PqcPolicy::Prefer;
		}
		else if (key == L"quantardp extra args")
			p.extraArgs = val;
		else if (key == L"quantardp display name")
			p.displayName = val;
		else if (key == L"quantardp last log")
			p.lastLog = val;
		else if (key == L"quantardp last connected")
			p.lastConnected = val;
		else if (key == L"session bpp")
		{
			const int b = ToInt(val, 32);
			p.bpp = (b == 15 || b == 16 || b == 24) ? b : 32;
		}
		else if (key == L"keyboardhook")
			p.keyboard = (ival == 0) ? KeyboardHook::Local
			             : (ival == 1) ? KeyboardHook::Remote
			                           : KeyboardHook::FullScreenOnly;
		else if (key == L"connection type")
			p.connectionType = (ival >= 1 && ival <= 7) ? (ConnectionType)ival : ConnectionType::AutoDetect;
		else if (key == L"networkautodetect")
			autoDetect = ival != 0;
		else if (key == L"disable wallpaper")
			p.experience.wallpaper = ival == 0;
		else if (key == L"allow font smoothing")
			p.experience.fontSmoothing = ival != 0;
		else if (key == L"allow desktop composition")
			p.experience.desktopComposition = ival != 0;
		else if (key == L"disable full window drag")
			p.experience.windowDrag = ival == 0;
		else if (key == L"disable menu anims")
			p.experience.menuAnims = ival == 0;
		else if (key == L"disable themes")
			p.experience.themes = ival == 0;
		else if (key == L"bitmapcachepersistenable")
			p.experience.bitmapCache = ival != 0;
		else if (key == L"autoreconnection enabled")
			p.reconnect = ival != 0;
		else if (key == L"authentication level")
			p.authLevel = (ival == 0) ? AuthLevel::Connect : (ival == 1) ? AuthLevel::Deny : AuthLevel::Warn;
		else if (key == L"enablerdsaadauth")
			p.webAccount = ival != 0;
		else if (key == L"administrative session")
			p.adminSession = ival != 0;
		else if (key == L"quantardp restricted admin")
			p.restrictedAdmin = ival != 0;
		else if (key == L"quantardp run as administrator")
			p.runAsAdmin = ival != 0;
	}

	// mstsc writes both keys; "networkautodetect:i:1" means "Detect connection quality automatically".
	if (autoDetect)
		p.connectionType = ConnectionType::AutoDetect;
	if (p.gatewayHost.empty())
		p.gatewayMode = GatewayMode::None;
	return true;
}

bool SaveRdpFile(const std::wstring& path, const Profile& p, std::wstring& error)
{
	std::wostringstream o;
	o << L"full address:s:" << p.host << L"\r\n";
	o << L"username:s:" << p.user << L"\r\n";
	o << L"screen mode id:i:" << (p.fullScreen ? 2 : 1) << L"\r\n";
	o << L"desktopwidth:i:" << p.width << L"\r\n";
	o << L"desktopheight:i:" << p.height << L"\r\n";
	o << L"session bpp:i:" << p.bpp << L"\r\n";
	o << L"use multimon:i:" << (p.multimon ? 1 : 0) << L"\r\n";
	o << L"dynamic resolution:i:" << (p.dynamicResolution ? 1 : 0) << L"\r\n";
	o << L"redirectclipboard:i:" << (p.clipboard ? 1 : 0) << L"\r\n";
	o << L"drivestoredirect:s:" << (p.drives ? L"*" : L"") << L"\r\n";
	o << L"redirectprinters:i:" << (p.printers ? 1 : 0) << L"\r\n";
	o << L"redirectsmartcards:i:" << (p.smartcards ? 1 : 0) << L"\r\n";
	o << L"audiomode:i:" << (int)p.audio << L"\r\n";
	o << L"audiocapturemode:i:" << (p.microphone ? 1 : 0) << L"\r\n";
	o << L"keyboardhook:i:" << (int)p.keyboard << L"\r\n";
	const auto& e = p.experience;
	o << L"connection type:i:" << (int)p.connectionType << L"\r\n";
	o << L"networkautodetect:i:" << (p.connectionType == ConnectionType::AutoDetect ? 1 : 0) << L"\r\n";
	o << L"disable wallpaper:i:" << (e.wallpaper ? 0 : 1) << L"\r\n";
	o << L"allow font smoothing:i:" << (e.fontSmoothing ? 1 : 0) << L"\r\n";
	o << L"allow desktop composition:i:" << (e.desktopComposition ? 1 : 0) << L"\r\n";
	o << L"disable full window drag:i:" << (e.windowDrag ? 0 : 1) << L"\r\n";
	o << L"disable menu anims:i:" << (e.menuAnims ? 0 : 1) << L"\r\n";
	o << L"disable themes:i:" << (e.themes ? 0 : 1) << L"\r\n";
	o << L"bitmapcachepersistenable:i:" << (e.bitmapCache ? 1 : 0) << L"\r\n";
	o << L"autoreconnection enabled:i:" << (p.reconnect ? 1 : 0) << L"\r\n";
	o << L"authentication level:i:" << (int)p.authLevel << L"\r\n";
	o << L"gatewayhostname:s:" << p.gatewayHost << L"\r\n";
	o << L"gatewayusagemethod:i:"
	  << (p.gatewayMode == GatewayMode::Always   ? 1
	      : p.gatewayMode == GatewayMode::Detect ? 2
	                                             : 4)
	  << L"\r\n";
	o << L"quantardp pqc mode:s:" << PqcPolicyName(p.pqc) << L"\r\n";
	o << L"enablerdsaadauth:i:" << (p.webAccount ? 1 : 0) << L"\r\n";
	if (p.adminSession)
		o << L"administrative session:i:1\r\n";
	if (p.restrictedAdmin)
		o << L"quantardp restricted admin:i:1\r\n";
	if (p.runAsAdmin)
		o << L"quantardp run as administrator:i:1\r\n";
	if (!p.extraArgs.empty())
		o << L"quantardp extra args:s:" << p.extraArgs << L"\r\n";
	if (!p.displayName.empty())
		o << L"quantardp display name:s:" << p.displayName << L"\r\n";
	if (!p.lastLog.empty())
		o << L"quantardp last log:s:" << p.lastLog << L"\r\n";
	if (!p.lastConnected.empty())
		o << L"quantardp last connected:s:" << p.lastConnected << L"\r\n";
	for (const auto& l : p.passthrough)
		o << l << L"\r\n";

	// mstsc writes UTF-16LE with BOM; do the same for round-tripping.
	const std::wstring text = o.str();
	std::ofstream f(path, std::ios::binary | std::ios::trunc);
	if (!f)
	{
		error = L"Unable to write " + path;
		return false;
	}
	const unsigned char bom[2] = { 0xFF, 0xFE };
	f.write(reinterpret_cast<const char*>(bom), 2);
	f.write(reinterpret_cast<const char*>(text.data()), (std::streamsize)(text.size() * sizeof(wchar_t)));
	return f.good();
}

std::vector<std::wstring> SplitArgs(const std::wstring& s)
{
	std::vector<std::wstring> out;
	if (Trim(s).empty())
		return out;
	int argc = 0;
	const std::wstring cmd = L"x " + s; // CommandLineToArgvW treats argv[0] specially
	LPWSTR* argv = CommandLineToArgvW(cmd.c_str(), &argc);
	if (!argv)
		return out;
	for (int i = 1; i < argc; i++)
		out.emplace_back(argv[i]);
	LocalFree(argv);
	return out;
}

std::wstring QuoteArg(const std::wstring& arg)
{
	if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos)
		return arg;

	std::wstring q = L"\"";
	for (auto it = arg.begin();; ++it)
	{
		size_t backslashes = 0;
		while (it != arg.end() && *it == L'\\')
		{
			++it;
			++backslashes;
		}
		if (it == arg.end())
		{
			q.append(backslashes * 2, L'\\');
			break;
		}
		if (*it == L'"')
		{
			q.append(backslashes * 2 + 1, L'\\');
			q.push_back(*it);
		}
		else
		{
			q.append(backslashes, L'\\');
			q.push_back(*it);
		}
	}
	q.push_back(L'"');
	return q;
}

bool UsesWebAccount(const Profile& p)
{
	return p.webAccount || _wcsnicmp(p.user.c_str(), L"AzureAD\\", 8) == 0;
}

std::vector<std::wstring> BuildClientArgs(const Profile& p, const std::wstring& forcedArgs)
{
	std::vector<std::wstring> a;
	a.push_back(L"/v:" + p.host);
	if (!p.user.empty())
		a.push_back(L"/u:" + p.user);
	a.push_back(L"/t:" + p.host + L" - " DYBER_PRODUCT);

	// Display
	if (p.fullScreen || p.multimon)
		a.push_back(L"/f");
	else
		a.push_back(L"/size:" + std::to_wstring(p.width) + L"x" + std::to_wstring(p.height));
	if (p.multimon)
		a.push_back(L"/multimon");
	if (p.dynamicResolution)
		a.push_back(L"/dynamic-resolution");
	// 32 bpp is the default; passing /bpp also turns off the automatic GFX/H.264 setup, which is
	// what the lower color depths are for (less bandwidth).
	if (p.bpp != 32)
		a.push_back(L"/bpp:" + std::to_wstring(p.bpp));

	// Local resources
	a.push_back(p.clipboard ? L"+clipboard" : L"-clipboard");
	if (p.drives)
		a.push_back(L"+drives");
	if (p.printers)
		a.push_back(L"/printer");
	if (p.smartcards)
		a.push_back(L"/smartcard");
	switch (p.audio)
	{
		case AudioMode::Remote:
			a.push_back(L"/audio-mode:1");
			break;
		case AudioMode::None:
			a.push_back(L"/audio-mode:2");
			break;
		case AudioMode::Local:
		default:
			a.push_back(L"/sound");
			break;
	}
	if (p.microphone)
		a.push_back(L"/microphone");
	const bool grab = p.keyboard == KeyboardHook::Remote ||
	                  (p.keyboard == KeyboardHook::FullScreenOnly && (p.fullScreen || p.multimon));
	a.push_back(grab ? L"+grab-keyboard" : L"-grab-keyboard");

	// Experience. /network sets mstsc-like defaults first (FreeRDP applies it before the other
	// options), then each checkbox overrides them, as in mstsc.
	a.push_back(L"/network:" + std::to_wstring((int)p.connectionType));
	if (p.connectionType != ConnectionType::AutoDetect)
	{
		const auto& e = p.experience;
		a.push_back(e.wallpaper ? L"+wallpaper" : L"-wallpaper");
		a.push_back(e.fontSmoothing ? L"+fonts" : L"-fonts");
		a.push_back(e.desktopComposition ? L"+aero" : L"-aero");
		a.push_back(e.windowDrag ? L"+window-drag" : L"-window-drag");
		a.push_back(e.menuAnims ? L"+menu-anims" : L"-menu-anims");
		a.push_back(e.themes ? L"+themes" : L"-themes");
	}
	if (p.experience.bitmapCache)
		a.push_back(L"/cache:persist");

	// Gateway
	if (p.gatewayMode != GatewayMode::None && !p.gatewayHost.empty())
	{
		a.push_back(L"/gateway:g:" + p.gatewayHost + L",usage-method:" +
		            (p.gatewayMode == GatewayMode::Detect ? L"detect" : L"direct"));
	}

	if (p.reconnect)
		a.push_back(L"+auto-reconnect");

	// Server authentication: "Warn me" is FreeRDP's default (prompt on an untrusted certificate).
	if (p.authLevel == AuthLevel::Connect)
		a.push_back(L"/cert:ignore");
	else if (p.authLevel == AuthLevel::Deny)
		a.push_back(L"/cert:deny");

	// PQCMode "required" must forbid TLS 1.2, where the hybrid ML-KEM groups do not exist and
	// RSA/DHE key exchange would be possible.
	if (p.pqc == PqcPolicy::Require)
		a.push_back(L"/tls:enforce:1.3");

	// Sign-in. Entra ID web sign-in goes through Microsoft's sign-in page in a WebView2 window
	// (freerdp-webview-aad-helper), so the tenant's MFA - an Authenticator push - applies even
	// when the user signs in with a password. "aad:on" adds it to the offered protocols: a PC
	// without Entra ID sign-in still gets NLA.
	if (UsesWebAccount(p))
		a.push_back(L"/sec:aad:on");
	if (p.adminSession)
		a.push_back(L"/admin");
	if (p.restrictedAdmin)
		a.push_back(L"/restricted-admin");

	for (auto& x : SplitArgs(p.extraArgs))
		a.push_back(std::move(x));
	for (auto& x : SplitArgs(forcedArgs))
		a.push_back(std::move(x));
	return a;
}
