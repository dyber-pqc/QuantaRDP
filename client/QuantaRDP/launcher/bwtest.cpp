// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
//
// Throughput tools for QuantaRDP Network Tools.
//
//   Speed test  - Internet speed, speedtest-style: idle latency + jitter, multi-stream
//                 HTTPS download and upload, latency under load (bufferbloat). Runs over
//                 WinHTTP, so it honours the system / PAC proxy like a browser does.
//                 Endpoints come from [Tools] in quantardp.ini (default: Cloudflare).
//
//   Bandwidth   - host-to-host, iperf-style: TCP upload, TCP download and UDP at a fixed
//                 offered rate (loss, jitter, reordering) against a QuantaRDP bandwidth
//                 server ("BW server" button or QuantaRDP.exe /bwserver) on the far end.
//
// Bandwidth wire protocol (little endian, TCP + UDP on the same port, default 5201):
//   C->S  BwHello   "QRBW" ver=1 mode(1 TCP up, 2 TCP down, 3 UDP up) pktSize durationMs rateKbps
//   S->C  BwReply   "QRBW" status(0=ok) session
//   mode 1: client streams data, then shutdown(SD_SEND); server replies BwTcpResult
//   mode 2: server streams data for durationMs, then shutdown(SD_SEND)
//   mode 3: client sends UDP datagrams {BwUdpHeader + padding} to the same port at
//           rateKbps, then BwUdpDone over TCP; server replies BwUdpResult

#include "netdiag.hpp"

#include <windows.h>
#include <iphlpapi.h>
#include <timeapi.h>
#include <winhttp.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
// ---------------------------------------------------------------------------
// Formatting

std::wstring Fmt(const wchar_t* f, ...)
{
	wchar_t buf[1024];
	va_list ap;
	va_start(ap, f);
	_vsnwprintf_s(buf, _countof(buf), _TRUNCATE, f, ap);
	va_end(ap);
	return buf;
}

std::wstring Rate(double bitsPerSec)
{
	if (bitsPerSec >= 1e9)
		return Fmt(L"%.2f Gbps", bitsPerSec / 1e9);
	if (bitsPerSec >= 1e6)
		return Fmt(L"%.1f Mbps", bitsPerSec / 1e6);
	return Fmt(L"%.0f Kbps", bitsPerSec / 1e3);
}

std::wstring Size(double bytes)
{
	if (bytes >= 1e9)
		return Fmt(L"%.2f GB", bytes / 1e9);
	if (bytes >= 1e6)
		return Fmt(L"%.1f MB", bytes / 1e6);
	return Fmt(L"%.0f KB", bytes / 1e3);
}

void FillRandom(std::vector<char>& b)
{
	// Incompressible payload so WAN optimizers / compression don't inflate results.
	uint64_t x = 0x9E3779B97F4A7C15ull ^ (uint64_t)(NowMs() * 1000.0);
	for (auto& c : b)
	{
		x ^= x << 13;
		x ^= x >> 7;
		x ^= x << 17;
		c = (char)x;
	}
}

double Median(std::vector<double> v)
{
	if (v.empty())
		return 0;
	std::sort(v.begin(), v.end());
	const size_t n = v.size();
	return n % 2 ? v[n / 2] : (v[n / 2 - 1] + v[n / 2]) / 2.0;
}

double Jitter(const std::vector<double>& v)
{
	// mean absolute difference between consecutive samples
	if (v.size() < 2)
		return 0;
	double sum = 0;
	for (size_t i = 1; i < v.size(); i++)
		sum += std::fabs(v[i] - v[i - 1]);
	return sum / (double)(v.size() - 1);
}

/* Prints the throughput of the last interval once per second. */
class Meter
{
  public:
	explicit Meter(const DiagContext& ctx) : m_ctx(ctx), m_start(NowMs()), m_lastT(m_start)
	{
	}
	void tick(uint64_t total, double* peak = nullptr)
	{
		const double now = NowMs();
		if (now - m_lastT < 1000)
			return;
		const double bps = (double)(total - m_last) * 8000.0 / (now - m_lastT);
		if (peak)
			*peak = std::max(*peak, bps);
		m_ctx.line(Fmt(L"  %5.1fs  %12s", (now - m_start) / 1000.0, Rate(bps).c_str()));
		m_last = total;
		m_lastT = now;
	}

  private:
	const DiagContext& m_ctx;
	double m_start;
	double m_lastT;
	uint64_t m_last = 0;
};

// ---------------------------------------------------------------------------
// WinHTTP speed test

const wchar_t* const kDefaultDownUrl = L"https://speed.cloudflare.com/__down?bytes={bytes}";
constexpr DWORD kDownloadChunk = 25'000'000; // bytes per GET
constexpr DWORD kUploadChunk = 10'000'000;   // bytes per POST

class HInet
{
  public:
	explicit HInet(HINTERNET h = nullptr) : m_h(h)
	{
	}
	~HInet()
	{
		if (m_h)
			WinHttpCloseHandle(m_h);
	}
	HInet(const HInet&) = delete;
	HInet& operator=(const HInet&) = delete;
	HINTERNET get() const
	{
		return m_h;
	}
	explicit operator bool() const
	{
		return m_h != nullptr;
	}

  private:
	HINTERNET m_h;
};

std::wstring WinHttpErr(DWORD e)
{
	wchar_t* msg = nullptr;
	FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_HMODULE | FORMAT_MESSAGE_FROM_SYSTEM |
	                   FORMAT_MESSAGE_IGNORE_INSERTS,
	               GetModuleHandleW(L"winhttp.dll"), e, 0, (LPWSTR)&msg, 0, nullptr);
	std::wstring s = msg ? msg : L"";
	if (msg)
		LocalFree(msg);
	while (!s.empty() && (s.back() == L'\r' || s.back() == L'\n' || s.back() == L' ' || s.back() == L'.'))
		s.pop_back();
	return s.empty() ? Fmt(L"error %lu", e) : s + Fmt(L" (%lu)", e);
}

struct HttpUrl
{
	bool https = false;
	std::wstring host;
	INTERNET_PORT port = 0;
	std::wstring path;
};

bool ParseUrl(const std::wstring& url, HttpUrl& u, std::wstring& err)
{
	URL_COMPONENTS uc{};
	uc.dwStructSize = sizeof(uc);
	uc.dwSchemeLength = (DWORD)-1;
	uc.dwHostNameLength = (DWORD)-1;
	uc.dwUrlPathLength = (DWORD)-1;
	uc.dwExtraInfoLength = (DWORD)-1;
	if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc))
	{
		err = L"invalid URL \"" + url + L"\": " + WinHttpErr(GetLastError());
		return false;
	}
	u.https = uc.nScheme == INTERNET_SCHEME_HTTPS;
	u.host.assign(uc.lpszHostName, uc.dwHostNameLength);
	u.port = uc.nPort;
	u.path.assign(uc.lpszUrlPath ? uc.lpszUrlPath : L"", uc.dwUrlPathLength);
	if (uc.lpszExtraInfo)
		u.path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
	if (u.path.empty())
		u.path = L"/";
	return true;
}

std::wstring ExpandBytes(std::wstring url, uint64_t bytes)
{
	const std::wstring key = L"{bytes}";
	for (size_t p; (p = url.find(key)) != std::wstring::npos;)
		url.replace(p, key.size(), std::to_wstring(bytes));
	return url;
}

std::wstring QueryHeader(HINTERNET req, const wchar_t* name)
{
	wchar_t buf[256] = {};
	DWORD len = sizeof(buf);
	if (!WinHttpQueryHeaders(req, WINHTTP_QUERY_CUSTOM, name, buf, &len, WINHTTP_NO_HEADER_INDEX))
		return {};
	return buf;
}

struct HttpResult
{
	bool ok = false;
	DWORD status = 0;
	double ttfbMs = 0; // request sent -> response headers received
	std::wstring error;
	std::wstring colo;     // Cloudflare: data center that answered
	std::wstring clientIp; // Cloudflare: our public address as seen by the server
};

/* One GET (uploadBytes == 0) or POST of uploadBytes. Body bytes moved are added to
 * counter as they go; stop() aborts the transfer early (still reported as ok). */
HttpResult HttpTransfer(HINTERNET session, const std::wstring& url, DWORD uploadBytes, const std::vector<char>& payload,
                        std::atomic<uint64_t>& counter, const std::function<bool()>& stop)
{
	HttpResult r;
	HttpUrl u;
	if (!ParseUrl(url, u, r.error))
		return r;
	HInet con(WinHttpConnect(session, u.host.c_str(), u.port, 0));
	if (!con)
	{
		r.error = WinHttpErr(GetLastError());
		return r;
	}
	HInet req(WinHttpOpenRequest(con.get(), uploadBytes ? L"POST" : L"GET", u.path.c_str(), nullptr,
	                             WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
	                             (u.https ? WINHTTP_FLAG_SECURE : 0) | WINHTTP_FLAG_REFRESH));
	if (!req)
	{
		r.error = WinHttpErr(GetLastError());
		return r;
	}
	const double t0 = NowMs();
	const wchar_t* hdr = L"Content-Type: application/octet-stream";
	if (!WinHttpSendRequest(req.get(), uploadBytes ? hdr : WINHTTP_NO_ADDITIONAL_HEADERS, uploadBytes ? (DWORD)-1L : 0,
	                        WINHTTP_NO_REQUEST_DATA, 0, uploadBytes, 0))
	{
		r.error = WinHttpErr(GetLastError());
		return r;
	}
	for (DWORD left = uploadBytes; left > 0;)
	{
		if (stop())
		{
			r.ok = true;
			return r;
		}
		const DWORD n = std::min<DWORD>(left, (DWORD)payload.size());
		DWORD written = 0;
		if (!WinHttpWriteData(req.get(), payload.data(), n, &written))
		{
			r.error = WinHttpErr(GetLastError());
			return r;
		}
		counter += written;
		left -= written;
	}
	if (!WinHttpReceiveResponse(req.get(), nullptr))
	{
		r.error = WinHttpErr(GetLastError());
		return r;
	}
	r.ttfbMs = NowMs() - t0;
	DWORD status = 0, len = sizeof(status);
	WinHttpQueryHeaders(req.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
	                    &status, &len, WINHTTP_NO_HEADER_INDEX);
	r.status = status;
	r.colo = QueryHeader(req.get(), L"cf-meta-colo");
	r.clientIp = QueryHeader(req.get(), L"cf-meta-ip");
	if (status >= 400)
	{
		r.error = Fmt(L"server answered HTTP %lu", status);
		return r;
	}
	// Read what has arrived, not a fixed amount: a synchronous WinHttpReadData waits until
	// its buffer is full, so on a slow link a large buffer would hide all progress (and the
	// stop request) for many seconds.
	std::vector<char> buf(256 * 1024);
	for (;;)
	{
		if (stop())
			break;
		DWORD avail = 0;
		if (!WinHttpQueryDataAvailable(req.get(), &avail))
		{
			r.error = WinHttpErr(GetLastError());
			return r;
		}
		if (avail == 0)
			break; // end of response
		DWORD got = 0;
		if (!WinHttpReadData(req.get(), buf.data(), std::min<DWORD>(avail, (DWORD)buf.size()), &got))
		{
			r.error = WinHttpErr(GetLastError());
			return r;
		}
		if (got == 0)
			break;
		if (!uploadBytes)
			counter += got;
	}
	r.ok = true;
	return r;
}

/* Sequential small requests on a warm connection: request round-trip times in ms. */
bool MeasureLatency(HINTERNET ses, const std::wstring& url, int samples, const DiagContext& ctx,
                    std::vector<double>& out, std::wstring& err, HttpResult* first = nullptr)
{
	std::atomic<uint64_t> dummy{ 0 };
	const std::vector<char> none;
	auto never = [] { return false; };
	for (int i = 0; i <= samples && !ctx.cancelled(); i++)
	{
		HttpResult r = HttpTransfer(ses, url, 0, none, dummy, never);
		if (!r.ok)
		{
			err = r.error;
			return false;
		}
		if (i == 0)
		{
			if (first)
				*first = r; // includes DNS, TCP and TLS setup: not a latency sample
			continue;
		}
		out.push_back(r.ttfbMs);
	}
	return true;
}

struct PhaseResult
{
	bool ok = false;
	double avgBps = 0;  // excluding the first second (TCP ramp-up)
	double peakBps = 0; // best 1 s interval
	uint64_t bytes = 0;
	std::vector<double> loadedLatency;
	std::wstring error;
};

PhaseResult RunHttpPhase(HINTERNET ses, const std::wstring& transferUrl, const std::wstring& pingUrl, bool upload,
                         int streams, int durationSec, const DiagContext& ctx)
{
	PhaseResult res;
	std::atomic<uint64_t> bytes{ 0 };
	std::atomic<bool> stop{ false };
	std::atomic<int> active{ streams };
	std::mutex mx;
	std::wstring firstErr;
	std::vector<char> payload(64 * 1024);
	FillRandom(payload);
	auto stopFn = [&] { return stop.load() || ctx.cancelled(); };

	std::vector<std::thread> workers;
	for (int i = 0; i < streams; i++)
		workers.emplace_back([&] {
			while (!stopFn())
			{
				const HttpResult r =
				    HttpTransfer(ses, transferUrl, upload ? kUploadChunk : 0, payload, bytes, stopFn);
				if (!r.ok)
				{
					std::lock_guard<std::mutex> g(mx);
					if (firstErr.empty())
						firstErr = r.error;
					break;
				}
			}
			active--;
		});

	// Latency under load: how much queueing the transfer adds (bufferbloat).
	std::thread pinger([&] {
		std::atomic<uint64_t> dummy{ 0 };
		const std::vector<char> none;
		while (!stopFn())
		{
			const HttpResult r = HttpTransfer(ses, pingUrl, 0, none, dummy, [] { return false; });
			if (!r.ok)
				break;
			{
				std::lock_guard<std::mutex> g(mx);
				res.loadedLatency.push_back(r.ttfbMs);
			}
			for (int i = 0; i < 5 && !stopFn(); i++)
				Sleep(100);
		}
	});

	Meter meter(ctx);
	const double start = NowMs();
	const double end = start + durationSec * 1000.0;
	uint64_t rampBytes = 0;
	double rampT = 0;
	while (NowMs() < end && !ctx.cancelled() && active > 0)
	{
		Sleep(50);
		if (rampT == 0 && NowMs() - start >= 1000)
		{
			rampBytes = bytes;
			rampT = NowMs();
		}
		meter.tick(bytes, &res.peakBps);
	}
	stop = true;
	const double stopT = NowMs();
	res.bytes = bytes;
	for (auto& w : workers)
		w.join();
	pinger.join();

	if (rampT > 0 && stopT - rampT > 500)
		res.avgBps = (double)(res.bytes - rampBytes) * 8000.0 / (stopT - rampT);
	else if (stopT > start)
		res.avgBps = (double)res.bytes * 8000.0 / (stopT - start);
	res.error = firstErr;
	res.ok = res.bytes > 0;
	if (!res.ok && res.error.empty() && !ctx.cancelled())
		res.error = Fmt(L"no data arrived in %d s. The connection may be very slow, or a proxy or security "
		                L"product may be holding the transfer until it completes.",
		                durationSec);
	return res;
}

HINTERNET OpenSession()
{
	const wchar_t* ua = L"QuantaRDP-SpeedTest/1.0 (+https://dyber.org)";
	HINTERNET h = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	if (!h) // before Windows 8.1
		h = WinHttpOpen(ua, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
	return h;
}

void PrintLatency(const wchar_t* label, const std::vector<double>& v, const DiagContext& ctx)
{
	if (v.empty())
		return;
	ctx.line(Fmt(L"  %s min %.1f ms, median %.1f ms, max %.1f ms, jitter %.1f ms (%zu samples)", label,
	             *std::min_element(v.begin(), v.end()), Median(v), *std::max_element(v.begin(), v.end()), Jitter(v),
	             v.size()));
}

// ---------------------------------------------------------------------------
// Bandwidth test (client + server)

const char kMagic[4] = { 'Q', 'R', 'B', 'W' };
constexpr uint32_t kUdpMagic = 0x55425251; // "QRBU"
constexpr uint8_t kVersion = 1;
enum : uint8_t
{
	BwTcpUp = 1,
	BwTcpDown = 2,
	BwUdpUp = 3
};

#pragma pack(push, 1)
struct BwHello
{
	char magic[4];
	uint8_t version;
	uint8_t mode;
	uint16_t packetSize;
	uint32_t durationMs;
	uint32_t rateKbps;
};
struct BwReply
{
	char magic[4];
	uint8_t status;
	uint8_t reserved[3];
	uint32_t session;
	uint32_t reserved2;
};
struct BwTcpResult
{
	uint64_t bytes;
	uint32_t elapsedMs;
	uint32_t reserved;
};
struct BwUdpDone
{
	uint32_t sent;
	uint32_t reserved;
};
struct BwUdpResult
{
	uint32_t received;
	uint32_t outOfOrder;
	uint32_t jitterUs;
	uint32_t elapsedMs;
	uint64_t bytes;
};
struct BwUdpHeader
{
	uint32_t magic;
	uint32_t session;
	uint32_t seq;
	uint32_t reserved;
	uint64_t sendUs;
};
#pragma pack(pop)
static_assert(sizeof(BwHello) == 16 && sizeof(BwReply) == 16 && sizeof(BwUdpHeader) == 24, "wire layout");

/* Same layout as TCP_INFO_v0 in mstcpip.h (Windows 10 1703+); declared here so the
 * build does not depend on NTDDI_VERSION. */
struct TcpInfoV0
{
	int State;
	ULONG Mss;
	ULONG64 ConnectionTimeMs;
	BOOLEAN TimestampsEnabled;
	ULONG RttUs;
	ULONG MinRttUs;
	ULONG BytesInFlight;
	ULONG Cwnd;
	ULONG SndWnd;
	ULONG RcvWnd;
	ULONG RcvBuf;
	ULONG64 BytesOut;
	ULONG64 BytesIn;
	ULONG BytesReordered;
	ULONG BytesRetrans;
	ULONG FastRetrans;
	ULONG DupAcksIn;
	ULONG TimeoutEpisodes;
	UCHAR SynRetrans;
};
constexpr DWORD kSioTcpInfo = _WSAIORW(IOC_VENDOR, 39);
constexpr DWORD kSioUdpConnReset = _WSAIOW(IOC_VENDOR, 12);

bool GetTcpInfo(SOCKET s, TcpInfoV0& info)
{
	DWORD ver = 0, ret = 0;
	return WSAIoctl(s, kSioTcpInfo, &ver, sizeof(ver), &info, sizeof(info), &ret, nullptr, nullptr) == 0;
}

void SetNonBlocking(SOCKET s, bool on)
{
	u_long v = on ? 1 : 0;
	ioctlsocket(s, FIONBIO, &v);
}

bool WaitReadable(SOCKET s, int timeoutMs)
{
	fd_set r;
	FD_ZERO(&r);
	FD_SET(s, &r);
	timeval tv{ timeoutMs / 1000, (timeoutMs % 1000) * 1000 };
	return select(0, &r, nullptr, nullptr, &tv) > 0;
}

bool SendAll(SOCKET s, const void* p, int n)
{
	const char* c = (const char*)p;
	while (n > 0)
	{
		const int k = send(s, c, n, 0);
		if (k <= 0)
			return false;
		c += k;
		n -= k;
	}
	return true;
}

bool RecvAll(SOCKET s, void* p, int n, int timeoutMs, const DiagContext& ctx)
{
	char* c = (char*)p;
	const double end = NowMs() + timeoutMs;
	while (n > 0)
	{
		if (ctx.cancelled() || NowMs() >= end)
			return false;
		if (!WaitReadable(s, 250))
			continue;
		const int k = recv(s, c, n, 0);
		if (k <= 0)
			return false;
		c += k;
		n -= k;
	}
	return true;
}

/* Non-blocking socket: send what fits within waitMs. Bytes sent, 0 if none, -1 on error. */
int SendSome(SOCKET s, const char* p, int n, int waitMs)
{
	fd_set w;
	FD_ZERO(&w);
	FD_SET(s, &w);
	timeval tv{ 0, waitMs * 1000 };
	const int sel = select(0, nullptr, &w, nullptr, &tv);
	if (sel < 0)
		return -1;
	if (sel == 0)
		return 0;
	const int k = send(s, p, n, 0);
	if (k == SOCKET_ERROR)
		return WSAGetLastError() == WSAEWOULDBLOCK ? 0 : -1;
	return k;
}

std::wstring TcpInfoText(const TcpInfoV0& ti)
{
	const double retransPct = ti.BytesOut ? 100.0 * ti.BytesRetrans / (double)ti.BytesOut : 0.0;
	return Fmt(L"RTT %.1f ms (min %.1f ms), retransmitted %s (%.2f%%), congestion window %s", ti.RttUs / 1000.0,
	           ti.MinRttUs / 1000.0, Size(ti.BytesRetrans).c_str(), retransPct, Size(ti.Cwnd).c_str());
}

// ---- server ----------------------------------------------------------------

void ServeSession(SOCKET cs, SOCKET us, const SOCKADDR_STORAGE& peer, uint32_t session, const DiagContext& ctx)
{
	const std::wstring who = L"[" + AddrToString((const sockaddr*)&peer, true) + L"] ";
	BwHello h{};
	if (!RecvAll(cs, &h, sizeof(h), 5000, ctx) || memcmp(h.magic, kMagic, 4) != 0 || h.version != kVersion)
	{
		ctx.line(who + L"not a QuantaRDP bandwidth client - closed.");
		return;
	}
	const uint32_t durMs = std::clamp<uint32_t>(h.durationMs, 1000, 120000);
	BwReply rep{};
	memcpy(rep.magic, kMagic, 4);
	rep.status = (h.mode >= BwTcpUp && h.mode <= BwUdpUp) ? 0 : 1;
	rep.session = session;
	if (!SendAll(cs, &rep, sizeof(rep)) || rep.status)
		return;

	std::vector<char> buf(128 * 1024);
	const double start = NowMs();

	if (h.mode == BwTcpUp)
	{
		ctx.line(who + Fmt(L"TCP upload test (%u s)", durMs / 1000));
		uint64_t bytes = 0;
		const double limit = start + durMs + 10000;
		while (!ctx.cancelled() && NowMs() < limit)
		{
			if (!WaitReadable(cs, 250))
				continue;
			const int k = recv(cs, buf.data(), (int)buf.size(), 0);
			if (k <= 0)
				break; // 0: the client finished sending
			bytes += (uint64_t)k;
		}
		const double el = std::max(1.0, NowMs() - start);
		BwTcpResult res{ bytes, (uint32_t)el, 0 };
		SendAll(cs, &res, sizeof(res));
		ctx.line(who + Fmt(L"  received %s in %.1f s = %s", Size((double)bytes).c_str(), el / 1000.0,
		                   Rate((double)bytes * 8000.0 / el).c_str()));
	}
	else if (h.mode == BwTcpDown)
	{
		ctx.line(who + Fmt(L"TCP download test (%u s)", durMs / 1000));
		FillRandom(buf);
		uint64_t bytes = 0;
		SetNonBlocking(cs, true);
		while (!ctx.cancelled() && NowMs() - start < durMs)
		{
			const int k = SendSome(cs, buf.data(), (int)buf.size(), 100);
			if (k < 0)
				break;
			bytes += (uint64_t)k;
		}
		TcpInfoV0 ti{};
		const bool haveTi = GetTcpInfo(cs, ti);
		SetNonBlocking(cs, false);
		shutdown(cs, SD_SEND);
		const double el = std::max(1.0, NowMs() - start);
		// wait (briefly) for the client to close its side
		for (const double until = NowMs() + 5000; NowMs() < until && !ctx.cancelled();)
			if (WaitReadable(cs, 250) && recv(cs, buf.data(), (int)buf.size(), 0) <= 0)
				break;
		ctx.line(who + Fmt(L"  sent %s in %.1f s = %s", Size((double)bytes).c_str(), el / 1000.0,
		                   Rate((double)bytes * 8000.0 / el).c_str()));
		if (haveTi)
			ctx.line(who + L"  " + TcpInfoText(ti));
	}
	else
	{
		ctx.line(who + Fmt(L"UDP test (%u s, %s offered)", durMs / 1000, Rate(h.rateKbps * 1000.0).c_str()));
		uint32_t received = 0, outOfOrder = 0, expected = 0;
		uint64_t bytes = 0;
		double jitterUs = 0, lastTransit = 0;
		bool haveTransit = false, gotDone = false;
		BwUdpDone done{};
		double drainUntil = 0;
		const double limit = start + durMs + 15000;
		while (!ctx.cancelled() && NowMs() < limit)
		{
			if (gotDone && NowMs() >= drainUntil)
				break;
			fd_set r;
			FD_ZERO(&r);
			FD_SET(us, &r);
			if (!gotDone)
				FD_SET(cs, &r);
			timeval tv{ 0, 100000 };
			if (select(0, &r, nullptr, nullptr, &tv) <= 0)
				continue;
			if (!gotDone && FD_ISSET(cs, &r))
			{
				if (!RecvAll(cs, &done, sizeof(done), 2000, ctx))
					break; // client went away
				gotDone = true;
				drainUntil = NowMs() + 300; // datagrams still in flight
			}
			if (FD_ISSET(us, &r))
			{
				for (;;) // the UDP socket is non-blocking: drain everything queued
				{
					SOCKADDR_STORAGE from{};
					int fl = sizeof(from);
					const int k = recvfrom(us, buf.data(), (int)buf.size(), 0, (sockaddr*)&from, &fl);
					if (k == SOCKET_ERROR)
						break;
					if (k < (int)sizeof(BwUdpHeader))
						continue;
					BwUdpHeader hd{};
					memcpy(&hd, buf.data(), sizeof(hd));
					if (hd.magic != kUdpMagic || hd.session != session)
						continue; // stray / previous session
					received++;
					bytes += (uint64_t)k;
					if (hd.seq < expected)
						outOfOrder++;
					else
						expected = hd.seq + 1;
					// RFC 3550 interarrival jitter; clock offset cancels out in the differences
					const double transit = NowMs() * 1000.0 - (double)hd.sendUs;
					if (haveTransit)
						jitterUs += (std::fabs(transit - lastTransit) - jitterUs) / 16.0;
					lastTransit = transit;
					haveTransit = true;
				}
			}
		}
		const double el = NowMs() - start;
		BwUdpResult res{ received, outOfOrder, (uint32_t)jitterUs, (uint32_t)el, bytes };
		if (gotDone)
			SendAll(cs, &res, sizeof(res));
		const uint32_t lost = done.sent > received ? done.sent - received : 0;
		ctx.line(who + Fmt(L"  received %u of %u datagrams (%.2f%% loss), jitter %.2f ms, %u out of order", received,
		                   done.sent, done.sent ? 100.0 * lost / done.sent : 0.0, jitterUs / 1000.0, outOfOrder));
	}
}

void PrintLocalAddresses(const DiagContext& ctx)
{
	ULONG len = 16 * 1024;
	std::vector<BYTE> buf(len);
	ULONG rc;
	while ((rc = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
	                                  nullptr, (IP_ADAPTER_ADDRESSES*)buf.data(), &len)) == ERROR_BUFFER_OVERFLOW)
		buf.resize(len);
	if (rc != NO_ERROR)
		return;
	for (auto* a = (IP_ADAPTER_ADDRESSES*)buf.data(); a; a = a->Next)
	{
		if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
			continue;
		for (auto* u = a->FirstUnicastAddress; u; u = u->Next)
		{
			const sockaddr* sa = u->Address.lpSockaddr;
			if (sa->sa_family == AF_INET6 && IN6_IS_ADDR_LINKLOCAL(&((const sockaddr_in6*)sa)->sin6_addr))
				continue;
			ctx.line(L"    " + AddrToString(sa) + L"   (" + a->FriendlyName + L")");
		}
	}
}

// ---- client ------------------------------------------------------------------

struct BwConn
{
	SOCKET s = INVALID_SOCKET;
	uint32_t session = 0;
	ResolvedAddr addr;
	~BwConn()
	{
		if (s != INVALID_SOCKET)
			closesocket(s);
	}
};

bool BwOpen(const std::vector<ResolvedAddr>& addrs, uint8_t mode, uint32_t durMs, uint32_t rateKbps, uint16_t pkt,
            int timeoutMs, const DiagContext& ctx, BwConn& c)
{
	int lastErr = 0;
	for (const auto& a : addrs)
	{
		double ms = 0;
		int err = 0;
		SOCKET s = ConnectTcp(a, timeoutMs, ms, err);
		if (s == INVALID_SOCKET)
		{
			lastErr = err;
			continue;
		}
		BwHello h{};
		memcpy(h.magic, kMagic, 4);
		h.version = kVersion;
		h.mode = mode;
		h.packetSize = pkt;
		h.durationMs = durMs;
		h.rateKbps = rateKbps;
		BwReply r{};
		if (!SendAll(s, &h, sizeof(h)) || !RecvAll(s, &r, sizeof(r), timeoutMs, ctx) || memcmp(r.magic, kMagic, 4) != 0 ||
		    r.status != 0)
		{
			closesocket(s);
			ctx.line(L"  " + AddrToString((const sockaddr*)&a.addr, true) +
			         L" accepted the connection but is not a QuantaRDP bandwidth server.");
			return false;
		}
		c.s = s;
		c.session = r.session;
		c.addr = a;
		return true;
	}
	ctx.line(L"  Could not connect to the bandwidth server: " + WsaErrorText(lastErr));
	ctx.line(L"  Start it on the far end first: Network Tools > BW server, or QuantaRDP.exe /bwserver");
	return false;
}

struct BwSummary
{
	double upBps = -1, downBps = -1;
	bool udpRan = false;
	double udpOfferedBps = 0, udpDeliveredBps = 0, udpLossPct = 0, udpJitterMs = 0;
	uint32_t udpReceived = 0;
	double rttMs = -1;
};

bool BwTcpUpload(const std::vector<ResolvedAddr>& addrs, uint32_t durMs, int timeoutMs, const DiagContext& ctx,
                 BwSummary& sum)
{
	BwConn c;
	if (!BwOpen(addrs, BwTcpUp, durMs, 0, 0, timeoutMs, ctx, c))
		return false;
	ctx.line(L"  connected to " + AddrToString((const sockaddr*)&c.addr.addr, true));
	std::vector<char> buf(128 * 1024);
	FillRandom(buf);
	SetNonBlocking(c.s, true);
	uint64_t sent = 0;
	Meter meter(ctx);
	const double start = NowMs();
	while (!ctx.cancelled() && NowMs() - start < durMs)
	{
		meter.tick(sent);
		const int k = SendSome(c.s, buf.data(), (int)buf.size(), 100);
		if (k < 0)
		{
			ctx.line(L"  send failed: " + WsaErrorText(WSAGetLastError()));
			break;
		}
		sent += (uint64_t)k;
	}
	TcpInfoV0 ti{};
	const bool haveTi = GetTcpInfo(c.s, ti);
	SetNonBlocking(c.s, false);
	shutdown(c.s, SD_SEND);
	BwTcpResult res{};
	if (RecvAll(c.s, &res, sizeof(res), 15000, ctx) && res.elapsedMs > 0)
	{
		sum.upBps = (double)res.bytes * 8000.0 / res.elapsedMs;
		ctx.line(L"  Upload: " + Rate(sum.upBps) +
		         Fmt(L"   (server received %s in %.1f s)", Size((double)res.bytes).c_str(), res.elapsedMs / 1000.0));
	}
	else if (!ctx.cancelled())
		ctx.line(L"  No result from the server.");
	if (haveTi)
	{
		ctx.line(L"  TCP: " + TcpInfoText(ti));
		sum.rttMs = ti.RttUs / 1000.0;
	}
	return true;
}

bool BwTcpDownload(const std::vector<ResolvedAddr>& addrs, uint32_t durMs, int timeoutMs, const DiagContext& ctx,
                   BwSummary& sum)
{
	BwConn c;
	if (!BwOpen(addrs, BwTcpDown, durMs, 0, 0, timeoutMs, ctx, c))
		return false;
	std::vector<char> buf(256 * 1024);
	uint64_t got = 0;
	Meter meter(ctx);
	const double start = NowMs();
	const double limit = start + durMs + 10000;
	while (!ctx.cancelled() && NowMs() < limit)
	{
		meter.tick(got);
		if (!WaitReadable(c.s, 100))
			continue;
		const int k = recv(c.s, buf.data(), (int)buf.size(), 0);
		if (k <= 0)
			break; // server finished
		got += (uint64_t)k;
	}
	const double el = std::max(1.0, NowMs() - start);
	sum.downBps = (double)got * 8000.0 / el;
	ctx.line(L"  Download: " + Rate(sum.downBps) +
	         Fmt(L"   (received %s in %.1f s)", Size((double)got).c_str(), el / 1000.0));
	TcpInfoV0 ti{};
	if (GetTcpInfo(c.s, ti))
		ctx.line(Fmt(L"  TCP: RTT %.1f ms (min %.1f ms), receive window %s", ti.RttUs / 1000.0, ti.MinRttUs / 1000.0,
		             Size(ti.RcvWnd).c_str()));
	return true;
}

bool BwUdp(const std::vector<ResolvedAddr>& addrs, uint32_t durMs, uint32_t rateKbps, int timeoutMs,
           const DiagContext& ctx, BwSummary& sum)
{
	constexpr uint16_t kPkt = 1200; // below typical path MTU, close to RDP-UDP datagram sizes
	BwConn c;
	if (!BwOpen(addrs, BwUdpUp, durMs, rateKbps, kPkt, timeoutMs, ctx, c))
		return false;
	SOCKET u = socket(c.addr.family, SOCK_DGRAM, IPPROTO_UDP);
	if (u == INVALID_SOCKET || connect(u, (const sockaddr*)&c.addr.addr, c.addr.len) == SOCKET_ERROR)
	{
		ctx.line(L"  UDP socket: " + WsaErrorText(WSAGetLastError()));
		if (u != INVALID_SOCKET)
			closesocket(u);
		return false;
	}
	BOOL off = FALSE;
	DWORD ret = 0;
	WSAIoctl(u, kSioUdpConnReset, &off, sizeof(off), nullptr, 0, &ret, nullptr, nullptr);
	int sb = 1 << 20;
	setsockopt(u, SOL_SOCKET, SO_SNDBUF, (const char*)&sb, sizeof(sb));

	std::vector<char> pk(kPkt);
	FillRandom(pk);
	const double pps = rateKbps * 1000.0 / (kPkt * 8.0);
	uint32_t seq = 0;
	uint64_t bytes = 0;
	uint32_t sendErrors = 0;
	timeBeginPeriod(1); // 1 ms pacing granularity
	Meter meter(ctx);
	const double start = NowMs();
	while (!ctx.cancelled())
	{
		const double el = NowMs() - start;
		if (el >= durMs)
			break;
		meter.tick(bytes);
		const double target = el / 1000.0 * pps;
		for (int burst = 0; seq < target && burst < 256; burst++)
		{
			const BwUdpHeader hd{ kUdpMagic, c.session, seq, 0, (uint64_t)(NowMs() * 1000.0) };
			memcpy(pk.data(), &hd, sizeof(hd));
			if (send(u, pk.data(), kPkt, 0) == SOCKET_ERROR)
				sendErrors++;
			else
				bytes += kPkt;
			seq++;
		}
		if (seq >= target)
			Sleep(1);
	}
	timeEndPeriod(1);
	closesocket(u);
	if (ctx.cancelled())
		return true;

	const BwUdpDone done{ seq, 0 };
	BwUdpResult r{};
	if (!SendAll(c.s, &done, sizeof(done)) || !RecvAll(c.s, &r, sizeof(r), 10000, ctx))
	{
		ctx.line(L"  No result from the server.");
		return true;
	}
	const double secs = durMs / 1000.0;
	const uint32_t lost = seq > r.received ? seq - r.received : 0;
	sum.udpRan = true;
	sum.udpReceived = r.received;
	sum.udpOfferedBps = bytes * 8.0 / secs;
	sum.udpDeliveredBps = r.bytes * 8.0 / secs;
	sum.udpLossPct = seq ? 100.0 * lost / seq : 0.0;
	sum.udpJitterMs = r.jitterUs / 1000.0;
	ctx.line(L"  Offered " + Rate(sum.udpOfferedBps) + L", delivered " + Rate(sum.udpDeliveredBps));
	ctx.line(Fmt(L"  Datagrams: sent %u, received %u, lost %u (%.2f%%), out of order %u", seq, r.received, lost,
	             sum.udpLossPct, r.outOfOrder));
	ctx.line(Fmt(L"  Jitter: %.2f ms", sum.udpJitterMs));
	if (sendErrors)
		ctx.line(Fmt(L"  %u datagram(s) could not be sent locally.", sendErrors));
	if (r.received == 0)
		ctx.line(L"  No datagrams arrived: UDP to this port is blocked on the path. (RDP then runs over TCP only.)");
	return true;
}
} // namespace

// ---------------------------------------------------------------------------
// Public entry points

void DiagSpeedTest(const DiagOptions& o, const DiagContext& ctx)
{
	const std::wstring downTpl = o.speedDownUrl.empty() ? kDefaultDownUrl : o.speedDownUrl;
	const std::wstring upUrl = o.speedUpUrl;
	const int streams = std::clamp(o.streams, 1, 16);
	const int secs = std::clamp(o.durationSec, 3, 60);

	HInet ses(OpenSession());
	if (!ses)
	{
		ctx.line(L"WinHTTP: " + WinHttpErr(GetLastError()));
		return;
	}
	WinHttpSetTimeouts(ses.get(), 10000, 10000, 15000, 15000);
	DWORD maxConns = (DWORD)streams + 4;
	WinHttpSetOption(ses.get(), WINHTTP_OPTION_MAX_CONNS_PER_SERVER, &maxConns, sizeof(maxConns));

	HttpUrl du;
	std::wstring err;
	if (!ParseUrl(ExpandBytes(downTpl, 0), du, err))
	{
		ctx.line(err);
		return;
	}
	ctx.line(Fmt(L"Internet speed test: %d stream(s), %d s per direction, via %s", streams, secs,
	             du.host.c_str()));
	ctx.line(L"  (system proxy settings apply; endpoints are set in quantardp.ini [Tools])");
	ctx.line(L"");

	// 1. idle latency
	ctx.line(L"Latency (idle, HTTPS request round trip):");
	std::vector<double> idle;
	HttpResult first;
	const std::wstring pingUrl = ExpandBytes(downTpl, 0);
	if (!MeasureLatency(ses.get(), pingUrl, 10, ctx, idle, err, &first))
	{
		ctx.line(L"  Request to " + du.host + L" failed: " + err);
		ctx.line(L"  Check Internet access / proxy, or point [Tools] SpeedDownloadUrl at a reachable server.");
		return;
	}
	ctx.line(Fmt(L"  First request (DNS + TCP + TLS setup): %.0f ms", first.ttfbMs));
	if (!first.colo.empty())
		ctx.line(L"  Server location: " + first.colo);
	if (!first.clientIp.empty())
		ctx.line(L"  Public IP seen by server: " + first.clientIp);
	PrintLatency(L"Idle latency:", idle, ctx);
	if (ctx.cancelled())
		return;

	// 2. download
	ctx.line(L"");
	ctx.line(L"Download:");
	const PhaseResult down =
	    RunHttpPhase(ses.get(), ExpandBytes(downTpl, kDownloadChunk), pingUrl, false, streams, secs, ctx);
	if (!down.error.empty())
		ctx.line(L"  Note: " + down.error);
	if (down.ok)
	{
		ctx.line(L"  Download: " + Rate(down.avgBps) + L"   (peak " + Rate(down.peakBps) + L", " +
		         Size((double)down.bytes) + L" transferred)");
		PrintLatency(L"Latency during download:", down.loadedLatency, ctx);
	}
	if (ctx.cancelled())
		return;

	// 3. upload
	PhaseResult up;
	if (!upUrl.empty())
	{
		ctx.line(L"");
		ctx.line(L"Upload:");
		up = RunHttpPhase(ses.get(), ExpandBytes(upUrl, kUploadChunk), pingUrl, true, streams, secs, ctx);
		if (!up.error.empty())
			ctx.line(L"  Note: " + up.error);
		if (up.ok)
		{
			ctx.line(L"  Upload: " + Rate(up.avgBps) + L"   (peak " + Rate(up.peakBps) + L", " +
			         Size((double)up.bytes) + L" transferred)");
			PrintLatency(L"Latency during upload:", up.loadedLatency, ctx);
		}
	}
	if (ctx.cancelled())
		return;

	// 4. summary
	const double idleMs = Median(idle);
	const double loadedMs = std::max(Median(down.loadedLatency), Median(up.loadedLatency));
	ctx.line(L"");
	ctx.line(L"==== Summary ====");
	ctx.line(L"  Download        : " + (down.ok ? Rate(down.avgBps) : std::wstring(L"failed")));
	ctx.line(L"  Upload          : " + (upUrl.empty() ? std::wstring(L"skipped (no upload URL)")
	                                                  : up.ok ? Rate(up.avgBps) : std::wstring(L"failed")));
	ctx.line(Fmt(L"  Latency         : %.0f ms idle, %.0f ms jitter", idleMs, Jitter(idle)));
	if (loadedMs > 0)
		ctx.line(Fmt(L"  Under load      : %.0f ms (+%.0f ms queueing)", loadedMs, std::max(0.0, loadedMs - idleMs)));
	ctx.line(L"");
	ctx.line(L"  Rough guide for RDP: 1.5-2 Mbps per session for office work, 5-10+ Mbps for video,");
	ctx.line(L"  high resolutions or multiple monitors. Latency under ~100 ms feels responsive; more than");
	ctx.line(L"  ~100 ms extra latency under load (bufferbloat) makes sessions lag while other traffic runs.");
	ctx.line(L"  This measures the Internet path; for the path to one host, run Bandwidth against a BW server.");
}

void DiagBandwidth(const DiagOptions& o, const DiagContext& ctx)
{
	std::wstring host;
	int port = 0;
	SplitHostPort(o.host, host, port);
	if (host.empty())
	{
		ctx.line(L"Enter the host running the QuantaRDP bandwidth server (Network Tools > BW server).");
		return;
	}
	if (port == 0)
		port = o.bandwidthPort > 0 ? o.bandwidthPort : 5201;
	std::vector<ResolvedAddr> addrs;
	std::wstring err;
	if (!ResolveHost(host, port, addrs, err))
	{
		ctx.line(L"Could not resolve " + host + L": " + err);
		return;
	}
	const uint32_t durMs = (uint32_t)std::clamp(o.durationSec, 1, 60) * 1000;
	const uint32_t rateKbps = (uint32_t)std::clamp(o.udpRateMbps, 1, 10000) * 1000;
	ctx.line(Fmt(L"Bandwidth test to %s port %d (TCP + UDP), %u s per test", host.c_str(), port, durMs / 1000));

	BwSummary sum;
	ctx.line(L"");
	ctx.line(L"[1/3] TCP upload (this computer -> server)");
	if (!BwTcpUpload(addrs, durMs, o.timeoutMs, ctx, sum) || ctx.cancelled())
		return;
	ctx.line(L"");
	ctx.line(L"[2/3] TCP download (server -> this computer)");
	if (!BwTcpDownload(addrs, durMs, o.timeoutMs, ctx, sum) || ctx.cancelled())
		return;
	ctx.line(L"");
	ctx.line(L"[3/3] UDP (this computer -> server) at " + Rate(rateKbps * 1000.0));
	if (!BwUdp(addrs, durMs, rateKbps, o.timeoutMs, ctx, sum) || ctx.cancelled())
		return;

	ctx.line(L"");
	ctx.line(L"==== Summary: " + host + Fmt(L":%d ====", port));
	ctx.line(L"  TCP upload      : " + (sum.upBps >= 0 ? Rate(sum.upBps) : std::wstring(L"n/a")));
	ctx.line(L"  TCP download    : " + (sum.downBps >= 0 ? Rate(sum.downBps) : std::wstring(L"n/a")));
	if (sum.rttMs >= 0)
		ctx.line(Fmt(L"  TCP RTT         : %.1f ms", sum.rttMs));
	if (sum.udpRan)
	{
		ctx.line(L"  UDP             : " + Rate(sum.udpDeliveredBps) + L" delivered of " + Rate(sum.udpOfferedBps) +
		         Fmt(L", loss %.2f%%, jitter %.2f ms", sum.udpLossPct, sum.udpJitterMs));
		if (sum.udpReceived == 0)
			ctx.line(L"  ! UDP is blocked: RDP will use TCP only (higher latency on lossy links).");
		else if (sum.udpLossPct > 1.0)
			ctx.line(L"  ! UDP loss above 1% at this rate - lower UDP rate to find the clean capacity.");
		else if (sum.udpJitterMs > 30.0)
			ctx.line(L"  ! High jitter - interactive sessions may feel uneven.");
		else
			ctx.line(L"  UDP path is clean at this rate.");
	}
}

void DiagBandwidthServer(const DiagOptions& o, const DiagContext& ctx)
{
	const int port = o.bandwidthPort > 0 ? o.bandwidthPort : 5201;
	SOCKET ls = INVALID_SOCKET, us = INVALID_SOCKET;
	auto closeAll = [&] {
		if (ls != INVALID_SOCKET)
			closesocket(ls);
		if (us != INVALID_SOCKET)
			closesocket(us);
		ls = us = INVALID_SOCKET;
	};
	auto open = [&](int fam) -> bool {
		ls = socket(fam, SOCK_STREAM, IPPROTO_TCP);
		us = socket(fam, SOCK_DGRAM, IPPROTO_UDP);
		if (ls == INVALID_SOCKET || us == INVALID_SOCKET)
			return false;
		SOCKADDR_STORAGE ss{};
		int len = 0;
		if (fam == AF_INET6)
		{
			DWORD v6only = 0; // dual stack: accept IPv4 too
			setsockopt(ls, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&v6only, sizeof(v6only));
			setsockopt(us, IPPROTO_IPV6, IPV6_V6ONLY, (const char*)&v6only, sizeof(v6only));
			auto* a = (sockaddr_in6*)&ss;
			a->sin6_family = AF_INET6;
			a->sin6_port = htons((u_short)port);
			len = sizeof(sockaddr_in6);
		}
		else
		{
			auto* a = (sockaddr_in*)&ss;
			a->sin_family = AF_INET;
			a->sin_port = htons((u_short)port);
			len = sizeof(sockaddr_in);
		}
		BOOL excl = TRUE;
		setsockopt(ls, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof(excl));
		setsockopt(us, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&excl, sizeof(excl));
		if (bind(ls, (const sockaddr*)&ss, len) == SOCKET_ERROR || listen(ls, 4) == SOCKET_ERROR ||
		    bind(us, (const sockaddr*)&ss, len) == SOCKET_ERROR)
			return false;
		return true;
	};
	bool dual = true;
	if (!open(AF_INET6))
	{
		closeAll();
		dual = false;
		if (!open(AF_INET))
		{
			ctx.line(Fmt(L"Could not listen on port %d: ", port) + WsaErrorText(WSAGetLastError()));
			closeAll();
			return;
		}
	}
	SetNonBlocking(us, true);
	int rb = 4 << 20;
	setsockopt(us, SOL_SOCKET, SO_RCVBUF, (const char*)&rb, sizeof(rb));
	BOOL off = FALSE;
	DWORD ret = 0;
	WSAIoctl(us, kSioUdpConnReset, &off, sizeof(off), nullptr, 0, &ret, nullptr, nullptr);

	ctx.line(Fmt(L"QuantaRDP bandwidth server listening on TCP + UDP port %d (%s).", port,
	             dual ? L"IPv4 + IPv6" : L"IPv4"));
	ctx.line(L"  This computer's addresses:");
	PrintLocalAddresses(ctx);
	ctx.line(L"  On the other computer: Network Tools > Host = one of these addresses > Bandwidth.");
	ctx.line(L"  If Windows Defender Firewall asks, allow QuantaRDP on the networks you test from.");
	ctx.line(L"  Press Stop to shut the server down.");
	ctx.line(L"");

	uint32_t session = GetTickCount() * 2654435761u;
	while (!ctx.cancelled())
	{
		if (!WaitReadable(ls, 250))
			continue;
		SOCKADDR_STORAGE peer{};
		int plen = sizeof(peer);
		SOCKET cs = accept(ls, (sockaddr*)&peer, &plen);
		if (cs == INVALID_SOCKET)
			continue;
		ServeSession(cs, us, peer, ++session, ctx);
		closesocket(cs);
	}
	closeAll();
	ctx.line(L"Bandwidth server stopped.");
}
