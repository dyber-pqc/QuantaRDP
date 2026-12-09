// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#include "home.hpp"

#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <map>
#include <string>
#include <vector>

#include "classic.hpp"
#include "connectwnd.hpp"
#include "pcdialog.hpp"
#include "resource.h"
#include "session.hpp"
#include "store.hpp"
#include "theme.hpp"
#include "toolspage.hpp"

namespace
{
constexpr UINT WM_APP_SESSION_END = WM_APP + 20; // wParam: session id, lParam: exit code
constexpr UINT WM_APP_SETTINGCHANGE = WM_APP + 21;
const wchar_t* const kClass = L"QuantaRDP.Home";
const wchar_t* const kHelpUrl = L"https://github.com/dyber-pqc/QuantaRDP#readme";

// Layout constants in DIPs.
constexpr int kNavW = 240;
constexpr int kPad = 36;
constexpr int kCardW = 264;
constexpr int kThumbH = 148;
constexpr int kCardH = kThumbH + 84;
constexpr int kGap = 16;
constexpr int kRowH = 70;

enum class Page
{
	Devices,
	Tools,
	Settings
};

enum class HitKind
{
	None,
	Nav,
	Button,
	Card,
	CardMore
};

enum Ids
{
	NavDevices = 1,
	NavQuick,
	NavTools,
	NavSettings,
	BtnAdd = 10,
	BtnAddEmpty,
	BtnQuickEmpty,
	BtnCredMgr,
	BtnLogs,
	BtnHelp,
	BtnTools,
	IdSearch = 100,
	IdTheme,
	IdPqc
};

enum MenuIds
{
	MenuConnect = 200,
	MenuEdit,
	MenuAllSettings,
	MenuDuplicate,
	MenuCheck,
	MenuForget,
	MenuShowFile,
	MenuRemove
};

struct Hit
{
	HitKind kind = HitKind::None;
	int id = 0;
	RECT rc{};
};

struct Running
{
	HANDLE process = nullptr;
	std::wstring logPath;
	std::wstring pcPath; // empty for Quick Connect
	Profile profile;
	ConnectHandle connecting; // the "Connecting to" window; knows whether the user cancelled
};

struct SettingRow
{
	wchar_t glyph;
	std::wstring title;
	std::wstring desc;
	int buttonId = 0; // custom button on the right
	std::wstring buttonText;
	HWND combo = nullptr; // or a combo on the right
	RECT rc{};
};

struct Home
{
	HINSTANCE inst = nullptr;
	HWND hwnd = nullptr;
	HWND search = nullptr;
	HWND themeCombo = nullptr;
	HWND pqcCombo = nullptr;
	HWND tools = nullptr; // Network tools page (child window)
	UINT dpi = 96;
	HFONT title = nullptr, subtitle = nullptr, body = nullptr, strong = nullptr, caption = nullptr;
	HFONT icon = nullptr, iconSmall = nullptr, iconLarge = nullptr, iconHuge = nullptr;
	HBRUSH controlBrush = nullptr;
	std::vector<BYTE> logo;

	Page page = Page::Devices;
	std::vector<SavedPc> pcs;
	std::vector<int> visible; // indexes into pcs after the search filter
	std::vector<Hit> hits;
	std::vector<SettingRow> rows;
	RECT searchBox{};
	int scroll = 0;
	int contentH = 0;
	int hot = -1;     // index into hits
	int pressed = -1; // index into hits
	int focusCard = -1;
	bool tracking = false;

	std::map<int, Running> running;
	int nextSession = 1;
};
Home h;

int S(int v)
{
	return Scale(v, h.dpi);
}

// ---------------------------------------------------------------------------
// Resources

void LoadLogo()
{
	HRSRC r = FindResourceW(h.inst, MAKEINTRESOURCEW(IDR_LOGO_PNG), RT_RCDATA);
	HGLOBAL g = r ? LoadResource(h.inst, r) : nullptr;
	const void* p = g ? LockResource(g) : nullptr;
	if (p)
		h.logo.assign((const BYTE*)p, (const BYTE*)p + SizeofResource(h.inst, r));
}

void DeleteFonts()
{
	for (HFONT* f : { &h.title, &h.subtitle, &h.body, &h.strong, &h.caption, &h.icon, &h.iconSmall, &h.iconLarge,
	                  &h.iconHuge })
		if (*f)
		{
			DeleteObject(*f);
			*f = nullptr;
		}
}

void CreateFonts()
{
	DeleteFonts();
	h.title = MakeFont(20, FW_SEMIBOLD, h.dpi, true);
	h.subtitle = MakeFont(14, FW_SEMIBOLD, h.dpi, true);
	h.body = MakeFont(10, FW_NORMAL, h.dpi);
	h.strong = MakeFont(10, FW_SEMIBOLD, h.dpi);
	h.caption = MakeFont(9, FW_NORMAL, h.dpi);
	h.icon = MakeIconFont(11, h.dpi);
	h.iconSmall = MakeIconFont(9, h.dpi);
	h.iconLarge = MakeIconFont(28, h.dpi);
	h.iconHuge = MakeIconFont(44, h.dpi);
	for (HWND c : { h.search, h.themeCombo, h.pqcCombo })
		if (c)
			SendMessageW(c, WM_SETFONT, (WPARAM)h.body, TRUE);
}

void ApplyTheme()
{
	RefreshPalette();
	ApplyWindowTheme(h.hwnd);
	for (HWND c : { h.search, h.themeCombo, h.pqcCombo })
		if (c)
			ApplyControlTheme(c);
	if (h.controlBrush)
		DeleteObject(h.controlBrush);
	h.controlBrush = CreateSolidBrush(Pal().control);
	InvalidateRect(h.hwnd, nullptr, TRUE);
	for (HWND c : { h.search, h.themeCombo, h.pqcCombo })
		if (c)
			InvalidateRect(c, nullptr, TRUE);
	ToolsPageThemeChanged(h.tools);
}

// ---------------------------------------------------------------------------
// Data

std::wstring Lower(std::wstring s)
{
	CharLowerBuffW(s.data(), (DWORD)s.size());
	return s;
}

std::wstring SearchText()
{
	if (!h.search)
		return {};
	const int n = GetWindowTextLengthW(h.search);
	std::wstring s((size_t)n + 1, L'\0');
	GetWindowTextW(h.search, s.data(), n + 1);
	s.resize((size_t)n);
	return s;
}

void Filter()
{
	const std::wstring q = Lower(SearchText());
	h.visible.clear();
	for (int i = 0; i < (int)h.pcs.size(); i++)
	{
		const auto& pc = h.pcs[(size_t)i];
		if (q.empty() || Lower(pc.Name()).find(q) != std::wstring::npos ||
		    Lower(pc.profile.host).find(q) != std::wstring::npos)
			h.visible.push_back(i);
	}
	if (h.focusCard >= (int)h.visible.size())
		h.focusCard = (int)h.visible.size() - 1;
}

void Reload()
{
	h.pcs = LoadSavedPcs();
	Filter();
}

bool IsRunning(const std::wstring& pcPath)
{
	for (const auto& [id, r] : h.running)
		if (!pcPath.empty() && _wcsicmp(r.pcPath.c_str(), pcPath.c_str()) == 0)
			return true;
	return false;
}

// ---------------------------------------------------------------------------
// Layout

void Relayout();

RECT ContentRect()
{
	RECT rc;
	GetClientRect(h.hwnd, &rc);
	rc.left += S(kNavW);
	return rc;
}

void AddHit(HitKind kind, int id, const RECT& rc)
{
	h.hits.push_back({ kind, id, rc });
}

int CardColumns()
{
	const RECT c = ContentRect();
	const int avail = (c.right - c.left) - 2 * S(kPad);
	return std::max<int>(1, (avail + S(kGap)) / (S(kCardW) + S(kGap)));
}

void BuildSettingRows()
{
	h.rows.clear();
	const Policy& pol = AppPolicy();
	h.rows.push_back({ Glyph::Color, L"App theme", L"Choose light or dark, or follow the Windows setting.", 0, L"",
	                   h.themeCombo });
	h.rows.push_back({ Glyph::Shield, L"PQC Mode for new PCs",
	                   pol.lockPqc ? L"Set by your administrator (quantardp.ini)."
	                               : L"Preferred uses hybrid ML-KEM key exchange when the PC supports it.",
	                   0, L"", h.pqcCombo });
	h.rows.push_back({ Glyph::Keyboard, L"Full-screen sessions",
	                   L"Use the bar at the top of the screen, or Right Shift+Enter to leave full screen, Right "
	                   L"Shift+M to minimize and Right Shift+D to disconnect." });
	h.rows.push_back({ Glyph::Key, L"Saved credentials",
	                   pol.allowSavedCredentials
	                       ? L"Passwords you chose to remember are kept in Windows Credential Manager."
	                       : L"Your administrator turned off saved passwords.",
	                   BtnCredMgr, L"Open Credential Manager" });
	h.rows.push_back({ Glyph::Folder, L"Session logs",
	                   L"Each session records the negotiated TLS protocol, cipher and key exchange group.", BtnLogs,
	                   L"Open folder" });
	h.rows.push_back({ Glyph::Lock, L"Managed settings",
	                   pol.sourcePath.empty() ? L"No administrator settings are applied."
	                                          : L"Defaults and locks come from " + pol.sourcePath + L"." });
	h.rows.push_back({ Glyph::Info, L"QuantaRDP " DYBER_VERSION,
	                   L"Post-quantum Remote Desktop by Dyber, Inc. Based on FreeRDP (Apache License 2.0).", BtnHelp,
	                   L"Help" });
}

void Relayout()
{
	h.hits.clear();
	RECT client;
	GetClientRect(h.hwnd, &client);
	const RECT c = ContentRect();

	// Navigation pane
	int y = S(64);
	const struct
	{
		int id;
	} nav[] = { { NavDevices }, { NavQuick }, { NavTools } };
	for (const auto& n : nav)
	{
		AddHit(HitKind::Nav, n.id, { S(8), y, S(kNavW - 8), y + S(38) });
		y += S(42);
	}
	AddHit(HitKind::Nav, NavSettings, { S(8), client.bottom - S(50), S(kNavW - 8), client.bottom - S(12) });

	const int left = c.left + S(kPad);
	const int right = c.right - S(kPad);
	const int top = S(28) - h.scroll;

	if (h.tools)
	{
		if (h.page == Page::Tools)
		{
			SetWindowPos(h.tools, nullptr, c.left, c.top, c.right - c.left, c.bottom - c.top,
			             SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
		}
		else
			ShowWindow(h.tools, SW_HIDE);
	}

	if (h.page == Page::Tools)
	{
		ShowWindow(h.search, SW_HIDE);
		ShowWindow(h.themeCombo, SW_HIDE);
		ShowWindow(h.pqcCombo, SW_HIDE);
		h.contentH = c.bottom - c.top; // the page lays itself out and does not scroll
	}
	else if (h.page == Page::Devices)
	{
		ShowWindow(h.themeCombo, SW_HIDE);
		ShowWindow(h.pqcCombo, SW_HIDE);

		// Header row: title, search, Add PC
		const int rowY = top;
		const int addW = S(116);
		RECT add = { right - addW, rowY + S(2), right, rowY + S(36) };
		AddHit(HitKind::Button, BtnAdd, add);
		const int searchW = std::min<int>(S(300), std::max<int>(S(140), (right - left) - S(320)));
		h.searchBox = { add.left - S(12) - searchW, rowY + S(2), add.left - S(12), rowY + S(36) };
		const int editH = S(20);
		SetWindowPos(h.search, nullptr, h.searchBox.left + S(36), (h.searchBox.top + h.searchBox.bottom - editH) / 2,
		             (h.searchBox.right - h.searchBox.left) - S(46), editH, SWP_NOZORDER | SWP_NOACTIVATE);
		ShowWindow(h.search, (h.searchBox.bottom > 0) ? SW_SHOW : SW_HIDE);

		// Cards
		int cy = rowY + S(64);
		if (h.visible.empty())
		{
			const int cx = (c.left + c.right) / 2;
			const int by = std::max<int>(cy + S(230), (c.top + c.bottom) / 2 + S(70));
			if (h.pcs.empty())
			{
				AddHit(HitKind::Button, BtnAddEmpty, { cx - S(128), by, cx - S(6), by + S(36) });
				AddHit(HitKind::Button, BtnQuickEmpty, { cx + S(6), by, cx + S(140), by + S(36) });
			}
			h.contentH = by + S(60) + h.scroll;
		}
		else
		{
			const int cols = CardColumns();
			for (int i = 0; i < (int)h.visible.size(); i++)
			{
				const int col = i % cols, row = i / cols;
				const int x = left + col * (S(kCardW) + S(kGap));
				const int yy = cy + row * (S(kCardH) + S(kGap));
				const RECT card = { x, yy, x + S(kCardW), yy + S(kCardH) };
				AddHit(HitKind::CardMore, i,
				       { card.right - S(40), card.top + S(kThumbH) + S(10), card.right - S(8), card.top + S(kThumbH) + S(42) });
				AddHit(HitKind::Card, i, card);
			}
			const int rows = ((int)h.visible.size() + cols - 1) / cols;
			h.contentH = cy + rows * (S(kCardH) + S(kGap)) + S(24) + h.scroll;
		}
	}
	else
	{
		ShowWindow(h.search, SW_HIDE);
		BuildSettingRows();
		int ry = top + S(64);
		const int w = std::min<int>(right - left, S(900));
		for (auto& r : h.rows)
		{
			r.rc = { left, ry, left + w, ry + S(kRowH) };
			if (r.combo)
			{
				const int cw = S(220);
				SetWindowPos(r.combo, nullptr, r.rc.right - S(16) - cw, (r.rc.top + r.rc.bottom) / 2 - S(16), cw,
				             S(300), SWP_NOZORDER | SWP_NOACTIVATE);
				ShowWindow(r.combo, SW_SHOW);
			}
			if (r.buttonId)
			{
				HDC dc = GetDC(h.hwnd);
				const int tw = TextSize(dc, h.body, r.buttonText).cx;
				ReleaseDC(h.hwnd, dc);
				const int bw = tw + S(32);
				AddHit(HitKind::Button, r.buttonId,
				       { r.rc.right - S(16) - bw, (r.rc.top + r.rc.bottom) / 2 - S(16), r.rc.right - S(16),
				         (r.rc.top + r.rc.bottom) / 2 + S(16) });
			}
			ry += S(kRowH) + S(4);
		}
		h.contentH = ry + S(24) + h.scroll;
	}
}

void ClampScroll()
{
	RECT c;
	GetClientRect(h.hwnd, &c);
	const int maxScroll = std::max<int>(0, h.contentH - (c.bottom - c.top));
	h.scroll = std::clamp<int>(h.scroll, 0, maxScroll);
}

void Refresh()
{
	Relayout();
	ClampScroll();
	Relayout();
	InvalidateRect(h.hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Painting

void DrawButton(HDC dc, const RECT& rc, const std::wstring& text, wchar_t glyph, bool accent, bool hot, bool down)
{
	const Palette& p = Pal();
	if (accent)
	{
		COLORREF fill = hot ? p.accentHover : p.accent;
		if (down)
			fill = Blend(fill, p.window, 40);
		FillRound(dc, rc, S(4), fill);
	}
	else
		FillRoundStroke(dc, rc, S(4), down ? p.subtle : hot ? p.controlHover : p.control, p.border);

	const COLORREF fg = accent ? p.accentText : p.text;
	const SIZE ts = TextSize(dc, h.body, text);
	int gw = 0;
	if (glyph)
		gw = S(16) + S(8);
	int x = (rc.left + rc.right - (ts.cx + gw)) / 2;
	if (glyph)
	{
		const wchar_t g[2] = { glyph, 0 };
		RECT gr = { x, rc.top, x + S(16), rc.bottom };
		Text(dc, h.icon, fg, gr, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		x += gw;
	}
	RECT tr = { x, rc.top, rc.right, rc.bottom };
	Text(dc, h.body, fg, tr, text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

bool IsHot(HitKind kind, int id)
{
	return h.hot >= 0 && h.hot < (int)h.hits.size() && h.hits[(size_t)h.hot].kind == kind &&
	       h.hits[(size_t)h.hot].id == id;
}

bool IsPressed(HitKind kind, int id)
{
	return h.pressed >= 0 && h.pressed < (int)h.hits.size() && h.hits[(size_t)h.pressed].kind == kind &&
	       h.hits[(size_t)h.pressed].id == id;
}

const Hit* FindHit(HitKind kind, int id)
{
	for (const auto& x : h.hits)
		if (x.kind == kind && x.id == id)
			return &x;
	return nullptr;
}

void PaintNav(HDC dc, const RECT& client)
{
	const Palette& p = Pal();
	RECT nav = { 0, 0, S(kNavW), client.bottom };
	HBRUSH br = CreateSolidBrush(p.nav);
	FillRect(dc, &nav, br);
	DeleteObject(br);

	// App header: logo and name
	const int logo = S(28);
	if (!h.logo.empty())
		DrawPng(dc, { S(18), S(18), S(18) + logo, S(18) + logo }, h.logo.data(), h.logo.size());
	RECT name = { S(18) + logo + S(12), S(14), S(kNavW), S(14) + S(20) };
	Text(dc, h.strong, p.text, name, L"QuantaRDP", DT_LEFT | DT_SINGLELINE | DT_VCENTER);
	RECT sub = { name.left, name.bottom, S(kNavW), name.bottom + S(16) };
	Text(dc, h.caption, p.text2, sub, L"Dyber, Inc.", DT_LEFT | DT_SINGLELINE | DT_VCENTER);

	const struct
	{
		int id;
		wchar_t glyph;
		const wchar_t* text;
	} items[] = { { NavDevices, Glyph::Devices, L"Devices" },
		          { NavQuick, Glyph::Remote, L"Quick connect" },
		          { NavTools, Glyph::Network, L"Network tools" },
		          { NavSettings, Glyph::Settings, L"Settings" } };
	for (const auto& it : items)
	{
		const Hit* hit = FindHit(HitKind::Nav, it.id);
		if (!hit)
			continue;
		const bool selected = (it.id == NavDevices && h.page == Page::Devices) ||
		                      (it.id == NavTools && h.page == Page::Tools) ||
		                      (it.id == NavSettings && h.page == Page::Settings);
		const bool hot = IsHot(HitKind::Nav, it.id);
		if (selected || hot)
			FillRound(dc, hit->rc, S(4), selected ? p.subtle : Blend(p.nav, p.subtle, 160));
		if (selected)
		{
			const int my = (hit->rc.top + hit->rc.bottom) / 2;
			FillRound(dc, { hit->rc.left, my - S(8), hit->rc.left + S(3), my + S(8) }, S(2), p.accent);
		}
		const wchar_t g[2] = { it.glyph, 0 };
		RECT gr = { hit->rc.left + S(14), hit->rc.top, hit->rc.left + S(34), hit->rc.bottom };
		Text(dc, h.icon, p.text, gr, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		RECT tr = { hit->rc.left + S(46), hit->rc.top, hit->rc.right, hit->rc.bottom };
		Text(dc, h.body, p.text, tr, it.text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	}
}

// "2026-12-08 10:20" (NowStamp) -> "Today 10:20", "Yesterday", or the localized short date.
std::wstring FriendlyWhen(const std::wstring& stamp)
{
	SYSTEMTIME st{};
	if (swscanf_s(stamp.c_str(), L"%hu-%hu-%hu %hu:%hu", &st.wYear, &st.wMonth, &st.wDay, &st.wHour, &st.wMinute) <
	    3)
		return std::wstring();
	SYSTEMTIME now{};
	GetLocalTime(&now);
	auto dayNumber = [](const SYSTEMTIME& t) {
		SYSTEMTIME d = t;
		d.wHour = d.wMinute = d.wSecond = d.wMilliseconds = 0;
		FILETIME ft{};
		SystemTimeToFileTime(&d, &ft);
		return (((ULONGLONG)ft.dwHighDateTime << 32) | ft.dwLowDateTime) / (24ULL * 3600 * 10000000);
	};
	const ULONGLONG then = dayNumber(st), today = dayNumber(now);
	wchar_t buf[64] = {};
	if (then == today)
	{
		GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, buf, ARRAYSIZE(buf));
		return std::wstring(L"Today ") + buf;
	}
	if (then + 1 == today)
		return L"Yesterday";
	GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, buf, ARRAYSIZE(buf), nullptr);
	return buf;
}

COLORREF StatusColor(const SessionOutcome& o)
{
	switch (o.state)
	{
		case SessionOutcome::State::PostQuantum:
			return Pal().good;
		case SessionOutcome::State::Classical:
			return Pal().warn;
		case SessionOutcome::State::Failed:
			return Pal().bad;
		default:
			return Pal().text2;
	}
}

wchar_t StatusGlyph(const SessionOutcome& o)
{
	switch (o.state)
	{
		case SessionOutcome::State::PostQuantum:
			return Glyph::Shield;
		case SessionOutcome::State::Classical:
			return Glyph::Warning;
		case SessionOutcome::State::Failed:
			return Glyph::Error;
		default:
			return Glyph::Clock;
	}
}

void PaintCard(HDC dc, const Hit& hit, const SavedPc& pc, bool focused)
{
	const Palette& p = Pal();
	const RECT& rc = hit.rc;
	const bool hot = IsHot(HitKind::Card, hit.id) || IsHot(HitKind::CardMore, hit.id);
	FillRoundStroke(dc, rc, S(8), hot ? p.cardHover : p.card, hot ? Blend(p.border, p.text3, 90) : p.border);

	// Thumbnail: a violet gradient with a monitor, like a desktop preview.
	RECT thumb = { rc.left + 1, rc.top + 1, rc.right - 1, rc.top + S(kThumbH) };
	const COLORREF a = p.dark ? RGB(0x3A, 0x2F, 0x7A) : RGB(0x6A, 0x55, 0xD6);
	const COLORREF b = p.dark ? RGB(0x17, 0x2C, 0x5C) : RGB(0x2F, 0x6B, 0xD4);
	FillTopRound(dc, thumb, S(8), a, b);
	const wchar_t mon[2] = { Glyph::Devices, 0 };
	Text(dc, h.iconHuge, RGB(0xFF, 0xFF, 0xFF), thumb, mon, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

	// Badges on the thumbnail
	auto pill = [&](int x, int y, wchar_t glyph, const std::wstring& text, COLORREF fg, bool alignRight) {
		const SIZE ts = TextSize(dc, h.caption, text);
		const int w = ts.cx + S(32), hgt = S(22);
		RECT r = alignRight ? RECT{ x - w, y, x, y + hgt } : RECT{ x, y, x + w, y + hgt };
		FillRound(dc, r, S(11), RGB(0x10, 0x10, 0x18));
		const wchar_t g[2] = { glyph, 0 };
		RECT gr = { r.left + S(8), r.top, r.left + S(22), r.bottom };
		Text(dc, h.iconSmall, fg, gr, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		RECT tr = { r.left + S(24), r.top, r.right, r.bottom };
		Text(dc, h.caption, RGB(0xFF, 0xFF, 0xFF), tr, text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	};
	if (pc.last.state == SessionOutcome::State::PostQuantum)
		pill(thumb.left + S(10), thumb.top + S(10), Glyph::Shield, L"Post-quantum", RGB(0x6C, 0xCB, 0x5F), false);
	else if (pc.last.state == SessionOutcome::State::Classical)
		pill(thumb.left + S(10), thumb.top + S(10), Glyph::Warning, L"Classical", RGB(0xFC, 0xE1, 0x00), false);
	if (pc.profile.pqc == PqcPolicy::Require)
		pill(thumb.right - S(10), thumb.top + S(10), Glyph::Lock, L"PQC required", RGB(0xBB, 0xAE, 0xFF), true);
	if (IsRunning(pc.path))
		pill(thumb.left + S(10), thumb.bottom - S(32), Glyph::Connect, L"Connected", RGB(0x6C, 0xCB, 0x5F), false);

	// Name, address, status
	const int tx = rc.left + S(14);
	RECT nr = { tx, rc.top + S(kThumbH) + S(10), rc.right - S(44), rc.top + S(kThumbH) + S(30) };
	Text(dc, h.strong, p.text, nr, pc.Name(), DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
	RECT ar = { tx, nr.bottom, rc.right - S(44), nr.bottom + S(18) };
	std::wstring addr = pc.profile.host;
	if (!pc.profile.user.empty())
		addr += L"  \x00B7  " + pc.profile.user;
	Text(dc, h.caption, p.text2, ar, addr, DT_LEFT | DT_SINGLELINE | DT_END_ELLIPSIS | DT_VCENTER);
	RECT sr = { tx, ar.bottom + S(6), rc.right - S(12), ar.bottom + S(24) };
	const wchar_t sg[2] = { StatusGlyph(pc.last), 0 };
	RECT sgr = { sr.left, sr.top, sr.left + S(14), sr.bottom };
	Text(dc, h.iconSmall, StatusColor(pc.last), sgr, sg, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	RECT st = { sr.left + S(20), sr.top, sr.right, sr.bottom };
	// The badge already says Post-quantum / Classical, so the status line shows the key-exchange
	// group that proves it, plus when.
	const bool negotiated = pc.last.state == SessionOutcome::State::PostQuantum ||
	                        pc.last.state == SessionOutcome::State::Classical;
	std::wstring status = negotiated && !pc.last.group.empty() ? pc.last.group : DescribeOutcome(pc.last);
	if (pc.last.state == SessionOutcome::State::Failed) // details are in the failure dialog and the log
		status = pc.last.tlsFailed && pc.profile.pqc == PqcPolicy::Require ? L"Post-quantum not available"
		                                                                    : L"Last attempt failed";
	if (pc.last.state != SessionOutcome::State::Unknown)
	{
		const std::wstring when = FriendlyWhen(pc.profile.lastConnected);
		if (!when.empty())
			status += L"  \x00B7  " + when;
	}
	Text(dc, h.caption, StatusColor(pc.last), st, status, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

	// "..." button
	if (const Hit* more = FindHit(HitKind::CardMore, hit.id))
	{
		if (IsHot(HitKind::CardMore, hit.id))
			FillRound(dc, more->rc, S(4), p.subtle);
		const wchar_t g[2] = { Glyph::More, 0 };
		Text(dc, h.icon, hot ? p.text : p.text2, more->rc, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	}

	if (focused && GetFocus() == h.hwnd)
	{
		RECT fr = { rc.left - S(3), rc.top - S(3), rc.right + S(3), rc.bottom + S(3) };
		StrokeRound(dc, fr, S(10), p.text, 2.0f);
	}
}

void PaintDevices(HDC dc, const RECT& c)
{
	const Palette& p = Pal();
	const int left = c.left + S(kPad);
	const int top = S(28) - h.scroll;
	RECT tr = { left, top, c.right, top + S(40) };
	Text(dc, h.title, p.text, tr, L"Devices", DT_LEFT | DT_VCENTER | DT_SINGLELINE);

	// Search box
	FillRoundStroke(dc, h.searchBox, S(4), p.control, p.border);
	RECT under = { h.searchBox.left + S(1), h.searchBox.bottom - S(2), h.searchBox.right - S(1), h.searchBox.bottom - S(1) };
	if (GetFocus() == h.search)
	{
		HBRUSH br = CreateSolidBrush(p.accent);
		under.top -= S(1);
		FillRect(dc, &under, br);
		DeleteObject(br);
	}
	const wchar_t sg[2] = { Glyph::Search, 0 };
	RECT sgr = { h.searchBox.left + S(10), h.searchBox.top, h.searchBox.left + S(30), h.searchBox.bottom };
	Text(dc, h.icon, p.text2, sgr, sg, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

	if (const Hit* add = FindHit(HitKind::Button, BtnAdd))
		DrawButton(dc, add->rc, L"Add PC", Glyph::Add, true, IsHot(HitKind::Button, BtnAdd),
		           IsPressed(HitKind::Button, BtnAdd));

	if (h.visible.empty())
	{
		const int cx = (c.left + c.right) / 2;
		const Hit* addEmpty = FindHit(HitKind::Button, BtnAddEmpty);
		const int by = addEmpty ? addEmpty->rc.top : std::max<int>(top + S(64) + S(230), (c.top + c.bottom) / 2 + S(70));
		RECT gr = { cx - S(60), by - S(200), cx + S(60), by - S(110) };
		const wchar_t g[2] = { h.pcs.empty() ? Glyph::Devices : Glyph::Search, 0 };
		Text(dc, h.iconHuge, p.accent, gr, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		RECT t1 = { c.left + S(40), by - S(104), c.right - S(40), by - S(76) };
		RECT t2 = { c.left + S(80), by - S(70), c.right - S(80), by - S(20) };
		if (h.pcs.empty())
		{
			Text(dc, h.subtitle, p.text, t1, L"Add a PC to get started", DT_CENTER | DT_VCENTER | DT_SINGLELINE);
			Text(dc, h.body, p.text2, t2,
			     L"Save the computers you connect to. QuantaRDP protects each session with post-quantum "
			     L"key exchange (ML-KEM) whenever the PC supports it.",
			     DT_CENTER | DT_WORDBREAK);
			if (addEmpty)
				DrawButton(dc, addEmpty->rc, L"Add PC", Glyph::Add, true, IsHot(HitKind::Button, BtnAddEmpty),
				           IsPressed(HitKind::Button, BtnAddEmpty));
			if (const Hit* q = FindHit(HitKind::Button, BtnQuickEmpty))
				DrawButton(dc, q->rc, L"Quick connect", Glyph::Remote, false, IsHot(HitKind::Button, BtnQuickEmpty),
				           IsPressed(HitKind::Button, BtnQuickEmpty));
		}
		else
		{
			Text(dc, h.subtitle, p.text, t1, L"No PCs match \"" + SearchText() + L"\"",
			     DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
			Text(dc, h.body, p.text2, t2, L"Search looks at the PC name and its address.", DT_CENTER | DT_WORDBREAK);
		}
		return;
	}

	for (const auto& hit : h.hits)
		if (hit.kind == HitKind::Card && hit.rc.bottom > 0 && hit.rc.top < c.bottom)
			PaintCard(dc, hit, h.pcs[(size_t)h.visible[(size_t)hit.id]], hit.id == h.focusCard);
}

void PaintSettings(HDC dc, const RECT& c)
{
	const Palette& p = Pal();
	const int left = c.left + S(kPad);
	const int top = S(28) - h.scroll;
	RECT tr = { left, top, c.right, top + S(40) };
	Text(dc, h.title, p.text, tr, L"Settings", DT_LEFT | DT_VCENTER | DT_SINGLELINE);

	for (const auto& r : h.rows)
	{
		FillRoundStroke(dc, r.rc, S(6), p.card, p.border);
		const wchar_t g[2] = { r.glyph, 0 };
		RECT gr = { r.rc.left + S(18), r.rc.top, r.rc.left + S(42), r.rc.bottom };
		Text(dc, h.icon, p.text, gr, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		int textRight = r.rc.right - S(16);
		if (r.combo)
			textRight -= S(236);
		if (const Hit* b = r.buttonId ? FindHit(HitKind::Button, r.buttonId) : nullptr)
		{
			textRight = b->rc.left - S(16);
			DrawButton(dc, b->rc, r.buttonText, 0, false, IsHot(HitKind::Button, r.buttonId),
			           IsPressed(HitKind::Button, r.buttonId));
		}
		const int my = (r.rc.top + r.rc.bottom) / 2;
		RECT t1 = { r.rc.left + S(58), my - S(19), textRight, my + S(1) };
		Text(dc, h.body, p.text, t1, r.title, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_END_ELLIPSIS);
		RECT t2 = { r.rc.left + S(58), my + S(1), textRight, my + S(20) };
		Text(dc, h.caption, p.text2, t2, r.desc, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS);
	}
}

void Paint(HDC target)
{
	RECT client;
	GetClientRect(h.hwnd, &client);
	HDC dc = CreateCompatibleDC(target);
	HBITMAP bmp = CreateCompatibleBitmap(target, client.right, client.bottom);
	HGDIOBJ oldBmp = SelectObject(dc, bmp);

	const Palette& p = Pal();
	HBRUSH bg = CreateSolidBrush(p.window);
	FillRect(dc, &client, bg);
	DeleteObject(bg);

	// Content on a slightly raised layer, like the Windows App.
	RECT c = ContentRect();
	RECT layer = { c.left, c.top, c.right + S(8), c.bottom + S(8) };
	FillRoundStroke(dc, layer, S(8), p.dark ? RGB(0x27, 0x27, 0x27) : RGB(0xF9, 0xF9, 0xF9), p.border);

	HRGN clip = CreateRectRgn(c.left + 1, c.top + 1, c.right, c.bottom);
	SelectClipRgn(dc, clip);
	if (h.page == Page::Devices)
		PaintDevices(dc, c);
	else if (h.page == Page::Settings)
		PaintSettings(dc, c);
	// Page::Tools: the tools page child window covers the content area.
	SelectClipRgn(dc, nullptr);
	DeleteObject(clip);

	PaintNav(dc, client);

	BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
	SelectObject(dc, oldBmp);
	DeleteObject(bmp);
	DeleteDC(dc);
}

// ---------------------------------------------------------------------------
// Actions

void WatchSession(LaunchedSession s, const Profile& p, const std::wstring& pcPath, const ConnectHandle& connecting)
{
	const int id = h.nextSession++;
	h.running[id] = { s.process, s.logPath, pcPath, p, connecting };
	struct Arg
	{
		HWND hwnd;
		int id;
		HANDLE process;
	};
	auto* arg = new Arg{ h.hwnd, id, s.process };
	HANDLE t = CreateThread(
	    nullptr, 0,
	    [](LPVOID param) -> DWORD {
		    auto* a = static_cast<Arg*>(param);
		    WaitForSingleObject(a->process, INFINITE);
		    DWORD code = 0;
		    GetExitCodeProcess(a->process, &code);
		    PostMessageW(a->hwnd, WM_APP_SESSION_END, (WPARAM)a->id, (LPARAM)code);
		    delete a;
		    return 0;
	    },
	    arg, 0, nullptr);
	if (t)
		CloseHandle(t);
	else
		delete arg;
}

void StartSession(Profile p, const std::wstring& pcPath)
{
	AppPolicy().enforce(p);
	LaunchedSession s;
	if (!LaunchSession(h.hwnd, p, AppPolicy().forcedArgs, s))
		return;
	const ConnectHandle connecting = ShowConnecting(h.hwnd, p, s);
	if (!pcPath.empty())
	{
		Profile saved = p;
		std::wstring err;
		if (LoadRdpFile(pcPath, saved, err))
		{
			saved.lastLog = s.logPath;
			saved.lastConnected = NowStamp();
			SaveRdpFile(pcPath, saved, err);
		}
	}
	WatchSession(s, p, pcPath, connecting);
	Reload();
	Refresh();
}

void ConnectPc(int visibleIndex)
{
	if (visibleIndex < 0 || visibleIndex >= (int)h.visible.size())
		return;
	const SavedPc& pc = h.pcs[(size_t)h.visible[(size_t)visibleIndex]];
	StartSession(pc.profile, pc.path);
}

void QuickConnect()
{
	Profile out;
	if (RunClassicDialog(h.hwnd, DefaultProfile(), std::wstring(), out) == ClassicResult::Connect)
		StartSession(out, std::wstring());
}

void AddPc()
{
	SavedPc pc;
	pc.profile = AppPolicy().defaults;
	pc.profile.pqc = UserDefaultPqc();
	if (RunPcDialog(h.hwnd, pc, true))
	{
		Reload();
		for (int i = 0; i < (int)h.visible.size(); i++)
			if (_wcsicmp(h.pcs[(size_t)h.visible[(size_t)i]].path.c_str(), pc.path.c_str()) == 0)
				h.focusCard = i;
		Refresh();
	}
}

void SetPage(Page page);

// Network tools are a page of this window; "Check PQC support" fills in the PC and runs the
// RDP / TLS / PQC check there.
void OpenTools(const std::wstring& host, bool check)
{
	SetPage(Page::Tools);
	if (check && !host.empty())
		ToolsPageRunCheck(h.tools, host);
}

void ShowCardMenu(int visibleIndex, POINT screen)
{
	if (visibleIndex < 0 || visibleIndex >= (int)h.visible.size())
		return;
	h.focusCard = visibleIndex;
	SavedPc pc = h.pcs[(size_t)h.visible[(size_t)visibleIndex]];

	HMENU m = CreatePopupMenu();
	AppendMenuW(m, MF_STRING, MenuConnect, L"Connect");
	AppendMenuW(m, MF_STRING, MenuEdit, L"Edit...");
	AppendMenuW(m, MF_STRING, MenuAllSettings, L"All settings...");
	AppendMenuW(m, MF_STRING, MenuDuplicate, L"Duplicate");
	AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(m, MF_STRING, MenuCheck, L"Check PQC support");
	if (HasSavedCredentials(pc.profile.host))
		AppendMenuW(m, MF_STRING, MenuForget, L"Forget saved credentials");
	AppendMenuW(m, MF_STRING, MenuShowFile, L"Show .rdp file");
	AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
	AppendMenuW(m, MF_STRING, MenuRemove, L"Remove");
	SetMenuDefaultItem(m, MenuConnect, FALSE);
	const int cmd = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, screen.x, screen.y, 0, h.hwnd, nullptr);
	DestroyMenu(m);

	std::wstring err;
	switch (cmd)
	{
		case MenuConnect:
			ConnectPc(visibleIndex);
			break;
		case MenuEdit:
			if (RunPcDialog(h.hwnd, pc, false))
				Reload();
			break;
		case MenuAllSettings:
		{
			Profile out;
			if (RunClassicDialog(h.hwnd, pc.profile, pc.path, out) == ClassicResult::Saved)
				Reload();
			break;
		}
		case MenuDuplicate:
		{
			Profile copy = pc.profile;
			copy.displayName = pc.Name() + L" (copy)";
			copy.lastLog.clear();
			copy.lastConnected.clear();
			const std::wstring path = NewPcPath(copy.displayName);
			if (!SaveRdpFile(path, copy, err))
				MessageBoxW(h.hwnd, err.c_str(), L"QuantaRDP", MB_OK | MB_ICONERROR);
			Reload();
			break;
		}
		case MenuCheck:
			OpenTools(pc.profile.host, true);
			break;
		case MenuForget:
			ForgetCredentials(pc.profile.host);
			break;
		case MenuShowFile:
		{
			PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(pc.path.c_str());
			if (pidl)
			{
				SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
				ILFree(pidl);
			}
			break;
		}
		case MenuRemove:
		{
			const std::wstring q = L"Remove " + pc.Name() + L"?";
			TASKDIALOGCONFIG tc{ sizeof(tc) };
			tc.hwndParent = h.hwnd;
			tc.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW;
			tc.pszWindowTitle = L"QuantaRDP";
			tc.pszMainInstruction = q.c_str();
			tc.pszContent = L"The saved connection is moved to the Recycle Bin. Saved credentials for this PC "
			                L"are also forgotten.";
			const TASKDIALOG_BUTTON buttons[] = { { IDOK, L"Remove" } };
			tc.cButtons = 1;
			tc.pButtons = buttons;
			tc.dwCommonButtons = TDCBF_CANCEL_BUTTON;
			tc.nDefaultButton = IDCANCEL;
			int pressed = 0;
			if (SUCCEEDED(TaskDialogIndirect(&tc, &pressed, nullptr, nullptr)) && pressed == IDOK)
			{
				std::wstring from = pc.path + L'\0';
				SHFILEOPSTRUCTW op{};
				op.hwnd = h.hwnd;
				op.wFunc = FO_DELETE;
				op.pFrom = from.c_str();
				op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT;
				SHFileOperationW(&op);
				ForgetCredentials(pc.profile.host);
				Reload();
			}
			break;
		}
		default:
			break;
	}
	Refresh();
}

void SetPage(Page page)
{
	h.page = page;
	h.scroll = 0;
	h.hot = h.pressed = -1;
	Refresh();
	if (page == Page::Devices)
		SetFocus(h.hwnd);
	else if (page == Page::Tools)
		ToolsPageFocus(h.tools);
}

void Activate(const Hit& hit, POINT screen)
{
	switch (hit.kind)
	{
		case HitKind::Nav:
			switch (hit.id)
			{
				case NavDevices:
					SetPage(Page::Devices);
					break;
				case NavQuick:
					QuickConnect();
					break;
				case NavTools:
					OpenTools(std::wstring(), false);
					break;
				case NavSettings:
					SetPage(Page::Settings);
					break;
			}
			break;
		case HitKind::Button:
			switch (hit.id)
			{
				case BtnAdd:
				case BtnAddEmpty:
					AddPc();
					break;
				case BtnQuickEmpty:
					QuickConnect();
					break;
				case BtnCredMgr:
					ShellExecuteW(h.hwnd, L"open", L"control.exe", L"/name Microsoft.CredentialManager", nullptr,
					              SW_SHOWNORMAL);
					break;
				case BtnLogs:
					ShellExecuteW(h.hwnd, L"open", LogDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
					break;
				case BtnHelp:
					ShellExecuteW(h.hwnd, L"open", kHelpUrl, nullptr, nullptr, SW_SHOWNORMAL);
					break;
				case BtnTools:
					OpenTools(std::wstring(), false);
					break;
			}
			break;
		case HitKind::Card:
			h.focusCard = hit.id;
			ConnectPc(hit.id);
			break;
		case HitKind::CardMore:
		{
			POINT pt = { hit.rc.left, hit.rc.bottom };
			ClientToScreen(h.hwnd, &pt);
			ShowCardMenu(hit.id, pt);
			break;
		}
		default:
			break;
	}
	(void)screen;
}

int HitTest(POINT pt)
{
	// CardMore is added before Card, so it wins where they overlap.
	for (int i = 0; i < (int)h.hits.size(); i++)
		if (PtInRect(&h.hits[(size_t)i].rc, pt))
			return i;
	return -1;
}

void SessionEnded(int id, DWORD code)
{
	auto it = h.running.find(id);
	if (it == h.running.end())
		return;
	Running r = it->second;
	h.running.erase(it);
	CloseHandle(r.process);
	Reload();
	Refresh();
	if (ConnectCancelled(r.connecting))
		return; // the user cancelled the connection

	const FailureAction a = ExplainSessionExit(h.hwnd, r.profile, code, ReadSessionLog(r.logPath));
	if (a == FailureAction::RetryPreferred)
	{
		Profile p = r.profile;
		p.pqc = PqcPolicy::Prefer;
		StartSession(p, r.pcPath);
	}
	else if (a == FailureAction::OpenTools)
		OpenTools(r.profile.host, true);
}

void MoveFocus(int delta)
{
	if (h.visible.empty())
		return;
	h.focusCard = std::clamp<int>(h.focusCard < 0 ? 0 : h.focusCard + delta, 0, (int)h.visible.size() - 1);
	// Keep the focused card in view.
	if (const Hit* c = FindHit(HitKind::Card, h.focusCard))
	{
		RECT client;
		GetClientRect(h.hwnd, &client);
		if (c->rc.top < S(80))
			h.scroll -= S(80) - c->rc.top;
		else if (c->rc.bottom > client.bottom - S(16))
			h.scroll += c->rc.bottom - (client.bottom - S(16));
	}
	Refresh();
}

LRESULT CALLBACK SearchProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR)
{
	if (msg == WM_KEYDOWN && (wp == VK_DOWN || wp == VK_RETURN) && !h.visible.empty())
	{
		SetFocus(h.hwnd);
		if (h.focusCard < 0)
			h.focusCard = 0;
		if (wp == VK_RETURN && h.visible.size() == 1)
			ConnectPc(0);
		Refresh();
		return 0;
	}
	if (msg == WM_KEYDOWN && wp == VK_ESCAPE)
	{
		SetWindowTextW(wnd, L"");
		return 0;
	}
	if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
		InvalidateRect(h.hwnd, &h.searchBox, FALSE);
	return DefSubclassProc(wnd, msg, wp, lp);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
		case WM_CREATE:
		{
			h.hwnd = hwnd;
			h.dpi = WindowDpi(hwnd);
			h.search = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 10,
			                           10, hwnd, (HMENU)(INT_PTR)IdSearch, h.inst, nullptr);
			SendMessageW(h.search, EM_SETCUEBANNER, TRUE, (LPARAM)L"Search");
			SetWindowSubclass(h.search, SearchProc, 1, 0);
			h.themeCombo = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
			                               0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)IdTheme, h.inst, nullptr);
			for (const wchar_t* t : { L"Use system setting", L"Light", L"Dark" })
				SendMessageW(h.themeCombo, CB_ADDSTRING, 0, (LPARAM)t);
			SendMessageW(h.themeCombo, CB_SETCURSEL, (WPARAM)LoadThemePref(), 0);
			h.pqcCombo = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 0,
			                             0, 10, 10, hwnd, (HMENU)(INT_PTR)IdPqc, h.inst, nullptr);
			for (const wchar_t* t : { L"Preferred (recommended)", L"Required", L"Off (classical only)" })
				SendMessageW(h.pqcCombo, CB_ADDSTRING, 0, (LPARAM)t);
			SendMessageW(h.pqcCombo, CB_SETCURSEL, (WPARAM)UserDefaultPqc(), 0);
			EnableWindow(h.pqcCombo, !AppPolicy().lockPqc);
			{
				ToolsSettings ts;
				ts.speedDownUrl = AppPolicy().speedDownUrl;
				ts.speedUpUrl = AppPolicy().speedUpUrl;
				ts.speedStreams = AppPolicy().speedStreams;
				ts.bandwidthPort = AppPolicy().bandwidthPort;
				h.tools = CreateToolsPage(hwnd, ts, false);
			}
			CreateFonts();
			ApplyTheme();
			Reload();
			Refresh();
			return 0;
		}
		case WM_DPICHANGED:
		{
			h.dpi = HIWORD(wp);
			const RECT* r = (const RECT*)lp;
			SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
			             SWP_NOZORDER | SWP_NOACTIVATE);
			CreateFonts();
			Refresh();
			return 0;
		}
		case WM_SETTINGCHANGE:
			if (lp && lstrcmpiW((LPCWSTR)lp, L"ImmersiveColorSet") == 0)
				PostMessageW(hwnd, WM_APP_SETTINGCHANGE, 0, 0);
			break;
		case WM_APP_SETTINGCHANGE:
			ApplyTheme();
			return 0;
		case WM_GETMINMAXINFO:
		{
			auto* mmi = (MINMAXINFO*)lp;
			mmi->ptMinTrackSize = { S(760), S(520) };
			return 0;
		}
		case WM_SIZE:
			Refresh();
			return 0;
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hwnd, &ps);
			Paint(dc);
			EndPaint(hwnd, &ps);
			return 0;
		}
		case WM_CTLCOLOREDIT:
		case WM_CTLCOLORLISTBOX:
		{
			HDC dc = (HDC)wp;
			SetTextColor(dc, Pal().text);
			SetBkColor(dc, Pal().control);
			return (LRESULT)h.controlBrush;
		}
		case WM_MOUSEMOVE:
		{
			if (!h.tracking)
			{
				TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
				h.tracking = TrackMouseEvent(&tme) != FALSE;
			}
			const int hot = HitTest({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			if (hot != h.hot)
			{
				h.hot = hot;
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			SetCursor(LoadCursorW(nullptr, hot >= 0 ? IDC_HAND : IDC_ARROW));
			return 0;
		}
		case WM_SETCURSOR:
			if (LOWORD(lp) == HTCLIENT && h.hot >= 0)
			{
				SetCursor(LoadCursorW(nullptr, IDC_HAND));
				return TRUE;
			}
			break;
		case WM_MOUSELEAVE:
			h.tracking = false;
			h.hot = -1;
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		case WM_LBUTTONDOWN:
			SetFocus(hwnd);
			h.pressed = HitTest({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			SetCapture(hwnd);
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		case WM_LBUTTONUP:
		{
			ReleaseCapture();
			const POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
			const int idx = HitTest(pt);
			const int pressed = h.pressed;
			h.pressed = -1;
			InvalidateRect(hwnd, nullptr, FALSE);
			if (idx >= 0 && idx == pressed)
			{
				const Hit hit = h.hits[(size_t)idx];
				POINT screen = pt;
				ClientToScreen(hwnd, &screen);
				Activate(hit, screen);
			}
			return 0;
		}
		case WM_RBUTTONUP:
		case WM_CONTEXTMENU:
		{
			POINT pt;
			if (msg == WM_RBUTTONUP)
			{
				pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
				const int idx = HitTest(pt);
				if (idx < 0 || (h.hits[(size_t)idx].kind != HitKind::Card && h.hits[(size_t)idx].kind != HitKind::CardMore))
					return 0;
				ClientToScreen(hwnd, &pt);
				ShowCardMenu(h.hits[(size_t)idx].id, pt);
				return 0;
			}
			if (h.page == Page::Devices && h.focusCard >= 0)
				if (const Hit* c = FindHit(HitKind::Card, h.focusCard))
				{
					pt = { c->rc.left + S(20), c->rc.top + S(kThumbH) };
					ClientToScreen(hwnd, &pt);
					ShowCardMenu(h.focusCard, pt);
				}
			return 0;
		}
		case WM_MOUSEWHEEL:
			h.scroll -= GET_WHEEL_DELTA_WPARAM(wp) * S(96) / WHEEL_DELTA;
			Refresh();
			return 0;
		case WM_KEYDOWN:
		{
			const bool ctrl = GetKeyState(VK_CONTROL) < 0;
			if (ctrl && wp == 'N')
				AddPc();
			else if (ctrl && wp == 'F' && h.page == Page::Devices)
				SetFocus(h.search);
			else if (ctrl && wp == 'Q')
				QuickConnect();
			else if (wp == VK_F5)
			{
				Reload();
				Refresh();
			}
			else if (h.page == Page::Devices)
			{
				const int cols = CardColumns();
				switch (wp)
				{
					case VK_LEFT:
						MoveFocus(-1);
						break;
					case VK_RIGHT:
						MoveFocus(1);
						break;
					case VK_UP:
						if (h.focusCard >= 0 && h.focusCard < cols)
							SetFocus(h.search);
						else
							MoveFocus(-cols);
						break;
					case VK_DOWN:
						MoveFocus(cols);
						break;
					case VK_RETURN:
						ConnectPc(h.focusCard);
						break;
					case VK_DELETE:
						if (h.focusCard >= 0)
							if (const Hit* c = FindHit(HitKind::Card, h.focusCard))
							{
								POINT pt = { c->rc.left + S(20), c->rc.top + S(kThumbH) };
								ClientToScreen(hwnd, &pt);
								ShowCardMenu(h.focusCard, pt);
							}
						break;
				}
			}
			return 0;
		}
		case WM_SETFOCUS:
		case WM_KILLFOCUS:
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		case WM_COMMAND:
			switch (LOWORD(wp))
			{
				case IdSearch:
					if (HIWORD(wp) == EN_CHANGE)
					{
						Filter();
						h.scroll = 0;
						Refresh();
					}
					return 0;
				case IdTheme:
					if (HIWORD(wp) == CBN_SELCHANGE)
					{
						SaveThemePref((ThemePref)SendMessageW(h.themeCombo, CB_GETCURSEL, 0, 0));
						ApplyTheme();
					}
					return 0;
				case IdPqc:
					if (HIWORD(wp) == CBN_SELCHANGE)
						SaveUserDefaultPqc((PqcPolicy)SendMessageW(h.pqcCombo, CB_GETCURSEL, 0, 0));
					return 0;
			}
			break;
		case WM_APP_SESSION_END:
			SessionEnded((int)wp, (DWORD)lp);
			return 0;
		case WM_CLOSE:
			if (!h.running.empty())
			{
				// Sessions keep running on their own; the home window can close.
			}
			DestroyWindow(hwnd);
			return 0;
		case WM_DESTROY:
			DeleteFonts();
			if (h.controlBrush)
				DeleteObject(h.controlBrush);
			h.controlBrush = nullptr;
			PostQuitMessage(0);
			return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace

int RunHome(HINSTANCE inst)
{
	h.inst = inst;
	RefreshPalette();
	LoadLogo();

	WNDCLASSEXW wc{ sizeof(wc) };
	wc.lpfnWndProc = WndProc;
	wc.hInstance = inst;
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	wc.lpszClassName = kClass;
	LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_LARGE, &wc.hIcon);
	LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &wc.hIconSm);
	RegisterClassExW(&wc);

	// Size for the monitor under the cursor, centered.
	POINT cursor;
	GetCursorPos(&cursor);
	HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
	MONITORINFO mi{ sizeof(mi) };
	GetMonitorInfoW(mon, &mi);
	UINT dpiX = 96, dpiY = 96;
	using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
	if (HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
		if (auto fn = (GetDpiForMonitorFn)GetProcAddress(shcore, "GetDpiForMonitor"))
			fn(mon, 0, &dpiX, &dpiY);
	const RECT work = mi.rcWork;
	const int w = std::min<int>(MulDiv(1120, (int)dpiX, 96), (int)(work.right - work.left) - 40);
	const int hh = std::min<int>(MulDiv(740, (int)dpiX, 96), (int)(work.bottom - work.top) - 40);
	const int x = work.left + ((work.right - work.left) - w) / 2;
	const int y = work.top + ((work.bottom - work.top) - hh) / 2;

	HWND hwnd = CreateWindowExW(0, kClass, L"QuantaRDP", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x, y, w, hh, nullptr,
	                            nullptr, inst, nullptr);
	if (!hwnd)
		return 1;
	ShowWindow(hwnd, SW_SHOWNORMAL);
	UpdateWindow(hwnd);
	SetFocus(hwnd);

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0))
	{
		if (msg.message == WM_KEYDOWN && msg.wParam == VK_TAB && (msg.hwnd == hwnd || IsChild(hwnd, msg.hwnd)))
		{
			// Tab: search box <-> cards (devices) or between combos (settings).
			if (h.page == Page::Devices)
				SetFocus(GetFocus() == h.search ? hwnd : h.search);
			else if (!IsDialogMessageW(hwnd, &msg))
			{
				TranslateMessage(&msg);
				DispatchMessageW(&msg);
			}
			if (h.page == Page::Devices && GetFocus() == hwnd && h.focusCard < 0 && !h.visible.empty())
				h.focusCard = 0;
			InvalidateRect(hwnd, nullptr, FALSE);
			continue;
		}
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}

	// Keep the process alive while sessions it started are still running, so their failures are
	// still explained after the home window closes.
	for (auto& [id, r] : h.running)
	{
		WaitForSingleObject(r.process, INFINITE);
		DWORD code = 0;
		GetExitCodeProcess(r.process, &code);
		CloseHandle(r.process);
		if (ConnectCancelled(r.connecting))
			continue;
		const FailureAction a = ExplainSessionExit(nullptr, r.profile, code, ReadSessionLog(r.logPath));
		if (a == FailureAction::OpenTools) // the home window is gone: open the tools in their own window
			StartSelf(L"/tools " + QuoteArg(r.profile.host) + L" /check");
		else if (a == FailureAction::RetryPreferred)
		{
			Profile p = r.profile;
			p.pqc = PqcPolicy::Prefer;
			LaunchedSession s;
			if (LaunchSession(nullptr, p, AppPolicy().forcedArgs, s))
				WaitAndExplain(s, p, AppPolicy().forcedArgs);
		}
	}
	h.running.clear();
	return 0;
}
