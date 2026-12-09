// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#include "theme.hpp"

#include <dwmapi.h>
#include <objidl.h>
#include <shlwapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <gdiplus.h>

namespace
{
const wchar_t* const kRegKey = L"Software\\" DYBER_VENDOR L"\\" DYBER_PRODUCT;
Palette g_pal = MakePalette(false);
ULONG_PTR g_gdiplus = 0;

// Undocumented uxtheme exports used by Explorer, Notepad and Terminal for dark menus and
// scroll bars. Looked up by ordinal; missing on old builds, where they are skipped.
enum class PreferredAppMode
{
	Default = 0,
	AllowDark = 1,
	ForceDark = 2,
	ForceLight = 3
};
using SetPreferredAppModeFn = PreferredAppMode(WINAPI*)(PreferredAppMode);
using AllowDarkModeForWindowFn = bool(WINAPI*)(HWND, bool);
using FlushMenuThemesFn = void(WINAPI*)();

HMODULE UxTheme()
{
	static HMODULE m = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
	return m;
}

template <typename T> T UxOrdinal(int ordinal)
{
	HMODULE m = UxTheme();
	return m ? reinterpret_cast<T>(GetProcAddress(m, MAKEINTRESOURCEA(ordinal))) : nullptr;
}

bool FontInstalled(const wchar_t* face)
{
	HDC dc = GetDC(nullptr);
	LOGFONTW lf{};
	lf.lfCharSet = DEFAULT_CHARSET;
	wcsncpy_s(lf.lfFaceName, face, _TRUNCATE);
	bool found = false;
	EnumFontFamiliesExW(
	    dc, &lf, [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM p) -> int {
		    *reinterpret_cast<bool*>(p) = true;
		    return 0;
	    },
	    (LPARAM)&found, 0);
	ReleaseDC(nullptr, dc);
	return found;
}

Gdiplus::Color GpColor(COLORREF c, BYTE a = 255)
{
	return Gdiplus::Color(a, GetRValue(c), GetGValue(c), GetBValue(c));
}

void RoundPath(Gdiplus::GraphicsPath& path, const RECT& rc, int r, bool bottom = true)
{
	const float x = (float)rc.left, y = (float)rc.top;
	const float w = (float)(rc.right - rc.left) - 1.0f, h = (float)(rc.bottom - rc.top) - 1.0f;
	const float d = (float)std::min(2 * r, (int)std::min(w, h));
	if (d <= 1.0f)
	{
		path.AddRectangle(Gdiplus::RectF(x, y, w, h));
		return;
	}
	path.AddArc(x, y, d, d, 180, 90);
	path.AddArc(x + w - d, y, d, d, 270, 90);
	if (bottom)
	{
		path.AddArc(x + w - d, y + h - d, d, d, 0, 90);
		path.AddArc(x, y + h - d, d, d, 90, 90);
	}
	else
	{
		path.AddLine(x + w, y + h, x, y + h);
	}
	path.CloseFigure();
}
} // namespace

ThemePref LoadThemePref()
{
	DWORD v = 0, size = sizeof(v);
	if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"Theme", RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS)
		return ThemePref::System;
	return v <= 2 ? (ThemePref)v : ThemePref::System;
}

void SaveThemePref(ThemePref p)
{
	HKEY key = nullptr;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr) ==
	    ERROR_SUCCESS)
	{
		const DWORD v = (DWORD)p;
		RegSetValueExW(key, L"Theme", 0, REG_DWORD, (const BYTE*)&v, sizeof(v));
		RegCloseKey(key);
	}
}

bool SystemUsesDarkApps()
{
	DWORD v = 1, size = sizeof(v);
	RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
	             L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &size);
	return v == 0;
}

Palette MakePalette(bool dark)
{
	Palette p;
	p.dark = dark;
	if (dark)
	{
		p.window = RGB(0x20, 0x20, 0x20);
		p.nav = RGB(0x20, 0x20, 0x20);
		p.card = RGB(0x2B, 0x2B, 0x2B);
		p.cardHover = RGB(0x32, 0x32, 0x32);
		p.border = RGB(0x3A, 0x3A, 0x3A);
		p.control = RGB(0x2D, 0x2D, 0x2D);
		p.controlHover = RGB(0x37, 0x37, 0x37);
		p.text = RGB(0xFF, 0xFF, 0xFF);
		p.text2 = RGB(0xC5, 0xC5, 0xC5);
		p.text3 = RGB(0x8A, 0x8A, 0x8A);
		p.accent = RGB(0xA9, 0x98, 0xFF);
		p.accentHover = RGB(0xBB, 0xAE, 0xFF);
		p.accentText = RGB(0x15, 0x0E, 0x2E);
		p.subtle = RGB(0x2D, 0x2D, 0x2D);
		p.good = RGB(0x6C, 0xCB, 0x5F);
		p.warn = RGB(0xFC, 0xE1, 0x00);
		p.bad = RGB(0xFF, 0x99, 0xA4);
	}
	else
	{
		p.window = RGB(0xF3, 0xF3, 0xF3);
		p.nav = RGB(0xF3, 0xF3, 0xF3);
		p.card = RGB(0xFF, 0xFF, 0xFF);
		p.cardHover = RGB(0xF9, 0xF9, 0xF9);
		p.border = RGB(0xE5, 0xE5, 0xE5);
		p.control = RGB(0xFF, 0xFF, 0xFF);
		p.controlHover = RGB(0xF6, 0xF6, 0xF6);
		p.text = RGB(0x1A, 0x1A, 0x1A);
		p.text2 = RGB(0x5D, 0x5D, 0x5D);
		p.text3 = RGB(0x9E, 0x9E, 0x9E);
		p.accent = RGB(0x5B, 0x45, 0xC8);
		p.accentHover = RGB(0x4E, 0x3A, 0xB0);
		p.accentText = RGB(0xFF, 0xFF, 0xFF);
		p.subtle = RGB(0xEA, 0xEA, 0xEA);
		p.good = RGB(0x0F, 0x7B, 0x0F);
		p.warn = RGB(0x9D, 0x5D, 0x00);
		p.bad = RGB(0xC4, 0x2B, 0x1C);
	}
	return p;
}

const Palette& Pal()
{
	return g_pal;
}

void RefreshPalette()
{
	const ThemePref pref = LoadThemePref();
	const bool dark = pref == ThemePref::Dark || (pref == ThemePref::System && SystemUsesDarkApps());
	g_pal = MakePalette(dark);
	if (auto setMode = UxOrdinal<SetPreferredAppModeFn>(135))
		setMode(dark ? PreferredAppMode::ForceDark : PreferredAppMode::ForceLight);
	if (auto flush = UxOrdinal<FlushMenuThemesFn>(136))
		flush();
}

void EnableDarkMenus()
{
	RefreshPalette();
}

void ApplyWindowTheme(HWND hwnd)
{
	const BOOL dark = g_pal.dark;
	if (auto allow = UxOrdinal<AllowDarkModeForWindowFn>(133))
		allow(hwnd, dark != FALSE);
	DwmSetWindowAttribute(hwnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
	const COLORREF caption = g_pal.window;
	DwmSetWindowAttribute(hwnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
	const COLORREF captionText = g_pal.text;
	DwmSetWindowAttribute(hwnd, 36 /* DWMWA_TEXT_COLOR */, &captionText, sizeof(captionText));
	const int corners = 2; // DWMWCP_ROUND
	DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corners, sizeof(corners));
}

void ApplyControlTheme(HWND control)
{
	if (auto allow = UxOrdinal<AllowDarkModeForWindowFn>(133))
		allow(control, g_pal.dark);
	wchar_t cls[64] = {};
	GetClassNameW(control, cls, ARRAYSIZE(cls));
	const bool cfd = _wcsicmp(cls, L"Edit") == 0 || _wcsicmp(cls, L"ComboBox") == 0;
	if (g_pal.dark)
		SetWindowTheme(control, cfd ? L"DarkMode_CFD" : L"DarkMode_Explorer", nullptr);
	else
		SetWindowTheme(control, cfd ? L"CFD" : L"Explorer", nullptr);
	SendMessageW(control, WM_THEMECHANGED, 0, 0);
}

UINT WindowDpi(HWND hwnd)
{
	const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 0;
	return dpi ? dpi : 96;
}

HFONT MakeFont(int pt, int weight, UINT dpi, bool display)
{
	static const bool variable = FontInstalled(L"Segoe UI Variable");
	LOGFONTW lf{};
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfQuality = CLEARTYPE_QUALITY;
	lf.lfHeight = -MulDiv(pt, (int)dpi, 72);
	lf.lfWeight = weight;
	if (variable)
		wcscpy_s(lf.lfFaceName, display ? L"Segoe UI Variable Display" : L"Segoe UI Variable Text");
	else
		wcscpy_s(lf.lfFaceName, weight >= FW_SEMIBOLD ? L"Segoe UI Semibold" : L"Segoe UI");
	if (!variable && weight >= FW_SEMIBOLD)
		lf.lfWeight = FW_NORMAL; // the Semibold face already carries the weight
	return CreateFontIndirectW(&lf);
}

HFONT MakeIconFont(int pt, UINT dpi)
{
	static const bool fluent = FontInstalled(L"Segoe Fluent Icons");
	LOGFONTW lf{};
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfQuality = ANTIALIASED_QUALITY;
	lf.lfHeight = -MulDiv(pt, (int)dpi, 72);
	wcscpy_s(lf.lfFaceName, fluent ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets");
	return CreateFontIndirectW(&lf);
}

void InitGraphics()
{
	Gdiplus::GdiplusStartupInput in;
	Gdiplus::GdiplusStartup(&g_gdiplus, &in, nullptr);
}

void ShutdownGraphics()
{
	if (g_gdiplus)
		Gdiplus::GdiplusShutdown(g_gdiplus);
	g_gdiplus = 0;
}

void FillRound(HDC dc, const RECT& rc, int radius, COLORREF fill)
{
	Gdiplus::Graphics gr(dc);
	gr.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	gr.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
	Gdiplus::GraphicsPath path;
	RoundPath(path, rc, radius);
	Gdiplus::SolidBrush br(GpColor(fill));
	gr.FillPath(&br, &path);
}

void StrokeRound(HDC dc, const RECT& rc, int radius, COLORREF stroke, float width)
{
	Gdiplus::Graphics gr(dc);
	gr.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	Gdiplus::GraphicsPath path;
	RoundPath(path, rc, radius);
	Gdiplus::Pen pen(GpColor(stroke), width);
	gr.DrawPath(&pen, &path);
}

void FillRoundStroke(HDC dc, const RECT& rc, int radius, COLORREF fill, COLORREF stroke)
{
	FillRound(dc, rc, radius, fill);
	StrokeRound(dc, rc, radius, stroke);
}

void FillTopRound(HDC dc, const RECT& rc, int radius, COLORREF top, COLORREF bottom)
{
	Gdiplus::Graphics gr(dc);
	gr.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	gr.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
	Gdiplus::GraphicsPath path;
	RoundPath(path, rc, radius, false);
	Gdiplus::LinearGradientBrush br(Gdiplus::Point(rc.left, rc.top), Gdiplus::Point(rc.right, rc.bottom),
	                                GpColor(top), GpColor(bottom));
	gr.FillPath(&br, &path);
}

void FillCircle(HDC dc, int cx, int cy, int r, COLORREF fill)
{
	Gdiplus::Graphics gr(dc);
	gr.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
	Gdiplus::SolidBrush br(GpColor(fill));
	gr.FillEllipse(&br, (float)(cx - r), (float)(cy - r), (float)(2 * r), (float)(2 * r));
}

void DrawPng(HDC dc, const RECT& rc, const void* data, size_t size)
{
	IStream* stream = SHCreateMemStream(static_cast<const BYTE*>(data), (UINT)size);
	if (!stream)
		return;
	{
		Gdiplus::Bitmap bmp(stream);
		if (bmp.GetLastStatus() == Gdiplus::Ok)
		{
			Gdiplus::Graphics gr(dc);
			gr.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
			gr.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
			gr.DrawImage(&bmp, (INT)rc.left, (INT)rc.top, (INT)(rc.right - rc.left), (INT)(rc.bottom - rc.top));
		}
	}
	stream->Release();
}

HCURSOR MakeBadgeCursor(const void* png, size_t size, UINT dpi)
{
	const int n = std::max(32, GetSystemMetricsForDpi(SM_CXCURSOR, dpi));
	const float k = static_cast<float>(n) / 32.0f;
	Gdiplus::Bitmap canvas(n, n, PixelFormat32bppARGB);
	{
		Gdiplus::Graphics gr(&canvas);
		gr.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
		gr.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
		gr.Clear(Gdiplus::Color(0, 0, 0, 0));
		// The standard arrow: white with a black outline.
		const Gdiplus::PointF arrow[] = { { 1, 1 },     { 1, 18.5f }, { 5.2f, 14.6f }, { 8.2f, 21.2f },
			                              { 10.6f, 20.2f }, { 7.7f, 13.7f }, { 13.4f, 13.7f } };
		Gdiplus::PointF pts[ARRAYSIZE(arrow)];
		for (size_t i = 0; i < ARRAYSIZE(arrow); i++)
			pts[i] = { arrow[i].X * k, arrow[i].Y * k };
		Gdiplus::SolidBrush white(Gdiplus::Color(255, 255, 255, 255));
		Gdiplus::Pen black(Gdiplus::Color(255, 0, 0, 0), std::max(1.0f, k));
		black.SetLineJoin(Gdiplus::LineJoinRound);
		gr.FillPolygon(&white, pts, ARRAYSIZE(pts));
		gr.DrawPolygon(&black, pts, ARRAYSIZE(pts));
		// The Dyber shield where the "busy" spinner would be.
		if (png && size)
		{
			if (IStream* stream = SHCreateMemStream(static_cast<const BYTE*>(png), (UINT)size))
			{
				{
					Gdiplus::Bitmap logo(stream);
					if (logo.GetLastStatus() == Gdiplus::Ok)
						gr.DrawImage(&logo, 12.0f * k, 12.0f * k, 19.0f * k, 19.0f * k);
				}
				stream->Release();
			}
		}
	}
	HICON icon = nullptr;
	if (canvas.GetHICON(&icon) != Gdiplus::Ok || !icon)
		return nullptr;
	ICONINFO ii{};
	HCURSOR cursor = nullptr;
	if (GetIconInfo(icon, &ii))
	{
		ii.fIcon = FALSE;
		ii.xHotspot = static_cast<DWORD>(k);
		ii.yHotspot = static_cast<DWORD>(k);
		cursor = CreateIconIndirect(&ii);
		if (ii.hbmMask)
			DeleteObject(ii.hbmMask);
		if (ii.hbmColor)
			DeleteObject(ii.hbmColor);
	}
	DestroyIcon(icon);
	return cursor;
}

void Text(HDC dc, HFONT font, COLORREF color, const RECT& rc, const std::wstring& s, UINT format)
{
	HGDIOBJ old = SelectObject(dc, font);
	SetBkMode(dc, TRANSPARENT);
	SetTextColor(dc, color);
	RECT r = rc;
	DrawTextW(dc, s.c_str(), (int)s.size(), &r, format | DT_NOPREFIX);
	SelectObject(dc, old);
}

SIZE TextSize(HDC dc, HFONT font, const std::wstring& s)
{
	HGDIOBJ old = SelectObject(dc, font);
	SIZE sz{};
	GetTextExtentPoint32W(dc, s.c_str(), (int)s.size(), &sz);
	SelectObject(dc, old);
	return sz;
}

COLORREF Blend(COLORREF a, COLORREF b, int amount)
{
	auto mix = [amount](int x, int y) { return (BYTE)((x * (255 - amount) + y * amount) / 255); };
	return RGB(mix(GetRValue(a), GetRValue(b)), mix(GetGValue(a), GetGValue(b)), mix(GetBValue(a), GetBValue(b)));
}

void DrawFluentButton(HDC dc, const RECT& rc, const std::wstring& text, wchar_t glyph, bool accent, bool hot,
                      bool down, bool enabled, HFONT font, HFONT iconFont, UINT dpi)
{
	const Palette& p = g_pal;
	const int r = Scale(4, dpi);
	COLORREF fg = p.text;
	if (!enabled)
	{
		FillRoundStroke(dc, rc, r, accent ? p.subtle : p.control, p.border);
		fg = p.text3;
	}
	else if (accent)
	{
		COLORREF fill = hot ? p.accentHover : p.accent;
		if (down)
			fill = Blend(fill, p.window, 40);
		FillRound(dc, rc, r, fill);
		fg = p.accentText;
	}
	else
		FillRoundStroke(dc, rc, r, down ? p.subtle : hot ? p.controlHover : p.control, p.border);

	const SIZE ts = text.empty() ? SIZE{} : TextSize(dc, font, text);
	const int gs = Scale(16, dpi);
	const int gw = glyph ? gs + (text.empty() ? 0 : Scale(8, dpi)) : 0;
	int x = (rc.left + rc.right - (ts.cx + gw)) / 2;
	if (glyph)
	{
		const wchar_t g[2] = { glyph, 0 };
		RECT gr = { x, rc.top, x + gs, rc.bottom };
		Text(dc, iconFont, fg, gr, g, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
		x += gw;
	}
	if (!text.empty())
	{
		RECT tr = { x, rc.top, rc.right, rc.bottom };
		Text(dc, font, fg, tr, text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
	}
}

void DrawIndeterminateBar(HDC dc, const RECT& track, double phase, COLORREF trackColor, COLORREF accent)
{
	const int w = track.right - track.left;
	const int hgt = track.bottom - track.top;
	if (w <= 0 || hgt <= 0)
		return;
	FillRound(dc, track, hgt / 2, trackColor);
	// The segment is 40% of the track and travels from fully left of it to fully right of it,
	// easing in and out like the Fluent ProgressBar.
	const double t = phase - (double)(long long)phase;
	const double eased = t < 0.5 ? 2 * t * t : 1 - 2 * (1 - t) * (1 - t);
	const int seg = std::max(hgt * 2, w * 2 / 5);
	const int x = track.left - seg + (int)((w + seg) * eased);
	RECT s = { std::max<LONG>(track.left, x), track.top, std::min<LONG>(track.right, x + seg), track.bottom };
	if (s.right - s.left > 1)
		FillRound(dc, s, hgt / 2, accent);
}

HFONT MakeMonoFont(int pt, UINT dpi)
{
	static const bool cascadia = FontInstalled(L"Cascadia Mono");
	LOGFONTW lf{};
	lf.lfCharSet = DEFAULT_CHARSET;
	lf.lfQuality = CLEARTYPE_QUALITY;
	lf.lfPitchAndFamily = FIXED_PITCH | FF_MODERN;
	lf.lfHeight = -MulDiv(pt, (int)dpi, 72);
	wcscpy_s(lf.lfFaceName, cascadia ? L"Cascadia Mono" : L"Consolas");
	return CreateFontIndirectW(&lf);
}

COLORREF LayerColor()
{
	return g_pal.dark ? RGB(0x27, 0x27, 0x27) : RGB(0xF9, 0xF9, 0xF9);
}
