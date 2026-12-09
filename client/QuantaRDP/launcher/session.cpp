// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#include "session.hpp"

#include <commctrl.h>
#include <shellapi.h>
#include <shlwapi.h>

#include <algorithm>
#include <ctime>
#include <cwchar>
#include <fstream>
#include <vector>

#include "classic.hpp"
#include "connectwnd.hpp"
#include "policy.hpp"
#include "resource.h"
#include "store.hpp"

// FreeRDP builds with NONAMELESSUNION, which names TASKDIALOGCONFIG's icon union "u".
#if defined(NONAMELESSUNION)
#define TD_MAIN_ICON(tc) (tc).u.pszMainIcon
#else
#define TD_MAIN_ICON(tc) (tc).pszMainIcon
#endif

namespace
{
// Exit codes of the SDL client (client/SDL/SDL3/sdl_utils.hpp, sdl::error).
enum SessionExit : DWORD
{
	ExitSuccess = 0,
	ExitDisconnect = 1,
	ExitLogoff = 2,
	ExitIdleTimeout = 3,
	ExitLogonTimeout = 4,
	ExitReplaced = 5,
	ExitDenied = 7,
	ExitDeniedFips = 8,
	ExitUserPrivileges = 9,
	ExitFreshCredentials = 10,
	ExitByUser = 11,
	ExitParseArguments = 128,
	ExitConnFailed = 131,
	ExitAuthFailure = 132,
	ExitNegoFailure = 133,
	ExitLogonFailure = 134,
	ExitLockedOut = 135,
	ExitDnsError = 139,
	ExitDnsNotFound = 140,
	ExitConnectFailed = 141,
	ExitTlsFailed = 143,
	ExitInsufficientPrivileges = 144,
	ExitCancelled = 145,
	ExitTransportFailed = 147,
	ExitPasswordExpired = 148,
	ExitPasswordMustChange = 149,
	ExitKdcUnreachable = 150,
	ExitAccountDisabled = 151,
	ExitPasswordCertainlyExpired = 152,
	ExitWrongPassword = 154,
	ExitAccessDenied = 155,
	ExitAccountRestriction = 156,
	ExitAccountExpired = 157,
	ExitLogonTypeNotGranted = 158,
	ExitNoCredentials = 159,
	ExitTargetBooting = 160,
};

std::wstring Widen(const std::string& s)
{
	if (s.empty())
		return {};
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
	std::wstring out((size_t)std::max(n, 0), L'\0');
	if (n > 0)
		MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
	return out;
}

std::string Field(const std::string& line, const char* name)
{
	const auto p = line.find(name);
	if (p == std::string::npos)
		return {};
	const size_t b = p + strlen(name);
	const size_t e = line.find_first_of(" \r\n", b);
	return line.substr(b, e == std::string::npos ? std::string::npos : e - b);
}

std::wstring HostOnly(const std::wstring& hostPort)
{
	if (!hostPort.empty() && hostPort[0] == L'[')
	{
		const auto e = hostPort.find(L']');
		return e == std::wstring::npos ? hostPort : hostPort.substr(1, e - 1);
	}
	const auto c = hostPort.find(L':');
	return (c != std::wstring::npos && hostPort.find(L':', c + 1) == std::wstring::npos) ? hostPort.substr(0, c)
	                                                                                     : hostPort;
}

struct Message
{
	std::wstring title;       // main instruction
	std::wstring body;        // content
	PCWSTR icon = TD_ERROR_ICON;
	bool pqcChoices = false;  // offer "Connect with PQC Preferred"
	bool checkChoice = false; // offer "Check this computer"
};

Message MessageFor(const Profile& p, DWORD code, const SessionOutcome& o)
{
	// Name the PC the way the user sees it: its card name for saved PCs, otherwise the computer.
	const std::wstring host = p.displayName.empty() ? HostOnly(p.host) : p.displayName;
	Message m;
	switch (code)
	{
		case ExitIdleTimeout:
			m.title = L"Your remote session ended";
			m.body = L"The remote session was disconnected because there were no keyboard or mouse inputs for a "
			         L"long period of time.";
			m.icon = TD_INFORMATION_ICON;
			break;
		case ExitLogonTimeout:
			m.title = L"Your remote session ended";
			m.body = L"The remote session ended because the total logon time limit was reached. This limit is "
			         L"set by the server administrator or by network policies.";
			m.icon = TD_INFORMATION_ICON;
			break;
		case ExitReplaced:
			m.title = L"Your remote session ended";
			m.body = L"The remote session was disconnected because another user connected to the session.";
			m.icon = TD_INFORMATION_ICON;
			break;
		case ExitDenied:
		case ExitUserPrivileges:
		case ExitInsufficientPrivileges:
		case ExitAccessDenied:
		case ExitLogonTypeNotGranted:
			m.title = L"The connection was denied";
			m.body = L"The connection was denied because the user account is not authorized for remote login. "
			         L"Ask the administrator of " +
			         host + L" to add the account to the Remote Desktop Users group.";
			break;
		case ExitDeniedFips:
			m.title = L"The connection was denied";
			m.body = L"The remote computer requires FIPS-compliant encryption that this connection does not use.";
			break;
		case ExitFreshCredentials:
		case ExitAuthFailure:
		case ExitLogonFailure:
		case ExitWrongPassword:
		case ExitNoCredentials:
			m.title = L"Your credentials did not work";
			m.body = L"The credentials that were used to connect to " + host +
			         L" did not work. Please enter new credentials.\n\nThe logon attempt failed.";
			if (HasSavedCredentials(p.host))
			{
				// Saved credentials are used once without asking; drop them so the next connection
				// asks again, as Remote Desktop Connection does.
				ForgetCredentials(p.host);
				m.body += L" The saved credentials for this PC were removed.";
			}
			break;
		case ExitLockedOut:
			m.title = L"The user account is locked";
			m.body = L"As a security precaution, the user account has been locked because there were too many "
			         L"logon attempts or password change attempts. Wait a while before trying again, or "
			         L"contact your system administrator.";
			break;
		case ExitAccountDisabled:
		case ExitAccountRestriction:
		case ExitAccountExpired:
			m.title = L"The user account can't sign in";
			m.body = L"The user account is disabled, expired or restricted. Contact your system administrator.";
			break;
		case ExitPasswordExpired:
		case ExitPasswordMustChange:
		case ExitPasswordCertainlyExpired:
			m.title = L"Your password has expired";
			m.body = L"You must change your password before signing in to " + host +
			         L". Change it from a computer on the same domain, then connect again.";
			break;
		case ExitDnsError:
		case ExitDnsNotFound:
			// The DNS name itself is what failed, so show it rather than the card name.
			m.title = L"Remote Desktop can't find the computer \"" + HostOnly(p.host) + L"\"";
			m.body = L"This might mean that \"" + HostOnly(p.host) +
			         L"\" does not belong to the specified network. Verify the computer name and domain "
			         L"that you are trying to connect to.";
			m.checkChoice = true;
			break;
		case ExitKdcUnreachable:
			m.title = L"A domain controller could not be reached";
			m.body = L"The computer can't reach a domain controller (Kerberos KDC) to check your credentials. "
			         L"Check your network or VPN connection.";
			break;
		case ExitTargetBooting:
			m.title = L"The remote computer is starting up";
			m.body = L"The remote computer is still booting. Wait a moment and connect again.";
			m.icon = TD_INFORMATION_ICON;
			break;
		case ExitNegoFailure:
			m.title = L"The security layer could not be negotiated";
			m.body = L"The remote computer and this connection could not agree on a security layer "
			         L"(Network Level Authentication, TLS or RDP security).";
			m.checkChoice = true;
			break;
		case ExitTlsFailed:
			if (p.pqc == PqcPolicy::Require)
			{
				m.title = L"Post-quantum key exchange isn't available on " + host;
				m.body = L"PQC Mode is set to Required for this connection, and the remote computer (or its RD "
				         L"Gateway) did not accept a TLS 1.3 key exchange with ML-KEM (FIPS 203). The "
				         L"connection was stopped before any credentials were sent.";
				m.icon = TD_WARNING_ICON;
				m.pqcChoices = true;
			}
			else
			{
				m.title = L"A secure connection could not be established";
				m.body = L"The TLS handshake with " + host +
				         L" failed. The remote computer may require a protocol or certificate this "
				         L"connection does not allow.";
			}
			m.checkChoice = true;
			break;
		case ExitParseArguments:
			m.title = L"The connection settings are not valid";
			m.body = L"Check the advanced options of this connection (Advanced tab, extra client arguments).";
			break;
		case ExitConnFailed:
		case ExitConnectFailed:
		case ExitTransportFailed:
		default:
			if (o.tlsFailed && p.pqc == PqcPolicy::Require)
				return MessageFor(p, ExitTlsFailed, o);
			m.title = L"Remote Desktop can't connect to the remote computer";
			m.body = L"Remote Desktop can't connect to the remote computer for one of these reasons:\n\n"
			         L"1) Remote access to the server is not enabled\n"
			         L"2) The remote computer is turned off\n"
			         L"3) The remote computer is not available on the network\n\n"
			         L"Make sure the remote computer is turned on and connected to the network, and that "
			         L"remote access is enabled.";
			m.checkChoice = true;
			if (code != ExitConnFailed && code != ExitConnectFailed && code != ExitTransportFailed)
			{
				wchar_t hex[16] = {};
				swprintf_s(hex, L"0x%X", (unsigned)code); // mstsc shows codes in hex
				m.body += L"\n\nError code: " + std::wstring(hex) + L".";
			}
			break;
	}
	return m;
}

enum ButtonIds
{
	IdRetryPreferred = 100,
	IdCheck = 101
};
} // namespace

std::wstring KnownFolder(REFKNOWNFOLDERID id)
{
	PWSTR p = nullptr;
	std::wstring out;
	if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_CREATE, nullptr, &p)))
		out = p;
	CoTaskMemFree(p);
	return out;
}

std::wstring AppDataDir(REFKNOWNFOLDERID base, const wchar_t* sub)
{
	std::wstring dir = KnownFolder(base) + L"\\" DYBER_VENDOR L"\\" DYBER_PRODUCT;
	if (sub)
		dir += std::wstring(L"\\") + sub;
	SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
	return dir;
}

std::wstring LogDir()
{
	return AppDataDir(FOLDERID_LocalAppData, L"logs");
}

std::wstring NowStamp()
{
	wchar_t stamp[32] = {};
	const time_t now = time(nullptr);
	tm local{};
	localtime_s(&local, &now);
	wcsftime(stamp, ARRAYSIZE(stamp), L"%Y-%m-%d %H:%M", &local);
	return stamp;
}

void StartSelf(const std::wstring& args)
{
	wchar_t self[MAX_PATH * 2] = {};
	GetModuleFileNameW(nullptr, self, ARRAYSIZE(self));
	std::wstring cmd = QuoteArg(self) + L" " + args;
	std::vector<wchar_t> buf(cmd.begin(), cmd.end());
	buf.push_back(L'\0');
	STARTUPINFOW si{ sizeof(si) };
	si.dwFlags = STARTF_FORCEOFFFEEDBACK; // no "app starting" spinner on the mouse pointer
	PROCESS_INFORMATION pi{};
	if (CreateProcessW(self, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
	{
		CloseHandle(pi.hThread);
		CloseHandle(pi.hProcess);
	}
}

bool LaunchSession(HWND owner, const Profile& p, const std::wstring& forcedArgs, LaunchedSession& out)
{
	const std::wstring dir = ExeDirectory();
	const std::wstring exe = dir + DYBER_CLIENT_EXE;
	auto error = [owner](const std::wstring& msg) {
		MessageBoxW(owner, msg.c_str(), L"QuantaRDP", MB_OK | MB_ICONERROR);
		return false;
	};
	if (!PathFileExistsW(exe.c_str()))
		return error(L"The remote desktop client was not found:\n" + exe + L"\n\nReinstall QuantaRDP to repair it.");

	// TLS key-exchange policy, applied by OpenSSL inside the client.
	const std::wstring cnf = dir + L"openssl\\pqc-" + PqcPolicyName(p.pqc) + L".cnf";
	if (!PathFileExistsW(cnf.c_str()))
		return error(L"The security policy file is missing:\n" + cnf + L"\n\nReinstall QuantaRDP to repair it.");
	SetEnvironmentVariableW(L"OPENSSL_CONF", cnf.c_str());
	// The session's sign-in prompt offers "Remember me" (Windows Credential Manager) unless the
	// administrator turned it off.
	SetEnvironmentVariableW(L"QUANTARDP_SAVED_CREDENTIALS", AppPolicy().allowSavedCredentials ? L"1" : L"0");
	SetEnvironmentVariableW(L"QUANTARDP_PQC_MODE", PqcPolicyName(p.pqc));
	SetEnvironmentVariableW(L"QUANTARDP_CRED_TARGET", CredentialTarget(p.host).c_str());
	// The launcher explains failures itself (ExplainSessionExit), so the session skips its own.
	SetEnvironmentVariableW(L"QUANTARDP_LAUNCHER", L"1");

	// One log file per session; includes the negotiated TLS protocol, cipher and key-exchange
	// group (e.g. X25519MLKEM768) for auditing and for the home window's status line.
	static int counter = 0;
	wchar_t stamp[32] = {};
	const time_t now = time(nullptr);
	tm local{};
	localtime_s(&local, &now);
	wcsftime(stamp, ARRAYSIZE(stamp), L"%Y%m%d-%H%M%S", &local);
	std::wstring name = std::wstring(L"session-") + stamp;
	if (counter++ > 0)
		name += L"-" + std::to_wstring(counter);
	name += L".log";
	const std::wstring logs = LogDir();
	SetEnvironmentVariableW(L"WLOG_APPENDER", L"FILE");
	SetEnvironmentVariableW(L"WLOG_FILEAPPENDER_OUTPUT_FILE_PATH", logs.c_str());
	SetEnvironmentVariableW(L"WLOG_FILEAPPENDER_OUTPUT_FILE_NAME", name.c_str());
	out.logPath = logs + L"\\" + name;

	std::wstring cmd = QuoteArg(exe);

	// Keep .rdp settings this launcher does not model (RemoteApp, alternate shell, ...) by handing
	// them to the client in a side file; explicit arguments still win.
	if (!p.passthrough.empty())
	{
		const std::wstring sidePath = AppDataDir(FOLDERID_LocalAppData) + L"\\session-extra.rdp";
		std::wstring text;
		for (const auto& l : p.passthrough)
			text += l + L"\r\n";
		HANDLE h = CreateFileW(sidePath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
		                       nullptr);
		if (h != INVALID_HANDLE_VALUE)
		{
			const WCHAR bom = 0xFEFF;
			DWORD written = 0;
			WriteFile(h, &bom, sizeof(bom), &written, nullptr);
			WriteFile(h, text.data(), (DWORD)(text.size() * sizeof(wchar_t)), &written, nullptr);
			CloseHandle(h);
			cmd += L" " + QuoteArg(sidePath);
		}
	}

	for (const auto& a : BuildClientArgs(p, forcedArgs))
		cmd += L" " + QuoteArg(a);

	if (p.runAsAdmin)
	{
		// An elevated process gets a fresh environment, not ours: hand it the variables set above
		// as /quantardp-setenv:NAME=VALUE, which the client applies before anything else.
		std::wstring params;
		for (const wchar_t* name : { L"OPENSSL_CONF", L"QUANTARDP_SAVED_CREDENTIALS", L"QUANTARDP_PQC_MODE",
		                             L"QUANTARDP_CRED_TARGET", L"QUANTARDP_LAUNCHER", L"WLOG_APPENDER",
		                             L"WLOG_FILEAPPENDER_OUTPUT_FILE_PATH", L"WLOG_FILEAPPENDER_OUTPUT_FILE_NAME" })
		{
			wchar_t value[2048] = {};
			const DWORD n = GetEnvironmentVariableW(name, value, ARRAYSIZE(value));
			if (n > 0 && n < ARRAYSIZE(value))
				params += QuoteArg(std::wstring(L"/quantardp-setenv:") + name + L"=" + value) + L" ";
		}
		params += cmd.substr(QuoteArg(exe).size() + 1); // everything after the program name

		SHELLEXECUTEINFOW sei{ sizeof(sei) };
		sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
		sei.hwnd = owner;
		sei.lpVerb = L"runas";
		sei.lpFile = exe.c_str();
		sei.lpParameters = params.c_str();
		sei.lpDirectory = dir.c_str();
		sei.nShow = SW_SHOWNORMAL;
		if (!ShellExecuteExW(&sei) || !sei.hProcess)
		{
			const DWORD err = GetLastError();
			if (err == ERROR_CANCELLED)
				return false; // the user said No to the UAC prompt
			return error(L"Unable to start the remote desktop client as administrator (error " + std::to_wstring(err) +
			             L").");
		}
		out.process = sei.hProcess;
		return true;
	}

	// No "app starting" spinner on the mouse pointer: the Connecting window shows the progress.
	STARTUPINFOW si{ sizeof(si) };
	si.dwFlags = STARTF_FORCEOFFFEEDBACK;
	PROCESS_INFORMATION pi{};
	std::vector<wchar_t> mutableCmd(cmd.begin(), cmd.end());
	mutableCmd.push_back(L'\0');
	if (!CreateProcessW(exe.c_str(), mutableCmd.data(), nullptr, nullptr, FALSE, CREATE_UNICODE_ENVIRONMENT, nullptr,
	                    dir.c_str(), &si, &pi))
		return error(L"Unable to start the remote desktop client (error " + std::to_wstring(GetLastError()) + L").");
	CloseHandle(pi.hThread);
	out.process = pi.hProcess;
	return true;
}

SessionOutcome ReadSessionLog(const std::wstring& path)
{
	SessionOutcome o;
	if (path.empty())
		return o;
	std::ifstream f(path, std::ios::binary);
	if (!f)
		return o;
	std::string line;
	while (std::getline(f, line))
	{
		if (line.find("TLS negotiated:") != std::string::npos)
		{
			o.protocol = Widen(Field(line, "protocol="));
			o.cipher = Widen(Field(line, "cipher="));
			o.group = Widen(Field(line, "group="));
			std::wstring upper = o.group;
			CharUpperBuffW(upper.data(), (DWORD)upper.size());
			o.state = upper.find(L"MLKEM") != std::wstring::npos ? SessionOutcome::State::PostQuantum
			                                                      : SessionOutcome::State::Classical;
		}
		else if (line.find("[ERROR]") != std::string::npos)
		{
			if (line.find("ERRCONNECT_TLS_CONNECT_FAILED") != std::string::npos ||
			    line.find("freerdp_tls_handshake") != std::string::npos)
				o.tlsFailed = true;
			const auto p = line.find("]: ");
			o.lastError = Widen(p == std::string::npos ? line : line.substr(p + 3));
			while (!o.lastError.empty() && (o.lastError.back() == L'\r' || o.lastError.back() == L'\n'))
				o.lastError.pop_back();
		}
	}
	if (o.state == SessionOutcome::State::Unknown && (o.tlsFailed || !o.lastError.empty()))
		o.state = SessionOutcome::State::Failed;
	return o;
}

std::wstring DescribeOutcome(const SessionOutcome& o)
{
	switch (o.state)
	{
		case SessionOutcome::State::PostQuantum:
			return L"Post-quantum (" + o.group + L")";
		case SessionOutcome::State::Classical:
			return L"Classical key exchange (" + o.group + L")";
		case SessionOutcome::State::Failed:
			return o.tlsFailed ? L"Last attempt failed: TLS handshake" : L"Last attempt failed";
		default:
			return L"Not connected yet";
	}
}

FailureAction ExplainSessionExit(HWND owner, const Profile& p, DWORD exitCode, const SessionOutcome& o)
{
	switch (exitCode)
	{
		case ExitSuccess:
		case ExitDisconnect:
		case ExitLogoff:
		case ExitByUser:
		case ExitCancelled:
			return FailureAction::None;
		default:
			break;
	}
	// A session that negotiated TLS and then dropped with an unknown code was a working session;
	// only explain codes we know in that case.
	const Message m = MessageFor(p, exitCode, o);

	std::vector<TASKDIALOG_BUTTON> buttons;
	if (m.pqcChoices)
		buttons.push_back({ IdRetryPreferred, L"Connect with PQC Preferred\nUses ML-KEM when the computer "
		                                      L"supports it and falls back to classical key exchange." });
	if (m.checkChoice)
		buttons.push_back({ IdCheck, L"Check this computer\nOpens Network Tools and runs the RDP / TLS / PQC "
		                             L"check." });

	std::wstring details;
	if (!o.lastError.empty())
		details = L"Details: " + o.lastError;
	if (!o.group.empty())
		details += (details.empty() ? L"" : L"\n") + std::wstring(L"Key exchange: ") + o.group;

	TASKDIALOGCONFIG tc{ sizeof(tc) };
	tc.hwndParent = owner;
	tc.hInstance = GetModuleHandleW(nullptr);
	tc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW |
	             (buttons.empty() ? 0 : TDF_USE_COMMAND_LINKS) | TDF_SIZE_TO_CONTENT;
	tc.pszWindowTitle = L"Remote Desktop Connection";
	TD_MAIN_ICON(tc) = m.icon;
	tc.pszMainInstruction = m.title.c_str();
	tc.pszContent = m.body.c_str();
	tc.dwCommonButtons = TDCBF_CLOSE_BUTTON;
	tc.cButtons = (UINT)buttons.size();
	tc.pButtons = buttons.empty() ? nullptr : buttons.data();
	if (!details.empty())
	{
		tc.pszExpandedInformation = details.c_str();
		tc.pszCollapsedControlText = L"Show details";
		tc.pszExpandedControlText = L"Hide details";
	}
	int pressed = 0;
	if (FAILED(TaskDialogIndirect(&tc, &pressed, nullptr, nullptr)))
	{
		MessageBoxW(owner, (m.title + L"\n\n" + m.body).c_str(), L"Remote Desktop Connection",
		            MB_OK | MB_ICONERROR);
		return FailureAction::None;
	}
	if (pressed == IdRetryPreferred)
		return FailureAction::RetryPreferred;
	if (pressed == IdCheck)
		return FailureAction::OpenTools;
	return FailureAction::None;
}

void WaitAndExplain(LaunchedSession s, Profile p, const std::wstring& forcedArgs)
{
	for (;;)
	{
		const ConnectHandle connecting = ShowConnecting(nullptr, p, s);
		WaitForSingleObject(s.process, INFINITE);
		DWORD code = 0;
		GetExitCodeProcess(s.process, &code);
		CloseHandle(s.process);
		s.process = nullptr;
		if (ConnectCancelled(connecting))
			return;

		const FailureAction a = ExplainSessionExit(nullptr, p, code, ReadSessionLog(s.logPath));
		if (a == FailureAction::OpenTools)
			StartSelf(L"/tools " + QuoteArg(p.host) + L" /check");
		if (a != FailureAction::RetryPreferred)
			return;
		p.pqc = PqcPolicy::Prefer;
		if (!LaunchSession(nullptr, p, forcedArgs, s))
			return;
	}
}
