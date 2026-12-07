# Security Policy

## Reporting a Vulnerability

If you find a security vulnerability in QuantaRDP, please report it responsibly.

**DO NOT** open a public GitHub issue for security vulnerabilities.

Instead, report it privately in either of these ways:

- On GitHub: use [Report a vulnerability](https://github.com/dyber-pqc/QuantaRDP/security/advisories/new)
  under the repository's Security tab. Only the maintainers see the report, and the fix and the
  advisory can be prepared with you in a private fork.
- By email: **security@dyber.org**

Please include:
- A description of the vulnerability
- Steps to reproduce it
- The affected versions (shown under the title in the connection window, or in the file properties of `QuantaRDP.exe`)
- The potential impact

We will acknowledge your report within 48 hours and send a detailed response within 7 days.

## Supported Versions

| Version | Supported |
|---------|-----------|
| Latest release | Yes |
| Older releases | No. Please upgrade; the MSI upgrades in place |

Published advisories are listed under the repository's
[Security tab](https://github.com/dyber-pqc/QuantaRDP/security/advisories).

## Scope

In scope:

- The QuantaRDP launcher and network tools (`client/QuantaRDP/`)
- The build, packaging and signing configuration (`quantardp/`, `.github/workflows/quantardp-*.yml`)
- QuantaRDP's TLS and post-quantum configuration, for example a PQC Mode that does not do what it says
  (`Required` accepting a classical key exchange)
- The MSI installer: file and registry permissions, upgrade behavior

Vulnerabilities in FreeRDP code that QuantaRDP has not modified affect upstream as well. You can report
them to us and we will coordinate with the [FreeRDP project](https://github.com/FreeRDP/FreeRDP/security),
or you can report them upstream directly. Vulnerabilities in OpenSSL should go to the
[OpenSSL project](https://openssl-library.org/policies/general/security-policy/).

## Security Considerations

- Post-quantum protection (X25519MLKEM768 and the other ML-KEM hybrid groups, FIPS 203) covers the TLS
  key exchange of RDP connections, both direct and through RD Gateway. NLA/CredSSP runs inside that
  channel. It takes effect only when the server's TLS stack supports TLS 1.3 with ML-KEM groups.
- With PQC Mode `Preferred`, a client can fall back to classical key exchange. An attacker who can make
  a server appear not to support ML-KEM can force that fallback, as with any TLS group negotiation.
  Where every host supports ML-KEM, use `Required` and lock it in `quantardp.ini`.
- Server authentication uses the host's certificate, which is RSA or ECDSA on most hosts today. Use
  trusted certificates and keep certificate verification enabled.
- The cryptography comes from OpenSSL 3.5. QuantaRDP is not a FIPS 140-3 validated module configuration.
- The bandwidth test server (`/bwserver`) accepts unauthenticated test traffic on TCP and UDP port 5201
  while it is running. Run it only when testing, and only on networks where that is acceptable.
