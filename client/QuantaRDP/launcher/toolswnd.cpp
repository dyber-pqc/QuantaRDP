// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
//
// Network Tools window: runs one diagnostic at a time on a worker thread and
// streams its output into a monospace log that can be copied or saved.

#include "toolswnd.hpp"

#include "netdiag.hpp"
#include "resource.h"

#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <fstream>
#include <map>
#include <thread>

namespace
{
constexpr UINT WM_APP_LINE = WM_APP + 10;
constexpr UINT WM_APP_DONE = WM_APP + 11;
constexpr UINT WM_APP_DPI = WM_APP + 12;

struct Tools
{
	HINSTANCE inst = nullptr;
	HWND dlg = nullptr;
	ToolsSettings settings;
	std::thread worker;
	std::atomic<bool> cancel{ false };
	bool running = false;
	HFONT mono = nullptr;
	SIZE initClient{};
	std::map<int, RECT> initRects;
};
Tools t;

const wchar_t* ToolName(int id)
{
	switch (id)
	{
		case IDC_T_PING:
			return L"Ping";
		case IDC_T_TRACE:
			return L"Traceroute";
		case IDC_T_TCP:
			return L"TCP port test";
		case IDC_T_UDP:
			return L"UDP port probe";
		case IDC_T_DNS:
			return L"DNS lookup";
		case IDC_T_ROUTE:
			return L"Route";
		case IDC_T_RDP:
			return L"RDP / TLS / post-quantum check";
		case IDC_T_HTTP:
			return L"HTTP(S) request";
		case IDC_T_IPCONFIG:
			return L"IP configuration";
		case IDC_T_CONNECTIONS:
			return L"Connections";
		case IDC_T_FULL:
			return L"Full connectivity check";
		case IDC_T_SPEED:
			return L"Internet speed test";
		case IDC_T_BANDWIDTH:
			return L"Bandwidth test";
		case IDC_T_BWSERVER:
			return L"Bandwidth server";
		default:
			return L"?";
	}
}

std::wstring GetText(int id)
{
	HWND h = GetDlgItem(t.dlg, id);
	const int n = GetWindowTextLengthW(h);
	std::wstring s((size_t)n + 1, L'\0');
	GetWindowTextW(h, s.data(), n + 1);
	s.resize((size_t)n);
	return s;
}

void Append(const std::wstring& text)
{
	HWND out = GetDlgItem(t.dlg, IDC_T_OUTPUT);
	const int len = GetWindowTextLengthW(out);
	SendMessageW(out, EM_SETSEL, (WPARAM)len, (LPARAM)len);
	SendMessageW(out, EM_REPLACESEL, FALSE, (LPARAM)text.c_str());
}

void SetRunning(bool running, const std::wstring& status)
{
	t.running = running;
	for (int id = IDC_T_FIRST; id <= IDC_T_LAST; id++)
		EnableWindow(GetDlgItem(t.dlg, id), !running);
	EnableWindow(GetDlgItem(t.dlg, IDC_T_STOP), running);
	SetDlgItemTextW(t.dlg, IDC_T_STATUS, status.c_str());
}

void StartTool(int id)
{
	if (t.running)
		return;
	if (t.worker.joinable())
		t.worker.join();

	DiagOptions o;
	o.host = GetText(IDC_T_HOST);
	o.ports = GetText(IDC_T_PORTS);
	o.count = std::max(0, (int)GetDlgItemInt(t.dlg, IDC_T_COUNT, nullptr, FALSE));
	o.timeoutMs = std::clamp((int)GetDlgItemInt(t.dlg, IDC_T_TIMEOUT, nullptr, FALSE), 100, 60000);
	o.dnsType = GetText(IDC_T_DNSTYPE);
	o.dnsServer = GetText(IDC_T_DNSSERVER);
	o.resolveNames = IsDlgButtonChecked(t.dlg, IDC_T_RESOLVE) == BST_CHECKED;
	o.durationSec = std::clamp((int)GetDlgItemInt(t.dlg, IDC_T_DURATION, nullptr, FALSE), 1, 60);
	o.udpRateMbps = std::clamp((int)GetDlgItemInt(t.dlg, IDC_T_UDPRATE, nullptr, FALSE), 1, 10000);
	o.streams = std::clamp((int)GetDlgItemInt(t.dlg, IDC_T_STREAMS, nullptr, FALSE), 1, 16);
	o.bandwidthPort = std::clamp((int)GetDlgItemInt(t.dlg, IDC_T_BWPORT, nullptr, FALSE), 1, 65535);
	o.speedDownUrl = t.settings.speedDownUrl;
	o.speedUpUrl = t.settings.speedUpUrl;

	wchar_t stamp[64] = {};
	const time_t now = time(nullptr);
	tm local{};
	localtime_s(&local, &now);
	wcsftime(stamp, _countof(stamp), L"%Y-%m-%d %H:%M:%S", &local);
	Append(std::wstring(L"==== ") + ToolName(id) + (o.host.empty() ? L"" : L" - " + o.host) + L" - " + stamp +
	       L" ====\r\n");

	t.cancel = false;
	SetRunning(true, std::wstring(L"Running: ") + ToolName(id) + L"...");
	HWND dlg = t.dlg;
	t.worker = std::thread([o, id, dlg]() {
		DiagContext ctx(
		    [dlg](const std::wstring& line) {
			    auto* p = new std::wstring(line + L"\r\n");
			    if (!PostMessageW(dlg, WM_APP_LINE, 0, (LPARAM)p))
				    delete p;
		    },
		    t.cancel);
		WSADATA wsa;
		WSAStartup(MAKEWORD(2, 2), &wsa);
		try
		{
			switch (id)
			{
				case IDC_T_PING:
					DiagPing(o, ctx);
					break;
				case IDC_T_TRACE:
					DiagTrace(o, ctx);
					break;
				case IDC_T_TCP:
					DiagTcp(o, ctx);
					break;
				case IDC_T_UDP:
					DiagUdp(o, ctx);
					break;
				case IDC_T_DNS:
					DiagDns(o, ctx);
					break;
				case IDC_T_ROUTE:
					DiagRoute(o, ctx);
					break;
				case IDC_T_RDP:
					DiagRdpTls(o, ctx);
					break;
				case IDC_T_HTTP:
					DiagHttp(o, ctx);
					break;
				case IDC_T_IPCONFIG:
					DiagIpConfig(o, ctx);
					break;
				case IDC_T_CONNECTIONS:
					DiagConnections(o, ctx);
					break;
				case IDC_T_FULL:
					DiagFull(o, ctx);
					break;
				case IDC_T_SPEED:
					DiagSpeedTest(o, ctx);
					break;
				case IDC_T_BANDWIDTH:
					DiagBandwidth(o, ctx);
					break;
				case IDC_T_BWSERVER:
					DiagBandwidthServer(o, ctx);
					break;
			}
		}
		catch (const std::exception& e)
		{
			ctx.line(L"Internal error: " + Utf8ToW(e.what()));
		}
		if (ctx.cancelled())
			ctx.line(L"(stopped)");
		ctx.line(L"");
		WSACleanup();
		PostMessageW(dlg, WM_APP_DONE, 0, 0);
	});
}

void SaveOutput()
{
	wchar_t path[MAX_PATH * 2] = L"QuantaRDP-network-report.txt";
	OPENFILENAMEW ofn{ sizeof(ofn) };
	ofn.hwndOwner = t.dlg;
	ofn.lpstrFilter = L"Text files (*.txt)\0*.txt\0All files (*.*)\0*.*\0";
	ofn.lpstrFile = path;
	ofn.nMaxFile = _countof(path);
	ofn.lpstrDefExt = L"txt";
	ofn.Flags = OFN_EXPLORER | OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
	if (!GetSaveFileNameW(&ofn))
		return;
	const std::string utf8 = WToUtf8(GetText(IDC_T_OUTPUT));
	std::ofstream f(path, std::ios::binary | std::ios::trunc);
	f.write("\xEF\xBB\xBF", 3);
	f.write(utf8.data(), (std::streamsize)utf8.size());
	if (!f)
		MessageBoxW(t.dlg, L"Could not write the file.", L"QuantaRDP", MB_OK | MB_ICONERROR);
}

void CopyOutput()
{
	HWND out = GetDlgItem(t.dlg, IDC_T_OUTPUT);
	DWORD selStart = 0, selEnd = 0;
	SendMessageW(out, EM_GETSEL, (WPARAM)&selStart, (LPARAM)&selEnd);
	if (selStart == selEnd)
		SendMessageW(out, EM_SETSEL, 0, -1); // nothing selected: copy everything
	SendMessageW(out, WM_COPY, 0, 0);
	SetDlgItemTextW(t.dlg, IDC_T_STATUS, L"Copied to clipboard.");
}

void RecordLayout()
{
	RECT rc;
	GetClientRect(t.dlg, &rc);
	t.initClient = { rc.right, rc.bottom };
	const int ids[] = { IDC_T_OUTPUT, IDC_T_COPY, IDC_T_SAVE, IDC_T_CLEAR, IDC_T_STATUS, IDCANCEL, IDC_T_STOP };
	for (int id : ids)
	{
		RECT r;
		GetWindowRect(GetDlgItem(t.dlg, id), &r);
		MapWindowPoints(nullptr, t.dlg, (POINT*)&r, 2);
		t.initRects[id] = r;
	}
}

void Relayout()
{
	if (t.initRects.empty())
		return;
	RECT rc;
	GetClientRect(t.dlg, &rc);
	const int dx = rc.right - t.initClient.cx, dy = rc.bottom - t.initClient.cy;
	HDWP dwp = BeginDeferWindowPos(8);
	auto place = [&](int id, int mx, int my, int gw, int gh) {
		const RECT r = t.initRects[id];
		dwp = DeferWindowPos(dwp, GetDlgItem(t.dlg, id), nullptr, r.left + mx, r.top + my, r.right - r.left + gw,
		                     r.bottom - r.top + gh, SWP_NOZORDER | SWP_NOACTIVATE);
	};
	place(IDC_T_OUTPUT, 0, 0, dx, dy);
	place(IDC_T_COPY, 0, dy, 0, 0);
	place(IDC_T_SAVE, 0, dy, 0, 0);
	place(IDC_T_CLEAR, 0, dy, 0, 0);
	place(IDC_T_STATUS, 0, dy, dx, 0);
	place(IDCANCEL, dx, dy, 0, 0);
	place(IDC_T_STOP, dx, 0, 0, 0);
	EndDeferWindowPos(dwp);
}

void ApplyMonoFont()
{
	if (t.mono)
		DeleteObject(t.mono);
	const UINT dpi = GetDpiForWindow(t.dlg);
	t.mono = CreateFontW(-MulDiv(9, (int)dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
	                     OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN,
	                     L"Consolas");
	SendDlgItemMessageW(t.dlg, IDC_T_OUTPUT, WM_SETFONT, (WPARAM)t.mono, TRUE);
}

INT_PTR CALLBACK ToolsProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
		case WM_INITDIALOG:
		{
			t.dlg = dlg;
			HICON big = (HICON)LoadImageW(t.inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
			                              GetSystemMetrics(SM_CYICON), 0);
			HICON smallIcon = (HICON)LoadImageW(t.inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
			                                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0);
			SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)big);
			SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)smallIcon);

			SetDlgItemTextW(dlg, IDC_T_HOST, t.settings.host.c_str());
			SetDlgItemTextW(dlg, IDC_T_PORTS, L"3389");
			SetDlgItemInt(dlg, IDC_T_COUNT, 4, FALSE);
			SetDlgItemInt(dlg, IDC_T_TIMEOUT, 3000, FALSE);
			CheckDlgButton(dlg, IDC_T_RESOLVE, BST_CHECKED);
			SetDlgItemInt(dlg, IDC_T_DURATION, 10, FALSE);
			SetDlgItemInt(dlg, IDC_T_UDPRATE, 50, FALSE);
			SetDlgItemInt(dlg, IDC_T_STREAMS, (UINT)t.settings.speedStreams, FALSE);
			SetDlgItemInt(dlg, IDC_T_BWPORT, (UINT)t.settings.bandwidthPort, FALSE);
			const wchar_t* types[] = { L"Auto", L"A", L"AAAA", L"CNAME", L"MX", L"NS", L"PTR", L"SOA", L"SRV", L"TXT" };
			for (const auto* ty : types)
				SendDlgItemMessageW(dlg, IDC_T_DNSTYPE, CB_ADDSTRING, 0, (LPARAM)ty);
			SendDlgItemMessageW(dlg, IDC_T_DNSTYPE, CB_SETCURSEL, 0, 0);
			SendDlgItemMessageW(dlg, IDC_T_OUTPUT, EM_SETLIMITTEXT, 8 * 1024 * 1024, 0);
			ApplyMonoFont();
			RecordLayout();

			Append(L"QuantaRDP Network Tools\r\n"
			       L"  Ping / Traceroute / Route     : reachability and path (ICMP may be blocked by firewalls)\r\n"
			       L"  TCP port / UDP port           : port reachability; Ports accepts 3389,443 or 3380-3390\r\n"
			       L"  DNS lookup                    : records via system resolvers or a given DNS server\r\n"
			       L"  RDP / TLS / PQC               : NLA, TLS version, ML-KEM key exchange, certificate trust\r\n"
			       L"  HTTP(S)                       : request a URL, e.g. https://gateway/remoteDesktopGateway/\r\n"
			       L"  IP config / Connections       : local adapters; netstat-style list filtered by Ports\r\n"
			       L"  Full check                    : runs everything relevant and prints a summary\r\n"
			       L"  Speed test                    : Internet download / upload / latency under load (HTTPS)\r\n"
			       L"  Bandwidth / BW server         : host-to-host TCP up/down + UDP loss/jitter (iperf-style);\r\n"
			       L"                                  run BW server (or QuantaRDP.exe /bwserver) on the far end\r\n"
			       L"  Count 0 = ping until Stop.\r\n\r\n");
			SetFocus(GetDlgItem(dlg, IDC_T_HOST));
			if (t.settings.startBandwidthServer)
				PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_T_BWSERVER, BN_CLICKED), 0);
			else if (t.settings.runRdpCheck)
				PostMessageW(dlg, WM_COMMAND, MAKEWPARAM(IDC_T_RDP, BN_CLICKED), 0);
			return FALSE;
		}

		case WM_DPICHANGED:
			// Windows rescales PerMonitorV2 dialogs itself; refresh our custom font and
			// anchors once that has happened.
			PostMessageW(dlg, WM_APP_DPI, 0, 0);
			return FALSE;

		case WM_APP_DPI:
			ApplyMonoFont();
			t.initRects.clear();
			RecordLayout();
			return TRUE;

		case WM_SIZE:
			Relayout();
			return TRUE;

		case WM_GETMINMAXINFO:
		{
			auto* mmi = (MINMAXINFO*)lp;
			RECT r{ 0, 0, 500, 220 };
			MapDialogRect(dlg, &r);
			mmi->ptMinTrackSize.x = r.right;
			mmi->ptMinTrackSize.y = r.bottom;
			return TRUE;
		}

		case WM_APP_LINE:
		{
			auto* s = (std::wstring*)lp;
			Append(*s);
			delete s;
			return TRUE;
		}

		case WM_APP_DONE:
			SetRunning(false, t.cancel ? L"Stopped." : L"Done.");
			return TRUE;

		case WM_COMMAND:
		{
			const int id = LOWORD(wp);
			if (id >= IDC_T_FIRST && id <= IDC_T_LAST)
			{
				StartTool(id);
				return TRUE;
			}
			switch (id)
			{
				case IDOK: // Enter in an edit box: run the full check
					StartTool(IDC_T_FULL);
					return TRUE;
				case IDC_T_STOP:
					t.cancel = true;
					SetDlgItemTextW(dlg, IDC_T_STATUS, L"Stopping...");
					return TRUE;
				case IDC_T_COPY:
					CopyOutput();
					return TRUE;
				case IDC_T_SAVE:
					SaveOutput();
					return TRUE;
				case IDC_T_CLEAR:
					SetDlgItemTextW(dlg, IDC_T_OUTPUT, L"");
					return TRUE;
				case IDCANCEL:
					t.cancel = true;
					EndDialog(dlg, 0);
					return TRUE;
			}
			break;
		}

		case WM_DESTROY:
			t.cancel = true;
			if (t.worker.joinable())
				t.worker.join(); // probes are bounded by their timeouts
			{
				// drop lines that were still queued for this window
				MSG m;
				while (PeekMessageW(&m, dlg, WM_APP_LINE, WM_APP_LINE, PM_REMOVE))
					delete (std::wstring*)m.lParam;
			}
			if (t.mono)
				DeleteObject(t.mono);
			t.mono = nullptr;
			break;
	}
	return FALSE;
}
} // namespace

int RunToolsWindow(HINSTANCE inst, const ToolsSettings& settings)
{
	t.inst = inst;
	t.settings = settings;
	return (int)DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_TOOLS), nullptr, ToolsProc, 0);
}
