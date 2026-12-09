// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// Windows 11 (Fluent) look for the QuantaRDP home window and dialogs: light/dark palettes,
// Segoe UI Variable / Segoe Fluent Icons fonts, dark title bars and anti-aliased shapes.

#include <windows.h>

#include <string>

enum class ThemePref
{
	System = 0,
	Light = 1,
	Dark = 2
};

struct Palette
{
	bool dark = false;
	COLORREF window;     // page background
	COLORREF nav;        // navigation pane
	COLORREF card;       // card / control fill
	COLORREF cardHover;  // card fill under the mouse
	COLORREF border;     // card stroke
	COLORREF control;    // text box / secondary button fill
	COLORREF controlHover;
	COLORREF text;       // primary text
	COLORREF text2;      // secondary text
	COLORREF text3;      // tertiary text / disabled
	COLORREF accent;     // Dyber violet
	COLORREF accentHover;
	COLORREF accentText; // text on accent
	COLORREF subtle;     // selected nav item / hover wash
	COLORREF good;       // post-quantum
	COLORREF warn;       // classical
	COLORREF bad;        // failed
};

/* Theme preference (HKCU\Software\Dyber\QuantaRDP\Theme) and the matching palette. */
ThemePref LoadThemePref();
void SaveThemePref(ThemePref p);
bool SystemUsesDarkApps();
Palette MakePalette(bool dark);
const Palette& Pal(); // current palette
void RefreshPalette(); // re-read preference and system setting

/* Dark title bar, caption color and dark scroll bars / menus / common controls. */
void ApplyWindowTheme(HWND hwnd);
void ApplyControlTheme(HWND control); // edits, combos, list views, buttons
void EnableDarkMenus();

/* Fonts: Segoe UI Variable (Windows 11) or Segoe UI, and the icon font. */
HFONT MakeFont(int pt, int weight, UINT dpi, bool display = false);
HFONT MakeIconFont(int pt, UINT dpi);
UINT WindowDpi(HWND hwnd);
inline int Scale(int v, UINT dpi)
{
	return MulDiv(v, (int)dpi, 96);
}

/* Anti-aliased drawing (GDI+). */
void InitGraphics();
void ShutdownGraphics();
void FillRound(HDC dc, const RECT& rc, int radius, COLORREF fill);
void StrokeRound(HDC dc, const RECT& rc, int radius, COLORREF stroke, float width = 1.0f);
void FillRoundStroke(HDC dc, const RECT& rc, int radius, COLORREF fill, COLORREF stroke);
void FillTopRound(HDC dc, const RECT& rc, int radius, COLORREF top, COLORREF bottom); // gradient, top corners round
void FillCircle(HDC dc, int cx, int cy, int r, COLORREF fill);
void DrawPng(HDC dc, const RECT& rc, const void* data, size_t size); // draws a PNG resource scaled into rc
/* "Working" pointer: the arrow with a PNG badge (the Dyber shield) where Windows draws its spinner. */
HCURSOR MakeBadgeCursor(const void* png, size_t size, UINT dpi);

/* Text helpers (GDI, transparent background). */
void Text(HDC dc, HFONT font, COLORREF color, const RECT& rc, const std::wstring& s, UINT format);
SIZE TextSize(HDC dc, HFONT font, const std::wstring& s);

COLORREF Blend(COLORREF a, COLORREF b, int amount /* 0..255 of b */);

/* Fluent button: accent (filled) or standard (control fill with a stroke). glyph 0 = no icon. */
void DrawFluentButton(HDC dc, const RECT& rc, const std::wstring& text, wchar_t glyph, bool accent, bool hot,
                      bool down, bool enabled, HFONT font, HFONT iconFont, UINT dpi);
/* Indeterminate progress bar: a rounded accent segment that slides across the track; phase 0..1. */
void DrawIndeterminateBar(HDC dc, const RECT& track, double phase, COLORREF trackColor, COLORREF accent);
/* Monospace font for logs: Cascadia Mono (Windows 11) or Consolas. */
HFONT MakeMonoFont(int pt, UINT dpi);
/* The raised content layer of the home window (Windows App style). */
COLORREF LayerColor();

/* Icon glyphs (Segoe Fluent Icons / Segoe MDL2 Assets code points). */
namespace Glyph
{
constexpr wchar_t Add = 0xE710;
constexpr wchar_t Search = 0xE721;
constexpr wchar_t More = 0xE712;
constexpr wchar_t Settings = 0xE713;
constexpr wchar_t Devices = 0xE7F4; // monitor
constexpr wchar_t Remote = 0xE8AF;
constexpr wchar_t Network = 0xE968;
constexpr wchar_t Shield = 0xEA18;
constexpr wchar_t Lock = 0xE72E;
constexpr wchar_t Warning = 0xE7BA;
constexpr wchar_t Error = 0xEA39;
constexpr wchar_t Edit = 0xE70F;
constexpr wchar_t Delete = 0xE74D;
constexpr wchar_t Copy = 0xE8C8;
constexpr wchar_t Connect = 0xE703;
constexpr wchar_t Info = 0xE946;
constexpr wchar_t Folder = 0xE8B7;
constexpr wchar_t ChevronDown = 0xE70D;
constexpr wchar_t ChevronUp = 0xE70E;
constexpr wchar_t ChevronRight = 0xE76C;
constexpr wchar_t Lightning = 0xE945;
constexpr wchar_t Contact = 0xE77B;
constexpr wchar_t Globe = 0xE774;
constexpr wchar_t Color = 0xE790;
constexpr wchar_t Key = 0xE8D7;
constexpr wchar_t Clock = 0xE823;
constexpr wchar_t Help = 0xE897;
constexpr wchar_t Save = 0xE74E;
constexpr wchar_t Stop = 0xE71A;
constexpr wchar_t Clear = 0xE894;
constexpr wchar_t Wifi = 0xE701;
constexpr wchar_t MapPin = 0xE707;
constexpr wchar_t Link = 0xE71B;
constexpr wchar_t Ethernet = 0xE839;
constexpr wchar_t List = 0xE71D;
constexpr wchar_t Speed = 0xEC4A;
constexpr wchar_t Chart = 0xE9D2;
constexpr wchar_t Diagnostic = 0xE9D9;
constexpr wchar_t Console = 0xE756; // command prompt
constexpr wchar_t Keyboard = 0xE765;
constexpr wchar_t Pin = 0xE718;
constexpr wchar_t Pinned = 0xE840;
constexpr wchar_t Minimize = 0xE921;     // ChromeMinimize
constexpr wchar_t BackToWindow = 0xE73F; // leave full screen
constexpr wchar_t Close = 0xE8BB;        // ChromeClose
} // namespace Glyph
