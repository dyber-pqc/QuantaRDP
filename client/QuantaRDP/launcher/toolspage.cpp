// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
//
// Network tools page: runs one diagnostic at a time on a worker thread and streams its output
// into a console that can be copied or saved. Custom-drawn like the home window; the text boxes
// are borderless edits inside painted Fluent boxes.

#include "toolspage.hpp"

#include <commctrl.h>
#include <commdlg.h>
#include <uxtheme.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <fstream>
#include <thread>
#include <vector>

#include "netdiag.hpp"
#include "resource.h"
#include "theme.hpp"

namespace
{
constexpr UINT WM_APP_LINE = WM_APP + 10;
constexpr UINT WM_APP_DONE = WM_APP + 11;
constexpr UINT WM_APP_THEME = WM_APP + 12;
constexpr UINT_PTR kAnimTimer = 1;
const wchar_t* const kClass = L"QuantaRDP.ToolsPage";
#ifndef WM_DPICHANGED_AFTERPARENT
#define WM_DPICHANGED_AFTERPARENT 0x02E3
#endif

struct ToolDef
{
	int id;
	wchar_t glyph;
	const wchar_t* label; // button
	const wchar_t* name;  // status line and output header
};

const ToolDef kTools[] = {
	{ IDC_T_RDP, Glyph::Shield, L"RDP / TLS / PQC", L"RDP / TLS / post-quantum check" },
	{ IDC_T_PING, Glyph::Wifi, L"Ping", L"Ping" },
	{ IDC_T_TRACE, Glyph::MapPin, L"Traceroute", L"Traceroute" },
	{ IDC_T_TCP, Glyph::Ethernet, L"TCP port", L"TCP port test" },
	{ IDC_T_UDP, Glyph::Link, L"UDP port", L"UDP port probe" },
	{ IDC_T_DNS, Glyph::Search, L"DNS lookup", L"DNS lookup" },
	{ IDC_T_ROUTE, Glyph::Network, L"Route", L"Route" },
	{ IDC_T_HTTP, Glyph::Globe, L"HTTP(S)", L"HTTP(S) request" },
	{ IDC_T_IPCONFIG, Glyph::Devices, L"IP config", L"IP configuration" },
	{ IDC_T_CONNECTIONS, Glyph::List, L"Connections", L"Connections" },
	{ IDC_T_SPEED, Glyph::Speed, L"Speed test", L"Internet speed test" },
	{ IDC_T_BANDWIDTH, Glyph::Chart, L"Bandwidth", L"Bandwidth test" },
	{ IDC_T_BWSERVER, Glyph::Connect, L"BW server", L"Bandwidth server" },
};

const wchar_t* ToolName(int id)
{
	if (id == IDC_T_FULL)
		return L"Full connectivity check";
	for (const auto& t : kTools)
		if (t.id == id)
			return t.name;
	return L"?";
}

enum class HitKind
{
	Tool,
	Full,
	Options,
	Toggle,
	Stop,
	Copy,
	Save,
	Clear
};

struct Hit
{
	HitKind kind;
	int id;
	RECT rc;
};

struct Field
{
	int id;
	const wchar_t* label;
	int width; // DIPs; 0 = fill
	bool option;
	bool combo;
	bool number;
	const wchar_t* cue;
	HWND hwnd = nullptr;
	RECT box{};
};

struct Page
{
	HWND hwnd = nullptr;
	HWND output = nullptr;
	bool standalone = false;
	ToolsSettings settings;
	UINT dpi = 96;
	HFONT title = nullptr, body = nullptr, strong = nullptr, caption = nullptr, icon = nullptr, iconLarge = nullptr,
	      mono = nullptr;
	HBRUSH controlBrush = nullptr, consoleBrush = nullptr;
	std::vector<Field> fields;
	std::vector<Hit> hits;
	int hot = -1, pressed = -1;
	bool tracking = false;
	bool optionsOpen = false;
	bool resolveNames = true;
	bool hasOutput = false;
	RECT subtitleRc{}, optionsCard{}, panel{}, header{};

	std::thread worker;
	std::atomic<bool> cancel{ false };
	bool running = false;
	int runningTool = 0;
	std::wstring status;
	ULONGLONG animStart = 0;
};

Page* Get(HWND hwnd)
{
	return reinterpret_cast<Page*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
}

int S(const Page* pg, int v)
{
	return Scale(v, pg->dpi);
}

Field* FindField(Page* pg, int id)
{
	for (auto& f : pg->fields)
		if (f.id == id)
			return &f;
	return nullptr;
}

std::wstring FieldText(Page* pg, int id)
{
	Field* f = FindField(pg, id);
	if (!f || !f->hwnd)
		return {};
	const int n = GetWindowTextLengthW(f->hwnd);
	std::wstring s((size_t)n + 1, L'\0');
	GetWindowTextW(f->hwnd, s.data(), n + 1);
	s.resize((size_t)n);
	return s;
}

int FieldInt(Page* pg, int id, int fallback)
{
	const std::wstring s = FieldText(pg, id);
	if (s.empty())
		return fallback;
	return _wtoi(s.c_str());
}

void SetField(Page* pg, int id, const std::wstring& s)
{
	if (Field* f = FindField(pg, id))
		SetWindowTextW(f->hwnd, s.c_str());
}

// ---------------------------------------------------------------------------
// Fonts, brushes, theme

void DeleteResources(Page* pg)
{
	for (HFONT* f : { &pg->title, &pg->body, &pg->strong, &pg->caption, &pg->icon, &pg->iconLarge, &pg->mono })
		if (*f)
		{
			DeleteObject(*f);
			*f = nullptr;
		}
	for (HBRUSH* b : { &pg->controlBrush, &pg->consoleBrush })
		if (*b)
		{
			DeleteObject(*b);
			*b = nullptr;
		}
}

void CreateResources(Page* pg)
{
	DeleteResources(pg);
	pg->title = MakeFont(20, FW_SEMIBOLD, pg->dpi, true);
	pg->body = MakeFont(10, FW_NORMAL, pg->dpi);
	pg->strong = MakeFont(10, FW_SEMIBOLD, pg->dpi);
	pg->caption = MakeFont(9, FW_NORMAL, pg->dpi);
	pg->icon = MakeIconFont(11, pg->dpi);
	pg->iconLarge = MakeIconFont(28, pg->dpi);
	pg->mono = MakeMonoFont(10, pg->dpi);
	pg->controlBrush = CreateSolidBrush(Pal().control);
	pg->consoleBrush = CreateSolidBrush(Pal().card);
	for (auto& f : pg->fields)
		SendMessageW(f.hwnd, WM_SETFONT, (WPARAM)pg->body, TRUE);
	SendMessageW(pg->output, WM_SETFONT, (WPARAM)pg->mono, TRUE);
}

void ApplyTheme(Page* pg)
{
	for (auto& f : pg->fields)
		ApplyControlTheme(f.hwnd);
	// The console only needs dark scroll bars; its colors come from WM_CTLCOLORSTATIC.
	SetWindowTheme(pg->output, Pal().dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
	SendMessageW(pg->output, WM_THEMECHANGED, 0, 0);
	if (pg->controlBrush)
		DeleteObject(pg->controlBrush);
	pg->controlBrush = CreateSolidBrush(Pal().control);
	if (pg->consoleBrush)
		DeleteObject(pg->consoleBrush);
	pg->consoleBrush = CreateSolidBrush(Pal().card);
	RedrawWindow(pg->hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_FRAME);
}

// ---------------------------------------------------------------------------
// Layout

int EditHeight(Page* pg)
{
	HDC dc = GetDC(pg->hwnd);
	HGDIOBJ old = SelectObject(dc, pg->body);
	TEXTMETRICW tm{};
	GetTextMetricsW(dc, &tm);
	SelectObject(dc, old);
	ReleaseDC(pg->hwnd, dc);
	return tm.tmHeight + S(pg, 2);
}

int TextWidth(Page* pg, HFONT font, const std::wstring& s)
{
	HDC dc = GetDC(pg->hwnd);
	const int w = TextSize(dc, font, s).cx;
	ReleaseDC(pg->hwnd, dc);
	return w;
}

void PlaceField(Page* pg, Field& f, const RECT& box)
{
	f.box = box;
	if (f.combo)
	{
		SetWindowPos(f.hwnd, nullptr, box.left, box.top, box.right - box.left, S(pg, 300), SWP_NOZORDER | SWP_NOACTIVATE);
		// Make the selection field as tall as the text boxes beside it.
		SendMessageW(f.hwnd, CB_SETITEMHEIGHT, (WPARAM)-1, (box.bottom - box.top) - S(pg, 6));
	}
	else
	{
		const int eh = EditHeight(pg);
		SetWindowPos(f.hwnd, nullptr, box.left + S(pg, 11), (box.top + box.bottom - eh) / 2,
		             (box.right - box.left) - S(pg, 22), eh, SWP_NOZORDER | SWP_NOACTIVATE);
	}
	ShowWindow(f.hwnd, SW_SHOW);
}

int ChipWidth(Page* pg, const std::wstring& label)
{
	return TextWidth(pg, pg->body, label) + S(pg, 16 + 8 + 28);
}

int ToggleWidth(Page* pg)
{
	return S(pg, 40 + 10) + TextWidth(pg, pg->body, L"Resolve traceroute hop names");
}

void Relayout(Page* pg)
{
	pg->hits.clear();
	RECT client;
	GetClientRect(pg->hwnd, &client);
	const int pad = S(pg, pg->standalone ? 28 : 36);
	const int left = pad, right = client.right - pad;
	const int boxH = S(pg, 34), labelH = S(pg, 20), gap = S(pg, 10);
	int y = S(pg, 28) + S(pg, 40);
	pg->subtitleRc = { left, y, right, y + S(pg, 20) };
	y += S(pg, 20) + S(pg, 20);

	// Host row: Host or URL | Ports | Full check | Options
	const int optW = S(pg, 112);
	const int fullW = S(pg, 132);
	const int portsW = S(pg, 120);
	RECT opt = { right - optW, y + labelH, right, y + labelH + boxH };
	RECT full = { opt.left - gap - fullW, opt.top, opt.left - gap, opt.bottom };
	RECT ports = { full.left - gap - portsW, opt.top, full.left - gap, opt.bottom };
	RECT host = { left, opt.top, std::max<LONG>(left + S(pg, 120), ports.left - gap), opt.bottom };
	pg->hits.push_back({ HitKind::Options, 0, opt });
	pg->hits.push_back({ HitKind::Full, IDC_T_FULL, full });
	PlaceField(pg, *FindField(pg, IDC_T_HOST), host);
	PlaceField(pg, *FindField(pg, IDC_T_PORTS), ports);
	y = opt.bottom + S(pg, 16);

	// Options card
	if (pg->optionsOpen)
	{
		const int inner = S(pg, 16);
		const int cardTop = y;
		int x = left + inner, rowY = cardTop + inner;
		for (auto& f : pg->fields)
		{
			if (!f.option)
				continue;
			const int w = S(pg, f.width);
			if (x + w > right - inner && x > left + inner)
			{
				x = left + inner;
				rowY += labelH + boxH + S(pg, 12);
			}
			PlaceField(pg, f, { x, rowY + labelH, x + w, rowY + labelH + boxH });
			x += w + S(pg, 16);
		}
		const int tw = ToggleWidth(pg);
		if (x + tw > right - inner && x > left + inner)
		{
			x = left + inner;
			rowY += labelH + boxH + S(pg, 12);
		}
		pg->hits.push_back({ HitKind::Toggle, 0, { x, rowY + labelH, x + tw, rowY + labelH + boxH } });
		pg->optionsCard = { left, cardTop, right, rowY + labelH + boxH + inner };
		y = pg->optionsCard.bottom + S(pg, 16);
	}
	else
	{
		pg->optionsCard = {};
		for (auto& f : pg->fields)
			if (f.option)
				ShowWindow(f.hwnd, SW_HIDE);
	}

	// Tool buttons, wrapping
	{
		const int chipH = S(pg, 34);
		int x = left;
		for (const auto& t : kTools)
		{
			const int w = ChipWidth(pg, t.label);
			if (x + w > right && x > left)
			{
				x = left;
				y += chipH + S(pg, 8);
			}
			pg->hits.push_back({ HitKind::Tool, t.id, { x, y, x + w, y + chipH } });
			x += w + S(pg, 8);
		}
		y += chipH + S(pg, 20);
	}

	// Output panel fills the rest
	const int bottom = client.bottom - S(pg, pg->standalone ? 24 : 28);
	pg->panel = { left, y, right, std::max<LONG>(y + S(pg, 140), bottom) };
	pg->header = { pg->panel.left, pg->panel.top, pg->panel.right, pg->panel.top + S(pg, 48) };
	const int bw = S(pg, 36), bh = S(pg, 30);
	const int by = (pg->header.top + pg->header.bottom - bh) / 2;
	int bx = pg->header.right - S(pg, 10) - bw;
	pg->hits.push_back({ HitKind::Clear, 0, { bx, by, bx + bw, by + bh } });
	bx -= bw + S(pg, 4);
	pg->hits.push_back({ HitKind::Save, 0, { bx, by, bx + bw, by + bh } });
	bx -= bw + S(pg, 4);
	pg->hits.push_back({ HitKind::Copy, 0, { bx, by, bx + bw, by + bh } });
	if (pg->running)
	{
		const int sw = S(pg, 84);
		bx -= sw + S(pg, 10);
		pg->hits.push_back({ HitKind::Stop, 0, { bx, by, bx + sw, by + bh } });
	}
	SetWindowPos(pg->output, nullptr, pg->panel.left + S(pg, 14), pg->header.bottom + S(pg, 8),
	             (pg->panel.right - pg->panel.left) - S(pg, 16), (pg->panel.bottom - pg->header.bottom) - S(pg, 12),
	             SWP_NOZORDER | SWP_NOACTIVATE);
	ShowWindow(pg->output, pg->hasOutput ? SW_SHOW : SW_HIDE);
}

void Refresh(Page* pg)
{
	Relayout(pg);
	InvalidateRect(pg->hwnd, nullptr, FALSE);
}

// ---------------------------------------------------------------------------
// Painting

const Hit* FindHit(Page* pg, HitKind kind, int id = 0)
{
	for (const auto& h : pg->hits)
		if (h.kind == kind && h.id == id)
			return &h;
	return nullptr;
}

bool IsHot(Page* pg, const Hit& h)
{
	return pg->hot >= 0 && pg->hot < (int)pg->hits.size() && pg->hits[(size_t)pg->hot].kind == h.kind &&
	       pg->hits[(size_t)pg->hot].id == h.id;
}

bool IsDown(Page* pg, const Hit& h)
{
	return pg->pressed >= 0 && pg->pressed < (int)pg->hits.size() && pg->hits[(size_t)pg->pressed].kind == h.kind &&
	       pg->hits[(size_t)pg->pressed].id == h.id && IsHot(pg, h);
}

void PaintBox(Page* pg, HDC dc, const Field& f)
{
	const Palette& p = Pal();
	if (!f.combo)
	{
		FillRoundStroke(dc, f.box, S(pg, 4), p.control, p.border);
		if (GetFocus() == f.hwnd)
		{
			RECT u = { f.box.left + S(pg, 1), f.box.bottom - S(pg, 2), f.box.right - S(pg, 1), f.box.bottom };
			HBRUSH br = CreateSolidBrush(p.accent);
			FillRect(dc, &u, br);
			DeleteObject(br);
		}
	}
	RECT lr = { f.box.left, f.box.top - S(pg, 20), f.box.right + S(pg, 14), f.box.top - S(pg, 2) };
	Text(dc, pg->caption, p.text2, lr, f.label, DT_LEFT | DT_BOTTOM | DT_SINGLELINE);
}

void PaintToggle(Page* pg, HDC dc, const Hit& h)
{
	const Palette& p = Pal();
	const int my = (h.rc.top + h.rc.bottom) / 2;
	RECT track = { h.rc.left, my - S(pg, 10), h.rc.left + S(pg, 40), my + S(pg, 10) };
	const bool hot = IsHot(pg, h);
	if (pg->resolveNames)
	{
		FillRound(dc, track, S(pg, 10), hot ? p.accentHover : p.accent);
		FillCircle(dc, track.right - S(pg, 10), my, S(pg, 6), p.accentText);
	}
	else
	{
		FillRoundStroke(dc, track, S(pg, 10), hot ? p.controlHover : p.control, p.text2);
		FillCircle(dc, track.left + S(pg, 10), my, S(pg, 5), p.text2);
	}
	RECT tr = { track.right + S(pg, 10), h.rc.top, h.rc.right + S(pg, 10), h.rc.bottom };
	Text(dc, pg->body, p.text, tr, L"Resolve traceroute hop names", DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

std::wstring HeaderText(Page* pg)
{
	if (!pg->status.empty())
		return pg->status;
	return L"Output";
}

void Paint(Page* pg, HDC target)
{
	RECT client;
	GetClientRect(pg->hwnd, &client);
	HDC dc = CreateCompatibleDC(target);
	HBITMAP bmp = CreateCompatibleBitmap(target, client.right, client.bottom);
	HGDIOBJ oldBmp = SelectObject(dc, bmp);
	const Palette& p = Pal();

	HBRUSH bg = CreateSolidBrush(p.window);
	FillRect(dc, &client, bg);
	DeleteObject(bg);
	if (!pg->standalone) // the home window's raised content layer, as on its other pages
		FillRoundStroke(dc, { 0, 0, client.right + S(pg, 8), client.bottom + S(pg, 8) }, S(pg, 8), LayerColor(),
		                p.border);
	else
	{
		HBRUSH lb = CreateSolidBrush(LayerColor());
		FillRect(dc, &client, lb);
		DeleteObject(lb);
	}

	const int pad = S(pg, pg->standalone ? 28 : 36);
	RECT tr = { pad, S(pg, 28), client.right - pad, S(pg, 68) };
	Text(dc, pg->title, p.text, tr, L"Network tools", DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	Text(dc, pg->caption, p.text2, pg->subtitleRc,
	     L"Check that a PC is reachable and whether it supports post-quantum key exchange, or troubleshoot "
	     L"the network.",
	     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

	if (pg->optionsOpen)
		FillRoundStroke(dc, pg->optionsCard, S(pg, 6), p.card, p.border);
	for (const auto& f : pg->fields)
		if (!f.option || pg->optionsOpen)
			PaintBox(pg, dc, f);

	for (const auto& h : pg->hits)
	{
		switch (h.kind)
		{
			case HitKind::Full:
			{
				const bool active = pg->running && pg->runningTool == IDC_T_FULL;
				DrawFluentButton(dc, h.rc, L"Full check", Glyph::Diagnostic, true, IsHot(pg, h), IsDown(pg, h),
				                 !pg->running || active, pg->body, pg->icon, pg->dpi);
				break;
			}
			case HitKind::Options:
				DrawFluentButton(dc, h.rc, L"Options", pg->optionsOpen ? Glyph::ChevronUp : Glyph::ChevronDown,
				                 false, IsHot(pg, h), IsDown(pg, h), true, pg->body, pg->icon, pg->dpi);
				break;
			case HitKind::Toggle:
				PaintToggle(pg, dc, h);
				break;
			case HitKind::Tool:
			{
				const ToolDef* t = nullptr;
				for (const auto& d : kTools)
					if (d.id == h.id)
						t = &d;
				if (!t)
					break;
				const bool active = pg->running && pg->runningTool == h.id;
				if (active)
				{
					FillRoundStroke(dc, h.rc, S(pg, 4), Blend(p.control, p.accent, 40), p.accent);
					const wchar_t g[2] = { t->glyph, 0 };
					RECT gr = { h.rc.left + S(pg, 14), h.rc.top, h.rc.left + S(pg, 30), h.rc.bottom };
					Text(dc, pg->icon, p.accent, gr, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
					RECT lr = { gr.right + S(pg, 8), h.rc.top, h.rc.right, h.rc.bottom };
					Text(dc, pg->body, p.text, lr, t->label, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
				}
				else
					DrawFluentButton(dc, h.rc, t->label, t->glyph, false, IsHot(pg, h), IsDown(pg, h), !pg->running,
					                 pg->body, pg->icon, pg->dpi);
				break;
			}
			default:
				break;
		}
	}

	// Output panel
	FillRoundStroke(dc, pg->panel, S(pg, 8), p.card, p.border);
	const wchar_t cg[2] = { Glyph::Console, 0 };
	RECT cgr = { pg->header.left + S(pg, 16), pg->header.top, pg->header.left + S(pg, 36), pg->header.bottom };
	Text(dc, pg->icon, pg->running ? p.accent : p.text2, cgr, cg, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	int headerRight = pg->header.right - S(pg, 16);
	for (const auto& h : pg->hits)
		if (h.kind == HitKind::Stop || h.kind == HitKind::Copy)
			headerRight = std::min<int>(headerRight, h.rc.left - S(pg, 12));
	RECT ht = { cgr.right + S(pg, 8), pg->header.top, headerRight, pg->header.bottom };
	Text(dc, pg->running ? pg->body : pg->strong, p.text, ht, HeaderText(pg),
	     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	for (const auto& h : pg->hits)
	{
		wchar_t glyph = 0;
		switch (h.kind)
		{
			case HitKind::Copy:
				glyph = Glyph::Copy;
				break;
			case HitKind::Save:
				glyph = Glyph::Save;
				break;
			case HitKind::Clear:
				glyph = Glyph::Clear;
				break;
			case HitKind::Stop:
				DrawFluentButton(dc, h.rc, L"Stop", Glyph::Stop, false, IsHot(pg, h), IsDown(pg, h), true, pg->body,
				                 pg->icon, pg->dpi);
				break;
			default:
				break;
		}
		if (glyph)
		{
			const bool enabled = pg->hasOutput;
			if (enabled && (IsHot(pg, h) || IsDown(pg, h)))
				FillRound(dc, h.rc, S(pg, 4), IsDown(pg, h) ? p.subtle : p.controlHover);
			const wchar_t g[2] = { glyph, 0 };
			Text(dc, pg->icon, enabled ? p.text : p.text3, h.rc, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		}
	}
	RECT sep = { pg->panel.left + 1, pg->header.bottom - 1, pg->panel.right - 1, pg->header.bottom };
	HBRUSH sb = CreateSolidBrush(p.border);
	FillRect(dc, &sep, sb);
	DeleteObject(sb);
	if (pg->running)
	{
		RECT bar = { pg->panel.left + S(pg, 1), pg->header.bottom - S(pg, 2), pg->panel.right - S(pg, 1),
			         pg->header.bottom };
		const double phase = (double)((GetTickCount64() - pg->animStart) % 2000) / 2000.0;
		DrawIndeterminateBar(dc, bar, phase, p.border, p.accent);
	}

	if (!pg->hasOutput)
	{
		const int cx = (pg->panel.left + pg->panel.right) / 2;
		const int top = pg->header.bottom;
		const int mid = (top + pg->panel.bottom) / 2;
		const wchar_t g[2] = { Glyph::Diagnostic, 0 };
		RECT gr = { cx - S(pg, 40), mid - S(pg, 64), cx + S(pg, 40), mid - S(pg, 16) };
		Text(dc, pg->iconLarge, p.accent, gr, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		RECT t1 = { pg->panel.left + S(pg, 24), mid - S(pg, 10), pg->panel.right - S(pg, 24), mid + S(pg, 12) };
		Text(dc, pg->strong, p.text, t1, L"Enter a PC above, then pick a tool", DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		RECT t2 = { pg->panel.left + S(pg, 40), mid + S(pg, 16), pg->panel.right - S(pg, 40), mid + S(pg, 56) };
		Text(dc, pg->caption, p.text2, t2,
		     L"Full check runs DNS, route, ping, port tests and the RDP / TLS / PQC check, then summarizes. "
		     L"The RDP / TLS / PQC check shows whether the PC negotiates ML-KEM.",
		     DT_CENTER | DT_WORDBREAK);
	}

	BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
	SelectObject(dc, oldBmp);
	DeleteObject(bmp);
	DeleteDC(dc);
}

// ---------------------------------------------------------------------------
// Running tools

void Append(Page* pg, const std::wstring& text)
{
	if (!pg->hasOutput)
	{
		pg->hasOutput = true;
		ShowWindow(pg->output, SW_SHOW);
		InvalidateRect(pg->hwnd, nullptr, FALSE);
	}
	const int len = GetWindowTextLengthW(pg->output);
	SendMessageW(pg->output, EM_SETSEL, (WPARAM)len, (LPARAM)len);
	SendMessageW(pg->output, EM_REPLACESEL, FALSE, (LPARAM)text.c_str());
}

void SetStatus(Page* pg, const std::wstring& s)
{
	pg->status = s;
	InvalidateRect(pg->hwnd, &pg->header, FALSE);
}

void StartTool(Page* pg, int id)
{
	if (pg->running)
		return;
	if (pg->worker.joinable())
		pg->worker.join();

	DiagOptions o;
	o.host = FieldText(pg, IDC_T_HOST);
	o.ports = FieldText(pg, IDC_T_PORTS);
	if (o.ports.empty())
		o.ports = L"3389";
	o.count = std::max(0, FieldInt(pg, IDC_T_COUNT, 4));
	o.timeoutMs = std::clamp(FieldInt(pg, IDC_T_TIMEOUT, 3000), 100, 60000);
	o.dnsType = FieldText(pg, IDC_T_DNSTYPE);
	o.dnsServer = FieldText(pg, IDC_T_DNSSERVER);
	o.resolveNames = pg->resolveNames;
	o.durationSec = std::clamp(FieldInt(pg, IDC_T_DURATION, 10), 1, 60);
	o.udpRateMbps = std::clamp(FieldInt(pg, IDC_T_UDPRATE, 50), 1, 10000);
	o.streams = std::clamp(FieldInt(pg, IDC_T_STREAMS, pg->settings.speedStreams), 1, 16);
	o.bandwidthPort = std::clamp(FieldInt(pg, IDC_T_BWPORT, pg->settings.bandwidthPort), 1, 65535);
	o.speedDownUrl = pg->settings.speedDownUrl;
	o.speedUpUrl = pg->settings.speedUpUrl;

	wchar_t stamp[64] = {};
	const time_t now = time(nullptr);
	tm local{};
	localtime_s(&local, &now);
	wcsftime(stamp, _countof(stamp), L"%Y-%m-%d %H:%M:%S", &local);
	Append(pg, std::wstring(pg->hasOutput && GetWindowTextLengthW(pg->output) > 0 ? L"\r\n" : L"") + L"==== " +
	               ToolName(id) + (o.host.empty() ? L"" : L" - " + o.host) + L" - " + stamp + L" ====\r\n");

	pg->cancel = false;
	pg->running = true;
	pg->runningTool = id;
	pg->animStart = GetTickCount64();
	SetTimer(pg->hwnd, kAnimTimer, 16, nullptr);
	pg->status = std::wstring(L"Running ") + ToolName(id) + (o.host.empty() ? L"" : L" on " + o.host) + L"\x2026";
	Refresh(pg);

	HWND hwnd = pg->hwnd;
	std::atomic<bool>* cancel = &pg->cancel;
	pg->worker = std::thread([o, id, hwnd, cancel]() {
		DiagContext ctx(
		    [hwnd](const std::wstring& line) {
			    auto* s = new std::wstring(line + L"\r\n");
			    if (!PostMessageW(hwnd, WM_APP_LINE, 0, (LPARAM)s))
				    delete s;
		    },
		    *cancel);
		WSADATA wsa;
		WSAStartup(MAKEWORD(2, 2), &wsa);
		try
		{
			switch (id)
			{
				case IDC_T_PING:
					DiagPing(o, ctx);
					break;
				case IDC_T_TRACE:
					DiagTrace(o, ctx);
					break;
				case IDC_T_TCP:
					DiagTcp(o, ctx);
					break;
				case IDC_T_UDP:
					DiagUdp(o, ctx);
					break;
				case IDC_T_DNS:
					DiagDns(o, ctx);
					break;
				case IDC_T_ROUTE:
					DiagRoute(o, ctx);
					break;
				case IDC_T_RDP:
					DiagRdpTls(o, ctx);
					break;
				case IDC_T_HTTP:
					DiagHttp(o, ctx);
					break;
				case IDC_T_IPCONFIG:
					DiagIpConfig(o, ctx);
					break;
				case IDC_T_CONNECTIONS:
					DiagConnections(o, ctx);
					break;
				case IDC_T_FULL:
					DiagFull(o, ctx);
					break;
				case IDC_T_SPEED:
					DiagSpeedTest(o, ctx);
					break;
				case IDC_T_BANDWIDTH:
					DiagBandwidth(o, ctx);
					break;
				case IDC_T_BWSERVER:
					DiagBandwidthServer(o, ctx);
					break;
			}
		}
		catch (const std::exception& e)
		{
			ctx.line(L"Internal error: " + Utf8ToW(e.what()));
		}
		if (ctx.cancelled())
			ctx.line(L"(stopped)");
		WSACleanup();
		PostMessageW(hwnd, WM_APP_DONE, 0, 0);
	});
}

void ToolDone(Page* pg)
{
	const int id = pg->runningTool;
	pg->running = false;
	pg->runningTool = 0;
	KillTimer(pg->hwnd, kAnimTimer);
	pg->status = (pg->cancel ? std::wstring(L"Stopped: ") : std::wstring(L"Done: ")) + ToolName(id);
	Refresh(pg);
}

void SaveOutput(Page* pg)
{
	wchar_t path[MAX_PATH * 2] = L"QuantaRDP-network-report.txt";
	OPENFILENAMEW ofn{ sizeof(ofn) };
	ofn.hwndOwner = GetAncestor(pg->hwnd, GA_ROOT);
	ofn.lpstrFilter = L"Text files (*.txt)\0*.txt\0All files (*.*)\0*.*\0";
	ofn.lpstrFile = path;
	ofn.nMaxFile = _countof(path);
	ofn.lpstrDefExt = L"txt";
	ofn.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
	if (!GetSaveFileNameW(&ofn))
		return;
	const int n = GetWindowTextLengthW(pg->output);
	std::wstring text((size_t)n + 1, L'\0');
	GetWindowTextW(pg->output, text.data(), n + 1);
	text.resize((size_t)n);
	const std::string utf8 = WToUtf8(text);
	std::ofstream f(path, std::ios::binary | std::ios::trunc);
	f.write("\xEF\xBB\xBF", 3);
	f.write(utf8.data(), (std::streamsize)utf8.size());
	if (!f)
		MessageBoxW(ofn.hwndOwner, L"Could not write the file.", L"QuantaRDP", MB_OK | MB_ICONERROR);
	else
		SetStatus(pg, L"Saved to " + std::wstring(path));
}

void CopyOutput(Page* pg)
{
	DWORD selStart = 0, selEnd = 0;
	SendMessageW(pg->output, EM_GETSEL, (WPARAM)&selStart, (LPARAM)&selEnd);
	if (selStart == selEnd)
		SendMessageW(pg->output, EM_SETSEL, 0, -1); // nothing selected: copy everything
	SendMessageW(pg->output, WM_COPY, 0, 0);
	if (selStart == selEnd)
		SendMessageW(pg->output, EM_SETSEL, selStart, selEnd);
	SetStatus(pg, L"Copied to the clipboard");
}

void Activate(Page* pg, const Hit& h)
{
	switch (h.kind)
	{
		case HitKind::Tool:
		case HitKind::Full:
			StartTool(pg, h.id);
			break;
		case HitKind::Options:
			pg->optionsOpen = !pg->optionsOpen;
			Refresh(pg);
			break;
		case HitKind::Toggle:
			pg->resolveNames = !pg->resolveNames;
			InvalidateRect(pg->hwnd, &h.rc, FALSE);
			break;
		case HitKind::Stop:
			pg->cancel = true;
			SetStatus(pg, L"Stopping\x2026");
			break;
		case HitKind::Copy:
			if (pg->hasOutput)
				CopyOutput(pg);
			break;
		case HitKind::Save:
			if (pg->hasOutput)
				SaveOutput(pg);
			break;
		case HitKind::Clear:
			if (pg->hasOutput && !pg->running)
			{
				SetWindowTextW(pg->output, L"");
				pg->hasOutput = false;
				pg->status.clear();
				Refresh(pg);
			}
			break;
	}
}

int HitTest(Page* pg, POINT pt)
{
	for (int i = 0; i < (int)pg->hits.size(); i++)
		if (PtInRect(&pg->hits[(size_t)i].rc, pt))
		{
			const Hit& h = pg->hits[(size_t)i];
			if (pg->running && (h.kind == HitKind::Tool || h.kind == HitKind::Full))
				return -1; // disabled while a tool runs
			if (!pg->hasOutput && (h.kind == HitKind::Copy || h.kind == HitKind::Save || h.kind == HitKind::Clear))
				return -1;
			return i;
		}
	return -1;
}

// Enter in any text box runs the full check; the boxes keep the key from dialog navigation.
LRESULT CALLBACK EditProc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR ref)
{
	HWND page = reinterpret_cast<HWND>(ref);
	if (msg == WM_GETDLGCODE && lp && reinterpret_cast<MSG*>(lp)->message == WM_KEYDOWN &&
	    reinterpret_cast<MSG*>(lp)->wParam == VK_RETURN)
		return DLGC_WANTALLKEYS | DefSubclassProc(wnd, msg, wp, lp);
	if (msg == WM_KEYDOWN && wp == VK_RETURN)
	{
		PostMessageW(page, WM_COMMAND, MAKEWPARAM(IDC_T_FULL, BN_CLICKED), 0);
		return 0;
	}
	if (msg == WM_CHAR && wp == L'\r')
		return 0;
	if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS)
		InvalidateRect(page, nullptr, FALSE);
	return DefSubclassProc(wnd, msg, wp, lp);
}

void CreateChildren(Page* pg)
{
	HINSTANCE inst = GetModuleHandleW(nullptr);
	pg->fields = {
		{ IDC_T_HOST, L"Host or URL", 0, false, false, false, L"Computer name, IP address, or https:// URL" },
		{ IDC_T_PORTS, L"Ports", 120, false, false, false, L"3389" },
		{ IDC_T_COUNT, L"Ping count", 96, true, false, true, L"4" },
		{ IDC_T_TIMEOUT, L"Timeout (ms)", 110, true, false, true, L"3000" },
		{ IDC_T_DNSTYPE, L"DNS record type", 130, true, true, false, nullptr },
		{ IDC_T_DNSSERVER, L"DNS server", 170, true, false, false, L"System resolver" },
		{ IDC_T_DURATION, L"Test duration (s)", 110, true, false, true, L"10" },
		{ IDC_T_UDPRATE, L"UDP rate (Mbps)", 110, true, false, true, L"50" },
		{ IDC_T_STREAMS, L"Speed test streams", 120, true, false, true, L"4" },
		{ IDC_T_BWPORT, L"Bandwidth port", 110, true, false, true, L"5201" },
	};
	for (auto& f : pg->fields)
	{
		if (f.combo)
		{
			f.hwnd = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL, 0, 0,
			                         10, 10, pg->hwnd, (HMENU)(INT_PTR)f.id, inst, nullptr);
			for (const wchar_t* ty : { L"Auto", L"A", L"AAAA", L"CNAME", L"MX", L"NS", L"PTR", L"SOA", L"SRV", L"TXT" })
				SendMessageW(f.hwnd, CB_ADDSTRING, 0, (LPARAM)ty);
			SendMessageW(f.hwnd, CB_SETCURSEL, 0, 0);
		}
		else
		{
			f.hwnd = CreateWindowExW(0, L"EDIT", L"",
			                         WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL | (f.number ? ES_NUMBER : 0), 0, 0, 10, 10,
			                         pg->hwnd, (HMENU)(INT_PTR)f.id, inst, nullptr);
			if (f.cue)
				SendMessageW(f.hwnd, EM_SETCUEBANNER, TRUE, (LPARAM)f.cue);
			SetWindowSubclass(f.hwnd, EditProc, 1, reinterpret_cast<DWORD_PTR>(pg->hwnd));
		}
	}
	SetField(pg, IDC_T_HOST, pg->settings.host);
	SetField(pg, IDC_T_PORTS, L"3389");
	SetField(pg, IDC_T_COUNT, L"4");
	SetField(pg, IDC_T_TIMEOUT, L"3000");
	SetField(pg, IDC_T_DURATION, L"10");
	SetField(pg, IDC_T_UDPRATE, L"50");
	SetField(pg, IDC_T_STREAMS, std::to_wstring(pg->settings.speedStreams));
	SetField(pg, IDC_T_BWPORT, std::to_wstring(pg->settings.bandwidthPort));

	pg->output = CreateWindowExW(0, L"EDIT", L"",
	                             WS_CHILD | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | ES_MULTILINE | ES_READONLY |
	                                 ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_NOHIDESEL,
	                             0, 0, 10, 10, pg->hwnd, (HMENU)(INT_PTR)IDC_T_OUTPUT, inst, nullptr);
	SendMessageW(pg->output, EM_SETLIMITTEXT, 8 * 1024 * 1024, 0);
	SendMessageW(pg->output, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(2, 2));
}

LRESULT CALLBACK PageProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	Page* pg = Get(hwnd);
	switch (msg)
	{
		case WM_NCCREATE:
		{
			pg = static_cast<Page*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(pg));
			pg->hwnd = hwnd;
			break;
		}
		case WM_CREATE:
			pg->dpi = WindowDpi(hwnd);
			CreateChildren(pg);
			CreateResources(pg);
			ApplyTheme(pg);
			Relayout(pg);
			if (pg->settings.startBandwidthServer)
				PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_T_BWSERVER, BN_CLICKED), 0);
			else if (pg->settings.runRdpCheck)
				PostMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_T_RDP, BN_CLICKED), 0);
			return 0;
		case WM_DPICHANGED_AFTERPARENT:
			pg->dpi = WindowDpi(hwnd);
			CreateResources(pg);
			Refresh(pg);
			return 0;
		case WM_APP_THEME:
			CreateResources(pg);
			ApplyTheme(pg);
			Refresh(pg);
			return 0;
		case WM_SIZE:
			Refresh(pg);
			return 0;
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hwnd, &ps);
			Paint(pg, dc);
			EndPaint(hwnd, &ps);
			return 0;
		}
		case WM_TIMER:
			if (wp == kAnimTimer)
			{
				RECT bar = { pg->panel.left, pg->header.bottom - S(pg, 4), pg->panel.right, pg->header.bottom + 1 };
				InvalidateRect(hwnd, &bar, FALSE);
			}
			return 0;
		case WM_CTLCOLOREDIT:
		case WM_CTLCOLORLISTBOX:
		{
			HDC dc = (HDC)wp;
			SetTextColor(dc, Pal().text);
			SetBkColor(dc, Pal().control);
			return (LRESULT)pg->controlBrush;
		}
		case WM_CTLCOLORSTATIC: // the read-only console
		{
			HDC dc = (HDC)wp;
			SetTextColor(dc, Pal().text);
			SetBkColor(dc, Pal().card);
			return (LRESULT)pg->consoleBrush;
		}
		case WM_MOUSEMOVE:
		{
			if (!pg->tracking)
			{
				TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
				pg->tracking = TrackMouseEvent(&tme) != FALSE;
			}
			const int hot = HitTest(pg, { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			if (hot != pg->hot)
			{
				pg->hot = hot;
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			return 0;
		}
		case WM_SETCURSOR:
			if (LOWORD(lp) == HTCLIENT && (HWND)wp == hwnd)
			{
				SetCursor(LoadCursorW(nullptr, pg->hot >= 0 ? IDC_HAND : IDC_ARROW));
				return TRUE;
			}
			break;
		case WM_MOUSELEAVE:
			pg->tracking = false;
			pg->hot = -1;
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		case WM_LBUTTONDOWN:
			pg->pressed = HitTest(pg, { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			if (pg->pressed >= 0)
			{
				SetCapture(hwnd);
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			return 0;
		case WM_LBUTTONUP:
		{
			ReleaseCapture();
			const int idx = HitTest(pg, { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			const int pressed = pg->pressed;
			pg->pressed = -1;
			InvalidateRect(hwnd, nullptr, FALSE);
			if (idx >= 0 && idx == pressed)
			{
				const Hit h = pg->hits[(size_t)idx];
				Activate(pg, h);
			}
			return 0;
		}
		case WM_COMMAND:
		{
			const int id = LOWORD(wp);
			if ((id >= IDC_T_FIRST && id <= IDC_T_LAST) && (HIWORD(wp) == BN_CLICKED))
			{
				StartTool(pg, id);
				return 0;
			}
			if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)
				InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		}
		case WM_APP_LINE:
		{
			auto* s = reinterpret_cast<std::wstring*>(lp);
			Append(pg, *s);
			delete s;
			return 0;
		}
		case WM_APP_DONE:
			ToolDone(pg);
			return 0;
		case WM_DESTROY:
			pg->cancel = true;
			if (pg->worker.joinable())
				pg->worker.join(); // probes are bounded by their timeouts
			{
				// PeekMessage returns WM_QUIT whatever the filter: the frame posts it before its
				// children are destroyed, so put it back and stop.
				MSG m;
				while (PeekMessageW(&m, hwnd, WM_APP_LINE, WM_APP_LINE, PM_REMOVE))
				{
					if (m.message == WM_QUIT)
					{
						PostQuitMessage(static_cast<int>(m.wParam));
						break;
					}
					delete reinterpret_cast<std::wstring*>(m.lParam);
				}
			}
			KillTimer(hwnd, kAnimTimer);
			DeleteResources(pg);
			return 0;
		case WM_NCDESTROY:
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
			delete pg;
			return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace

HWND CreateToolsPage(HWND parent, const ToolsSettings& settings, bool standalone)
{
	HINSTANCE inst = GetModuleHandleW(nullptr);
	static const ATOM atom = [inst]() {
		WNDCLASSEXW wc{ sizeof(wc) };
		wc.lpfnWndProc = PageProc;
		wc.hInstance = inst;
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		wc.lpszClassName = kClass;
		return RegisterClassExW(&wc);
	}();
	(void)atom;
	auto* pg = new Page;
	pg->settings = settings;
	pg->standalone = standalone;
	HWND hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, kClass, L"Network tools", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 10, 10,
	                            parent, nullptr, inst, pg);
	if (!hwnd)
		delete pg;
	return hwnd;
}

void ToolsPageRunCheck(HWND page, const std::wstring& host)
{
	Page* pg = page ? Get(page) : nullptr;
	if (!pg || pg->running)
		return;
	SetField(pg, IDC_T_HOST, host);
	StartTool(pg, IDC_T_RDP);
}

void ToolsPageThemeChanged(HWND page)
{
	if (page)
		SendMessageW(page, WM_APP_THEME, 0, 0);
}

void ToolsPageFocus(HWND page)
{
	Page* pg = page ? Get(page) : nullptr;
	if (Field* f = pg ? FindField(pg, IDC_T_HOST) : nullptr)
	{
		SetFocus(f->hwnd);
		SendMessageW(f->hwnd, EM_SETSEL, 0, -1);
	}
}
