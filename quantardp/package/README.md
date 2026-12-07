# QuantaRDP

Post-quantum Remote Desktop client for Windows by [Dyber, Inc.](https://dyber.org), based on FreeRDP.

This package installs the QuantaRDP MSI (64-bit Windows 10 and 11). It is a Chocolatey-format package:

```powershell
choco install quantardp --source https://nuget.pkg.github.com/dyber-pqc/index.json --user <github-user> --password <token>
```

GitHub Packages asks for a GitHub token with the `read:packages` scope, even for public packages.
Without one, download the MSI from https://github.com/dyber-pqc/QuantaRDP/releases.

Source, documentation and security policy: https://github.com/dyber-pqc/QuantaRDP.
Report security issues to security@dyber.org.
