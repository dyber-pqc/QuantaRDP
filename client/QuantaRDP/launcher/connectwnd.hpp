// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// "Connecting to <PC>" window shown while a session starts, in the Windows App style: the PC's
// name, an animated progress bar, the connection stage and whether the key exchange is
// post-quantum, with a Cancel button. It follows the session log (flushed line by line) and the
// session's windows, so the session client needs no extra channel to report progress.

#include <windows.h>

#include <memory>

#include "profile.hpp"
#include "session.hpp"

struct ConnectProgress;
using ConnectHandle = std::shared_ptr<ConnectProgress>;

/* Show the window for a session that was just started. It runs on its own thread, so it works
 * from the home window and from the classic dialog's blocking wait alike, and closes itself when
 * the session window appears, the session ends, or the user cancels. nearWnd: window to center on
 * (may be null). */
ConnectHandle ShowConnecting(HWND nearWnd, const Profile& p, const LaunchedSession& s);

/* True once the user pressed Cancel: the session was ended on purpose and needs no explanation. */
bool ConnectCancelled(const ConnectHandle& h);
