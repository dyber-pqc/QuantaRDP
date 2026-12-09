<p align="center">
  <img src="../client/QuantaRDP/res/dyber-logo-256.png" alt="Dyber" width="128" />
  <h1 align="center">QuantaRDP</h1>
  <p align="center">
    Post-Quantum Remote Desktop Client for Windows
    <br />
    <em>by <a href="https://dyber.org">Dyber, Inc.</a></em>
  </p>
</p>

<p align="center">
  <a href="https://github.com/dyber-pqc/QuantaRDP/actions/workflows/quantardp-windows.yml"><img src="https://github.com/dyber-pqc/QuantaRDP/actions/workflows/quantardp-windows.yml/badge.svg" alt="Build Status"></a>
  <a href="../LICENSE"><img src="https://img.shields.io/badge/license-Apache--2.0-blue.svg" alt="License: Apache-2.0"></a>
  <a href="https://openssl-library.org/"><img src="https://img.shields.io/badge/PQC-X25519MLKEM768-green.svg" alt="PQC: X25519MLKEM768"></a>
  <a href="https://csrc.nist.gov/projects/post-quantum-cryptography"><img src="https://img.shields.io/badge/NIST-FIPS%20203%20%7C%20204%20%7C%20205-orange.svg" alt="NIST FIPS 203 | 204 | 205"></a>
  <a href="https://github.com/FreeRDP/FreeRDP"><img src="https://img.shields.io/badge/based%20on-FreeRDP%203-lightgrey.svg" alt="Based on FreeRDP 3"></a>
</p>

---

**QuantaRDP** is a Remote Desktop (RDP) client for Windows based on [FreeRDP](https://github.com/FreeRDP/FreeRDP).
It works like the built-in Remote Desktop Connection (mstsc) and adds **post-quantum TLS key exchange**,
admin-managed presets, built-in network diagnostics and an MSI installer. It tracks upstream FreeRDP releases.

<p align="center">
  <img src="screenshots/home-dark.png" alt="QuantaRDP home window: saved PCs as cards with post-quantum, classical and PQC-required badges" width="820" />
</p>

Saved PCs appear as cards, like the Windows App. Each card shows the key exchange its last session
actually negotiated: **Post-quantum** (X25519MLKEM768) or **Classical**, read from the session log.

| Quick Connect (mstsc style) | Advanced tab with PQC Mode |
| :---: | :---: |
| <img src="screenshots/quick-connect.png" alt="Remote Desktop Connection window" width="380" /> | <img src="screenshots/quick-connect-advanced.png" alt="Advanced tab with server authentication, RD Gateway and PQC Mode" width="300" /> |
| **Add PC** | **When a PC can't do post-quantum** |
| <img src="screenshots/add-pc.png" alt="Add PC dialog" width="300" /> | <img src="screenshots/pqc-required.png" alt="Post-quantum key exchange isn't available dialog, with Connect with PQC Preferred and Check this computer" width="420" /> |

More: [light theme](screenshots/home-light.png), [Settings](screenshots/settings.png).

## Why Post-Quantum?

Adversaries can record encrypted RDP sessions today and decrypt them once large-scale quantum computers
exist ("harvest now, decrypt later"). An RDP session carries credentials (NLA/CredSSP), keystrokes,
clipboard data and screen contents, so it is a valuable target. QuantaRDP protects the session's TLS
channel with **NIST-standardized post-quantum cryptography**:

- **ML-KEM** (FIPS 203): the hybrid **X25519MLKEM768** key exchange in TLS 1.3, plus SecP256r1MLKEM768 and SecP384r1MLKEM1024.
- **Hybrid design**: classical X25519 combined with ML-KEM-768. The session stays secure as long as either algorithm holds.
- **NLA inside the tunnel**: CredSSP runs inside that TLS channel, so credentials get the same protection.
- **ML-DSA** (FIPS 204) and **SLH-DSA** (FIPS 205): certificates signed with these algorithms are verified through OpenSSL 3.5.
- **Auditable**: every session log records the negotiated protocol, cipher and key-exchange group.

## Architecture

![QuantaRDP architecture: the launcher starts the session client, which connects to the RDP host or RD Gateway over TLS 1.3 with X25519MLKEM768](diagrams/architecture.png)

<details>
<summary>📟 Plain-text version</summary>

```text
┏━━━━━━━━━━━━━━━━━━━━━━━━━━┓                                  ┏━━━━━━━━━━━━━━━━━━━━━━━━━━┓
┃  QuantaRDP.exe           ┃░                                 ┃  RDP host / RD Gateway   ┃░
┃  launcher, presets,      ┃░                                 ┃                          ┃░
┃  network tools           ┃░                                 ┃                          ┃░
┃        │ starts          ┃░  TLS 1.3, X25519MLKEM768        ┃                          ┃░
┃  ╭─────▼──────────────╮  ┃  ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━  ┃  ╭────────────────────╮  ┃░
┃  │ QuantaRDP-session  │━━╋━━  NLA / CredSSP                 ┃━━│  TLS stack with    │░ ┃░
┃  │ FreeRDP SDL3 client│  ┃    RDP: graphics, input,         ┃  │  ML-KEM hybrid     │░ ┃░
┃  │ OpenSSL 3.5        │░ ┃░   clipboard, drives, audio      ┃  │  groups            │░ ┃░
┃  ╰────────────────────╯░ ┃░ ━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━  ┃  ╰────────────────────╯░ ┃░
┗━━━━━━━━━━━━━━━━━━━━━━━━━━┛░                                 ┗━━━━━━━━━━━━━━━━━━━━━━━━━━┛░
 ░░░░░░░░░░░░░░░░░░░░░░░░░░░░                                  ░░░░░░░░░░░░░░░░░░░░░░░░░░░░
```

</details>

<details>
<summary>🧜 Mermaid source</summary>

```mermaid
%%{init: {"theme":"base","themeVariables":{"fontFamily":"Segoe UI, Roboto, Helvetica Neue, Helvetica, Arial, sans-serif","primaryColor":"#ffedd5","primaryTextColor":"#431407","primaryBorderColor":"#ea580c","lineColor":"#f97316","textColor":"#7c2d12","edgeLabelBackground":"#fff7ed","clusterBkg":"#fff1e6","clusterBorder":"#fb923c","titleColor":"#7c2d12"},"flowchart":{"curve":"basis","padding":16,"nodeSpacing":45,"rankSpacing":70}}}%%
flowchart LR
  subgraph n0["🚀 <b>QuantaRDP.exe</b>"]
    direction TB
    n0_info["launcher, presets, network tools"]
    n2("💻 <b>QuantaRDP-session</b><br/>FreeRDP SDL3 client<br/>OpenSSL 3.5")
  end
  subgraph n1["🖥️ <b>RDP host / RD Gateway</b>"]
    n3("🔐 <b>TLS stack with ML-KEM hybrid groups</b>")
  end
  n0_info -->|"starts"| n2
  n2 ===|"TLS 1.3, X25519MLKEM768<br/>NLA / CredSSP<br/>RDP: graphics, input, clipboard, drives, audio"| n3
  classDef leaf fill:#ffedd5,stroke:#ea580c,color:#431407,stroke-width:2px
  classDef info fill:transparent,stroke:#fdba74,color:#9a3412,stroke-dasharray:4 3
  classDef note fill:#fff7ed,stroke:#ec4899,color:#7c2d12,stroke-dasharray:2 2
  class n2,n3 leaf
  class n0_info info
  style n0 fill:#fff1e6,stroke:#fb923c,color:#7c2d12,stroke-width:2px
  style n1 fill:#fff1e6,stroke:#fb923c,color:#7c2d12,stroke-width:2px
  linkStyle 0 stroke:#f97316,stroke-width:2px,color:#7c2d12
  linkStyle 1 stroke:#ec4899,stroke-width:4px,color:#7c2d12
```

</details>

## Features

- **Home window like the Windows App**: saved PCs as cards that show whether the last session used
  post-quantum key exchange, with search, Add PC, light and dark themes, and keyboard navigation.
- **Quick Connect like mstsc**: the classic Remote Desktop Connection dialog with General, Display, Local
  Resources, Experience and Advanced tabs. It reads and writes standard `.rdp` files and is registered under
  "Open with" for them. It also edits every setting of a saved PC.
- **Native Windows dialogs**: the Windows Security sign-in prompt with "Remember me" (Windows Credential
  Manager), certificate warnings like mstsc, and clear messages when a connection fails, including a PC that
  can't do post-quantum key exchange while PQC Mode is Required.
- **PQC Mode**: `Preferred` (default) tries ML-KEM hybrids first and falls back to classical; `Required` allows
  only TLS 1.3 with ML-KEM and fails otherwise; `Off` is classical only. Admins can lock the setting.
- **Managed deployment**: an MSI with in-place upgrades, plus `quantardp.ini` from `%ProgramData%` for presets
  (default host and gateway, a server list, locked settings, forced arguments). Deploy it with GPO or Intune.
- **Redirection**: clipboard, drives, printers, smart cards, audio playback and microphone.
- **Display**: full screen or windowed, multi-monitor, dynamic resolution and high-DPI scaling.
- **RD Gateway**: always, or auto-detect.
- **Network tools**: native versions of the PowerShell troubleshooting commands, plus RDP-specific checks:

  | Tool | Equivalent |
  |---|---|
  | Ping, Traceroute, Route | `Test-Connection`, `tracert`, `Find-NetRoute` |
  | TCP / UDP port tests | `Test-NetConnection -Port`, UDP probe |
  | DNS lookup (any record type, custom server) | `Resolve-DnsName`, `nslookup` |
  | HTTP(S) request | `Invoke-WebRequest` |
  | IP config, connections with process names | `ipconfig /all`, `netstat -ano` |
  | **RDP / TLS / PQC check**: NLA, TLS version, ML-KEM group, certificate, Windows trust | none |
  | **Speed test**: latency, jitter, download, upload, latency under load | speedtest |
  | **Bandwidth test and server**: TCP up/down, UDP loss, jitter, reordering | `iperf3` |
  | **Full check**: DNS, route, ping, ports, RDP/TLS, with a summary | none |

- **Code signing hooks** for the executables and the MSI (certificate store, EV token or PFX).
- **Maintained**: a weekly workflow merges new FreeRDP 3.x releases. CI builds and packages every change.

## Quick Start

1. Download `QuantaRDP-<version>-x64.msi` from [Releases](https://github.com/dyber-pqc/QuantaRDP/releases) and install it.
   For a silent install, run `msiexec /i QuantaRDP-<version>-x64.msi /qn`. Each release lists SHA-256
   checksums in `SHA256SUMS.txt`.

   Or install the `quantardp` package from [GitHub Packages](https://github.com/dyber-pqc/QuantaRDP/pkgs/nuget/quantardp)
   with Chocolatey. GitHub asks for a token with the `read:packages` scope, even for public packages:

   ```powershell
   choco install quantardp --source https://nuget.pkg.github.com/dyber-pqc/index.json --user <github-user> --password <token>
   ```
2. Start **QuantaRDP** from the Start Menu. Click **Add PC** to save a computer, or **Quick connect** to
   connect once. Click a PC's card to connect.
3. After a session, the card shows the key exchange it negotiated, for example **Post-quantum
   (X25519MLKEM768)**. To check a PC before connecting, choose **Check PQC support** from the card's menu
   (or **Network tools > RDP / TLS / PQC**). Each session log in `%LOCALAPPDATA%\Dyber\QuantaRDP\logs`
   has a `TLS negotiated:` line.

Command line:

```powershell
QuantaRDP.exe                      # home window: saved PCs, Quick connect, settings
QuantaRDP.exe /classic             # the Remote Desktop Connection dialog only
QuantaRDP.exe server.rdp           # connect with a saved .rdp file
QuantaRDP.exe /edit server.rdp     # edit a .rdp file
QuantaRDP.exe /tools [host]        # network tools (add /check to run the RDP / TLS / PQC check)
QuantaRDP.exe /bwserver            # bandwidth test server (TCP + UDP port 5201)
```

## Configuration

Put `quantardp.ini` in `%ProgramData%\Dyber\QuantaRDP\` to manage all users on a machine. Otherwise the copy
installed next to `QuantaRDP.exe` is used.

```ini
[Defaults]
Gateway=rdgw.example.com
GatewayMode=detect
PQCMode=preferred        ; preferred | required | off

[Lock]
PQCMode=1                ; users cannot change it
SavedCredentials=1       ; no "Remember me" in the sign-in prompt

[Servers]
Jump Host=jump.example.com
```

See [`client/QuantaRDP/quantardp.ini`](../client/QuantaRDP/quantardp.ini) for every setting, and the
[maintainer guide](../quantardp/README.md) for building, signing, deployment and upstream syncing.

## Building

Requirements: Windows 10 or later (x64), Visual Studio 2022 Build Tools (C++), CMake, Ninja, NASM, vcpkg,
and the .NET 8 SDK with WiX 6 for the MSI.

```powershell
.\quantardp\build.ps1 -Package
```

The [maintainer guide](../quantardp/README.md#building-locally) lists the one-time setup commands.

## Security Considerations

- Post-quantum protection applies to the **TLS key exchange**, and only when the **server side** supports
  TLS 1.3 with ML-KEM hybrid groups. The server side is the RDP host's or RD Gateway's TLS stack.
  Without that support, `Preferred` falls back to classical ECDHE and `Required` refuses to connect.
  Use the RDP / TLS / PQC tool to see what each host supports.
- Most Windows RDP host certificates today are RSA or ECDSA, so authentication stays classical until hosts
  use ML-DSA or SLH-DSA certificates.
- QuantaRDP uses the OpenSSL 3.5 implementations of ML-KEM, ML-DSA and SLH-DSA. This build is **not** a
  FIPS 140-3 validated module configuration.
- Passwords are never written to `.rdp` files. If you tick **Remember me** in the sign-in prompt, the password
  is stored in Windows Credential Manager (`QuantaRDP/TERMSRV/<host>`), protected by Windows for your account.
  Saved credentials that fail are removed. Administrators can turn the option off with `[Lock] SavedCredentials=1`.

Report vulnerabilities privately to **security@dyber.org**. Do not open a public issue for them.
See [SECURITY.md](SECURITY.md).

## License

QuantaRDP is licensed under the [Apache License 2.0](../LICENSE).
It is based on [FreeRDP](https://github.com/FreeRDP/FreeRDP), which is also Apache-2.0. See [NOTICE](../NOTICE).

Copyright (C) 2026 Dyber, Inc.
