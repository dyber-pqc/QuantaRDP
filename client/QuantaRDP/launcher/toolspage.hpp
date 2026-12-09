// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// Network tools as a page in the Windows App style: the host to test, options, one button per
// tool and an output console. The home window shows it as its "Network tools" page;
// RunToolsWindow (toolswnd.hpp) puts the same page in a window of its own for /tools.

#include <windows.h>

#include <string>

#include "toolswnd.hpp"

/* Create the page as a child of parent. standalone: the page fills its own window (no raised
 * content layer). Runs settings.runRdpCheck / startBandwidthServer right away. */
HWND CreateToolsPage(HWND parent, const ToolsSettings& settings, bool standalone);

/* Fill in the host and run the RDP / TLS / PQC check (ignored while another tool runs). */
void ToolsPageRunCheck(HWND page, const std::wstring& host);

/* Re-read the palette after a theme change, and move the keyboard focus to the host box. */
void ToolsPageThemeChanged(HWND page);
void ToolsPageFocus(HWND page);
