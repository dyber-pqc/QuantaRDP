// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
// Native Windows dialogs for the QuantaRDP session (see native_dialogs.h).
#include "native_dialogs.h"

#include <windows.h>
#include <objbase.h>
#include <commctrl.h>
#include <wincred.h>

#include <cstdlib>
#include <cstring>
#include <string>

// FreeRDP builds with NONAMELESSUNION, which names TASKDIALOGCONFIG's icon union "u".
#if defined(NONAMELESSUNION)
#define TD_MAIN_ICON(tc) (tc).u.pszMainIcon
#else
#define TD_MAIN_ICON(tc) (tc).pszMainIcon
#endif

namespace
{
// rdp_auth_reason (include/freerdp/freerdp.h)
enum Reason
{
	AuthNla = 0,
	AuthTls = 1,
	AuthRdp = 2,
	GwAuthHttp = 3,
	GwAuthRdg = 4,
	GwAuthRpc = 5,
	AuthSmartcardPin = 6,
	AuthRdstls = 7,
	AuthFidoPin = 8
};

std::wstring Wide(const char* s)
{
	if (!s || !*s)
		return {};
	const int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, nullptr, 0);
	std::wstring out((size_t)(n > 0 ? n - 1 : 0), L'\0');
	if (n > 1)
		MultiByteToWideChar(CP_UTF8, 0, s, -1, out.data(), n);
	return out;
}

char* Utf8Dup(const std::wstring& s)
{
	const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, nullptr, 0, nullptr, nullptr);
	char* out = static_cast<char*>(calloc((size_t)(n > 0 ? n : 1), 1));
	if (out && n > 0)
		WideCharToMultiByte(CP_UTF8, 0, s.c_str(), -1, out, n, nullptr, nullptr);
	return out;
}

std::wstring Env(const wchar_t* name)
{
	wchar_t buf[1024] = {};
	const DWORD n = GetEnvironmentVariableW(name, buf, ARRAYSIZE(buf));
	return (n > 0 && n < ARRAYSIZE(buf)) ? std::wstring(buf, n) : std::wstring();
}

HWND Owner()
{
	HWND w = GetActiveWindow();
	if (!w)
	{
		w = GetForegroundWindow();
		DWORD pid = 0;
		GetWindowThreadProcessId(w, &pid);
		if (pid != GetCurrentProcessId())
			w = nullptr;
	}
	return w;
}

// "Credentials required for <target>" -> <target>
std::wstring TargetFromTitle(const char* title)
{
	const std::wstring t = Wide(title);
	const auto p = t.rfind(L" for ");
	return p == std::wstring::npos ? t : t.substr(p + 5);
}

void SecureClear(std::wstring& s)
{
	SecureZeroMemory(s.data(), s.size() * sizeof(wchar_t));
	s.clear();
}

using TaskDialogIndirectFn = HRESULT(WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);

TaskDialogIndirectFn TaskDialogFn()
{
	static TaskDialogIndirectFn fn = []() -> TaskDialogIndirectFn {
		HMODULE m = GetModuleHandleW(L"comctl32.dll");
		if (!m)
			m = LoadLibraryExW(L"comctl32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
		return m ? reinterpret_cast<TaskDialogIndirectFn>(GetProcAddress(m, "TaskDialogIndirect")) : nullptr;
	}();
	return fn;
}

std::wstring Line(const std::wstring& text, const wchar_t* key)
{
	const auto p = text.find(key);
	if (p == std::wstring::npos)
		return {};
	const size_t b = p + wcslen(key);
	const auto e = text.find(L'\n', b);
	std::wstring v = text.substr(b, e == std::wstring::npos ? std::wstring::npos : e - b);
	const auto f = v.find_first_not_of(L" \t");
	return f == std::wstring::npos ? std::wstring() : v.substr(f);
}
} // namespace

int quantardp_auth_prompt(int reason, const char* title, const char* user, const char* domain, char** outUser,
                          char** outDomain, char** outPassword)
{
	if (!outUser || !outDomain || !outPassword)
		return -1;
	const bool gateway = reason == GwAuthHttp || reason == GwAuthRdg || reason == GwAuthRpc;
	if (!gateway && reason != AuthNla && reason != AuthTls && reason != AuthRdp)
		return -1; // smart card / FIDO PIN, RDSTLS: keep the SDL prompts

	const std::wstring host = TargetFromTitle(title);
	// The launcher passes the saved PC's address (with a non-default port) so Credential Manager
	// entries match what the home window shows; gateway prompts use the gateway's name.
	std::wstring credTarget = gateway ? host : Env(L"QUANTARDP_CRED_TARGET");
	if (credTarget.empty())
		credTarget = host;
	credTarget = L"QuantaRDP/TERMSRV/" + credTarget;
	const bool allowSave = Env(L"QUANTARDP_SAVED_CREDENTIALS") != L"0";

	// Saved credentials are used once per target and process; if they fail, the user is asked.
	static std::wstring usedSaved;
	if (allowSave && _wcsicmp(usedSaved.c_str(), credTarget.c_str()) != 0)
	{
		PCREDENTIALW cred = nullptr;
		if (CredReadW(credTarget.c_str(), CRED_TYPE_GENERIC, 0, &cred))
		{
			usedSaved = credTarget;
			std::wstring u = cred->UserName ? cred->UserName : L"";
			std::wstring pw(reinterpret_cast<const wchar_t*>(cred->CredentialBlob),
			                cred->CredentialBlobSize / sizeof(wchar_t));
			CredFree(cred);
			std::wstring dom;
			const auto bs = u.find(L'\\');
			if (bs != std::wstring::npos)
			{
				dom = u.substr(0, bs);
				u = u.substr(bs + 1);
			}
			*outUser = Utf8Dup(u);
			*outDomain = Utf8Dup(dom);
			*outPassword = Utf8Dup(pw);
			SecureClear(pw);
			return 1;
		}
	}

	std::wstring initialUser = Wide(user);
	const std::wstring initialDomain = Wide(domain);
	if (!initialDomain.empty() && !initialUser.empty() && initialUser.find(L'\\') == std::wstring::npos &&
	    initialUser.find(L'@') == std::wstring::npos)
		initialUser = initialDomain + L"\\" + initialUser;

	const std::wstring message = gateway ? L"These credentials will be used to connect to the RD Gateway " + host + L"."
	                                     : L"These credentials will be used to connect to " + host + L".";
	CREDUI_INFOW info{ sizeof(info) };
	info.hwndParent = Owner();
	info.pszCaptionText = L"Enter your credentials";
	info.pszMessageText = message.c_str();

	// Pre-fill the user name.
	DWORD inSize = 0;
	BYTE* inBuf = nullptr;
	if (!initialUser.empty())
	{
		CredPackAuthenticationBufferW(CRED_PACK_GENERIC_CREDENTIALS, const_cast<LPWSTR>(initialUser.c_str()),
		                              const_cast<LPWSTR>(L""), nullptr, &inSize);
		inBuf = static_cast<BYTE*>(calloc(inSize, 1));
		if (inBuf && !CredPackAuthenticationBufferW(CRED_PACK_GENERIC_CREDENTIALS,
		                                            const_cast<LPWSTR>(initialUser.c_str()), const_cast<LPWSTR>(L""),
		                                            inBuf, &inSize))
		{
			free(inBuf);
			inBuf = nullptr;
			inSize = 0;
		}
	}

	ULONG package = 0;
	LPVOID outBuf = nullptr;
	ULONG outSize = 0;
	BOOL save = FALSE;
	const DWORD flags = CREDUIWIN_GENERIC | (allowSave ? CREDUIWIN_CHECKBOX : 0);
	const DWORD rc = CredUIPromptForWindowsCredentialsW(&info, 0, &package, inBuf, inSize, &outBuf, &outSize,
	                                                    allowSave ? &save : nullptr, flags);
	free(inBuf);
	if (rc == ERROR_CANCELLED)
		return 0;
	if (rc != ERROR_SUCCESS)
		return -1;

	wchar_t u[CREDUI_MAX_USERNAME_LENGTH + 1] = {};
	wchar_t dom[CREDUI_MAX_DOMAIN_TARGET_LENGTH + 1] = {};
	wchar_t pw[CREDUI_MAX_PASSWORD_LENGTH + 1] = {};
	DWORD uLen = ARRAYSIZE(u), dLen = ARRAYSIZE(dom), pLen = ARRAYSIZE(pw);
	const BOOL ok = CredUnPackAuthenticationBufferW(0, outBuf, outSize, u, &uLen, dom, &dLen, pw, &pLen);
	SecureZeroMemory(outBuf, outSize);
	CoTaskMemFree(outBuf);
	if (!ok)
		return -1;

	std::wstring userName = u, domainName = dom, password(pw, wcsnlen(pw, ARRAYSIZE(pw)));
	SecureZeroMemory(pw, sizeof(pw));
	if (domainName.empty())
	{
		const auto bs = userName.find(L'\\');
		if (bs != std::wstring::npos)
		{
			domainName = userName.substr(0, bs);
			userName = userName.substr(bs + 1);
		}
	}

	if (allowSave && save)
	{
		const std::wstring stored = domainName.empty() ? userName : domainName + L"\\" + userName;
		CREDENTIALW cred{};
		cred.Type = CRED_TYPE_GENERIC;
		cred.TargetName = const_cast<LPWSTR>(credTarget.c_str());
		cred.UserName = const_cast<LPWSTR>(stored.c_str());
		cred.CredentialBlob = reinterpret_cast<LPBYTE>(password.data());
		cred.CredentialBlobSize = (DWORD)(password.size() * sizeof(wchar_t));
		cred.Persist = CRED_PERSIST_LOCAL_MACHINE;
		cred.Comment = const_cast<LPWSTR>(L"QuantaRDP saved credentials");
		CredWriteW(&cred, 0);
		usedSaved = credTarget;
	}

	*outUser = Utf8Dup(userName);
	*outDomain = Utf8Dup(domainName);
	*outPassword = Utf8Dup(password);
	SecureClear(password);
	return 1;
}

int quantardp_cert_prompt(const char* title, const char* message)
{
	auto td = TaskDialogFn();
	if (!td)
		return -1;
	const std::wstring t = Wide(title);
	const std::wstring m = Wide(message);
	const bool changed = t.find(L"has changed") != std::wstring::npos;

	std::wstring content;
	if (changed)
		content = L"The certificate presented by the remote computer is not the one it used before. This can mean "
		          L"that someone is intercepting the connection, or that the computer was given a new "
		          L"certificate. Contact the administrator of the remote computer before you connect.";
	else
		content = L"The remote computer could not be authenticated due to problems with its security "
		          L"certificate. It may be unsafe to proceed.";
	const std::wstring cn = Line(m, L"Common Name:");
	const std::wstring issuer = Line(m, L"Issuer:");
	if (!cn.empty())
		content += L"\n\nCertificate name: " + cn;
	if (!issuer.empty())
		content += L"\nIssued by: " + issuer;

	TASKDIALOGCONFIG tc{ sizeof(tc) };
	tc.hwndParent = Owner();
	tc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_EXPAND_FOOTER_AREA;
	tc.pszWindowTitle = L"Remote Desktop Connection";
	TD_MAIN_ICON(tc) = changed ? TD_ERROR_ICON : TD_WARNING_ICON;
	tc.pszMainInstruction = changed ? L"The certificate of the remote computer has changed"
	                                : L"The identity of the remote computer cannot be verified. Do you want to "
	                                  L"connect anyway?";
	tc.pszContent = content.c_str();
	tc.pszExpandedInformation = m.c_str();
	tc.pszCollapsedControlText = L"View certificate details";
	tc.pszExpandedControlText = L"Hide certificate details";
	tc.pszVerificationText = L"Don't ask me again for connections to this computer";
	tc.dwCommonButtons = TDCBF_YES_BUTTON | TDCBF_NO_BUTTON;
	tc.nDefaultButton = changed ? IDNO : IDYES;
	int pressed = 0;
	BOOL remember = FALSE;
	if (FAILED(td(&tc, &pressed, nullptr, &remember)))
		return -1;
	if (pressed != IDYES)
		return 0;
	return remember ? 1 : 2;
}

int quantardp_message_prompt(const char* title, const char* message, int acceptReject)
{
	auto td = TaskDialogFn();
	if (!td)
		return -1;
	const std::wstring t = Wide(title);
	const std::wstring m = Wide(message);
	TASKDIALOGCONFIG tc{ sizeof(tc) };
	tc.hwndParent = Owner();
	tc.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
	tc.pszWindowTitle = L"Remote Desktop Connection";
	TD_MAIN_ICON(tc) = TD_INFORMATION_ICON;
	tc.pszMainInstruction = t.c_str();
	tc.pszContent = m.c_str();
	const TASKDIALOG_BUTTON buttons[] = { { IDOK, L"Accept" }, { IDCANCEL, L"Decline" } };
	if (acceptReject)
	{
		tc.cButtons = 2;
		tc.pButtons = buttons;
	}
	else
		tc.dwCommonButtons = TDCBF_OK_BUTTON;
	int pressed = 0;
	if (FAILED(td(&tc, &pressed, nullptr, nullptr)))
		return -1;
	return pressed == IDOK ? 1 : 0;
}
