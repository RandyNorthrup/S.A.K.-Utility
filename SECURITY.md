# Security policy

## Report a vulnerability

Please report it privately, not in a public issue:

**[Report a vulnerability](https://github.com/RandyNorthrup/S.A.K.-Utility/security/advisories/new)** (GitHub's private
advisory form; you need a free GitHub account)

Only you and the people who handle the project's security reports can read it. The form is the project's security
contact. If it does not work for you, open an [issue](https://github.com/RandyNorthrup/S.A.K.-Utility/issues) that says only that you want to
report a security problem, with no details, and you will get a private way to send them.

Please include:

- the S.A.K. Utility version (About tab) and the Windows version
- what an attacker can do, and what they need first (an account on the PC, a file you open, a website)
- the steps, or a small file or script that shows it
- whether you want to be credited, and under which name

Do not attach real customer data, passwords or keys.

## What happens next

1. You get a first answer within 14 days. It says whether the report was understood and what is being checked.
2. The maintainer reproduces the problem and rates it with you: what it allows, who can use it, which versions have it.
3. The fix is made in a private fork of the advisory where that is possible. It comes with a test that fails without
   the fix.
4. The fix ships in a new release. Medium and higher severity problems are fixed within 60 days of the report, or you
   are told why it takes longer.
5. The advisory is published with the release: the affected versions, how to tell whether you are affected, what to do,
   and a CVE ID when GitHub assigns one. The [changelog](CHANGELOG.md) names the fix.

Please keep the problem private until the fix is out. If it is already being used against people, say so in the
report: then a warning comes first and the fix follows.

**Credit.** The advisory and the release notes name you, unless you ask to stay anonymous.

**Published advisories** are on the
[Security advisories page](https://github.com/RandyNorthrup/S.A.K.-Utility/security/advisories).

## Supported versions

| Version | Security and bug fixes |
|---|---|
| The [latest release](https://github.com/RandyNorthrup/S.A.K.-Utility/releases/latest) | Yes |
| Every older release | No |

There is no long-term version. A release stops getting fixes, security fixes included, on the day the next release is
published. To update, take the new release; fixes are not copied back to older versions.

S.A.K. Utility supports 64-bit Windows 11, and Windows 10 version 1809 or later for as long as the Qt framework it is
built with supports Windows 10.

Help with using the program is in the README under [Get help](README.md#get-help).

## Check your download

Official releases are only on [GitHub Releases](https://github.com/RandyNorthrup/S.A.K.-Utility/releases). Two checks
show that a file is complete and who made it. Run them in PowerShell in the folder with the download:

```powershell
# 1. The hash must equal the one SHA256SUMS.txt (on the same release page) gives for this file.
(Get-FileHash .\SAK-Utility-Windows-x64.zip -Algorithm SHA256).Hash

# 2. After extracting: Status must be Valid, and the name must start with CN=Randy Northrup.
$signature = Get-AuthenticodeSignature .\SAK-Utility-Windows-x64\sak_utility.exe
$signature.Status
$signature.SignerCertificate.Subject
```

Adjust the second path to where you extracted the ZIP. The signing certificate is issued by Microsoft
(`Microsoft ID Verified CS`), and Windows already trusts its root, so there is no key to download. Microsoft issues a
new certificate for the same publisher every few days, so compare the publisher name, not the certificate's thumbprint.

If a check fails, do not run the file. Download it again from the release page, and report it if it still fails.

## What S.A.K. Utility protects, and what it does not

- [Assurance case](docs/ASSURANCE_CASE.md): what you can expect, why, and the known limits
- [Threat model](docs/SECURITY_THREAT_MODEL.md): assets, trust boundaries and required controls
- [Cryptography](docs/CRYPTOGRAPHY.md): every algorithm in use and where

## How the project handles findings in its code and its parts

| Finding | Rule |
|---|---|
| A known vulnerability in a part S.A.K. ships or builds with, medium severity or higher | Updated, or shown not to affect S.A.K. with the reason written down, before the next release and within 60 days of it becoming public |
| The same, low severity | Fixed with the next regular update of that part |
| A part whose license is missing from [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md), or that may not be shipped with this project | Not released. `scripts/check_third_party_licenses.ps1` checks the list on every push and for every release |
| A security finding from code scanning (GitHub code scanning, cppcheck, clang-tidy) | Fixed, or closed with a written reason, before the next release. A finding is not silenced because it is inconvenient |
| A secret in the code or its history | The push is blocked. A secret that got out is replaced at its source first, then removed |

No release ships with a known crash, data loss or unfixed security problem that the
[release bar](docs/RELEASE_READINESS.md) lists.

## Secrets the project uses

- No password, key or token belongs in the repository. Hooks scan every commit and every push, CI scans
  every pull request and every push to `dev` and `main`, and GitHub's push protection is on.
- Release signing uses no stored key. The release workflow signs in to the signing service with a short-lived token
  that only the `release` environment gets, and that environment accepts only version tags.
- Workflows start with read-only access. A job that needs more says so in the workflow file.
- Whatever a workflow needs is stored as a GitHub Actions secret, never in a file. It is replaced when it expires, when
  someone who could use it leaves, and at once when it may have leaked.
