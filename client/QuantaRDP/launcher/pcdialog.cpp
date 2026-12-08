// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#include "pcdialog.hpp"

#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <string>
#include <vector>

#include "classic.hpp"
#include "resource.h"
#include "theme.hpp"

namespace
{
const wchar_t* const kClass = L"QuantaRDP.PcDialog";
const wchar_t* const kRegKey = L"Software\\" DYBER_VENDOR L"\\" DYBER_PRODUCT;

enum Ids
{
	IdHost = 300,
	IdName,
	IdUser,
	IdGateway,
	IdPqc,
	IdDisplay,
	BtnSave = IDOK,
	BtnCancel = IDCANCEL,
	BtnMore = 310
};

struct Field
{
	const wchar_t* label;
	const wchar_t* hint; // below the control
	int id;
	HWND ctl = nullptr;
	RECT labelRc{};
	RECT boxRc{}; // painted text-box frame around a borderless edit
	bool combo = false;
};

struct Button
{
	int id;
	const wchar_t* text;
	bool accent;
	RECT rc{};
};

struct Dlg
{
	HINSTANCE inst = nullptr;
	HWND hwnd = nullptr;
	HWND owner = nullptr;
	UINT dpi = 96;
	HFONT title = nullptr, body = nullptr, caption = nullptr, icon = nullptr;
	HBRUSH controlBrush = nullptr, windowBrush = nullptr;
	std::vector<Field> fields;
	std::vector<Button> buttons;
	int hot = -1, pressed = -1;
	bool tracking = false;
	SavedPc* pc = nullptr;
	bool isNew = false;
	bool saved = false;
	bool done = false;
	std::wstring error;
};
Dlg d;

int S(int v)
{
	return Scale(v, d.dpi);
}

std::wstring GetText(HWND w)
{
	const int n = GetWindowTextLengthW(w);
	std::wstring s((size_t)n + 1, L'\0');
	GetWindowTextW(w, s.data(), n + 1);
	s.resize((size_t)n);
	// trim
	const auto b = s.find_first_not_of(L" \t");
	if (b == std::wstring::npos)
		return {};
	const auto e = s.find_last_not_of(L" \t");
	return s.substr(b, e - b + 1);
}

HWND Ctl(int id)
{
	for (auto& f : d.fields)
		if (f.id == id)
			return f.ctl;
	return nullptr;
}

void ProfileToFields(const Profile& p)
{
	SetWindowTextW(Ctl(IdHost), p.host.c_str());
	SetWindowTextW(Ctl(IdName), p.displayName.c_str());
	SetWindowTextW(Ctl(IdUser), p.user.c_str());
	SetWindowTextW(Ctl(IdGateway), p.gatewayMode == GatewayMode::None ? L"" : p.gatewayHost.c_str());
	SendMessageW(Ctl(IdPqc), CB_SETCURSEL, (WPARAM)p.pqc, 0);
	SendMessageW(Ctl(IdDisplay), CB_SETCURSEL, p.multimon ? 1 : p.fullScreen ? 0 : 2, 0);
}

bool FieldsToProfile(Profile& p)
{
	p.host = GetText(Ctl(IdHost));
	if (p.host.empty())
	{
		d.error = L"Enter the name or IP address of the PC.";
		SetFocus(Ctl(IdHost));
		InvalidateRect(d.hwnd, nullptr, FALSE);
		return false;
	}
	d.error.clear();
	p.displayName = GetText(Ctl(IdName));
	p.user = GetText(Ctl(IdUser));
	const std::wstring gw = GetText(Ctl(IdGateway));
	if (gw.empty())
		p.gatewayMode = GatewayMode::None;
	else
	{
		if (p.gatewayMode == GatewayMode::None)
			p.gatewayMode = GatewayMode::Always;
		p.gatewayHost = gw;
	}
	if (!AppPolicy().lockPqc)
		p.pqc = (PqcPolicy)std::max<LRESULT>(0, SendMessageW(Ctl(IdPqc), CB_GETCURSEL, 0, 0));
	switch (SendMessageW(Ctl(IdDisplay), CB_GETCURSEL, 0, 0))
	{
		case 1:
			p.fullScreen = true;
			p.multimon = true;
			break;
		case 2:
			p.fullScreen = false;
			p.multimon = false;
			p.dynamicResolution = true;
			break;
		default:
			p.fullScreen = true;
			p.multimon = false;
			break;
	}
	AppPolicy().enforce(p);
	return true;
}

bool Save()
{
	Profile p = d.pc->profile;
	if (!FieldsToProfile(p))
		return false;
	std::wstring path = d.pc->path;
	if (path.empty())
		path = NewPcPath(p.displayName.empty() ? p.host : p.displayName);
	std::wstring err;
	if (!SaveRdpFile(path, p, err))
	{
		d.error = err;
		InvalidateRect(d.hwnd, nullptr, FALSE);
		return false;
	}
	d.pc->path = path;
	d.pc->profile = p;
	d.saved = true;
	return true;
}

void CreateFonts()
{
	for (HFONT* f : { &d.title, &d.body, &d.caption, &d.icon })
		if (*f)
			DeleteObject(*f);
	d.title = MakeFont(16, FW_SEMIBOLD, d.dpi, true);
	d.body = MakeFont(10, FW_NORMAL, d.dpi);
	d.caption = MakeFont(9, FW_NORMAL, d.dpi);
	d.icon = MakeIconFont(16, d.dpi);
	for (auto& f : d.fields)
		SendMessageW(f.ctl, WM_SETFONT, (WPARAM)d.body, TRUE);
}

void Layout()
{
	RECT client;
	GetClientRect(d.hwnd, &client);
	const int left = S(28), right = client.right - S(28);
	int y = S(84);
	for (auto& f : d.fields)
	{
		f.labelRc = { left, y, right, y + S(20) };
		y += S(22);
		f.boxRc = { left, y, right, y + S(32) };
		if (f.combo)
			SetWindowPos(f.ctl, nullptr, left, y, right - left, S(300), SWP_NOZORDER | SWP_NOACTIVATE);
		else
		{
			// Borderless edit, vertically centred inside the painted box.
			TEXTMETRICW tm{};
			HDC mdc = GetDC(d.hwnd);
			HGDIOBJ old = SelectObject(mdc, d.body);
			GetTextMetricsW(mdc, &tm);
			SelectObject(mdc, old);
			ReleaseDC(d.hwnd, mdc);
			const int eh = tm.tmHeight + S(2);
			SetWindowPos(f.ctl, nullptr, left + S(11), y + (S(32) - eh) / 2, right - left - S(22), eh,
			             SWP_NOZORDER | SWP_NOACTIVATE);
		}
		y += S(32) + (f.hint ? S(22) : S(4)) + S(10);
	}
	const int by = client.bottom - S(24) - S(32);
	const int bw = S(108);
	for (auto& b : d.buttons)
	{
		if (b.id == BtnMore)
			b.rc = { left, by, left + S(150), by + S(32) };
		else if (b.id == BtnSave)
			b.rc = { right - 2 * bw - S(8), by, right - bw - S(8), by + S(32) };
		else
			b.rc = { right - bw, by, right, by + S(32) };
	}
}

void Paint(HDC target)
{
	RECT client;
	GetClientRect(d.hwnd, &client);
	HDC dc = CreateCompatibleDC(target);
	HBITMAP bmp = CreateCompatibleBitmap(target, client.right, client.bottom);
	HGDIOBJ oldBmp = SelectObject(dc, bmp);
	const Palette& p = Pal();
	FillRect(dc, &client, d.windowBrush);

	// Header
	const wchar_t g[2] = { Glyph::Devices, 0 };
	RECT gr = { S(28), S(22), S(28) + S(32), S(22) + S(36) };
	Text(dc, d.icon, p.accent, gr, g, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	RECT tr = { S(72), S(22), client.right - S(28), S(22) + S(36) };
	Text(dc, d.title, p.text, tr, d.isNew ? L"Add PC" : L"Edit PC", DT_LEFT | DT_VCENTER | DT_SINGLELINE);

	const HWND focus = GetFocus();
	for (const auto& f : d.fields)
	{
		Text(dc, d.body, p.text, f.labelRc, f.label, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		if (!f.combo)
		{
			const bool focused = focus == f.ctl;
			FillRoundStroke(dc, f.boxRc, S(4), p.control, p.border);
			if (focused)
			{
				// Fluent text boxes show an accent underline while focused.
				RECT ul = { f.boxRc.left + S(1), f.boxRc.bottom - S(2), f.boxRc.right - S(1), f.boxRc.bottom };
				HBRUSH ab = CreateSolidBrush(p.accent);
				FillRect(dc, &ul, ab);
				DeleteObject(ab);
			}
		}
		if (f.hint)
		{
			RECT cr;
			GetWindowRect(f.ctl, &cr);
			MapWindowPoints(nullptr, d.hwnd, (POINT*)&cr, 2);
			const int top = f.combo ? cr.top : f.boxRc.top;
			const int ctlH = f.combo ? (cr.bottom - cr.top) : S(32);
			RECT hr = { f.labelRc.left, top + ctlH + S(2), f.labelRc.right, top + ctlH + S(22) };
			const bool err = f.id == IdHost && !d.error.empty();
			Text(dc, d.caption, err ? p.bad : p.text2, hr, err ? d.error : std::wstring(f.hint),
			     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
		}
	}

	// Footer band and buttons
	RECT foot = { 0, client.bottom - S(80), client.right, client.bottom };
	HBRUSH fb = CreateSolidBrush(p.dark ? RGB(0x20, 0x20, 0x20) : RGB(0xF3, 0xF3, 0xF3));
	FillRect(dc, &foot, fb);
	DeleteObject(fb);
	for (int i = 0; i < (int)d.buttons.size(); i++)
	{
		const auto& b = d.buttons[(size_t)i];
		const bool hot = d.hot == i, down = d.pressed == i;
		if (b.accent)
			FillRound(dc, b.rc, S(4), down ? Blend(p.accent, p.window, 40) : hot ? p.accentHover : p.accent);
		else
			FillRoundStroke(dc, b.rc, S(4), down ? p.subtle : hot ? p.controlHover : p.control, p.border);
		Text(dc, d.body, b.accent ? p.accentText : p.text, b.rc, b.text, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
	}

	BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
	SelectObject(dc, oldBmp);
	DeleteObject(bmp);
	DeleteDC(dc);
}

int HitTest(POINT pt)
{
	for (int i = 0; i < (int)d.buttons.size(); i++)
		if (PtInRect(&d.buttons[(size_t)i].rc, pt))
			return i;
	return -1;
}

void Close(bool)
{
	d.done = true;
}

void OnButton(int id)
{
	switch (id)
	{
		case BtnSave:
			if (Save())
				Close(true);
			break;
		case BtnCancel:
			Close(false);
			break;
		case BtnMore:
		{
			// Save what is entered, then edit every setting in the Remote Desktop Connection dialog.
			if (!Save())
				break;
			d.isNew = false;
			Profile out;
			if (RunClassicDialog(d.hwnd, d.pc->profile, d.pc->path, out) == ClassicResult::Saved)
			{
				std::wstring err;
				Profile reloaded;
				if (LoadRdpFile(d.pc->path, reloaded, err))
					d.pc->profile = reloaded;
				ProfileToFields(d.pc->profile);
			}
			InvalidateRect(d.hwnd, nullptr, FALSE);
			break;
		}
	}
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
		case WM_CREATE:
		{
			d.hwnd = hwnd;
			d.dpi = WindowDpi(hwnd);
			d.fields = { { L"PC name", L"Computer name or IP address; add :port if it is not 3389.", IdHost },
				         { L"Display name", L"Shown on the card. Optional.", IdName },
				         { L"User account", L"Leave empty to be asked when you connect.", IdUser },
				         { L"Gateway", L"RD Gateway server, if the PC is reached through one.", IdGateway },
				         { L"PQC Mode", AppPolicy().lockPqc ? L"Set by your administrator."
				                                            : L"Preferred: ML-KEM hybrid key exchange when available.",
				           IdPqc },
				         { L"Display", nullptr, IdDisplay } };
			for (auto& f : d.fields)
			{
				const bool combo = f.combo = f.id == IdPqc || f.id == IdDisplay;
				f.ctl = CreateWindowExW(0, combo ? WC_COMBOBOXW : L"EDIT", L"",
				                        WS_CHILD | WS_VISIBLE | WS_TABSTOP |
				                            (combo ? (CBS_DROPDOWNLIST | WS_VSCROLL) : ES_AUTOHSCROLL),
				                        0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)f.id, d.inst, nullptr);
				ApplyControlTheme(f.ctl);
			}
			SendMessageW(Ctl(IdName), EM_SETCUEBANNER, TRUE, (LPARAM)L"Same as PC name");
			SendMessageW(Ctl(IdUser), EM_SETCUEBANNER, TRUE, (LPARAM)L"Ask when required");
			SendMessageW(Ctl(IdGateway), EM_SETCUEBANNER, TRUE, (LPARAM)L"None");
			SendMessageW(Ctl(IdHost), EM_SETCUEBANNER, TRUE, (LPARAM)L"e.g. pc01.contoso.com");
			for (const wchar_t* t : { L"Preferred (recommended)", L"Required", L"Off (classical only)" })
				SendMessageW(Ctl(IdPqc), CB_ADDSTRING, 0, (LPARAM)t);
			for (const wchar_t* t : { L"Full screen", L"Full screen, all monitors", L"Window" })
				SendMessageW(Ctl(IdDisplay), CB_ADDSTRING, 0, (LPARAM)t);
			EnableWindow(Ctl(IdPqc), !AppPolicy().lockPqc);
			d.buttons = { { BtnMore, L"More settings...", false }, { BtnSave, L"Save", true }, { BtnCancel, L"Cancel", false } };
			d.controlBrush = CreateSolidBrush(Pal().control);
			d.windowBrush = CreateSolidBrush(Pal().dark ? RGB(0x2B, 0x2B, 0x2B) : RGB(0xFF, 0xFF, 0xFF));
			CreateFonts();
			ApplyWindowTheme(hwnd);
			const COLORREF caption = Pal().dark ? RGB(0x2B, 0x2B, 0x2B) : RGB(0xFF, 0xFF, 0xFF);
			DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
			ProfileToFields(d.pc->profile);
			Layout();
			return 0;
		}
		case WM_DPICHANGED:
		{
			d.dpi = HIWORD(wp);
			const RECT* r = (const RECT*)lp;
			SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
			CreateFonts();
			Layout();
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		}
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
			return (LRESULT)d.controlBrush;
		}
		case WM_MOUSEMOVE:
		{
			if (!d.tracking)
			{
				TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
				d.tracking = TrackMouseEvent(&tme) != FALSE;
			}
			const int hot = HitTest({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			if (hot != d.hot)
			{
				d.hot = hot;
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			return 0;
		}
		case WM_MOUSELEAVE:
			d.tracking = false;
			d.hot = -1;
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		case WM_LBUTTONDOWN:
			d.pressed = HitTest({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			SetCapture(hwnd);
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		case WM_LBUTTONUP:
		{
			ReleaseCapture();
			const int i = HitTest({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			const int pressed = d.pressed;
			d.pressed = -1;
			InvalidateRect(hwnd, nullptr, FALSE);
			if (i >= 0 && i == pressed)
				OnButton(d.buttons[(size_t)i].id);
			return 0;
		}
		case WM_COMMAND:
			if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)
			{
				OnButton(LOWORD(wp));
				return 0;
			}
			if (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)
			{
				InvalidateRect(hwnd, nullptr, FALSE);
				break;
			}
			if (LOWORD(wp) == IdHost && HIWORD(wp) == EN_CHANGE && !d.error.empty())
			{
				d.error.clear();
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			break;
		case WM_CLOSE:
			Close(false);
			return 0;
		case WM_DESTROY:
			for (HFONT* f : { &d.title, &d.body, &d.caption, &d.icon })
				if (*f)
				{
					DeleteObject(*f);
					*f = nullptr;
				}
			for (HBRUSH* b : { &d.controlBrush, &d.windowBrush })
				if (*b)
				{
					DeleteObject(*b);
					*b = nullptr;
				}
			return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace

PqcPolicy UserDefaultPqc()
{
	const Policy& pol = AppPolicy();
	if (pol.lockPqc)
		return pol.defaults.pqc;
	DWORD v = 0, size = sizeof(v);
	if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"DefaultPqc", RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS &&
	    v <= 2)
		return (PqcPolicy)v;
	return pol.defaults.pqc;
}

void SaveUserDefaultPqc(PqcPolicy p)
{
	HKEY key = nullptr;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) ==
	    ERROR_SUCCESS)
	{
		const DWORD v = (DWORD)p;
		RegSetValueExW(key, L"DefaultPqc", 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
		RegCloseKey(key);
	}
}

bool RunPcDialog(HWND owner, SavedPc& pc, bool isNew)
{
	d = Dlg{};
	d.inst = (HINSTANCE)GetWindowLongPtrW(owner, GWLP_HINSTANCE);
	d.owner = owner;
	d.pc = &pc;
	d.isNew = isNew;

	static bool registered = false;
	if (!registered)
	{
		WNDCLASSEXW wc{ sizeof(wc) };
		wc.lpfnWndProc = WndProc;
		wc.hInstance = d.inst;
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		wc.lpszClassName = kClass;
		RegisterClassExW(&wc);
		registered = true;
	}

	const UINT dpi = WindowDpi(owner);
	RECT orc;
	GetWindowRect(owner, &orc);
	RECT wr = { 0, 0, Scale(520, dpi), Scale(700, dpi) };
	AdjustWindowRectExForDpi(&wr, WS_CAPTION | WS_SYSMENU, FALSE, WS_EX_DLGMODALFRAME, dpi);
	const int w = wr.right - wr.left, hh = wr.bottom - wr.top;
	const int x = orc.left + ((orc.right - orc.left) - w) / 2, y = orc.top + std::max(0L, ((orc.bottom - orc.top) - hh) / 2);

	EnableWindow(owner, FALSE);
	HWND hwnd = CreateWindowExW(WS_EX_DLGMODALFRAME, kClass, isNew ? L"Add PC" : L"Edit PC",
	                            WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_CLIPCHILDREN, x, y, w, hh, owner, nullptr,
	                            d.inst, nullptr);
	if (!hwnd)
	{
		EnableWindow(owner, TRUE);
		return false;
	}
	ShowWindow(hwnd, SW_SHOW);
	SetFocus(Ctl(IdHost));

	MSG msg;
	while (!d.done && GetMessageW(&msg, nullptr, 0, 0))
	{
		if (IsDialogMessageW(hwnd, &msg))
			continue;
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	EnableWindow(owner, TRUE);
	SetActiveWindow(owner);
	DestroyWindow(hwnd);
	return d.saved;
}
