/* SPDX-License-Identifier: Apache-2.0 */
/* Copyright (C) 2026 Dyber, Inc. */
#pragma once
/* QuantaRDP: the connection bar of full-screen sessions, like mstsc's. It sits at the top centre
 * of the session's display with the PC name, the key exchange (post-quantum or classical), a pin
 * and Minimize / Leave full screen / Disconnect buttons. Unpinned, it slides away and comes back
 * when the mouse touches the top edge of the screen.
 *
 * All functions run on the thread that owns the session windows (SDL's event thread), whose
 * message pump also serves the bar. */

struct QuantaBarCallbacks
{
	void* user = nullptr;
	void (*minimize)(void* user) = nullptr;
	void (*restore)(void* user) = nullptr; /* leave full screen */
	void (*disconnect)(void* user) = nullptr;
};

void quantardp_bar_init(const QuantaBarCallbacks& callbacks);

/* owner: the session window (HWND); fullscreen: whether it is full screen now; name: the PC
 * (UTF-8). Shows, moves or hides the bar. */
void quantardp_bar_update(void* owner, bool fullscreen, const char* name);

void quantardp_bar_destroy();
