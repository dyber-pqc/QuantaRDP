// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// "Add PC" / "Edit PC": the essential settings of a saved PC, with "More settings" opening the
// full Remote Desktop Connection editor.

#include <windows.h>

#include "store.hpp"

/* Returns true if the PC was saved to pc.path (created for a new PC). */
bool RunPcDialog(HWND owner, SavedPc& pc, bool isNew);

/* The user's default PQC Mode for new PCs (HKCU), unless the administrator locked it. */
PqcPolicy UserDefaultPqc();
void SaveUserDefaultPqc(PqcPolicy p);
