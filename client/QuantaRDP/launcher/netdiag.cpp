// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#include "netdiag.hpp"

#include <windows.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <windns.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cwchar>
#include <map>
#include <sstream>

// ---------------------------------------------------------------------------
// Helpers

bool DiagContext::sleep(int ms) const
{
	const double end = NowMs() + ms;
	while (NowMs() < end)
	{
		if (cancelled())
			return false;
		Sleep(50);
	}
	return !cancelled();
}

double NowMs()
{
	using namespace std::chrono;
	return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

std::wstring Utf8ToW(const std::string& s)
{
	if (s.empty())
		return {};
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
	std::wstring w((size_t)n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
	return w;
}

std::string WToUtf8(const std::wstring& w)
{
	if (w.empty())
		return {};
	const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string s((size_t)n, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
	return s;
}

static std::wstring Fmt(const wchar_t* f, ...)
{
	wchar_t buf[1024];
	va_list ap;
	va_start(ap, f);
	_vsnwprintf_s(buf, _countof(buf), _TRUNCATE, f, ap);
	va_end(ap);
	return buf;
}

static std::wstring Trim(const std::wstring& s)
{
	const auto b = s.find_first_not_of(L" \t\r\n");
	if (b == std::wstring::npos)
		return {};
	return s.substr(b, s.find_last_not_of(L" \t\r\n") - b + 1);
}

std::wstring WsaErrorText(int err)
{
	switch (err)
	{
		case WSAECONNREFUSED:
			return L"connection refused (nothing listening, or actively rejected)";
		case WSAETIMEDOUT:
			return L"timed out (no response: filtered by a firewall, or host down)";
		case WSAEHOSTUNREACH:
			return L"host unreachable";
		case WSAENETUNREACH:
			return L"network unreachable";
		case WSAECONNRESET:
			return L"connection reset by peer";
		case WSAHOST_NOT_FOUND:
			return L"host not found (DNS name does not exist)";
		case WSATRY_AGAIN:
			return L"DNS temporary failure (server not responding)";
		case WSANO_DATA:
			return L"name has no address records";
		default:
			break;
	}
	wchar_t* msg = nullptr;
	FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
	               nullptr, (DWORD)err, 0, (LPWSTR)&msg, 0, nullptr);
	std::wstring out = msg ? Trim(msg) : L"error";
	if (msg)
		LocalFree(msg);
	return out + Fmt(L" (%d)", err);
}

static std::wstring IpErrorText(DWORD status)
{
	wchar_t buf[256] = {};
	DWORD size = _countof(buf) - 1;
	if (GetIpErrorString(status, buf, &size) == NO_ERROR)
		return Trim(buf);
	return Fmt(L"IP status %lu", status);
}

std::wstring AddrToString(const sockaddr* sa, bool withPort)
{
	wchar_t buf[INET6_ADDRSTRLEN + 16] = {};
	if (sa->sa_family == AF_INET)
	{
		const auto* in = (const sockaddr_in*)sa;
		InetNtopW(AF_INET, &in->sin_addr, buf, _countof(buf));
		return withPort ? Fmt(L"%s:%u", buf, ntohs(in->sin_port)) : buf;
	}
	if (sa->sa_family == AF_INET6)
	{
		const auto* in6 = (const sockaddr_in6*)sa;
		InetNtopW(AF_INET6, &in6->sin6_addr, buf, _countof(buf));
		std::wstring s = buf;
		if (in6->sin6_scope_id)
			s += Fmt(L"%%%lu", in6->sin6_scope_id);
		return withPort ? Fmt(L"[%s]:%u", s.c_str(), ntohs(in6->sin6_port)) : s;
	}
	return L"?";
}

bool IsIpLiteral(const std::wstring& host)
{
	IN6_ADDR a6;
	IN_ADDR a4;
	return InetPtonW(AF_INET, host.c_str(), &a4) == 1 || InetPtonW(AF_INET6, host.c_str(), &a6) == 1;
}

void SplitHostPort(const std::wstring& in, std::wstring& host, int& port)
{
	std::wstring s = Trim(in);
	port = 0;
	if (!s.empty() && s[0] == L'[')
	{
		const auto close = s.find(L']');
		host = s.substr(1, close == std::wstring::npos ? std::wstring::npos : close - 1);
		if (close != std::wstring::npos && close + 1 < s.size() && s[close + 1] == L':')
			port = _wtoi(s.c_str() + close + 2);
		return;
	}
	const auto c = s.find(L':');
	if (c != std::wstring::npos && s.find(L':', c + 1) == std::wstring::npos)
	{
		host = s.substr(0, c);
		port = _wtoi(s.c_str() + c + 1);
	}
	else
		host = s; // plain host or bare IPv6
}

bool ResolveHost(const std::wstring& host, int port, std::vector<ResolvedAddr>& out, std::wstring& err)
{
	out.clear();
	ADDRINFOW hints{};
	hints.ai_family = AF_UNSPEC;
	hints.ai_socktype = SOCK_STREAM;
	ADDRINFOW* res = nullptr;
	const std::wstring svc = std::to_wstring(port);
	const int rc = GetAddrInfoW(host.c_str(), svc.c_str(), &hints, &res);
	if (rc != 0)
	{
		err = WsaErrorText(rc);
		return false;
	}
	for (ADDRINFOW* p = res; p; p = p->ai_next)
	{
		ResolvedAddr a;
		memcpy(&a.addr, p->ai_addr, std::min(sizeof(a.addr), (size_t)p->ai_addrlen));
		a.len = (int)p->ai_addrlen;
		a.family = p->ai_family;
		bool dup = false;
		for (const auto& x : out)
			dup = dup || (x.len == a.len && memcmp(&x.addr, &a.addr, (size_t)a.len) == 0);
		if (!dup)
			out.push_back(a);
	}
	FreeAddrInfoW(res);
	if (out.empty())
		err = L"no addresses";
	return !out.empty();
}

std::vector<int> ParsePorts(const std::wstring& s, int def)
{
	std::vector<int> ports;
	std::wstringstream ss(s);
	std::wstring item;
	while (std::getline(ss, item, L','))
	{
		item = Trim(item);
		const auto dash = item.find(L'-');
		if (dash != std::wstring::npos)
		{
			const int a = _wtoi(item.substr(0, dash).c_str()), b = _wtoi(item.substr(dash + 1).c_str());
			for (int p = a; p >= 1 && p <= b && p <= 65535 && ports.size() < 256; p++)
				ports.push_back(p);
		}
		else if (const int p = _wtoi(item.c_str()); p >= 1 && p <= 65535)
			ports.push_back(p);
	}
	if (ports.empty())
		ports.push_back(def);
	return ports;
}

SOCKET ConnectTcp(const ResolvedAddr& a, int timeoutMs, double& elapsedMs, int& wsaErr)
{
	wsaErr = 0;
	SOCKET s = socket(a.family, SOCK_STREAM, IPPROTO_TCP);
	if (s == INVALID_SOCKET)
	{
		wsaErr = WSAGetLastError();
		return INVALID_SOCKET;
	}
	u_long nb = 1;
	ioctlsocket(s, FIONBIO, &nb);
	const double start = NowMs();
	if (connect(s, (const sockaddr*)&a.addr, a.len) == SOCKET_ERROR && WSAGetLastError() != WSAEWOULDBLOCK)
	{
		wsaErr = WSAGetLastError();
		closesocket(s);
		return INVALID_SOCKET;
	}
	fd_set wr, ex;
	FD_ZERO(&wr);
	FD_ZERO(&ex);
	FD_SET(s, &wr);
	FD_SET(s, &ex);
	timeval tv{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
	const int sel = select(0, nullptr, &wr, &ex, &tv);
	elapsedMs = NowMs() - start;
	if (sel == 0)
	{
		wsaErr = WSAETIMEDOUT;
		closesocket(s);
		return INVALID_SOCKET;
	}
	int soErr = 0;
	int len = sizeof(soErr);
	getsockopt(s, SOL_SOCKET, SO_ERROR, (char*)&soErr, &len);
	if (sel < 0 || FD_ISSET(s, &ex) || soErr != 0)
	{
		wsaErr = soErr ? soErr : WSAGetLastError();
		closesocket(s);
		return INVALID_SOCKET;
	}
	nb = 0;
	ioctlsocket(s, FIONBIO, &nb);
	return s;
}

static bool ResolveOrReport(const DiagOptions& o, const DiagContext& ctx, int port, std::vector<ResolvedAddr>& addrs,
                            std::wstring& host)
{
	int embeddedPort = 0;
	SplitHostPort(o.host, host, embeddedPort);
	if (host.empty())
	{
		ctx.line(L"Enter a host name or IP address.");
		return false;
	}
	std::wstring err;
	if (!ResolveHost(host, port, addrs, err))
	{
		ctx.line(L"Could not resolve " + host + L": " + err);
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// Ping

namespace
{
struct PingStats
{
	int sent = 0, received = 0;
	double minMs = 1e9, maxMs = 0, sumMs = 0;
};

/* One ICMP echo. Returns true on reply; fills rtt/ttl/status. */
bool PingOnce(const ResolvedAddr& a, int timeoutMs, int ttl, DWORD& rtt, int& replyTtl, DWORD& status,
              SOCKADDR_STORAGE& from)
{
	char data[32];
	for (int i = 0; i < 32; i++)
		data[i] = (char)('a' + (i % 23));
	BYTE reply[1024] = {};
	IP_OPTION_INFORMATION opt{};
	opt.Ttl = (UCHAR)ttl;
	replyTtl = -1;
	memset(&from, 0, sizeof(from));

	if (a.family == AF_INET)
	{
		HANDLE h = IcmpCreateFile();
		if (h == INVALID_HANDLE_VALUE)
		{
			status = GetLastError();
			return false;
		}
		const auto* in = (const sockaddr_in*)&a.addr;
		const DWORD n = IcmpSendEcho2(h, nullptr, nullptr, nullptr, in->sin_addr.S_un.S_addr, data, sizeof(data),
		                              &opt, reply, sizeof(reply), (DWORD)timeoutMs);
		const DWORD lastErr = GetLastError();
		IcmpCloseHandle(h);
		const auto* r = (const ICMP_ECHO_REPLY*)reply;
		if (n == 0 && r->Status == 0)
		{
			status = lastErr ? lastErr : IP_REQ_TIMED_OUT;
			return false;
		}
		status = r->Status;
		rtt = r->RoundTripTime;
		replyTtl = r->Options.Ttl;
		auto* f = (sockaddr_in*)&from;
		f->sin_family = AF_INET;
		f->sin_addr.S_un.S_addr = r->Address;
		return status == IP_SUCCESS;
	}

	HANDLE h = Icmp6CreateFile();
	if (h == INVALID_HANDLE_VALUE)
	{
		status = GetLastError();
		return false;
	}
	sockaddr_in6 src{};
	src.sin6_family = AF_INET6;
	sockaddr_in6 dst = *(const sockaddr_in6*)&a.addr;
	const DWORD n = Icmp6SendEcho2(h, nullptr, nullptr, nullptr, &src, &dst, data, sizeof(data), &opt, reply,
	                               sizeof(reply), (DWORD)timeoutMs);
	const DWORD lastErr = GetLastError();
	IcmpCloseHandle(h);
	const auto* r = (const ICMPV6_ECHO_REPLY*)reply;
	if (n == 0 && r->Status == 0)
	{
		status = lastErr ? lastErr : IP_REQ_TIMED_OUT;
		return false;
	}
	status = r->Status;
	rtt = r->RoundTripTime;
	auto* f = (sockaddr_in6*)&from;
	f->sin6_family = AF_INET6;
	memcpy(&f->sin6_addr, r->Address.sin6_addr, sizeof(f->sin6_addr));
	f->sin6_scope_id = r->Address.sin6_scope_id;
	return status == IP_SUCCESS;
}

PingStats PingCore(const ResolvedAddr& a, int count, int timeoutMs, const DiagContext& ctx, bool verbose)
{
	PingStats st;
	const std::wstring ip = AddrToString((const sockaddr*)&a.addr);
	for (int i = 0; (count == 0 || i < count) && !ctx.cancelled(); i++)
	{
		DWORD rtt = 0, status = 0;
		int ttl = -1;
		SOCKADDR_STORAGE from;
		st.sent++;
		if (PingOnce(a, timeoutMs, 128, rtt, ttl, status, from))
		{
			st.received++;
			st.minMs = std::min(st.minMs, (double)rtt);
			st.maxMs = std::max(st.maxMs, (double)rtt);
			st.sumMs += rtt;
			if (verbose)
			{
				std::wstring l = L"Reply from " + ip + L": bytes=32 time" + (rtt == 0 ? L"<1ms" : Fmt(L"=%lums", rtt));
				if (ttl >= 0)
					l += Fmt(L" TTL=%d", ttl);
				ctx.line(l);
			}
		}
		else if (verbose)
		{
			std::wstring l = IpErrorText(status);
			if (status != IP_REQ_TIMED_OUT && ((sockaddr*)&from)->sa_family)
				l = L"Reply from " + AddrToString((sockaddr*)&from) + L": " + l;
			ctx.line(l);
		}
		if ((count == 0 || i + 1 < count) && !ctx.sleep(1000))
			break;
	}
	return st;
}

void PrintPingStats(const std::wstring& ip, const PingStats& st, const DiagContext& ctx)
{
	ctx.line(L"");
	ctx.line(L"Ping statistics for " + ip + L":");
	const int lost = st.sent - st.received;
	ctx.line(Fmt(L"    Packets: Sent = %d, Received = %d, Lost = %d (%d%% loss)", st.sent, st.received, lost,
	             st.sent ? lost * 100 / st.sent : 0));
	if (st.received)
		ctx.line(Fmt(L"    Round trip: Minimum = %.0fms, Maximum = %.0fms, Average = %.0fms", st.minMs, st.maxMs,
		             st.sumMs / st.received));
}
} // namespace

void DiagPing(const DiagOptions& o, const DiagContext& ctx)
{
	std::vector<ResolvedAddr> addrs;
	std::wstring host;
	if (!ResolveOrReport(o, ctx, 0, addrs, host))
		return;
	const auto& a = addrs.front();
	const std::wstring ip = AddrToString((const sockaddr*)&a.addr);
	ctx.line(L"Pinging " + host + (host == ip ? L"" : L" [" + ip + L"]") + L" with 32 bytes of data" +
	         (o.count == 0 ? L" (continuous - press Stop to end):" : L":"));
	const PingStats st = PingCore(a, o.count, o.timeoutMs, ctx, true);
	PrintPingStats(ip, st, ctx);
	if (st.received == 0)
		ctx.line(L"Note: many hosts and firewalls block ICMP. Use the TCP port test to check RDP reachability.");
}

// ---------------------------------------------------------------------------
// Traceroute

void DiagTrace(const DiagOptions& o, const DiagContext& ctx)
{
	std::vector<ResolvedAddr> addrs;
	std::wstring host;
	if (!ResolveOrReport(o, ctx, 0, addrs, host))
		return;
	const auto& a = addrs.front();
	const std::wstring ip = AddrToString((const sockaddr*)&a.addr);
	const int maxHops = 30;
	const int hopTimeout = std::min(o.timeoutMs, 4000);
	ctx.line(L"Tracing route to " + host + (host == ip ? L"" : L" [" + ip + L"]") +
	         Fmt(L" over a maximum of %d hops:", maxHops));
	ctx.line(L"");

	for (int ttl = 1; ttl <= maxHops && !ctx.cancelled(); ttl++)
	{
		std::wstring cols;
		SOCKADDR_STORAGE hop{};
		bool reached = false, any = false;
		for (int probe = 0; probe < 3 && !ctx.cancelled(); probe++)
		{
			DWORD rtt = 0, status = 0;
			int rttl = -1;
			SOCKADDR_STORAGE from;
			const bool ok = PingOnce(a, hopTimeout, ttl, rtt, rttl, status, from);
			if (ok || status == IP_TTL_EXPIRED_TRANSIT || status == IP_DEST_HOST_UNREACHABLE ||
			    status == IP_DEST_NET_UNREACHABLE || status == IP_DEST_PORT_UNREACHABLE)
			{
				cols += rtt == 0 ? L"    <1 ms" : Fmt(L"  %4lu ms", rtt);
				if (((sockaddr*)&from)->sa_family)
					hop = from;
				any = true;
				reached = reached || ok || status == IP_DEST_PORT_UNREACHABLE;
			}
			else
				cols += L"       * ";
		}
		std::wstring where = L"Request timed out.";
		if (any && hop.ss_family)
		{
			const std::wstring hopIp = AddrToString((sockaddr*)&hop);
			where = hopIp;
			if (o.resolveNames)
			{
				wchar_t name[NI_MAXHOST] = {};
				const int len = hop.ss_family == AF_INET ? sizeof(sockaddr_in) : sizeof(sockaddr_in6);
				if (GetNameInfoW((sockaddr*)&hop, len, name, NI_MAXHOST, nullptr, 0, NI_NAMEREQD) == 0)
					where = std::wstring(name) + L" [" + hopIp + L"]";
			}
		}
		ctx.line(Fmt(L"%3d", ttl) + cols + L"  " + where);
		if (reached)
		{
			ctx.line(L"");
			ctx.line(L"Trace complete.");
			return;
		}
	}
	if (!ctx.cancelled())
	{
		ctx.line(L"");
		ctx.line(L"Destination not reached within the hop limit (ICMP may be filtered along the path).");
	}
}

// ---------------------------------------------------------------------------
// TCP port test

namespace
{
bool TcpCore(const ResolvedAddr& a, int port, int timeoutMs, const DiagContext& ctx)
{
	ResolvedAddr t = a;
	if (t.family == AF_INET)
		((sockaddr_in*)&t.addr)->sin_port = htons((u_short)port);
	else
		((sockaddr_in6*)&t.addr)->sin6_port = htons((u_short)port);
	double ms = 0;
	int err = 0;
	SOCKET s = ConnectTcp(t, timeoutMs, ms, err);
	const std::wstring dest = AddrToString((sockaddr*)&t.addr, true);
	if (s == INVALID_SOCKET)
	{
		ctx.line(L"  ✗ TCP " + dest + L"  " + WsaErrorText(err) + Fmt(L"  [%.0f ms]", ms));
		return false;
	}
	SOCKADDR_STORAGE local{};
	int llen = sizeof(local);
	getsockname(s, (sockaddr*)&local, &llen);
	closesocket(s);
	ctx.line(L"  ✓ TCP " + dest + Fmt(L"  open, connected in %.0f ms", ms) + L"  (source " +
	         AddrToString((sockaddr*)&local, true) + L")");
	return true;
}

void SetPort(ResolvedAddr& a, int port)
{
	if (a.family == AF_INET)
		((sockaddr_in*)&a.addr)->sin_port = htons((u_short)port);
	else
		((sockaddr_in6*)&a.addr)->sin6_port = htons((u_short)port);
}

enum class UdpResult
{
	Open,
	Closed,
	OpenFiltered,
	Error
};

UdpResult UdpCore(const ResolvedAddr& a, int port, int tries, int timeoutMs, const DiagContext& ctx, bool verbose)
{
	ResolvedAddr t = a;
	SetPort(t, port);
	const std::wstring dest = AddrToString((sockaddr*)&t.addr, true);
	UdpResult result = UdpResult::OpenFiltered;
	for (int i = 0; i < tries && !ctx.cancelled(); i++)
	{
		SOCKET s = socket(t.family, SOCK_DGRAM, IPPROTO_UDP);
		if (s == INVALID_SOCKET)
		{
			ctx.line(L"  UDP socket error: " + WsaErrorText(WSAGetLastError()));
			return UdpResult::Error;
		}
		// connect() so ICMP port-unreachable is reported back as WSAECONNRESET.
		connect(s, (sockaddr*)&t.addr, t.len);
		const char probe[] = "\r\n\r\nQuantaRDP-UDP-probe\r\n\r\n";
		const double start = NowMs();
		send(s, probe, (int)sizeof(probe) - 1, 0);
		fd_set rd;
		FD_ZERO(&rd);
		FD_SET(s, &rd);
		timeval tv{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
		const int sel = select(0, &rd, nullptr, nullptr, &tv);
		const double ms = NowMs() - start;
		if (sel > 0)
		{
			char buf[2048];
			const int n = recv(s, buf, sizeof(buf), 0);
			const int err = WSAGetLastError();
			closesocket(s);
			if (n >= 0)
			{
				if (verbose)
					ctx.line(Fmt(L"  ✓ UDP %s  open - replied with %d bytes in %.0f ms", dest.c_str(), n, ms));
				return UdpResult::Open;
			}
			if (err == WSAECONNRESET || err == WSAECONNREFUSED)
			{
				if (verbose)
					ctx.line(L"  ✗ UDP " + dest + Fmt(L"  closed - ICMP port unreachable [%.0f ms]", ms));
				return UdpResult::Closed;
			}
			if (verbose)
				ctx.line(L"  UDP " + dest + L"  " + WsaErrorText(err));
			result = UdpResult::Error;
		}
		else
			closesocket(s);
	}
	if (verbose && result == UdpResult::OpenFiltered)
		ctx.line(L"  ? UDP " + dest + Fmt(L"  open|filtered - no reply to %d probe(s)", tries));
	return result;
}
} // namespace

void DiagTcp(const DiagOptions& o, const DiagContext& ctx)
{
	std::vector<ResolvedAddr> addrs;
	std::wstring host;
	if (!ResolveOrReport(o, ctx, 0, addrs, host))
		return;
	const auto ports = ParsePorts(o.ports, 3389);
	ctx.line(L"TCP connect test to " + host + Fmt(L" (%zu address(es), %zu port(s), timeout %d ms)", addrs.size(),
	                                             ports.size(), o.timeoutMs));
	int open = 0, total = 0;
	for (const auto& a : addrs)
		for (int p : ports)
		{
			if (ctx.cancelled())
				return;
			total++;
			open += TcpCore(a, p, o.timeoutMs, ctx) ? 1 : 0;
		}
	ctx.line(L"");
	ctx.line(Fmt(L"%d of %d endpoint(s) accepted a TCP connection.", open, total));
}

void DiagUdp(const DiagOptions& o, const DiagContext& ctx)
{
	std::vector<ResolvedAddr> addrs;
	std::wstring host;
	if (!ResolveOrReport(o, ctx, 0, addrs, host))
		return;
	const auto ports = ParsePorts(o.ports, 3389);
	const int tries = std::clamp(o.count == 0 ? 3 : o.count, 1, 10);
	ctx.line(L"UDP probe to " + host + Fmt(L" (%d probe(s) per port, timeout %d ms)", tries, o.timeoutMs));
	for (const auto& a : addrs)
		for (int p : ports)
		{
			if (ctx.cancelled())
				return;
			UdpCore(a, p, tries, o.timeoutMs, ctx, true);
		}
	ctx.line(L"");
	ctx.line(L"UDP is connectionless: \"closed\" is reliable (the host answered with ICMP port unreachable),");
	ctx.line(L"but \"open|filtered\" can mean either a silent listener or a firewall dropping packets.");
	ctx.line(L"RDP's UDP transport (port 3389) only answers after a TCP session negotiates it, so");
	ctx.line(L"open|filtered is the expected result for a healthy RDP host that is not blocking UDP.");
}

// ---------------------------------------------------------------------------
// DNS

namespace
{
struct DnsTypeName
{
	const wchar_t* name;
	WORD type;
};
const DnsTypeName kDnsTypes[] = { { L"A", DNS_TYPE_A },     { L"AAAA", DNS_TYPE_AAAA }, { L"CNAME", DNS_TYPE_CNAME },
	                              { L"MX", DNS_TYPE_MX },   { L"NS", DNS_TYPE_NS },     { L"PTR", DNS_TYPE_PTR },
	                              { L"SOA", DNS_TYPE_SOA }, { L"SRV", DNS_TYPE_SRV },   { L"TXT", DNS_TYPE_TEXT } };

std::wstring DnsTypeToName(WORD t)
{
	for (const auto& x : kDnsTypes)
		if (x.type == t)
			return x.name;
	return Fmt(L"TYPE%u", t);
}

std::wstring ReverseName(const std::wstring& ip)
{
	IN_ADDR a4;
	IN6_ADDR a6;
	if (InetPtonW(AF_INET, ip.c_str(), &a4) == 1)
	{
		const BYTE* b = (const BYTE*)&a4;
		return Fmt(L"%u.%u.%u.%u.in-addr.arpa", b[3], b[2], b[1], b[0]);
	}
	if (InetPtonW(AF_INET6, ip.c_str(), &a6) == 1)
	{
		std::wstring s;
		const BYTE* b = (const BYTE*)&a6;
		for (int i = 15; i >= 0; i--)
			s += Fmt(L"%x.%x.", b[i] & 0xF, b[i] >> 4);
		return s + L"ip6.arpa";
	}
	return {};
}

void DnsQueryAndPrint(const std::wstring& name, WORD type, const std::wstring& server, const DiagContext& ctx)
{
	IP4_ARRAY servers{};
	PVOID extra = nullptr;
	if (!server.empty())
	{
		IN_ADDR a{};
		if (InetPtonW(AF_INET, server.c_str(), &a) != 1)
		{
			ctx.line(L"DNS server must be an IPv4 address: " + server);
			return;
		}
		servers.AddrCount = 1;
		servers.AddrArray[0] = a.S_un.S_addr;
		extra = &servers;
	}
	PDNS_RECORDW rec = nullptr;
	const double start = NowMs();
	const DNS_STATUS st = DnsQuery_W(name.c_str(), type, DNS_QUERY_STANDARD | (extra ? DNS_QUERY_BYPASS_CACHE : 0),
	                                 extra, &rec, nullptr);
	const double ms = NowMs() - start;
	if (st != 0)
	{
		ctx.line(Fmt(L"  %-6s %s: ", DnsTypeToName(type).c_str(), name.c_str()) + WsaErrorText((int)st) +
		         Fmt(L" [%.0f ms]", ms));
		return;
	}
	for (PDNS_RECORDW r = rec; r; r = r->pNext)
	{
		if (r->Flags.S.Section != DnsSectionAnswer)
			continue;
		wchar_t ip[INET6_ADDRSTRLEN] = {};
		std::wstring data;
		switch (r->wType)
		{
			case DNS_TYPE_A:
				InetNtopW(AF_INET, &r->Data.A.IpAddress, ip, _countof(ip));
				data = ip;
				break;
			case DNS_TYPE_AAAA:
				InetNtopW(AF_INET6, &r->Data.AAAA.Ip6Address, ip, _countof(ip));
				data = ip;
				break;
			case DNS_TYPE_CNAME:
			case DNS_TYPE_NS:
			case DNS_TYPE_PTR:
				data = r->Data.PTR.pNameHost ? r->Data.PTR.pNameHost : L"";
				break;
			case DNS_TYPE_MX:
				data = Fmt(L"%u %s", r->Data.MX.wPreference, r->Data.MX.pNameExchange);
				break;
			case DNS_TYPE_SRV:
				data = Fmt(L"priority=%u weight=%u port=%u %s", r->Data.SRV.wPriority, r->Data.SRV.wWeight,
				           r->Data.SRV.wPort, r->Data.SRV.pNameTarget);
				break;
			case DNS_TYPE_TEXT:
				for (DWORD i = 0; i < r->Data.TXT.dwStringCount; i++)
					data += (i ? L" \"" : L"\"") + std::wstring(r->Data.TXT.pStringArray[i]) + L"\"";
				break;
			case DNS_TYPE_SOA:
				data = Fmt(L"%s %s serial=%lu refresh=%lu retry=%lu expire=%lu minTTL=%lu",
				           r->Data.SOA.pNamePrimaryServer, r->Data.SOA.pNameAdministrator, r->Data.SOA.dwSerialNo,
				           r->Data.SOA.dwRefresh, r->Data.SOA.dwRetry, r->Data.SOA.dwExpire,
				           r->Data.SOA.dwDefaultTtl);
				break;
			default:
				data = L"(not decoded)";
		}
		ctx.line(Fmt(L"  %-6s %-40s TTL=%-6lu %s", DnsTypeToName(r->wType).c_str(), r->pName, r->dwTtl,
		             data.c_str()));
	}
	DnsRecordListFree(rec, DnsFreeRecordList);
}
} // namespace

void DiagDns(const DiagOptions& o, const DiagContext& ctx)
{
	std::wstring host;
	int port = 0;
	SplitHostPort(o.host, host, port);
	if (host.empty())
	{
		ctx.line(L"Enter a host name or IP address.");
		return;
	}
	const std::wstring server = Trim(o.dnsServer);
	ctx.line(L"DNS lookup for " + host + (server.empty() ? L" (system resolvers)" : L" via " + server));
	std::vector<std::pair<std::wstring, WORD>> queries;
	if (o.dnsType == L"Auto" || o.dnsType.empty())
	{
		if (IsIpLiteral(host))
			queries.push_back({ ReverseName(host), DNS_TYPE_PTR });
		else
		{
			queries.push_back({ host, DNS_TYPE_A });
			queries.push_back({ host, DNS_TYPE_AAAA });
		}
	}
	else
	{
		for (const auto& t : kDnsTypes)
			if (o.dnsType == t.name)
				queries.push_back({ t.type == DNS_TYPE_PTR && IsIpLiteral(host) ? ReverseName(host) : host, t.type });
	}
	for (const auto& q : queries)
	{
		if (ctx.cancelled())
			return;
		DnsQueryAndPrint(q.first, q.second, server, ctx);
	}

	// What the RDP client itself will use (hosts file, LLMNR, NetBIOS, DNS search suffixes).
	std::vector<ResolvedAddr> addrs;
	std::wstring err;
	ctx.line(L"");
	if (ResolveHost(host, 0, addrs, err))
	{
		std::wstring l = L"System resolver (as the RDP client sees it): ";
		for (size_t i = 0; i < addrs.size(); i++)
			l += (i ? L", " : L"") + AddrToString((sockaddr*)&addrs[i].addr);
		ctx.line(l);
	}
	else
		ctx.line(L"System resolver (as the RDP client sees it): " + err);
}

// ---------------------------------------------------------------------------
// Route

namespace
{
bool RouteCore(const ResolvedAddr& a, const DiagContext& ctx)
{
	SOCKADDR_INET dst{};
	memcpy(&dst, &a.addr, std::min(sizeof(dst), (size_t)a.len));
	MIB_IPFORWARD_ROW2 row{};
	SOCKADDR_INET src{};
	const DWORD rc = GetBestRoute2(nullptr, 0, nullptr, &dst, 0, &row, &src);
	const std::wstring ip = AddrToString((sockaddr*)&a.addr);
	if (rc != NO_ERROR)
	{
		ctx.line(L"  ✗ No route to " + ip + L": " + WsaErrorText((int)rc));
		return false;
	}
	wchar_t alias[IF_MAX_STRING_SIZE + 1] = {};
	ConvertInterfaceLuidToAlias(&row.InterfaceLuid, alias, _countof(alias));
	const bool onLink = (row.NextHop.si_family == AF_INET && row.NextHop.Ipv4.sin_addr.S_un.S_addr == 0) ||
	                    (row.NextHop.si_family == AF_INET6 && IN6_IS_ADDR_UNSPECIFIED(&row.NextHop.Ipv6.sin6_addr));
	MIB_IF_ROW2 ifr{};
	ifr.InterfaceLuid = row.InterfaceLuid;
	GetIfEntry2(&ifr);
	ctx.line(L"  Destination : " + ip);
	ctx.line(L"  Interface   : " + std::wstring(alias) + L" (" + ifr.Description + L")");
	ctx.line(L"  Source addr : " + AddrToString((sockaddr*)&src));
	ctx.line(L"  Next hop    : " + (onLink ? std::wstring(L"on-link (same subnet)") : AddrToString((sockaddr*)&row.NextHop)));
	ctx.line(Fmt(L"  Route       : prefix /%u, metric %lu, MTU %lu", row.DestinationPrefix.PrefixLength, row.Metric,
	             ifr.Mtu));
	return true;
}
} // namespace

void DiagRoute(const DiagOptions& o, const DiagContext& ctx)
{
	std::vector<ResolvedAddr> addrs;
	std::wstring host;
	if (!ResolveOrReport(o, ctx, 0, addrs, host))
		return;
	ctx.line(L"Route selection for " + host + L":");
	for (const auto& a : addrs)
	{
		RouteCore(a, ctx);
		ctx.line(L"");
	}
}

// ---------------------------------------------------------------------------
// IP configuration

void DiagIpConfig(const DiagOptions&, const DiagContext& ctx)
{
	ULONG size = 32 * 1024;
	std::vector<BYTE> buf;
	ULONG rc = ERROR_BUFFER_OVERFLOW;
	for (int i = 0; i < 4 && rc == ERROR_BUFFER_OVERFLOW; i++)
	{
		buf.resize(size);
		rc = GetAdaptersAddresses(AF_UNSPEC,
		                          GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST,
		                          nullptr, (PIP_ADAPTER_ADDRESSES)buf.data(), &size);
	}
	if (rc != NO_ERROR)
	{
		ctx.line(L"GetAdaptersAddresses failed: " + WsaErrorText((int)rc));
		return;
	}
	wchar_t hostName[256] = {};
	DWORD hn = _countof(hostName);
	GetComputerNameExW(ComputerNameDnsFullyQualified, hostName, &hn);
	ctx.line(L"Host name: " + std::wstring(hostName));
	ctx.line(L"");

	std::vector<std::wstring> down;
	for (auto* a = (PIP_ADAPTER_ADDRESSES)buf.data(); a; a = a->Next)
	{
		if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
			continue;
		if (a->OperStatus != IfOperStatusUp)
		{
			down.push_back(a->FriendlyName);
			continue;
		}
		ctx.line(std::wstring(a->FriendlyName) + L"  (" + a->Description + L")");
		std::wstring mac;
		for (ULONG i = 0; i < a->PhysicalAddressLength; i++)
			mac += Fmt(i ? L"-%02X" : L"%02X", a->PhysicalAddress[i]);
		if (!mac.empty())
			ctx.line(L"   Physical address : " + mac);
		ctx.line(Fmt(L"   Link speed / MTU : %.0f Mbps / %lu", a->TransmitLinkSpeed / 1e6, a->Mtu));
		if (a->DnsSuffix && *a->DnsSuffix)
			ctx.line(L"   DNS suffix       : " + std::wstring(a->DnsSuffix));
		for (auto* u = a->FirstUnicastAddress; u; u = u->Next)
			ctx.line(Fmt(L"   %s     : %s/%u", u->Address.lpSockaddr->sa_family == AF_INET ? L"IPv4 address" : L"IPv6 address",
			             AddrToString(u->Address.lpSockaddr).c_str(), u->OnLinkPrefixLength));
		for (auto* g = a->FirstGatewayAddress; g; g = g->Next)
			ctx.line(L"   Default gateway  : " + AddrToString(g->Address.lpSockaddr));
		for (auto* d = a->FirstDnsServerAddress; d; d = d->Next)
			ctx.line(L"   DNS server       : " + AddrToString(d->Address.lpSockaddr));
		ctx.line(L"");
	}
	if (!down.empty())
	{
		std::wstring l = L"Disconnected / down: ";
		for (size_t i = 0; i < down.size(); i++)
			l += (i ? L", " : L"") + down[i];
		ctx.line(l);
	}
}

// ---------------------------------------------------------------------------
// Connections (netstat)

namespace
{
const wchar_t* TcpStateName(DWORD s)
{
	static const wchar_t* names[] = { L"?",          L"CLOSED",     L"LISTEN",     L"SYN_SENT",  L"SYN_RCVD",
		                              L"ESTABLISHED", L"FIN_WAIT1",  L"FIN_WAIT2",  L"CLOSE_WAIT", L"CLOSING",
		                              L"LAST_ACK",    L"TIME_WAIT",  L"DELETE_TCB" };
	return s < _countof(names) ? names[s] : L"?";
}

std::wstring ProcessName(DWORD pid, std::map<DWORD, std::wstring>& cache)
{
	if (pid == 0)
		return L"System Idle";
	if (pid == 4)
		return L"System";
	auto it = cache.find(pid);
	if (it != cache.end())
		return it->second;
	std::wstring name = L"?";
	if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid))
	{
		wchar_t path[MAX_PATH * 2] = {};
		DWORD n = _countof(path);
		if (QueryFullProcessImageNameW(h, 0, path, &n))
		{
			const wchar_t* slash = wcsrchr(path, L'\\');
			name = slash ? slash + 1 : path;
		}
		CloseHandle(h);
	}
	cache[pid] = name;
	return name;
}

sockaddr_in6 MakeV6(const UCHAR addr[16], DWORD scope, DWORD port)
{
	sockaddr_in6 s{};
	s.sin6_family = AF_INET6;
	memcpy(&s.sin6_addr, addr, 16);
	s.sin6_scope_id = scope;
	s.sin6_port = (USHORT)port;
	return s;
}

sockaddr_in MakeV4(DWORD addr, DWORD port)
{
	sockaddr_in s{};
	s.sin_family = AF_INET;
	s.sin_addr.S_un.S_addr = addr;
	s.sin_port = (USHORT)port;
	return s;
}

template <typename T> bool GetTable(std::vector<BYTE>& buf, T fn)
{
	DWORD size = 64 * 1024;
	DWORD rc = ERROR_INSUFFICIENT_BUFFER;
	for (int i = 0; i < 5 && rc == ERROR_INSUFFICIENT_BUFFER; i++)
	{
		buf.resize(size);
		rc = fn(buf.data(), &size);
	}
	return rc == NO_ERROR;
}
} // namespace

void DiagConnections(const DiagOptions& o, const DiagContext& ctx)
{
	const bool all = Trim(o.ports).empty() || Trim(o.ports) == L"*";
	std::vector<int> ports = all ? std::vector<int>{} : ParsePorts(o.ports, 3389);
	auto match = [&](USHORT lp, USHORT rp) {
		if (all)
			return true;
		for (int p : ports)
			if (ntohs(lp) == p || ntohs(rp) == p)
				return true;
		return false;
	};
	std::map<DWORD, std::wstring> names;
	ctx.line(all ? L"Active TCP connections and UDP endpoints (all ports):"
	             : L"TCP connections and UDP endpoints on port(s) " + o.ports + L" (local or remote):");
	ctx.line(L"");
	ctx.line(Fmt(L"  %-5s %-46s %-46s %-12s %7s  %s", L"Proto", L"Local", L"Remote", L"State", L"PID", L"Process"));
	int rows = 0;

	std::vector<BYTE> buf;
	if (GetTable(buf, [](void* b, DWORD* s) { return GetExtendedTcpTable(b, s, TRUE, AF_INET, TCP_TABLE_OWNER_PID_ALL, 0); }))
	{
		const auto* t = (const MIB_TCPTABLE_OWNER_PID*)buf.data();
		for (DWORD i = 0; i < t->dwNumEntries; i++)
		{
			const auto& r = t->table[i];
			if (!match((USHORT)r.dwLocalPort, (USHORT)r.dwRemotePort))
				continue;
			auto l = MakeV4(r.dwLocalAddr, r.dwLocalPort);
			auto rm = MakeV4(r.dwRemoteAddr, r.dwRemotePort);
			ctx.line(Fmt(L"  %-5s %-46s %-46s %-12s %7lu  %s", L"TCP", AddrToString((sockaddr*)&l, true).c_str(),
			             r.dwState == MIB_TCP_STATE_LISTEN ? L"*:*" : AddrToString((sockaddr*)&rm, true).c_str(),
			             TcpStateName(r.dwState), r.dwOwningPid, ProcessName(r.dwOwningPid, names).c_str()));
			rows++;
		}
	}
	if (GetTable(buf, [](void* b, DWORD* s) { return GetExtendedTcpTable(b, s, TRUE, AF_INET6, TCP_TABLE_OWNER_PID_ALL, 0); }))
	{
		const auto* t = (const MIB_TCP6TABLE_OWNER_PID*)buf.data();
		for (DWORD i = 0; i < t->dwNumEntries; i++)
		{
			const auto& r = t->table[i];
			if (!match((USHORT)r.dwLocalPort, (USHORT)r.dwRemotePort))
				continue;
			auto l = MakeV6(r.ucLocalAddr, r.dwLocalScopeId, r.dwLocalPort);
			auto rm = MakeV6(r.ucRemoteAddr, r.dwRemoteScopeId, r.dwRemotePort);
			ctx.line(Fmt(L"  %-5s %-46s %-46s %-12s %7lu  %s", L"TCP", AddrToString((sockaddr*)&l, true).c_str(),
			             r.dwState == MIB_TCP_STATE_LISTEN ? L"*:*" : AddrToString((sockaddr*)&rm, true).c_str(),
			             TcpStateName(r.dwState), r.dwOwningPid, ProcessName(r.dwOwningPid, names).c_str()));
			rows++;
		}
	}
	if (GetTable(buf, [](void* b, DWORD* s) { return GetExtendedUdpTable(b, s, TRUE, AF_INET, UDP_TABLE_OWNER_PID, 0); }))
	{
		const auto* t = (const MIB_UDPTABLE_OWNER_PID*)buf.data();
		for (DWORD i = 0; i < t->dwNumEntries; i++)
		{
			const auto& r = t->table[i];
			if (!match((USHORT)r.dwLocalPort, 0))
				continue;
			auto l = MakeV4(r.dwLocalAddr, r.dwLocalPort);
			ctx.line(Fmt(L"  %-5s %-46s %-46s %-12s %7lu  %s", L"UDP", AddrToString((sockaddr*)&l, true).c_str(),
			             L"*:*", L"", r.dwOwningPid, ProcessName(r.dwOwningPid, names).c_str()));
			rows++;
		}
	}
	if (GetTable(buf, [](void* b, DWORD* s) { return GetExtendedUdpTable(b, s, TRUE, AF_INET6, UDP_TABLE_OWNER_PID, 0); }))
	{
		const auto* t = (const MIB_UDP6TABLE_OWNER_PID*)buf.data();
		for (DWORD i = 0; i < t->dwNumEntries; i++)
		{
			const auto& r = t->table[i];
			if (!match((USHORT)r.dwLocalPort, 0))
				continue;
			auto l = MakeV6(r.ucLocalAddr, r.dwLocalScopeId, r.dwLocalPort);
			ctx.line(Fmt(L"  %-5s %-46s %-46s %-12s %7lu  %s", L"UDP", AddrToString((sockaddr*)&l, true).c_str(),
			             L"*:*", L"", r.dwOwningPid, ProcessName(r.dwOwningPid, names).c_str()));
			rows++;
		}
	}
	ctx.line(L"");
	ctx.line(Fmt(L"%d entr%s. Clear the Ports box (or enter *) to list everything.", rows, rows == 1 ? L"y" : L"ies"));
}

// ---------------------------------------------------------------------------
// Full check

void DiagFull(const DiagOptions& o, const DiagContext& ctx)
{
	std::wstring host;
	int embeddedPort = 0;
	SplitHostPort(o.host, host, embeddedPort);
	const auto ports = embeddedPort ? std::vector<int>{ embeddedPort } : ParsePorts(o.ports, 3389);
	std::vector<std::pair<bool, std::wstring>> summary;
	auto step = [&](const wchar_t* title) {
		ctx.line(L"");
		ctx.line(std::wstring(L"--- ") + title + L" ---");
	};

	step(L"1. Name resolution");
	std::vector<ResolvedAddr> addrs;
	std::wstring err;
	if (host.empty() || !ResolveHost(host, 0, addrs, err))
	{
		ctx.line(L"  ✗ " + (host.empty() ? std::wstring(L"no host entered") : host + L": " + err));
		summary.push_back({ false, L"DNS: cannot resolve " + host });
		ctx.line(L"");
		ctx.line(L"Stopped: nothing else can be tested without an address.");
		return;
	}
	{
		std::wstring l;
		for (size_t i = 0; i < addrs.size(); i++)
			l += (i ? L", " : L"") + AddrToString((sockaddr*)&addrs[i].addr);
		ctx.line(L"  ✓ " + host + L" -> " + l);
		summary.push_back({ true, L"DNS: " + host + L" -> " + AddrToString((sockaddr*)&addrs[0].addr) });
	}
	const ResolvedAddr& a = addrs.front();
	if (ctx.cancelled())
		return;

	step(L"2. Local route");
	summary.push_back({ RouteCore(a, ctx), L"Route: local interface selected" });
	if (ctx.cancelled())
		return;

	step(L"3. Ping (ICMP)");
	const PingStats ps = PingCore(a, 4, std::min(o.timeoutMs, 2000), ctx, true);
	if (ctx.cancelled())
		return;
	summary.push_back({ ps.received > 0, ps.received > 0
	                                         ? Fmt(L"Ping: %d/%d replies, avg %.0f ms", ps.received, ps.sent, ps.sumMs / ps.received)
	                                         : std::wstring(L"Ping: no replies (often just ICMP being blocked - not fatal)") });

	step(L"4. TCP ports");
	bool anyTcp = false;
	for (int p : ports)
	{
		if (ctx.cancelled())
			return;
		const bool ok = TcpCore(a, p, o.timeoutMs, ctx);
		anyTcp = anyTcp || ok;
		summary.push_back({ ok, Fmt(L"TCP %d: %s", p, ok ? L"open" : L"not reachable") });
	}

	step(L"5. UDP 3389 (RDP UDP transport)");
	const UdpResult ur = UdpCore(a, 3389, 2, std::min(o.timeoutMs, 2000), ctx, true);
	summary.push_back({ ur != UdpResult::Closed,
	                    ur == UdpResult::Closed ? std::wstring(L"UDP 3389: closed (session will use TCP only - slower)")
	                                            : std::wstring(L"UDP 3389: not refused") });
	if (ctx.cancelled())
		return;

	if (anyTcp)
	{
		step(L"6. RDP protocol + TLS / post-quantum");
		for (int p : ports)
		{
			if (ctx.cancelled())
				return;
			RdpTlsSummary s;
			ProbeRdpPort(o, ctx, p, true, s);
			if (!s.tcpOk)
				continue;
			summary.push_back({ s.negotiated, Fmt(L"RDP %d: %s", p, s.negotiated ? s.protocol.c_str() : L"no RDP response") });
			if (s.tlsOk)
			{
				summary.push_back({ true, L"TLS: " + s.tlsVersion + L", key exchange " + s.group });
				summary.push_back({ s.pqc, s.pqc ? L"Post-quantum: YES (ML-KEM hybrid)"
				                                 : L"Post-quantum: NO (classical key exchange)" });
				summary.push_back({ s.requireCompatible, s.requireCompatible ? L"PQCMode=required: compatible"
				                                                             : L"PQCMode=required: would FAIL" });
				summary.push_back({ s.certTrusted, L"Certificate: " + s.certMessage });
			}
		}
	}

	ctx.line(L"");
	ctx.line(L"=== Summary for " + host + L" ===");
	for (const auto& s : summary)
		ctx.line(std::wstring(s.first ? L"  ✓ " : L"  ✗ ") + s.second);
}
