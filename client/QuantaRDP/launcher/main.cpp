// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
// QuantaRDP launcher. The home window (home.cpp) lists saved PCs like the Windows App; the
// classic Remote Desktop Connection (mstsc) dialog in this file is Quick Connect and the full
// settings editor. The launcher owns connection profiles (.rdp files), admin presets
// (quantardp.ini), the post-quantum TLS policy and per-session logging, then starts the
// FreeRDP SDL3 client with the matching command line (session.cpp).
//
//   QuantaRDP.exe                    home window: saved PCs, Quick Connect, settings
//   QuantaRDP.exe /classic           the Remote Desktop Connection dialog only
//   QuantaRDP.exe file.rdp           connect using file.rdp (like double-clicking in Explorer)
//   QuantaRDP.exe /edit file.rdp     edit file.rdp in the Remote Desktop Connection dialog
//   QuantaRDP.exe /tools [host]      open the Network Tools window (/check: run the PQC check)
//   QuantaRDP.exe /bwserver          open Network Tools and start the bandwidth test server

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <ctime>
#include <string>
#include <vector>

#include "classic.hpp"
#include "home.hpp"
#include "policy.hpp"
#include "profile.hpp"
#include "resource.h"
#include "session.hpp"
#include "theme.hpp"
#include "toolswnd.hpp"

namespace
{
constexpr UINT WM_APP_SETHOST = WM_APP + 1; // wParam: item index, lParam: combo HWND
constexpr UINT WM_APP_RELAYOUT = WM_APP + 2;
constexpr int kMaxMru = 10;
constexpr int kPages = 6;
const wchar_t* const kRegKey = L"Software\\" DYBER_VENDOR L"\\" DYBER_PRODUCT;
const wchar_t* const kHelpUrl = L"https://github.com/dyber-pqc/QuantaRDP#readme";

// Dialog-unit geometry of IDD_MAIN (see launcher.rc).
constexpr int kExpandedHeight = 312;
constexpr int kExpandedButtonsY = 290;
constexpr int kCollapsedHeight = 130;
constexpr int kCollapsedButtonsY = 108;

struct Resolution
{
	int w, h;
};
const Resolution kResolutions[] = { { 640, 480 },   { 800, 600 },   { 1024, 768 },  { 1280, 720 },
	                                { 1280, 800 },  { 1280, 1024 }, { 1366, 768 },  { 1440, 900 },
	                                { 1600, 900 },  { 1680, 1050 }, { 1920, 1080 }, { 1920, 1200 },
	                                { 2560, 1440 }, { 2560, 1600 }, { 3440, 1440 }, { 3840, 2160 } };
const int kColorDepths[] = { 15, 16, 24, 32 };
// Combo order of "If server authentication fails" (mstsc order).
const AuthLevel kAuthOrder[] = { AuthLevel::Connect, AuthLevel::Warn, AuthLevel::Deny };

enum Page
{
	PageGeneral,
	PageDisplay,
	PageResources,
	PageExperience,
	PageSignIn,
	PageAdvanced
};

struct App
{
	HINSTANCE inst = nullptr;
	Policy policy;
	Profile profile;
	HWND main = nullptr;
	HWND tabs = nullptr;
	HWND pages[kPages] = {};
	bool expanded = false;
	std::vector<std::wstring> hostItems; // combo item index -> host
	std::vector<Resolution> resItems;    // slider positions; one past the end = full screen
	GatewayMode gatewayMode = GatewayMode::None;
	std::wstring gatewayHost;
	HFONT bannerSmall = nullptr;
	HFONT bannerLarge = nullptr;
	HFONT optionsFont = nullptr;
	HFONT optionsGlyph = nullptr;
	HICON bannerIcon = nullptr;
	std::vector<HICON> groupIcons;
	std::wstring editPath; // /edit or a saved PC: Save writes here, the main button saves and closes
	ClassicResult result = ClassicResult::Cancel;
};
App g;

// ---------------------------------------------------------------------------
// Paths, registry, small helpers

std::wstring DefaultRdpPath()
{
	return AppDataDir(FOLDERID_RoamingAppData) + L"\\Default.rdp";
}

std::wstring GetText(HWND page, int id)
{
	HWND h = GetDlgItem(page, id);
	const int n = GetWindowTextLengthW(h);
	std::wstring s((size_t)n + 1, L'\0');
	GetWindowTextW(h, s.data(), n + 1);
	s.resize((size_t)n);
	return s;
}

bool Checked(HWND page, int id)
{
	return IsDlgButtonChecked(page, id) == BST_CHECKED;
}

void Check(HWND page, int id, bool on)
{
	CheckDlgButton(page, id, on ? BST_CHECKED : BST_UNCHECKED);
}

void Enable(HWND page, int id, bool on)
{
	EnableWindow(GetDlgItem(page, id), on);
}

void ComboAdd(HWND page, int id, const wchar_t* text)
{
	SendDlgItemMessageW(page, id, CB_ADDSTRING, 0, (LPARAM)text);
}

int ComboSel(HWND page, int id)
{
	return (int)SendDlgItemMessageW(page, id, CB_GETCURSEL, 0, 0);
}

void ComboSetSel(HWND page, int id, int idx)
{
	SendDlgItemMessageW(page, id, CB_SETCURSEL, (WPARAM)idx, 0);
}

void ErrorBox(HWND owner, const std::wstring& msg)
{
	MessageBoxW(owner, msg.c_str(), L"QuantaRDP", MB_OK | MB_ICONERROR);
}

std::vector<std::wstring> LoadMru()
{
	std::vector<std::wstring> out;
	wchar_t buf[8192] = {};
	DWORD size = sizeof(buf) - sizeof(wchar_t) * 2;
	if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"MRU", RRF_RT_REG_MULTI_SZ, nullptr, buf, &size) ==
	    ERROR_SUCCESS)
	{
		for (const wchar_t* p = buf; *p; p += wcslen(p) + 1)
			out.emplace_back(p);
	}
	return out;
}

void SaveMru(const std::wstring& host)
{
	auto mru = LoadMru();
	std::vector<std::wstring> next{ host };
	for (const auto& h : mru)
		if (_wcsicmp(h.c_str(), host.c_str()) != 0 && (int)next.size() < kMaxMru)
			next.push_back(h);

	std::wstring multi;
	for (const auto& h : next)
		multi += h + L'\0';
	multi += L'\0';

	HKEY key = nullptr;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
	                    nullptr) == ERROR_SUCCESS)
	{
		RegSetValueExW(key, L"MRU", 0, REG_MULTI_SZ, (const BYTE*)multi.data(),
		               (DWORD)(multi.size() * sizeof(wchar_t)));
		RegCloseKey(key);
	}
}

bool LoadShowOptions()
{
	DWORD v = 0, size = sizeof(v);
	return RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"ShowOptions", RRF_RT_REG_DWORD, nullptr, &v,
	                    &size) == ERROR_SUCCESS &&
	       v != 0;
}

void SaveShowOptions(bool on)
{
	HKEY key = nullptr;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
	                    nullptr) == ERROR_SUCCESS)
	{
		const DWORD v = on ? 1 : 0;
		RegSetValueExW(key, L"ShowOptions", 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
		RegCloseKey(key);
	}
}

// ---------------------------------------------------------------------------
// Look: banner, group icons

UINT DpiOf(HWND w)
{
	const UINT dpi = GetDpiForWindow(w);
	return dpi ? dpi : 96;
}

void CreateBannerResources()
{
	const UINT dpi = DpiOf(g.main);
	for (HFONT* f : { &g.bannerSmall, &g.bannerLarge, &g.optionsFont, &g.optionsGlyph })
		if (*f)
		{
			DeleteObject(*f);
			*f = nullptr;
		}
	if (g.bannerIcon)
		DestroyIcon(g.bannerIcon);

	// mstsc: "Remote Desktop" in a light weight over a bold "Connection", both in dark blue.
	LOGFONTW lf{};
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfQuality = CLEARTYPE_QUALITY;
	wcscpy_s(lf.lfFaceName, L"Segoe UI");
	lf.lfHeight = -MulDiv(17, (int)dpi, 72);
	lf.lfWeight = FW_NORMAL;
	g.bannerSmall = CreateFontIndirectW(&lf);
	lf.lfWeight = FW_BOLD;
	g.bannerLarge = CreateFontIndirectW(&lf);
	g.optionsFont = MakeFont(9, FW_NORMAL, dpi);
	g.optionsGlyph = MakeIconFont(7, dpi);

	const int size = MulDiv(48, (int)dpi, 96);
	LoadIconWithScaleDown(g.inst, MAKEINTRESOURCEW(IDI_APP), size, size, &g.bannerIcon);
}

// Header like mstsc: a pale blue gradient, the logo, "Remote Desktop" over a bold "Connection",
// and a dark blue band along the bottom edge.
void DrawBanner(const DRAWITEMSTRUCT* di)
{
	const UINT dpi = DpiOf(g.main);
	const RECT rc = di->rcItem;
	HDC dc = di->hDC;
	const int bandH = MulDiv(4, (int)dpi, 96);

	TRIVERTEX v[2] = { { rc.left, rc.top, 0xFF00, 0xFF00, 0xFF00, 0xFF00 },
		               { rc.right, rc.bottom - bandH, 0xD800, 0xE400, 0xF300, 0xFF00 } };
	GRADIENT_RECT gr = { 0, 1 };
	GradientFill(dc, v, 2, &gr, 1, GRADIENT_FILL_RECT_V);

	TRIVERTEX band[2] = { { rc.left, rc.bottom - bandH, 0x1300, 0x3000, 0x7A00, 0xFF00 },
		                  { rc.right, rc.bottom, 0x3A00, 0x7400, 0xD800, 0xFF00 } };
	GradientFill(dc, band, 2, &gr, 1, GRADIENT_FILL_RECT_H);

	const int pad = MulDiv(18, (int)dpi, 96);
	const int iconSize = MulDiv(48, (int)dpi, 96);
	const int bannerH = rc.bottom - rc.top - bandH;
	if (g.bannerIcon)
		DrawIconEx(dc, rc.left + pad, rc.top + (bannerH - iconSize) / 2, g.bannerIcon, iconSize, iconSize, 0,
		           nullptr, DI_NORMAL);

	SetBkMode(dc, TRANSPARENT);
	const int textX = rc.left + pad + iconSize + MulDiv(16, (int)dpi, 96);
	TEXTMETRICW tm{};
	HGDIOBJ old = SelectObject(dc, g.bannerSmall);
	GetTextMetricsW(dc, &tm);
	const int lineH = tm.tmHeight - tm.tmInternalLeading / 2;
	int y = rc.top + (bannerH - 2 * lineH) / 2 - MulDiv(1, (int)dpi, 96);

	SetTextColor(dc, RGB(0x1B, 0x3A, 0x8C));
	const wchar_t line1[] = L"Remote Desktop";
	TextOutW(dc, textX, y, line1, (int)wcslen(line1));
	y += lineH;
	SelectObject(dc, g.bannerLarge);
	const wchar_t line2[] = L"Connection";
	TextOutW(dc, textX, y, line2, (int)wcslen(line2));
	SelectObject(dc, old);
}

// "Show Options" like mstsc: a round blue button with a chevron, then the label, no frame.
void DrawOptionsButton(const DRAWITEMSTRUCT* di)
{
	const UINT dpi = DpiOf(g.main);
	HDC dc = di->hDC;
	RECT rc = di->rcItem;
	FillRect(dc, &rc, GetSysColorBrush(COLOR_BTNFACE));

	const bool pressed = (di->itemState & ODS_SELECTED) != 0;
	const int d = MulDiv(16, (int)dpi, 96);
	const int cx = rc.left + MulDiv(4, (int)dpi, 96) + d / 2;
	const int cy = (rc.top + rc.bottom) / 2;
	FillCircle(dc, cx, cy, d / 2, pressed ? RGB(0x1B, 0x3A, 0x8C) : RGB(0x2F, 0x5F, 0xC4));
	FillCircle(dc, cx, cy - d / 8, d / 3, pressed ? RGB(0x24, 0x4B, 0xA6) : RGB(0x4C, 0x7F, 0xE0));

	const wchar_t glyph[2] = { g.expanded ? Glyph::ChevronUp : Glyph::ChevronDown, 0 };
	RECT gr = { cx - d / 2, cy - d / 2, cx + d / 2 + 1, cy + d / 2 + 1 };
	Text(dc, g.optionsGlyph, RGB(0xFF, 0xFF, 0xFF), gr, glyph, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

	wchar_t label[64] = {};
	GetWindowTextW(di->hwndItem, label, ARRAYSIZE(label));
	RECT tr = rc;
	tr.left = cx + d / 2 + MulDiv(6, (int)dpi, 96);
	HGDIOBJ old = SelectObject(dc, g.optionsFont);
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, GetSysColor(COLOR_BTNTEXT));
	RECT measure = tr;
	DrawTextW(dc, label, -1, &measure, DT_SINGLELINE | DT_VCENTER | DT_CALCRECT);
	DrawTextW(dc, label, -1, &tr, DT_SINGLELINE | DT_VCENTER | ((di->itemState & ODS_NOACCEL) ? DT_HIDEPREFIX : 0));
	SelectObject(dc, old);
	if ((di->itemState & ODS_FOCUS) && !(di->itemState & ODS_NOFOCUSRECT))
	{
		RECT fr = { tr.left - 2, cy - (measure.bottom - measure.top) / 2 - 1, tr.left + (measure.right - measure.left) + 2,
			        cy + (measure.bottom - measure.top) / 2 + 1 };
		DrawFocusRect(dc, &fr);
	}
}

HICON StockIcon(SHSTOCKICONID id, int size)
{
	SHSTOCKICONINFO sii{ sizeof(sii) };
	if (FAILED(SHGetStockIconInfo(id, SHGSI_ICONLOCATION, &sii)))
		return nullptr;
	HICON icon = nullptr;
	if (FAILED(SHDefExtractIconW(sii.szPath, sii.iIcon, 0, &icon, nullptr, (UINT)size)))
		return nullptr;
	return icon;
}

void LoadGroupIcons()
{
	for (HICON i : g.groupIcons)
		DestroyIcon(i);
	g.groupIcons.clear();

	const int size = MulDiv(32, (int)DpiOf(g.main), 96);
	struct Item
	{
		int page;
		int id;
		SHSTOCKICONID stock; // SIID_INVALID: the Dyber logo
	};
	const Item items[] = {
		{ PageGeneral, IDC_ICO_LOGON, SIID_USERS },
		{ PageGeneral, IDC_ICO_CONN, SIID_INVALID },
		{ PageDisplay, IDC_ICO_DISPLAY, SIID_DESKTOPPC },
		{ PageDisplay, IDC_ICO_COLORS, SIID_IMAGEFILES },
		{ PageResources, IDC_ICO_AUDIO, SIID_AUDIOFILES },
		{ PageResources, IDC_ICO_KEYBOARD, SIID_SETTINGS },
		{ PageResources, IDC_ICO_DEVICES, SIID_PRINTER },
		{ PageExperience, IDC_ICO_PERF, SIID_NETWORKCONNECT },
		{ PageSignIn, IDC_ICO_WEBACCOUNT, SIID_USERS },
		{ PageSignIn, IDC_ICO_ADMIN, SIID_SHIELD },
		{ PageAdvanced, IDC_ICO_AUTH, SIID_LOCK },
		{ PageAdvanced, IDC_ICO_GW, SIID_WORLD },
		{ PageAdvanced, IDC_ICO_PQC, SIID_KEY },
	};
	for (const auto& it : items)
	{
		HICON icon = nullptr;
		if (it.stock == SIID_INVALID)
			LoadIconWithScaleDown(g.inst, MAKEINTRESOURCEW(IDI_APP), size, size, &icon);
		else if (it.id == IDC_ICO_KEYBOARD)
		{
			// The keyboard icon of the Keyboard control panel (main.cpl, icon resource 200).
			wchar_t sys[MAX_PATH] = {};
			GetSystemDirectoryW(sys, ARRAYSIZE(sys));
			const std::wstring cpl = std::wstring(sys) + L"\\main.cpl";
			if (FAILED(SHDefExtractIconW(cpl.c_str(), -200, 0, &icon, nullptr, (UINT)size)))
				icon = nullptr;
		}
		if (!icon && it.stock != SIID_INVALID)
			icon = StockIcon(it.stock, size);
		if (!icon)
			continue;
		g.groupIcons.push_back(icon);
		SendDlgItemMessageW(g.pages[it.page], it.id, STM_SETICON, (WPARAM)icon, 0);
	}
}

// ---------------------------------------------------------------------------
// Profile <-> UI

void FillHostCombo(HWND parent, int id)
{
	SendDlgItemMessageW(parent, id, CB_RESETCONTENT, 0, 0);
	for (size_t i = 0; i < g.hostItems.size(); i++)
	{
		std::wstring label = g.hostItems[i];
		for (const auto& s : g.policy.servers)
			if (s.host == g.hostItems[i] && s.name != s.host)
				label = s.name + L"  (" + s.host + L")";
		ComboAdd(parent, id, label.c_str());
	}
}

void LoadHostItems()
{
	g.hostItems.clear();
	for (const auto& s : g.policy.servers)
		g.hostItems.push_back(s.host);
	for (const auto& h : LoadMru())
	{
		bool dup = false;
		for (const auto& x : g.hostItems)
			dup = dup || _wcsicmp(x.c_str(), h.c_str()) == 0;
		if (!dup)
			g.hostItems.push_back(h);
	}
	FillHostCombo(g.pages[PageGeneral], IDC_HOST);
	FillHostCombo(g.main, IDC_C_HOST);
}

// Collapsed view <-> General tab. The General tab is the source of truth.
void SyncToCollapsed()
{
	HWND gen = g.pages[PageGeneral];
	SetDlgItemTextW(g.main, IDC_C_HOST, GetText(gen, IDC_HOST).c_str());
	const std::wstring user = GetText(gen, IDC_USER);
	SetDlgItemTextW(g.main, IDC_C_USER, user.empty() ? L"None specified" : user.c_str());
}

void SyncFromCollapsed()
{
	SetDlgItemTextW(g.pages[PageGeneral], IDC_HOST, GetText(g.main, IDC_C_HOST).c_str());
}

void UpdatePqcInfo()
{
	HWND adv = g.pages[PageAdvanced];
	const wchar_t* text = L"";
	switch (ComboSel(adv, IDC_PQC))
	{
		case 0:
			text = L"Offers hybrid X25519+ML-KEM-768 first; falls back to classical key "
			       L"exchange if the host does not support it.";
			break;
		case 1:
			text = L"TLS 1.3 with ML-KEM hybrid key exchange only. Hosts without it will "
			       L"fail to connect.";
			break;
		case 2:
			text = L"Classical key exchange only (X25519 / ECDHE). Use for troubleshooting.";
			break;
	}
	SetDlgItemTextW(adv, IDC_PQC_INFO, text);
}

void UpdateGatewaySummary()
{
	std::wstring s;
	if (g.gatewayMode == GatewayMode::None || g.gatewayHost.empty())
		s = L"Not using an RD Gateway server.";
	else
		s = L"Gateway: " + g.gatewayHost +
		    (g.gatewayMode == GatewayMode::Detect ? L" (bypassed for local addresses)" : L"");
	SetDlgItemTextW(g.pages[PageAdvanced], IDC_GW_SUMMARY, s.c_str());
}

int SliderMax()
{
	return (int)g.resItems.size(); // last position = full screen
}

void UpdateResLabel()
{
	HWND disp = g.pages[PageDisplay];
	const int pos = (int)SendDlgItemMessageW(disp, IDC_RES_SLIDER, TBM_GETPOS, 0, 0);
	std::wstring text = L"Full Screen";
	if (Checked(disp, IDC_MULTIMON))
		text = L"Full Screen (all monitors)";
	else if (pos >= 0 && pos < SliderMax())
		text = std::to_wstring(g.resItems[(size_t)pos].w) + L" by " +
		       std::to_wstring(g.resItems[(size_t)pos].h) + L" pixels";
	SetDlgItemTextW(disp, IDC_RES_LABEL, text.c_str());
}

void FillResolutions(const Profile& p)
{
	// Sizes that fit the monitor this window is on, like mstsc's slider.
	MONITORINFO mi{ sizeof(mi) };
	GetMonitorInfoW(MonitorFromWindow(g.main, MONITOR_DEFAULTTOPRIMARY), &mi);
	const int mw = mi.rcMonitor.right - mi.rcMonitor.left;
	const int mh = mi.rcMonitor.bottom - mi.rcMonitor.top;

	g.resItems.clear();
	for (const auto& r : kResolutions)
		if (r.w <= mw && r.h <= mh)
			g.resItems.push_back(r);
	bool found = false;
	for (const auto& r : g.resItems)
		found = found || (r.w == p.width && r.h == p.height);
	if (!found && p.width > 0 && p.height > 0)
	{
		g.resItems.push_back({ p.width, p.height });
		std::sort(g.resItems.begin(), g.resItems.end(), [](const Resolution& a, const Resolution& b) {
			return a.w * a.h < b.w * b.h || (a.w * a.h == b.w * b.h && a.w < b.w);
		});
	}

	HWND disp = g.pages[PageDisplay];
	SendDlgItemMessageW(disp, IDC_RES_SLIDER, TBM_SETRANGE, TRUE, MAKELPARAM(0, SliderMax()));
	int pos = SliderMax();
	if (!p.fullScreen)
		for (size_t i = 0; i < g.resItems.size(); i++)
			if (g.resItems[i].w == p.width && g.resItems[i].h == p.height)
				pos = (int)i;
	SendDlgItemMessageW(disp, IDC_RES_SLIDER, TBM_SETPOS, TRUE, pos);
}

const int kExperienceIds[] = { IDC_EXP_WALLPAPER, IDC_EXP_FONTS, IDC_EXP_AERO,       IDC_EXP_DRAG,
	                           IDC_EXP_ANIMS,     IDC_EXP_THEMES, IDC_EXP_BITMAPCACHE };

void SetExperienceChecks(const Experience& e)
{
	HWND exp = g.pages[PageExperience];
	const bool v[] = { e.wallpaper, e.fontSmoothing, e.desktopComposition, e.windowDrag,
		               e.menuAnims, e.themes,        e.bitmapCache };
	for (size_t i = 0; i < ARRAYSIZE(kExperienceIds); i++)
		Check(exp, kExperienceIds[i], v[i]);
}

ConnectionType SelectedSpeed()
{
	const int i = ComboSel(g.pages[PageExperience], IDC_SPEED);
	return (i >= 0 && i < 7) ? (ConnectionType)(i + 1) : ConnectionType::AutoDetect;
}

void UpdateEnables()
{
	HWND disp = g.pages[PageDisplay];
	Enable(disp, IDC_RES_SLIDER, !Checked(disp, IDC_MULTIMON));
	UpdateResLabel();

	// With automatic detection the server and client pick the visual features (as in mstsc).
	HWND exp = g.pages[PageExperience];
	const bool manual = SelectedSpeed() != ConnectionType::AutoDetect;
	for (size_t i = 0; i + 1 < ARRAYSIZE(kExperienceIds); i++)
		Enable(exp, kExperienceIds[i], manual);

	HWND adv = g.pages[PageAdvanced];
	Enable(adv, IDC_PQC, !g.policy.lockPqc);
	const int extraShow = g.policy.lockExtraArgs ? SW_HIDE : SW_SHOW;
	ShowWindow(GetDlgItem(adv, IDC_EXTRA), extraShow);
	ShowWindow(GetDlgItem(adv, IDC_EXTRA_LABEL), extraShow);
}

void ProfileToUi(const Profile& p)
{
	HWND gen = g.pages[PageGeneral], disp = g.pages[PageDisplay], res = g.pages[PageResources],
	     exp = g.pages[PageExperience], adv = g.pages[PageAdvanced];

	LoadHostItems();
	SetDlgItemTextW(gen, IDC_HOST, p.host.c_str());
	SetDlgItemTextW(gen, IDC_USER, p.user.c_str());

	std::wstring info;
	if (!g.policy.sourcePath.empty())
	{
		info = std::wstring(L"Defaults come from ") + PathFindFileNameW(g.policy.sourcePath.c_str()) +
		       L" (managed settings).";
		if (g.policy.lockGateway || g.policy.lockPqc)
			info += L" Some options are set by your administrator.";
	}
	SetDlgItemTextW(gen, IDC_POLICY_INFO, info.c_str());

	FillResolutions(p);
	Check(disp, IDC_MULTIMON, p.multimon);
	Check(disp, IDC_DYNRES, p.dynamicResolution);
	int colors = 3;
	for (int i = 0; i < (int)ARRAYSIZE(kColorDepths); i++)
		if (kColorDepths[i] == p.bpp)
			colors = i;
	ComboSetSel(disp, IDC_COLORS, colors);

	ComboSetSel(res, IDC_AUDIO, (int)p.audio);
	Check(res, IDC_MIC, p.microphone);
	ComboSetSel(res, IDC_KEYBOARD, (int)p.keyboard);
	Check(res, IDC_CLIPBOARD, p.clipboard);
	Check(res, IDC_PRINTERS, p.printers);
	Check(res, IDC_SMARTCARDS, p.smartcards);
	Check(res, IDC_DRIVES, p.drives);

	ComboSetSel(exp, IDC_SPEED, (int)p.connectionType - 1);
	SetExperienceChecks(p.connectionType == ConnectionType::AutoDetect
	                        ? Experience{ true, true, true, true, true, true, p.experience.bitmapCache }
	                        : p.experience);
	Check(exp, IDC_EXP_RECONNECT, p.reconnect);

	for (int i = 0; i < (int)ARRAYSIZE(kAuthOrder); i++)
		if (kAuthOrder[i] == p.authLevel)
			ComboSetSel(adv, IDC_AUTH, i);
	g.gatewayMode = p.gatewayMode;
	g.gatewayHost = p.gatewayHost;
	UpdateGatewaySummary();
	ComboSetSel(adv, IDC_PQC, (int)p.pqc);
	SetDlgItemTextW(adv, IDC_EXTRA, p.extraArgs.c_str());

	HWND sign = g.pages[PageSignIn];
	Check(sign, IDC_WEBACCOUNT, UsesWebAccount(p));
	Check(sign, IDC_ADMIN_SESSION, p.adminSession);
	Check(sign, IDC_RESTRICTED_ADMIN, p.restrictedAdmin);
	Check(sign, IDC_RUN_AS_ADMIN, p.runAsAdmin);

	UpdatePqcInfo();
	UpdateEnables();
	SyncToCollapsed();
}

Profile UiToProfile()
{
	if (!g.expanded)
		SyncFromCollapsed();

	HWND gen = g.pages[PageGeneral], disp = g.pages[PageDisplay], res = g.pages[PageResources],
	     exp = g.pages[PageExperience], adv = g.pages[PageAdvanced];
	Profile p = g.profile; // keeps passthrough lines

	p.host = GetText(gen, IDC_HOST);
	p.user = GetText(gen, IDC_USER);

	const int pos = (int)SendDlgItemMessageW(disp, IDC_RES_SLIDER, TBM_GETPOS, 0, 0);
	p.fullScreen = pos >= SliderMax();
	if (!p.fullScreen && pos >= 0)
	{
		p.width = g.resItems[(size_t)pos].w;
		p.height = g.resItems[(size_t)pos].h;
	}
	p.multimon = Checked(disp, IDC_MULTIMON);
	p.dynamicResolution = Checked(disp, IDC_DYNRES);
	const int colors = ComboSel(disp, IDC_COLORS);
	p.bpp = (colors >= 0 && colors < (int)ARRAYSIZE(kColorDepths)) ? kColorDepths[colors] : 32;

	p.audio = (AudioMode)std::max(0, ComboSel(res, IDC_AUDIO));
	p.microphone = Checked(res, IDC_MIC);
	p.keyboard = (KeyboardHook)std::max(0, ComboSel(res, IDC_KEYBOARD));
	p.clipboard = Checked(res, IDC_CLIPBOARD);
	p.printers = Checked(res, IDC_PRINTERS);
	p.smartcards = Checked(res, IDC_SMARTCARDS);
	p.drives = Checked(res, IDC_DRIVES);

	p.connectionType = SelectedSpeed();
	auto& e = p.experience;
	e.wallpaper = Checked(exp, IDC_EXP_WALLPAPER);
	e.fontSmoothing = Checked(exp, IDC_EXP_FONTS);
	e.desktopComposition = Checked(exp, IDC_EXP_AERO);
	e.windowDrag = Checked(exp, IDC_EXP_DRAG);
	e.menuAnims = Checked(exp, IDC_EXP_ANIMS);
	e.themes = Checked(exp, IDC_EXP_THEMES);
	e.bitmapCache = Checked(exp, IDC_EXP_BITMAPCACHE);
	p.reconnect = Checked(exp, IDC_EXP_RECONNECT);

	const int auth = ComboSel(adv, IDC_AUTH);
	p.authLevel = (auth >= 0 && auth < (int)ARRAYSIZE(kAuthOrder)) ? kAuthOrder[auth] : AuthLevel::Warn;
	p.gatewayMode = g.gatewayMode;
	p.gatewayHost = g.gatewayHost;
	if (p.gatewayHost.empty())
		p.gatewayMode = GatewayMode::None;
	p.pqc = (PqcPolicy)std::max(0, ComboSel(adv, IDC_PQC));
	p.extraArgs = GetText(adv, IDC_EXTRA);

	HWND sign = g.pages[PageSignIn];
	p.webAccount = Checked(sign, IDC_WEBACCOUNT);
	p.adminSession = Checked(sign, IDC_ADMIN_SESSION);
	p.restrictedAdmin = Checked(sign, IDC_RESTRICTED_ADMIN);
	p.runAsAdmin = Checked(sign, IDC_RUN_AS_ADMIN);

	g.policy.enforce(p);
	return p;
}

// ---------------------------------------------------------------------------
// RD Gateway settings dialog

void UpdateGatewayDialog(HWND dlg)
{
	const bool locked = g.policy.lockGateway;
	const bool use = Checked(dlg, IDC_GW_USE);
	Enable(dlg, IDC_GW_USE, !locked);
	Enable(dlg, IDC_GW_NONE, !locked);
	Enable(dlg, IDC_GW_HOST, !locked && use);
	Enable(dlg, IDC_GW_BYPASS, !locked && use);
}

INT_PTR CALLBACK GatewayProc(HWND dlg, UINT msg, WPARAM wp, LPARAM)
{
	switch (msg)
	{
		case WM_INITDIALOG:
		{
			const bool use = g.gatewayMode != GatewayMode::None && !g.gatewayHost.empty();
			Check(dlg, IDC_GW_USE, use);
			Check(dlg, IDC_GW_NONE, !use);
			SetDlgItemTextW(dlg, IDC_GW_HOST, g.gatewayHost.c_str());
			Check(dlg, IDC_GW_BYPASS, g.gatewayMode != GatewayMode::Always);
			UpdateGatewayDialog(dlg);
			return TRUE;
		}
		case WM_COMMAND:
			switch (LOWORD(wp))
			{
				case IDC_GW_USE:
				case IDC_GW_NONE:
					Check(dlg, IDC_GW_USE, LOWORD(wp) == IDC_GW_USE);
					Check(dlg, IDC_GW_NONE, LOWORD(wp) == IDC_GW_NONE);
					UpdateGatewayDialog(dlg);
					if (LOWORD(wp) == IDC_GW_USE)
						SetFocus(GetDlgItem(dlg, IDC_GW_HOST));
					break;
				case IDOK:
				{
					const std::wstring host = GetText(dlg, IDC_GW_HOST);
					if (Checked(dlg, IDC_GW_USE))
					{
						if (host.empty())
						{
							ErrorBox(dlg, L"Enter the name of the RD Gateway server.");
							SetFocus(GetDlgItem(dlg, IDC_GW_HOST));
							return TRUE;
						}
						g.gatewayHost = host;
						g.gatewayMode = Checked(dlg, IDC_GW_BYPASS) ? GatewayMode::Detect : GatewayMode::Always;
					}
					else
					{
						g.gatewayHost = host; // kept, like mstsc, for when it is turned back on
						g.gatewayMode = GatewayMode::None;
					}
					EndDialog(dlg, IDOK);
					return TRUE;
				}
				case IDCANCEL:
					EndDialog(dlg, IDCANCEL);
					return TRUE;
			}
			break;
	}
	return FALSE;
}

// ---------------------------------------------------------------------------
// Main dialog

void ShowPage(int idx)
{
	for (int i = 0; i < kPages; i++)
		ShowWindow(g.pages[i], (g.expanded && i == idx) ? SW_SHOW : SW_HIDE);
}

void LayoutPages()
{
	RECT rc;
	GetWindowRect(g.tabs, &rc);
	MapWindowPoints(nullptr, g.main, (POINT*)&rc, 2);
	TabCtrl_AdjustRect(g.tabs, FALSE, &rc);
	for (HWND p : g.pages)
		SetWindowPos(p, HWND_TOP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
		             SWP_NOACTIVATE);
}

// Collapsed: computer name and user only. Expanded: the tabs. Same window, resized.
void ApplyLayout()
{
	HWND dlg = g.main;
	const int collapsedIds[] = { IDC_C_HOSTLABEL, IDC_C_HOST, IDC_C_USERLABEL, IDC_C_USER, IDC_C_HINT };
	for (int id : collapsedIds)
		ShowWindow(GetDlgItem(dlg, id), g.expanded ? SW_HIDE : SW_SHOW);
	ShowWindow(g.tabs, g.expanded ? SW_SHOW : SW_HIDE);
	ShowPage(TabCtrl_GetCurSel(g.tabs));

	SetDlgItemTextW(dlg, IDC_OPTIONS, g.expanded ? L"Hide &Options" : L"Show &Options");

	// Move the button row, then size the window to fit.
	RECT du = { 0, g.expanded ? kExpandedButtonsY : kCollapsedButtonsY, 0,
		        g.expanded ? kExpandedHeight : kCollapsedHeight };
	MapDialogRect(dlg, &du);
	const int buttonY = du.top, clientH = du.bottom;
	for (int id : { IDC_OPTIONS, IDOK, IDHELP })
	{
		HWND b = GetDlgItem(dlg, id);
		RECT r;
		GetWindowRect(b, &r);
		MapWindowPoints(nullptr, dlg, (POINT*)&r, 2);
		SetWindowPos(b, nullptr, r.left, buttonY, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
	}
	RECT wr, cr;
	GetWindowRect(dlg, &wr);
	GetClientRect(dlg, &cr);
	const int frameH = (wr.bottom - wr.top) - (cr.bottom - cr.top);
	SetWindowPos(dlg, nullptr, 0, 0, wr.right - wr.left, clientH + frameH,
	             SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	if (g.expanded)
		LayoutPages();
	InvalidateRect(dlg, nullptr, TRUE);
}

void SetExpanded(bool on)
{
	if (on == g.expanded)
		return;
	if (on)
		SyncFromCollapsed();
	else
		SyncToCollapsed();
	g.expanded = on;
	SaveShowOptions(on);
	ApplyLayout();
	SetFocus(on ? GetDlgItem(g.pages[PageGeneral], IDC_HOST) : GetDlgItem(g.main, IDC_C_HOST));
}

bool PickRdpFile(HWND owner, bool save, std::wstring& path)
{
	wchar_t buf[MAX_PATH * 2] = {};
	if (save)
	{
		std::wstring name = GetText(g.pages[PageGeneral], IDC_HOST);
		for (auto& c : name)
			if (wcschr(L"\\/:*?\"<>|", c))
				c = L'_';
		wcsncpy_s(buf, name.empty() ? L"Connection" : name.c_str(), _TRUNCATE);
	}
	const std::wstring initial = KnownFolder(FOLDERID_Documents);

	OPENFILENAMEW ofn{ sizeof(ofn) };
	ofn.hwndOwner = owner;
	ofn.lpstrFilter = L"Remote Desktop Files (*.rdp)\0*.rdp\0All Files (*.*)\0*.*\0";
	ofn.lpstrFile = buf;
	ofn.nMaxFile = ARRAYSIZE(buf);
	ofn.lpstrDefExt = L"rdp";
	ofn.lpstrInitialDir = initial.c_str();
	ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST |
	            (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
	const BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
	if (ok)
		path = buf;
	return ok != FALSE;
}

void ShowAbout(HWND owner)
{
	const std::wstring text =
	    L"QuantaRDP " DYBER_VERSION L"\n"
	    L"Post-quantum Remote Desktop client by Dyber, Inc.\n"
	    L"https://dyber.org\n\n"
	    L"TLS key exchange uses hybrid ML-KEM (FIPS 203) through OpenSSL 3.5.\n"
	    L"Based on FreeRDP, licensed under the Apache License 2.0.\n\n"
	    L"Report security issues to security@dyber.org.";
	MSGBOXPARAMSW mb{ sizeof(mb) };
	mb.hwndOwner = owner;
	mb.hInstance = g.inst;
	mb.lpszText = text.c_str();
	mb.lpszCaption = L"About QuantaRDP";
	mb.dwStyle = MB_OK | MB_USERICON;
	mb.lpszIcon = MAKEINTRESOURCEW(IDI_APP);
	MessageBoxIndirectW(&mb);
}

void OpenTools()
{
	// Separate process so the tools stay open after Connect closes this dialog.
	if (!g.expanded)
		SyncFromCollapsed();
	const std::wstring host = GetText(g.pages[PageGeneral], IDC_HOST);
	StartSelf(host.empty() ? L"/tools" : L"/tools " + QuoteArg(host));
}

INT_PTR CALLBACK PageProc(HWND page, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
		case WM_INITDIALOG:
			EnableThemeDialogTexture(page, ETDT_ENABLETAB);
			return TRUE;
		case WM_HSCROLL:
			if ((HWND)lp == GetDlgItem(page, IDC_RES_SLIDER))
				UpdateResLabel();
			break;
		case WM_COMMAND:
			switch (LOWORD(wp))
			{
				case IDC_HOST:
					if (HIWORD(wp) == CBN_SELCHANGE)
						PostMessageW(g.main, WM_APP_SETHOST, (WPARAM)ComboSel(page, IDC_HOST),
						             (LPARAM)GetDlgItem(page, IDC_HOST));
					break;
				case IDC_MULTIMON:
					UpdateEnables();
					break;
				case IDC_SPEED:
					if (HIWORD(wp) == CBN_SELCHANGE)
					{
						const ConnectionType t = SelectedSpeed();
						Experience e = ExperienceFor(t);
						if (t == ConnectionType::AutoDetect)
							e.bitmapCache = Checked(page, IDC_EXP_BITMAPCACHE);
						SetExperienceChecks(e);
						UpdateEnables();
					}
					break;
				case IDC_PQC:
					if (HIWORD(wp) == CBN_SELCHANGE)
						UpdatePqcInfo();
					break;
				case IDC_GW_SETTINGS:
					if (DialogBoxParamW(g.inst, MAKEINTRESOURCEW(IDD_GATEWAY), g.main, GatewayProc, 0) == IDOK)
						UpdateGatewaySummary();
					break;
				case IDC_OPENLOGS:
					ShellExecuteW(page, L"open", LogDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
					break;
				case IDC_SAVE:
				case IDC_SAVEAS:
				case IDC_OPEN:
				case IDC_TOOLS:
					SendMessageW(g.main, WM_COMMAND, wp, lp);
					break;
			}
			break;
	}
	return FALSE;
}

INT_PTR CALLBACK MainProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
		case WM_INITDIALOG:
		{
			g.main = dlg;
			HICON big = nullptr, smallIcon = nullptr;
			LoadIconMetric(g.inst, MAKEINTRESOURCEW(IDI_APP), LIM_LARGE, &big);
			LoadIconMetric(g.inst, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &smallIcon);
			SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)big);
			SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)smallIcon);

			HMENU sys = GetSystemMenu(dlg, FALSE);
			AppendMenuW(sys, MF_SEPARATOR, 0, nullptr);
			AppendMenuW(sys, MF_STRING, IDM_NETTOOLS, L"&Network Tools...");
			AppendMenuW(sys, MF_STRING, IDM_ABOUT, L"&About QuantaRDP...");

			CreateBannerResources();

			g.tabs = GetDlgItem(dlg, IDC_TABS);
			const wchar_t* names[kPages] = { L"General", L"Display", L"Local Resources", L"Experience",
				                             L"Sign-in",     L"Advanced" };
			const int ids[kPages] = { IDD_GENERAL, IDD_DISPLAY, IDD_RESOURCES, IDD_EXPERIENCE, IDD_SIGNIN, IDD_ADVANCED };
			for (int i = 0; i < kPages; i++)
			{
				TCITEMW ti{ TCIF_TEXT };
				ti.pszText = const_cast<wchar_t*>(names[i]);
				TabCtrl_InsertItem(g.tabs, i, &ti);
				g.pages[i] = CreateDialogParamW(g.inst, MAKEINTRESOURCEW(ids[i]), dlg, PageProc, 0);
			}
			// Tab order: pages directly after the tab control.
			HWND after = g.tabs;
			for (HWND p : g.pages)
			{
				SetWindowPos(p, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
				after = p;
			}

			HWND disp = g.pages[PageDisplay];
			ComboAdd(disp, IDC_COLORS, L"High Color (15 bit)");
			ComboAdd(disp, IDC_COLORS, L"High Color (16 bit)");
			ComboAdd(disp, IDC_COLORS, L"True Color (24 bit)");
			ComboAdd(disp, IDC_COLORS, L"Highest Quality (32 bit)");
			HWND res = g.pages[PageResources];
			ComboAdd(res, IDC_AUDIO, L"Play on this computer");
			ComboAdd(res, IDC_AUDIO, L"Play on remote computer");
			ComboAdd(res, IDC_AUDIO, L"Do not play");
			ComboAdd(res, IDC_KEYBOARD, L"On this computer");
			ComboAdd(res, IDC_KEYBOARD, L"On the remote computer");
			ComboAdd(res, IDC_KEYBOARD, L"Only when using the full screen");
			HWND exp = g.pages[PageExperience];
			ComboAdd(exp, IDC_SPEED, L"Modem (56 Kbps)");
			ComboAdd(exp, IDC_SPEED, L"Low-speed broadband (256 Kbps - 2 Mbps)");
			ComboAdd(exp, IDC_SPEED, L"Satellite (2 Mbps - 16 Mbps with high latency)");
			ComboAdd(exp, IDC_SPEED, L"High-speed broadband (2 Mbps - 10 Mbps)");
			ComboAdd(exp, IDC_SPEED, L"WAN (10 Mbps or higher with high latency)");
			ComboAdd(exp, IDC_SPEED, L"LAN (10 Mbps or higher)");
			ComboAdd(exp, IDC_SPEED, L"Detect connection quality automatically");
			HWND adv = g.pages[PageAdvanced];
			ComboAdd(adv, IDC_AUTH, L"Connect and don't warn me");
			ComboAdd(adv, IDC_AUTH, L"Warn me");
			ComboAdd(adv, IDC_AUTH, L"Do not connect");
			ComboAdd(adv, IDC_PQC, L"Preferred (recommended)");
			ComboAdd(adv, IDC_PQC, L"Required");
			ComboAdd(adv, IDC_PQC, L"Off (classical only)");

			LoadGroupIcons();
			ProfileToUi(g.profile);
			if (!g.editPath.empty())
			{
				const std::wstring name =
				    g.profile.displayName.empty() ? g.profile.host : g.profile.displayName;
				SetWindowTextW(dlg, (name + L" - Edit - Remote Desktop Connection").c_str());
				SetDlgItemTextW(dlg, IDOK, L"Sa&ve");
			}

			g.expanded = LoadShowOptions();
			TabCtrl_SetCurSel(g.tabs, 0);
			ApplyLayout();
			SetFocus(g.expanded ? GetDlgItem(g.pages[PageGeneral], IDC_HOST) : GetDlgItem(dlg, IDC_C_HOST));
			return FALSE;
		}

		case WM_DPICHANGED:
			// Let the dialog manager rescale first, then redo DPI-dependent pieces.
			PostMessageW(dlg, WM_APP_RELAYOUT, 0, 0);
			break;

		case WM_APP_RELAYOUT:
			CreateBannerResources();
			LoadGroupIcons();
			ApplyLayout();
			return TRUE;

		case WM_DRAWITEM:
		{
			const auto* di = (const DRAWITEMSTRUCT*)lp;
			if (di->CtlID == IDC_BANNER)
			{
				DrawBanner(di);
				SetWindowLongPtrW(dlg, DWLP_MSGRESULT, TRUE);
				return TRUE;
			}
			if (di->CtlID == IDC_OPTIONS)
			{
				DrawOptionsButton(di);
				SetWindowLongPtrW(dlg, DWLP_MSGRESULT, TRUE);
				return TRUE;
			}
			break;
		}

		case WM_SYSCOMMAND:
			switch (wp & 0xFFF0)
			{
				case IDM_ABOUT:
					ShowAbout(dlg);
					return TRUE;
				case IDM_NETTOOLS:
					OpenTools();
					return TRUE;
			}
			break;

		case WM_NOTIFY:
		{
			const auto* hdr = (const NMHDR*)lp;
			if (hdr->idFrom == IDC_TABS && hdr->code == TCN_SELCHANGE)
				ShowPage(TabCtrl_GetCurSel(g.tabs));
			break;
		}

		case WM_APP_SETHOST:
		{
			const size_t i = (size_t)wp;
			if (i < g.hostItems.size())
				SetWindowTextW((HWND)lp, g.hostItems[i].c_str());
			return TRUE;
		}

		case WM_COMMAND:
			switch (LOWORD(wp))
			{
				case IDC_C_HOST:
					if (HIWORD(wp) == CBN_SELCHANGE)
						PostMessageW(dlg, WM_APP_SETHOST, (WPARAM)ComboSel(dlg, IDC_C_HOST),
						             (LPARAM)GetDlgItem(dlg, IDC_C_HOST));
					return TRUE;
				case IDC_OPTIONS:
					SetExpanded(!g.expanded);
					return TRUE;
				case IDOK:
				{
					Profile p = UiToProfile();
					if (p.host.empty())
					{
						if (g.expanded)
						{
							TabCtrl_SetCurSel(g.tabs, PageGeneral);
							ShowPage(PageGeneral);
						}
						ErrorBox(dlg, L"Enter the name or address of the remote computer.");
						SetFocus(g.expanded ? GetDlgItem(g.pages[PageGeneral], IDC_HOST)
						                    : GetDlgItem(dlg, IDC_C_HOST));
						return TRUE;
					}
					std::wstring err;
					if (!g.editPath.empty())
					{
						// Editing a saved PC: keep its home-window metadata, save, and close.
						if (!SaveRdpFile(g.editPath, p, err))
						{
							ErrorBox(dlg, err);
							return TRUE;
						}
						g.profile = p;
						g.result = ClassicResult::Saved;
						EndDialog(dlg, IDOK);
						return TRUE;
					}
					SaveRdpFile(DefaultRdpPath(), p, err); // remember last settings, like mstsc
					SaveMru(p.host);
					g.profile = p;
					g.result = ClassicResult::Connect;
					EndDialog(dlg, IDOK);
					return TRUE;
				}
				case IDCANCEL:
					EndDialog(dlg, IDCANCEL); // g.result stays Saved if Save was pressed
					return TRUE;
				case IDHELP:
					ShellExecuteW(dlg, L"open", kHelpUrl, nullptr, nullptr, SW_SHOWNORMAL);
					return TRUE;
				case IDC_OPEN:
				{
					std::wstring path, err;
					if (PickRdpFile(dlg, false, path))
					{
						Profile p = g.policy.defaults;
						if (!LoadRdpFile(path, p, err))
							ErrorBox(dlg, err);
						else
						{
							g.policy.enforce(p);
							g.profile = p;
							ProfileToUi(p);
						}
					}
					return TRUE;
				}
				case IDC_SAVE:
				{
					// Save to the file being edited, else to Default.rdp as mstsc does.
					std::wstring err;
					const std::wstring path = g.editPath.empty() ? DefaultRdpPath() : g.editPath;
					if (!SaveRdpFile(path, UiToProfile(), err))
						ErrorBox(dlg, err);
					else if (!g.editPath.empty())
						g.result = ClassicResult::Saved;
					return TRUE;
				}
				case IDC_SAVEAS:
				{
					std::wstring path, err;
					if (PickRdpFile(dlg, true, path))
					{
						if (!SaveRdpFile(path, UiToProfile(), err))
							ErrorBox(dlg, err);
					}
					return TRUE;
				}
				case IDC_TOOLS:
					OpenTools();
					return TRUE;
			}
			break;

		case WM_DESTROY:
			for (HFONT* f : { &g.bannerSmall, &g.bannerLarge, &g.optionsFont, &g.optionsGlyph })
				if (*f)
				{
					DeleteObject(*f);
					*f = nullptr;
				}
			if (g.bannerIcon)
				DestroyIcon(g.bannerIcon);
			g.bannerIcon = nullptr;
			for (HICON i : g.groupIcons)
				DestroyIcon(i);
			g.groupIcons.clear();
			break;
	}
	return FALSE;
}
} // namespace

ClassicResult RunClassicDialog(HWND owner, const Profile& initial, const std::wstring& editPath, Profile& result)
{
	g.profile = initial;
	g.editPath = editPath;
	g.result = ClassicResult::Cancel;
	g.expanded = false;
	DialogBoxParamW(g.inst, MAKEINTRESOURCEW(IDD_MAIN), owner, MainProc, 0);
	g.main = nullptr;
	result = g.profile;
	return g.result;
}

const Policy& AppPolicy()
{
	return g.policy;
}

Profile DefaultProfile()
{
	Profile p = g.policy.defaults;
	std::wstring err;
	if (PathFileExistsW(DefaultRdpPath().c_str()) && LoadRdpFile(DefaultRdpPath(), p, err))
		g.policy.enforce(p);
	else
		p = g.policy.defaults;
	return p;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
	g.inst = inst;
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_TAB_CLASSES | ICC_STANDARD_CLASSES | ICC_BAR_CLASSES };
	InitCommonControlsEx(&icc);
	InitGraphics();

	g.policy = LoadPolicy();

	// Command line: [/edit | /classic | /tools [host] [/check] | /bwserver] [file.rdp]
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	std::wstring rdpFile;
	bool edit = false, classic = false, tools = false, bwServer = false, check = false;
	for (int i = 1; argv && i < argc; i++)
	{
		if (_wcsicmp(argv[i], L"/edit") == 0)
			edit = true;
		else if (_wcsicmp(argv[i], L"/classic") == 0)
			classic = true;
		else if (_wcsicmp(argv[i], L"/tools") == 0)
			tools = true;
		else if (_wcsicmp(argv[i], L"/check") == 0)
			check = true;
		else if (_wcsicmp(argv[i], L"/bwserver") == 0)
			tools = bwServer = true;
		else
			rdpFile = argv[i];
	}
	if (argv)
		LocalFree(argv);

	int rc = 0;
	if (tools)
	{
		ToolsSettings ts;
		ts.host = rdpFile; // the optional argument is a host here
		ts.speedDownUrl = g.policy.speedDownUrl;
		ts.speedUpUrl = g.policy.speedUpUrl;
		ts.speedStreams = g.policy.speedStreams;
		ts.bandwidthPort = g.policy.bandwidthPort;
		ts.startBandwidthServer = bwServer;
		ts.runRdpCheck = check && !rdpFile.empty();
		rc = RunToolsWindow(inst, ts);
	}
	else if (!rdpFile.empty())
	{
		std::wstring err;
		Profile p = g.policy.defaults;
		if (!LoadRdpFile(rdpFile, p, err))
		{
			ErrorBox(nullptr, err);
			rc = 1;
		}
		else
		{
			g.policy.enforce(p);
			Profile out;
			if (edit || p.host.empty())
			{
				// Edit the file in place; Connect from there starts a session.
				const ClassicResult r = RunClassicDialog(nullptr, p, edit ? rdpFile : std::wstring(), out);
				if (r == ClassicResult::Connect)
					p = out;
				else
					p.host.clear();
			}
			LaunchedSession s;
			if (!p.host.empty() && LaunchSession(nullptr, p, g.policy.forcedArgs, s))
				WaitAndExplain(s, p, g.policy.forcedArgs);
		}
	}
	else if (classic)
	{
		Profile out;
		if (RunClassicDialog(nullptr, DefaultProfile(), std::wstring(), out) == ClassicResult::Connect)
		{
			LaunchedSession s;
			if (LaunchSession(nullptr, out, g.policy.forcedArgs, s))
				WaitAndExplain(s, out, g.policy.forcedArgs);
		}
	}
	else
		rc = RunHome(inst);

	ShutdownGraphics();
	CoUninitialize();
	return rc;
}
