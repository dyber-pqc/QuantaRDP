// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
//
// Network tools in a window of their own (QuantaRDP.exe /tools, /bwserver, the Start Menu
// shortcut and the classic dialog's Network Tools button): a themed frame around the same page
// the home window shows.

#include "toolswnd.hpp"

#include <commctrl.h>

#include <algorithm>

#include "resource.h"
#include "theme.hpp"
#include "toolspage.hpp"

namespace
{
constexpr UINT WM_APP_SETTINGCHANGE = WM_APP + 21;
const wchar_t* const kFrameClass = L"QuantaRDP.ToolsWindow";

struct Frame
{
	HWND hwnd = nullptr;
	HWND page = nullptr;
	ToolsSettings settings;
};
Frame f;

LRESULT CALLBACK FrameProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
		case WM_CREATE:
			f.hwnd = hwnd;
			ApplyWindowTheme(hwnd);
			f.page = CreateToolsPage(hwnd, f.settings, true);
			ShowWindow(f.page, SW_SHOW);
			return 0;
		case WM_SIZE:
			if (f.page)
				SetWindowPos(f.page, nullptr, 0, 0, LOWORD(lp), HIWORD(lp), SWP_NOZORDER | SWP_NOACTIVATE);
			return 0;
		case WM_SETFOCUS:
			ToolsPageFocus(f.page);
			return 0;
		case WM_DPICHANGED:
		{
			const RECT* r = reinterpret_cast<const RECT*>(lp);
			SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
			             SWP_NOZORDER | SWP_NOACTIVATE);
			return 0;
		}
		case WM_GETMINMAXINFO:
		{
			auto* mmi = reinterpret_cast<MINMAXINFO*>(lp);
			const UINT dpi = WindowDpi(hwnd);
			mmi->ptMinTrackSize = { Scale(720, dpi), Scale(560, dpi) };
			return 0;
		}
		case WM_SETTINGCHANGE:
			if (lp && lstrcmpiW(reinterpret_cast<LPCWSTR>(lp), L"ImmersiveColorSet") == 0)
				PostMessageW(hwnd, WM_APP_SETTINGCHANGE, 0, 0);
			break;
		case WM_APP_SETTINGCHANGE:
			RefreshPalette();
			ApplyWindowTheme(hwnd);
			ToolsPageThemeChanged(f.page);
			return 0;
		case WM_COMMAND:
			if (LOWORD(wp) == IDCANCEL) // Esc
			{
				DestroyWindow(hwnd);
				return 0;
			}
			break;
		case WM_DESTROY:
			PostQuitMessage(0);
			return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}
} // namespace

int RunToolsWindow(HINSTANCE inst, const ToolsSettings& settings)
{
	f.settings = settings;
	RefreshPalette();

	WNDCLASSEXW wc{ sizeof(wc) };
	wc.lpfnWndProc = FrameProc;
	wc.hInstance = inst;
	wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
	wc.lpszClassName = kFrameClass;
	LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_LARGE, &wc.hIcon);
	LoadIconMetric(inst, MAKEINTRESOURCEW(IDI_APP), LIM_SMALL, &wc.hIconSm);
	RegisterClassExW(&wc);

	POINT cursor;
	GetCursorPos(&cursor);
	HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTOPRIMARY);
	MONITORINFO mi{ sizeof(mi) };
	GetMonitorInfoW(mon, &mi);
	UINT dpiX = 96, dpiY = 96;
	using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
	if (HMODULE shcore = LoadLibraryExW(L"shcore.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
		if (auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor")))
			fn(mon, 0, &dpiX, &dpiY);
	const RECT work = mi.rcWork;
	const int w = std::min<int>(MulDiv(1000, (int)dpiX, 96), (int)(work.right - work.left) - 40);
	const int h = std::min<int>(MulDiv(780, (int)dpiX, 96), (int)(work.bottom - work.top) - 40);
	const int x = work.left + ((work.right - work.left) - w) / 2;
	const int y = work.top + ((work.bottom - work.top) - h) / 2;

	HWND hwnd = CreateWindowExW(0, kFrameClass, L"QuantaRDP - Network tools", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, x,
	                            y, w, h, nullptr, nullptr, inst, nullptr);
	if (!hwnd)
		return 1;
	ShowWindow(hwnd, SW_SHOWNORMAL);
	UpdateWindow(hwnd);
	ToolsPageFocus(f.page);

	MSG msg;
	while (GetMessageW(&msg, nullptr, 0, 0))
	{
		if (IsDialogMessageW(hwnd, &msg))
			continue;
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
	return 0;
}
