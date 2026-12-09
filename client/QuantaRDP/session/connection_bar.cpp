// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
//
// Connection bar of full-screen sessions (see connection_bar.h). A borderless popup owned by the
// session window: owned windows stay above their owner without being topmost over other apps.
// It never takes the focus (WS_EX_NOACTIVATE), so keystrokes keep going to the session.

#include "connection_bar.h"

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <windowsx.h>

#include <algorithm>
#include <string>

#include "theme.hpp"

namespace
{
const wchar_t* const kClass = L"QuantaRDP.ConnectionBar";
const wchar_t* const kRegKey = L"Software\\" DYBER_VENDOR L"\\" DYBER_PRODUCT;
constexpr int kWidth = 440; // DIP
constexpr int kHeight = 36;
constexpr UINT_PTR kPollTimer = 1;
constexpr UINT_PTR kSlideTimer = 2;
constexpr ULONGLONG kSlideMs = 140;
constexpr ULONGLONG kLingerMs = 1200;   // unpinned: stays this long after the mouse leaves
constexpr ULONGLONG kIntroMs = 3000;    // unpinned: shown this long on entering full screen

enum Button
{
	BtnPin,
	BtnMinimize,
	BtnRestore,
	BtnDisconnect,
	BtnCount,
	BtnInfo = BtnCount // the name / key exchange area (tooltip only)
};

struct Bar
{
	HWND hwnd = nullptr;
	HWND owner = nullptr;
	HWND tip = nullptr;
	QuantaBarCallbacks cb{};
	bool graphics = false;
	bool fullscreen = false;
	bool pinned = true;
	bool shown = false;   // logically shown (sliding in or in place)
	double pos = 0.0;     // 0 hidden above the screen .. 1 in place
	double slideFrom = 0.0;
	ULONGLONG slideStart = 0;
	ULONGLONG hideAt = 0; // unpinned: when to slide away
	int hot = -1;
	int down = -1;
	bool tracking = false;
	std::wstring name;
	std::wstring group;
	std::wstring protocol;
	std::wstring tipText[BtnCount + 1];
	RECT monitor{};
	UINT dpi = 96;
	HFONT font = nullptr;
	HFONT bold = nullptr;
	HFONT icons = nullptr;
};
Bar g;

int S(int v)
{
	return Scale(v, g.dpi);
}

std::wstring Widen(const char* s)
{
	if (!s || !*s)
		return {};
	const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
	std::wstring w(n > 0 ? n - 1 : 0, L'\0');
	if (n > 1)
		MultiByteToWideChar(CP_UTF8, 0, s, -1, w.data(), n);
	return w;
}

std::wstring EnvW(const wchar_t* name)
{
	wchar_t buf[256] = {};
	const DWORD n = GetEnvironmentVariableW(name, buf, ARRAYSIZE(buf));
	return (n > 0 && n < ARRAYSIZE(buf)) ? std::wstring(buf, n) : std::wstring();
}

bool LoadPinned()
{
	DWORD v = 1, size = sizeof(v);
	RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"ConnectionBarPinned", RRF_RT_REG_DWORD, nullptr, &v, &size);
	return v != 0;
}

void SavePinned(bool pinned)
{
	HKEY key = nullptr;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) !=
	    ERROR_SUCCESS)
		return;
	const DWORD v = pinned ? 1 : 0;
	RegSetValueExW(key, L"ConnectionBarPinned", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&v), sizeof(v));
	RegCloseKey(key);
}

bool PostQuantum()
{
	return g.group.find(L"MLKEM") != std::wstring::npos || g.group.find(L"mlkem") != std::wstring::npos;
}

std::wstring SecurityText()
{
	if (g.group.empty())
		return {};
	return PostQuantum() ? L"Post-quantum" : L"Classical";
}

/* ---- geometry ---- */

RECT ClientRect()
{
	return { 0, 0, S(kWidth), S(kHeight) };
}

RECT ButtonRect(int b)
{
	const RECT c = ClientRect();
	const int w = S(44);
	switch (b)
	{
		case BtnPin:
			return { S(2), 0, S(2) + S(40), c.bottom };
		case BtnMinimize:
			return { c.right - 3 * w - S(2), 0, c.right - 2 * w - S(2), c.bottom };
		case BtnRestore:
			return { c.right - 2 * w - S(2), 0, c.right - w - S(2), c.bottom };
		case BtnDisconnect:
			return { c.right - w - S(2), 0, c.right - S(2), c.bottom };
		default:
			return { S(2) + S(40), 0, c.right - 3 * w - S(2), c.bottom }; // BtnInfo
	}
}

int HitTest(POINT pt)
{
	for (int b = 0; b < BtnCount; b++)
	{
		const RECT r = ButtonRect(b);
		if (PtInRect(&r, pt))
			return b;
	}
	return -1;
}

/* Where the bar goes: top centre of the session's display; pos slides it up out of sight. */
void Place()
{
	if (!g.hwnd)
		return;
	const int w = S(kWidth), h = S(kHeight);
	const int x = g.monitor.left + ((g.monitor.right - g.monitor.left) - w) / 2;
	const int y = g.monitor.top - h + static_cast<int>(h * g.pos + 0.5);
	SetWindowPos(g.hwnd, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
}

/* ---- resources ---- */

void UpdateTips()
{
	if (!g.tip)
		return;
	g.tipText[BtnPin] = g.pinned ? L"Unpin the connection bar" : L"Pin the connection bar";
	g.tipText[BtnMinimize] = L"Minimize (Right Shift+M)";
	g.tipText[BtnRestore] = L"Leave full screen (Right Shift+Enter)";
	g.tipText[BtnDisconnect] = L"Disconnect (Right Shift+D)";
	if (g.group.empty())
		g.tipText[BtnInfo] = g.name;
	else
		g.tipText[BtnInfo] = g.name + L"\r\nKey exchange: " + g.group +
		                     (PostQuantum() ? L" (post-quantum hybrid, ML-KEM)" : L" (classical, not post-quantum)") +
		                     (g.protocol.empty() ? L"" : L"\r\n" + g.protocol);
	for (int b = 0; b <= BtnInfo; b++)
	{
		TTTOOLINFOW ti{ sizeof(ti) };
		ti.hwnd = g.hwnd;
		ti.uId = static_cast<UINT_PTR>(b);
		ti.rect = ButtonRect(b);
		ti.lpszText = g.tipText[b].data();
		SendMessageW(g.tip, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&ti));
		SendMessageW(g.tip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&ti));
	}
}

void CreateTips()
{
	g.tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0,
	                        0, g.hwnd, nullptr, GetModuleHandleW(nullptr), nullptr);
	if (!g.tip)
		return;
	SendMessageW(g.tip, TTM_SETMAXTIPWIDTH, 0, S(420));
	for (int b = 0; b <= BtnInfo; b++)
	{
		TTTOOLINFOW ti{ sizeof(ti) };
		ti.uFlags = TTF_SUBCLASS;
		ti.hwnd = g.hwnd;
		ti.uId = static_cast<UINT_PTR>(b);
		ti.rect = ButtonRect(b);
		ti.lpszText = const_cast<wchar_t*>(L"");
		SendMessageW(g.tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&ti));
	}
	UpdateTips();
}

void MakeFonts()
{
	for (HFONT* f : { &g.font, &g.bold, &g.icons })
	{
		if (*f)
			DeleteObject(*f);
		*f = nullptr;
	}
	g.font = MakeFont(9, FW_NORMAL, g.dpi);
	g.bold = MakeFont(10, FW_SEMIBOLD, g.dpi);
	g.icons = MakeIconFont(10, g.dpi);
}

/* ---- painting ---- */

void DrawGlyph(HDC dc, const RECT& rc, wchar_t glyph, COLORREF color)
{
	Text(dc, g.icons, color, rc, std::wstring(1, glyph), DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void Paint(HDC dc)
{
	const Palette& p = Pal();
	const RECT c = ClientRect();
	HBRUSH bg = CreateSolidBrush(p.card);
	FillRect(dc, &c, bg);
	DeleteObject(bg);
	// a hairline under the bar, and the accent along its top edge
	RECT line = { c.left, c.bottom - 1, c.right, c.bottom };
	HBRUSH border = CreateSolidBrush(p.border);
	FillRect(dc, &line, border);
	DeleteObject(border);
	RECT top = { c.left, 0, c.right, S(2) };
	HBRUSH accent = CreateSolidBrush(p.accent);
	FillRect(dc, &top, accent);
	DeleteObject(accent);

	for (int b = 0; b < BtnCount; b++)
	{
		RECT r = ButtonRect(b);
		const bool hot = g.hot == b, down = g.down == b && hot;
		COLORREF glyphColor = p.text;
		if (b == BtnDisconnect && hot)
		{
			RECT f = r;
			InflateRect(&f, -S(3), -S(5));
			FillRound(dc, f, S(4), down ? RGB(0xA3, 0x26, 0x1A) : RGB(0xC4, 0x2B, 0x1C));
			glyphColor = RGB(0xFF, 0xFF, 0xFF);
		}
		else if (hot)
		{
			RECT f = r;
			InflateRect(&f, -S(3), -S(5));
			FillRound(dc, f, S(4), down ? p.subtle : p.controlHover);
		}
		wchar_t glyph = Glyph::Pin;
		switch (b)
		{
			case BtnPin:
				glyph = g.pinned ? Glyph::Pinned : Glyph::Pin;
				if (g.pinned && !hot)
					glyphColor = p.accent;
				break;
			case BtnMinimize:
				glyph = Glyph::Minimize;
				break;
			case BtnRestore:
				glyph = Glyph::BackToWindow;
				break;
			default:
				glyph = Glyph::Close;
				break;
		}
		DrawGlyph(dc, r, glyph, glyphColor);
	}

	// centre: [shield] NAME · Post-quantum
	const RECT area = ButtonRect(BtnInfo);
	const std::wstring sec = SecurityText();
	const wchar_t secGlyph = sec.empty() ? Glyph::Lock : (PostQuantum() ? Glyph::Shield : Glyph::Warning);
	const COLORREF secColor = sec.empty() ? p.text2 : (PostQuantum() ? p.good : p.warn);
	const std::wstring dot = sec.empty() ? L"" : L"  \x00B7  ";
	const int gw = S(18), gap = S(8);
	const int maxName = (area.right - area.left) - gw - gap - S(16) - TextSize(dc, g.font, dot + sec).cx;
	const int nameW = std::min<int>(TextSize(dc, g.bold, g.name).cx, std::max(maxName, S(40)));
	const int total = gw + gap + nameW + TextSize(dc, g.font, dot + sec).cx;
	int x = area.left + ((area.right - area.left) - total) / 2;
	DrawGlyph(dc, { x, 0, x + gw, c.bottom }, secGlyph, secColor);
	x += gw + gap;
	Text(dc, g.bold, p.text, { x, 0, x + nameW, c.bottom }, g.name,
	     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
	x += nameW;
	if (!sec.empty())
	{
		const int dw = TextSize(dc, g.font, dot).cx;
		Text(dc, g.font, p.text3, { x, 0, x + dw, c.bottom }, dot, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
		x += dw;
		Text(dc, g.font, secColor, { x, 0, area.right, c.bottom }, sec,
		     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
	}
}

/* ---- showing and hiding ---- */

void Slide(bool show)
{
	if (show == g.shown && (g.pos == (show ? 1.0 : 0.0) || GetTickCount64() - g.slideStart < kSlideMs))
		return;
	g.shown = show;
	g.slideFrom = g.pos;
	g.slideStart = GetTickCount64();
	if (show)
	{
		Place();
		ShowWindow(g.hwnd, SW_SHOWNOACTIVATE);
	}
	SetTimer(g.hwnd, kSlideTimer, 10, nullptr);
}

void HideNow()
{
	g.shown = false;
	g.pos = 0.0;
	KillTimer(g.hwnd, kSlideTimer);
	if (g.hot >= 0 || g.down >= 0)
	{
		g.hot = g.down = -1;
		if (GetCapture() == g.hwnd)
			ReleaseCapture();
	}
	ShowWindow(g.hwnd, SW_HIDE);
	if (g.tip)
		SendMessageW(g.tip, TTM_POP, 0, 0);
}

bool SessionInFront()
{
	HWND fg = GetForegroundWindow();
	DWORD pid = 0;
	GetWindowThreadProcessId(fg, &pid);
	return fg && pid == GetCurrentProcessId();
}

void Poll()
{
	if (!g.fullscreen || !g.owner || !IsWindow(g.owner) || IsIconic(g.owner) || !IsWindowVisible(g.owner) ||
	    !SessionInFront())
	{
		if (IsWindowVisible(g.hwnd))
			HideNow();
		return;
	}
	const ULONGLONG now = GetTickCount64();
	if (g.pinned)
	{
		Slide(true);
		return;
	}
	POINT pt{};
	GetCursorPos(&pt);
	RECT wr{};
	GetWindowRect(g.hwnd, &wr);
	const int reach = S(40);
	const bool atEdge = pt.y <= g.monitor.top + 1 && pt.y >= g.monitor.top - 1 && pt.x >= wr.left - reach &&
	                    pt.x < wr.right + reach;
	const bool over = IsWindowVisible(g.hwnd) && PtInRect(&wr, pt);
	if (atEdge || over || g.down >= 0)
	{
		g.hideAt = now + kLingerMs;
		Slide(true);
	}
	else if (g.shown && now >= g.hideAt)
		Slide(false);
}

void Act(int b)
{
	switch (b)
	{
		case BtnPin:
			g.pinned = !g.pinned;
			SavePinned(g.pinned);
			g.hideAt = GetTickCount64() + kLingerMs;
			UpdateTips();
			InvalidateRect(g.hwnd, nullptr, FALSE);
			break;
		case BtnMinimize:
			if (g.cb.minimize)
				g.cb.minimize(g.cb.user);
			break;
		case BtnRestore:
			if (g.cb.restore)
				g.cb.restore(g.cb.user);
			break;
		case BtnDisconnect:
			if (g.cb.disconnect)
				g.cb.disconnect(g.cb.user);
			break;
		default:
			break;
	}
}

LRESULT CALLBACK BarProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
		case WM_MOUSEACTIVATE:
			return MA_NOACTIVATE;
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hwnd, &ps);
			const RECT c = ClientRect();
			HDC mem = CreateCompatibleDC(dc);
			HBITMAP bmp = CreateCompatibleBitmap(dc, c.right, c.bottom);
			HGDIOBJ old = SelectObject(mem, bmp);
			Paint(mem);
			BitBlt(dc, 0, 0, c.right, c.bottom, mem, 0, 0, SRCCOPY);
			SelectObject(mem, old);
			DeleteObject(bmp);
			DeleteDC(mem);
			EndPaint(hwnd, &ps);
			return 0;
		}
		case WM_MOUSEMOVE:
		{
			if (!g.tracking)
			{
				TRACKMOUSEEVENT t{ sizeof(t), TME_LEAVE, hwnd, 0 };
				g.tracking = TrackMouseEvent(&t) != FALSE;
			}
			const int hot = HitTest({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			if (hot != g.hot)
			{
				g.hot = hot;
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			return 0;
		}
		case WM_MOUSELEAVE:
			g.tracking = false;
			if (g.hot >= 0)
			{
				g.hot = -1;
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			return 0;
		case WM_LBUTTONDOWN:
		case WM_LBUTTONDBLCLK:
			g.down = HitTest({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) });
			if (g.down >= 0)
				SetCapture(hwnd);
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		case WM_LBUTTONUP:
		{
			const int b = g.down;
			g.down = -1;
			if (GetCapture() == hwnd)
				ReleaseCapture();
			InvalidateRect(hwnd, nullptr, FALSE);
			if (b >= 0 && b == HitTest({ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) }))
				Act(b);
			return 0;
		}
		case WM_CAPTURECHANGED:
			g.down = -1;
			return 0;
		case WM_SETCURSOR:
			SetCursor(LoadCursorW(nullptr, IDC_ARROW));
			return TRUE;
		case WM_TIMER:
			if (wp == kPollTimer)
				Poll();
			else if (wp == kSlideTimer)
			{
				const double t = std::min(1.0, static_cast<double>(GetTickCount64() - g.slideStart) / kSlideMs);
				const double eased = 1.0 - (1.0 - t) * (1.0 - t);
				const double target = g.shown ? 1.0 : 0.0;
				g.pos = g.slideFrom + (target - g.slideFrom) * eased;
				if (t >= 1.0)
				{
					g.pos = target;
					KillTimer(hwnd, kSlideTimer);
					if (!g.shown)
						ShowWindow(hwnd, SW_HIDE);
				}
				Place();
			}
			return 0;
		case WM_SETTINGCHANGE:
			if (lp && lstrcmpiW(reinterpret_cast<LPCWSTR>(lp), L"ImmersiveColorSet") == 0)
			{
				RefreshPalette();
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			break;
		default:
			break;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

bool EnsureWindow()
{
	if (g.hwnd)
		return true;
	if (!g.graphics)
	{
		InitGraphics();
		g.graphics = true;
	}
	RefreshPalette();
	static const ATOM atom = []() {
		WNDCLASSEXW wc{ sizeof(wc) };
		wc.style = CS_DBLCLKS;
		wc.lpfnWndProc = BarProc;
		wc.hInstance = GetModuleHandleW(nullptr);
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		wc.lpszClassName = kClass;
		return RegisterClassExW(&wc);
	}();
	if (!atom)
		return false;
	g.hwnd = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, kClass, L"QuantaRDP connection bar", WS_POPUP, 0,
	                         0, 0, 0, g.owner, nullptr, GetModuleHandleW(nullptr), nullptr);
	if (!g.hwnd)
		return false;
	// Windows 11: rounded corners and a shadow, like the system's flyouts
	const int corners = 3; // DWMWCP_ROUNDSMALL
	DwmSetWindowAttribute(g.hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corners, sizeof(corners));
	g.dpi = GetDpiForWindow(g.owner ? g.owner : g.hwnd);
	MakeFonts();
	CreateTips();
	SetTimer(g.hwnd, kPollTimer, 100, nullptr);
	return true;
}
} // namespace

void quantardp_bar_init(const QuantaBarCallbacks& callbacks)
{
	g.cb = callbacks;
	g.pinned = LoadPinned();
}

void quantardp_bar_update(void* owner, bool fullscreen, const char* name)
{
	HWND o = static_cast<HWND>(owner);
	if (!o || !IsWindow(o))
	{
		if (g.hwnd)
			HideNow();
		g.fullscreen = false;
		return;
	}
	if (g.hwnd && (g.owner != o || !IsWindow(g.hwnd)))
	{
		// The session window was recreated (destroying the old one destroyed the bar it owned):
		// the bar must be owned by the new one.
		quantardp_bar_destroy();
	}
	g.owner = o;
	const bool entering = fullscreen && !g.fullscreen;
	g.fullscreen = fullscreen;
	g.name = Widen(name);
	g.group = EnvW(L"QUANTARDP_TLS_GROUP");
	g.protocol = EnvW(L"QUANTARDP_TLS_PROTOCOL");
	if (!fullscreen)
	{
		if (g.hwnd)
			HideNow();
		return;
	}
	if (!EnsureWindow())
		return;

	HMONITOR mon = MonitorFromWindow(o, MONITOR_DEFAULTTONEAREST);
	MONITORINFO mi{ sizeof(mi) };
	GetMonitorInfoW(mon, &mi);
	g.monitor = mi.rcMonitor;
	const UINT dpi = GetDpiForWindow(o);
	if (dpi && dpi != g.dpi)
	{
		g.dpi = dpi;
		MakeFonts();
	}
	UpdateTips();
	InvalidateRect(g.hwnd, nullptr, FALSE);
	Place();
	if (entering)
	{
		g.hideAt = GetTickCount64() + kIntroMs;
		g.pos = 0.0;
		Slide(true);
	}
}

void quantardp_bar_destroy()
{
	if (g.hwnd && IsWindow(g.hwnd))
	{
		KillTimer(g.hwnd, kPollTimer);
		KillTimer(g.hwnd, kSlideTimer);
		DestroyWindow(g.hwnd); // also destroys the tooltip it owns
	}
	g.hwnd = nullptr;
	g.tip = nullptr;
	g.shown = false;
	g.pos = 0.0;
	g.hot = g.down = -1;
	g.tracking = false;
	for (HFONT* f : { &g.font, &g.bold, &g.icons })
	{
		if (*f)
			DeleteObject(*f);
		*f = nullptr;
	}
}
