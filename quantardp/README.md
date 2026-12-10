# QuantaRDP: maintainer guide

QuantaRDP by [Dyber, Inc.](https://dyber.org) is a maintained Windows Remote Desktop client built from
[FreeRDP](https://github.com/FreeRDP/FreeRDP). It adds a Windows App-style home window with saved PCs, an
mstsc-style connection window, native Windows sign-in and certificate prompts, admin presets,
built-in network tools, an MSI installer and post-quantum TLS key exchange (FIPS 203 ML-KEM hybrid).
The product overview is in [`.github/README.md`](../.github/README.md). This page is for people who
build, ship and maintain it.

## What's in this fork

All QuantaRDP changes live in new directories, so upstream releases merge cleanly:

| Path | Purpose |
|---|---|
| `quantardp/` | Build manifest (`vcpkg.json`), CMake preset (`preload.cmake`), `build.ps1`, signing hook, OpenSSL PQC policies |
| `client/QuantaRDP/` | `QuantaRDP.exe` launcher: home window, Quick Connect, network tools (Win32), default `quantardp.ini`, MSI config (`CMakeCPack.cmake`, `installer/`) |
| `client/QuantaRDP/session/` | Native Windows UI for the session client: the Windows Security sign-in prompt, task dialogs for certificates and messages, and the full-screen connection bar |
| `.github/workflows/quantardp-*.yml` | Windows build/package CI and the weekly upstream sync |
| `.github/README.md`, `.github/SECURITY.md`, `NOTICE` | Repository front page, security policy, attribution |

A few upstream files carry small, guarded changes:

| Path | Change |
|---|---|
| `libfreerdp/crypto/tls.c` | Logs the negotiated TLS protocol, cipher and key-exchange group, and passes them to the connection bar (`QUANTARDP_TLS_GROUP`) |
| `libfreerdp/core/nego.c` | A server that refuses Microsoft Entra ID sign-in (RDSAAD) falls back to NLA/TLS, instead of following the failure code down to legacy RDP security |
| `client/common/cmdline.c` | Accepts `/sec:aad:on` (upstream matched only a bare `aad`) |
| `client/common/webview-aad-helper/CMakeLists.txt` | On Windows the Entra ID sign-in helper installs next to the client, where the client looks for it. The `webview` dependency is pinned to a commit instead of a branch, and a patch step (`webview-strip-debug-print.cmake`) removes a leftover debug print that wrote " foobar" whenever the sign-in window opened |
| `client/common/webview-aad-helper/main.cpp` | On Windows the sign-in window also checks the address when a navigation starts. WebView2 reports a blank address when the redirect to `ms-appx-web://` finishes, so the sign-in never completed. Closing the window answers the sign-in as cancelled, instead of leaving the client waiting for the timeout and crashing on shutdown |
| `client/common/aad_helper.c` | The sign-in window is titled with the product name ("Sign in to the remote computer - QuantaRDP") instead of "FreeRDP WebView - AAD access token". The helper starts from a GUI client: only valid, inheritable standard handles are passed on (a client without a console has none, and the helper failed to start). From a client without a console the helper starts without a console window (it is a console program, so Windows otherwise opened an empty one). The helper is looked for next to the client only, not in the current directory |
| `libfreerdp/crypto/x509_utils.c` | On Windows, certificates are also checked against the Windows root certificate store. OpenSSL's default CA location does not exist there, so the Microsoft sign-in servers' certificates fell back to the unknown/changed certificate prompt |
| `client/SDL/SDL3/sdl_freerdp.cpp` | Applies `/quantardp-setenv:NAME=VALUE` arguments first, because an elevated ("Run as administrator") session does not inherit the launcher's environment |
| `client/SDL/SDL3/sdl_context.cpp`, `sdl_window.cpp` | Under `QUANTARDP_CONNECTION_BAR`, shows the connection bar in full screen; leaving full screen keeps the title bar on screen |
| `client/SDL/SDL3/dialogs/sdl_dialogs.cpp` | Under `QUANTARDP_NATIVE_DIALOGS`, hands sign-in, certificate and message prompts to `client/QuantaRDP/session/` |
| `client/SDL/SDL3/dialogs/sdl_connection_dialog_wrapper.cpp` | Under `QUANTARDP_NATIVE_DIALOGS`, skips the SDL error box when the launcher (`QUANTARDP_LAUNCHER=1`) explains the failure itself |

The FreeRDP build system picks up `client/QuantaRDP` by itself. Its `ModuleOptions.cmake` declares
vendor `Dyber`, which matches `VENDOR` in `quantardp/preload.cmake`. The only upstream CMake change is the helper's install directory, listed above.

The installed layout in `C:\Program Files\QuantaRDP\bin` is:

- `QuantaRDP.exe`: the home window (saved PCs), Quick Connect (`/classic`) and network tools (`/tools`). It has a Start Menu shortcut and is listed under "Open with" for `.rdp` files. After a session it explains failures in mstsc wording, with a one-click retry in PQC Preferred when Required can't be met.
- `QuantaRDP-session.exe`: the FreeRDP SDL3 client, started by the launcher. It runs the RDP session.
- `freerdp-webview-aad-helper.exe`: the Microsoft Entra ID sign-in window (WebView2). It is used when a PC has "Use a web account to sign in" turned on or the user name starts with `AzureAD\`. The tenant's multifactor authentication, such as an Authenticator approval, then applies even when the user signs in with a password.
- `openssl\pqc-{preferred,required,off}.cnf`: the TLS key-exchange policies.
- `quantardp.ini`: the default managed settings.

## Building locally

Install the prerequisites once:

```powershell
winget install -e --source winget --id Microsoft.VisualStudio.2022.BuildTools --override "--wait --passive --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended"
winget install -e --id Kitware.CMake
winget install -e --id Ninja-build.Ninja
winget install -e --id NASM.NASM
winget install -e --id Microsoft.DotNet.SDK.8
git clone https://github.com/microsoft/vcpkg $env:USERPROFILE\vcpkg; & $env:USERPROFILE\vcpkg\bootstrap-vcpkg.bat -disableMetrics
dotnet tool install --global wix --version 6.0.2
wix extension add --global WixToolset.UI.wixext/6.0.2
```

Then build:

```powershell
.\quantardp\build.ps1            # binaries staged in build\quantardp\stage\bin
.\quantardp\build.ps1 -Package   # also build\quantardp\QuantaRDP-<version>-x64.msi
```

The first build compiles OpenSSL, SDL3 and their dependencies through vcpkg, so it takes a while.
Later builds reuse vcpkg's binary cache.

## Deploying and presets

To install silently, run `msiexec /i QuantaRDP-<version>-x64.msi /qn`. New versions upgrade old ones in
place because the UpgradeCode never changes.

Admin settings come from `quantardp.ini`. The launcher uses the first copy it finds:

1. `%ProgramData%\Dyber\QuantaRDP\quantardp.ini`. Push this with GPO or Intune; you don't need to repackage.
2. `C:\Program Files\QuantaRDP\bin\quantardp.ini`, the copy shipped in the MSI.

| Section | What it controls |
|---|---|
| `[Defaults]` | Host and user, RD Gateway, `PQCMode`, and defaults for display, redirection and audio |
| `[Lock]` | Settings users can't change, and `ForcedArgs` that are always appended |
| `[Servers]` | Named hosts shown in the Computer box |
| `[Tools]` | Speed test endpoints and the bandwidth test port |

The comments in `client/QuantaRDP/quantardp.ini` explain each setting.

Per-user data is kept in these places:

- Saved PCs: one `.rdp` file each in `%APPDATA%\Dyber\QuantaRDP\Connections`. QuantaRDP keeps the display
  name and the last session's log path in `quantardp ...` keys that mstsc ignores.
- Last-used Quick Connect settings: `%APPDATA%\Dyber\QuantaRDP\Default.rdp`.
- Recent hosts, theme and the PQC Mode for new PCs: `HKCU\Software\Dyber\QuantaRDP` (`MRU`, `Theme`, `DefaultPqc`).
- Session logs: `%LOCALAPPDATA%\Dyber\QuantaRDP\logs`.

Passwords are never written to `.rdp` files. When the user ticks **Remember me** in the sign-in prompt, the
password goes to Windows Credential Manager as a generic credential named `QuantaRDP/TERMSRV/<host>`.
Saved credentials that fail are removed, and `[Lock] SavedCredentials=1` turns the option off.

## Post-quantum TLS

- OpenSSL **3.5 or later** is required, and `quantardp/vcpkg.json` enforces `openssl >= 3.5.0`.
  OpenSSL 3.5 provides ML-KEM (FIPS 203), ML-DSA (FIPS 204) and SLH-DSA (FIPS 205).
- RDP's TLS runs on OpenSSL, both for direct connections and through RD Gateway. It can therefore
  negotiate the **X25519MLKEM768** hybrid group in TLS 1.3. NLA (CredSSP) runs inside that TLS
  tunnel, so it is protected too.
- **PQC Mode** (`PQCMode` in `quantardp.ini`) selects an OpenSSL policy through `OPENSSL_CONF`:
  - **Preferred** (the default) tries the ML-KEM hybrids first and falls back to classical ECDHE.
  - **Required** allows only TLS 1.3 with ML-KEM hybrids (`/tls:enforce:1.3`). Hosts without PQC support fail to connect.
  - **Off** uses classical key exchange only.
- Every session log contains a line like
  `TLS negotiated: protocol=TLSv1.3 cipher=TLS_AES_256_GCM_SHA384 group=X25519MLKEM768`.
  Use it to confirm what each host actually negotiated. The **RDP / TLS / PQC** network tool
  shows the same thing before you connect.

Keep these limits in mind:

- PQC key exchange happens only when the **server side** supports TLS 1.3 with ML-KEM hybrid groups.
  The server side is the TLS stack of the RDP host or the RD Gateway. If it lacks that support,
  *Preferred* falls back to classical key exchange and *Required* refuses to connect. Test each type
  of host with Required before you enforce it.
- ML-DSA and SLH-DSA are signature algorithms. They matter only if hosts present certificates signed
  with them, which OpenSSL 3.5 can verify. Typical Windows RDP host certificates today are RSA or ECDSA.
- This build uses OpenSSL's default algorithm implementations. It is **not** a FIPS 140-3 validated
  configuration. That would need OpenSSL's separately validated FIPS provider with FIPS mode enabled.

## Network tools

You can open the network tools in four ways:

- The **Network tools** page in the home window's navigation, or **Check PQC support** on a PC's card
  menu (which runs the check on that page).
- **Network Tools...** on the Advanced tab of the connection window.
- The *QuantaRDP Network Tools* Start Menu shortcut.
- `QuantaRDP.exe /tools [host]` from a command line.

The last three open the same page in a window of its own, which stays open while a session is
connected. You can copy the output or save it as a text report for a support ticket.

While a session connects, the launcher shows a *Connecting to* window with the current step and the
key exchange negotiated (post-quantum or classical); **Cancel** stops the connection attempt.

| Tool | PowerShell / CLI equivalent | What it shows |
|---|---|---|
| Ping | `Test-Connection`, `ping` (`-t` = Count 0) | ICMP echo over IPv4 and IPv6: round-trip time, TTL and loss |
| Traceroute | `Test-NetConnection -TraceRoute`, `tracert` | Each hop with its times and, optionally, its name |
| TCP port | `Test-NetConnection -Port` | Whether each address and port is open, refused or filtered; connect time; source address |
| UDP port | (UDP probe) | Closed (ICMP unreachable), open (got a reply) or open\|filtered |
| DNS lookup | `Resolve-DnsName`, `nslookup` | A/AAAA/CNAME/MX/NS/PTR/SOA/SRV/TXT records, from the system resolver or a DNS server you name |
| Route | `Find-NetRoute`, `route print` | Interface, source address, next hop, metric and MTU |
| RDP / TLS / PQC | (none) | Security layer (TLS or NLA), TLS version, cipher, **key-exchange group (ML-KEM or not)**, whether *Required* would work, certificate details, Windows trust result |
| HTTP(S) | `Invoke-WebRequest` | Status line and headers, plus TLS and PQC details for https. For RD Gateway, use `https://<gw>/remoteDesktopGateway/` and expect a 401 |
| IP config | `ipconfig /all`, `Get-NetIPConfiguration` | Adapters, addresses, gateways and DNS servers |
| Connections | `netstat -ano`, `Get-NetTCPConnection` | TCP and UDP endpoints with their PID and process, filtered by the Ports box |
| Full check | (none) | DNS, route, ping, TCP, UDP 3389 and RDP/TLS, followed by a pass/fail summary |
| Speed test | speedtest.net, `speedtest` CLI | Idle latency and jitter, multi-stream HTTPS download and upload, latency under load (bufferbloat), RDP guidance |
| Bandwidth | `iperf3 -c` | Host-to-host TCP upload, TCP download (with RTT and retransmits), and UDP at a set rate with loss, jitter and reordering |
| BW server | `iperf3 -s` | Server for the bandwidth test on TCP and UDP port 5201. Also available as `QuantaRDP.exe /bwserver` |

The Ports box accepts a single port (`3389`), a list (`3389,443`) or a range (`3380-3390`). You can
also enter a host as `host:port`.

**Speed test** sends its requests to the URLs in the `[Tools]` section of `quantardp.ini`. By default
these are Cloudflare's speed test endpoints; `{bytes}` in the download URL is replaced with the transfer
size. Requests go through WinHTTP, so the system or PAC proxy applies. To measure the path to your own
datacenter, point the URLs at an internal endpoint.

**Bandwidth** tests one specific path, for example from a client to an RDP host:

1. On the far end, run **BW server** or `QuantaRDP.exe /bwserver`.
2. On this end, put that host in the Host box and run **Bandwidth**.

*Duration* applies to each of the three tests. *UDP rate* is the UDP load to offer; raise it until loss
appears to find the clean capacity of the path. The protocol is QuantaRDP's own, documented at the top
of `client/QuantaRDP/launcher/bwtest.cpp`. It does not work with iperf3.

## Code signing

`quantardp/cpack-sign.cmake` signs the staged `.exe` files and the final `.msi` when one of these is set:

- `DYBER_SIGN_THUMBPRINT`: a certificate in the Windows certificate store. This includes hardware tokens and EV certificates.
- `DYBER_SIGN_PFX` together with `DYBER_SIGN_PFX_PASSWORD`.

For CI, add two repository secrets: `DYBER_SIGN_PFX_BASE64` (the .pfx file in base64) and
`DYBER_SIGN_PFX_PASSWORD`.

## Releases

Push a tag named `v` plus the MSI version, which is the FreeRDP version QuantaRDP is built on:

```powershell
git tag -a v3.34.2 -m "QuantaRDP 3.34.2"
git push origin v3.34.2
```

For a second QuantaRDP release on the same FreeRDP version, add a suffix: `v3.34.2-1`. The workflow
rejects a tag that does not start with the MSI version. For a tag, the *quantardp-windows* workflow:

1. Builds the MSI and the package `quantardp.<version>.nupkg` (`quantardp/pack.ps1`): a Chocolatey-format
   NuGet package that embeds the MSI and installs it silently. Its metadata is in `quantardp/package/`.
2. Writes `SHA256SUMS.txt` for the MSI and the package.
3. Pushes the package to GitHub Packages (`https://nuget.pkg.github.com/dyber-pqc/index.json`). The nuspec's
   `repository` element links it to this repository, so it appears under Packages.
4. Creates the GitHub release with the MSI, the package, the checksums and generated release notes.

Every other build uploads the same files as a workflow artifact. To build the package locally:
`.\quantardp\pack.ps1 -Msi build\quantardp\QuantaRDP-3.34.2-x64.msi -Version 3.34.2`.

## Staying current with upstream

- Branch `main` holds FreeRDP's latest 3.x release plus the QuantaRDP changes. The `upstream` remote points at FreeRDP.
- The `quantardp-upstream-sync` workflow runs every Monday. When FreeRDP ships a new 3.x tag, it
  merges the tag on a branch named `sync/upstream-<tag>` and opens a PR. If the merge conflicts, it
  opens an issue instead.
  - Pull requests opened with the default `GITHUB_TOKEN` don't trigger other workflows. Either run
    *quantardp-windows* on the sync branch from the Actions tab, or give the sync job a PAT.
- To merge a release by hand:

  ```powershell
  git fetch upstream --tags
  git checkout -b sync/upstream-3.x.y main
  git merge 3.x.y
  ```

- To update vcpkg dependencies such as OpenSSL, set `builtin-baseline` in `quantardp/vcpkg.json` to a
  newer microsoft/vcpkg commit and rebuild.
- Upstream's own workflows (the files in `.github/workflows/` without the `quantardp-` prefix) are in
  the fork too. Turn off the scheduled ones you don't want with `gh workflow disable <name>`. Don't
  delete them: that would cause merge conflicts later.

## Security

Report vulnerabilities privately to **security@dyber.org**. The full policy is in
[`.github/SECURITY.md`](../.github/SECURITY.md).

## License

FreeRDP is licensed under Apache-2.0, and so are the Dyber, Inc. additions. Keep `LICENSE`, `NOTICE`
and the upstream notices in everything you ship. Copyright (C) 2026 Dyber, Inc.
