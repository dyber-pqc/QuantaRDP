// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
#include <windows.h>

#include <string>

struct ToolsSettings
{
	std::wstring host;                 // pre-filled Host / URL (may be empty)
	std::wstring speedDownUrl;         // [Tools] SpeedDownloadUrl
	std::wstring speedUpUrl;           // [Tools] SpeedUploadUrl
	int speedStreams = 4;              // [Tools] SpeedStreams
	int bandwidthPort = 5201;          // [Tools] BandwidthPort
	bool startBandwidthServer = false; // /bwserver: start the server immediately
	bool runRdpCheck = false;          // /check: run the RDP / TLS / PQC check immediately
};

/* Show the Network Tools window (modal, top-level). */
int RunToolsWindow(HINSTANCE inst, const ToolsSettings& settings);
