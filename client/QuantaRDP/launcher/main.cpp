// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
// QuantaRDP launcher: an mstsc-style connection dialog in front of the FreeRDP
// SDL3 client. It owns connection profiles (.rdp files), admin presets
// (quantardp.ini), the post-quantum TLS policy and per-session logging, then
// starts the client with the matching command line.
//
//   QuantaRDP.exe                    show the connection dialog
//   QuantaRDP.exe file.rdp           connect using file.rdp (like double-clicking in Explorer)
//   QuantaRDP.exe /edit file.rdp     open file.rdp in the dialog
//   QuantaRDP.exe /tools [host]      open the Network Tools window
//   QuantaRDP.exe /bwserver          open Network Tools and start the bandwidth test server

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>

#include <algorithm>
#include <ctime>
#include <string>
#include <vector>

#include "policy.hpp"
#include "profile.hpp"
#include "resource.h"
#include "toolswnd.hpp"

namespace
{
constexpr UINT WM_APP_SETHOST = WM_APP + 1;
constexpr int kMaxMru = 10;
const wchar_t* const kRegKey = L"Software\\" DYBER_VENDOR L"\\" DYBER_PRODUCT;

struct Resolution
{
	int w, h;
};
const Resolution kResolutions[] = { { 1024, 768 },  { 1280, 720 },  { 1280, 800 },  { 1280, 1024 },
	                                { 1366, 768 },  { 1440, 900 },  { 1600, 900 },  { 1680, 1050 },
	                                { 1920, 1080 }, { 1920, 1200 }, { 2560, 1440 }, { 3840, 2160 } };

struct App
{
	HINSTANCE inst = nullptr;
	Policy policy;
	Profile profile;
	HWND main = nullptr;
	HWND tabs = nullptr;
	HWND pages[4] = {};
	std::vector<std::wstring> hostItems; // combo item index -> host
	std::vector<Resolution> resItems;
	HFONT titleFont = nullptr;
};
App g;

// ---------------------------------------------------------------------------
// Paths, registry, small helpers

std::wstring KnownFolder(REFKNOWNFOLDERID id)
{
	PWSTR p = nullptr;
	std::wstring out;
	if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p)))
		out = p;
	CoTaskMemFree(p);
	return out;
}

std::wstring AppDataDir(REFKNOWNFOLDERID base, const wchar_t* sub = nullptr)
{
	std::wstring dir = KnownFolder(base) + L"\\" DYBER_VENDOR L"\\" DYBER_PRODUCT;
	if (sub)
		dir += std::wstring(L"\\") + sub;
	SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
	return dir;
}

std::wstring DefaultRdpPath()
{
	return AppDataDir(FOLDERID_RoamingAppData) + L"\\Default.rdp";
}

std::wstring LogDir()
{
	return AppDataDir(FOLDERID_LocalAppData, L"logs");
}

std::wstring GetText(HWND page, int id)
{
	HWND h = GetDlgItem(page, id);
	const int n = GetWindowTextLengthW(h);
	std::wstring s((size_t)n + 1, L'\0');
	GetWindowTextW(h, s.data(), n + 1);
	s.resize((size_t)n);
	return s;
}

bool Checked(HWND page, int id)
{
	return IsDlgButtonChecked(page, id) == BST_CHECKED;
}

void Check(HWND page, int id, bool on)
{
	CheckDlgButton(page, id, on ? BST_CHECKED : BST_UNCHECKED);
}

void ComboAdd(HWND page, int id, const wchar_t* text)
{
	SendDlgItemMessageW(page, id, CB_ADDSTRING, 0, (LPARAM)text);
}

int ComboSel(HWND page, int id)
{
	return (int)SendDlgItemMessageW(page, id, CB_GETCURSEL, 0, 0);
}

void ComboSetSel(HWND page, int id, int idx)
{
	SendDlgItemMessageW(page, id, CB_SETCURSEL, (WPARAM)idx, 0);
}

void ErrorBox(HWND owner, const std::wstring& msg)
{
	MessageBoxW(owner, msg.c_str(), L"QuantaRDP", MB_OK | MB_ICONERROR);
}

std::vector<std::wstring> LoadMru()
{
	std::vector<std::wstring> out;
	wchar_t buf[8192] = {};
	DWORD size = sizeof(buf) - sizeof(wchar_t) * 2;
	if (RegGetValueW(HKEY_CURRENT_USER, kRegKey, L"MRU", RRF_RT_REG_MULTI_SZ, nullptr, buf, &size) ==
	    ERROR_SUCCESS)
	{
		for (const wchar_t* p = buf; *p; p += wcslen(p) + 1)
			out.emplace_back(p);
	}
	return out;
}

void SaveMru(const std::wstring& host)
{
	auto mru = LoadMru();
	std::vector<std::wstring> next{ host };
	for (const auto& h : mru)
		if (_wcsicmp(h.c_str(), host.c_str()) != 0 && (int)next.size() < kMaxMru)
			next.push_back(h);

	std::wstring multi;
	for (const auto& h : next)
		multi += h + L'\0';
	multi += L'\0';

	HKEY key = nullptr;
	if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
	                    nullptr) == ERROR_SUCCESS)
	{
		RegSetValueExW(key, L"MRU", 0, REG_MULTI_SZ, (const BYTE*)multi.data(),
		               (DWORD)(multi.size() * sizeof(wchar_t)));
		RegCloseKey(key);
	}
}

// ---------------------------------------------------------------------------
// Launch

bool LaunchClient(HWND owner, const Profile& p)
{
	const std::wstring dir = ExeDirectory();
	const std::wstring exe = dir + DYBER_CLIENT_EXE;
	if (!PathFileExistsW(exe.c_str()))
	{
		ErrorBox(owner, L"The remote desktop client was not found:\n" + exe +
		                    L"\n\nReinstall QuantaRDP to repair it.");
		return false;
	}

	// TLS key-exchange policy, applied by OpenSSL inside the client.
	const std::wstring cnf = dir + L"openssl\\pqc-" + PqcPolicyName(p.pqc) + L".cnf";
	if (!PathFileExistsW(cnf.c_str()))
	{
		ErrorBox(owner, L"The security policy file is missing:\n" + cnf +
		                    L"\n\nReinstall QuantaRDP to repair it.");
		return false;
	}
	SetEnvironmentVariableW(L"OPENSSL_CONF", cnf.c_str());

	// One log file per session; includes the negotiated TLS protocol, cipher and
	// key-exchange group (e.g. X25519MLKEM768) for auditing.
	wchar_t stamp[32] = {};
	const time_t now = time(nullptr);
	tm local{};
	localtime_s(&local, &now);
	wcsftime(stamp, ARRAYSIZE(stamp), L"%Y%m%d-%H%M%S", &local);
	SetEnvironmentVariableW(L"WLOG_APPENDER", L"FILE");
	SetEnvironmentVariableW(L"WLOG_FILEAPPENDER_OUTPUT_FILE_PATH", LogDir().c_str());
	SetEnvironmentVariableW(L"WLOG_FILEAPPENDER_OUTPUT_FILE_NAME",
	                        (std::wstring(L"session-") + stamp + L".log").c_str());

	std::wstring cmd = QuoteArg(exe);

	// Keep .rdp settings this launcher does not model (RemoteApp, alternate shell, ...)
	// by handing them to the client in a side file; explicit arguments still win.
	if (!p.passthrough.empty())
	{
		const std::wstring sidePath = AppDataDir(FOLDERID_LocalAppData) + L"\\session-extra.rdp";
		std::wstring text;
		HANDLE h = CreateFileW(sidePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
		                       FILE_ATTRIBUTE_NORMAL, nullptr);
		if (h != INVALID_HANDLE_VALUE)
		{
			for (const auto& l : p.passthrough)
				text += l + L"\r\n";
			const WCHAR bom = 0xFEFF;
			DWORD written = 0;
			WriteFile(h, &bom, sizeof(bom), &written, nullptr);
			WriteFile(h, text.data(), (DWORD)(text.size() * sizeof(wchar_t)), &written, nullptr);
			CloseHandle(h);
			cmd += L" " + QuoteArg(sidePath);
		}
	}

	for (const auto& a : BuildClientArgs(p, g.policy.forcedArgs))
		cmd += L" " + QuoteArg(a);

	STARTUPINFOW si{ sizeof(si) };
	PROCESS_INFORMATION pi{};
	std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
	mutableCmd.push_back(L'\0');
	if (!CreateProcessW(exe.c_str(), mutableCmd.data(), nullptr, nullptr, FALSE,
	                    CREATE_UNICODE_ENVIRONMENT, nullptr, dir.c_str(), &si, &pi))
	{
		ErrorBox(owner, L"Unable to start the remote desktop client (error " +
		                    std::to_wstring(GetLastError()) + L").");
		return false;
	}
	CloseHandle(pi.hThread);
	CloseHandle(pi.hProcess);
	return true;
}

// ---------------------------------------------------------------------------
// Profile <-> UI

void FillHostCombo(HWND page)
{
	SendDlgItemMessageW(page, IDC_HOST, CB_RESETCONTENT, 0, 0);
	g.hostItems.clear();
	for (const auto& s : g.policy.servers)
	{
		const std::wstring label = (s.name == s.host) ? s.host : s.name + L"  (" + s.host + L")";
		ComboAdd(page, IDC_HOST, label.c_str());
		g.hostItems.push_back(s.host);
	}
	for (const auto& h : LoadMru())
	{
		bool dup = false;
		for (const auto& x : g.hostItems)
			dup = dup || _wcsicmp(x.c_str(), h.c_str()) == 0;
		if (!dup)
		{
			ComboAdd(page, IDC_HOST, h.c_str());
			g.hostItems.push_back(h);
		}
	}
}

void UpdatePqcInfo()
{
	HWND adv = g.pages[3];
	const wchar_t* text = L"";
	switch (ComboSel(adv, IDC_PQC))
	{
		case 0:
			text = L"Offers hybrid X25519+ML-KEM-768 first and falls back to classical key "
			       L"exchange if the host or gateway does not support it.";
			break;
		case 1:
			text = L"TLS 1.3 with ML-KEM hybrid key exchange only. Connections to hosts or "
			       L"gateways without post-quantum support will fail.";
			break;
		case 2:
			text = L"Classical key exchange only (X25519 / ECDHE). Use for troubleshooting.";
			break;
	}
	SetDlgItemTextW(adv, IDC_PQC_INFO, text);
}

void UpdateEnables()
{
	HWND disp = g.pages[1];
	const bool windowed = Checked(disp, IDC_WINDOWED) && !Checked(disp, IDC_MULTIMON);
	EnableWindow(GetDlgItem(disp, IDC_RESOLUTION), windowed);
	EnableWindow(GetDlgItem(disp, IDC_WINDOWED), !Checked(disp, IDC_MULTIMON));

	HWND adv = g.pages[3];
	const bool gwLocked = g.policy.lockGateway;
	EnableWindow(GetDlgItem(adv, IDC_GW_MODE), !gwLocked);
	EnableWindow(GetDlgItem(adv, IDC_GW_HOST), !gwLocked && ComboSel(adv, IDC_GW_MODE) != 0);
	EnableWindow(GetDlgItem(adv, IDC_PQC), !g.policy.lockPqc);
	const int extraShow = g.policy.lockExtraArgs ? SW_HIDE : SW_SHOW;
	ShowWindow(GetDlgItem(adv, IDC_EXTRA), extraShow);
	ShowWindow(GetDlgItem(adv, IDC_EXTRA_LABEL), extraShow);
}

void ProfileToUi(const Profile& p)
{
	HWND gen = g.pages[0], disp = g.pages[1], res = g.pages[2], adv = g.pages[3];

	FillHostCombo(gen);
	SetDlgItemTextW(gen, IDC_HOST, p.host.c_str());
	SetDlgItemTextW(gen, IDC_USER, p.user.c_str());

	std::wstring info;
	if (g.policy.sourcePath.empty())
		info = L"No managed settings file found. Using built-in defaults.";
	else
	{
		info = L"Defaults loaded from " + g.policy.sourcePath + L".";
		if (g.policy.lockGateway || g.policy.lockPqc)
			info += L" Some options are set by your administrator.";
	}
	SetDlgItemTextW(gen, IDC_POLICY_INFO, info.c_str());

	CheckRadioButton(disp, IDC_FULLSCREEN, IDC_WINDOWED, p.fullScreen ? IDC_FULLSCREEN : IDC_WINDOWED);
	SendDlgItemMessageW(disp, IDC_RESOLUTION, CB_RESETCONTENT, 0, 0);
	g.resItems.assign(std::begin(kResolutions), std::end(kResolutions));
	bool found = false;
	for (const auto& r : g.resItems)
		found = found || (r.w == p.width && r.h == p.height);
	if (!found && p.width > 0 && p.height > 0)
		g.resItems.push_back({ p.width, p.height });
	int sel = 0;
	for (size_t i = 0; i < g.resItems.size(); i++)
	{
		const auto& r = g.resItems[i];
		ComboAdd(disp, IDC_RESOLUTION, (std::to_wstring(r.w) + L" x " + std::to_wstring(r.h)).c_str());
		if (r.w == p.width && r.h == p.height)
			sel = (int)i;
	}
	ComboSetSel(disp, IDC_RESOLUTION, sel);
	Check(disp, IDC_MULTIMON, p.multimon);
	Check(disp, IDC_DYNRES, p.dynamicResolution);

	ComboSetSel(res, IDC_AUDIO, (int)p.audio);
	Check(res, IDC_MIC, p.microphone);
	Check(res, IDC_CLIPBOARD, p.clipboard);
	Check(res, IDC_PRINTERS, p.printers);
	Check(res, IDC_SMARTCARDS, p.smartcards);
	Check(res, IDC_DRIVES, p.drives);

	ComboSetSel(adv, IDC_GW_MODE, (int)p.gatewayMode);
	SetDlgItemTextW(adv, IDC_GW_HOST, p.gatewayHost.c_str());
	ComboSetSel(adv, IDC_PQC, (int)p.pqc);
	SetDlgItemTextW(adv, IDC_EXTRA, p.extraArgs.c_str());

	UpdatePqcInfo();
	UpdateEnables();
}

Profile UiToProfile()
{
	HWND gen = g.pages[0], disp = g.pages[1], res = g.pages[2], adv = g.pages[3];
	Profile p = g.profile; // keeps passthrough lines

	p.host = GetText(gen, IDC_HOST);
	p.user = GetText(gen, IDC_USER);

	p.fullScreen = Checked(disp, IDC_FULLSCREEN);
	const int r = ComboSel(disp, IDC_RESOLUTION);
	if (r >= 0 && r < (int)g.resItems.size())
	{
		p.width = g.resItems[(size_t)r].w;
		p.height = g.resItems[(size_t)r].h;
	}
	p.multimon = Checked(disp, IDC_MULTIMON);
	p.dynamicResolution = Checked(disp, IDC_DYNRES);

	p.audio = (AudioMode)std::max(0, ComboSel(res, IDC_AUDIO));
	p.microphone = Checked(res, IDC_MIC);
	p.clipboard = Checked(res, IDC_CLIPBOARD);
	p.printers = Checked(res, IDC_PRINTERS);
	p.smartcards = Checked(res, IDC_SMARTCARDS);
	p.drives = Checked(res, IDC_DRIVES);

	p.gatewayMode = (GatewayMode)std::max(0, ComboSel(adv, IDC_GW_MODE));
	p.gatewayHost = GetText(adv, IDC_GW_HOST);
	if (p.gatewayHost.empty())
		p.gatewayMode = GatewayMode::None;
	p.pqc = (PqcPolicy)std::max(0, ComboSel(adv, IDC_PQC));
	p.extraArgs = GetText(adv, IDC_EXTRA);

	g.policy.enforce(p);
	return p;
}

// ---------------------------------------------------------------------------
// Dialogs

INT_PTR CALLBACK PageProc(HWND page, UINT msg, WPARAM wp, LPARAM)
{
	switch (msg)
	{
		case WM_INITDIALOG:
			EnableThemeDialogTexture(page, ETDT_ENABLETAB);
			return TRUE;
		case WM_COMMAND:
			switch (LOWORD(wp))
			{
				case IDC_HOST:
					if (HIWORD(wp) == CBN_SELCHANGE)
						PostMessageW(g.main, WM_APP_SETHOST, (WPARAM)ComboSel(page, IDC_HOST), 0);
					break;
				case IDC_FULLSCREEN:
				case IDC_WINDOWED:
				case IDC_MULTIMON:
					UpdateEnables();
					break;
				case IDC_GW_MODE:
					if (HIWORD(wp) == CBN_SELCHANGE)
						UpdateEnables();
					break;
				case IDC_PQC:
					if (HIWORD(wp) == CBN_SELCHANGE)
						UpdatePqcInfo();
					break;
				case IDC_OPENLOGS:
					ShellExecuteW(page, L"open", LogDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
					break;
			}
			break;
	}
	return FALSE;
}

void ShowPage(int idx)
{
	for (int i = 0; i < 4; i++)
		ShowWindow(g.pages[i], i == idx ? SW_SHOW : SW_HIDE);
}

void LayoutPages()
{
	RECT rc;
	GetWindowRect(g.tabs, &rc);
	MapWindowPoints(nullptr, g.main, (POINT*)&rc, 2);
	TabCtrl_AdjustRect(g.tabs, FALSE, &rc);
	for (HWND p : g.pages)
		SetWindowPos(p, HWND_TOP, rc.left, rc.top, rc.right - rc.left, rc.bottom - rc.top,
		             SWP_NOACTIVATE);
}

bool PickRdpFile(HWND owner, bool save, std::wstring& path)
{
	wchar_t buf[MAX_PATH * 2] = {};
	if (save)
	{
		std::wstring name = GetText(g.pages[0], IDC_HOST);
		for (auto& c : name)
			if (wcschr(L"\\/:*?\"<>|", c))
				c = L'_';
		wcsncpy_s(buf, name.empty() ? L"Connection" : name.c_str(), _TRUNCATE);
	}
	const std::wstring initial = KnownFolder(FOLDERID_Documents);

	OPENFILENAMEW ofn{ sizeof(ofn) };
	ofn.hwndOwner = owner;
	ofn.lpstrFilter = L"Remote Desktop Files (*.rdp)\0*.rdp\0All Files (*.*)\0*.*\0";
	ofn.lpstrFile = buf;
	ofn.nMaxFile = ARRAYSIZE(buf);
	ofn.lpstrDefExt = L"rdp";
	ofn.lpstrInitialDir = initial.c_str();
	ofn.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST |
	            (save ? OFN_OVERWRITEPROMPT : OFN_FILEMUSTEXIST);
	const BOOL ok = save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn);
	if (ok)
		path = buf;
	return ok != FALSE;
}

INT_PTR CALLBACK MainProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
	switch (msg)
	{
		case WM_INITDIALOG:
		{
			g.main = dlg;
			HICON big = (HICON)LoadImageW(g.inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
			                              GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), 0);
			HICON smallIcon = (HICON)LoadImageW(g.inst, MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON,
			                                GetSystemMetrics(SM_CXSMICON),
			                                GetSystemMetrics(SM_CYSMICON), 0);
			SendMessageW(dlg, WM_SETICON, ICON_BIG, (LPARAM)big);
			SendMessageW(dlg, WM_SETICON, ICON_SMALL, (LPARAM)smallIcon);

			LOGFONTW lf{};
			GetObjectW((HFONT)SendMessageW(dlg, WM_GETFONT, 0, 0), sizeof(lf), &lf);
			lf.lfHeight = lf.lfHeight * 3 / 2;
			lf.lfWeight = FW_SEMIBOLD;
			g.titleFont = CreateFontIndirectW(&lf);
			SendDlgItemMessageW(dlg, IDC_TITLE, WM_SETFONT, (WPARAM)g.titleFont, TRUE);
			std::wstring sub = L"Post-Quantum Remote Desktop • Dyber, Inc. • dyber.org • v" DYBER_VERSION;
			SetDlgItemTextW(dlg, IDC_SUBTITLE, sub.c_str());

			g.tabs = GetDlgItem(dlg, IDC_TABS);
			const wchar_t* names[] = { L"General", L"Display", L"Local Resources", L"Advanced" };
			const int ids[] = { IDD_GENERAL, IDD_DISPLAY, IDD_RESOURCES, IDD_ADVANCED };
			for (int i = 0; i < 4; i++)
			{
				TCITEMW ti{ TCIF_TEXT };
				ti.pszText = const_cast<wchar_t*>(names[i]);
				TabCtrl_InsertItem(g.tabs, i, &ti);
				g.pages[i] = CreateDialogParamW(g.inst, MAKEINTRESOURCEW(ids[i]), dlg, PageProc, 0);
			}

			ComboAdd(g.pages[2], IDC_AUDIO, L"On this computer");
			ComboAdd(g.pages[2], IDC_AUDIO, L"On the remote computer");
			ComboAdd(g.pages[2], IDC_AUDIO, L"Do not play");
			ComboAdd(g.pages[3], IDC_GW_MODE, L"Do not use an RD Gateway server");
			ComboAdd(g.pages[3], IDC_GW_MODE, L"Always use this RD Gateway server");
			ComboAdd(g.pages[3], IDC_GW_MODE, L"Use only if a direct connection fails");
			ComboAdd(g.pages[3], IDC_PQC, L"Preferred (recommended)");
			ComboAdd(g.pages[3], IDC_PQC, L"Required");
			ComboAdd(g.pages[3], IDC_PQC, L"Off (classical only)");

			LayoutPages();
			ShowPage(0);
			ProfileToUi(g.profile);
			SetFocus(GetDlgItem(g.pages[0], IDC_HOST));
			return FALSE;
		}

		case WM_DPICHANGED_AFTERPARENT:
		case WM_SIZE:
			if (g.tabs)
				LayoutPages();
			break;

		case WM_NOTIFY:
		{
			const auto* hdr = (const NMHDR*)lp;
			if (hdr->idFrom == IDC_TABS && hdr->code == TCN_SELCHANGE)
				ShowPage(TabCtrl_GetCurSel(g.tabs));
			break;
		}

		case WM_APP_SETHOST:
		{
			const size_t i = (size_t)wp;
			if (i < g.hostItems.size())
				SetDlgItemTextW(g.pages[0], IDC_HOST, g.hostItems[i].c_str());
			return TRUE;
		}

		case WM_COMMAND:
			switch (LOWORD(wp))
			{
				case IDOK:
				{
					Profile p = UiToProfile();
					if (p.host.empty())
					{
						TabCtrl_SetCurSel(g.tabs, 0);
						ShowPage(0);
						ErrorBox(dlg, L"Enter the name or address of the remote computer.");
						SetFocus(GetDlgItem(g.pages[0], IDC_HOST));
						return TRUE;
					}
					std::wstring err;
					SaveRdpFile(DefaultRdpPath(), p, err); // remember last settings, like mstsc
					SaveMru(p.host);
					if (LaunchClient(dlg, p))
						EndDialog(dlg, IDOK);
					return TRUE;
				}
				case IDCANCEL:
					EndDialog(dlg, IDCANCEL);
					return TRUE;
				case IDC_OPEN:
				{
					std::wstring path, err;
					if (PickRdpFile(dlg, false, path))
					{
						Profile p = g.policy.defaults;
						if (!LoadRdpFile(path, p, err))
							ErrorBox(dlg, err);
						else
						{
							g.policy.enforce(p);
							g.profile = p;
							ProfileToUi(p);
						}
					}
					return TRUE;
				}
				case IDC_TOOLS:
				{
					// Separate process so the tools stay open after Connect closes this dialog.
					wchar_t self[MAX_PATH * 2] = {};
					GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
					std::wstring cmd = QuoteArg(self) + L" /tools";
					const std::wstring host = GetText(g.pages[0], IDC_HOST);
					if (!host.empty())
						cmd += L" " + QuoteArg(host);
					std::vector<wchar_t> buf(cmd.begin(), cmd.end());
					buf.push_back(L'\0');
					STARTUPINFOW si{ sizeof(si) };
					PROCESS_INFORMATION pi{};
					if (CreateProcessW(self, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
					{
						CloseHandle(pi.hThread);
						CloseHandle(pi.hProcess);
					}
					return TRUE;
				}
				case IDC_SAVEAS:
				{
					std::wstring path, err;
					if (PickRdpFile(dlg, true, path))
					{
						if (!SaveRdpFile(path, UiToProfile(), err))
							ErrorBox(dlg, err);
					}
					return TRUE;
				}
			}
			break;

		case WM_DESTROY:
			if (g.titleFont)
				DeleteObject(g.titleFont);
			break;
	}
	return FALSE;
}
} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
	g.inst = inst;
	CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	INITCOMMONCONTROLSEX icc{ sizeof(icc), ICC_TAB_CLASSES | ICC_STANDARD_CLASSES };
	InitCommonControlsEx(&icc);

	g.policy = LoadPolicy();
	g.profile = g.policy.defaults;

	// Parse command line: [/edit] [file.rdp]
	int argc = 0;
	LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
	std::wstring rdpFile;
	bool edit = false, tools = false, bwServer = false;
	for (int i = 1; argv && i < argc; i++)
	{
		if (_wcsicmp(argv[i], L"/edit") == 0)
			edit = true;
		else if (_wcsicmp(argv[i], L"/tools") == 0)
			tools = true;
		else if (_wcsicmp(argv[i], L"/bwserver") == 0)
			tools = bwServer = true;
		else
			rdpFile = argv[i];
	}
	if (argv)
		LocalFree(argv);

	if (tools)
	{
		ToolsSettings ts;
		ts.host = rdpFile; // the optional argument is a host here
		ts.speedDownUrl = g.policy.speedDownUrl;
		ts.speedUpUrl = g.policy.speedUpUrl;
		ts.speedStreams = g.policy.speedStreams;
		ts.bandwidthPort = g.policy.bandwidthPort;
		ts.startBandwidthServer = bwServer;
		const int rc = RunToolsWindow(inst, ts);
		CoUninitialize();
		return rc;
	}

	std::wstring err;
	if (!rdpFile.empty())
	{
		Profile p = g.policy.defaults;
		if (!LoadRdpFile(rdpFile, p, err))
		{
			ErrorBox(nullptr, err);
			return 1;
		}
		g.policy.enforce(p);
		g.profile = p;
		if (!edit && !p.host.empty())
			return LaunchClient(nullptr, p) ? 0 : 1;
	}
	else if (PathFileExistsW(DefaultRdpPath().c_str()))
	{
		Profile p = g.policy.defaults;
		if (LoadRdpFile(DefaultRdpPath(), p, err))
		{
			g.policy.enforce(p);
			g.profile = p;
		}
	}

	DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_MAIN), nullptr, MainProc, 0);
	CoUninitialize();
	return 0;
}
