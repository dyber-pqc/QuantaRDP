// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
// Certificate validation against the Windows trust store, the same check mstsc
// performs (chain to a trusted root + server-name match). Kept apart from
// tlsprobe.cpp because <wincrypt.h> and OpenSSL headers define clashing names.

#include <windows.h>
#include <wincrypt.h>

#include <string>
#include <vector>

bool VerifyCertWithWindows(const std::vector<std::vector<unsigned char>>& chainDer, const std::wstring& serverName,
                           std::wstring& message)
{
	if (chainDer.empty())
	{
		message = L"server sent no certificate";
		return false;
	}
	PCCERT_CONTEXT leaf = CertCreateCertificateContext(X509_ASN_ENCODING | PKCS_7_ASN_ENCODING, chainDer[0].data(),
	                                                   (DWORD)chainDer[0].size());
	if (!leaf)
	{
		message = L"certificate could not be parsed by Windows";
		return false;
	}
	HCERTSTORE extra = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
	for (size_t i = 1; i < chainDer.size() && extra; i++)
		CertAddEncodedCertificateToStore(extra, X509_ASN_ENCODING, chainDer[i].data(), (DWORD)chainDer[i].size(),
		                                 CERT_STORE_ADD_ALWAYS, nullptr);

	LPSTR usage[] = { const_cast<LPSTR>(szOID_PKIX_KP_SERVER_AUTH) };
	CERT_CHAIN_PARA para{};
	para.cbSize = sizeof(para);
	para.RequestedUsage.dwType = USAGE_MATCH_TYPE_AND;
	para.RequestedUsage.Usage.cUsageIdentifier = 1;
	para.RequestedUsage.Usage.rgpszUsageIdentifier = usage;

	PCCERT_CHAIN_CONTEXT chain = nullptr;
	bool trusted = false;
	if (CertGetCertificateChain(nullptr, leaf, nullptr, extra, &para, CERT_CHAIN_CACHE_END_CERT, nullptr, &chain))
	{
		SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl{};
#ifdef NONAMELESSUNION // set by the FreeRDP build: the size union is named "u"
		ssl.u.cbStruct = sizeof(ssl);
#else
		ssl.cbStruct = sizeof(ssl);
#endif
		ssl.dwAuthType = AUTHTYPE_SERVER;
		ssl.pwszServerName = const_cast<wchar_t*>(serverName.c_str());
		CERT_CHAIN_POLICY_PARA pp{};
		pp.cbSize = sizeof(pp);
		pp.pvExtraPolicyPara = &ssl;
		CERT_CHAIN_POLICY_STATUS st{};
		st.cbSize = sizeof(st);
		if (CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &pp, &st))
		{
			switch ((HRESULT)st.dwError)
			{
				case S_OK:
					trusted = true;
					message = L"trusted, name matches";
					break;
				case CERT_E_UNTRUSTEDROOT:
					message = L"not trusted: issued by an untrusted root (self-signed RDP certificate?) - "
					          L"users will get a certificate prompt";
					break;
				case CERT_E_CN_NO_MATCH:
					message = L"name mismatch: certificate is not valid for \"" + serverName + L"\"";
					break;
				case CERT_E_EXPIRED:
					message = L"expired or not yet valid";
					break;
				case CERT_E_WRONG_USAGE:
					message = L"certificate is not valid for server authentication";
					break;
				case CRYPT_E_REVOKED:
					message = L"certificate has been revoked";
					break;
				default:
				{
					wchar_t* text = nullptr;
					FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
					                   FORMAT_MESSAGE_IGNORE_INSERTS,
					               nullptr, st.dwError, 0, (LPWSTR)&text, 0, nullptr);
					message = text ? text : L"chain policy error";
					if (text)
						LocalFree(text);
					while (!message.empty() && (message.back() == L'\n' || message.back() == L'\r'))
						message.pop_back();
				}
			}
		}
		else
			message = L"chain policy check failed";
		CertFreeCertificateChain(chain);
	}
	else
		message = L"could not build a certificate chain";

	if (extra)
		CertCloseStore(extra, 0);
	CertFreeCertificateContext(leaf);
	return trusted;
}
