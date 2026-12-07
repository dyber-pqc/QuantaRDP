// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 Dyber, Inc.
#pragma once
// QuantaRDP network diagnostics: native equivalents of the PowerShell / CLI tools
// used to troubleshoot RDP connectivity.
//
//   Ping          Test-Connection / ping            (ICMP echo, IPv4 + IPv6, continuous)
//   Traceroute    Test-NetConnection -TraceRoute     (ICMP with increasing TTL)
//   TCP port      Test-NetConnection -Port           (connect with timeout, refused vs filtered)
//   UDP port      (probe; ICMP port-unreachable => closed, silence => open|filtered)
//   DNS           Resolve-DnsName / nslookup         (A, AAAA, CNAME, MX, NS, PTR, SOA, SRV, TXT; custom server)
//   Route         Find-NetRoute                      (interface, source address, next hop)
//   RDP / TLS     (X.224 negotiation, NLA, TLS version, cipher, ML-KEM group, certificate, Windows trust)
//   HTTP(S)       Invoke-WebRequest                  (status + headers; TLS/PQC details for https)
//   IP config     ipconfig /all / Get-NetIPConfiguration
//   Connections   netstat -ano / Get-NetTCPConnection, Get-NetUDPEndpoint
//   Full check    DNS -> route -> ping -> TCP -> UDP -> RDP/TLS, with a summary
//   Speed test    Internet download/upload/latency (speedtest-style)
//   Bandwidth     host-to-host TCP/UDP throughput, loss, jitter (iperf-style)

#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <functional>
#include <string>
#include <vector>

struct DiagOptions
{
	std::wstring host;        // host name, IP address, or URL (HTTP tool)
	std::wstring ports;       // e.g. "3389" or "3389,443"
	int count = 4;            // ping / UDP probes; 0 = ping until stopped
	int timeoutMs = 3000;     // per probe
	std::wstring dnsType = L"Auto";
	std::wstring dnsServer;   // optional IPv4 DNS server for DNS lookups
	bool resolveNames = true; // reverse-resolve traceroute hops

	// Speed / bandwidth tests
	int durationSec = 10;        // per direction
	int udpRateMbps = 50;        // offered UDP load for the bandwidth test
	int streams = 4;             // parallel HTTP streams for the speed test
	std::wstring speedDownUrl;   // download URL; "{bytes}" is replaced with the request size
	std::wstring speedUpUrl;     // upload (POST) URL; empty = skip upload
	int bandwidthPort = 5201;    // QuantaRDP bandwidth server port (TCP + UDP)
};

class DiagContext
{
  public:
	using Sink = std::function<void(const std::wstring&)>;
	DiagContext(Sink sink, const std::atomic<bool>& cancel) : m_sink(std::move(sink)), m_cancel(cancel)
	{
	}
	void line(const std::wstring& s) const
	{
		m_sink(s);
	}
	bool cancelled() const
	{
		return m_cancel.load();
	}
	/* Sleep that wakes early when cancelled. Returns false if cancelled. */
	bool sleep(int ms) const;

  private:
	Sink m_sink;
	const std::atomic<bool>& m_cancel;
};

// ---- shared helpers -------------------------------------------------------

struct ResolvedAddr
{
	SOCKADDR_STORAGE addr{};
	int len = 0;
	int family = AF_UNSPEC;
};

bool ResolveHost(const std::wstring& host, int port, std::vector<ResolvedAddr>& out, std::wstring& err);
std::wstring AddrToString(const sockaddr* sa, bool withPort = false);
std::vector<int> ParsePorts(const std::wstring& s, int def);
/* Non-blocking connect with timeout; returns a blocking socket or INVALID_SOCKET. */
SOCKET ConnectTcp(const ResolvedAddr& a, int timeoutMs, double& elapsedMs, int& wsaErr);
std::wstring WsaErrorText(int err);
std::wstring Utf8ToW(const std::string& s);
std::string WToUtf8(const std::wstring& s);
double NowMs();
bool IsIpLiteral(const std::wstring& host);
/* Split "host:port", "[v6]:port" or plain host. Port is 0 when absent. */
void SplitHostPort(const std::wstring& in, std::wstring& host, int& port);

// ---- tools (each writes a report through ctx) ------------------------------

void DiagPing(const DiagOptions& o, const DiagContext& ctx);
void DiagTrace(const DiagOptions& o, const DiagContext& ctx);
void DiagTcp(const DiagOptions& o, const DiagContext& ctx);
void DiagUdp(const DiagOptions& o, const DiagContext& ctx);
void DiagDns(const DiagOptions& o, const DiagContext& ctx);
void DiagRoute(const DiagOptions& o, const DiagContext& ctx);
void DiagIpConfig(const DiagOptions& o, const DiagContext& ctx);
void DiagConnections(const DiagOptions& o, const DiagContext& ctx);
void DiagFull(const DiagOptions& o, const DiagContext& ctx);

// tlsprobe.cpp
struct RdpTlsSummary
{
	bool tcpOk = false;
	bool negotiated = false;    // got an X.224 connection confirm
	std::wstring protocol;      // "TLS", "CredSSP (NLA)", ...
	bool tlsOk = false;
	std::wstring tlsVersion;
	std::wstring group;         // key exchange group, e.g. X25519MLKEM768
	bool pqc = false;           // group is an ML-KEM hybrid
	bool requireCompatible = false;
	bool certTrusted = false;
	std::wstring certMessage;
};

void DiagRdpTls(const DiagOptions& o, const DiagContext& ctx);
void DiagHttp(const DiagOptions& o, const DiagContext& ctx);
/* One RDP port probe (used by DiagRdpTls and DiagFull). */
bool ProbeRdpPort(const DiagOptions& o, const DiagContext& ctx, int port, bool verbose, RdpTlsSummary& sum);

// bwtest.cpp
//   Speed test    speedtest-style: latency/jitter, multi-stream HTTPS download + upload
//   Bandwidth     iperf-style client: TCP up, TCP down, UDP at a fixed rate (loss, jitter)
//   BW server     iperf-style server for the bandwidth test (run it on the far end)
void DiagSpeedTest(const DiagOptions& o, const DiagContext& ctx);
void DiagBandwidth(const DiagOptions& o, const DiagContext& ctx);
void DiagBandwidthServer(const DiagOptions& o, const DiagContext& ctx);

// wincert.cpp - certificate chain + host name check against the Windows trust store
bool VerifyCertWithWindows(const std::vector<std::vector<unsigned char>>& chainDer,
                           const std::wstring& serverName, std::wstring& message);
