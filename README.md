<div align="center">

<img src="https://sakutility.com/assets/icons/icon-192.png" alt="S.A.K. Utility icon" width="96" height="96">

# S.A.K. Utility

**A free, portable Windows toolkit for PC technicians, IT pros, and sysadmins.**

Backup, partitions, diagnostics, USB imaging, app deployment, network and email tools, and AI repair workflows, in one folder with no installer.

[![Latest release](https://img.shields.io/github/v/release/RandyNorthrup/S.A.K.-Utility?label=release&color=2563eb)](https://github.com/RandyNorthrup/S.A.K.-Utility/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/RandyNorthrup/S.A.K.-Utility/total?label=downloads&color=16a34a)](https://github.com/RandyNorthrup/S.A.K.-Utility/releases)
[![GitHub stars](https://img.shields.io/github/stars/RandyNorthrup/S.A.K.-Utility?style=flat&label=stars&color=eab308)](https://github.com/RandyNorthrup/S.A.K.-Utility/stargazers)
[![CI](https://github.com/RandyNorthrup/S.A.K.-Utility/actions/workflows/ci.yml/badge.svg?branch=dev)](https://github.com/RandyNorthrup/S.A.K.-Utility/actions/workflows/ci.yml)
[![OpenSSF Best Practices](https://www.bestpractices.dev/projects/17768/badge)](https://www.bestpractices.dev/projects/17768)
[![License: AGPL-3.0](https://img.shields.io/badge/license-AGPL--3.0-2563eb)](LICENSE)
[![Windows 11 and 10](https://img.shields.io/badge/Windows-11%20%7C%2010-0078d4)](#requirements)
[![Discord](https://img.shields.io/badge/Discord-join-5865f2)](https://discord.gg/pMh2n9kSK3)

**[Download](https://github.com/RandyNorthrup/S.A.K.-Utility/releases/latest/download/SAK-Utility-Windows-x64.zip)** &nbsp;|&nbsp; **[Wiki](https://sakutility.com/wiki)** &nbsp;|&nbsp; **[Website](https://sakutility.com/)** &nbsp;|&nbsp; **[Changelog](CHANGELOG.md)** &nbsp;|&nbsp; **[Discord](https://discord.gg/pMh2n9kSK3)**

</div>

---

## Quick start

1. **[Download the ZIP](https://github.com/RandyNorthrup/S.A.K.-Utility/releases/latest/download/SAK-Utility-Windows-x64.zip)** from the latest release.
2. **Extract it** to a folder you can write to, such as a USB drive or your desktop.
3. **Run `sak_utility.exe`.** It runs as a standard user and asks for administrator rights when a task needs them.

New to it? The **[wiki](https://sakutility.com/wiki)** has a plain-language guide for every tool, with a screenshot of each step.

## Screenshots

<table>
<tr>
<td width="50%"><a href="docs/images/readme/partition-manager.png"><img src="docs/images/readme/partition-manager.png" alt="Partition Manager listing three disks with their partitions, the wizards and partition operations on the left, and a disk map below"></a><br><sub>Partition Manager</sub></td>
<td width="50%"><a href="docs/images/readme/backup-wizard.png"><img src="docs/images/readme/backup-wizard.png" alt="User Profile Backup Wizard with three user accounts found and selected, their profile paths and estimated sizes"></a><br><sub>Backup Wizard: choosing the profiles to back up</sub></td>
</tr>
<tr>
<td width="50%"><a href="docs/images/readme/benchmarks.png"><img src="docs/images/readme/benchmarks.png" alt="Benchmarks tab showing disk and memory benchmark results with their scores, and the stress test settings below"></a><br><sub>Benchmarks</sub></td>
<td width="50%"><a href="docs/images/readme/app-installation.png"><img src="docs/images/readme/app-installation.png" alt="App Installation tab with Chocolatey search results for vlc on the left and an empty install queue on the right"></a><br><sub>App Installation</sub></td>
</tr>
<tr>
<td width="50%"><a href="docs/images/readme/image-flasher.png"><img src="docs/images/readme/image-flasher.png" alt="Image Flasher's first step, offering a Windows download from Microsoft, a Windows ISO built from UUP, a Linux ISO, or an image file"></a><br><sub>Image Flasher</sub></td>
<td width="50%"><a href="docs/images/readme/file-explorer.png"><img src="docs/images/readme/file-explorer.png" alt="File Explorer in dual-pane view with sample files in each pane, drives on the left and a details pane on the right"></a><br><sub>File Explorer</sub></td>
</tr>
<tr>
<td width="50%"><a href="docs/images/readme/network-diagnostics.png"><img src="docs/images/readme/network-diagnostics.png" alt="Network Diagnostics Ping tab showing ten replies from 127.0.0.1 and the summary line"></a><br><sub>Network Diagnostics</sub></td>
<td width="50%"><a href="docs/images/readme/email-inspector.png"><img src="docs/images/readme/email-inspector.png" alt="Email Inspector with a sample PST open, its folders, the Inbox messages, and the selected message's text"></a><br><sub>Email Inspector</sub></td>
</tr>
</table>

## What's inside

Select a tool to see what it does.

<details>
<summary><b>Backup and Restore</b>: move Windows user profiles to a new PC</summary>

- Guided backup and restore wizards with smart filters
- Optional AES-256 encryption and compression
- Backups can include the installed-app list, app data such as browser profiles and Outlook signatures, and WiFi and Ethernet settings
- Restore maps users, merges into existing profiles, resolves conflicts, and handles permissions (strip, assign, or preserve)
- Quick Tools: Screenshot Settings and BitLocker Key Backup, which warns you if the drive cannot restrict who reads the keys

Guides: [back up a profile](https://sakutility.com/wiki/back-up-user-profile), [restore a profile](https://sakutility.com/wiki/restore-user-profile)
</details>

<details>
<summary><b>Partition Manager</b>: change how a disk is divided, and read Mac and Linux disks</summary>

- Queue changes, then review a before-and-after view before applying them. Dry Run changes nothing
- Wizards: Migrate OS to SSD/HDD, Copy Partition, Copy Disk, Partition Recovery, Data Recovery, Extend Partition
- Resize, move, merge, split, create, delete, and format partitions, and convert between MBR and GPT
- Format, inspect, and browse APFS, HFS+, and ext file systems without a driver
- TRIM, wipe, disk benchmark, space analyzer, defrag, BitLocker status, and bootable media. SSD erase is TRIM plus overwrite, not an ATA or NVMe sanitize

> **Testing:** On the v0.10.0 code, Partition Manager operations, including boot repair, MBR-to-GPT conversion and OS migration, ran through the app on disposable virtual machines and virtual disks. Some operations were also tested on one SAMSUNG MZVL2512HCJQ-00BH1 512 GB NVMe SSD and one Seagate Expansion Desk 8 TB USB disk. Internal SATA drives were not tested, and results on other devices may differ. SSD erase is TRIM plus overwrite, not an ATA or NVMe sanitize. Separately, on earlier code (June to August 2026), S.A.K.'s HFS+ and APFS write engine was validated with Apple's own tools. Back up before changing a disk.
>
> The full record is in [docs/PARTITION_MANAGER_CERTIFICATION.md](docs/PARTITION_MANAGER_CERTIFICATION.md).

Guide: [Partition Manager basics](https://sakutility.com/wiki/partition-manager-basics)
</details>

<details>
<summary><b>Benchmark and Diagnostics</b>: check a PC's health and test its limits</summary>

- SMART drive health and hardware inventory
- CPU, disk, and memory benchmarks, and CPU, memory, disk, and GPU stress tests with temperature monitoring
- Verify System Files, Check Disk Errors, Optimize Power, System Inventory Report, and Run Full Suite
- HTML, JSON, and CSV reports with technician name, ticket number, and notes

Guides: [check drive health](https://sakutility.com/wiki/check-drive-health), [stress test a PC](https://sakutility.com/wiki/stress-test-a-pc)
</details>

<details>
<summary><b>Application Management</b>: install in bulk, work offline, remove properly, check for security holes</summary>

- **App Installation:** search Chocolatey packages or use a preset, then install the whole queue
- **Offline Deploy:** Full or Thin bundles for air-gapped machines, install from a bundle, direct installer downloads
- **Advanced Uninstall:** Win32, Microsoft Store, and provisioned apps, bloatware candidates, orphaned entries, forced uninstall, batch queues, and leftover scans rated by risk
- **Vulnerability Scanner:** checks installed apps against CISA KEV with NVD detail, and looks up one package in CISA KEV, NVD, GitHub Advisories, and OSV, with CSV and JSON export

Guides: [install apps in bulk](https://sakutility.com/wiki/bulk-install-apps), [uninstall with leftover cleanup](https://sakutility.com/wiki/uninstall-with-leftover-cleanup), [scan for vulnerabilities](https://sakutility.com/wiki/scan-software-for-vulnerabilities)
</details>

<details>
<summary><b>Image Flasher</b>: make bootable USB drives</summary>

- Writes ISO, IMG, WIC, and DSK files, and GZ, BZ2, and XZ compressed images
- Builds Windows ISOs from Microsoft UUP files, x64 or ARM64, at the build you choose (its updates installed and checked), with one or several editions and a language; this needs S.A.K. on an NTFS drive, and a copy on an exFAT or FAT32 stick is refused before anything is downloaded
- Downloads 32 boot images, each the vendor's current release, checked against the vendor's signature or checksum: Linux desktops and servers (Ubuntu, Kubuntu, Fedora, Debian, Arch, Linux Mint, openSUSE, Pop!_OS, Zorin, Kali, Tails), recovery and disk tools (SystemRescue, Rescuezilla, Clonezilla, GParted Live, ShredOS, Hiren's BootCD PE, Dr.Web LiveDisk), tests (Memtest86+, FreeDOS), appliances (Proxmox VE and Backup Server, TrueNAS, OPNsense), Raspberry Pi OS, ChromeOS Flex, and Ventoy LiveCD
- Adds an ISO to a Ventoy drive, making the drive a Ventoy drive first if it is not one
- System-drive protection, full or quick verification, and several drives at once

A Windows install USB is one FAT32 partition, which UEFI firmware reads. An install.wim of 4 GB or more is split by Windows' own DISM into parts that Windows Setup reads.

Guides: [flash an ISO to USB](https://sakutility.com/wiki/flash-iso-to-usb), [build a Windows ISO](https://sakutility.com/wiki/build-windows-iso)
</details>

<details>
<summary><b>File Management</b>: browse, sort, deduplicate, and search</summary>

- **File Explorer:** tabs, dual pane, folder compare, six view modes, command palette, ZIP tools, and file hashes
- **File Organizer:** sort by extension with preview and collision handling
- **Duplicate Finder:** compares contents with SHA-256 across several folders
- **Advanced Search:** regex, binary and hex, image metadata, PDF and Office metadata, and ZIP and EPUB archives

Guides: [File Explorer](https://sakutility.com/wiki/file-explorer), [find duplicate files](https://sakutility.com/wiki/find-duplicate-files)
</details>

<details>
<summary><b>Network Management</b>: find out why a network is slow or down</summary>

- **Network Diagnostics:** ping, traceroute, MTR, DNS with Compare Servers, port scan, iPerf3 and HTTP bandwidth, WiFi analysis, connections, firewall audit, shares, and LAN Transfer, a speed test between two PCs. Results save as an HTML or JSON report
- **Network Adapters:** details, static IP and DNS, rename, enable or disable, reset the network stack, and back up or restore IP, DNS, gateway, and DHCP settings on any adapter
- **WiFi Manager:** QR codes singly or in batches, Windows setup scripts, and macOS mobileconfig profiles

Guides: [ping, traceroute, and MTR](https://sakutility.com/wiki/ping-traceroute-mtr), [reset the network](https://sakutility.com/wiki/reset-network), [WiFi QR codes](https://sakutility.com/wiki/wifi-qr-codes)
</details>

<details>
<summary><b>Email Tools</b>: open PST, OST, NST, and MBOX archives without Outlook</summary>

- **Email Inspector:** folders, messages, headers, properties, attachments, contacts, calendars, tasks, notes, and journal entries
- Search subjects, bodies, senders, recipients, and attachment names, filter by date, attachment, and item type, and scan a PC for email files
- Export to EML, HTML, TXT, PDF, CSV, VCF, and ICS with attendees and repeating events, and extract attachments in bulk
- **OST Converter:** OST, PST, or NST to MBOX, every real email wherever it is filed, with deleted item recovery, date, sender, and recipient filters, and a count of what it left out by message class

Guides: [open a PST without Outlook](https://sakutility.com/wiki/open-pst-without-outlook), [convert OST to MBOX](https://sakutility.com/wiki/convert-ost-to-mbox)
</details>

<details>
<summary><b>AI Assistant</b>: guided repair jobs and service reports, with your own key or sign-in for the AI provider you choose, or a model running on your own PC</summary>

The assistant is optional. It needs your own key or sign-in for the AI provider you choose, or a model running on your own PC. A hosted provider bills you through your own account; a model on your own PC costs nothing. You choose how much it may do:

| Access level | What it can do |
|---|---|
| Chat and Research | Runs nothing on the PC |
| Assisted | Asks before every command and every change |
| Unattended | Asks you to confirm when you turn it on and offers a restore point, then works without asking. It refuses to erase disks, change partitions, edit boot settings, delete backups, run a command it cannot inspect, or control other apps and web pages: use Assisted for those |

It can run PowerShell, cmd, and programs, take screenshots, download over HTTPS, search the web (with providers that offer it), use S.A.K.'s own tools, and control Chrome through a browser extension. Memory is kept per chat. Reports come out as HTML, Markdown, or plain text.

**The 35 built-in workflows** are under **Workflows** in the AI Assistant tab. Duplicate one to change it, or make your own.

- **Diagnostics:** BSOD Investigation; Drive Health Deep Check; Driver and Device Troubleshooting; Full PC Health Check; Laptop Battery Health; Technician Tool Assisted Task; Check Windows activation
- **Repair:** Audio Device Troubleshooting; Browser Issue Cleanup; Repair Windows system files; Time Sync Repair; User Profile and Login Repair; Windows Search Index Repair; Windows Update Repair
- **Performance:** Diagnose a slow PC; Startup Performance Triage
- **Cleanup:** Approved Bloatware or Adware Removal; Low Disk Space Cleanup Triage; PC Cleanup, Bloatware, and Adware Review
- **Software:** Build Offline Deployment Bundle; Clean Uninstall; Download Offline Installer; Install App Now; Set up and hand over a new PC
- **Data:** Move data from an old PC to a new one; Move email data; Rescue data from a failing drive; PC decommission wipe; Back up data before a repair
- **Devices:** Printer Troubleshooting
- **Network:** Network Connectivity Repair
- **Security:** Malware and Virus Removal; Security Advisory Check
- **Reporting:** Customer intake; Technician Service Report

Guides: [set up the AI Assistant](https://sakutility.com/wiki/set-up-ai-assistant), [choose an access level](https://sakutility.com/wiki/ai-access-modes)
</details>

The full list is on the [feature guide](https://sakutility.com/features).

## Requirements

| | |
|---|---|
| **Windows** | 64-bit Windows 11. Windows 10 version 1809 or later meets the minimum, but is not part of release testing |
| **Disk** | About 430 MB, plus working room for the job |
| **Rights** | Standard user. Some tasks ask for administrator rights |
| **Location** | A writable folder. It keeps settings in a `data` folder beside the program, so it will not start from a read-only location such as Program Files |
| **Internet** | Only for tasks that download or look something up |

## Updating and removing

**To update:**

1. If browser control is on, turn it off. Close S.A.K.
2. Extract the new ZIP to a **new folder**. Do not extract it over the old one: files left from the old version stop S.A.K. from starting as administrator.
3. Copy the `data` folder from the old folder into the new one. It holds your settings, chats, workflows and saved keys.
4. Start the new version. Delete the old folder when everything is as you expect.

Only the latest release gets fixes, so please stay up to date. The [changelog](CHANGELOG.md) says what changed. An older version may not read the `data` folder of a newer one, so keep the old folder until you are sure.

**To remove:** turn off browser control if it is on, close S.A.K. and delete its folder. There is nothing to uninstall. Backups, reports and downloads stay where you saved them.

## Good to know

- **Signed releases.** Official downloads are on [GitHub Releases](https://github.com/RandyNorthrup/S.A.K.-Utility/releases), with a `SHA256SUMS.txt` to check against. To verify, right-click `sak_utility.exe`, then **Properties > Digital Signatures**. The publisher should read Randy Northrup. Windows SmartScreen can still warn about a new release until it builds a reputation.
- **Your data stays local.** Settings, chats, and reports stay in the `data` folder. There is no telemetry. The AI Assistant sends what you give it to the AI provider you choose. With a model running on your own PC, your chats stay on the PC; only what you let it use, such as a command, a download, or browser control, reaches the internet. Saved keys and sign-ins are kept in the app folder's key vault, so they travel with the drive. By default the vault has no passphrase, so anyone with the drive can read the saved keys. When you upgrade from v0.9.3 or v0.9.4, the OpenAI key it saved moves into the vault the first time S.A.K. starts on the PC and Windows account that saved it, or, if the vault already has a passphrase, when you unlock the vault in AI Accounts there (anywhere else it is left as it is, until you save a new OpenAI key, which replaces it); without a passphrase, anyone with the drive can then read it. You can set a passphrase in **AI Accounts**: the vault is then encrypted with AES-256-CBC and HMAC-SHA256 under a key derived from the passphrase with PBKDF2 (600,000 iterations), and S.A.K. asks for it once a run. A forgotten passphrase cannot be recovered; Reset Vault deletes the saved keys. A key kept for this session only is never saved.
- **Encryption.** Backups use AES-256-CBC with HMAC-SHA256 authentication and PBKDF2 key derivation. See [what the program uses and where](docs/CRYPTOGRAPHY.md) and the [assurance case](docs/ASSURANCE_CASE.md), which says what you can rely on and what the limits are.
- **Accessibility.** Every control has a name for screen readers, which a test checks in each build. The goal is that everything works with the keyboard alone and that text is easy to read (a contrast of at least 4.5 to 1) in the light and the dark theme. It has not been tested with people who use a screen reader yet. If something does not work for you, please [tell us](https://github.com/RandyNorthrup/S.A.K.-Utility/issues).
- **Language.** The program is in US English only.

## Build from source

You need Visual Studio 2022 with **Desktop development with C++**, CMake 3.28 or later, Qt 6.11.3 for MSVC 2022 x64 (msvc2022_64, the version CI builds and releases with; CMake requires 6.11), [vcpkg](https://vcpkg.io/), and Python 3 for the tests.

```powershell
git clone https://github.com/RandyNorthrup/S.A.K.-Utility.git
cd S.A.K.-Utility

# vcpkg installs zlib, bzip2, and liblzma into the build tree, at the versions in vcpkg.json.
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 `
  -DCMAKE_PREFIX_PATH="C:/Qt/6.11.3/msvc2022_64" `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows `
  -DVCPKG_APPLOCAL_DEPS=OFF

cmake --build build --config Release --parallel
ctest --test-dir build -C Release -L product -j 6
.\build\Release\sak_utility.exe
```

Bundled tools live under `tools/`. If one is missing, the `scripts/bundle_*.ps1` scripts fetch it, pinned by hash. Local builds are unsigned; the [release workflow](.github/workflows/release.yml) signs official ones. The AI Assistant is on by default; add `-DSAK_ENABLE_AI_ASSISTANT=OFF` to leave it out.

More for contributors: [how to contribute](CONTRIBUTING.md), [small tasks for a start](https://github.com/RandyNorthrup/S.A.K.-Utility/labels/good%20first%20issue), [architecture](docs/ARCHITECTURE.md), [what a review checks](docs/CODE_REVIEW.md), [the tests](tests/README.md), and [what a release must pass](docs/RELEASE_READINESS.md).

## The project

- **[Roadmap](docs/ROADMAP.md):** what comes next, and what is not planned
- **[Governance](GOVERNANCE.md):** who decides, and what happens if the maintainer stops
- **[Code of Conduct](CODE_OF_CONDUCT.md)**
- **[Security](SECURITY.md):** report a vulnerability in private, supported versions, and how to check a download

## Get help

- **How do I...?** Start with the [wiki](https://sakutility.com/wiki).
- **Found a bug or want a feature?** [Open an issue](https://github.com/RandyNorthrup/S.A.K.-Utility/issues).
- **Found a security problem?** [Report it in private](SECURITY.md).
- **Want to talk?** Join the [Discord](https://discord.gg/pMh2n9kSK3).
- **Want to support it?** [Buy me a coffee](https://www.paypal.com/donate/?hosted_button_id=Q9VC7B42R7K82) through PayPal.

## License and credits

S.A.K. Utility is copyright (c) 2025-2027 Randy Northrup and licensed under the [GNU Affero General Public License v3.0](LICENSE).

It stands on [Qt](https://www.qt.io/), [zlib](https://www.zlib.net/), [bzip2](https://sourceware.org/bzip2/), [XZ Utils](https://tukaani.org/xz/), [qrcodegen](https://www.nayuki.io/page/qr-code-generator-library), [smartmontools](https://www.smartmontools.org/), [iPerf3](https://iperf.fr/), [Chocolatey](https://chocolatey.org/), [aria2](https://aria2.github.io/), [UUPMediaCreator](https://github.com/OSTooling/UUPMediaCreator), [wimlib](https://wimlib.net/), and [Icons8](https://icons8.com/) icons, among others. Versions and license texts are in [THIRD_PARTY_LICENSES.md](THIRD_PARTY_LICENSES.md).

Created by [Randy Northrup](https://github.com/RandyNorthrup).
