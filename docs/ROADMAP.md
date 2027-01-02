# Roadmap

What S.A.K. Utility plans to do after 0.10.0, in order, and what it does not plan to do. The details are in the
issues: each release below links to its milestone, and each area to its tracking issue.

The project gives no dates. A release ships when its work is done and it passes the
[release bar](RELEASE_READINESS.md). The order can change when a serious bug or a security problem comes first. The
list reaches well past the next release on purpose, so you can see where the program is going.

## Releases, in order

| Release | What it brings |
|---|---|
| [0.10.1](https://github.com/RandyNorthrup/S.A.K.-Utility/milestone/2) | The follow-up to 0.10.0: known bugs, missing tests, the documents and supply chain checks of the security area, and Qt 6.12 |
| [0.10.2](https://github.com/RandyNorthrup/S.A.K.-Utility/milestone/3) | Mac (APFS) disks: folders with more than 1,000 items |
| [0.11.0](https://github.com/RandyNorthrup/S.A.K.-Utility/milestone/4) | Most of the lint and test backlog, a repeatable build, a list of parts with each release, a new backup format that records its encryption settings, `winget`, and large Mac folders read page by page |
| [0.12.0](https://github.com/RandyNorthrup/S.A.K.-Utility/milestone/5) | Tests that reach 80% of the code's lines, Group Policy settings, Windows Event Log entries and an accessibility report, and Mac disk indexes edited in place |
| [0.13.0](https://github.com/RandyNorthrup/S.A.K.-Utility/milestone/6) | No lint findings left, Partition Manager certified on more hardware and Windows versions, and Mac disk saves that write only what changed |
| [0.14.0](https://github.com/RandyNorthrup/S.A.K.-Utility/milestone/7) | The new Mac disk engine finished: snapshots, several volumes, and the old save path removed |

## Areas

| Area | Goal | Issue |
|---|---|---|
| Program | Behavior fixes, and features left out of 0.10.0 | [#27](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/27) |
| Mac disks (APFS) | A write engine without the folder, size and speed limits | [#22](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/22) |
| Security and open-source practice | The OpenSSF silver badge, and as much of gold as one maintainer can honestly meet | [#26](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/26) |
| Organizations | Deployment, policy settings, audit and support documents | [#28](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/28) |
| Tests | Close the known gaps and the tests that fail now and then | [#24](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/24) |
| Coverage | From 72% to 80% of lines | [#23](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/23) |
| Code checks | No clang-tidy findings, and no blind spots in CI | [#21](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/21), [#25](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/25) |

## What is not planned

- **A version for macOS or Linux.** S.A.K. runs on Windows 10 and 11, 64-bit. Reading and writing Mac and Linux disks
  stays a feature of the Windows program.
- **An installer.** S.A.K. stays a portable folder. There is no MSI planned.
- **Long-term versions.** Only the latest release gets fixes ([SECURITY.md](../SECURITY.md#supported-versions)).
- **A 1.0.** Version numbers stay 0.x.x. A low number does not mean the program is unfinished.
- **Background work you did not ask for**, such as scanning or polling in a hidden tab, or data about your use of the
  program sent anywhere.
- **Windows 10 after Qt drops it.** Windows 10 is supported for as long as the Qt framework supports it
  ([#155](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/155)).
- **Requiring TLS 1.3.** S.A.K. uses it where Windows offers it, and still accepts TLS 1.2
  ([#112](https://github.com/RandyNorthrup/S.A.K.-Utility/issues/112)).

## Changes to this plan

Open or comment on an [issue](https://github.com/RandyNorthrup/S.A.K.-Utility/issues) if something you need is
missing. [GOVERNANCE.md](../GOVERNANCE.md) says how it is decided.
