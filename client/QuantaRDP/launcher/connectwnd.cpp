// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#include "connectwnd.hpp"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <string>
#include <vector>

#include "resource.h"
#include "theme.hpp"

struct ConnectProgress
{
	std::atomic<bool> cancelled{ false };
	HANDLE process = nullptr; // our own handle; closed by the window thread
	DWORD pid = 0;
	std::wstring logPath;
	std::wstring name;
	std::wstring host;
	PqcPolicy pqc = PqcPolicy::Prefer;
	bool fullScreen = false;
	HWND nearWnd = nullptr;
};

namespace
{
constexpr UINT_PTR kAnimTimer = 1;
constexpr UINT_PTR kPollTimer = 2;
constexpr int kW = 460; // client size in DIPs
constexpr int kH = 236;
constexpr int kFooterH = 64;
constexpr DWORD kCancelledExit = ERROR_CANCELLED;
const wchar_t* const kClass = L"QuantaRDP.Connecting";

enum class Stage
{
	Initiating,
	Securing,
	Configuring
};

struct Wnd
{
	ConnectHandle ctl;
	HWND hwnd = nullptr;
	UINT dpi = 96;
	HFONT caption = nullptr, title = nullptr, body = nullptr, icon = nullptr, iconSmall = nullptr;
	std::vector<BYTE> logo;
	Stage stage = Stage::Initiating;
	std::wstring retry;   // "Retrying the connection (2/5)..."
	std::wstring waiting; // a prompt of the session is open
	std::wstring group;   // negotiated key-exchange group
	ULONGLONG start = 0;
	LONGLONG logPos = 0;
	std::string partial;
	bool logReadable = false;
	bool hot = false, down = false, tracking = false;
	HCURSOR busy = nullptr; // the arrow with the Dyber shield, instead of Windows' spinner
};

int S(const Wnd* w, int v)
{
	return Scale(v, w->dpi);
}

RECT CancelRect(const Wnd* w)
{
	return { S(w, kW - 24 - 120), S(w, kH - kFooterH + 16), S(w, kW - 24), S(w, kH - 16) };
}

RECT BarRect(const Wnd* w)
{
	return { S(w, 24), S(w, 106), S(w, kW - 24), S(w, 106) + std::max(2, S(w, 3)) };
}

void DeleteFonts(Wnd* w)
{
	for (HFONT* f : { &w->caption, &w->title, &w->body, &w->icon, &w->iconSmall })
		if (*f)
		{
			DeleteObject(*f);
			*f = nullptr;
		}
	if (w->busy)
	{
		DestroyCursor(w->busy);
		w->busy = nullptr;
	}
}

void CreateFonts(Wnd* w)
{
	DeleteFonts(w);
	w->caption = MakeFont(9, FW_NORMAL, w->dpi);
	w->title = MakeFont(15, FW_SEMIBOLD, w->dpi, true);
	w->body = MakeFont(10, FW_NORMAL, w->dpi);
	w->icon = MakeIconFont(11, w->dpi);
	w->iconSmall = MakeIconFont(10, w->dpi);
	w->busy = MakeBadgeCursor(w->logo.data(), w->logo.size(), w->dpi);
}

std::wstring Widen(const std::string& s)
{
	if (s.empty())
		return {};
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
	std::wstring out((size_t)std::max(0, n), L'\0');
	if (n > 0)
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
	return out;
}

void HandleLogLine(Wnd* w, const std::string& line)
{
	if (line.find("TLS negotiated:") != std::string::npos)
	{
		const auto p = line.find("group=");
		if (p != std::string::npos)
		{
			std::string g = line.substr(p + 6);
			const auto e = g.find_first_of(" \r\n");
			if (e != std::string::npos)
				g.resize(e);
			if (g != "unknown")
				w->group = Widen(g);
		}
		w->stage = std::max(w->stage, Stage::Securing);
		w->retry.clear();
	}
	else if (line.find("gdi_init_ex") != std::string::npos)
	{
		w->stage = Stage::Configuring;
		w->retry.clear();
	}
	else if (const auto r = line.find("] retry "); r != std::string::npos)
	{
		// "[<module>] retry 2/5, delaying 5000ms before next attempt" (sdl_dialogs.cpp)
		std::string count = line.substr(r + 8);
		const auto e = count.find(',');
		if (e != std::string::npos)
			count.resize(e);
		w->retry = L"Retrying the connection (" + Widen(count) + L")\x2026";
	}
}

void PollLog(Wnd* w)
{
	if (w->ctl->logPath.empty())
		return;
	HANDLE f = CreateFileW(w->ctl->logPath.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
	                       nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (f == INVALID_HANDLE_VALUE)
		return;
	w->logReadable = true;
	LARGE_INTEGER pos{};
	pos.QuadPart = w->logPos;
	if (SetFilePointerEx(f, pos, nullptr, FILE_BEGIN))
	{
		char buf[16384];
		DWORD got = 0;
		while (ReadFile(f, buf, sizeof(buf), &got, nullptr) && got > 0)
		{
			w->logPos += got;
			w->partial.append(buf, got);
			size_t nl;
			while ((nl = w->partial.find('\n')) != std::string::npos)
			{
				HandleLogLine(w, w->partial.substr(0, nl));
				w->partial.erase(0, nl + 1);
			}
		}
	}
	CloseHandle(f);
}

struct Found
{
	DWORD pid = 0;
	HWND session = nullptr;
	bool dialog = false;
};

BOOL CALLBACK FindSessionWindows(HWND wnd, LPARAM lp)
{
	auto* f = reinterpret_cast<Found*>(lp);
	DWORD pid = 0;
	GetWindowThreadProcessId(wnd, &pid);
	if (pid != f->pid || !IsWindowVisible(wnd))
		return TRUE;
	wchar_t cls[64] = {};
	GetClassNameW(wnd, cls, ARRAYSIZE(cls));
	if (wcscmp(cls, L"#32770") == 0)
	{
		f->dialog = true; // certificate or message prompt of the session
		return TRUE;
	}
	if (wcscmp(cls, L"Credential Dialog Xaml Host") == 0 || wcscmp(cls, L"IME") == 0 ||
	    wcscmp(cls, L"MSCTFIME UI") == 0)
		return TRUE;
	// SDL shows a short-lived "SdlWindow::query(n)" window at startup to measure the display.
	wchar_t title[64] = {};
	GetWindowTextW(wnd, title, ARRAYSIZE(title));
	if (wcsncmp(title, L"SdlWindow::query", 16) == 0)
		return TRUE;
	// The session window: SDL's window class ("SDL_app"), or any other large window of the
	// session process (launched sessions draw no other windows of their own).
	RECT rc{};
	GetWindowRect(wnd, &rc);
	if (rc.right - rc.left >= 200 && rc.bottom - rc.top >= 150 &&
	    (wcscmp(cls, L"SDL_app") == 0 || (GetWindowLongW(wnd, GWL_STYLE) & WS_CHILD) == 0))
		f->session = wnd;
	return TRUE;
}

void Finish(Wnd* w)
{
	if (w->hwnd)
		DestroyWindow(w->hwnd);
}

void Poll(Wnd* w)
{
	if (WaitForSingleObject(w->ctl->process, 0) == WAIT_OBJECT_0)
	{
		Finish(w);
		return;
	}
	PollLog(w);

	Found f;
	f.pid = w->ctl->pid;
	EnumWindows(FindSessionWindows, reinterpret_cast<LPARAM>(&f));
	// The session window only matters once the session is being set up (the log says so); if the
	// log cannot be read, any session window will do.
	if (f.session && (w->stage == Stage::Configuring || !w->logReadable))
	{
		// We are the foreground window, so we can hand the foreground to the session before we go;
		// otherwise Windows would activate the home window behind it.
		SetForegroundWindow(f.session);
		Finish(w);
		return;
	}

	std::wstring waiting;
	if (f.dialog)
		waiting = L"Waiting for you to confirm the remote computer's identity\x2026";
	else
	{
		wchar_t cls[64] = {};
		GetClassNameW(GetForegroundWindow(), cls, ARRAYSIZE(cls));
		if (wcscmp(cls, L"Credential Dialog Xaml Host") == 0)
			waiting = L"Waiting for your credentials\x2026";
	}
	if (waiting != w->waiting)
		w->waiting = waiting;
	InvalidateRect(w->hwnd, nullptr, FALSE);
}

std::wstring StageText(const Wnd* w)
{
	if (!w->waiting.empty())
		return w->waiting;
	if (!w->retry.empty())
		return w->retry;
	switch (w->stage)
	{
		case Stage::Securing:
			return L"Securing remote connection\x2026";
		case Stage::Configuring:
			return L"Configuring remote session\x2026";
		default:
			return L"Initiating remote connection\x2026";
	}
}

void Paint(Wnd* w, HDC target)
{
	RECT client;
	GetClientRect(w->hwnd, &client);
	HDC dc = CreateCompatibleDC(target);
	HBITMAP bmp = CreateCompatibleBitmap(target, client.right, client.bottom);
	HGDIOBJ oldBmp = SelectObject(dc, bmp);
	const Palette& p = Pal();

	// Content on the card color, buttons on a footer band, like Windows 11 dialogs.
	HBRUSH bg = CreateSolidBrush(p.card);
	FillRect(dc, &client, bg);
	DeleteObject(bg);
	RECT footer = { 0, client.bottom - S(w, kFooterH), client.right, client.bottom };
	HBRUSH fb = CreateSolidBrush(p.window);
	FillRect(dc, &footer, fb);
	DeleteObject(fb);
	RECT line = { 0, footer.top, client.right, footer.top + 1 };
	HBRUSH lb = CreateSolidBrush(p.border);
	FillRect(dc, &line, lb);
	DeleteObject(lb);

	const int logo = S(w, 44);
	if (!w->logo.empty())
		DrawPng(dc, { S(w, 24), S(w, 24), S(w, 24) + logo, S(w, 24) + logo }, w->logo.data(), w->logo.size());
	const int x0 = S(w, 24) + logo + S(w, 16);
	const int right = client.right - S(w, 24);
	RECT r1 = { x0, S(w, 20), right, S(w, 40) };
	Text(dc, w->caption, p.text2, r1, L"Connecting to", DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	RECT r2 = { x0, S(w, 40), right, S(w, 68) };
	Text(dc, w->title, p.text, r2, w->ctl->name, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	if (_wcsicmp(w->ctl->name.c_str(), w->ctl->host.c_str()) != 0)
	{
		RECT r3 = { x0, S(w, 68), right, S(w, 86) };
		Text(dc, w->caption, p.text2, r3, w->ctl->host, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	}

	const double phase = (double)((GetTickCount64() - w->start) % 2000) / 2000.0;
	DrawIndeterminateBar(dc, BarRect(w), phase, p.dark ? RGB(0x45, 0x45, 0x45) : RGB(0xD8, 0xD8, 0xD8), p.accent);

	RECT st = { S(w, 24), S(w, 122), right, S(w, 144) };
	Text(dc, w->body, p.text, st, StageText(w), DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

	wchar_t glyph = Glyph::Lock;
	COLORREF color = p.text2;
	std::wstring security;
	if (!w->group.empty())
	{
		std::wstring upper = w->group;
		CharUpperBuffW(upper.data(), (DWORD)upper.size());
		const bool pq = upper.find(L"MLKEM") != std::wstring::npos;
		glyph = pq ? Glyph::Shield : Glyph::Warning;
		color = pq ? p.good : p.warn;
		security = (pq ? L"Post-quantum key exchange  \x00B7  " : L"Classical key exchange  \x00B7  ") + w->group;
	}
	else if (w->ctl->pqc == PqcPolicy::Require)
		security = L"Post-quantum key exchange required (ML-KEM)";
	else if (w->ctl->pqc == PqcPolicy::Off)
		security = L"Classical key exchange (PQC Mode is Off)";
	else
		security = L"Post-quantum key exchange preferred (ML-KEM)";
	const wchar_t g[2] = { glyph, 0 };
	RECT gr = { S(w, 24), S(w, 148), S(w, 42), S(w, 168) };
	Text(dc, w->iconSmall, color, gr, g, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	RECT sr = { S(w, 46), S(w, 148), right, S(w, 168) };
	Text(dc, w->caption, color, sr, security, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

	// Full-screen sessions: how to get out of them, next to the Cancel button.
	if (w->ctl->fullScreen)
	{
		const RECT cancel = CancelRect(w);
		RECT hint = { S(w, 24), footer.top, cancel.left - S(w, 12), footer.bottom };
		Text(dc, w->caption, p.text2, hint, L"Right Shift+Enter leaves full screen",
		     DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
	}

	DrawFluentButton(dc, CancelRect(w), L"Cancel", 0, false, w->hot, w->down, true, w->body, w->icon, w->dpi);

	BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
	SelectObject(dc, oldBmp);
	DeleteObject(bmp);
	DeleteDC(dc);
}

void Cancel(Wnd* w)
{
	w->ctl->cancelled = true;
	TerminateProcess(w->ctl->process, kCancelledExit);
	Finish(w);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	auto* w = reinterpret_cast<Wnd*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
	switch (msg)
	{
		case WM_NCCREATE:
		{
			w = static_cast<Wnd*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
			SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(w));
			w->hwnd = hwnd;
			break;
		}
		case WM_CREATE:
			w->dpi = WindowDpi(hwnd);
			CreateFonts(w);
			ApplyWindowTheme(hwnd);
			w->start = GetTickCount64();
			SetTimer(hwnd, kAnimTimer, 16, nullptr);
			SetTimer(hwnd, kPollTimer, 200, nullptr);
			return 0;
		case WM_DPICHANGED:
		{
			w->dpi = HIWORD(wp);
			const RECT* r = reinterpret_cast<const RECT*>(lp);
			SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
			             SWP_NOZORDER | SWP_NOACTIVATE);
			CreateFonts(w);
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		}
		case WM_TIMER:
			if (wp == kAnimTimer)
			{
				RECT bar = BarRect(w);
				InflateRect(&bar, 2, 2);
				InvalidateRect(hwnd, &bar, FALSE);
			}
			else if (wp == kPollTimer)
				Poll(w);
			return 0;
		case WM_SETCURSOR:
			if (LOWORD(lp) == HTCLIENT && w->busy)
			{
				POINT pt{};
				GetCursorPos(&pt);
				ScreenToClient(hwnd, &pt);
				const RECT cancel = CancelRect(w);
				SetCursor(PtInRect(&cancel, pt) ? LoadCursorW(nullptr, IDC_ARROW) : w->busy);
				return TRUE;
			}
			break;
		case WM_ERASEBKGND:
			return 1;
		case WM_PAINT:
		{
			PAINTSTRUCT ps;
			HDC dc = BeginPaint(hwnd, &ps);
			Paint(w, dc);
			EndPaint(hwnd, &ps);
			return 0;
		}
		case WM_MOUSEMOVE:
		{
			if (!w->tracking)
			{
				TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
				w->tracking = TrackMouseEvent(&tme) != FALSE;
			}
			const RECT c = CancelRect(w);
			const POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
			const bool hot = PtInRect(&c, pt) != FALSE;
			if (hot != w->hot)
			{
				w->hot = hot;
				InvalidateRect(hwnd, &c, FALSE);
			}
			return 0;
		}
		case WM_MOUSELEAVE:
			w->tracking = false;
			w->hot = false;
			InvalidateRect(hwnd, nullptr, FALSE);
			return 0;
		case WM_LBUTTONDOWN:
		{
			const RECT c = CancelRect(w);
			const POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
			if (PtInRect(&c, pt))
			{
				w->down = true;
				SetCapture(hwnd);
				InvalidateRect(hwnd, &c, FALSE);
			}
			return 0;
		}
		case WM_LBUTTONUP:
		{
			const RECT c = CancelRect(w);
			const POINT pt = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
			const bool was = w->down;
			w->down = false;
			ReleaseCapture();
			InvalidateRect(hwnd, &c, FALSE);
			if (was && PtInRect(&c, pt))
				Cancel(w);
			return 0;
		}
		case WM_KEYDOWN:
			if (wp == VK_ESCAPE || wp == VK_RETURN || wp == VK_SPACE)
				Cancel(w);
			return 0;
		case WM_CLOSE:
			Cancel(w);
			return 0;
		case WM_SETTINGCHANGE:
			if (lp && lstrcmpiW(reinterpret_cast<LPCWSTR>(lp), L"ImmersiveColorSet") == 0)
			{
				RefreshPalette();
				ApplyWindowTheme(hwnd);
				InvalidateRect(hwnd, nullptr, FALSE);
			}
			break;
		case WM_DESTROY:
			KillTimer(hwnd, kAnimTimer);
			KillTimer(hwnd, kPollTimer);
			DeleteFonts(w);
			w->hwnd = nullptr;
			PostQuitMessage(0);
			return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

void LoadLogo(Wnd* w)
{
	HINSTANCE inst = GetModuleHandleW(nullptr);
	HRSRC r = FindResourceW(inst, MAKEINTRESOURCEW(IDR_LOGO_PNG), RT_RCDATA);
	HGLOBAL g = r ? LoadResource(inst, r) : nullptr;
	const void* p = g ? LockResource(g) : nullptr;
	if (p)
		w->logo.assign(static_cast<const BYTE*>(p), static_cast<const BYTE*>(p) + SizeofResource(inst, r));
}

UINT MonitorDpi(HMONITOR mon)
{
	UINT dpiX = 96, dpiY = 96;
	using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
	if (HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
		if (auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor")))
			fn(mon, 0, &dpiX, &dpiY);
	return dpiX;
}

DWORD WINAPI WindowThread(LPVOID param)
{
	auto* w = static_cast<Wnd*>(param);
	HINSTANCE inst = GetModuleHandleW(nullptr);
	static const ATOM atom = [inst]() {
		WNDCLASSEXW wc{ sizeof(wc) };
		wc.lpfnWndProc = WndProc;
		wc.hInstance = inst;
		wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
		wc.lpszClassName = kClass;
		LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_LARGE, &wc.hIcon);
		LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &wc.hIconSm);
		return RegisterClassExW(&wc);
	}();
	(void)atom;
	LoadLogo(w);

	// Center over the window that started the session, or on the monitor under the cursor.
	POINT center{};
	HMONITOR mon = nullptr;
	RECT nearRc{};
	if (w->ctl->nearWnd && IsWindowVisible(w->ctl->nearWnd) && !IsIconic(w->ctl->nearWnd) &&
	    GetWindowRect(w->ctl->nearWnd, &nearRc))
	{
		center = { (nearRc.left + nearRc.right) / 2, (nearRc.top + nearRc.bottom) / 2 };
		mon = MonitorFromWindow(w->ctl->nearWnd, MONITOR_DEFAULTTOPRIMARY);
	}
	else
	{
		GetCursorPos(&center);
		mon = MonitorFromPoint(center, MONITOR_DEFAULTTOPRIMARY);
		MONITORINFO mi{ sizeof(mi) };
		GetMonitorInfoW(mon, &mi);
		center = { (mi.rcWork.left + mi.rcWork.right) / 2, (mi.rcWork.top + mi.rcWork.bottom) / 2 };
	}
	const UINT dpi = MonitorDpi(mon);
	const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
	RECT rc = { 0, 0, Scale(kW, dpi), Scale(kH, dpi) };
	AdjustWindowRectExForDpi(&rc, style, FALSE, 0, dpi);
	const int ww = rc.right - rc.left, wh = rc.bottom - rc.top;

	HWND hwnd = CreateWindowExW(0, kClass, L"QuantaRDP", style, center.x - ww / 2, center.y - wh / 2, ww, wh, nullptr,
	                            nullptr, inst, w);
	if (hwnd)
	{
		ShowWindow(hwnd, SW_SHOWNORMAL);
		MSG msg;
		while (GetMessageW(&msg, nullptr, 0, 0))
		{
			TranslateMessage(&msg);
			DispatchMessageW(&msg);
		}
	}
	CloseHandle(w->ctl->process);
	delete w;
	return 0;
}
} // namespace

ConnectHandle ShowConnecting(HWND nearWnd, const Profile& p, const LaunchedSession& s)
{
	auto ctl = std::make_shared<ConnectProgress>();
	if (!DuplicateHandle(GetCurrentProcess(), s.process, GetCurrentProcess(), &ctl->process, 0, FALSE,
	                     DUPLICATE_SAME_ACCESS))
		return ctl;
	ctl->pid = GetProcessId(s.process);
	ctl->logPath = s.logPath;
	ctl->host = p.host;
	ctl->name = p.displayName.empty() ? p.host : p.displayName;
	ctl->pqc = p.pqc;
	ctl->fullScreen = p.fullScreen;
	ctl->nearWnd = nearWnd;
	// The session shows its own prompts and window; let it take the foreground from us.
	AllowSetForegroundWindow(ctl->pid);

	auto* w = new Wnd;
	w->ctl = ctl;
	HANDLE t = CreateThread(nullptr, 0, WindowThread, w, 0, nullptr);
	if (t)
		CloseHandle(t);
	else
	{
		CloseHandle(ctl->process);
		delete w;
	}
	return ctl;
}

bool ConnectCancelled(const ConnectHandle& h)
{
	return h && h->cancelled;
}
