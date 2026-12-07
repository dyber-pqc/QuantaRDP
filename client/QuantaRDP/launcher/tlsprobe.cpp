// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
// RDP / TLS / HTTP(S) probes for the QuantaRDP network tools.
//
// RDP probe: TCP connect -> X.224 Connection Request with RDP_NEG_REQ
// (TLS | CredSSP | CredSSP-EarlyUserAuth) -> parse the server's choice -> TLS
// handshake with the same key-exchange groups the client offers, then a second
// handshake restricted to ML-KEM hybrids to test the "Require" policy.

#include "netdiag.hpp"

#include <windows.h>

#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>
#include <openssl/x509v3.h>

#include <algorithm>
#include <cstdio>

namespace
{
// Must match quantardp/openssl/pqc-preferred.cnf and pqc-required.cnf.
const char* kGroupsPrefer = "?*X25519MLKEM768:?SecP256r1MLKEM768:?SecP384r1MLKEM1024 / ?*X25519:?secp256r1 / "
                            "?secp384r1:?secp521r1";
const char* kGroupsRequire = "*X25519MLKEM768:SecP256r1MLKEM768:SecP384r1MLKEM1024";

std::wstring A(const char* s)
{
	return Utf8ToW(s ? s : "");
}

std::wstring Fmt(const wchar_t* f, ...)
{
	wchar_t buf[1024];
	va_list ap;
	va_start(ap, f);
	_vsnwprintf_s(buf, _countof(buf), _TRUNCATE, f, ap);
	va_end(ap);
	return buf;
}

std::wstring OpenSslErrors()
{
	std::string out;
	unsigned long e;
	while ((e = ERR_get_error()) != 0)
	{
		char buf[256];
		ERR_error_string_n(e, buf, sizeof(buf));
		if (!out.empty())
			out += "; ";
		out += buf;
	}
	return Utf8ToW(out);
}

std::wstring BioToString(BIO* b)
{
	char* data = nullptr;
	const long n = BIO_get_mem_data(b, &data);
	return Utf8ToW(std::string(data, (size_t)std::max(0L, n)));
}

std::wstring NameToString(const X509_NAME* n)
{
	BIO* b = BIO_new(BIO_s_mem());
	X509_NAME_print_ex(b, n, 0, XN_FLAG_ONELINE & ~ASN1_STRFLGS_ESC_MSB);
	std::wstring s = BioToString(b);
	BIO_free(b);
	return s;
}

std::wstring TimeToString(const ASN1_TIME* t)
{
	BIO* b = BIO_new(BIO_s_mem());
	ASN1_TIME_print(b, t);
	std::wstring s = BioToString(b);
	BIO_free(b);
	return s;
}

void SetTimeouts(SOCKET s, int ms)
{
	DWORD v = (DWORD)ms;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&v, sizeof(v));
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&v, sizeof(v));
}

bool RecvAll(SOCKET s, unsigned char* buf, int len)
{
	int got = 0;
	while (got < len)
	{
		const int n = recv(s, (char*)buf + got, len - got, 0);
		if (n <= 0)
			return false;
		got += n;
	}
	return true;
}

struct TlsInfo
{
	bool ok = false;
	std::wstring error, version, cipher, group;
	std::vector<std::vector<unsigned char>> chainDer;
	std::wstring subject, issuer, notBefore, notAfter, sigAlg, key, sans, sha256;
	bool expired = false;
};

/* TLS handshake on a connected socket. On success, keeps ssl/ctx in *keepSsl / *keepCtx if given. */
bool TlsHandshake(SOCKET s, const std::wstring& host, bool requirePqc, TlsInfo& info, SSL** keepSsl = nullptr,
                  SSL_CTX** keepCtx = nullptr)
{
	ERR_clear_error();
	SSL_CTX* ctx = SSL_CTX_new(TLS_client_method());
	if (!ctx)
	{
		info.error = L"SSL_CTX_new failed: " + OpenSslErrors();
		return false;
	}
	SSL_CTX_set_min_proto_version(ctx, requirePqc ? TLS1_3_VERSION : TLS1_2_VERSION);
	SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, nullptr); // trust is checked against the Windows store
	if (SSL_CTX_set1_groups_list(ctx, requirePqc ? kGroupsRequire : kGroupsPrefer) != 1)
	{
		info.error = L"This OpenSSL build does not support ML-KEM groups: " + OpenSslErrors();
		SSL_CTX_free(ctx);
		return false;
	}
	SSL* ssl = SSL_new(ctx);
	SSL_set_fd(ssl, (int)s);
	const std::string sni = WToUtf8(host);
	if (!IsIpLiteral(host))
		SSL_set_tlsext_host_name(ssl, sni.c_str());

	const int rc = SSL_connect(ssl);
	if (rc != 1)
	{
		const int e = SSL_get_error(ssl, rc);
		std::wstring detail = OpenSslErrors();
		if (detail.empty())
			detail = (e == SSL_ERROR_SYSCALL) ? L"connection closed or timed out during handshake"
			                                  : Fmt(L"SSL error %d", e);
		info.error = detail;
		SSL_free(ssl);
		SSL_CTX_free(ctx);
		return false;
	}

	info.ok = true;
	info.version = A(SSL_get_version(ssl));
	info.cipher = A(SSL_get_cipher_name(ssl));
	const char* g = SSL_get0_group_name(ssl);
	info.group = g ? A(g) : L"(none - RSA key transport?)";

	if (STACK_OF(X509)* chain = SSL_get_peer_cert_chain(ssl))
	{
		for (int i = 0; i < sk_X509_num(chain); i++)
		{
			X509* c = sk_X509_value(chain, i);
			const int len = i2d_X509(c, nullptr);
			if (len <= 0)
				continue;
			std::vector<unsigned char> der((size_t)len);
			unsigned char* p = der.data();
			i2d_X509(c, &p);
			info.chainDer.push_back(std::move(der));
		}
	}
	if (X509* leaf = SSL_get1_peer_certificate(ssl))
	{
		info.subject = NameToString(X509_get_subject_name(leaf));
		info.issuer = NameToString(X509_get_issuer_name(leaf));
		info.notBefore = TimeToString(X509_get0_notBefore(leaf));
		info.notAfter = TimeToString(X509_get0_notAfter(leaf));
		info.expired = X509_cmp_current_time(X509_get0_notAfter(leaf)) < 0;
		info.sigAlg = A(OBJ_nid2ln(X509_get_signature_nid(leaf)));
		if (EVP_PKEY* pk = X509_get0_pubkey(leaf))
			info.key = A(EVP_PKEY_get0_type_name(pk)) + Fmt(L" %d bits", EVP_PKEY_get_bits(pk));
		if (auto* names = (GENERAL_NAMES*)X509_get_ext_d2i(leaf, NID_subject_alt_name, nullptr, nullptr))
		{
			for (int i = 0; i < sk_GENERAL_NAME_num(names); i++)
			{
				const GENERAL_NAME* gn = sk_GENERAL_NAME_value(names, i);
				if (gn->type == GEN_DNS)
					info.sans += (info.sans.empty() ? L"" : L", ") +
					             Utf8ToW(std::string((const char*)ASN1_STRING_get0_data(gn->d.dNSName),
					                                 (size_t)ASN1_STRING_length(gn->d.dNSName)));
				else if (gn->type == GEN_IPADD && gn->d.iPAddress->length == 4)
				{
					const unsigned char* b = ASN1_STRING_get0_data(gn->d.iPAddress);
					info.sans += (info.sans.empty() ? L"" : L", ") + Fmt(L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
				}
			}
			GENERAL_NAMES_free(names);
		}
		unsigned char md[EVP_MAX_MD_SIZE];
		unsigned int mdLen = 0;
		if (X509_digest(leaf, EVP_sha256(), md, &mdLen))
			for (unsigned i = 0; i < mdLen; i++)
				info.sha256 += Fmt(i ? L":%02X" : L"%02X", md[i]);
		X509_free(leaf);
	}

	if (keepSsl && keepCtx)
	{
		*keepSsl = ssl;
		*keepCtx = ctx;
	}
	else
	{
		SSL_shutdown(ssl);
		SSL_free(ssl);
		SSL_CTX_free(ctx);
	}
	return true;
}

bool IsPqcGroup(const std::wstring& g)
{
	return g.find(L"MLKEM") != std::wstring::npos;
}

void PrintTls(const TlsInfo& t, const std::wstring& host, const DiagContext& ctx, RdpTlsSummary* sum)
{
	ctx.line(L"  TLS protocol    : " + t.version);
	ctx.line(L"  Cipher          : " + t.cipher);
	ctx.line(L"  Key exchange    : " + t.group +
	         (IsPqcGroup(t.group) ? L"   ✓ post-quantum hybrid (ML-KEM, FIPS 203)"
	                              : L"   ✗ classical (not post-quantum)"));
	ctx.line(L"  Certificate     : " + t.subject);
	ctx.line(L"    Issuer        : " + t.issuer);
	ctx.line(L"    Valid         : " + t.notBefore + L"  ->  " + t.notAfter + (t.expired ? L"   ✗ EXPIRED" : L""));
	ctx.line(L"    Signature     : " + t.sigAlg + L"   Public key: " + t.key);
	if (!t.sans.empty())
		ctx.line(L"    Names (SAN)   : " + t.sans);
	ctx.line(L"    SHA-256       : " + t.sha256);
	std::wstring msg;
	const bool trusted = VerifyCertWithWindows(t.chainDer, host, msg);
	ctx.line(std::wstring(L"  Windows trust   : ") + (trusted ? L"✓ " : L"✗ ") + msg);
	if (sum)
	{
		sum->tlsOk = true;
		sum->tlsVersion = t.version;
		sum->group = t.group;
		sum->pqc = IsPqcGroup(t.group);
		sum->certTrusted = trusted;
		sum->certMessage = msg;
	}
}

const wchar_t* ProtocolName(uint32_t p)
{
	switch (p)
	{
		case 0:
			return L"Standard RDP Security (legacy, no TLS)";
		case 1:
			return L"TLS (no NLA)";
		case 2:
			return L"CredSSP / NLA";
		case 4:
			return L"RDSTLS";
		case 8:
			return L"CredSSP / NLA with Early User Authorization";
		case 0x10:
			return L"RDS AAD Auth (Entra ID)";
		default:
			return L"unknown";
	}
}

const wchar_t* FailureName(uint32_t f)
{
	switch (f)
	{
		case 1:
			return L"SSL_REQUIRED_BY_SERVER";
		case 2:
			return L"SSL_NOT_ALLOWED_BY_SERVER";
		case 3:
			return L"SSL_CERT_NOT_ON_SERVER";
		case 4:
			return L"INCONSISTENT_FLAGS";
		case 5:
			return L"HYBRID_REQUIRED_BY_SERVER (NLA required)";
		case 6:
			return L"SSL_WITH_USER_AUTH_REQUIRED_BY_SERVER";
		default:
			return L"unknown failure";
	}
}

/* X.224 Connection Request with RDP_NEG_REQ. Returns false on transport/parse error. */
bool RdpNegotiate(SOCKET s, uint32_t requested, bool& isFailure, uint32_t& value, uint8_t& flags, bool& hasNeg,
                  std::wstring& err)
{
	const unsigned char req[19] = { 0x03, 0x00, 0x00, 0x13,                         // TPKT, length 19
		                            0x0E, 0xE0, 0x00, 0x00, 0x00, 0x00, 0x00,       // X.224 CR TPDU
		                            0x01, 0x00, 0x08, 0x00,                         // RDP_NEG_REQ, flags, length 8
		                            (unsigned char)(requested & 0xFF), (unsigned char)((requested >> 8) & 0xFF),
		                            (unsigned char)((requested >> 16) & 0xFF), (unsigned char)(requested >> 24) };
	if (send(s, (const char*)req, sizeof(req), 0) != (int)sizeof(req))
	{
		err = L"send failed: " + WsaErrorText(WSAGetLastError());
		return false;
	}
	unsigned char hdr[4];
	if (!RecvAll(s, hdr, 4))
	{
		err = L"no response to the RDP connection request (" + WsaErrorText(WSAGetLastError()) +
		      L") - is this an RDP port?";
		return false;
	}
	if (hdr[0] != 0x03)
	{
		err = Fmt(L"not an RDP server (first byte 0x%02X; TLS/HTTP service on this port?)", hdr[0]);
		return false;
	}
	const int total = (hdr[2] << 8) | hdr[3];
	if (total < 11 || total > 512)
	{
		err = Fmt(L"invalid TPKT length %d", total);
		return false;
	}
	unsigned char body[512];
	if (!RecvAll(s, body, total - 4))
	{
		err = L"truncated RDP response";
		return false;
	}
	if ((body[1] & 0xF0) != 0xD0)
	{
		err = Fmt(L"unexpected X.224 TPDU 0x%02X (expected Connection Confirm)", body[1]);
		return false;
	}
	hasNeg = (total - 4) >= 7 + 8;
	if (hasNeg)
	{
		const unsigned char* n = body + 7;
		isFailure = n[0] == 0x03;
		flags = n[1];
		value = (uint32_t)n[4] | ((uint32_t)n[5] << 8) | ((uint32_t)n[6] << 16) | ((uint32_t)n[7] << 24);
	}
	return true;
}
} // namespace

bool ProbeRdpPort(const DiagOptions& o, const DiagContext& ctx, int port, bool verbose, RdpTlsSummary& sum)
{
	std::wstring host;
	int embedded = 0;
	SplitHostPort(o.host, host, embedded);
	std::vector<ResolvedAddr> addrs;
	std::wstring err;
	if (!ResolveHost(host, port, addrs, err))
	{
		ctx.line(L"  ✗ Could not resolve " + host + L": " + err);
		return false;
	}
	const ResolvedAddr& a = addrs.front();
	const std::wstring dest = AddrToString((const sockaddr*)&a.addr, true);

	auto connectAndNegotiate = [&](SOCKET& s, bool& isFailure, uint32_t& value, uint8_t& flags, bool& hasNeg) {
		double ms = 0;
		int werr = 0;
		s = ConnectTcp(a, o.timeoutMs, ms, werr);
		if (s == INVALID_SOCKET)
		{
			ctx.line(L"  ✗ TCP " + dest + L": " + WsaErrorText(werr));
			return false;
		}
		SetTimeouts(s, o.timeoutMs);
		std::wstring nerr;
		if (!RdpNegotiate(s, 0x0B /* TLS | CredSSP | CredSSP-EX */, isFailure, value, flags, hasNeg, nerr))
		{
			ctx.line(L"  ✗ " + nerr);
			closesocket(s);
			s = INVALID_SOCKET;
			return false;
		}
		return true;
	};

	if (verbose)
		ctx.line(L"RDP probe " + host + L" (" + dest + L")");
	SOCKET s = INVALID_SOCKET;
	bool isFailure = false, hasNeg = false;
	uint32_t value = 0;
	uint8_t flags = 0;
	if (!connectAndNegotiate(s, isFailure, value, flags, hasNeg))
		return false;
	sum.tcpOk = true;
	sum.negotiated = true;

	if (!hasNeg)
	{
		sum.protocol = L"legacy server (Standard RDP Security only)";
		ctx.line(L"  ✗ Server did not negotiate: Standard RDP Security only (no TLS, weak, no PQC possible)");
		closesocket(s);
		return true;
	}
	if (isFailure)
	{
		sum.protocol = std::wstring(L"negotiation failure: ") + FailureName(value);
		ctx.line(std::wstring(L"  ✗ Server refused: ") + FailureName(value));
		closesocket(s);
		return true;
	}
	sum.protocol = ProtocolName(value);
	ctx.line(std::wstring(L"  Security layer  : ") + ProtocolName(value) +
	         ((value == 2 || value == 8) ? L"   ✓ NLA" : L""));
	std::wstring caps;
	if (flags & 0x02)
		caps += L"GFX ";
	if (flags & 0x08)
		caps += L"RestrictedAdmin ";
	if (flags & 0x10)
		caps += L"RemoteCredentialGuard ";
	if (!caps.empty())
		ctx.line(L"  Server supports : " + caps);
	if (value == 0)
	{
		closesocket(s);
		return true;
	}

	TlsInfo t;
	const bool ok = TlsHandshake(s, host, false, t);
	closesocket(s);
	if (!ok)
	{
		ctx.line(L"  ✗ TLS handshake failed: " + t.error);
		return true;
	}
	PrintTls(t, host, ctx, &sum);

	// Would PQCMode=required connect?
	if (ctx.cancelled())
		return true;
	if (connectAndNegotiate(s, isFailure, value, flags, hasNeg) && hasNeg && !isFailure && value != 0)
	{
		TlsInfo r;
		sum.requireCompatible = TlsHandshake(s, host, true, r);
		ctx.line(sum.requireCompatible
		             ? L"  PQCMode=required: ✓ compatible (TLS 1.3 + " + r.group + L")"
		             : L"  PQCMode=required: ✗ would FAIL (" + r.error + L")");
	}
	if (s != INVALID_SOCKET)
		closesocket(s);
	return true;
}

void DiagRdpTls(const DiagOptions& o, const DiagContext& ctx)
{
	std::wstring host;
	int embedded = 0;
	SplitHostPort(o.host, host, embedded);
	if (host.empty())
	{
		ctx.line(L"Enter a host name or IP address.");
		return;
	}
	const auto ports = embedded ? std::vector<int>{ embedded } : ParsePorts(o.ports, 3389);
	for (int p : ports)
	{
		if (ctx.cancelled())
			return;
		RdpTlsSummary s;
		ProbeRdpPort(o, ctx, p, true, s);
		ctx.line(L"");
	}
	ctx.line(L"Tip: for an RD Gateway, use the HTTP(S) tool with https://<gateway>/remoteDesktopGateway/");
}

void DiagHttp(const DiagOptions& o, const DiagContext& ctx)
{
	// Accept "https://host[:port]/path", "http://...", or a bare host (https, port 443).
	std::wstring url = o.host;
	bool tls = true;
	if (_wcsnicmp(url.c_str(), L"https://", 8) == 0)
		url = url.substr(8);
	else if (_wcsnicmp(url.c_str(), L"http://", 7) == 0)
	{
		url = url.substr(7);
		tls = false;
	}
	std::wstring path = L"/";
	if (const auto slash = url.find(L'/'); slash != std::wstring::npos)
	{
		path = url.substr(slash);
		url = url.substr(0, slash);
	}
	std::wstring host;
	int port = 0;
	SplitHostPort(url, host, port);
	if (host.empty())
	{
		ctx.line(L"Enter a URL (https://server/path) or host name.");
		return;
	}
	if (port == 0)
		port = tls ? 443 : 80;

	std::vector<ResolvedAddr> addrs;
	std::wstring err;
	if (!ResolveHost(host, port, addrs, err))
	{
		ctx.line(L"Could not resolve " + host + L": " + err);
		return;
	}
	const ResolvedAddr& a = addrs.front();
	ctx.line(L"GET " + std::wstring(tls ? L"https://" : L"http://") + host + Fmt(L":%d", port) + path + L"  (" +
	         AddrToString((const sockaddr*)&a.addr) + L")");

	double ms = 0;
	int werr = 0;
	const double start = NowMs();
	SOCKET s = ConnectTcp(a, o.timeoutMs, ms, werr);
	if (s == INVALID_SOCKET)
	{
		ctx.line(L"  ✗ TCP connect failed: " + WsaErrorText(werr));
		return;
	}
	ctx.line(Fmt(L"  TCP connected in %.0f ms", ms));
	SetTimeouts(s, o.timeoutMs);

	SSL* ssl = nullptr;
	SSL_CTX* sctx = nullptr;
	if (tls)
	{
		TlsInfo t;
		if (!TlsHandshake(s, host, false, t, &ssl, &sctx))
		{
			ctx.line(L"  ✗ TLS handshake failed: " + t.error);
			closesocket(s);
			return;
		}
		PrintTls(t, host, ctx, nullptr);
	}

	const std::string req = "GET " + WToUtf8(path) + " HTTP/1.1\r\nHost: " + WToUtf8(host) +
	                        ((tls && port != 443) || (!tls && port != 80) ? ":" + std::to_string(port) : "") +
	                        "\r\nUser-Agent: QuantaRDP-NetTools/1.0 (+https://dyber.org)\r\nAccept: */*\r\nConnection: close\r\n\r\n";
	const int sent = ssl ? SSL_write(ssl, req.data(), (int)req.size()) : send(s, req.data(), (int)req.size(), 0);
	std::string resp;
	if (sent > 0)
	{
		char buf[4096];
		while (resp.size() < 64 * 1024)
		{
			const int n = ssl ? SSL_read(ssl, buf, sizeof(buf)) : recv(s, buf, sizeof(buf), 0);
			if (n <= 0)
				break;
			resp.append(buf, (size_t)n);
		}
	}
	const double total = NowMs() - start;
	if (ssl)
	{
		SSL_shutdown(ssl);
		SSL_free(ssl);
		SSL_CTX_free(sctx);
	}
	closesocket(s);

	if (resp.empty())
	{
		ctx.line(L"  ✗ No HTTP response received.");
		return;
	}
	const auto hdrEnd = resp.find("\r\n\r\n");
	const std::string head = resp.substr(0, hdrEnd);
	ctx.line(L"");
	size_t pos = 0;
	while (pos < head.size())
	{
		const auto eol = head.find("\r\n", pos);
		ctx.line(L"  " + Utf8ToW(head.substr(pos, eol == std::string::npos ? std::string::npos : eol - pos)));
		if (eol == std::string::npos)
			break;
		pos = eol + 2;
	}
	const size_t bodyLen = hdrEnd == std::string::npos ? 0 : resp.size() - hdrEnd - 4;
	ctx.line(L"");
	ctx.line(Fmt(L"  Body: %zu bytes read%s. Total time %.0f ms.", bodyLen, resp.size() >= 64 * 1024 ? L" (truncated at 64 KB)" : L"",
	             total));
	if (path.find(L"remoteDesktopGateway") != std::wstring::npos && head.find(" 401") != std::string::npos)
		ctx.line(L"  ✓ HTTP 401 from /remoteDesktopGateway/ is the expected answer from a healthy RD Gateway.");
}
