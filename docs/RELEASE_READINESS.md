# Release Readiness

Current HFS+/APFS driver capability status is owned by
`certification/APPLE_FILESYSTEM_CAPABILITY_MATRIX.json`. Historical milestone text below is not a
second status owner; release-facing Apple filesystem claims must mirror the gated matrix.

## Release bar (owner ruling 2026-10-24)

The next release ships when every box below is checked on the release bytes. This replaces the R5
definition of done (G10), whose open-ended items ("zero findings anywhere", "no surviving mutant
anywhere", full review-ledger coverage) could never close.

**v0.9.4** (the program below, "v0.9.4 (from 2026-11-16)"): every box is checked again on the v0.9.4 bytes.

- [ ] CI (tier T2, see AGENTS.md) green on `main` for the release commit.
- [ ] Startup does not freeze the GUI: the window stays responsive while fonts load, including on
      a machine with thousands of installed fonts; stock Windows 11 VM cold start within budget.
- [ ] Clean-package smoke and startup end-to-end smoke pass (tier T3).
- [ ] Shipped binaries are Authenticode-signed (OIDC Artifact Signing, as v0.9.3 was).
- [ ] Windows 11 VM smoke passes on the release bytes.
- [ ] No known crash, data-loss or unpatched-security item remains in the list below.
- [ ] Hardware-only claims (partition external gates, Apple kernel, Windows 10) are labeled
      uncertified by the computed claim level in `certification/`.

**v0.9.3, published 2026-11-15** (tag v0.9.3 on `main` f2c45ff9). Every box was checked on the release bytes:

- [x] CI green on `main` for the release commit: T2 run 43792306480 on f2c45ff9, and the T4 nightly 43792323197 on
      the same commit.
- [x] Startup does not freeze the GUI: on the stock Windows 11 VM the signed rc.3 package, started from a download
      with the Mark of the Web, was ready in 2958 ms (`E:\SAK-Utility-Test-Scratch\rc3-checkA\logs\motw-first-start.log`),
      and the published zip downloaded from GitHub in 3258 ms (`E:\SAK-Utility-Test-Scratch\v093-smartscreen\`).
- [x] Clean-package smoke and startup end-to-end smoke (T3): release run 43802055328 (tag v0.9.3) and rc.3's run
      43792334750, both green; check A's smoke on rc.3's signed bytes, standard user and elevated, exit 0.
- [x] Shipped binaries are Authenticode-signed: the sign and verify jobs of 43802055328 (every packaged `.exe` and
      `.dll` Valid and timestamped, the first-party ones by the release publisher); Edge showed no download warning
      for the GitHub download, and Windows no SmartScreen page at its first start (`v093-smartscreen\shots\`).
- [x] Windows 11 VM smoke on the release bytes: check A on rc.3's signed zip, built from the same commit
      (`rc3-checkA\`: Defender scan clean, first start with the Mark of the Web, standard and elevated smoke, the
      programs' Properties, the helper's UAC prompt), and the publish step rehearsed on rc.3's files
      (`rc3-checkA\part1-publish\`: exactly the zip, SHA256SUMS and the filesystem tool mapping uploaded); then the
      published zip itself, downloaded from GitHub on the VM, checked against SHA256SUMS, extracted and started.
- [x] No known crash, data-loss or unpatched-security item remained in the list below (2026-11-10, re-read at the
      cut); item 7's unbounded GUI-thread joins and item 4's MCPS-9 stayed tracked as non-defects.
- [x] Hardware-only claims labeled by the computed claim level: Partition Manager NamedDevicesValidated at c782f945
      (evidence 7c786126), the external gates, Apple kernel and Windows 10 uncertified.

DESIGN DECISION (owner 2026-10-24): Windows 10 rig runs, the 18 external partition hardware gates,
Apple kernel/hardware certification, review-ledger coverage, mutation surface and clang-tidy naming
debt are not release requirements. Their claims stay labeled uncertified; the archived R5 document
keeps their history.

v0.9.4 (owner, 2026-11-16): the clang-tidy backlog, the naming debt, the coverage ledger and the
surviving mutants of the high-risk subsystems are to be done for this release. Lane L6 built the
ratchets that hold them and measured where they start (phase A, below: "v0.9.4 lane L6, phase A");
the burn-down itself is phase B, planned in `docs/QUALITY_BURNDOWN.md`.

### v0.9.4 (from 2026-11-16)

The owner's ruling for the next release: every open item on the post-0.9.3 list fixed, gaps closed and the rough
edges polished, then released as one cut. The work runs in lanes, each on its own worktree and build folder (builds
and tests on the test PCs only, never on the workstation), merged into `dev` by the coordinator; one Partition
Manager recertification at the end covers every lane's change to the code it certifies.

| Lane | Scope |
|---|---|
| L1 | Housekeeping after 0.9.3, UI polish (every item still open in the UI rounds), a time estimate for the steps Windows finishes on its own, tooling fixes, the app icon on every program, NVMe firmware sanitize |
| L2 | Every unbounded GUI-thread join gets an owner, a bound and a test (item 7) |
| L3 | Browser bridge protocol 2 and a live end-to-end harness |
| L4 | AI providers beyond OpenAI, with sign-in where a vendor allows it |
| L5 | Live runs of what had only been tested in parts (UUP to ISO, compressed image flashes, the Linux tool downloads, iPerf3, Chocolatey, adapter actions, Restore Settings on a non-English Windows) |
| L6 | clang-tidy ratchet and burn-down, naming debt, coverage ledger, mutation testing |
| L7 | APFS follow-on work and a macOS bootable USB creator (needs the owner's OK for the Mac) |
| L8 | Hardware certification rows (internal SATA, NVMe sanitize, Windows 10) |
| L9 | The site: wiki pages and pictures for what changed |

Each lane adds what it closed, with its proof, below.

#### L1

Housekeeping: CHANGELOG's v0.9.3 date is its publish date (2026-11-15) and a v0.9.4 section is open; the release
bar above is ticked for 0.9.3 with its evidence; check A on signed bytes is closed; the deleted AZURE_CLIENT_SECRET is
recorded; two code comments that said rc.2's verify job refused the first-party binaries (it stopped at the re-pin)
and a panel comment about the unplug note are corrected; AGENTS.md has the truncated-pipeline commit trap.

UI polish. Of the list the plan carried, most had already been fixed in the UI rounds, each with its test, and the
latest captures show them fixed: Migrate OS's "Blocked:" reason, the restore log's summary and file bar, Manage
BitLocker's single action, Check Disk's count and F49 (round 8's leftovers); F23, X4, Copy Disk's segment, F36 and X10
(round 8); and S25 with every other tab icon held to half its pixels at 3:1 in both themes (Y3). The sweep of the UI
rounds' open lists found two left, both now fixed. A timed status message was cut where the bar ended (Reset Network's
result lost its folder, "saved to C:\SA", the 9aa97f95 capture): `sak::ElidingStatusBar`
(`include/sak/eliding_status_bar.h`) draws a message that does not fit shortened in its middle, its beginning and the
file or folder at its end kept, the whole of it in the bar's tooltip, and the persistent label does the same
(`ElidingLabel` with a middle ellipsis); the message itself (`currentMessage()`) is unchanged.
`longStatusKeepsItsEndAndSaysAllInItsTooltip` (test_main_window_help) draws in Segoe UI at 1280 and 1024 px. With the
main tabs scrolling, the tab beside an arrow showed as a piece ("ager" of Partition Manager), which round 4 had called
not a defect: `sak::WholeTabsTabBar` (`include/sak/whole_tabs_tab_bar.h`) painted such a tab's piece with the strip's
own background (since the 2027-01-01 screen check it also keeps the first tab against the left arrow and the open tab
whole: that cure alone opened the app on a gap with the open tab out of sight). `scrollingTabStripShowsNoPieceOfATab`
scrolls the strip to its end and reads every cut tab's place off the real window against the strip's margin. Drills on testpc2 (Release, offscreen): the bar
drawing the message whole, the label cutting its end and a cut tab drawn each turned the test red; each file was
restored byte for byte, and the tests are green again.

Steps Windows continues after Cancel (C). The script that marks such a step now watches its storage job from a
runspace of its own beside the cmdlet: every 5 s it reads Get-StorageJob and writes the running job's share done as a
`SAK-WINDOWS-CONTINUES|PROGRESS|<work>|<percent>` marker, and it is stopped before the End marker. The executor turns
those into the phase's progress, and the notice gives the share done and, for a full format or a scan once the share
has grown over three readings, the time left at the rate measured so far ("40% done, about 4 minutes left"). A
defragmentation or ReTrim gives its pass's share and no time (its share starts again each pass); a shrink, which runs
no storage job, says Windows reports nothing for it. Tests: the markers and the open phase, the notice's sentences and
the time left, the executor's relay, and the statement run in Windows PowerShell with a stand-in for Get-StorageJob.
Against Windows itself on testpc2 (a 32 GB virtual disk of L1's own on W:, pinned by its file, model and size, removed
after): the watch read a defragmentation's job 26 times, 18% to 98% and then 6% as Windows began its next pass, a
ReTrim once and an 8 s scan not at all. Windows refuses a full format of a virtual disk on testpc2 ("Not Supported",
fixed or dynamic), so the full format's live proof ran on testpc1: a full format of the disposable USB DISK 3.0 stick
(31 GB, exFAT) through the app's own path (the step client and the real elevated helper, under a standard-user token),
pinned by model and size and claimed as a drive, 61 minutes, Passed; the step client now writes each notice with its
UTC time (0bbb6f59). The notice updated with every reading (5 s) from 0% to 99%. It showed the first minutes' swing
the whole-percent steps cause (the rate was measured from the first report to the latest reading: off by up to 51
minutes in the first five minutes), so the rate is now read at the share's changes only, from its first change, with
the time since the last change counting the current point down (by at most one point's time) and no time said until
the share has grown five points (d35c6202). Replayed on that run's 647 readings: first estimate at 6%, off by at most
3 minutes 25 seconds from then on (before: 51 minutes), and at 10/25/50/75% by +42/-6/-6/-6 s (before: +72/+6/-3/-5
s); smoothing the step rates (exponential, 0.1 and 0.3) and a moving window were tried and were worse.
`windowsContinued_fullFormatEstimateHoldsToTheRealEnd` replays those readings as its fixture; evidence in
E:\SAK-Utility-Test-Scratch\v094-live\l1-fullformat. Six drills on testpc2 (Progress markers not read, a new pass not
restarting the measure, no watch, a Progress line closing the phase, another work's progress taken, the estimate not
said) and five on testpc1 for the new measure (no five-point wait, measured from the first report, measured to the
latest reading, the one-point cap broken, no countdown) each went red, were restored byte for byte, and went green;
testpc1's core suite on d35c6202: 472 passed, 10 skipped.

Tooling (D). The operation proof's preparation on the PC (`Get-OpsRunPrepareCode`) refuses an evidence folder that
already exists, where it reused one with `-Force`, and removes a stale virtual disk Windows cannot read instead of
stopping the run on it; `test_partition_manager_operation_proof_prepare` (cert) runs its output against stand-ins.
Create Partition's script ended with `$p | ConvertTo-Json -Compress`, which nothing read: the partition's whole
storage object went to the Log window and into the step client's evidence, the PC's name in it twice (`ServerName` and
the ObjectId's host; 50 times in 6 of the evidence files at ab9cc504). The line is gone, and
`generatedScripts_printNoStorageObjectWhole` reads every corpus script for a variable serialised whole. The rig's On
action for a physical PC now refuses a PC file whose `deny_names` does not hold the PC's own computer name, read from
the PC (`test_partition_manager_rig_pc_target`, two new cases); every PC file outside the repository needs that name
added before the next run. The smartmontools bundle's README was already rewritten byte for byte (Fix round N,
`test_bundle_smartmontools`). The site's shot lists (sak-utility-site c8ac77a, local) hold the nine pictures that were
only in `wiki/shot-overrides.json`, with the steps their capture rounds used. Four drills (the folder reused, the
unreadable disk stopping the run, Create printing the partition, the PC name unchecked) each went red, were restored
byte for byte, and went green.

Icons (E). `resources/sak_version_info.rc.in` now holds the app icon as well as the version resource, so
`sak_add_version_resource` gives all four programs both; sak_utility.rc.in keeps only its manifest.
`test_program_resources` reads each program's first icon group from the built file, without running it, and compares
its images byte for byte with `resources/icon.ico`. A drill with the icon taken out of the resource went red, was
restored byte for byte, and went green.

Drive serials (G). Five docs named real drive serials; each is now a model and size (four in 59d8d734;
PARTITION_MANAGER_CERTIFICATION.md's two, which that sweep missed, in c9820904 after a second search). The tree was
searched for every serial Get-PhysicalDisk reports on testpc1 and testpc2: the certification evidence under
`artifacts/` still holds 17 (the Best Buy enclosure, the Samsung NVMe and the Seagate, in device pins and reads); it is
hashed evidence, left for the recertification to replace. History already pushed keeps the old values.

NVMe Sanitize (F). Sanitize Disk (b0cac124, merged in 923afae1) sends an NVMe drive its own firmware erase through the
elevated helper with IOCTL_STORAGE_REINITIALIZE_MEDIA: Block Erase, or Crypto Erase where the drive's SANICAP offers
it (Overwrite is not offered). It refuses the boot or system disk, a disk with a mounted volume, a drive that is not
NVMe, a method SANICAP does not list and a sanitize already in progress; the review names the drive and asks for a
typed confirmation. Progress comes from the Sanitize Status log page (0x81, SPROG) as Progress markers, so the notice
gives the share and the time left at the measured rate; the result is SSTAT plus a sample read of the drive's start,
middle and end before and after. Tests run against a fake device layer (9 core, 2 panel, and
`windowsContinued_sanitizeNoticeSaysHowFarTheDriveIs` from the merge); 43 sub-lane drills and the merge's 2 went red
and were restored byte for byte; core 464 passed, 10 skipped (APFS certification rows needing their environment),
panel 166, controller 38, check_disk_errors 21. No real disk was written. Still to prove on hardware: the Identify and
Sanitize Status reads, REINITIALIZE_MEDIA itself and the sample reads (L8's live row on testpc2 disk 0). The merge
built clean on testpc2 (sak_script_types alone, then everything, 0 errors, 0 warnings) and its two drills (the drive's
share ignored, the wait worded as Windows') went red, were restored and went green; after the merge, core 470
passed, 10 skipped, panel 166, controller 38, check_disk_errors_action 21.

Script tests and the console's width (W). test_defender_clean_status and test_register_native_host failed on both test
PCs, and test_partition_manager_rig_pc_target on testpc2: each runs a script in a child pwsh and looks for a phrase in
its error, and pwsh prints a script's error with colour codes and a " | " gutter, word-wrapped at the console's width,
which is 99 columns over ssh ("so nothing was / scanned", "lower-case Chrome / extension id", "has no /
machine_uuid"). A desktop console is wide enough for the whole message, so they passed there.
`scripts/child_powershell_text.ps1` (`ConvertTo-SakChildText`) drops the colour codes and puts each gutter line back
on the line before it, one space between, and the three tests match against that, so a message reads the same at any
width; every other line stays its own, since the rig test reads the final run's plan line by line (joining all the
output into one line, e492487a's first form, failed 13 of its checks; 496aeb4b). Drills on testpc2 over ssh: each
test's old join, the gutters kept, the colour codes kept and the whole output flattened to one line each went red,
were restored byte for byte, and went green.

Gate (testpc2, lane2 496aeb4b, code tree identical): full Release build 0 errors, 0 warnings; ctest over the suites L1
changed, 10 of 10 passed (core, panel, controller, main_window_help, program_resources, program_version_resources, the
rig PC target, the operation proof preparation, Defender status, native host registration); every commit passed the
pre-commit gates. Partition Manager code digest at 496aeb4b:
6a29bec51071cc0f4c47a1cc0adbdea5d23d9b58892813255691d6a9d43ae5ce (1641 files, clean); with the time-left rule
(d35c6202), aad069e18662cfc9677fd3bf3b5ce3137267d331756e4615377a2adc3e12d1b8 at 29d25f65, so the recertification is due
before the release.

### v0.9.4 lane L11: the download library, Windows ISOs at the chosen build, and Ventoy drives (2026-11-17)

Owner asks: the library of downloads must be robust, tested, up to date, and must not miss what a
technician needs to flash; then (from L5's live run of v0.9.3) a Windows ISO must be the build that
was chosen, one completion box, and every download saved under a versioned name; then Hiren's
BootCD PE, on a Ventoy drive only.

**What v0.9.3 had.** Twelve hard-coded Linux entries (Ubuntu desktop and server, Mint, Fedora,
Debian live, Arch, Kali, SystemRescue, Clonezilla, GParted, ShredOS, Ventoy). Versions pinned in
code except GitHub latest (Ventoy, ShredOS) and rolling SHA256SUMS names (Debian, Kali,
Clonezilla). SHA-256 (SHA-1 for ShredOS) over HTTPS; no vendor signature checked. One URL per
entry, no failover (Mint's one kernel.org mirror was the nightly's timeout). The partial file was
written under its final name in the user's Downloads folder, outside the program folder, and left
there on failure. UUP wrote `<output>.partial` and `<output>.prev` beside the user's chosen ISO.

**The library now.** 33 entries in `resources/image_catalog/catalog.json` (data, not code), 19 vendor
keys pinned by fingerprint in `resources/image_catalog/keys/`. Added: Kubuntu, Debian netinst,
openSUSE Tumbleweed and Leap, Pop!_OS (Intel, NVIDIA), Zorin Core, Tails, Rescuezilla, Memtest86+,
FreeDOS, Proxmox VE and Backup Server, TrueNAS CE, OPNsense, Raspberry Pi OS and Lite, ChromeOS
Flex, Dr.Web LiveDisk, Hiren's BootCD PE, and Ventoy for Windows (a program S.A.K. runs, not offered
as an image).

Excluded, with the reason:

| Image | Why not |
|---|---|
| ESET SysRescue, Trend Micro Rescue Disk, Bitdefender, Avira, Sophos, Norton, F-Secure, Comodo, Panda rescue disks | Discontinued (ESET 2023, Trend Micro 2025, the rest earlier) |
| Kaspersky Rescue Disk | US BIS ruling 2024; the download answers 403 from the US |
| pfSense CE | Netgate store checkout |
| VMware ESXi | Broadcom login |
| elementary OS | Pay-what-you-want page with expiring token links |
| PassMark MemTest86, Windows evaluation ISOs | No vendor checksum to verify against |
| Ultimate Boot CD | Dormant since 2020, BIOS only |
| WinPE / ADK | Not an image |
| XCP-ng | SHA-1 signatures over a 2048-bit key |
| Unraid | Not a dd image; proprietary licence |
| TrueNAS CORE | Legacy; TrueNAS CE replaces it |

**Hiren's BootCD PE (owner, 2026-11-17).** Downloaded for the user from the official link
`https://www.hirensbootcd.org/files/HBCD_PE_x64_v<version>.iso` (it redirects to a supporter's
mirror, `mirror.radwebhosting.com` on 2026-12-31); never redistributed by S.A.K. Its terms are "All
Rights Reserved". The version, size, date and SHA-256 come from
`https://www.hirensbootcd.org/download/` over HTTPS at run time (recorded fixture
`tests/fixtures/image_catalog/listings/hbcd-download.html`; a page that loses the hash row falls back
to the pinned v2.0.3 and its pinned SHA-256 `063acf3d...655d`, labeled as the fallback). The vendor
released v2.0.3 with a new site and a versioned file name on 2026-12-29; the nightly's live check
found it (issue #20). No vendor signature exists; the dialog says
"Verified against the vendor's published SHA-256 (no vendor signature)". Secure Boot: v1.0.8 needed
it off; the vendor states that v2.0 and later start with it on (its changelog, read 2026-12-31; not
tested by S.A.K.), and that Ventoy asks to enroll its key once per PC, so the dialog says that.
Saved as `HBCD_PE_x64-v<version>.iso`. It goes on a Ventoy drive only: the raw writer refuses it by
its ISO volume label (`HBCD_PE_x64`; `HBCD_PE_X64` in v2.0.3), whatever the file is called, and says
to use "Add to a Ventoy drive".

**Integrity by default.** Vendor signatures are checked wherever the vendor signs (OpenPGP v4 in
process: RSA through Windows CNG, Ed25519 through vendored Monocypher 4.0.3; clearsigned and
detached, over the checksum or the image; OPNsense's openssl RSA signature with a per-release key).
Unsigned vendors with checksums on two hosts (Zorin, FreeDOS) need both to agree. Dr.Web publishes
only MD5 and the dialog says so.

**Up to date.** Every entry resolves the vendor's current release at run time from its own listing;
the pin is a fallback only, labelled "Latest could not be checked (reason); offering X, released D".
Every row shows version and date. The nightly `test_image_catalog_freshness` fails on a dead or
renamed listing, a format change, a bad signature or every mirror of an image dead, and flags a
stale pin, one dead mirror, a newer release line or a key expiring within 90 days.

**Robustness.** Mirror failover for listings, checksums and images; resume across mirrors; at most
6 transfers per image with backoff 2/4/8/16/30 s; fetches retried 3 times, a 4xx final; every error
names each mirror and what it did. Work files only in the run folder (`data\temp\run-*`); the
finished file is moved by handle on the same drive, or copied, read back by SHA-256 while it still
has its staging name, and only then named (`no_follow::placeFile`, `copyFileToVerified`). The same
read-back-before-naming now places offline-deployment payloads (`placeVerifiedCopy` used to name the
copy first and remove it after a failed read-back).

**Saved names.** Every download is saved under the vendor's versioned name, or a name with the
version (`save_as`), or, for Dr.Web's one rebuilt file, the build date
(`drweb-livedisk-900-cd-<date>.iso`). v0.9.3's "shredos.iso" was its old catalog; the default save
path no longer falls back to `<id>.iso`.

**Windows ISO at the chosen build (L5's finding).** UUPMediaConverter never installs the update
packages a UUP set carries (its own warning, DesktopConvert.cs:72); L5's 26300.10066 came out as
26100.1, Pro only, 3.97 GB. Now:
- the converter writes in a new run-folder folder (`uup-iso-<uuid>`), never beside the user's file;
- `windows_image::serviceIso` installs the set's packages with the host's DISM in Microsoft's order
  (WinRE: cumulative + Safe OS; each install.wim image: cumulative with its checkpoint, enablement,
  serviced WinRE, cleanup, .NET; boot.wim 1 and 2; Setup dynamic update), exports the images, and
  masters the ISO again with the bundled cdimage;
- the build-match gate reads every install.wim image back and refuses an ISO that is not the chosen
  build (Version 10.0.<build>, ServicePack Build <revision>) or lacks a chosen edition;
- a host DISM older than the image (a Windows 10 host and a 24H2 image) does not service it: the
  build's own DISM is copied out of its Windows Setup image (boot.wim image 2, mounted read-only)
  into the run folder and does the servicing; only if that fails is the build refused, with the
  reason and the advice to build on Windows 11 (proved on a Windows 10 PC, see the proof below);
- the program's drive must have room for the download plus about 30 GB of servicing scratch, or the
  build is refused up front with the amount;
- several editions can be built into one ISO (UUP dump's edition array; the converter builds every
  edition it can, and only the chosen images are exported into a new install.wim before servicing).

**DISM on image files only (coordinator ruling 2026-11-17).** `windows_image::dismArguments` is the
one way servicing builds a DISM command line, and it refuses everything but image-file work: exactly
one of /Mount-Image, /Unmount-Image, /Add-Package, /Cleanup-Image, /Export-Image or /Get-WimInfo,
only the options servicing passes, every path inside the servicing folder in the run folder (an
update package may also be read from the UUP set in `data\temp`), and /Add-Package and
/Cleanup-Image only with a /ScratchDir there. /Online, /Apply-Image, any other command, a device, a
volume, a drive root or a path that climbs out is refused before anything starts. To stay inside
that list, editions not chosen are left behind by exporting the chosen ones (no /Delete-Image), and
a failed unmount is discarded without /Cleanup-Mountpoints, which reaches every mount on the PC.

The live UUP test keeps the test hardware guard. Its one exception
(`allowImageFileDismForLiveUupBuild`) is off unless SAK_RUN_LIVE_UUP_BUILD=1, so a plain run of
that binary, ctest's included, is refused DISM like every other test; when it is on it lets through
only DISM command lines on image files (those commands and /Get-Packages for the proof, never
/Online, /Apply-Image, a device or a volume). The proof reads the ISO's install.wim out with the
bundled 7-Zip into the run folder rather than mounting the ISO as a volume.

**Short paths, and a measured depth limit (testpc2, 2026-11-17).** Driver staging, the step of
a cumulative update that installs the image's drivers, does not take paths past Windows' 260
characters: with the image mounted 116 characters deep, KB5132057's staging of helloface.inf failed
(0x8007000d, "the specified image is no longer serviceable"); at 17 it installed. Every folder S.A.K.
makes for it is now short: the image is mounted directly in data\temp, in a folder of this run's own
named m and 4 hex digits (made with the run folder's permissions, recorded in the run folder,
removed afterwards; a later start removes one whose run is gone). It is held only while it is empty:
DISM cannot unmount from a folder S.A.K. holds open (0xc1420117, measured on testpc2 with a held and
an unheld folder, after it failed the first full run at the limit), so the hold is let go of right
before each /Mount-Image, after checking that the name is still the folder this run made (its file
identity, read without following a link), checked again right after the mount (a folder that
changed meanwhile has its image discarded at once and the run stops), and taken again, with the
same check, after each unmount. Scratch, packages and
DISM's log stay in the run folder (run-<pid>-<8 hex>, servicing folder s<4 hex>). The limit is
measured: after both updates went into 26100.1's install.wim,
the longest driver-staging path below the mount folder is 159 characters (a WinSxS driver
component; the driver store's longest is 145, \Windows\INF's 100, helloface's 154). The image's
longest file, 240 characters (a .NET assembly), is not the limit: CBS wrote it in the 116-character
run. kMaxMountPathChars = 259 - 159 - a 20-character margin = 80. A build whose set has updates is
refused before anything is downloaded when its mount folder would be longer, with the length, the
limit and "move the S.A.K. folder closer to the drive root, for example D:\SAK". The mount folder adds 16
characters to the program's folder, so the program's folder may be up to 64 characters:
C:\Program Files\SAK Utility (26) and a technician's desktop folder such as
C:\Users\Username\Desktop\SAK-Utility-0.9.4 (44; 46 for a ten-letter account name) fit, as do most
Downloads folders. A drive letter mapped onto the folder
(DefineDosDevice, as SUBST does) was tried to lift the limit and does not work: DISM's mount
service cannot see a letter defined in the caller's logon session ("RpcCommAddImage: the system
cannot find the path specified").

**Temporary files, and what Windows writes elsewhere.** Servicing takes its folder from this run's
folder in data\temp (app_paths::sessionTempDirectory) and refuses to start without one, so it never
uses the PC's own TEMP; every DISM call passes /LogPath into the servicing folder, so dism.log stays
there too. Two writes are Windows' own and cannot be redirected: the mounted image's registration
(HKLM\SOFTWARE\Microsoft\WIMMount\Mounted Images, removed at the unmount) and CBS's log
(C:\Windows\Logs\CBS\CBS.log).

**The one process that outlives its Job (coordinator decision 2026-11-17).** DISM /Mount-Image
starts wimserv.exe, which serves the mounted image until /Unmount-Image (found on testpc2: the
third live 26300 run failed its WinRE mount because the Job stopped wimserv after the 2-minute
helper wait). Servicing's /Mount-Image runs, and only they, let dism.exe's children leave the Job
(JOB_OBJECT_LIMIT_SILENT_BREAKAWAY_OK on that run's Job; dism.exe stays in it); every other
process-runner caller is unchanged. Every mount is discarded at the end of the run, on success,
failure and cancel. A crash can still leave a mount registered, so before servicing mounts
anything it reads DISM /Get-MountedWimInfo and discards the mounts below S.A.K.'s own data\temp,
saying so in the progress line and the completion summary; other programs' mounts are never
touched and /Cleanup-Mountpoints is never run. AGENTS.md and SECURITY_THREAT_MODEL.md record
the exception.

**Nothing left running after a crash.** aria2c and UUPMediaConverter run inside a kill-on-close
Windows Job held by their QProcess (`ContainedProcessJob`, shared with the iPerf3 server), so a
crash or kill of S.A.K. ends them too. Found on testpc2: QtTest's 5-minute watchdog stopped the live
test and left aria2c writing into the run folder; the long live runs now lift that watchdog.

**A converter disk left attached by a crash (coordinator decision 2026-11-17).** UUPMediaConverter
attaches a virtual disk (a VHD with no extension, data\temp\sak_uup_<id>\c\<number>) only for a
build of several editions, where it makes the editions beside the one asked for; a one-edition build
(-e) attaches none (measured on testpc2: a PROFESSIONAL build ran to the end with no disk attached),
so the stale-disk case arises only there. Found on testpc2: when S.A.K. is killed then, the Job ends the converter but the disk stays
attached, holds its file, and the next build failed ("Failed to remove stale conversion temp
directory ...: Windows error 32"). Now, at start (elevated) and again before a build converts,
S.A.K. lists the files behind the attached virtual disks (GetAllAttachedVirtualDiskPhysicalPaths,
which, measured on testpc2, names the backing files, not the disk devices) and detaches one only
when its file, opened and resolved through a handle with every link followed, is below this install's data\temp (a
case-blind compare that ends only at a separator), and the run that used it is gone: a file in a
run's own folder belongs to that run, whatever the records say (a live run's converter attaches its
disk itself, so there is a moment with a disk and no record); elsewhere every run whose
"<workspace>.vdisk" record names that workspace must be gone, and a workspace no run records
counts as gone (a build records it before the converter starts and drops it when the converter
ends). Also, every folder down to the file opens strictly and is held while the disk is detached,
the file is not a link, and Windows opens it as a VHD (VirtDisk refuses to open another kind of
disk as one). Each detach is logged with the file's path relative to data\temp. A disk backed anywhere else
(a VM's, another tool's, the person's own) is never touched. app_paths.cpp now calls
run_virtual_disks.cpp, so partition_manager_live_certifier, which compiles app_paths.cpp itself,
compiles run_virtual_disks.cpp too: that file is in the Partition Manager code digest, and the
final recertification covers it. Proved live on testpc2 (2026-11-17, the 64-character kit, a
two-edition 26300 build): run A's converter attached its VHD after 2.5 minutes
(sak_uup_86c6d6cef0ee\c\1794974860363, 20 GiB), run A was killed by its PID, the converter went with
its Job and the disk stayed attached with run A's record in its dead run folder; run B logged
"Detached a virtual disk an earlier S.A.K. run left attached, backed by
sak_uup_86c6d6cef0ee\c\1794974860363 in data\temp", and its own converter then attached a new disk
and finished (exit 0), with no disk left attached afterwards. Drills: stale_virtual_disks, 19 of
19 killed (each guard alone, the live-run-folder rule included); VirtDisk refuses to open an
attached VHDX as a VHD (error 1392, measured), so another kind of disk is never detached.

**One completion box.** The download dialogs close without a box of their own; the Image Flasher
shows one, with the path, the size and the offer to flash (both the Windows build and the boot
images had shown two).

**Ventoy drives.** "Add to a Ventoy drive" (`VentoyDriveWriter`): Ventoy for Windows comes through
the library, verified against Ventoy's sha256.txt, kept in `data\tools\ventoy`; each run unpacks it
into the run folder, records the SHA-256 of every file, and checks them all again right before
Ventoy2Disk starts by full path with that folder as its working directory. Ventoy2Disk gets the disk
number only after the same Get-Disk check every eraser makes (`target_disk`, moved out of
WindowsUSBCreator), again right before it starts, the system-drive block, the Yes/No erase
confirmation and then the typed word ERASE; it is never given /NOUSBCheck. A stick that already has
Ventoy is not erased: the image is added. The ISO is copied onto the Ventoy partition and read back
before it is named.

**Which file each published checksum describes (audit, coordinator 2026-11-18).** ChromeOS Flex's
entry checked Google's recovery-list SHA-1 against the unpacked .bin, and Google's value is the
SHA-1 of the .zip it serves (measured on testpc1: the zip's SHA-1 equals it, the .bin's does not),
so every good download was refused; the entry now checks the download before unpacking (new in
v0.9.4: v0.9.3 had no ChromeOS Flex entry). Every entry was audited for the same mistake: each
vendor's checksum file or listing names the file it describes, and the live column is the product
comparing that digest with that very file (a pass cannot happen if they differ). No other entry
checks a digest against the wrong file.

| Image | Vendor's checksum | It describes | S.A.K. checks | Live (2026-11-17/18) |
|---|---|---|---|---|
| ubuntu-desktop | SHA256 checksum file (mirrors.edge.kernel.org, releases.ubuntu.com) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| ubuntu-server | SHA256 checksum file (mirrors.edge.kernel.org, releases.ubuntu.com) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| kubuntu | SHA256 checksum file (cdimage.ubuntu.com, mirror.us.leaseweb.net) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| linuxmint-cinnamon | SHA256 checksum file (mirrors.edge.kernel.org, pub.linuxmint.io) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| fedora-workstation | SHA256 checksum file (dl.fedoraproject.org, mirrors.kernel.org) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| debian-live-gnome | SHA256 checksum file (cdimage.debian.org, mirrors.edge.kernel.org) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| debian-netinst | SHA256 checksum file (cdimage.debian.org, mirrors.edge.kernel.org) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| arch-linux | SHA256 checksum file (geo.mirror.pkgbuild.com, mirrors.edge.kernel.org) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the image | pass: digest matched |
| kali-linux | SHA256 checksum file (cdimage.kali.org, kali.download) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| tails | SHA256 in the vendor's release listing | the file downloaded (.img) | the downloaded file; OpenPGP signature over the image | pass: digest matched |
| opensuse-tumbleweed | SHA256 checksum file (download.opensuse.org, ftp.fau.de) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| opensuse-leap | SHA512 checksum file (download.opensuse.org, ftp.fau.de) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| popos-intel | SHA256 checksum file (iso.pop-os.org) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| popos-nvidia | SHA256 checksum file (iso.pop-os.org) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| zorin-core | SHA256 checksum file (distro.ibiblio.org, mirrors.edge.kernel.org) | the file downloaded (.iso) | the downloaded file | pass: digest matched |
| systemrescue | SHA256 checksum file (www.system-rescue.org) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the image | pass: digest matched |
| hirens-bootcd-pe | SHA256 in the vendor's release listing | the file downloaded (.iso) | the downloaded file | pass: digest matched |
| rescuezilla | SHA256 checksum file (github.com) | the file downloaded (.iso) | the downloaded file | pass: digest matched |
| drweb-livedisk | MD5 checksum file (cdn-download.drweb.com) | the file downloaded (.iso) | the downloaded file | pass: digest matched |
| clonezilla | SHA256 checksum file (clonezilla.org, free.nchc.org.tw) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| gparted-live | SHA256 checksum file (gparted.org) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| shredos | SHA1 checksum file (github.com) | the file downloaded (.img) | the downloaded file | pass: digest matched |
| memtest86plus | SHA256 checksum file (www.memtest.org) | the file downloaded (.iso.zip) | the downloaded archive, before unpacking | pass: digest matched |
| freedos | SHA256 checksum file (download.freedos.org, www.ibiblio.org) | the file downloaded (.zip) | the downloaded archive, before unpacking | pass: digest matched |
| ventoy | SHA256 checksum file (github.com) | the file downloaded (.iso) | the downloaded file | pass: digest matched |
| ventoy-windows | SHA256 checksum file (github.com) | the file downloaded (.zip) | the downloaded file | pass: digest matched |
| proxmox-ve | SHA256 checksum file (enterprise.proxmox.com) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched (2026-11-18, once Proxmox's hosts answered) |
| proxmox-backup-server | SHA256 checksum file (enterprise.proxmox.com) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched (2026-11-18, once Proxmox's hosts answered) |
| truenas-ce | SHA256 (bare) | the file downloaded (.iso) | the downloaded file; OpenPGP signature over the image | pass: digest matched |
| opnsense | SHA256 checksum file (mirror.ams1.nl.leaseweb.net, pkg.opnsense.org) | the file downloaded (.img.bz2) | the downloaded file; OpenPGP signature over the checksum | pass: digest matched |
| raspberrypi-os | SHA256 checksum file (beside the image) | the file downloaded (.img.xz) | the downloaded file; OpenPGP signature over the image | pass: digest matched |
| raspberrypi-os-lite | SHA256 checksum file (beside the image) | the file downloaded (.img.xz) | the downloaded file; OpenPGP signature over the image | pass: digest matched |
| chromeos-flex | SHA1 in the vendor's release listing | the file downloaded (.zip) | the downloaded archive, before unpacking | pass: digest matched (after the fix; before it, the .bin was refused) |

**Proof (2026-11-17/18).** Builds and tests ran on testpc1 (C:\l\l11, Release, Qt 6.12), the live
runs on testpc1 and testpc2; every test run was gated on BUILD EXIT 0 and executables newer than
the build's start, and every live kit on SHA-256 equal to the build's.
- Unit suites: the 21 L11 suites (test_config_manager among them) and the three AI suites that
  use process Jobs passed, 24 of 24, at the final code.
- Red drills: the L11 mutation catalogs ran on testpc1 with every mutant killed, each at its
  final code: 15 servicer and placement catalogs (44 mutants) at becd313b, and after the fixes of
  2026-11-17/18 stale_virtual_disks (19), mount_folder_hold (6), mount_folder_identity (5),
  ntfs_refusal (2), zipped_image_room (3), download_mismatch_message (2), dism_log_in_run_folder
  (2), mount_runs_and_stale_mounts (5) and servicing_helpers_and_mounts (4) (all 89 of the
  repository's catalogs validate). The drills found two test holes (a '..' file name and the fallback rule, both closed)
  and four mutants that crashed or did not compile (each fixed so it fails a test instead).
- Flash test on the disposable stick (USB DISK 3.0, 31042043904 bytes, pinned by model and size
  before every write), images downloaded through the library itself: Clonezilla 3.3.3-37, ShredOS
  2025.11 v0.43.1, Raspberry Pi OS Lite 2026-10-06 (.img.xz) and Ventoy LiveCD 1.1.18 each written
  raw with full verify and read back independently by SHA-256 (equal to the image's); Hiren's
  BootCD PE v1.0.8 added to the stick made a Ventoy drive (Ventoy for Windows 1.1.18 through the
  library), read back before naming. The flash test found that a file copied to a drive root was
  refused over a doubled separator (fixed, drilled).
- Boot: Hyper-V cannot pass a removable stick through, so the whole stick was copied into a VHDX
  (SHA-256 equal to the stick's over all 31042043904 bytes) and booted in a Gen 2 machine with
  Secure Boot off: Ventoy's menu listed the ISO, and with 4 GB (2 GB is too little for Hiren's RAM
  disk: 0xc0000017) Hiren's BootCD PE reached its Windows 11 desktop.
- Download library live (testpc1, 2026-11-17/18, scripts/run_image_catalog_live_suite.ps1, every
  entry through the product's resolver and pipeline): 33 of 33 downloaded and verified at their
  final catalog entries (the three moved pins, ChromeOS Flex after its checksum and size fixes, and
  Dr.Web once its CDN's .md5 caught up). Proxmox's hosts (enterprise.proxmox.com and
  download.proxmox.com) timed out most of the night of 2026-11-17/18; Proxmox VE passed at about
  01:10 and Proxmox Backup Server at 05:25, each in a window when they answered (Backup Server
  4.2-1, 1480032256 bytes, its SHA256SUMS signed by the Proxmox Trixie Release Key). Twice
  download.opensuse.org served a Tumbleweed or Leap image whose SHA-256 was not the published one,
  and the pipeline discarded it and took ftp.fau.de's: mirror failover proved on real bad bytes.
  test_image_catalog_freshness: no flags; its only failures were the two Proxmox listings.
- Windows ISO at the chosen build, at the depth limit (testpc2, 2026-11-18): the kit unpacked in a
  64-character folder, so every mount folder was exactly 80 characters (kMaxMountPathChars); a
  two-edition 26300.10066 build (Home and Pro) went to the end, UUP LIVE EXIT 0 in 266 minutes,
  report.json build_matches true, both images 10.0.26300 servicing build 10066, an 8.48 GB ISO.
  Six images were mounted, each in a new folder ("mounting at <kit>\data\temp\m07ab (80
  characters, limit 80)", then m62d4, m9614, mbae5, mb91d, mac46), and DISM /Get-MountedWimInfo
  was empty of servicing's mounts afterwards. The runs before it found two defects and the fix of
  each: DISM's log folder made only after the first DISM call (Error 3), and S.A.K.'s hold on the
  mount folder blocking DISM's unmount (0xc1420117), whose discard also recreates the folder with
  an unprotected DACL (so a folder is never used for a second mount). The live test's own report
  step left its read-only mount registered after a failed mount; it now always discards it.
- Windows ISO on a Windows 10 PC (testpc2, 2026-11-18): a throwaway Hyper-V Gen 2 VM, Windows 10
  Enterprise Evaluation 22H2 (19045, its own DISM 10.0.19041), 4 GB static RAM, 4 vCPU, Secure Boot,
  installed unattended from Microsoft's evaluation ISO (SHA-256 checked) and deleted afterwards; the
  kit (SHA-256 equal to the build's, at ecfaa106's code) unpacked at C:\SakL11\kit, so every mount
  folder was 29 characters. A one-edition 26300 build (Pro): S.A.K. logged "using the build's own
  DISM, build 26100" and serviced WinRE, install.wim and both boot.wim images with it; UUP LIVE EXIT
  0 in 213.8 minutes, report.json build_matches true, the image 10.0.26300 servicing build 10066, a
  7.80 GB ISO. The proof's read-only mount with Windows 10's own DISM succeeded and listed 146
  packages in image 1 (RollupFix 26100.10066 among them), and DISM /Get-MountedWimInfo was empty
  afterwards. That run reused the UUP set the first run had downloaded and converted; the first run,
  which did both, was still servicing Windows Setup's second image when the live test's own 5-hour
  wait ran out (300.6 minutes), and its cancel left no image mounted. So a slow PC can take more than
  5 hours for one edition. S.A.K. has no limit on a whole build, only on each step (each DISM call
  6 hours, kDismCallTimeoutMs; unpacking or mastering an ISO 1 hour); the live test now waits 12 hours.
  The longest single DISM call was install.wim's /Unmount-Image /Commit: 51 minutes in the second
  run (from servicing.log's timestamps; the cumulative update's /Add-Package took 48) and between 64
  and 85 minutes in the first (from the process's start and the next step's start), so a slow PC
  came within about 5 minutes of half the per-call limit, which was then 3 hours. On the integration
  branch (2026-11-18) the limit was raised to 6 hours (`kDismCallTimeoutMs` in
  `windows_image_servicer.h`, pinned by `aDismCallMayTakeSixHours`): it only guards against a DISM
  that hangs, and a PC with a slow hard disk could pass 3 hours.
- Evidence: E:\SAK-Utility-Test-Scratch\v094-downloads\ (disk identifiers only as SHA-256).

### Qt 6.11.3 for 0.10.0 (integration, `docs/WEB_HOST_PLAN.md` section 6)

Qt's WebEngine 6.12.0 does not load against qtbase 6.12.0 (exit 0xC0000139 before `main()`), so S.A.K.
builds on Qt 6.11.3, whose base and WebEngine match, until a matching 6.12.x ships; the 6.12 LTS line
resumes then. Qt had published no WebEngine for 6.12.1 when the switch was made (2026-11-22).

Re-checked 2026-12-08: download.qt.io now lists Qt WebEngine 6.12.1 for MSVC 2022 x64
(`extensions/qtwebengine/6121/61400/msvc2022_64`, version 6.12.1-0-202611261246, released 2026-11-26)
beside qtbase 6.12.1 (`desktop/qt6_6121`, 18-Nov-2026); neither has a 6.12.2 or later folder. Whether
that WebEngine loads against qtbase 6.12.1 (`test_web_engine_loadable`) is not tested yet. 0.10.0 stays
on 6.11.3 because its release proof was already under way; the move to 6.12.x is planned for 0.10.1.

### Windows N editions: the built-in browser needs the Media Feature Pack (0.10.0, W3)

DESIGN DECISION (coordinator, 2026-11-24): Qt WebEngine's core (Qt6WebEngineCore.dll) imports Media Foundation
(mf.dll, mfplat.dll, mfreadwrite.dll), which the N editions of Windows carry only with the Media Feature Pack. There
the web host cannot load, so the AI chat, the workflow canvas and the email preview are unavailable; it fails
closed and the rest of S.A.K. starts and works as before. The panels say why and what to do
(`web_host::kMediaFeaturePackReason`: install the Media Feature Pack from Settings > Apps > Optional features,
then restart S.A.K.), chosen by `webHostAvailability()` when one of those modules is missing from System32 after
the load failed (`test_web_host_policy::unavailableReason_namesTheMediaFeaturePack`).

### v0.9.4: a safety patch on v0.9.3 (2026-11-19/20)

Owner decision, 2026-11-19: v0.9.4 ships only two safety fixes that v0.9.3 users have, and everything else planned for
the next release moves to 0.10.0. Branch `v094-patch` from `main` f2c45ff9: SEC2's eleven commits (c7ff198a..8b24d32f,
item 15), APFSX's two cherry-picked from the integration branch (7f11e6a9 from 21efaf34, 60bbdc31 from 71baaf5a,
item 16), the version commit 6113a954, and 46eeefa0, which adapts the APFS fix to `main`: on the integration branch a
failed image commit's output was removed by L7's broader `ApfsScratchOutputScope`, which `main` does not have, so the
23 image sites now close through `flushImageOutputThenClose`, which removes an output whose flush failed (the raw and
in-place targets are never removed). Frozen at 46eeefa0, Partition Manager code digest
8d91925551ac28ca2372e06c8e39183e1f6be6451204c3bee1dc10ac9b7c784c.

**Gate (testpc2 and testpc1; no build or test on the workstation).**

- Build: a clean checkout of the branch from a bundle, Release, `/m:2`: BUILD EXIT 0, 0 warnings, every program written
  by the build (round 2 incremental, all 289 test programs deleted first and remade).
- T2 labels in a standard-user scheduled task in the console session: 334 of 335 passed, 2 skipped (startup budget,
  single instance). Round 1 (6113a954) failed `apfsWriter_imageOutputsFailClosedWhenTheirFlushFails` ("checkpoint left
  its output"), which 46eeefa0 fixes. Environment exception, accepted: `test_bandwidth_tester`
  `iperfServer_listensOnlyOnTheChosenAddress` binds the fixed port 52918, which testpc2 reserves in an excluded TCP
  port range (52851-52950, Hyper-V/WinNAT; `netsh int ipv4 show excludedportrange protocol=tcp`), so iperf3 cannot
  listen there; CI T2 43792306480 on f2c45ff9 passed it (2.89 s). A test that picks a free port is a 0.10.0 item.
- cert-tooling 8 of 8. The whole-tree static gates of ci.yml, 20 of 20, including lizard and error-message uniqueness.
- The must-run-elevated suites in the disposable VM sak-l10-win11 (own checkpoint, reverted and deleted): helper 3/3,
  FAT 10/10, raw partition writes 20/20, long script 3/3. Twice the PowerShell Direct session to the guest ended in the
  raw suite while another lane's build loaded testpc1; with the host idle it passed, and the diagnostics then showed
  no guest restart.
- Drills, 26, each mutant built, red on its own named test, restored byte for byte and green, the tree unchanged:
  SEC2's 22 (D1-D5, H1-H4, B1, U1, A1, AI1-AI3, R1-R3, K1, K2, P1, P1b) and APFS-a (the flush result ignored),
  APFS-b (snapshot create closed without the flush), APFS-c (an unflushed output kept) and HFS (the staged image's
  `Sync-SakFileToDisk` removed).
- clang-tidy: the naming gate passed (non-core 155/155 clean, core 175/175 healthy, 5,291 findings, 21 ratcheted
  clean TUs). Every check over the 14 changed TUs found 7 on changed lines, of checks `main` does not gate; 0.10.0
  items: `ai_mcp_session_pool.cpp:72` and `ai_provider_gateway.cpp:957` readability-trailing-comma,
  `ai_provider_registry.cpp:112` unchecked-container-access, `offline_deployment_worker.cpp:1408`
  redundant-lambda-parameter-list, and `partition_apfs_writer.cpp` misc-use-anonymous-namespace on the three static
  flush helpers.
- Secret scans: the regex and path scan clean; gitleaks over the branch's 2,298 commits and trufflehog on it clean; the
  pre-push hook passed in a single-branch clone of `v094-patch`.

**Recertification.** The full 30-row run at 46eeefa0 with `main`'s tooling, as c782f945's: the VM chain on the Mac's
Windows 11 rig (pre-round8; vhd 36 min, data 10, boot-uefi 21, boot-bios 103) and testpc2's device chain beside it
(ssd-device on the SAMSUNG MZVL2512HCJQ-00BH1, hdd-device and data-device on the Seagate Expansion Desk 8 TB; 29 min),
2026-11-20 02:52-05:43, every group exit 0; WritePins refused the WD SN730 boot disk first, and testpc2's W: (the
Samsung) was erased and remade in a coordinated window. Selection with the CredFile's deny names, as at c782f945
(coordinator ruling: the computer label TESTPC2 in `external.usb-removable` is not a serial or hardware ID, v0.9.3
accepted the same, and the step-client fix that drops it ships in 0.10.0): 12/12 and 18/18, NamedDevicesValidated,
the generated block unchanged. Evidence commit 9fc26bc8. Rig note: OpenSSH 10.2 on the workstation prints a
post-quantum warning for testpc2's sshd, which the rig parsed as JSON; `WarnWeakCrypto no` for `testpc2.ivettnet` in
the workstation's ssh config keeps it out.

**Release dry run (testpc2, no push, unsigned).** A clean checkout of the branch built (BUILD EXIT 0, 0 warnings),
then release.yml's build-job steps: runtime dependencies, stage (149 files, 177.7 MB), archive, the clean-package smoke,
the startup end-to-end smoke from the clean extract (console session), the checkout-unchanged check, the claim block
(current at 9fc26bc8), the packaged filesystem tool check (5 tools), the stable `SAK-Utility-Windows-x64.zip` alias with
its `SHA256SUMS.txt` line, and the publish job's asset checks (the alias byte-identical to the versioned zip; every
SHA256SUMS line, `sak_utility.exe`, `sak_elevated_helper.exe` and the zip, matches): all passed. The readiness gate passed
its secret scans (gitleaks and trufflehog at the release job's pinned versions), blocking patterns and PowerShell syntax,
and then refused the accessibility audit's program as older than HEAD's commit: the evidence commit 9fc26bc8 came
after that build, which a tag build cannot meet, so the rest of the gate runs in T3 on the tag. Run from a scheduled
task the same gate stopped at trufflehog, which passes from an ssh session (twice, 0 verified, 0 unverified), the
same scan; T3 runs it in the release job. Signing and its checks need the release environment on a tag. Found:
`tools/chocolatey/redirects/choco.exe.ignore` is 2 bytes (a CRLF) where the other four `.ignore` files are empty, as in
v0.9.3 (winget's archive scan flagged it); a 0.10.0 packaging item, since the file is under the digest.

**Release hygiene folded in.** CHANGELOG: v0.9.3's date (published 2026-11-15, not 2026-11-10); the repeat of check A
on signed bytes and the deleted `AZURE_CLIENT_SECRET` recorded above. Left for 0.10.0 because each changes code under
the digest: the `partition_manager_panel.h:356` comment, the rc.2 comments in `authenticode_signer.ps1:19-20` and
`test_verify_authenticode_signatures.ps1:19`, and the helper and writer icons.

**Still to do on the release bytes (the owner's push and tag).** T2 green on `dev` and on the PR and `main`; the
nightly on `main`; the T3 run on the tag (build, sign, verify, the readiness gate on the signed package, publish); check
A in the Windows 11 VM on the signed package; the CHANGELOG heading's date set to the day it is published.

### Open crash, data-loss and security items (must be empty to release)

1. Startup GUI freeze: FIXED locally 2026-10-24 (GUI block 5.8-10.8 s -> under 0.15 s on a
   2491-family machine; see `docs/GUI_STARTUP_FIELD_NOTES.md`). Still to prove on release bytes:
   the stock Windows 11 VM run and the package smoke.
2. FIXED 2026-10-30, dependency security updates (owner: every dependency on its latest stable
   release). Qt 6.10.3 -> 6.12.0 LTS (6.10 support ended 2026-10-07; 6.12 is supported to
   2031-09-30 and is the last Qt release for Windows 10); CMake now requires 6.12, and CI installs
   it through aqtinstall master at a pinned commit because the released 3.3.0 cannot read the
   6.11+ repository layout. zlib 1.3.1 -> 1.3.2 and liblzma 5.8.2 -> 5.8.4: `vcpkg.json` pins
   them through its builtin-baseline (vcpkg 2026.10.16) and configure installs them into the
   build tree, so local and CI builds link the same versions (CI had taken whatever its runner
   image's vcpkg shipped, local builds a January checkout). Chocolatey 2.7.2 -> 2.7.5 (2.7.4:
   security log4net 3.3.1 and 7-Zip 26.02; 2.7.5: 7-Zip 26.05), from the community nupkg whose
   SHA-512 matches the feed. The hfsprogs OpenSSL 3.6 runtime (end of life 2026-11-01) is gone
   -- `newfs_hfs` used it only for SHA-1 over volume-ID entropy, now a public-domain header in
   the S.A.K. patch (which also had malformed hunks and could not reproduce the build);
   `msys-crypto-3.dll` (5.4 MB) left the package, and `msys-2.0.dll` is 3.6.12. iPerf3 3.21 ->
   3.22 (esnet 3.22 notes: server use-after-free CVE-2026-101283, auth heap overflows
   CVE-2026-101276, DoS loop CVE-2026-102253; the app runs iperf3 as a server).
   Behind latest on purpose: MSVC stays on VS 2022 / v143 (Qt 6.12 lists MSVC 2022 as its
   supported x64 compiler; VS 2026 is v145); `cygwin1.dll` 3.6.10 ships inside the pinned
   upstream iperf3 build and moves with the next one; the gate tools run on Python 3.14 (CI
   resolves the newest 3.14 patch) because pre-commit's PyYAML has no Python 3.15 Windows wheel
   yet. CMake: CI configures with a pinned 4.4.5 instead of the runner image's 3.31. Owner decisions
   (2026-10-31): the patched UUPMediaConverter is rebuilt from upstream `main` 885f2e36 on .NET 10
   LTS (supported to 2028-11-14) with its patch in the repository
   (`scripts/build_uup_media_converter.ps1` reproduces it bit for bit;
   `tools/uup/uupmc/BUILD-NOTES.md`), replacing the .NET 8.0.23 build whose support ends
   2026-11-10. It reports 3.1.9.2 only because upstream never bumped that string; the old and new
   sources both contain release 3.1.9.3 (e0c4ce0). Its `libwim-15.dll` moves from the wimlib
   1.14.4 that ManagedWimLib 2.6.0 carries to wimlib's own 1.14.5 build, after a harness on the
   converter's `WimLibImaging` read, exported, updated and extracted a test WIM through it.
   aria2c 1.37.0 (still the latest aria2) is now built here from source
   (`scripts/build_aria2.ps1`, `tools/uup/aria2/BUILD-NOTES.md`) instead of shipping the 2023
   official build with zlib 1.3, c-ares 1.19.1, Expat 2.5.0, SQLite 3.43.1 and libssh2 1.11.0: it
   links zlib 1.3.2, c-ares 1.34.9, Expat 2.9.0, SQLite 3.54.1 and libssh2 1.11.1 (WinCNG)
   statically, keeps Windows TLS and the Windows certificate store, and imports only Windows DLLs;
   it verified a GitHub download and refused expired, wrong-host, self-signed and untrusted-root
   certificates. Owner decision 2026-10-31, accepted risk: keep shipping the `cdimage.exe`
   upstream carries (Microsoft's unsigned CDIMAGE 2.53m marked "For Microsoft internal use only",
   no license, so its redistribution terms are unclear; `THIRD_PARTY_LICENSES.md`) rather than
   depend on the Windows ADK's `oscdimg.exe`.
3. FIXED 2026-10-30: downloaded third-party binaries without a hash pin. iperf3 and
   smartmontools are pinned (the bundled smartctl.exe is byte-identical to the one in the
   pinned, SignPath-signed 7.5 installer), and `scripts/sign-exe.ps1` pins
   Microsoft.ArtifactSigning.Client 1.0.146 (successor of the unlisted Trusted Signing client)
   by its nuget.org SHA-512 and checks the dlib's Authenticode signature before signtool loads it.
4. Review briefs TRIAGED 2026-10-31 (`docs/review_briefs/TRIAGE_2026-10-31.md`): all 140
   findings in the 38 brief files checked against dev 0b501108. 106 fixed, 12 gone with the code
   they described, 4 not a bug, 1 needs a runtime check, 17 still open (2 HIGH: a UNC path with a
   space leaking into saved chat titles, and a custom "High Performance" plan chosen over the
   built-in one), plus 9 new defects the briefs missed (2 HIGH: AI command tools join their
   kill-on-close Job only after launch, and the redaction misses `access_token=`,
   `client_secret=`, `AWS_SECRET_ACCESS_KEY=` and JSON `Authorization`/`Cookie` keys).
   FIXED 2026-10-31 (build lane), each with a test and a drill; the triage's "Fixed" section maps
   every item to its commit: redaction and chat titles d3aad6dc (TITLE-2, CRED-1R/NEW-2, CRED-8),
   credential store 3900a0a0 (CRED-3 to CRED-7; the key file now gets a protected DACL), power
   action a1ba827f (POWER-2, 5 to 9), system report dd77a031 (SYSREP-8, 10, 11), AI command
   containment c2edaa8a (NEW-1: JOB_LIST launch, refused without a Job), command guard 913d5be8
   (NEW-3 to NEW-5), dispatcher and panel 9ad0e6d5 (NEW-6 to NEW-9). Remaining: PANEL-6 (116
   nonconforming member names in the AI panel) is naming debt, which the owner ruled is not a
   release requirement. MCPS-9 was settled on 2026-11-18 (lane L4c): test_ai_mcp_stdio_session and
   test_ai_mcp_session_pool ran whole from a clean package in a Windows 11 VM, plus the assistant
   E2E win32_mcp health_check through the gateway (assistantHealthCheckRunsThroughTheGateway). Found by the lane: NEW-10, the win32
   MCP server's own redaction list had the same compound-name gap. FIXED 2026-10-31 (second build
   lane) 4bda0e91: the redactor is its own library, sak_secret_redaction, which the AI layer and
   the win32 MCP server both link, so tool output reaching the model and anything the assistant
   persists go through one catalog; a JSON tool result is redacted as a tree. The GUARD-6
   residual over-block is kept as a design decision (22290db6: splitting at braces would let a
   loop-variable registry scan through), and the command-guard mutation catalog now runs in full
   (81f31c2e). Found and fixed on the way: NEW-11, a saved Wi-Fi passphrase that
   `netsh ... key=clear` prints as `Key Content` was not redacted (7115b623). The triage's
   "Second build lane" section has the detail.
5. Real defects found by the 2026-10-24 behavior audit:
   - FIXED (76ca7a52): `ProcessRunner` killed descendants still alive about 1 s after the root
     exited and marked the run failed, so NSIS uninstallers (which relaunch from %TEMP%) and
     Chocolatey installs were reported as failed. Runs take a child-process policy; the native
     uninstaller and Chocolatey install/uninstall/upgrade wait, bounded and cancellable, for the
     whole Job, and a family that outlives the wait is stopped and reported, never silently.
   - FIXED (4e47cf6c): a second uninstall within 24 h was refused because Windows' once-per-day
     restore-point limit was a failure. A restore point from the last 24 h is reused and named;
     the batch restore point is made off the GUI thread.
   - FIXED (550766d0): the AI session list went empty above 512 session folders. It now lists the
     512 most recently active and a retention policy keeps the newest 500 (AI package below).
   - FIXED (04109495): the default backup path stored BitLocker recovery keys on the volume they
     unlock. The panel asks for a destination each time and the action (in process and in the
     elevated helper) refuses a folder on a BitLocker volume whose key is in the backup.
   - FIXED (4f3af0fc): the iperf3 server ran outside any Job, so a crash leaked it and its inbound
     firewall rule. It runs in a kill-on-close Job; rule names carry the owner's process ID and a
     server start sweeps rules whose owner is gone. Under CTest (itself a Job) the test can check
     only that the server's QProcess holds its Job; OS-level membership is checked outside CTest.
   - FIXED (c4edbb04): the settings-screenshot action force-killed every Settings window,
     including the user's, ran tasklist per page and slept fixed times. It finds Settings by
     EnumWindows, waits for the window to answer, and closes (WM_CLOSE) only a window it opened.
6. FIXED 2026-10-25: defects the first T2 CI runs found, each reproducing in a fresh Git for
   Windows clone (default `core.autocrlf=true`), which is also how CI checks out and builds:
   - Built-in AI workflows and skills did not load from a CRLF checkout: `loadResourceFile`
     (`src/ai/ai_store_file_loader.cpp`) read in `QIODevice::Text` mode, which drops every CR,
     then required the bytes read to equal `QFile::size()`, so a CI-built release would have
     shipped with no built-in workflows or skills. It now reads binary; CRLF fixtures pin it
     (`test_ai_skill_store::store_loadsCrlfResource`,
     `test_ai_workflow_store::loadCrlfResourceWorkflow`).
   - `test_partition_manager_panel` matched source text containing `"\n"` against raw bytes;
     its source reads now fold CRLF (`sourceTextReadIgnoresLineEndings`).
   - `test_browser_bridge_security` searched the DACL's SDDL for the user's SID string, which
     SDDL writes as `LA` for the built-in Administrator (a hosted runner's account); it now
     compares the user ACE in SDDL's own form (`security_userTrusteeMatchesSddlAliases`).
7. Left open by the lifecycle package (2026-10-25), each with why:
   - FIXED (v0.9.4 lane L2, 8ce4de5d): the unbounded joins this item listed. Each has an owner, a
     bound, a cancel path and a test that shows the waiting thread no longer blocks without bound
     (the stuck task is checked to be still running when teardown or Cancel returns); each test was
     drilled red with its fix taken out, one at a time, each restored byte-exact (drills below).
     Two pieces of the lifecycle package's own pattern carry them, both reporting an overrun and
     containing it in `sak::ThreadCustody`, never terminating and never waiting without bound:
     - `ThreadCustody::retainFuture` (`thread_custody.h`), the QtConcurrent counterpart of
       `retain`: an owner going away while its pool task runs hands the task's state to custody,
       which destroys it on the application thread once the task returns. The task holds only raw
       pointers, so the last reference never drops on a pool thread
       (`test_worker_base::threadCustodyRetainsAPoolTaskUntilItFinishes`).
     - `sak::runHostedJob` (`hosted_job_thread.h`) replaces every stack-local `QThread` that
       hosted an event-driven job: the thread lives on the heap; a job past its budget, or
       canceled, is asked to stop, then its event loop is quit (which ends an event-driven job
       and deletes its objects); a thread still busy after that is retained with the job's state.
       Callbacks the caller handed the job run through a `HostedJobGate`, closed before an
       abandoned wait returns, so a job never re-enters the caller's code (one body sink writes
       to a stack-local file) (`test_hosted_job_thread`, seven cases).

     Per site, bound / cancel path / test:
     - `network_diagnostic_controller.cpp` operation threads (was ~238): each thread is
       `QThread::create` and owns its work, which holds the worker object it uses by shared
       ownership (the workers became `shared_ptr`); teardown releases every thread through
       `ThreadCustody::release` within one 5 s bound after `cancel()`.
       `teardownRetainsAStuckOperationInsteadOfBlocking`.
     - The LAN upload's stack thread (was ~1305): `runHostedJob`, budget = duration + connect
       timeout + 30 s, cancel = the upload's cancel flag, 5 s stop grace. The upload reports by
       posting to the application object and reaches the controller there through a `QPointer`,
       never through `this`. `lanTransferReportsToTheControllerThatStartedIt`,
       `destroyingTheControllerDuringALanTransferEndsItSafely`.
     - QuickActionController's completion join (`joinCurrentThread`): no wait at all. The run
       finishes at once and its thread is retired; the action's next run waits, queued and
       announced, for that thread to hand the action back, while other actions run; a thread not
       back within 10 s is reported and its action's runs are refused, with the reason, until it
       returns. An action whose `execute()` returns without a result now fails its run instead of
       holding the queue. `aRunThatLingersAfterReportingFinishesWithoutBlocking`,
       `aLingeringActionsNextRunWaitsForItToReturn`,
       `anActionThatDoesNotReturnIsRefusedInsteadOfAwaited`.
     - The AI panel's download, command and offline threads: `runHostedJob`. Download: 5 min
       deadline + 30 s, the call's token. Command: the request's own timeout + 30 s, the token;
       its output lines reach the panel only through the gate. Offline: no budget (a bundle takes
       as long as its packages), the token is the bound: the job polls it and cancels the worker,
       which has 30 s to end; its log lines go through the gate. Covered by the helper's tests;
       the panel's own suites (`test_ai_assistant_panel_tool_dispatch`,
       `test_ai_offline_downloader_tool_runner`) pass on it.
     - AppInstallationPanel's search futures: never waited for. A search runs on a run object it
       reaches by raw pointer; teardown sets the run's cancel flag, which now reaches choco
       (`ChocolateyManager::searchPackage` takes a cancel check), and hands a search still running
       to custody with the run and the manager. `teardownLeavesARunningSearchToCustody`. Found
       beside it: the install worker's destructor waited for its queue once the panel let go of
       it; the panel now cancels the queue and hands a queue still installing, with the worker,
       to custody (`AppInstallationWorker::queueTask`).
       `teardownLeavesARunningInstallQueueToCustody`.
     - DiagnosticController's scan futures: Cancel only asks (it is a button on the GUI thread);
       teardown hands a running scan, with its scanner (now shared and parentless), to custody.
       `cancelDoesNotWaitForAScanAndTeardownRetainsIt`.
     - `port_scanner` probe threads: `runHostedJob`, budget = connect + 2 x banner + 30 s; the
       scanner's cancel now ends a probe in flight at once. `cancelEndsAProbeInFlight`.
     - `network_transfer_runner`: `runHostedJob`, budget = the request's own deadline + 30 s, the
       caller's cancel check, 5 s grace; the cancel check, progress, size check and body sink run
       through the gate.
     - `advanced_search_controller`: it had no stack thread by the time this item was written;
       2e0d3a43 already released its worker through `releaseWorker` within its stop bound, and its
       one other thread is the network-path probe in `advanced_search_worker.cpp`, a detached
       thread with a bounded `wait_for` on the worker thread. Nothing to change.
     - Found by the same sweep and fixed the same way: the MCP HTTP client's stack thread
       (`ai_mcp_http_client.cpp`, `runHostedJob`); and five GUI-thread waits whose tasks never
       touched their owner, so the wait only froze the window -- `ThermalMonitor`'s destructor,
       `DriveScanner::stop()`, `LinuxISODownloader`'s destructor, the backup wizard's AppData page
       and File Explorer's Properties dialog (`teardownDoesNotWaitForAPollInFlight`,
       `stopDoesNotWaitForAScanInFlight`, `teardownDoesNotWaitForAHashInFlight`,
       `appDataPageTeardownDoesNotWaitForTheScan`, `propertiesCloseDoesNotWaitForItsCalculation`).
       On the v0.9.4 integration branch, L11's download library replaced `LinuxISODownloader`'s
       checksum hash: its destructor only sets its tasks' cancel flags and waits for nothing, so the
       hash future and `teardownDoesNotWaitForAHashInFlight` went with the old downloader.
   - Drills on testpc2 (each mutation built, its test run, the bytes restored in a finally):
     d01 an unbounded join in `joinOrRetain` (`aJobThatIgnoresStop...` red: the caller waited
     30 s for a stuck job); d02 the gate left open (`callerCodeIsNeverEntered...` red); d03
     retainFuture dropping its state (`threadCustodyRetainsAPoolTask...` red); d04 the controller's
     unbounded join (`teardownRetainsAStuckOperation...` red); d05 the LAN upload ignoring its
     cancel (`destroyingTheControllerDuringALanTransfer...` red); d06 the completion join put back
     (`aRunThatLingersAfterReporting...` red); d07 Cancel waiting for the scan
     (`cancelDoesNotWaitForAScan...` red); d08 the panel waiting for its search
     (`teardownLeavesARunningSearchToCustody` red); d09 the probe ignoring the scanner's cancel
     (`cancelEndsAProbeInFlight` red); d10-d14 each removed wait put back (`ThermalMonitor`,
     `DriveScanner::stop()`, `LinuxISODownloader`, the AppData page, Properties: each test red,
     the caller waited for the task in flight); d15 the install queue left unretained at teardown
     (`teardownLeavesARunningInstallQueueToCustody` red). All 15 restored byte-exact (SHA-256
     before and after the mutation), and the testpc2 tree hashed equal to the commit afterwards.
   - Tests run on testpc2 under the other lanes' builds (100% CPU, under 1 GB free). One full pass
     of the 31 affected suites: 31 of 31 green after the iPerf3 server tests stopped using ports
     inside testpc2's Hyper-V reserved range (52851-52950). Then the same 31 suites 20 times each
     (`ctest --repeat until-fail:20`, -j 3, normal priority, on the tree hashed equal to the commit):
     620 runs, 620 passed, 108 min. Every test run in L2 followed a build of BUILD EXIT 0 that
     linked the executables it ran (each build log lists the links; the 31 executables were
     linked 01:54-02:14 by the build that preceded the 20x run, which started 01:50), and every
     drill's build linked its target with no error, so no red or green here came from old bytes.
   - FIXED (v0.9.4 lane L2, 9d2364df): three more GUI-thread waits the sweep found
     (`scripts/check_blocking_patterns.ps1` lists every remaining one with its justification):
     - `EmailInspectorController`: Cancel, Close and its destructor waited for every background
       task (search, export, profile work, an MBOX attachment read). The parsers and workers are
       shared and parentless now and every task reaches them through raw pointers, never `this`.
       Cancel tells them to stop and returns; while a task is still returning the controller keeps
       its state, so new work stays refused, and settles at Idle when the last one returns. A Close
       asked for meanwhile happens then; opening a file is refused until it has. Teardown hands a
       running task, with the parsers and workers, to custody (`retainFuture`). The MBOX
       attachment read posts its answer to the application thread for a controller that still
       exists. Tests: `test_email_attachments_browser_dialog`
       (`controllerCancelAndTeardownDoNotWaitForATask`,
       `controllerSettlesAndClosesWhenACancelledTaskReturns`).
     - `OfflineDeploymentWorker`'s destructor waited for its operation (App Installation
       teardown). App Installation holds the worker shared now and hands a running operation
       (`operationFuture()`), with the worker, to custody, so the worker is destroyed only once the
       task has returned; the assistant's offline downloads create and destroy theirs on a hosted
       job thread. Test: `test_app_installation_panel`
       (`teardownLeavesARunningOfflineInstallToCustody`, a Thin Bundle install held in choco).
     - `WifiManagerPanel`'s destructor waited for the netsh call in flight of an "add to Windows
       profiles" install. The cancel flag is shared now; teardown sets it, so the install stops
       before its next profile, and hands a call still running, with the flag, to custody (each
       call has its own process timeout). Test: `test_wifi_manager_panel`
       (`teardownLeavesAStuckProfileInstallToCustody`, which also shows the second profile is never
       added).
     - Drills on testpc2, each restored byte-exact: d20 Cancel waiting for the tasks again (both
       controller tests red: Cancel, and Close through it, waited); d21 the destructor waiting
       again (`controllerCancelAndTeardownDoNotWaitForATask` red); d22 the Wi-Fi destructor
       waiting (`teardownLeavesAStuckProfileInstallToCustody` red); d23 the offline worker left out
       of custody (`teardownLeavesARunningOfflineInstallToCustody` red: its destructor waited).
       The nine suites these touch passed once, then the five that test them 20 times each (100
       runs, 100 passed).
   - Kept, each with its reason (`scripts/check_blocking_patterns.ps1` justifies every one):
     - Bounded rather than unbounded: `NetworkDiagnosticPanel`'s pending adapter commands (each
       with a process timeout) and `FlashCoordinator`'s destructor (one 1 MB decode after its
       cancel flag).
     - A decision, not L2's: `PartitionManagerController`'s destructor cancels, then joins its
       inventory, apply and check futures on purpose, so destructive disk work cannot go on after
       its panel is gone; that code is also under the Partition Manager certification digest.
     - Not on the GUI thread, kept: `OpenAIResponsesModelClient`'s stack thread (a subagent
       thread; quit after a bounded acquire, and its test seam starts that `QThread`), and
       `AiAsyncToolRunner`'s destructor, which `AiAssistantPanel::release` never reaches with work
       running.
   - FIXED (2d7de3b0): assistant app actions (`sak_app_action`) observe Stop and exit. Every
     async action and every quick action takes the caller's cancel route; see the AI package below.
   - FIXED (55492ced, 273e27f1, a99462a7): the AI tool handlers read the chat, access
     mode and cancel token through `this`. They run on a per-call context now (AI package below).
     Teardown still goes through `AiAssistantPanel::release`, which keeps the panel's long-lived
     services alive until the handlers drain.
   - FIXED (c507b338): a Stop during a `run_powershell` command left the run at Cancelling after
     the command finished; `onBrokerFinished`/`onRequestFinished` now settle a pending stop.
   - The exit prompt's per-panel registrations are covered by review, not by a test each; the
     registry, the prompt and the main window's use of it are tested.
8. FIXED 2026-10-31: Windows ISO builds could not finish. UUPMediaConverter starts
   `CDImage\cdimage.exe` beside itself to write the ISO (upstream `CDImageWrapper.cs`; a missing
   file makes `Process.Start` throw and the step return failure), but the bundle had it at
   `tools/uup/uupmc/CDImage/CDImage/cdimage.exe`, so by static reading every conversion failed
   at its last step. The converter also read a `Settings\Settings.ini` from before upstream PR
   #194, so six setup files were left off the media (`pnppropmig.dll`, `UnattendMgr.dll`,
   `WinSetupBoot.hiv/.sys`, `WinSetupMon.hiv/.sys`), while the current file sat unread in a
   nested `Settings\Settings\`. The layout is now the one the converter reads, and
   `scripts/bundle_uup_tools.ps1` (also run by the release workflow over the copied bundle) pins
   every file under `tools/uup` by SHA-256 and rejects any file it does not pin. Removed as
   unused under the 2026-10-24 ruling: `UUPDownload.exe` (nothing launches it; downloads use
   aria2c) and three .NET Framework `*.dll.config` binding-redirect files that .NET ignores (the
   converter runs its help and its failure paths without them). Still to prove: an elevated
   conversion of a real UUP set on the Windows 11 VM (VM smoke).
9. FIXED 2026-11-05, release blocker: a Windows install USB did not start a UEFI PC. The app wrote one NTFS partition
   and reported success, and UEFI firmware, which Windows 11 with Secure Boot needs, reads FAT32. It writes one FAT32
   partition and has Windows' DISM split a large install.wim into .swm parts, and its final check reads the result
   back (4505a84f, 6edd85d0). Built and read back on testpc1, and a byte-for-byte image of the stick started
   Windows Setup in a Hyper-V Generation 2 VM with Secure Boot, to its edition list; see UI review round 3 below.
10. FIXED (v0.9.4 lane L4, found 2026-11-16), F-L4-1: the AI credential store and the AI conversation store wrote
   and deleted in the data folder with `QSaveFile` and `QFile::remove` (`src/ai/ai_credential_store.cpp:318, :347,
   :551`; `src/ai/ai_conversation_store.cpp:467, :580, :1125, :1813, :1859`), against the 2026-11-11 ruling. The
   credential, conversation, run-state, human-gate and trace stores and the panel's report and resume-generation
   writes now hold their folder without following a link (anchored at the program's folder inside the data root)
   and write through `sak::no_follow` (`replaceFile`, `appendToFile`, `removeFile`, a staged key file). Junction
   canary tests per store; drills D1-D12 (D5, D10 and D11 rerun as D5b, D10b and D11b, whose first mutations did not
   compile) each went red when planted and green when restored, on testpc2.
11. FIXED (v0.9.4 lane L4, found 2026-11-16), F-L4-2: secret redaction (`src/ai/ai_secret_redaction.cpp`) had no
   pattern for xAI (`xai-`), Groq (`gsk_`), Fireworks (`fw_`) keys or JWTs outside an `Authorization` header, and
   could not redact a key with no prefix (Mistral, Azure). It now has those patterns and redacts, by exact value,
   every key the credential store loads or saves or the technician types. Tests per shape and for the value
   registry; drills D9-D12 as above.
12. FIXED (v0.9.4 lane L4, found 2026-11-16 while fixing F-L4-1), F-L4-3: about 40 writes in 29 files outside the
   AI layer used `QSaveFile` (or an exclusive `QFile`, or `QDir::mkpath`) at a path, in the data folder or in a
   folder the user picked: the actions' outputs, the reports, the email export and writers, File Management and
   file recovery, offline deployment and the package tools, the data-folder stores, the GUI exports, the profile
   sidecar and `sak_apfs_writer_cli`. Each now writes through `app_paths::holdFolder` / `stageFile` / `saveFile`
   (a folder held without following a link, a staged file published by a rename relative to it, flushed first);
   a file link at an output name is replaced, never written through, and a junction there refuses. Found on the
   way and fixed with it: the email text exports wrote every line end as CR CR LF. Only
   `src/win32mcp/browser_extension_installer.cpp` (lane L3's, fixed in L3 commit 384c9687) still names
   `QSaveFile`. Junction-canary tests per site (except the ones item 14 lists) and the file-link cases in CI's
   elevated step; on testpc2 (snapshot cb31d900) the build passed and the drills went red when planted and green
   when restored, except F19 and F34, green honestly (Qt 6 counts a dangling junction as there; dangling file-link
   cases follow) and S3, whose mutant was void and is redone as S3b on the next snapshot
   (`docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md` section 9a). Commits 077342f5..1c62270c; the MCP Job cap is 2b1b7465.
   The 0.10.0 integration dry run (U2) found one site back on `QSaveFile`: lane L7's import rework had moved the
   APFS import's publish out of `sak_apfs_writer_cli` into `src/core/partition_apfs_import.cpp`, so L4's change to
   the CLI no longer reached it. Lane APFSNF moved it onto `app_paths::stageFile` (published by name only once the
   copy is whole) and its scratch images into a new folder in the run folder held through `app_paths::holdFolder`,
   deleted with `no_follow::removeFile` and `removeTree`; junction-canary, file-link and failed-copy tests in
   `test_partition_manager_core` (`apfsImport_*`), each guard drilled.
13. FIXED (v0.9.4 lane L4, found 2026-11-16), F-L4-4: `src/ai/ai_store_file_loader.cpp` carried a second no-follow
   implementation of its own (pin, write, copy, handle-verified loads) beside `sak::no_follow`. Its write half now
   uses `HeldDirectory`, `StagedFile` and `copyFileInto` under `app_paths::holdFolder`, its read half no_follow's
   handle helpers. Found with it: the old loader refused every AI store write and load on FAT32 and exFAT (the
   reparse-tag query fails there); `test_fat_volumes` now runs the AI stores on real FAT32 and exFAT volumes (CI's
   elevated FAT step). Taken with it: lane L11's drive-root fix (c049b810) and a SUBST-drive test, which showed the
   test hardware guard misreading a drive's root directory as the volume (fixed in the guard, not the product).
   Commit 6f3130ba; drills L01-L17 and R01 on testpc2, the FAT drill in a throwaway Windows 11 VM (clean 16 of 16,
   mutant red in the conversation store's FAT cases).
14. FIXED (v0.9.4 lane L4, found 2026-11-17 while fixing F-L4-3), F-L4-5: folder creates, deletes and renames at a
   path still followed a link (`QDir::mkpath`, `QFile::remove`, `QFile::rename`) in the system report and
   screenshot actions, the email export (its output folder too: `mkpath` made folders inside a junction's target
   before the held open refused) and File Management. Every folder is now made through `app_paths::holdFolder`; a
   local delete holds the folder and removes by handle, a rename is `no_follow::moveTo`, a folder delete holds its
   parent and uses `no_follow::removeTree` (whose header now states that it guards the tree and the path, and the
   caller holds the parent), replacing the file's own walker. Also closed under this item (coordinator, for
   v0.9.4): every site F-L4-3 moved now has its own junction test, the four GUI exports through the smallest
   seam (the write half takes the path), the vulnerability cache and `sak_apfs_writer_cli` too. Commit 2d162e93
   (the two test fixes found on the way: 7e25a72f); drills G01-G11 (no G05: the sidecar folder's old `mkpath`
   could make nothing through a link), V01-V02, N01, U01-U02, C01, W01, A01c-A02c, F19c, F34c, S3b, all red then
   green. Not in it: `src/win32mcp/browser_extension_installer.cpp` (lane L3, 384c9687).
15. FIXED (v0.9.4 lane SEC2, found 2026-11-17 by lane L4's audit), containment checks a junction passed: Qt 6's
   `QFileInfo::canonicalFilePath` (and `canonicalPath`) resolve a symbolic link but not a directory junction, so
   every "the real path stays under this root" check built on them let a junction through. Measured on testpc1 with
   Qt 6.12.0. The fix is one helper, `sak::no_follow::pathWithinRoot`, which resolves through a handle. Sites,
   attacker preconditions, the fix and the proof are in "v0.9.4 lane SEC2: containment checks a junction passed"
   below.
16. FIXED (v0.9.4 lane APFSX, found 2026-11-18 from intermittent APFS writer test failures on testpc2), data loss:
   every APFS image-only commit and image build closed its output without a flush, and the next commit copies it
   with copyFileSparse, which copies only the ranges FSCTL_QUERY_ALLOCATED_RANGES lists. Under disk load NTFS could
   list a run without its newest 64 KiB unit, so the copy held zeros there: a metadata block failed its checksum in
   the next commit, a file-data block would have lost its bytes silently. The generated HFS+ format, repair and
   file-change scripts had the same fault in their staged-image write-back. Both shipped in v0.9.3. Fixes: every
   image output goes through the checked durable flush and a failed flush fails the commit with no output
   (`apfsWriter_imageOutputsFailClosedWhenTheirFlushFails`, all 23 paths); the HFS+ write-back runs
   `Sync-SakFileToDisk` before listing ranges (`generatedScripts_stagedImageIsFlushedBeforeItsRangesAreListed`).
   Evidence (a byte-for-byte replica of the copy reproduced it, 15 of 24,500 copies; with the flush 0 of 22,500) in
   `docs/APFS_HFS_FIELD_NOTES.md`.

### v0.9.4 lane SEC2: containment checks a junction passed (2026-11-17)

**The finding.** Lane L4's audit found that several checks prove a path stays inside a root by comparing
`QFileInfo::canonicalFilePath` strings, and that Qt 6 does not resolve a directory junction there. Measured on testpc1
with a probe linked against the Qt the app builds with (`qVersion()` 6.12.0, the same `Qt6Core.dll`), on a root
holding a junction `jdir` and a directory symbolic link `dlink`, both to a sibling folder `outside`, and a file
symbolic link `flink.txt` to a file there:

| Path | `canonicalFilePath` | Where it really is (`GetFinalPathNameByHandleW`) | Old check |
|---|---|---|---|
| `root/jdir/f.txt` (junction in a folder above) | `root/jdir/f.txt` | `outside\f.txt` | passed |
| `root/jdir/sub/g.txt` | `root/jdir/sub/g.txt` | `outside\sub\g.txt` | passed |
| `root/jdir` (junction as the name) | `root/jdir` | `outside` | passed |
| `root/flink.txt` (file symbolic link) | `outside/target.txt` | `outside\target.txt` | refused |
| `root/dlink/f.txt` (directory symbolic link above) | `outside/f.txt` | `outside\f.txt` | refused |
| `root/dlink` | `outside` | `outside` | refused |

`QDir::canonicalPath` returns `root/jdir` for the junction too, and `QFileInfo::isSymLink` is false for a junction
(`isJunction` is true only for the junction itself). Creating a junction needs no privilege: any account that can
create a folder somewhere can make that folder a junction to anywhere.

**The fix.** One helper in `sak::no_follow` (`include/sak/no_follow_fs.h`): `resolvedPath` opens the path following
every link and names it with `finalPathOfHandle`; `pathIsSameOrBelow` compares two such paths without case, `/` and
`\` alike, on a separator boundary, a drive root included; `pathWithinRoot(path, root)` resolves both and compares,
and fails closed when either cannot be opened. A root that is itself reached through a junction or symbolic link
resolves too, so S.A.K. unpacked into a junctioned folder works. The three copies of "a bundled executable is a real
file inside the tools root" (offline deployment's choco, the UUP tools, the Windows USB creator's 7-Zip) now call
one check, `BundledToolsManager::isTrustedToolFile`, built on it.

**Sites, attacker precondition, and what the fix leaves.** "Elevated hold" is v0.9.3's security brief 4c: an
elevated S.A.K. (Run as Administrator, or the elevated helper) verifies at its start that no folder of its program
tree except `data` is a link, and holds every folder and program file there without delete sharing until it exits,
so a folder that existed at that start cannot be renamed, replaced or removed during the run.

| Site | Who can plant the junction | v0.9.3 exposure | Fix | Check-to-use gap left |
|---|---|---|---|---|
| `offline_deployment_worker.cpp` `resolveChocoExecutable` (choco runs with S.A.K.'s rights, administrator when elevated) | An account that can create a folder inside `<S.A.K.>\tools`: nobody but administrators under Program Files; on a portable copy, whoever the folder's ACL lets create folders (on NTFS, a folder made under `C:\` inherits Modify for Authenticated Users); FAT32 and exFAT hold no junctions | Low. An elevated run refuses a junction present at its start and holds `tools\chocolatey` for the run, so only a `tools\chocolatey` absent at the start (a trimmed package) could be planted. Such an account could also replace the files themselves, and that is the elevated hold's job, not this check's | `isTrustedToolFile`; round 2: `no_follow::holdFileWithinRoot` right before the start | Closed (round 2): choco.exe is held from a check on the held handle until choco has started (`on_started`), and started by the real path the hold names |
| `uup_iso_builder.cpp` `isTrustedBundledExe` (aria2c, UUPMediaConverter; the converter runs elevated) | Same as choco, under `tools\uup` | Low, same reasoning | `isTrustedToolFile`; round 2: held across each `start()` | Closed (round 2): each tool is held from the check until its `QProcess::start` has returned (the process exists), and started by its real path |
| `windows_usb_creator_extract.cpp` `isSafeBundledExecutable` (7-Zip, elevated) | An account that can create a folder under the app folder | Low, same reasoning | `isTrustedToolFile`; round 2: held across the runs | Closed (round 2): 7z.exe is held while the label is read, again for every run of an extraction, and for the install-image check, each started by its real path |
| `ai_provider_registry.cpp` `commandWithinAppDir` (stdio MCP server command, runs with the user's rights) | Same as choco, anywhere under the app folder | Low to medium: an unelevated run has no hold, so another account that can create a folder in a shared portable copy could make the person's S.A.K. start its program as that person | `no_follow::pathWithinRoot`; round 2: the registry publishes `command_root`, the gateway passes it as the request's `trusted_root` (and refuses a plan without one), and the session holds the command against it | Closed (round 2): the session holds the command file from a check against `trusted_root` until the server has started, and starts it by its real path |
| `user_profile_backup_worker.cpp` `parentWithinCanonicalRoot` and the root pins (elevated backup reads) | The profile's owner, a standard user, in their own profile | Medium: a selected folder of two or more segments (application data such as `AppData/Roaming/<program>`) under a folder the owner turned into a junction was read through it, so an elevated backup copied another user's or a system folder's files into the backup. Writes already went through `sak::no_follow` | Roots pinned as `resolvedPath`; each entry's parent resolved and compared with `pathIsSameOrBelow` | Per entry, check then read by name; a swap between them is still followed for that one read. Follow-up for lane L12 (it reworks this walk): see below |
| `file_recovery_engine.cpp` `destinationIsSeparate` (destination on the source volume; destination in the image's folder) | Whoever can make the chosen destination folder, normally the technician by mistake | Low (data safety, not privilege): recovered files could land on the volume being recovered, overwriting what was still recoverable | Both sides `resolvedPath`; `samePath` | A one-time check before restoring |
| `partition_export_containment.h` `pathWithinRoot` (APFS, ext and HFS+ export to a folder; also MboxWriter) | An account that can write in the export folder the technician chose, together with a foreign volume naming that folder | Medium for an elevated export into a folder another account can write: a junction pre-planted where the exporter makes a directory sent new files (CREATE_NEW, never overwriting) wherever the junction pointed | Both sides resolved per check (`no_follow::pathWithinRoot`); a root reached through a junction works | Check, then open by name for each file; an ancestor swapped in between is followed. Follow-up for lane L12: see below |

**How the hold closes the gap (round 2).** `no_follow::holdFile` opens the executable following links with
`GENERIC_READ` and sharing reading only (an open without data access takes no part in sharing, so it would keep
nobody out). While it is open, writing, renaming, deleting or replacing the file is refused, and so is renaming any
folder above it, while Windows can still start a program from it. `holdFileWithinRoot` checks the held handle's own
final path against the resolved root, and the program is started by that path, so a link that is retargeted after the
check is never followed. Tests: `heldFileRefusesRenameDeleteAndReplace`, `heldFileRefusesWriters`,
`heldFileWithinRootChecksTheHeldFile`, `heldFileStillStartsAProgram`, and for the assistant
`openRefusesACommandOutsideItsTrustedRoot`, `openStartsACommandInsideItsTrustedRoot`,
`stdioStatusPublishesItsCommandRoot`, `callWin32McpWithoutCommandRootFailsClosed`. The choco, UUP and USB call sites
take their root from the running program's folder and have no seam of their own; each is the drilled helper called on
the line before the start.

**Follow-ups for lane L12 (coordinator, 2026-11-17: L12 reworks the backup walk on the integration branch).**

- Backup reads (`user_profile_backup_worker.cpp`, `copyDirectory` and the per-entry copy): hold the source profile
  root with `no_follow::HeldDirectory::open(profile)` (or `openAnchor` when the profile is reached through a
  junction the technician chose) once per user, descend each selected folder with `HeldDirectory::descend(relative,
  false)` and each subfolder with `child(name, false)`, so a link anywhere refuses and no folder on the way can be
  swapped while held. Open each file to copy in its held folder without following a link (no_follow's internal
  `openNoFollow` on `folder.filePath(name)`, exposed as a read counterpart of `createNewFile`, checked with
  `entryKindOfHandle`), and copy from that handle, not by name. `parentWithinCanonicalRoot` then has nothing left to catch and goes. Test: plant a junction in
  place of a folder between enumeration and copy (a hook between the two), expect the entry refused and nothing read.
- Export writes (`partition_export_containment.h` `writeFile`, and each reader's `exportDirectory`): hold the export
  root once (`HeldDirectory::open(root)`), make each directory with `HeldDirectory::descend(relative, true)`, which
  creates every component checked and refuses a link, and write each file with `no_follow::createNewFile(folder,
  name, false)` (CREATE_NEW, no link followed) instead of `QFile::open(NewOnly)` by path. `pathWithinRoot` then has
  nothing left to catch. Test: a junction pre-planted where the export makes a directory refuses that directory and
  writes nothing through it (the round-1 test plants it before the export; a planted-mid-export case needs a hook).

MboxWriter writes each mailbox directly in the chosen folder, so no folder sits between the root and the file; it
was safe before and behaves the same.

**Proof (testpc2, `W:\sec2`, the lane's snapshot of this change on f2c45ff9).** Full build BUILD EXIT 0 (62.5 min,
`/m:2`, every test program and `sak_utility.exe` written after the build started). The ten test programs the change
reaches (`test_no_follow_fs`, `test_bundled_tools_manager`, `test_windows_usb_creator`, `test_ai_provider_registry`,
`test_user_profile_backup_worker`, `test_partition_manager_core`, `test_offline_deployment_worker`,
`test_uup_iso_builder`, `test_mbox_writer`, `test_image_flasher_panel`): 10 of 10 passed, and each of the 16 new
junction tests printed PASS, none SKIP. T2's labels from the ssh session: 323 of 335; the 12 failures are the eight
that fail from an elevated ssh session (session 0) on f2c45ff9 itself, `test_bandwidth_tester` and
`test_stress_test_worker` (also failing in lane L4's T2 on testpc2), and two timeouts under load
(`test_partition_manager_core`, 600 s limit, and `test_fuzz_apfs_reader`, 75 s), which passed when run alone (361 s
and 41 s). Drills, one per guard, each mutant built (exit 0, fresh binary), red on the expected test, restored byte
for byte and touched: D1 `resolvedPath` returns the lexical path; D2 no separator boundary; D3 root not resolved; D4
case-sensitive compare; D5 the name itself not followed; B1 `isTrustedToolFile` on the old canonical comparison; U1
the USB check's old body; A1 the AI registry's old comparison; R1 the restore destination via `canonicalFilePath`; R2
the image folder via `canonicalPath`; K1 the backup's entry parent via `canonicalFilePath`; K2 the backup's root pin
via `canonicalFilePath`; P1 and P1b the export guard's old body. All red. The choco and UUP call sites have no test
seam of their own (both take their root from the running program's folder); they are one call to
`isTrustedToolFile`, which B1 drills.

**Proof, round 2 (testpc2, the lane's second snapshot).** Build BUILD EXIT 0 (37.3 min, incremental from round
1's tree; all 16 binaries checked written after the build started). The 13 test programs the change reaches (round
1's ten plus `test_ai_mcp_stdio_session`, `test_ai_provider_gateway` and `test_ai_mcp_session_pool`): 13 of 13 passed,
and each of the 9 new tests printed PASS: the four hold tests, the assistant's four, and
`fileRecoveryEngine_aRawSourceRefusesItsVolumeUnderAnotherLetter`, which maps a free drive letter onto the temporary
folder with `DefineDosDeviceW` so the destination is spelled on another letter while really on the raw source's
volume. T2's labels: 326 of 335; the nine failures are the eight that fail from an elevated ssh session on f2c45ff9
itself and `test_bandwidth_tester`. Drills, each mutant built (exit 0, fresh binary), red on the expected test,
restored byte for byte and touched: H1 the hold shares delete; H2 it shares write; H3 it opens without data access
(so it takes no part in sharing); H4 it skips the root check; AI1 the session ignores `trusted_root`; AI2 the registry
publishes no `command_root`; AI3 the gateway accepts a plan without one; R3 the raw branch's destination via
`canonicalFilePath`. All red; the restored tree rebuilt (exit 0, fresh) and passed, with a clean `git status`.

**The rest of the audit, re-checked** (every `canonicalFilePath` and `canonicalPath` in `src/` and `include/` at
f2c45ff9; `std::filesystem::canonical` and `weakly_canonical` resolve through a handle in MSVC's library and are not
part of this):

- Agreed safe: `ai_conversation_store.cpp:1472` (case-only rename identity, not containment);
  `app_mutating_actions.cpp:708` and `:4213` (`pathReparseUnsafe`, ancestors included, runs first);
  `leftover_cleanup_guard.h:627` (same); `uninstall_worker.cpp:112` (a junction can only reach a local volume and
  the screen admits any local path; the program comes from a registry value its user can set anyway);
  `advanced_uninstall_panel.cpp:1397` (opens a folder in Explorer, not containment); the APFS and HFS+ writer CLIs
  (file-id identity backs the comparison); `mbox_writer.cpp:572` (above); the three partition readers' root lines
  (the shared guard now resolves the root itself).
- Safe, but the check itself does not do what it says: `user_profile_restore_worker.cpp:154` and `:553` are the same
  pattern as the backup's and miss a junction; the restore's writes go through held folders that refuse one, so the
  check is dead weight rather than a hole. `leftover_scanner.cpp:352` refuses `isSymLink()`, which is false for a
  junction in Qt 6, and its comment says canonicalFilePath resolves a junction in a parent, which it does not; the
  deletion it feeds is refused under a junction by the cleanup guard. Both are worth moving onto the helper.
- Lane L4's branch only (not at f2c45ff9): `ai_mcp_session_pool.cpp:119` picks the process cap by comparing the
  command with S.A.K.'s own path; a junction spelling of S.A.K. would get the external cap of 16 instead of 1. Not
  containment.

### v0.9.4 lane L3: browser bridge protocol 2 from chrome-control-mcp (2026-11-16)

S.A.K.'s browser bridge and chrome-control-mcp began as the same code (chrome-control-mcp 1.0.0 was cut
from S.A.K. on 2026-08-20). chrome-control-mcp went on to 1.15.0; S.A.K. stayed on bridge protocol 1, which
acts on whatever tab is active: a technician clicking another tab silently redirected the assistant's next
action. This lane brings S.A.K. up to chrome-control-mcp 1.15.0 as a two-way merge.

From chrome-control-mcp: protocol 2 (the relay offers the running servers, `bridge_offers` /
`attach_session`, version fields, the extension reloading itself when it is behind), tab binding (every
command names or resolves to a tab the session holds; refs belong to their tab; a tab that closed or that
another session holds is refused by name; `goneTabIds` drop a gone tab's refs), several Chrome profiles,
and the tools `browser_find`, `browser_fill_form`, `browser_release`, `browser_clipboard` (the session's
own clipboard), `browser_console`, `browser_network`, `browser_upload` (no file dialog),
`browser_record_start` / `browser_record_stop`, the `changes` report on every action, `snapshot: true`,
`if_changed`, and the toolbar switch that stops every session. The C++ (`src/win32mcp/browser_*`,
`windows_process_identity`, `browser_uploads`) and the extension (`background.js`, `offscreen.*`,
`options.*`) are chrome-control-mcp's, Windows branch only (no `*_posix.cpp`, no platform conditionals),
rebranded; its tests are ported (C++: bridge, pipe, relay, security, contract, uploads, views, process
identity; node: pure, tabs, multisession, clipboard, uploads, recording, session, transport, versions,
offscreen, profiles).

Kept from S.A.K. (and re-applied where chrome-control-mcp lacked it): the pipe server checks its peer
before it reads a byte, and refuses a hello over 4 KiB from its length prefix; the extension's
`Number()` trap fixes (a focus with no `window_id`, a download with `timeout_ms: null`) and the
group colour checked before tabs are grouped; output redaction through the shared
`sak_secret_redaction` on every browser result; the confirmation gate (page content never grants
permission). Left out: chrome-control-mcp's install layout and updater, its `%LOCALAPPDATA%`
rendezvous, its environment knobs (output folder, upload roots and cap), the account email
(`identity.email`) its extension read to name a profile.

Defect found and fixed on the way: the assistant's gateway runs each win32 tool in a server process
chosen by its profile, so `browser_snapshot` ran in the read-only process and `browser_click` in the
interactive one -- two browser sessions, and the click could not use the snapshot's refs (protocol 1
hid this by letting only one server's bridge be reached at a time). Every browser bridge tool now runs
in one process, the browser host (`AiProviderGateway::isWin32BrowserBridgeTool`, profile `browser`,
`SAK_WIN32_MCP_BROWSER_HOST`), with one fixed timeout so the pool keys it as one process; the
confirmation decision is unchanged. Other server processes publish no bridge.

Portable rule: the update manifest and host manifest moved from `%LOCALAPPDATA%\SAK` to
`data\browser_extension`, and the rendezvous records to `data\browser_bridge`, all written and removed
without following a link. The registry exceptions (the native-messaging host key and the
ExtensionInstallForcelist value) and why they cannot move are in `docs/SECURITY_THREAT_MODEL.md`
("Browser control"); install and uninstall remove what 0.9.3 and older left in `%LOCALAPPDATA%\SAK`. The
Chrome Web Store would remove the policy value but needs the owner's developer account: noted, not
taken.

Live end-to-end harness: `tests/e2e/` (an isolated Chrome for Testing, the fixture server, an MCP client,
and `user_interference_e2e.mjs`: the technician opens a tab, clicks another tab mid-task and opens a
window while the assistant works; a closed tab and another session's tab are refused; the toolbar switch
stops every session). It runs only on testpc1 or testpc2 (`tests/e2e/run_live_e2e.ps1` refuses any other
PC) and is not a CTest test. Chrome for Testing 157 ignores `--load-extension`, so the harness loads the
extension over the DevTools pipe (`Extensions.loadUnpacked`); the first live run also found the extension's
`options.html` and `offscreen.html` missing from the tree, because `.gitignore` ignored every `*.html` (now
excepted for `browser/extension/`). Run on testpc2 (2026-11-17) against this branch's sak_utility.exe: 12 of 12
checks passed; with the extension's tab binding broken on purpose, three checks went red (the named tab after
the session opened another, the closed tab, the other session's tab) and the restore was clean. Two later runs
on a testpc2 at 100% CPU from other lanes' builds stopped on a 45 s client timeout during an input command on
a background tab; the client now allows 120 s, and the bridge's own deadlines still end a command whose
browser stopped answering. Rerun on testpc2 (2026-11-17, CPU at 68% from other lanes, the job at task
priority 4) with the 120 s client and the sak_utility.exe the freshness-proven build below linked: 13 of 13
checks passed, and the native-host registration was put back afterwards. The fixture server and the browser's
DevTools port are chosen by the system (port 0), so testpc2's reserved Hyper-V port range cannot collide.

CTest on testpc2 (2026-11-17, every suite the lane touches: the bridge, pipe, relay, security, contract,
uploads, views and process-identity suites, native messaging, the win32 MCP server, the gateway, the prompt
assembler, the panel's tool dispatch, the installer and all twelve node suites): 26 of 27 passed; the one red
is `test_pack_extension`, for the stale CRX below. The run came after BUILD EXIT 0 from a build that relinked
all 15 programs it used (each was deleted first, `sak_script_types` built first), on source identical to
this branch's code.

Red drills (the guard broken, its test red; restored, green), on testpc2 on 2026-11-17. Each C++ drill
counted only after BUILD EXIT 0, with its test program relinked by that build:
- Extension (node suites): the tab binding, a held tab that closed, another session's tab, the toolbar
  stop switch, and the update check before a self-reload.
- Server: a ref used on another tab (`browser_contract`), a gone tab's refs dropped (`browser_bridge`),
  redaction of every browser result (`win32_mcp_dispatch`, relay suite).
- Pipe: the peer checked before the hello is read; the 4 KiB hello cap.
- Gateway: every bridge tool sent to the browser host; the browser host's redaction switch.
- Portable writes: the rendezvous folder opened without following a link; the installer's data folder
  likewise; the 0.9.3 `%LOCALAPPDATA%\SAK` files removed on uninstall.
All 10 C++ and gateway drills went red and came back green, with each file byte-identical after its
restore.

The signed CRX was re-signed for protocol 2 (0.4.0, 84604f29) and `test_pack_extension` went green
(27 of 27 on testpc2). Then, the same day, S.A.K.'s own extension retired (owner ruling, 2026-11-17:
one extension for both apps):

- **Retired:** `browser/extension/`, `browser/dist/sak_browser_control.crx`,
  `browser/pack-extension.ps1`, `test_pack_extension`, the twelve extension node suites and their
  harness (`extension_harness.mjs`, `browser_model.mjs`). The suites' cases live in
  chrome-control-mcp's own node suites. S.A.K. no longer refers to a signing key; the owner's key
  file under `%LOCALAPPDATA%\SAK\keys` is his and was left where it is.
- **Replaced by** chrome-control-mcp's Chrome Web Store extension, `mbkacllnbffbadcajpkkpelifdkfgcbd`,
  which serves S.A.K. through its own native host (`com.sak.browsercontrol`, the name S.A.K. always
  registered) beside chrome-control-mcp's. Chrome installs and updates it from the store.
- **The release ships** `browser-extension\`: that extension unpacked, for the manual fallback,
  vendored in `browser/shared-extension` from a pinned chrome-control-mcp commit with the store's
  public key as its manifest `key` (so it gets the store id) and pinned by SHA-256 in
  `browser/shared-extension.lock.json`. The build verifies and stages it
  (`sak_stage_browser_extension`, `cmake/verify_shared_extension.cmake`); `test_shared_extension`
  holds the lock, the derived id, one version with `kBrowserExtensionVersion`, no private key and
  no `update_url`; the stager and the package smoke check require the folder and refuse any
  `.pem`, `.p12` or `.pfx` in the package. The signing catalog and the Authenticode check cover
  `.exe` and `.dll` only, so the folder's `.js`, `.json`, `.html`, `.png` and `.svg` need nothing
  from either. The vendored folder is excluded from S.A.K.'s lizard and ASCII gates and from the
  whitespace fixers, like the other vendored trees: its gates are chrome-control-mcp's, and the build
  refuses any byte that is not the locked one.

Why the store: on testpc2 (Windows 11 Pro joined to no domain, no Entra ID, no device management),
Chrome 157 marked S.A.K.'s own file-based force-install `[BLOCKED]` ("This computer is not detected as
enterprise managed so policy can only automatically install extensions hosted on the Chrome
Webstore"), and so did Edge 157: the one-click install of 0.9.3 never worked on such a PC. The same PC
with the store entry (`mbkacllnbffbadcajpkkpelifdkfgcbd;https://clients2.google.com/service/update2/crx`
in the user's ExtensionInstallForcelist, a clean profile): chrome://policy showed it applied (Status
OK), and Chrome installed the published chrome-control-mcp extension and was running it 4 s after
start (2026-11-17). Edge 157, given the same id in its own policy key, marked it `[BLOCKED]` and
installed nothing, so Edge gets the manual install only (an Edge Add-ons listing would change that:
see `browser_extension_installer.h`).

What S.A.K. does now (`BrowserExtensionInstaller`, `describeBrowserControl`, the Browser Control
section):
- Turn on registers the host (Chrome's key and Edge's) and writes the store entry, unless a Chrome
  profile already holds the extension (Chrome Control MCP's, or one loaded by hand): then it writes
  no policy, so Turn off never takes away a copy it did not install. The retired extension's entries
  are removed on the way.
- The status reads, without asking the browser, the setup, the copies in each Chrome and Edge
  profile's preferences, the machine's Chrome policy, and the relay's sighting
  (`data\browser_bridge\extension_seen.json`, refreshed once a minute while a port stays open), and
  says: off; waiting for a Chrome restart; Chrome closed; connected (at 1.16.0 or newer); an older
  extension, with Update; two copies in Chrome, and which to remove; an organization's policy in the
  way; or a manual install under way. The panel re-reads it every 5 s while it waits on the browser.
- Install manually (the fallback, and Edge's own button): registers the host with no policy, opens
  the `browser-extension` folder, puts its path on the clipboard, opens the browser's Extensions page
  and shows the three steps, until the relay hears from the copy.

Proof on testpc2 (2026-11-17, evening), every C++ result after BUILD EXIT 0 from a build that relinked
all 16 programs it used (each deleted first, `sak_script_types` built first) and staged a
`browser-extension\` folder byte-identical to `browser/shared-extension`:
- Suites (19, the lane's set including `test_shared_extension`, `test_register_native_host`,
  `test_stage_portable_release` and `test_run_lizard_js_baseline`): 19 of 19 passed (CTest exit 0),
  on the build of source 435189d3, all 16 programs relinked by it; and again 19 of 19 on the
  committed tree fef6da7d (BUILD EXIT 0, all 16 relinked, the staged folder equal to the vendored
  one) after two test-only edits for cppcheck and the ASCII gate.
- Red drills, each red with its guard broken and green restored, the file byte-identical after:
  the retired extension's entry removed, a copy Chrome already holds reused, an organization's
  machine policy detected, the host letting in only the store id, Edge's host registration, the
  sighting's freshness, two copies told apart, the stale-click guard, the sighting removed on Turn
  off, the vendored folder tampered with, the version out of step, the rendezvous and installer
  folders not following a link, the 0.9.3 files removed, and a relay started by Edge accepted.
- Live: user interference with the shared extension, 14 of 14 checks; S.A.K. and a released
  Chrome Control MCP 1.15.0 at once through one extension (its zip checked against the release's
  SHA256SUMS), 9 of 9 -- each app's tab list leaves out the other's tab, each is refused the
  other's tab, each clipboard is its own, the toolbar switch stops both and both come back; Edge
  157 with the folder loaded unpacked, 4 of 4 -- S.A.K.'s bridge attaches, works on a page, and
  reports the extension seen at the version it needs.
- chrome-control-mcp `sak-host` 073d94d on testpc2: npm ci, prettier, eslint and every node suite
  pass, and its 11 isolation drills (the tab list filter, the cross-host refusal, findTab, replies on
  their own port, the email to chrome-control only, the missing S.A.K. host quiet, offers per host,
  host-qualified server ids, the switch stopping both, the colour check, the window id) each went
  red and came back green.
- On the way: the first run had 18 of 19 (the MCP server suite asked for the retired gate's
  field) and the stale-click drill stayed green when broken (the click it guarded opened only the
  Extensions page, which the test did not watch); both tests were fixed, and the figures above are
  the rerun. A drill whose test printed no result counts as not run, never as a result.

**Review fixes (lane L3b, 2026-11-17).** An independent review of chrome-control-mcp `sak-host`
found the second host's isolation incomplete. Each finding was checked against the code and held;
each fix has a test that failed before it, and a drill (guard broken, test red; restored, green):

- H1: an unrenamed signed-in profile's name IS its account email, and S.A.K. was told that name
  (attach, profileState, the tab and window listings). S.A.K. now gets the user's name for the
  profile, else the generated one; a test searches every frame S.A.K.'s port carries for the email.
- H2: one host could close a window holding the other's tabs, and windows holding only the other's
  tabs were listed. Such windows are left out; a window holding a tab any other session drives is
  not closed.
- M1: group/ungroup with no indices acted on the active tab with no lease check (and an index
  naming another session's tab was not checked either); both are refused.
- M2 (the coordinator's design): the extension reaches `com.sak.browsercontrol` only while
  `chrome.storage.managed` holds `sakHostEnabled: true` (`managed_schema.json`; no new permission:
  `storage` covers it). That policy lives under `Software\Policies`, which only administrators can
  write. Checked on testpc2: `HKCU\Software\Policies` and `HKLM\SOFTWARE\Policies` are owned by
  SYSTEM, with full control for SYSTEM and Administrators and read only for the user; a process
  with Technician's standard token (scripts/invoke_unelevated.ps1: Medium integrity, Administrators
  deny-only) was refused creating the policy key under HKCU and HKLM (Chrome's and Edge's),
  setting a value on `HKCU\Software\Policies`, opening it to take ownership, change its permissions
  or delete it, and renaming it (RegRenameKey, error 5). Chrome 157, Chrome for Testing 157 (which
  reads `Software\Policies\Google\Chrome for Testing`, not Chrome's key) and Edge 157 handed the
  value to an extension with the store id and a managed_schema, loaded unpacked, on this PC that no
  organization manages (`chrome://policy`: Platform, Current user, Mandatory, OK). A running
  browser reads it when it rereads its policy: within 17 s when the value was written in its first
  seconds, not within two minutes when written a minute later (Chrome for Testing), and at once on
  `chrome://policy`'s Reload; so Turn on asks for a Chrome restart. Chrome 157 applied 3rdparty policy the
  same way to an extension it force-installed from the Chrome Web Store (uBlock Origin Lite: OK).
  S.A.K. writes the value (Chrome's key and Edge's) whenever it turns browser control on --
  including when it reuses a copy Chrome already has and for the manual install -- and removes it,
  and the policy keys it leaves empty, on Turn off. Both need S.A.K. running as administrator
  (sak_utility.exe is asInvoker), which the installer checks before it changes anything: refused,
  it says so and writes or removes nothing. The panel asks through the usual elevation gate first.
- M3: chrome-control-mcp's CHROME_WEB_STORE.md (single purpose, nativeMessaging, storage,
  identity.email, data usage, and draft dashboard answers for the owner), PRIVACY.md, SECURITY.md,
  CHANGELOG, the release notes and the manifest's description now describe S.A.K. Utility as a
  second local program that an administrator turns on.
- M4: `browser_cookies` and `browser_permission` for a site the other host holds a tab on (its
  host, a domain above or below it) are refused; PRIVACY.md and SECURITY.md say plainly that the
  profile's cookies and site settings are otherwise shared.
- L1: listings count and number only the tabs a session may see; window tab counts leave the
  other's tabs out. L2: a tab id the other host holds gets, word for word, the error an id naming no
  tab gets. L3: the reload for a newer-protocol server waits until no session of either host is
  using the extension. L4: "Failed to start native messaging host" counts as the optional host
  missing, and an idle S.A.K. relay is retried silently up to ten minutes apart. L5: a relay's
  server id containing ":" is ignored.
- T1, T2: the tests above, both ways for every command that names a tab, an index or a window.
  The review's "every reply goes back on its port cannot fail" did not hold: broadcasting replies
  to every port turns that test red (the drill `cc_reply_own_port`).

What remains, stated in both repos' security docs: once on, the host's registration is still the
user's to change, as every user-level native host's is.

Proof (testpc2, 2026-11-17/18):
- chrome-control-mcp `sak-host` b1baeb5 (W:\l3\cc, the repo's own tools): npm ci, prettier (nothing
  to change), `format:check`, eslint and `test:js` exit 0; its 40 isolation drills -- the earlier lane's
  11, re-pointed where the code moved, and 29 for these fixes -- each went red and came back green,
  every file as checked out afterwards. One first try, `l3_protocol_reload_waits` removing only the
  first in-use check, stayed green: the second check (made after storage answers) caught it. The
  drill now disables both, and a new test and drill cover the second alone.
- S.A.K. (the working tree of 09a4a6b9 plus these docs): BUILD EXIT 0 (`sak_script_types` first),
  all 16 programs relinked by that build, the staged `browser-extension\` equal to the vendored
  folder; the 19 suites 19 of 19 (CTest exit 0). The 10 new drills (host policy value, Edge's key,
  refusal stops turn-on, its words, rights checked first on turn-off, refusal stops turn-off, value
  removed, only empty keys pruned, state needs the policy, the panel's administrator gate) and the
  earlier 22 each went red and came back green, the file as checked out after (on 6b57bba7-bbcdcee3;
  the later commits changed two next-step texts, the live test and a comment only).
- Live, with the build above: user interference 13 of 13; the policy gate 5 of 5 (without the policy
  no S.A.K. host process and no session though the host is registered and its server runs; written
  and reloaded from `chrome://policy`, S.A.K. attaches and works on a page; removed and reloaded,
  its session ends in 10 s); S.A.K. and a released Chrome Control MCP 1.15.0 at once, 9 of 9; Edge
  157 with the manual install, 4 of 4. Afterwards no Chrome, Chrome for Testing or Edge policy key
  was left (none existed before).
- Found on the way: a running Chrome does not notice a policy value written to the registry until
  it rereads its policy (the first policy gate run failed for it); Turn on, Finish setup and the
  manual install now ask for a Chrome restart. And a wide string in the panel test with single
  backslashes failed testpc2's build (C4129); that build's tests were not run.

**Re-review fixes (lane L3c, 2026-11-18).** A second independent review of chrome-control-mcp
`sak-host` (073d94d..b1baeb5) confirmed L3b's fixes and found the cookie check still open. Each
finding was checked against the code and held; each fix has a test that fails on b1baeb5's extension
(its exact bytes under the new tests: 9 of 42 tests failed, every one this round changed or added
except the startup-window test, which covers a gap, not a defect) and a drill:

- M4 (must): `browser_cookies` compared only the url's host with the other host's tab hosts (same,
  above, below). A sibling is none of those, but a parent domain's cookies are sent to both: with
  S.A.K. on mail.google.com, Chrome Control MCP's get for accounts.google.com returned
  `.google.com`'s HttpOnly sign-in cookies, and a remove of `SID` would have signed S.A.K. out. Now a
  get leaves out every cookie whose domain is one of the other host's tab hosts or a domain above it
  and says how many (`withheld`); a remove or set is refused when a cookie of that name for the url
  is such a cookie (the extension's only cookie calls are getAll, remove and set; there is no
  `chrome.cookies.get`). One trailing dot comes off host names and cookie domains alike
  (`mail.google.com.` got past the old check), and a loading tab is read at its url and its
  pendingUrl (about:blank hid it). Tests: a sibling get, a sibling remove and set, a parent and a
  child (the existing test, now with set), a trailing dot on the url, the tab and a cookie's domain,
  and a loading tab, both ways.
- L2 (must): `findTab` answered `{exists:false}` for the other host's tab and
  `{exists:false, held:false}` for no tab. Both get the same reply; the test compares the whole
  reply. (S.A.K.'s and chrome-control's servers read only `exists`.)
- A new extension worker that found the policy off (removed while no worker ran, so no change event
  comes) restored S.A.K.'s parked tabs and hid them from Chrome Control MCP for up to ten minutes;
  and an off event was skipped when the worker already believed the policy off. Holdings of a host
  whose policy is off are stood down once the policy and the saved holdings are both read, and on
  every off event.
- `endSession` never set `session.ended`, so a command still running when its session ended (the
  toolbar pause, the policy removed) held, grouped and attached the debugger to a tab afterwards.
  The session is marked ended first; `holdTab` and `ensureAttached` refuse an ended session.
- The cookie check read `tab.url || tab.pendingUrl` (above). The docs said the email is "never
  given to S.A.K." / "in no field"; a tab title can carry it. Both repos' docs now say the
  profile's identity (its account email) is never given, and that a title is page content.
- A test holds `storage.managed.get` unanswered while tab events, the alarm and a toolbar click
  fire: S.A.K.'s host is not asked for until the policy is read (drill: the policy defaulting on).
- Notes, documented (no code change): the re-pointable registration while on (already stated);
  what a session can still infer (no active tab shown where the other app holds it, an empty
  listing for a front window of only its tabs); a moved or deleted portable folder waited for up
  to six hours unless the toolbar button is turned off and on or Chrome restarts.

Proof (testpc2, 2026-11-18):
- chrome-control-mcp `sak-host` 676a10c (9b1cf6f the fixes and tests, 676a10c docs; the tree
  verified as a snapshot, then committed: the same tree id): npm ci, prettier (nothing to change),
  `format:check`, eslint and `test:js` exit 0; 53 drills -- L3b's 40, four re-pointed where the code
  moved, and 13 new (the sibling get filter, the cookie domain match, the remove/set check, the
  trailing dot, the pending url, findTab's shape, the fresh worker's stand-down, the parked loop, the
  already-off event, endSession's mark, holdTab's and ensureAttached's refusals, the policy's
  default) -- each went red and came back green, the file as checked out after. The clone has no
  pre-commit hooks installed; its `.pre-commit-config.yaml` was run over both commits and passed
  (prettier and eslint on testpc2).
- S.A.K. 80617c76 (the build re-vendored from 676a10c, verified as snapshot 486ed9d9: the same
  tree): SCRIPT TYPES EXIT 0, BUILD EXIT 0, all 16 programs relinked by that build (02:18-02:20, after
  its 02:16 start), the staged `browser-extension\` equal to the vendored folder; the 19 suites 19 of
  19 (CTEST EXIT 0). The drills on the vendored folder -- options.js tampered, background.js tampered
  (new), the version out of step -- each went red (`test_shared_extension`) and came back green, the
  file as checked out after.
- Live, with that build (sak_utility.exe 02:18:16; the vendored and staged background.js both the
  lock's hash): the policy gate 5 of 5 and S.A.K. with a released Chrome Control MCP 1.15.0 at once,
  9 of 9. The browser policy keys afterwards were as before (`HKCU\Software\Policies\Google` empty,
  no Chrome, Chrome for Testing or Edge key under HKCU or HKLM), and so were the native-host
  registrations.
- Found on the way: none in the product. A stray run of L3b's drill generator rewrote its catalog in
  the scratchpad with the same bytes (its output depends only on its own table; the hash matched
  testpc2's copy), and L3b's `state.ps1` process listing fails on an unescaped regex
  (`l3c_procs.ps1` lists them instead).

INCOMPLETE before release: the vendored build is chrome-control-mcp `sak-host` 676a10c (1.16.0), not
yet reviewed, merged or published; the store item is still 1.15.0, which has no S.A.K. host. Until
1.16.0 is published, a store install gives Chrome an extension that never connects to S.A.K. Before
the release: re-vendor from the published 1.16.0 commit (`browser/vendor-shared-extension.ps1
-Source <checkout> -Commit <sha>`) and re-run `test_shared_extension`.

### Fixed by the lifecycle package (2026-10-25)

- ProcessRunner's unproved Job cleanup is report + contain (the run fails with the diagnostic,
  the process and armed Job go to `sak::ContainedProcessQuarantine`) instead of qFatal.
  `~WindowsProcessJob` logs and closes (kill-on-close) on live members or a failed query; the
  installed-launch-hook and CreateProcess-modifier checks stay fatal as programming-error
  invariants. bc578b0c
- Worker teardown never terminates: `sak::ThreadCustody`, `WorkerBase::release` and
  `sak::WorkerPtr` retain an overrunning worker (signals severed) until it finishes. The
  unbounded GUI waits in the profile backup/restore workers, QuickActionController teardown and
  the Image Flasher USB thread are gone, and the assistant's uninstall/cleanup drivers lost their
  `terminate()`. A running worker destroyed directly past its bound is the remaining invariant.
  2e0d3a43
- AI panel: in-flight Win32 MCP calls are cancellable (Job terminate, prompt return), the async
  tool work holds the dispatcher and MCP pool by shared ownership, and teardown with live work is
  report + contain through `AiAssistantPanel::release` instead of a 30 s freeze and qFatal.
  f5ff2283
- Closing the window or Run as Admin with work running asks first ("<operation> is running.
  Cancel it and exit?"), then cancels cooperatively with progress and proceeds once it has
  stopped (`sak::RunningOperations`, `sak::RunningWorkExitGuard`). e0a5b3ef

### Network defects from L5's live run on v0.9.3 (v0.9.4 lane L2, 2026-11-16)

Found by L5 on the v0.9.3 bytes on a disposable second adapter; fixed in 483a8dce.

1. FIXED: a disabled adapter left the adapter list, so the panel could not enable it again.
   Windows' address list (GetAdaptersAddresses) holds only adapters with an IP stack. The scan now
   also reads the adapter list (Get-NetAdapter, by its numeric State 3 and InterfaceAdminStatus 2,
   never the localized status text) and lists each disabled adapter as Disabled, with Enable
   offered; a failed query is said and the enabled adapters are still listed.
   `network.list_adapters` carries `disabled`. Tests: `test_network_adapter_inspector`
   (`disabledAdaptersAreReadFromTheAdapterList`, `aDisabledAdapterAlreadyListedIsNotListedTwice`,
   `aScanListsADisabledAdapterSoItCanBeEnabled`, the last with a faked Get-NetAdapter answer).
2. FIXED: Enable DHCP from a static setup left no default gateway until the lease was renewed.
   `enableAdapterDhcp` switches, renews the lease, waits up to 15 s for an address and a gateway
   and reads back address, gateway and DNS; without a lease it says "DHCP enabled, waiting for an
   address". The panel's Enable DHCP and the assistant's `set_adapter_dhcp` use it. Tests:
   `test_network_adapter_admin` (`enableDhcp_renewsAndReadsBackTheLease`,
   `enableDhcp_saysItIsWaitingWhenNoLeaseComes`, with recorded netsh and ipconfig calls and a fake
   read-back). Restore Settings from a DHCP backup takes the same switch now (renew, wait, read
   back), and the whole restore runs off the GUI thread: its netsh calls used to run there, and
   with the renew it would have waited there for a lease. It runs on a worker thread with a
   manager of its own and reports through the controller's guarded reporter (9d2364df). Tests:
   `test_network_adapter_admin` (`restoreFromADhcpBackupRenewsTheLease`) and
   `test_network_diagnostic_controller` (`restoreSettingsRunsOffTheGuiThread`, a netsh call held
   until the test lets it go). Drills on testpc2, each restored byte-exact: d24 the restore run on
   the calling thread again (`restoreSettingsRunsOffTheGuiThread` red), d25 the DHCP restore back
   to the plain switch (`restoreFromADhcpBackupRenewsTheLease` red: no renew). The four network suites then passed
   20 times each (80 runs, 80 passed).
3. FIXED: the iPerf3 server panel showed nothing for a test it served: the one-off server's JSON
   report was never read. It is parsed when the server exits (client address, what this PC
   received and sent, the duration) and shown under the server row ("Last test served: ...") and
   in the Log. Tests: `test_bandwidth_tester` (`parseIperfServer_readsWhatTheServerMeasured`,
   `parseIperfServer_refusesAReportOfNoTest`, and `iperfServer_reportsTheTestItServed`, a real
   loopback test).
4. FIXED: Set Static IP cleared the adapter's DNS servers: a static address drops the servers a
   DHCP lease gave, and the dialog had no DNS field. The dialog now shows the adapter's current DNS
   servers, keeps them unless changed, sets them as static servers after the address
   (`setAdapterStaticIpv4Setup`), and reads the adapter back. The assistant's
   `set_adapter_static_ip` keeps the current servers when it is given none. Tests:
   `test_network_adapter_admin` (`staticSetup_keepsTheDnsServersItIsGiven`,
   `staticSetup_withNoDnsServersLeavesDnsAlone`).

Drills on testpc2 (the same runner as item 7): d16 the disabled-adapter merge taken out
(`aScanListsADisabledAdapterSoItCanBeEnabled` red); d17 the renew and wait taken out (both
`enableDhcp_*` tests red: the message claimed a plain switch); d18 the server report left unread
(`iperfServer_reportsTheTestItServed` red); d19 the DNS servers dropped from the static setup
(`staticSetup_keepsTheDnsServersItIsGiven` red). All four restored byte-exact.

Live re-check (2026-11-17, lane L2), on the Mac's Windows 11 VM restored to `pre-round8` with a
second NAT adapter added for the run, "Ethernet 2" (the VM is driven over VirtualBox guestcontrol and
its first adapter, never touched, read the same before and after). L2's own build was installed from
a portable package staged from it (`stage_portable_release.ps1`, `create_release_archive.ps1`; ZIP
SHA-256 7A96A297...60978E9, verified in the guest). Each action ran through the app's window (L5's
capture flows) and was read back through Windows; evidence and the app's log under
`E:\SAK-Utility-Test-Scratch\v094-live\l2-recheck\`:
- 1: Disable from the panel, then the adapter stayed listed and Enable on it worked: Windows read
  it Disabled/Down, then Up with its lease (address, gateway 10.0.3.2) back.
- 4: Set Static IP (10.0.3.50/24, gateway 10.0.3.2, the DNS field left as the dialog showed it):
  Windows read a manual address, DHCP off, and the same DNS server as before, now as a static
  NameServer. v0.9.3 left none.
- 2: Enable DHCP from that static setup: read back at once, DHCP on, the leased address and the
  default gateway 10.0.3.2 present (v0.9.3: no gateway until the lease was renewed by hand). The
  app's log has "DHCP enabled on: Ethernet 2" six seconds after the confirmation, the renew and
  wait included.
- 3 (the served iPerf3 test) is covered by the real loopback test, not re-run on the VM.
The VM was then powered off, restored to `pre-round8` (which removes the second adapter: `nic2`
reads `none`) and the claim removed.

### AI package (2026-10-25, owner-approved)

Done:

- No live token-count POSTs: the context readout shows the last response's input-token usage;
  `countInputTokens` and the 700 ms typing timer are gone. 1d4574d8
- Least-privilege default access mode (Chat and Research). No access mode is persisted, so there
  is no saved preference to honour. 1d4574d8
- Generate System Report runs as a read-only assistant action (no approval or lease):
  `QuickAction::isReadOnly`. dd4802a5
- Tool circuit breaker is per chat session, in memory: the 24 h ledger file, its pinned-handle
  file I/O, its three file hooks and the persistence-only tests are gone; a new or opened chat
  resets it (`resetToolHealthForSession`). An old `ai/tool_health_ledger.json` left in a data
  folder is no longer read. 6a0a9e8a
- Execution broker: one single-shot deadline timer armed with the remaining timeout replaces the
  200 ms re-armed poll. Pooled MCP servers (the full-access Win32 MCP child included) are closed
  after 5 minutes unused (`kAiMcpSessionIdleReap`): a single-shot reap armed after each
  provider-gateway call runs off the GUI thread, skips in-flight calls, and hands a session whose
  cleanup cannot be proved to `sak::ContainedProcessQuarantine` (no qFatal, admissions not
  blocked). c7402083
- Trace streams: nothing in the tree read or exported `trace.jsonl` or `turn_replay.jsonl` (only
  the manual QA runbook mentioned them; it now points at the activity log), so they are no longer
  written. `activity.jsonl` is the one AI audit stream. 7bedf152
- Transcript view: appending a message, expanding one and changing the activity line touch only
  that row; only a loaded transcript is rendered in one pass. Starting a new chat now clears the
  old bubbles at once (they used to stay until the next message). c97c0c3d
- Session picker: each manifest records `has_prompt` (set when a user prompt is appended; a
  legacy manifest is answered from its transcript once and the flag written back), the picker
  lists manifests only on the thread pool, and the listing loads the 512 most recently active
  folders (`kAiSessionListLimit`; up to 65,536 enumerated) instead of failing above 512.
  Retention (documented default `kAiSessionRetentionCount` = 500): starting a chat deletes
  store-created session folders beyond the newest 500 -- at most 8 per start
  (`kAiSessionPrunePerStartLimit`, least recently active first, so a store far over the limit
  never freezes the window) -- never the current one and never a folder the store did not
  create. 550766d0
- The accessibility audit builds the real AI panel; the constructor's audit early return is gone.
  2f451519
- A Stop during a PowerShell command settles to Cancelled when the command ends. c507b338
- `app_run_action` retired (item 8, owner-delegated decision). SUPERAntiSpyware's Win32
  desktop-control recipe is dropped with no AI-layer replacement. Microsoft Defender quick scan,
  full scan and signature update are registry actions (`action.microsoft_defender_*`,
  `MicrosoftDefenderAction`): MpCmdRun.exe comes from the platform folder Defender registers
  (`HKLM\SOFTWARE\Microsoft\Windows Defender\InstallLocation`), accepted only as a version folder
  under `ProgramData\Microsoft\Windows Defender\Platform` or as `Program Files\Windows
  Defender`, and the actions elevate through the quick-action elevated-helper route
  (`QuickActionController::startElevated` -> `sak_elevated_helper` tasks). Exit 0 is
  clean (scan) or up to date (update); a scan's exit 2 is "threats need attention or scan
  errors", never clean; any other code is a failure with its value. A cancelled or timed-out scan
  is also cancelled in the Defender service (`MpCmdRun -Scan -Cancel`). Bounds: 2 h quick, 4 h
  full, 30 min update. SFC (`action.verify_system_files`) has one 60-minute bound: each SFC/DISM
  step is cut to what is left, and the registry thunk waits each quick action's own declared
  bound (`QuickAction::executionTimeoutMs`) instead of a generic 30 minutes. The gateway, tool
  runner, policy, tool schema and planner no longer know `app_run_action`,
  `app_run_action_plan`, `app_manifest` or `app_capabilities`; the manifests, their qrc
  entries, the win32_gui step runner, `SAK_AI_POLICY_DISK_OVERRIDE` and the mtime cache are gone,
  and with the disk override gone the `data/ai` staging nothing read any more left CMake, the
  stage/archive/smoke scripts and release.yml (the smoke checks the embedded catalog's stdio
  commands against the package instead). Found and fixed on the way: the elevated helper sent
  nothing while a task step ran, and the broker reads each frame with a 30 s timeout, so any
  elevated step silent for longer (SFC, a scan) was read as a lost helper and abandoned; the
  helper now sends a Heartbeat every 10 s while a task runs. 254c7160
- Assistant app actions observe Stop (item 10). `AppActionRegistry` passes the caller's cancel
  route to cancellable thunks; `AsyncActionInvocation` never starts work a Stop already
  cancelled, and on a Stop during the run calls the site's stop request and waits up to 15 s
  (`kAppActionStopGraceMs`) for the operation's own result before settling as cancelled. Every
  async action is cancellable (file search, duplicate finder, organize preview and organize,
  benchmarks, ping, traceroute, mtr, port scan, flash, partition apply, uninstalls, leftover
  cleanup), and the quick actions cancel on their controller, which reaches the elevated helper.
  The panel passes its tool-run cancel check to every app-action invoke, so Stop and exit both
  reach a running action. 2d7de3b0
- `*ForTesting` hooks are out of the AI libraries (item 11b): the store file hooks, credential
  wipe observers, MCP/model-client thread starters, the MCP/Responses/registry `*ForTesting`
  entry points and the panel's workflow wipe observer and approval-prompt hook compile only
  under `SAK_AI_TEST_HOOKS`, into the tests that drive them (`SAK_AI_*_TEST_HOOK_SOURCES`).
  `test_release_binary_test_hooks` scans `sak_ai_core.lib` and `sak_gui.lib` for any
  `ForTesting@` symbol and the approval hook, and the binaries for
  `SAK_AI_POLICY_DISK_OVERRIDE`. fa5db306
- Found by T2 on 0fa17dce, FIXED (010d02f0): the session picker's off-thread listing (550766d0)
  read every manifest without the store's lock, so a rename or prompt save replacing the open
  session's manifest could fail with "Could not commit manifest: Access is denied" (Windows
  refuses to replace a file another handle has open). The listing reads under the read lock;
  `test_ai_conversation_store` holds a manifest open in the read and renames the session.
- AI tool handlers run on a per-call context (item 7, item 10 rest). `ai::AiToolCallContext` is
  captured on the GUI thread when a call is dispatched (a chat tool, a workflow launch, a
  sub-agent's tool) and owned by the call: the chat's id and a const store bound to that chat
  (`ConversationStore::sessionSnapshot`), the access mode and its policy ceiling, the run's cancel
  token, the user's request, and the lease `AiToolDispatcher` took for the dispatch. Every handler
  reads those from it instead of from the panel. Another chat opened under a running call, or the
  panel released under it, cannot redirect it: its artifacts land in the chat it ran for, its
  result is dropped and its turn ends (`finishAsyncBuiltInToolCall`), its later prompts are
  declined without being shown, and its command and memory records (which write the manifest, so
  they stay on the panel's store) are dropped. Const is the design here: a store holding a stale
  session record could otherwise undo a rename by writing the manifest. App-action staging is a
  local of the call and the action's folder is per calling thread
  (`AppActionService::OutputDirectoryScope`); it was a member every chat change replaced under a
  running action. The panel's long-lived services stay on the panel: nothing replaces them while
  it lives, and `release` keeps it alive until its tool work stops. Tests:
  `sessionSwitchDuringToolKeepsItsWritesInItsOwnChat`,
  `releaseDuringToolKeepsItsWritesInItsOwnChat`, the same two through the real `sak_app_action`
  handler, `toolCallKeepsTheAccessModeItWasDispatchedWith`, `toolCallGatesDeclineOnceItsChatCloses`,
  `toolCallRecordsDropOnceItsChatCloses`, `workflowPowerShellStopsOnItsCallsToken`,
  `workflowAndSubagentToolsRunWithTheirLaunchContext`. Drilled guard by guard. 55492ced,
  273e27f1, a99462a7, 015b44af
- The delegate_subagent model-factory seam is out of production: the panel's
  `m_delegateSubagentModelFactoryOverride` member is gone, and the tests set
  `aiDelegateSubagentModelFactoryTestHook`, a function that exists only under `SAK_AI_TEST_HOOKS`
  (a function rather than a member, so hooked and product objects agree on the class layout).
  `test_release_binary_test_hooks` refuses its symbol in `sak_gui.lib`. 3c0d25cb
- Proof for the two above and the dead-code removal below, at f4727896: full build, T2-label suite
  278/278, dead-code gate (308 files), stage, archive, clean-extract portable smoke and startup
  E2E, accessibility audit (unelevated), the ci.yml static gates. The readiness gate stops at the
  certification state block in this worktree, which lacks the main checkout's external evidence.

Open, each with why:

- The context covers the tool handlers, not the run around them. A model response, a workflow
  phase's transcript line and the broker's command result are persisted on the GUI thread into
  whichever chat is open, so the refusal to switch chats while the panel is busy is still what
  keeps those right. A running tool no longer depends on that refusal; the run's own records do.
- An artifact whose full path would pass MAX_PATH is refused (found while testing this package):
  `createAtomicStoreTempFile` opens its temp file by plain path, so a long install folder, chat
  title and action id together fail with "Could not create artifact temporary file ... (Win32
  error 3)". The call reports the error and the action's output is lost; nothing is written
  elsewhere. A long-path prefix on the temp path is the likely fix.
- The Defender actions and the elevated-helper heartbeat are unit-tested (result mapping, path
  rule, elevated task mapping, heartbeat protocol) but not run end to end here: a live run needs a
  UAC prompt and a real scan, which the T2 runners and this host's unattended lane cannot give.
  First live check is the Windows 11 VM smoke.

Model vendors, live runs (v0.9.4 lane L4, plan 6 and D14 of `docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md`):
each vendor S.A.K. talks to, with the evidence behind it. "live-tested" means the product's own
ModelClient ran the model list, an invalid model, a streamed answer and a tool round trip against
the vendor with the owner's temporary key (`test_ai_live_vendors`, the record in
`docs/AI_LIVE_RUN_2026-11-19.md` with its second and third runs' addenda, the captures under
`tests/fixtures/ai_vendors/<vendor>/live*`); all six vendors the owner gave keys for (D14)
are live-tested; round 4 (`docs/AI_LIVE_RUN_2026-11-23.md`) re-ran them on the code that ships
(120d0a0b: each key through the key vault, every billed request under the chat's default cap)
and five passed again; Meta passed on its re-run of 2026-11-24 (73c12e7e), after the live
program's own allowance had refused its tool round trip in round 4;
"contract-tested only" means recorded captures and loopback servers, no live call.

| Vendor | Status | Model | Requests | Settled USD |
|---|---|---|---:|---:|
| openai | live-tested 2026-11-23 at 120d0a0b (round 4); live-tested 2026-11-19 | gpt-5-nano | 5 (round 4); 5 | $0.000312 (round 4); $0.000215 |
| anthropic | live-tested 2026-11-23 at 120d0a0b (round 4: 6 requests, $0.000958, the Sonnet 5.5 between_tools probe again HTTP 200 with no thinking block); live-tested 2026-11-19 | claude-haiku-5-5; claude-sonnet-5-5 thinking off verified live: run 1's {type: disabled} was refused (HTTP 400, naming between_tools), run 2's {type: between_tools} answered HTTP 200 with no thinking block | 8 (6 + 2) | $0.000958 ($0.000766 + $0.000192; and $0.011168 uncertain, run 1's probe reservation) |
| zai | live-tested 2026-11-23 at 120d0a0b (round 4); live-tested 2026-11-19 | glm-5.3-flash | 5 (round 4); 5 | $0.000994 (round 4); $0.001007 |
| openrouter | live-tested 2026-11-23 at 120d0a0b (round 4); live-tested 2026-11-19 | openai/gpt-5-nano | 5 (round 4); 5 | $0.000286 (round 4); $0.000435 |
| meta | live-tested 2026-11-24 at 73c12e7e (round 4's re-run, after the live program's admission fix 1dbba55e; round 4 itself, 2026-11-23, was refused by that program's own allowance before the tool round trip was sent); live-tested 2026-11-19 | muse-spark-1.3 | 5 (re-run); 3 (round 4); 5 | $0.016340 (re-run); $0.000762 (round 4); $0.011171 |
| gemini | live-tested 2026-11-23 at 120d0a0b (round 4: 5 requests, $0.002137); live-tested 2026-11-19 | gemini-3.1-flash-lite (run 3 and round 4); run 2's gemini-2.5-flash-lite was refused to the new key ("no longer available to new users", HTTP 404), though Google's list held it | 8 (5 + run 2's 3) | $0.002088 (and $0.001053 uncertain, run 2's refused request) |
| xai, mistral, deepseek, groq, ollama, lmstudio, llamacpp | contract-tested only | - | 0 | $0.000000 |
| azure, ollama-openai, custom | contract-tested only (no capture: not offered) | - | 0 | $0.000000 |
| openai-plan (Sign in with ChatGPT) | contract-tested only (fake issuer, fake JWKS, loopback Responses server, prior research's plan capture): the live sign-in is OWED, below | - | 0 | plan usage |
| openrouter browser sign-in | contract-tested only (fake key exchange); the key it returns is the live-tested openrouter route: the live sign-in is OWED, below | - | 0 | $0.000000 |
| bedrock | contract-tested only (P5 part 2: AWS's SigV4 test suite, AWS's encoded event-stream messages, fixtures written from AWS's documented shapes, loopback fakes of sso-oidc and the portal); no capture, so not offered: the live checks are OWED, below | - | 0 | $0.000000 |
| vertex | out of 0.10.0 (owner ruling D16: the express-mode key only once a live run verifies it, and no such key exists; plan 3, 8): no wire, not offered | - | 0 | $0.000000 |

Browser sign-in (plan P4, 4.4 and 4.7), OWED live checks: they need a person at a browser, so no agent
runs them. Each on a Windows 11 PC or VM, with S.A.K. run once unelevated and once as administrator:
- **Sign in with ChatGPT** (an account on a plan that allows apps such as S.A.K.). AI Accounts,
  "OpenAI (ChatGPT plan)", Sign in with ChatGPT: the disclosure shows first and nothing opens before
  Continue; the browser opens OpenAI's page (unelevated even when S.A.K. is elevated: the browser's
  process is not elevated in Task Manager's Elevated column), and the page names "S.A.K. Utility"; after
  sign-in the dialog says "Signed in to ChatGPT (plan usage)" and the vault holds the oauth, registration
  and host_id records under `openai-plan`; a chat turn on a plan model answers and the status line shows
  "plan usage"; Sign out, then sign in again: the authorize address carries the saved `oaiapp_...`
  client id (no agent_name_hint) and no second registration happens; after an hour (or with the token's
  expiry edited in a plain vault to within a minute) a turn refreshes once and goes on; Sign out revokes
  (the next refresh with the old token is refused) and deletes the oauth record; unattended: with
  Unattended on, a plan turn is refused until the consent box is ticked. Record the plan, the models
  the list offered, and any error code the plan route answered.
- **OpenRouter** (an OpenRouter account): AI Accounts, OpenRouter, Sign in with browser: the page
  opens with the S.A.K. Utility key label; after approving, the dialog says the key is saved in the
  vault and a turn on an OpenRouter model answers; the key appears on openrouter.ai/keys under that
  label (delete it there afterwards).
- **The address and Copy**: with no default browser (or the browser launch blocked), the dialog says so
  plainly and the address with Copy completes the sign-in when pasted into a browser.

Device-code sign-in and Bedrock (plan P5, 3.2, 4.8, D16), OWED live checks: no Azure or AWS credential
existed, so every P5 proof is a contract test. Each needs the owner's account:
- **Azure OpenAI by Entra ID**: once the owner has registered S.A.K.'s Entra app (plan 4.8) and put its
  client id in `ai/azure_entra_client_id`, with an Azure OpenAI resource and a deployment set: AI Accounts,
  Azure OpenAI, Sign in with a code: the code and https://microsoft.com/devicelogin show with Copy; after
  approving, a turn on the deployment answers; record which scope Azure accepted
  (`https://ai.azure.com/.default` is sent; plan 9 item 8); an hour later a turn refreshes once and goes on;
  Sign out forgets the token.
- **AWS Bedrock by its API key**: the region set (`setAwsRegion`), a Bedrock API key saved: a plain answer
  and one tool round trip on the cheapest Converse model that calls tools, streamed (ConverseStream); save
  the redacted captures under `tests/fixtures/ai_vendors/bedrock/` in place of the documented-shape
  fixtures, then set the row's `fixture` true; a model id with ':' (an inference profile or a versioned
  id) is accepted in the path.
- **AWS Bedrock by IAM Identity Center**: the access portal's start URL, its region, an account and a role
  allowed `bedrock:InvokeModel` (`setAwsSso`): Sign in with a code: the code and AWS's device address show;
  after approving, a turn answers signed with the role's credentials (SigV4); the vault holds the bedrock
  `registration` and `oauth` records and no role credentials; after the role credentials' hour a turn
  fetches new ones once; Sign out calls Logout (the old access token is refused afterwards) and keeps the
  registration, and the next sign-in reuses it (no second RegisterClient).

Unattended Full Access, once per session (owner bug U1, plan D17): the headless `sak::ai::UnattendedSession` and its tests are in; the LIVE prompt-count check is OWED until the 0.10.0 chat, its first caller, exists (the old panel is not wired: it is replaced). What the check must show, on a Windows 11 VM with S.A.K. not elevated, in one Unattended session running a workflow of at least three risky non-catastrophic steps with more than five minutes between two of them: exactly 1 danger confirmation, 1 restore-point question, at most 1 UAC prompt (0 with S.A.K. elevated) and 0 per-step approvals; a catastrophic step (a format of a scratch VHD), an encoded command and a desktop-input tool each refused with the tool error and the one-line notice, with 0 prompts and nothing reaching the helper or the MCP pool; leaving Unattended retires the helper, and turning it on again asks both questions again; Assisted asks once per command as before. Record the counts before (0.9.3, a prompt per step) and after.

Automatic compaction (harness H7, plan F1 of `docs/AI_HARNESS_PORT_PLAN.md`): ON (`kAiAutoCompactionEvaluated` = true). S.A.K.'s own paired evaluation passed, and the owner had ruled to turn it on in 0.10.0 on a pass. Manual compaction ships too. B4 is complete: both halves ran on d5cb27a99 (tree 0b62864160cd7f3945c51f6ce5207999dea087c0, Qt 6.11.3) on testpc2 on 2026-12-07, in one run with an 8.00 USD cap per vendor. OpenAI gpt-5.4-mini: PASS. Every floor held (manual-only accept 100% (9/9) and held-out 100% (7/7); automatic accept 100% (9/9) and held-out 86% (6/7)); the automatic arm compacted on every long-context task, recalled every fact from before compaction (8/8, as did manual-only) and used 23.7% fewer long-context input tokens (3,071,758 against 4,028,328); no turn failed; $1.26. Its one failed task is not a long-context task: heldout-long-middle-rule in the automatic arm ("the answer does not state the result"). Gemini gemini-3.8-flash: PASS. Every floor at 100% in both arms; the automatic arm compacted on every long-context task, recalled 8/8 (as did manual-only) and used 30.6% fewer long-context input tokens (2,866,508 against 4,127,611); no turn failed; $2.25. Earlier runs, OpenAI only: run 3 (2026-12-01) passed; runs 1 and 2 failed for causes outside compaction, both fixed (a QtTest watchdog and one spend ledger for a whole pair). Numbers in F1.

L4 integration item, W-D9 (owned by L4; coordinator ruling 2026-11-23): `src/ai/ai_browser_launch.cpp`:144, P4's `openDirect` (the unelevated path of `openSignInPage`), calls `ShellExecuteW` with a null lpDirectory, so the browser it starts inherits S.A.K.'s working directory of the moment; the post-merge sweep's asserting gate (`scripts/check_child_working_directory.ps1`, on the integration line) fails on it, and the file is not on the integration line, so the sweep never saw it. OPEN until the merge with the integration line (this branch has no `app_paths::childWorkingDirectory()`): pass `app_paths::childWorkingDirectory()` as lpDirectory in the unelevated path (not the session's temporary folder), keep the browser never elevated (the elevated path goes through the desktop shell or not at all, as now), and add a test like `test_linux_iso_downloader`'s `aria2cStartsInTheDownloadFolderNotOurs` (this process's working directory moved first; a stand-in reports where it started), drilled. Done when the gate passes on the merged tree. DONE on the integration line (2026-11-24, lane INT): `openDirect` goes through the W-D9 helper `sak::openWebUrlInShell` (ShellExecuteExW on its own STA thread with lpDirectory = `app_paths::childWorkingDirectory()`, http and https only), so the file has no ShellExecuteW of its own; `test_ai_browser_launch` `theDirectStepOpensInTheChildWorkingDirectory` runs the real direct step against the process fault injector (no browser opens) and checks the address and the working directory the shell would get.

### Site-claims audit fixes (2026-11-01)

A static audit of sakutility.com against the code found product defects. Each was confirmed in the
code first, and each fix landed with its own test and drills.

- FIXED: Chocolatey matching had no production caller, so restore offered nothing. The backup scan
  records matches from a reviewed table (`PackageMatcher`) and restore offers them, behind the
  administrator gate.
- DESIGN DECISION: matching is offline. `choco search` sorts alphabetically, takes about 2 s a query
  and the feed answers excess traffic with an hour of 429s, so the online fuzzy and search stages
  were removed instead of wired. An application the table does not know stays "(no match)". The
  table's ids were checked on the feed with `choco search <id> --exact` on 2026-11-01.
- FIXED: Image Flasher picker and refusals (ZIP, UDIF .dmg), network report route, Email Inspector
  search results and folder scope.
- FIXED, data-loss class: the capability matrix and the File Explorer note said a Fusion or
  multi-device APFS container fails closed, and no write path checked. `loadFsCommitContext` now
  refuses it. Unit-tested on a flagged image; no real Fusion container was available.
- FIXED: `scripts/verify_authenticode_signatures.ps1` requires the published subject on `sak_*`
  binaries. Still to prove: the first signed run, which is also the first time the pin meets the
  Azure profile's real subject.
- INCOMPLETE: a restore install through `choco install` has not run end to end. The test stops at
  the list handed to Chocolatey, because a real install changes the machine it runs on. To prove on
  the VM smoke.

### Backup, restore and file management fixes (2026-11-01)

Found by wiki writers reading the code, then confirmed by running it. Each landed with a test that
goes red without the fix. `test_user_profile_round_trip` runs a real backup through the backup
worker and restores it through the restore worker, which nothing did before.

- FIXED, data-loss class: the Application Data step copied nothing. Sources are now folders of the
  run, and the manifest records what was stored. Backups from older versions say they hold no copy.
- FIXED, crash: the restore wizard crashed on Select Folders for any backup with a folder ticked.
  `wholeRestoreWizardRunsOnARealBackup` now walks every page on a real backup.
- FIXED, data-loss class: restore verification failed every compressed or encrypted file and rolled
  back overwrites. Reproduced on real backups of each kind before the fix.
- FIXED: unticking a folder at restore invalidated the manifest checksum, so the restore refused the
  backup as damaged.
- FIXED: Replace and Merge were one code path. Replace overwrites, Merge follows the rule, neither
  removes a file the backup lacks. DESIGN DECISION: Replace does not delete, because a restore that
  removes a person's other files is a data-loss risk the label does not clearly promise.
- DESIGN DECISION: application data always replaces what is there, keeping each old file as
  `.sakbak`. Its files stand together, and a renamed `Bookmarks` is a restore that did nothing.
- FIXED, security: BitLocker Key Backup wrote plaintext keys to FAT32 and exFAT, and said the
  folder was restricted. Set-Acl reports success there and stores nothing (confirmed on an exFAT
  drive: the script printed SUCCESS and the folder stayed open to Everyone). The script now reads the
  result back, and the action checks the drive first. The read-back has no automated test, because
  no CI runner has an exFAT drive; it was run by hand on one, with the result recorded in the
  commit. DESIGN DECISION, owner 2026-11-02, reversing the refusal this round first made: a FAT32 or
  exFAT destination is allowed after a warning, because a technician often only carries keys across
  to another device. Cancel is the default and writes nothing. The result and the log say the keys
  were saved and are not protected. On NTFS a failed lock-down is still a failure, and a warning
  accepted for this run changes nothing there. DESIGN DECISION: a route with no person to answer the
  warning refuses and writes nothing. The assistant's approval covers running the action and never
  shows this warning, and Unattended has no one there at all, so its runs carry no acceptance. The
  helper takes an acceptance only as a JSON true in the payload, which only the panel's run sends.
- FIXED: path::string() throws on a character outside the system code page. That ended organizer
  and duplicate runs, and made the restore path guard refuse a whole backup. These paths now use
  UTF-8 (pathAsUtf8), with a real round trip per backup kind.
- Wrong on inspection: the wiki writers' "Scan Users without admin may find no accounts". NetUserEnum
  level 3 returned all 11 accounts here without elevation. The scan now asks for level 0 regardless,
  because the names are all it reads.
- INCOMPLETE: none of this has run against a real running browser, or on a real second PC. Locking is
  tested with an exclusive file handle, and the running-program prompt with a renamed process. To
  prove on the VM smoke: back up a real Chrome and Firefox profile, restore on another account, and
  open the bookmarks. Saved passwords are expected not to work there; that is Windows, not the app.

### Imaging and diagnostics fixes (2026-11-02)

Found by wiki writers reading the code, then confirmed where this unelevated PC allows it. Each landed
with a test that goes red without the fix. Nothing here wrote to a physical drive.

- FIXED: GZ, BZ2 and XZ images were all refused. They are decoded once on a pool thread before any
  disk goes offline, which gives the true size and refuses a truncated, corrupt or tar stream.
  Coordinator tests reach the unmount step against a disk number no machine has.
- FIXED: Quick verification could never pass on a compressed image (no seek), and a source that grew
  after approval had no stop short of the end of the drive. Both were unreachable until this landed.
- FIXED, confirmed with real bytes: SFC's redirected output is UTF-16 with no BOM. Captured from
  sfc.exe here, 0D 00 0D 00 0A 00 59 00; Windows PowerShell's default Get-Content returned 96 NULs in
  192 characters. The test runs real PowerShell over the same bytes.
- FIXED: Check Disk ignored Repair-Volume's result. Classified from Volume.RepairStatus in Windows'
  own Volume.cdxml; a name it does not know is not an answer. 30 s per drive became 30 min.
- FIXED: result.log reached no panel. One fix in the controller, which also covers the Network
  panel's Reset Network finding on the E list. The BitLocker log holds counts and paths, no keys.
- FIXED: ALL TESTS PASSED after a partial run. FIXED: stress test -1.0 degC and no warning.
- FIXED: Windows route from the ISO's label. It now looks inside with the bundled 7-Zip, checked
  against the real Win11 25H2 ISO (found, 53 ms), and against real Arch, Clonezilla, Ventoy and
  ShredOS ISOs (none). FIXED: "VERIFIED BOOTABLE" was untested and is gone.
- FIXED: Clonezilla (rolling, from the project's mirror), Ventoy (release-wide sha256.txt), ShredOS
  (default name; verify goes by upstream name). The three real ISOs were downloaded to E: and each
  matched its published hash: Clonezilla 3.3.3-37, Ventoy 1.1.18, ShredOS 0.43.1.
- CONFIRMED AT RUNTIME, unelevated here: smartctl reads the NVMe drive and gets Error=5 on SATA and
  USB, so "without admin" is per drive type, not all or nothing. The page and the message say so.

DESIGN DECISIONS:

- A compressed image is decoded for its size rather than trusting xz's index or gzip's trailer.
  gzip's trailer is modulo 4 GiB, bzip2 records nothing, and one path serves all three. It costs one
  extra pass; xz's index could make that instant for xz alone if it ever matters.
- SFC's verdict is English only and has no switch like DISM's /English. Reading CBS.log's [SR] lines
  might avoid that, and has not been tried on a real scan. Round 5 made this an unknown result rather
  than a failure.
- Stress test with no CPU sensor keeps running, with the warning on screen and in the report, rather
  than refusing every PC that cannot report a temperature. Only the CPU is watched.

INCOMPLETE, all need an administrator session on a VM. This PC's session is not elevated, and the
capture VM is held:

- Real flash of a compressed image. Attach a VHD of at least 2 GB, flash a real `.img.xz`, `.img.gz`
  and `.img.bz2` from the Image Flasher in each of Full, Quick and Off verification, and read the VHD
  back with `fc /b` against the unpacked image. No test here can open a raw disk.
- Real SFC on a healthy VM: Verify System Files must report "SFC found no integrity violations".
- Real Repair-Volume -Scan: Check Disk Errors must print `ScanNoErrorsFound` or `NoErrorsFound` for
  each NTFS volume, and show what a FAT32 or exFAT USB stick answers. That result word was read from
  the cmdlet's definition, not seen from a real run.
- Real Windows install media from Win11 25H2 and a rescue ISO without an install image: the first
  must say Extract ISO, the second Raw disk imaging.
- Real downloads through the app of Clonezilla, Ventoy and ShredOS, with aria2 and the verify step.
  URLs and hashes are proved above by download and hash, and the verify logic by tests on the real
  checksum files, but not through the dialog.
- Disk benchmark and disk stress on C: unelevated: must run, and leave nothing behind.

### Email items after round 4: NST, every email, attendees, repeats, journal, filters (2026-11-02)

The items the owner asked for after the section below. Same rules: tested against the owner's real
files on copies, nothing derived from them in the repository, anonymous counts only. libpff is the
independent reader for stores, Python's mailbox module for MBOX, and icalendar with dateutil for ICS.

| File | Folders | Messages, app and libpff | Converted | Left out, as not email | Failed | Attendees read, app and libpff | Repeating found | RRULE written | Unreadable | Journal |
|---|---|---|---|---|---|---|---|---|---|---|
| PST-1 | 34 | 16,886 both | 16,177 | 709 (200 contacts, 399 calendar, 62 tasks, 44 notes, 4 other) | 0 | 2 both, on meeting items; 0 on events | 64 | 63 | 1 | 0 |
| OST-1 | 57 | 1,316 both | 779 | 537 (255 contacts, 1 calendar, 12 tasks, 1 note, 268 other) | 0 | 1 both | 0 | 0 | 0 | 0 |
| OST-2 | 61 | 1,395 both | 1,289 | 106 (calendar) | 0 | 0 both | 13 | 13 | 0 | 0 |
| NST-1 | 24 | 0 both | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 |

Each row's Converted, Left out and Failed add up to its Messages, and Python's mailbox module counts
the same number of messages in the output as Converted. PST-1 converted in 25 s with a peak of 127 MB.
Before these fixes OST-1 converted 774, OST-2 1,287 and PST-1 16,209: the first two left real email in
system folders out, and PST-1 also wrote 32 contacts, events and tasks filed in Deleted Items as mail.

Repeating events, read independently from the ICS file: dateutil accepted all 76 rules, and all 76 start
on their DTSTART. All 24 EXDATE dates and all 5 RECURRENCE-ID dates in PST-1 land on an occurrence of
their rule. No line is over 75 octets. Where Outlook also wrote its own English wording of the pattern
(19 of PST-1's 63), the frequency, weekday, month and position in it all agree with the rule every time,
and so does the time in the 18 that name one. The stored start agrees with the pattern in all 32 series
that know their zone. 44 of PST-1's rules store no time zone at all and are written with floating times.

The one that cannot be read is a yearly series in PST-1 whose pattern's first date is not on its own rule,
while its stored start, its clip start and Outlook's wording name another month. Nothing in the store
says which is right, so the event says so, the export log says so, and it is written once with a comment.

Search filters, against independent counts with no search text. Every filtered text search was a subset
of the plain search of the same word.

| Filter | PST-1, app and libpff | OST-1, app and libpff | OST-2, app and libpff |
|---|---|---|---|
| Email | the 10,000 limit, of 16,175 | 779 both | 1,289 both |
| Calendar, with meeting items | 401 both | 1 both | 106 both |
| Contact | 200 both | 255 both | 0 both |
| Task | 62 both | 12 both | 0 both |
| Note | 44 both | 1 both | 0 both |
| Journal | 0 both | 0 both | 0 both |
| Has attachment | 3,019 both | 21 both | 793 both |
| Email to 2018 | the 10,000 limit, of 16,175 | 17 both | 0 both |
| Email from 2019 | 0 both | 762 both | 1,289 both |

Converted MBOX files gave the same answers against Python's mailbox module, and Has attachment agrees
with it message by message. For messages, with attachments, to 2018 and from 2019: OST-1
has 779, 21, 17 and 762; OST-2 has 1,289, 793, 0 and 1,289; PST-1 has 16,177, 3,015, 16,177 and 0, where
the app's Email and to-2018 searches stop at the limit. Every other item type finds 0 there and says why. That
comparison found two bugs in reading an MBOX: Has attachment trusted a guess from the headers (766 hits
where OST-1 has 21), and a text file carrying a Content-ID was read as the message body, replacing the
real one, and never listed as an attachment (153 messages of OST-2). Both are fixed. The 10,000
limit was already applied after filtering, since it counts hits, and it stays that way, with a test.
On PST-1 a plain search for one common word stops at the limit. The same word with Has attachment finds
2,701, and 634 of those are items the plain search never reached. The count now says when the limit was
reached.

Decisions the owner may overrule:

1. **What counts as real email is a list of message classes:** IPM.Note and its kinds except rule
   templates, IPM.Post, IPM.Schedule.Meeting, delivery reports and a few more, in
   `PstParser::classifyMessageClass`. A class nobody has listed is left out and counted as other, and
   still opens in its folder. It used to count as mail.
2. **A contact, event or task filed in a mail folder is left out of the MBOX**, which is why PST-1's
   converted count fell by 32. Each is counted, and each still opens in Email Inspector.
3. **The Calendar window draws a repeating event once**, on its first date, with a mark and the pattern
   in words. It does not draw later dates. The export carries them all. Drawing them is a further change.
4. **A repeating event with no stored zone is written with floating times**, so it stays at its clock
   time wherever it is imported. A non-repeating all-day event with no zone stays in UTC as it was, since
   its local date cannot be known exactly: 6 of PST-1's 10 all-day events.
5. **A changed occurrence keeps its new time, subject and location.** Its own body, attendees and
   attachments live in a hidden attachment that is not read: a changed body is left out rather than
   shown wrong, and attendees come from the series.
6. **A filter with no search text lists what it matches.** Not asked for; it is what the empty search
   box would otherwise do nothing about.
7. **A date range judges events and journal entries by when they happen**, and an item with no date is
   left out of any date range. Calendar includes meeting items and Contact includes distribution lists.
8. **Export ALL Mail Folders takes real email only**, the same set as the converter.
9. **The calendar CSV gained Repeats and Attendees columns.**
10. **An MBOX part that names a file is an attachment, even when marked inline.** A sender that gave its
    message text a file name would show it as a file, not as the body. On an MBOX, Has attachment reads
    each multipart message to be sure, so it is slower there than the other filters.
11. **A series whose first date is off its own rule is unreadable, not moved to the next date that fits.**
    Moving it was tried first, and the other dates in the store showed that would have been wrong.

Not covered by a test, and INCOMPLETE where it needs the VM:

- MBOX in a real mail client, Thunderbird, and ICS in Thunderbird and in Outlook's own importer: proved on a store
  Outlook wrote, round 5c below.
- `harbor-lane-sample.pst` (`tests/tools/make_sample_pst.cpp`) is for screenshots only and must never be attached to
  Outlook. It has no valid header allocation fields and no allocation maps, and Outlook crashes on it: MSPST32's
  corruption check ends the process, which is not a defect in the app. libpff reads all of it.
- A real NST with messages: none exists here. The real one opens and holds none. Reading mail from one is
  proved on a generated store with the header a real NST has, in the older 512-byte page layout. The 4K
  layout real NST files use is proved by the real OSTs, which have the same header and version.
- The PST path's 10,000 limit is only exercised by the MBOX test, since the store builder cannot make a
  store that size. Both count hits the same way, and PST-1 shows it on real data.
- A real journal entry: none of the three stores has one. Outlook wrote one in round 5c below, and it reads right.
- The two time zone formats are read from generated bytes and from real stores by count. No real zone
  has been compared with Windows' own zone database.

Found and not fixed, because they are outside these items:

- Reading an MBOX does not decode non-English subjects and senders in the headers. The converter writes
  them as encoded words, correctly: Python reads them. Email Inspector shows the encoded form and a search
  for the real text does not find it.
- The MBOX list's Has attachments tooltip still uses the guess from the headers, because reading every
  message to fill a list would be slow. The filter no longer does.

### Email tools and application management fixes (2026-11-02)

The wiki writer's Email Tools and Application Management list, and the VM agent's MBOX count, on
`dev`. Tested against five of the owner's real mail files as well as generated stores. The real files
stay on this machine and nothing derived from them is in the repository; only the anonymous counts
below are. An independent reader, libpff, was used to check the folder and message counts.

| File | Folders | Messages, app and libpff | Attachments read | Search | Converted to MBOX | Failed | MBOX count matches |
|---|---|---|---|---|---|---|---|
| PST-1, 1.1 GB, Unicode, compressible | 34 | 16,886 both, per folder | 5,160 of 5,160 | 10,000 hits (the limit), 50 of 50 opened | 16,209 | 0 | yes |
| OST-1, 64 MB, Unicode 4K | 57 | 1,316 both, per folder | 37 of 37 | 757 hits, 50 of 50 opened | 774 | 0 | yes |
| OST-2, 111 MB, Unicode 4K | 61 | 1,395 both, per folder | 5,069 of 5,069 | 535 hits, 50 of 50 opened | 1,287 | 0 | yes |
| NST-1, 16 MB | 24 | 0 both | none | not run | refused then; opens and converts now, see above | n/a | n/a |
| ICS-1 | n/a | n/a | n/a | n/a | refused | n/a | n/a |

PST-1 converted in 21 to 30 s with a peak of 127 MB of memory. Before these fixes the app listed
14,350 of its 16,886 messages, and with only the reader fixed 1,114 of the 16,886 still failed to
convert. Each row's Converted plus the items left out as not mail equals its Messages. OST and PST behave the same. ICS
is not an input anywhere; the app only writes it. The counts in this table are from before the section
above, which replaced decisions 1 and 2 below on the owner's word.

Decisions the owner may overrule:

1. Replaced: NST files are accepted now.
2. Replaced: the converter decides by item now, in every folder.
3. **A message with no sender is written with `-` as the MBOX sender**, Thunderbird's own marker, and
   no From header. A message never sent uses the store's last-saved time on the separator line only.
4. **Tasks and notes were made browsable** rather than removing the promise from the header.
5. **A CISA finding is dropped only on NVD proof.** At most 20 findings per scan get NVD detail, so a
   patched app can still be listed beyond that.

Not covered by a test:

- The header and About text for the Vulnerability Scanner, and the Advanced scan label, are text.
- Moving a real mailbox file into Thunderbird or Outlook: see the section above.

### Network, assistant, help and leftover fixes (2026-11-02)

- FIXED: speed test and iPerf3 results wiped by the operation's end, confirmed at runtime on the
  capture VM. Stop and failure no longer show 0.00 Mbps, a failed latency no longer shows negative. A
  finished speed test reaches the report, which listed it as not run. One real speed test through the
  panel kept its result on screen and reached the report (one run only, about 24 MB). iPerf3 against a
  real server has not run; its label is tested with a result handed to the panel.
- FIXED: Reset Network's status bar left out the reboot. Its backup paths and step errors have reached
  the Log since the imaging round.
- FIXED: the adapter list read netsh's English words. It now comes from Get-NetAdapter. Compared with
  netsh on this PC, read-only: it lists all nine netsh did, plus Bluetooth and two Hyper-V switches,
  so the restore list and the assistant's adapter actions can see those too. A restore onto one is
  the person's choice, and the assistant still asks.
- FIXED: Backup and Restore Settings said Ethernet and work on any adapter. Flush Cache's tooltip
  claimed an administrator nothing asks for. F5 and Esc did not reach the Network Adapters tab.
- FIXED: Windows install ISO through `flash_image`, non-English SFC, Check Disk and network drives.
- FIXED: 85 buttons whose accessible name left out the words on them. The start-up audit now fails on
  this for every button built with the main window. Buttons in dialogs are not covered by that audit.
- REMOVED, each with no caller: `secure_memory_guard`, `locked_memory`, `lockMemory`,
  `generateSecureRandom`, `secureCompare`, `MigrationReport::generateReport`, and `removeMapping`,
  `hasMapping`, `getMapping` on `PackageMatcher`.

DESIGN DECISIONS, the owner may want to overrule:

- A button's accessible name must hold its label, and may add to it: "Stop HTTP speed test" for Stop.
  Equal names would give several panels two buttons with one name, which a screen reader cannot tell
  apart, and WCAG 2.5.3 asks only that the name contain the label.
- Bridge Connections was removed rather than made real. Creating a bridge is a network apply nothing
  here can certify, and the Windows window it opened is one menu away.
- Opening the log moves the main window to make room, when it is not maximized. A maximized window
  still has the log over its right side. Fitting that needs the log inside the main window, which is a
  layout change nobody asked for.
- Choosing Unattended Full Access asks once each time, and the choice is not remembered between runs,
  because the app already starts in Chat and Research.
- SFC's unreadable result stays unknown rather than being read from CBS.log's [SR] lines, which have
  never been seen from a real run here.

VM smoke, run on 2026-11-09 at f7619773 on the Windows 11 VM (`E:\SAK-Utility-Test-Scratch\vm-smoke\results.md`;
fix round S's proof under `E:\SAK-Utility-Test-Scratch\fixround-s\`). Each line that was INCOMPLETE here:

- PROVEN, and the buffer stays 64 MB: a real flash at 64 MB against 256 MB, testpc2's Samsung stick and a Debian live
  ISO (3.83 GB), three each. Medians 86.27 s and 85.17 s in all (write 37.83 s, 101.2 MB/s, against 36.87 s, 103.8
  MB/s): 1.3%, about a second, for four times the memory per target. `vm-smoke\tp2-flash-b64\`, `tp2-flash-b256\`.
- PROVEN: Flush Cache unelevated. The app's standard session said "DNS cache flushed"
  (`vm-smoke\cap-std2\vs_flush_cache_standard2.png`); as a real standard account `DnsFlushResolverCache` returned
  TRUE while `ipconfig /flushdns` said it needs elevation (`vm-smoke\logs\b_flush_standard_account.log`).
- PROVEN: Diagnose on a Windows with no msdt.exe opened Settings at Troubleshoot
  (`vm-smoke\shots\b_nomsdt_settings_opened.png`); with msdt.exe it opened the troubleshooter.
- STILL OPEN, not feasible on the VM: Restore Settings on a non-English Windows. A display language needs Windows
  Update and Features on Demand, which the guest's hygiene turns off.
- PROVEN: Backup Settings, Restore Settings refused in a standard session and applied elevated
  (`vm-smoke\cap-quick\`, `vm-smoke\shots\b_restore_elevated_state.png`), and, after fix round S, Reset Network on a
  static and a DHCP adapter, each with a restart (below). Still command building and result handling only: Set Static
  IP, Set DNS, Enable DHCP, enable, disable and rename from the adapter menu.
- PROVEN: SFC and Check Disk real runs through the helper from a standard session
  (`vm-smoke\cap-sfc\`, `vm-smoke\cap-std2\`).
- PROVEN: a real mapped drive through Check Disk, elevated: "Drive Y: - skipped, it is a network drive"
  (`vm-smoke\cap-elev\ve_check_disk_mapped.png`).
- STILL OPEN, by instruction: the assistant's Unattended prompt and the workflow notice through a real model run
  (a paid API).
- Also proven by the smoke: cold start, single instance and clean exit, limited and elevated; a Defender scan of
  the package; Mark of the Web (the unsigned publisher warning, no SmartScreen block); the helper's UAC start from a
  standard session and a 13-minute helper task; Chrome and Firefox profile backup with the running-browser prompt,
  restore onto another account, and the Chrome bookmark opened there (Firefox's is in the restored places.sqlite,
  its first-run card hid the Library). Not feasible there: a UUP conversion end to end (a 4-5 GB download and an
  hour's conversion on the throttling Mac) and a Windows USB (the Mac passes no USB device to the VM; proven on testpc1
  and a Hyper-V Gen 2 boot).
- DONE 2026-11-15: check A repeated on signed release bytes. On v0.9.3-rc.3's signed zip, built from the
  release commit f2c45ff9 (`E:\SAK-Utility-Test-Scratch\rc3-checkA\`): a Defender scan with no detection, the
  first start from a download with the Mark of the Web, the smoke as a standard user and elevated, the programs'
  Properties and the helper's UAC prompt; then the published v0.9.3 zip itself, downloaded from GitHub in Edge on
  the VM, checked against SHA256SUMS, extracted and started with no SmartScreen page
  (`E:\SAK-Utility-Test-Scratch\v093-smartscreen\`). The plan it followed:
  `E:\SAK-Utility-Test-Scratch\vm-smoke\REPEAT_A_ON_SIGNED_BYTES.md`.
- DESIGN DECISION: the flasher ejects the stick after each flash ("Unmount drives on completion", on by default), so
  a second flash onto the same stick needs it replugged. That is what the setting promises.

### Leftovers of rounds 5 and 4b (2026-11-02)

**Tests and this PC's drives.** `tests/support/test_hardware_guard.cpp` is in every native `test_*`
binary. Without `SAK_TEST_ALLOW_REAL_HARDWARE=1`, which only ci.yml and nightly.yml set, it refuses any
open of a physical drive or of a volume other than the system drive's, from product code or Qt, and any
process whose command line queries a drive, scans or repairs Windows, changes the network or runs the
application, and any request for elevation. The test scripts that run the application exit 77, which CTest reports as skipped. A full
local `ctest` is therefore held off the USB drives by these guards, and not only by reading the tests.
What such a run can still touch:

- `QStorageInfo` (mounted volume names, labels and free space), which asks Windows and not the disk.
  `src/actions/generate_system_report_action.cpp`, `src/core/file_management_file_system.cpp`,
  `src/gui/email_file_scanner_dialog.cpp` and test fixtures use it. Qt's own open of each volume for its
  block size is refused like any other.
- `FindFirstVolumeW` and the PnP device list (`SetupDi*`), which name volumes and disks without opening
  them. The opens that follow are refused.
- The system drive's own volume (`\\.\C:`), by `QStorageInfo`'s block size query, with access 0.
- PowerShell tests run outside the guard. By reading them: the writer CLI tests leave out, without the
  variable, the checks that name `\\.\PhysicalDrive0` and `\\.\C:` (round 5c below), and the Create Image lock
  fixture mocks every storage cmdlet. None queries a real disk.
- `TEMP` and `SAK_TEST_IMAGE_SCRATCH_ROOT`, where the image tests write: whichever drive they name.

What the guard catches: a full run of the T2 labels on this PC, 298 tests, 296 passed and the 2 that run
the application skipped, in 218 s. It has 21 test binaries with calls refused, and each would have reached
a real drive before this. `test_image_flasher_panel`, `test_app_theme` and `test_accessibility_audit` open
every physical drive by building the Image Flasher; `test_drive_scanner`, `test_drive_unmounter` and
`test_flash_coordinator` open every volume; `test_app_theme` and
`test_ai_assistant_panel_tool_dispatch` run the sensor script, and the latter the inventory script;
`test_file_management_file_system` and `test_partition_manager_core` open GLOBALROOT disk paths; the rest
open a volume through `QStorageInfo`. They pass with those calls refused. Twelve test functions that only
the real answer can prove skip, and run in CI.

Decisions the owner may overrule:

1. **CI keeps reaching real hardware.** A hosted runner has no drive anyone cares about, and the real
   sensor and report scripts, the application's start-up and the real drive listing are only proved
   there. Tests fake what they can; a few run the real thing in CI only.
2. **A refused call fails with access denied rather than ending the test**, so a panel that lists drives
   at start-up carries on with none.
3. **An all-day event with no zone rounds to the nearest midnight**, as the owner asked. That is right
   from 11 hours behind UTC to 12 ahead. New Zealand in summer (+13), Samoa, Tonga and Kiribati land a
   day early when the event stores no zone: their 11:00 UTC is the same reading as American Samoa's.
4. **A word in a charset Windows does not know stays as written**, and so does broken encoding.
5. **Has attachments counts what opening the message lists**, which includes a picture in the body:
   a part that is not text, or that names a file.
6. **A button with words on it needs no accessible name of its own.** Qt reads its words, which is the
   rule the audit holds a named button to. The audit used to call such a button missing; adding a copy
   to the 100 or so in the dialogs would only let the two drift apart. A button with only an icon still
   needs a name.

Accessibility audit. The audit lives in `src/gui/accessibility_audit.cpp`; the application's audit mode
and `test_accessibility_audit` run the same code. It now holds a label to its text (a name that does not
contain the words hides them) and an image to a description, and it walks 12 dialogs and wizards beside
the main window: Email Attachments, Calendar, Contacts and File Scanner, File Properties, Image Flasher
Settings, Install Summary, Linux and Windows ISO download, Per-User Customization, and the Backup and
Restore wizards. It cannot reach dialogs built inside the function that runs them, 42 in all:
`partition_manager_panel.cpp` (13, plus `PartitionOperationDialog`, private to that file and built by 14
functions), `network_diagnostic_panel.cpp` (6), `advanced_uninstall_panel_dialogs.cpp` (5),
`file_management_explorer_panel.cpp`, `organizer_panel.cpp`, `wifi_manager_panel.cpp` (4 each),
`advanced_search_panel.cpp` (3), `ai_assistant_panel.cpp` (2), `user_profile_backup_wizard_pages.cpp` (1).
A label whose text is empty when the audit looks and which has both a name and a description would pass
it and hide its text later.

Zones and limits, proved here on synthetic data: `test_pst_recurrence` compares every zone in this PC's
Windows registry with Windows' own conversion, every hour of 2026, UTC to wall clock. It found two bugs in
the conversion: the hour before daylight time starts read as daylight, and a change on New Year's Eve
was judged by the wrong year's rule. `test_email_search_worker` holds the 10,000 limit on a PST.

INCOMPLETE:

- Import of an exported mailbox and ICS into a real mail client: done in round 5c below.
- The real application's accessibility audit over the new dialogs runs in T2 only, by standing rule.

### Round 5c: leftovers, and Outlook and Thunderbird as outside checks (2026-11-02)

**Did past local test runs ask for write access to the owner's real drives?** Measured on this tree with
every T2 label on this PC, the guard on, under `scripts/run_ctest_no_dialogs.ps1`, and a temporary log of every
device-namespace open, refused or not. 298 tests, 296 passed, 2 skipped (they run the application), in 197 s. The log's
263 refused opens are the run's 256 guard lines plus the 7 from the guard's own test, whose children's lines it swallows.

| What was opened | Query only (access 0) | Read | Write |
|---|---|---|---|
| Physical drives 0, 1, 2 | 66 | 0 | 0 |
| Volumes by GUID | 20 | 0 | 0 |
| Drive letters other than C: (D: 55, E: 111) | 166 | 0 | 0 |
| C: (let through) | 56 | 0 | 0 |
| GLOBALROOT partition paths | 0 | 4 | 0 |
| Names no PC has (`PhysicalDrive999`, `PhysicalDrive1023`, `NoSuchVolume999:`) | 0 | 0 | 3 |

The guard's own test adds 7 more, all refused, on names this PC does not have. No open asked for write on anything that
exists. The 3 that did ask are `test_flash_worker`, `test_flash_coordinator` and `test_drive_unmounter`, each proving the
missing-device path. Had one of those names existed, `FlashWorker` would have written the image: they rely on
Windows never numbering a drive that high.

A refused open hides what would have come next, so the rest is by reading, not by measuring. Each query
above has nothing after it that writes: the physical drive opens are `DriveScanner` building the Image
Flasher's list, and that suite empties the list and plants a fake row before anything can flash; the volume
opens ask which disk a volume is on, for drive numbers no PC has; the drive letters are `QStorageInfo` asking
a volume's block size. The GLOBALROOT reads are a size probe, on disks 4, 63 and 99, and this PC's numbered
drives stop at 2. Only `CreateFileW` from a test binary and from Qt is seen: by search, no first-party source
opens a device any other way. Older commits were not replayed.

Two script tests were outside the guard and aimed at the real disk, on every local run since August 2026:
`test_sak_apfs_writer_cli` ran `format-raw --target \\.\PhysicalDrive0 --allow-raw-target` and the same on `\\.\C:`,
and `test_sak_hfs_writer_cli` ran `delete-file-image` on both. By reading, nothing reached either disk for
write: the OS-disk guard in each CLI's `main()` runs first, refuses `PhysicalDrive0` by its number without opening
it, and opens `\\.\C:` twice with access 0 to ask its extents. `--confirm-target` was left out as well, as a second
wall. Those checks now run only in CI, and so does the same shape in T4's `test_partition_manager_live_certifier`,
so a local run no longer rests on a refusal with the drive Windows runs from behind it. Proved with a stand-in
CLI that records its arguments: 3 device paths under the old scripts, 0 under the new. CI still runs them.

`test_bandwidth_tester` tried a real `netsh advfirewall firewall add rule` on this PC on every local run. Unelevated
it failed, and no `SAK_Utility_iPerf3_*` rule is on this PC now. An elevated run would have added one and
removed it. The guard now refuses adding, deleting or setting a firewall rule, 2 refusals in this run, and refuses a
write to the system volume, which it had let through. Its line ends with the access mask and share mode.

Also read-only and run by every local T2 run, outside the guard's list: `Get-AppxProvisionedPackage -Online`,
`Get-ComputerRestorePoint`, `schtasks /query`, `netsh advfirewall firewall show`, `Get-NetAdapter`, `choco list --local-only`.

**How a local test run put boxes on the owner's screen, and why it cannot now.** Running the nightly's Debug suite
here, on purpose, as evidence for its first run, made test binaries raise "zd.dll was not found" boxes on the owner's
desktop. 34 of 287 tests had results when it was stopped, 4 of them that failure. Plain `ctest` resets the error
mode its children inherit: a probe under it read `0x0000` with the parent at `0x8003`, so setting the mode in a
parent does not reach the tests. `ctest --interactive-debug-mode 0` does, and the probe reads `0x0003`. The same
missing-DLL binary then exits `0xC0000135` in under a second, with no box, where it had waited up to 54 s on one.
`scripts/run_ctest_no_dialogs.ps1` runs suites that way on a PC someone is working at, gives every test the offscreen
platform, and refuses `SAK_TEST_ALLOW_REAL_HARDWARE`. The hardware guard sends crash and CRT assert boxes to stderr,
which no error mode reaches. Not covered: a helper program a test starts that is not itself a test binary has the
error mode but not the CRT redirect, and only a test binary's own Qt platform is known to be offscreen.

**Mutation catalogs and the workflows that have never run.** `run_all_mutation_catalogs.py --validate` passes: 61
catalogs. Seven mutants in five catalogs were re-pointed and each was built and run: all killed. `release.yml` and
`nightly.yml` are not on the default branch, so neither has run. Checked on this tree:

- T4 CTest labels, all 28 on this PC with the variable unset: passed. In CI they run with it set, as a standard user.
- The nightly's Debug and ASan job, run here, would have gone red on its first run, and now passes on this PC: 287
  tests, 286 passed, 1 skipped, 955 s. What it would have hit: `C1128` stopping the build in
  `test_ai_assistant_panel_tool_dispatch`; 31 test binaries importing `zd.dll` with only vcpkg's release `bin` on
  `PATH`; four suites looking for bundled tools beside an executable in `tests/Debug`; a reference into a temporary in
  `test_pst_parser` (ASan: heap-use-after-free) and an `error()` read on a success in `test_microsoft_defender_action`
  (a CRT assert in Debug, undefined in Release), both test bugs; and `test_resource_soak`'s 16 MB ceiling against
  30 MB of ASan's quarantine. Run with the offscreen platform for every test, where CI keeps the native one for three.
- `check_partition_manager_release_claims`, certification matrix integrity, commercial gate matrix, tool
  manifest, Qt resources, Apple capability matrix and third-party licenses: pass in this worktree.
- `check_dead_code` passes, 313 files. `cppcheck_whole_project_gate` passes.
- The signing action's input names match its pinned version. The Azure secrets date from 2026-02-27, and
  nothing here can tell whether the client secret has expired.
- `release.yml` built all 297 targets on one runner, about 90 minutes and 17 GB by the T2 shards, against a 180
  minute job and GitHub's stated 14 GB. It now builds what it ships and what readiness runs.

Still not proved: `release.yml`'s smoke steps, which run the app elevated where T2 runs it as a standard user, and
may not run on this PC by the owner's rules. The clang-tidy naming gate and the coverage job were not run here.

**Decisions the owner may overrule:**

1. **A release builds only what it ships and runs**, not the 280 test executables. If a readiness script ever
   needs another target, the build step is where to add it.
2. **Restore Settings starts on the adapter selected in the table.** It listed them alphabetically with the first
   chosen. The confirmation always named the target.
3. **A shown picture sits in multipart/related, and an EML's plain and HTML in multipart/alternative.** The MBOX
   and EML writers share `MimeLayout`, so they cannot differ on this. The rest of each writer is still its own.
4. **A distribution list's members go in a vCard NOTE,** because vCard 3.0 has no field for them.
5. **A single event exports in UTC.** The instant is right in both clients, and it comes back in the reader's zone,
   not Tokyo. A repeating event keeps its zone, because its daylight changes depend on it.

**Outlook, 2026-11-02, on a store Outlook wrote.** Outlook 16.0.20326, in a throwaway PST on E:, in a separate
profile with no account made by `outlook.exe /PIM` where it mattered. All content fictional. The PST held the owner's
address as the organizer of its meetings, so it was not committed, and it is deleted.

- The reader against what Outlook itself reports: 357 items, 0 errors. 326 mail in folders of 6 and 320, 24 calendar,
  2 contacts, 1 distribution list, 2 tasks, 1 note, 1 journal entry. Folder counts, senders, recipients, attachments
  and their Content-IDs, start and end, all-day, location, attendees and their roles, zones, every recurrence pattern
  with deleted and moved occurrences, the journal entry's type, start and duration, task status and dates all match.
- Found and fixed, all things the reader and its own builder had agreed on: every RTF-only body (notes, tasks, journal
  entries) ended in a NUL that reached exports; a contact's picture was never read, so the vCard's PHOTO line could
  never run; a distribution list's members were never read, its card had an empty heading, and exporting it to vCard
  failed. One difference stands: an embedded message saves as `.eml` where Outlook says `.msg`, since the file is one.
- The app's ICS through Outlook's own importer, the whole file into a calendar in the no-account profile: 90 occurrences
  written, 90 read back, 25 of 25 series identical, including a weekly series across this zone's change, a deleted and a
  moved occurrence, and zones east and west of UTC. `Namespace.OpenSharedItem`, which is not the importer, refuses a
  file holding a series and its override. Differences: a single event returns in the local zone (decision 5). The 2
  meetings gain an "Unknown" attendee, because the store holds only an Exchange path for their organizer, so the ICS
  has no ORGANIZER line.
- The raw all-day start on this PC's real zone: local midnight in UTC, 08:00Z in winter and 07:00Z in summer. That is
  what round 5b's all-day rule rests on.

Not proved by that: one Outlook, one zone. Mail items were first saved through the real profile and then moved in, so
they are Outlook's own bytes but not a store written only offline.

**What the Outlook check did to the owner's profile.** Three things went wrong, all recovered, all on this PC:

- Attaching a copy of the sample PST crashed Outlook, an access violation in `MSPST32.DLL` (`0xc0000005`, offset
  `0xf7d60`) with Outlook's own event 2000, "Header verification failed. bidNextB=0, bidNextP=0". It left a data file
  entry with no path in the profile, and Outlook then asked to configure it at every start. It was removed through Account
  Settings, Data Files, and the store count is back to 2.
- `folder.Items.Add` for a mail item saves to the default Drafts, not that folder. 326 fictional drafts sat in the real
  Drafts for about 10 minutes, Outlook connected, before being moved into the PST. Nothing was sent, and Outbox and Sent
  did not change. Nothing here can prove what the server held, or that it caught up.
- `outlook.exe /importprf` opened the real Inbox in a minimized window for about a minute. Nothing was touched in it.

At the end: store count 2, every default-folder count the same as before, a clean `Quit`, and 1 crash in the log.

**Thunderbird 159.0, 2026-11-02, on the capture VM.** A copy extracted from Mozilla's signed installer (hash and
signature checked), headless, with a new profile, no account, and every network pref pointed nowhere, driven through
Marionette from the guest. It read the real converter's MBOX and the real ICS writer's file from the store Outlook wrote:

- MBOX dropped into Local Folders: 326 of 326 messages. Non-English subject, sender, body and attachment name read
  right, attachments are listed, and a picture the HTML shows loads in place, 48 by 48, with no warning and no attachment
  listed. An earlier run on a generated store found that picture in `multipart/mixed`, showing its alt text with a
  remote-content warning; that is the fix in `MimeLayout`.
- ICS: 24 series, no orphans, 90 of 90 occurrences on the instants Outlook reports, 25 of 25 series, with the deleted week
  gone and the moved occurrence on its new date with its own subject and place. Attendees keep their role and reply.

The first run of that check was on this PC, headless, from a scratch copy. It moved to the VM by the owner's decision,
and the VM was restored to its `pre-thunderbird` snapshot afterward.

Not proved by that: one Thunderbird, one zone, and ImportExportTools NG was not used; a dropped file goes through the
same reader.

### Round 6: Partition Manager and the administrator helper (2026-11-03)

**The app could not talk to its own administrator helper from 2026-08-02 until this round.** Since `9aa76892` each
end of the pipe checks which program is on the other end. Each compared a path from Qt, with forward slashes, against
one from `QueryFullProcessImageNameW`, with backslashes. They never matched, so every task handed to the helper failed
with connection error 411. Every test of the check passed both paths in one spelling, and nothing connected the two
for real. A run of the real helper in the VM found it; the first run failed with 411 and the runs after the fix passed.
Fixed in `2a9573e4`. Read anything in this file between those dates that says a helper task worked with that in mind.

**What ran in the VM, on its own throwaway virtual disks.** The MacBook's `Windows 11` VM, 8 new VDIs on SATA, each
found by its exact size and bus right before anything changed it. The app's real code through a throwaway driver that
is not in the tree, with the real helper over the real pipe where marked. No window was involved, so this says nothing
about the dialogs. The VM went back to its snapshot afterward and the VDIs were deleted.

| Test | Result |
|---|---|
| BitLocker Key Backup to exFAT, no consent, in-process and through the helper | Refused, nothing created |
| The same, with consent | Saved, all three kinds of file, and the result and log say not protected |
| To FAT32 with consent | Saved, with the same words |
| To NTFS, in-process and through the helper | Saved; folder inherits nothing and a file is closed to ordinary users (in-process run) |
| To the BitLocker volume whose key is in the backup | Refused |
| `convert.exe G: /FS:NTFS /NoSecurity` as shipped, on a labeled FAT32 volume | Failed: "An incorrect volume label was entered for this drive", exit 4 |
| The app's convert script, labeled and unlabeled FAT32 | Exit 0, NTFS, label kept, file survived |
| Split with a larger free area elsewhere | New partition starts where the first ends, ends where the first used to, file survived |
| Recovery scan on NTFS, FAT32, exFAT as Windows formats them | Each found once, at its true offset |
| BIOS boot repair on this EFI VM's boot disk | Refused before writing: no active partition |
| The same script, its disk selection swapped to a throwaway MBR disk, S: held by another volume | Exit 0, a free letter used and taken away, S: left alone, `bootmgr` and `BCD` on the active partition |
| Defrag on a disk Windows calls `Unspecified`, model `VBOX HARDDISK` | Exit 0, NoErrorsFound |
| Data Recovery on raw `\\.\B:`, 2.08 GB, PDF at 693 MB | Read to the last byte, found, no warnings |
| Data Recovery on a source that will not open | Says it could not read |
| Helper task through the real pipe, 7,200 s asked, sleeping 3,700 s | Ran 3,701 s, succeeded, not timed out |

**How long a whole-source scan takes.** It first tried all three signatures at every byte: 11.5 minutes for those 2.08
GB in the VM, and about 8 MB/s on this PC with its image on USB, more than a week for 8 TB. `b430ffdc` looks for a
signature's first byte first: 45 s in the VM with the same result, and the test's 512 MB image went from 62.5 s to 4.6 s.

**INCOMPLETE, and why:**

- UEFI boot repair's real run. It writes to the Windows that is running, and the VM's OS disk was off limits this
  round. Its script text is tested and the free-letter function it shares with BIOS repair ran.
- BIOS boot repair's positive path ran only with the script's disk selection swapped, because it rightly refuses this
  EFI VM's boot disk. Neither branch was followed by a boot from that disk.
- OS migration, a full format of a large disk, and a clone past one hour were not run. The new limit was proved with
  a sleeping task through the real helper, and each script's limit by test.
- No dialog ran on a real desktop: BitLocker's warning, the Data Recovery notice and Not Added to the Queue are tested
  offscreen.
- The Partition Manager pages' screenshots are not retaken.

**DESIGN DECISIONS:**

- The long limit is 23 days, not scaled to the disk. Scaling needs a guess at the disk's speed, and is wrong on the slow
  one, which is the one that matters. Cancel is what ends a long job. Only layout changes keep a short limit.
- Defrag's script follows its validator: a model name with HDD or HARD counts as a hard disk, since a VBOX disk reports
  `Unspecified`. SSD and NVMe are refused first.
- Boot Repair repairs the running Windows, and the text now says so. Repairing a Windows on an attached disk needs a way
  to find that Windows' system partition, in both firmware branches, plus real boot tests.
- OS migration keeps copying a running disk, and warns so. A snapshot needs per-volume VSS, reading each volume from its
  shadow device and the raw regions around them, rebuilding the layout, and real boot tests. Too large for this round.
- BitLocker Key Backup's no-person routes (AI Assistant, Unattended) refuse FAT32 and exFAT.

**Writer B's items.** B1 limits, B2 wizard options, B3 and B4 Data Recovery, B7 refusals, B8 log text, B9 FAT in the
recovery scan, B10 and B11 APFS, B12 BIOS repair, B13 Split, B14 Check Now, B15 labels and B16 Create Image are fixed. B5 is
a warning only, as above. B6: "certified" is gone from user-visible text in Partition Manager, File Explorer, About, the
writer tools and the assistant's prompt. No claim level changed, and nothing under `certification/` changed.

**What no automated test covers.** Script text is asserted; the scripts themselves run only in the VM. Panel tests prove
what a dialog offers and what it sends, offscreen. Nothing connects a real helper over a real pipe in CI:
`identity_imageChecksCompareTheFileNotTheSlashes` tests the comparison, and this round's VM run is the only end-to-end
proof, which is how the defect above lived for three months.

### Round 6b: Migrate OS and boot repair, and what booted (2026-11-03)

**Migrate OS no longer copies a live disk, and Boot Repair repairs the disk you select.** Migrate OS used to copy a
running Windows byte for byte and warn. It now reads each volume from a VSS snapshot taken at the start, writes a new
partition table with its own identity, and fits the Windows partition to the target, then rebuilds the boot files and
Windows' list of drive letters. Boot Repair of a disk other than the one Windows runs from finds that disk's Windows
and system partition, and rebuilds its boot files, leaving this PC's firmware boot order alone. The code is
`src/core/partition_os_migration.cpp` and `src/core/partition_scripts`.

**How it was proved.** The MacBook's `Windows 11` VM migrated its own running Windows onto throwaway VDIs through the real
inventory scan, planner, queue, validator, executor and helper over the real pipe. The larger UEFI run went through the
real application window, wizard to Apply, driven by the capture harness. The others replaced only the wizard's dialogs,
with a driver that is not in the tree (`scratchpad\round6b`). Each target then started in a separate throwaway VirtualBox
VM with no other disk, and each screenshot came from VBoxManage. The checks from inside ran after signing in as the VM's
Technician account.

The VM's Windows is UEFI, so the BIOS runs needed a real BIOS install first. It was made by imaging that Windows from a
snapshot onto a 100 GiB MBR VDI with DISM, `bcdboot /f BIOS` and `bootsect`. It started in a VM with BIOS firmware and
reported `Firmware: Legacy`, and every BIOS run below had it as the running source.

| Target | Firmware | How filled | Verify | Took | Result |
|---|---|---|---|---|---|
| Larger, 320 GiB, real window | UEFI | Used blocks, then grown | Sample | About 3 min | Lock screen |
| Smaller, 80 GiB | UEFI | DISM image on the target | Sample | 74 min | Lock screen |
| Larger, 120 GiB | BIOS | Used blocks, then grown | Full | 225 s | Lock screen |
| Smaller, 80 GiB | BIOS | DISM image on the target | Sample | 110 min | Lock screen |

Inside each: `SystemDrive` is `C:`, the firmware is the one named, `Repair-Volume -Scan` says `NoErrorsFound`, and `C:` is not
dirty. On the UEFI targets `K:` kept its letter and a marker file, and a marker `.ost` and a marker in
`SoftwareDistribution` were there. The BIOS install has no data volume or recovery partition, so those were not exercised
on MBR. On the larger UEFI target the Windows partition grew to 340 GB, `{bootmgr}` no longer holds `nofirmwaresync`, and
hard links between `System32` and `WinSxS` survived. Everywhere, the first start logs an unexpected shutdown (41, 6008),
because the copy is of a running PC. On the used-block targets, UEFI and BIOS, Windows Search also stopped once at the
first start (7031, 7024), and it was running again when checked. Whether its index needed rebuilding was not looked at.

| Boot Repair | Before | Broken, on its own | Repair through the helper | After |
|---|---|---|---|---|
| UEFI, attached disk | Starts | `EFI\Microsoft\Boot` and `EFI\Boot` removed: "BdsDxe: No bootable option or device was found" | 26 s, temporary letters gone | Lock screen |
| BIOS, attached disk | Starts | `bootmgr`, `Boot` and the MBR's boot code removed: "No bootable medium found!" | 22 s, temporary letters gone | Lock screen |

This closes round 6's two INCOMPLETE boot repair items. The first BIOS attempt proved nothing and is not counted: the
script breaking the disk could not delete `bcdboot`'s files, so the "broken" disk still started. The script was fixed and
the disk that was then repaired really had failed to start.

| Refusal or stop | What happened |
|---|---|
| 20 GiB target | "Target disk is too small for the data on the Windows volume: 28.99 GB in use needs a disk of at least 56.84 GB". The disk stayed RAW |
| VSS service disabled | "Windows could not take a snapshot ... Nothing was written". The disk stayed RAW |
| VSS service disabled, check box ticked | The warning, and the copy goes ahead. Cancelled at 20 s, with the target left offline |
| BitLocker on `K:` | Refused by the queue. With the queue skipped, refused by the script: "K: is encrypted with BitLocker, so nothing was written" |

**What the first runs found, each fixed:**

- A snapshot taken the ordinary way is not the volume. Windows' Shadow Copy Optimization Writer deletes from it what the
  registry lists under `FilesNotToSnapshot`, which on this VM included `*.ost` under each profile's Outlook folder and
  all of `%windir%\SoftwareDistribution`. A target built from such a snapshot silently loses Outlook's cache, which can
  hold mail that has not synced. The migration disables that writer for its snapshot set.
- The VM's Windows is in the Compact state. A plain DISM apply stores files whole, so the image route ran out of room on
  a volume sized for the used data, with exit 112. It now applies with `/Compact` when the running Windows is compact,
  and what a smaller target has spare is shared between the new volume and the image.
- A snapshot device ends at the last cluster, so the backup NTFS boot sector past it cannot be read from there. It is
  written from the first sector, which is identical.
- DISM's default exclusions include `Windows\CSC`, the Offline Files cache, which can also hold work that has not synced.
  The capture uses that list without it.
- A failed Partition Manager job's message was "Command exited with code 1", with the script's reason only in the log.
  The message is now the script's own words.
- The whole script is 52 KB, past what a command line can hold. A long script now reads itself from standard input.
- Asking a snapshot a second time is not a check. A snapshot keeps no copy of a free cluster or of the page file, so what
  it reads there follows the running volume. The first migration through the real window stopped with "Verification found
  a difference at target byte 228065280": cluster 128 of `C:`, a free cluster Windows had just given to the prefetch file
  of the snapshot service itself. Comparing only clusters in use was not enough: a Full run stopped at a cluster of
  `pagefile.sys`. The copy was right both times, and the earlier driver runs passed by the timing of what Windows wrote.
  The copy now keeps a 64-bit checksum of what it read, block by block, and verification reads the target back against
  those: every block in Full, 64 spread over each partition in Sample. A copy made with no snapshot now gets verified
  too, which it could not before.
- On MBR a smaller target stopped with "The target disk's volumes did not appear after it came online". A raw partition
  is hidden so that Windows does not offer to format it. GPT has an attribute for that. MBR only has a hidden type, and
  that leaves the partition with no volume at all. Each partition's type now changes just before its format, and in the
  VM the volume came in under a second, the format took three, and no format prompt came up.

**The desktop check found two things no earlier test could.** Both came from looking at the capture harness's work in
the VM, and both are fixed.

- Every plain button in the application drew in the disabled grey, on or off, because the theme's `:disabled` went on
  the last selector of `QPushButton, QToolButton`. In the wizard a Finish that was off looked the same as a Cancel that
  was on. They now draw in the theme's colour. Every dialog in the application changes look, so existing pictures of
  dialogs are out of date.
- Qt's accessibility press on a tool button runs what it does inside the UI Automation call, so a wizard opened from the
  Partition Manager sidebar held every later UI Automation request until it closed: 25 second timeouts on every read. The
  sidebar actions, the context menu actions and Apply now queue what they do, and UI Automation read the wizard and
  Apply's review at once. Tool buttons on other panels that open a dialog behave as these did, and are not changed.

The BitLocker warning on an exFAT drive, both wizards' pages and both boot repair prompts were looked at in the real
application in the VM. The Copy Disk wizard still lists the disk Windows runs from as a target. The validator refuses it
after Finish ("Payload target disk is system, boot, read-only, dynamic, or Storage Spaces"), so nothing can be written to
it, but the wizard could say so sooner.

**CI now connects the real helper.** `test_elevated_helper_connection` copies itself beside a copy of the helper, as
`sak_utility.exe`, starts the helper the way the application does, and runs a harmless task over the real pipe. In the VM
it passed, and with the August path comparison put back it went RED with broker error 411. Its first T2 failed: CI's
suite runs under a standard-user token, where `runas` needs a consent prompt that nobody on a runner can answer, and it
waited two minutes and read as declined (broker error 409). So ctest skips it there and an elevated CI step of its own runs
it, and fails if it skipped. That step proves an elevated client and the helper accept each other on the runner. A
standard-user client getting past a real consent has only the VM runs as proof.

**Cancel.** A real Cancel through the helper stopped the script at once. The two snapshots were listed for 361 more
seconds and then gone, with nothing cleaning them up: they belong to the process, and Windows releases them when it
ends. The target stayed offline, which the wiki says.

**INCOMPLETE, and why:**

- Physical drives, NVMe and 4Kn. Every run was on VirtualBox SATA VDIs. This round had to leave the 8 TB and NVMe drives
  alone for round 7.
- Real firmware boot order, Secure Boot and a TPM in the target. The target VMs had neither, and each had one disk.
- A Windows 10 `bcdboot` with no `/nofirmwaresync`, and so the `/addlast` branch. It is text-tested only.
- Windows Recovery and a data volume on MBR, because the BIOS install has neither.
- A source with ReFS or FAT data volumes, OneDrive placeholders on the image route, a domain-joined source, a dual-boot
  source, and a real writer failure from SQL Server or the like.
- What a Cancel leaves when it lands while the target's SYSTEM hive is loaded or the snapshot has its temporary letter.

**DESIGN DECISIONS:**

- A target at least as large as the old Windows partition gets the used blocks from the snapshot and then a grown volume.
  A smaller one needs an NTFS relocator or a file-level copy, and DISM is Microsoft's own, so a smaller target goes through
  a DISM image. That image needs room on the target, so a target is refused unless it holds the used data, 5 percent or
  2 GiB of room, and an image reckoned at three quarters of the used data. **This is narrower than "refused only if too
  small for the used data".** A target that holds the data but not the image is refused with the number. Taking the image
  to a third disk, or to the source's free space, would close that gap: a folder choice in the wizard, plus cleaning it up
  after Cancel. Not done this round.
- Verification checks what reached the target, not what the source says now. A read from the source that returned wrong
  data and raised no error goes undetected. Asking the source again could not catch that reliably either, as above.
- BitLocker on any source volume is refused with the reason. A shadow device reads decrypted, so a copy would put a
  customer's data on the new drive unencrypted without saying so.
- Copying without a snapshot is a check box on the Options page, off by default. The script cannot ask anyone, so it stops,
  says why, and says where the box is. A smaller target refuses even with it ticked.
- Windows Recovery: the script points the new Windows at the recovery partition copied to its own disk, and it stays off
  until `reagentc /enable` is run once from the new disk, which the wiki says. In the VM that one command gave `Enabled`.
- bcdboot takes `/nofirmwaresync` where it has it, so this PC's boot order is never moved to a disk that is only attached.
  On a Windows whose bcdboot lacks it, `/addlast`.
- The bcdboot used is this PC's, never the one on an attached disk: running a program from a customer's disk with an
  administrator token would run whatever is on it.
- A disk with two Windows installs is refused rather than guessed at.
- A disk with extended or logical partitions, a dynamic or Storage Spaces disk, a Windows that boots from another disk, and
  a pair of disks with different sector sizes are refused, each with its reason.
- On MBR a partition gets a drive letter from this PC in the second before its format. The script uses that letter and
  takes it away at the end. Only AutoPlay's notice came up on screen.

**What no automated test covers.** The scripts' real work runs only in the VM. `test_partition_os_migration` plans, reads
the script's text, compiles its C#, and runs the copy and read-back code on ordinary files. The bitmap read, the snapshot,
`bcdboot`, DISM and every partition change have only the runs above as proof. No claim level changed, and nothing under
`certification/` changed.

**Writer B's B5 and the owner's defect 3 are closed.** Round 6's design decisions above about both no longer apply.

### UI review round 1: one theme, readable in light and dark (2026-11-04)

An independent review of every screen in light and dark (`findings-light.md`, `findings-dark.md`, 2026-11-04)
found 50 light items (S1-S26 systemic, F1-F50) and 24 dark ones (D1-D8, DF1-DF16). Fixed at the theme level where the
cause was shared, so both themes take each fix.

**Theme.** Check boxes show a tick (a style sheet cannot load a data: URL), partly checked a dash, a chosen option a
dot, and item-view boxes match. Selected input text, disabled inputs, placeholders, the focus frame in item views, row
selection (one opaque shade, no per-cell pieces), spin-box height, plain containers in white dialogs, link buttons in
the status bar, submenu arrows, border and fill shades, header weight while a row is selected, and File Explorer's
chrome states. In dark, plain buttons keep the primary fill (the dark QWidget rule came after the button rule) and
progress bars use the dark border.

**Contrast tokens (WCAG AA 4.5:1 for text, 3:1 for a control outline), darkened or lightened the least, same hue.**

| Token | Before | After | On |
|---|---|---|---|
| kColorTextMuted | #64748b, 4.36:1 | #606f85, 4.68:1 | page #f3f5f9 |
| kColorSuccess, kStatusColorSuccess | #16a34a, 3.02:1 | #117f3a, 4.67:1 | page |
| kStatusColorWarning | #d97706, 2.92:1 | #a65b05, 4.67:1 | page |
| kColorWarning | #ea580c, 3.26:1 | #bf480a, 4.64:1 | page |
| kColorError, kStatusColorError | #dc2626, 4.42:1 | #d62323, 4.67:1 | page |
| Primary button middle stop (white text) | 3.21:1 | 4.54:1 | white dialog |
| Selected tab gradient middle (white text) | 3.73:1 | 4.54:1 | white |
| Check box outline | #94a3b8, 2.56:1 | #7d8fa9, 3.02:1 | page |
| Dark check box outline | #475569, 1.9:1 | #60738e, 3.02:1 | dark page |
| Dark success / amber / warning / error / running / violet / error text | light values | #16a54b, #d97706, #f36013, #e66767, #5e8cf0, #a476f3, #e65757, each 4.5:1 or more | every dark surface |
| palette(dark), File Explorer secondary text | #94a3b8 light, #64748b dark | kColorTextMuted, kColorDarkTextSecondary | base |

Secondary, success, danger and Discord button stops moved the same way where white text was under 4.5:1. The unused
pause button tone is unchanged.

**Layout.** One Log switch per tool tab, at the left margin under the page (under the sub-tabs on Email Tools,
Application Management and Network Management), through `addLogFooter`. Image Flasher's step buttons are a fixed
footer. Sub-tab margins, form label columns, header labels that fit, rows that fit their editors, hidden form rows.

**Copy.** One dash style (" - "), no "[x]", "[OK]", "[shield]", "[save]", "[FOLDER]", "(i)" or "(!)" stand-ins, plurals that
agree, the About date, the converter's totals, drive names as Windows shows them ("Local Disk (C:)"), picked folders
with backslashes, install dates as dates. One wizard style (ModernStyle) for every wizard: left to Windows, the
Partition Manager wizards used the Aero frame in light and Qt's classic one in dark. The email ribbon's Attachments
button is named "Browse Attachments" for screen readers, apart from the Attachments tab.

**Stress test.** A 1-minute run kept going in the capture VM: a memory pass over gigabytes never checked for the end
of the run, and the stress threads crowded out the window and the run's clock. Passes check every 8 MiB; stress threads
run below normal priority.

**Not changed, by decision.** The Vulnerability Scanner's findings table is wider than the window and scrolls (F18).
Help and About have no Log switch: they log nothing. Faint File Management and Email Tools tab artwork (S25), tabs
half under the scroll arrows, and remaining items listed in the round's report are open.

**What no test here covers.** Pixel tests run offscreen on Qt's Windows 11 style, not on a real display. The proof
pictures from the MacBook VM are the check of what a person sees. The stress fix is unit-tested at the pass and thread
level; a full 1-minute run in the VM is the end-to-end check.

### Round 7: Partition Manager's certification now tests the app (2026-11-04)

**The old rows tested Windows and VirtualBox, not this app.** Evidence from before this round ran Windows' own commands, and much of it assumed a helper task worked during the months it could not (Round 6). Every row now goes through the app's own request building (`src/core/partition_operation_requests.cpp`), its controller and queue, and the real `sak_elevated_helper.exe`, from a client under a standard-user token, and a separate script reads the disk back. Old evidence stays in git and cannot be selected. `docs/PARTITION_MANAGER_CERTIFICATION.md` describes the rows, the levels and the procedure.

**No claim changed.** The level is `CodeCompleteOnly`, 0 of 12 and 0 of 18, until the final run. Trial evidence stayed in scratch.

**What the real path found.** Each of these was broken for a person using the app, and no earlier test could see it:

| Found by | What was wrong | Since |
|---|---|---|
| Every row | Apply was impossible from an unelevated app, because BitLocker and dirty state read as unknown and blocked it | always |
| `vhd.empty-style-conversion` | Empty GPT refused for its reserved partition, empty MBR stopped with an error | always |
| `vhd.partition-clone-region` | Copy Partition failed at the end of every mounted NTFS volume, and read it live | always |
| `vhd.clear-disk-wipe` | Wipe and full format on a thin disk failed with "Not Supported" after the disk had been cleared | always |
| Six backup-and-restore rows | Move, Allocate, Cluster Size, Primary/Logical, Volume Serial and Dynamic to Basic all stopped on NTFS | 2026-07-22 |
| `external.bitlocker` | One locked volume stopped every Apply, including the one that would unlock it | always |
| `vhd.recovered-partition-restore` | Windows blanks the start of a new partition, so a restored partition read as empty | always |
| `external.file-level-data-recovery` | Raw scans were always called partial, raw restore was impossible, the first JPEG was lost in NTFS's upcase table | always |
| `external.dynamic-to-basic` | Dynamic disks were missing from the table, so conversion could not be reached, and its diskpart lines were one line | always |
| `external.primary-logical-conversion` | A read-only partition could not be copied | always |
| `external.ssd-secure-erase` | Every disk scanned with no media type, so HDD defrag was refused on a hard drive whose name does not say so, and an SSD wipe never warned it is not a purge | v0.9.1.8 or before |

**The trial.** MacBook VM `Windows 11`, throwaway VDIs, through the real path. Commits differ between rows, because code changed as rows found things, and each row was checked against the digest it was built from.

| Row | Ran on | Result |
|---|---|---|
| The twelve `vhd.*` rows | VHDX in the VM; `vhd.clear-disk-wipe` on a throwaway VDI, because every VHDX reports thin | Accepted |
| `external.file-level-data-recovery`, `bitlocker`, `bitlocker-mutation`, `allocate-free-space`, `partition-move`, `cluster-size-change`, `primary-logical-conversion`, `volume-serial-number` | VHDX in the VM | Accepted |
| `external.dynamic-to-basic` | Throwaway VDI on SATA, because Windows will not make a VHDX dynamic | Accepted |
| `external.os-migration-reboot` | Running Windows to a throwaway VDI, which then started alone under UEFI with the source's marker | Accepted |
| `external.boot-repair-uefi`, `external.boot-repair-bios` | Throwaway VDI: it starts, its boot files are broken and it does not, the app repairs it from another Windows, and it starts again alone | Accepted |
| `external.system-mbr2gpt` | A BIOS Windows converted while running from it, then started under UEFI | Accepted |
| `external.ssd-retrim`, `external.ssd-secure-erase`, `external.hardware-wipe` | Throwaway VDI that Windows reports as SSD | Accepted, as a virtual machine only |
| `external.usb-removable` | Throwaway VDI behind a virtual USB controller | Accepted, as a virtual machine only |
| `external.hdd-defrag-execution` | Ran on a VDI, which Windows reports as `Unspecified` | Refused, correctly: it accepts only a real hard drive, and has not run on one |

One BIOS repair run is set aside: its last proof reached sign-in only after Enter was pressed at "Your PC couldn't turn off properly", because the rig had pulled the power on the proof VM before it. The rig now shuts proof VMs down from inside, and the rerun passed with nobody touching it.

**Real drives did not run.** The Seagate Expansion Desk 8 TB and the NS-PCNVMEHDE(-C) 256 GB adapter cannot reach Windows through VirtualBox on this Mac. Under root both showed `Captured`, but macOS refused authorization (`irc=0xe00002eb`), Windows' `USBSTOR` failed with Code 10 (`0xC0000001`, `0xC000000E`), and xHCI reset every two minutes. On a USB 2 controller VirtualBox refused both, `VERR_PDM_NO_USB_PORTS`, as SuperSpeed devices. A raw-disk link was not tried, by decision: it would write to real drives while showing Windows a `VBOX HARDDISK`, and only count as a virtual machine. Nothing was written to either drive. The device rows wait for disposable physical PCs.

**A physical PC as a target.** `-PcFile` sends the rig over ssh and scp instead of VBoxManage. The rows refuse any machine that is not a VirtualBox guest or named as disposable by its own id and typed words, the rig refuses a PC file that names the machine it runs on, and a board with no id of its own cannot be named. Boot rows and the virtual disk groups stay on the VM rig. It was tried for real with the VM standing in for a PC, over OpenSSH by key: the session came up elevated, PcPrepare checked it, a deploy, a refusal to pin the disk that runs Windows, and one row through the elevated task with its evidence back and verified. That row reports a VHDX in a VM, and nothing about hardware. No physical PC has run it.

**The defrag row accepts only a real hard drive.** Windows reports a VirtualBox disk's media type as `Unspecified`. Its check stays. The level for virtual machines now means every row a VM can run, and lists that row as not run.

**T3 checks the source digest.** A clean checkout rebuilds, so it cannot check a binary's hash. `scripts/partition_manager_code_digest.py` hashes every tracked file but docs, Markdown, evidence, workflows and tool configuration, with CRLF read as LF, and T3 checks evidence against it and against the commit being in this history. Docs and the site may change after a freeze. Code may not.

**What no test here covers.**

- No row presses the panel's dialogs. They reach the same request functions, and `test_partition_manager_panel` tests what they queue.
- The consent prompt is answered by Windows policy in every row, and each report says so. No row shows that a person pressing Yes behaves the same.
- A spanned dynamic volume is refused at Apply and no row exercises it.
- Nothing is signed. A forged set of evidence, consistent with itself, would pass.
- The plain-button sweep protects the click path, and was not measured again with a real screen reader.
- The raw device length and the whole-sector read in Data Recovery have no unit seam, so only `external.file-level-data-recovery` proves them. Each was broken in the source and the row run in the VM: it failed on both. The second survived until the row's fixture got a PDF that starts off a sector boundary, inside a file that is not one.
- `scanCurrentSystem(false)`, used by the AI actions, stays strict and was not moved to the new preflight.
- Internal SATA, NVMe and SMART have run on nothing.

### Round 8: what the review capture found when it drove the app (2026-11-05)

The review capture (`observations.json`, 2026-11-04) drove the real app in the MacBook VM `Windows 11` and found
functional defects behind its pictures. Each was reproduced first in the VM with the review package (03a63bbc), then
fixed, unit-tested, drilled (the fix broken in the source, the named test red: 58 of 58) and run again in the VM with
packages built from the fixed commits (81932cc3, fa97c091, aaf96ecf). Four functional items the UI review left (F17,
F33, F39, F48) joined the round. Proof pictures are in `E:\SAK-Utility-Test-Scratch\round8\proof` on the build PC.

| Item | What was wrong | Cause | In the VM after the fix |
|---|---|---|---|
| #40 Backup Wizard | Backup Settings showed Finish, which closed the wizard with nothing backed up | Execute Backup was added only when Settings was left, so Settings was the last page | Four sample profiles backed up to D: ("Backup completed successfully", 0 errors), then restored through the restore wizard ("Restore complete", 17 files, 0 errors) |
| #40, found | Every backup ended "not everything was copied", 12 errors in the VM | Windows' hidden `Documents\My Music`, `My Pictures` and `My Videos` links counted as errors | Same run: the links named as skipped; any other link still counts (B7-20) |
| #1 Disk scan | A standard scan with five or more drive letters timed out and listed no disks | `Get-BitLockerVolume` waits about 5 s per volume before refusing a standard user | Six lettered volumes, scan done in about 5 s |
| #79 Dynamic disk | Listed last, below the fold | Not as reported: it was in every scan. Disks were listed in discovery order | Disk 1 (dynamic) right after Disk 0 |
| #80 Erase SSD | An SSD read as Unspecified and was refused | Media type joined by model name; every disk is `VBOX HARDDISK` | Media type SSD, "Ready: queue ReTrim plus clear-level wipe" |
| #77 Manage BitLocker | "Unknown until Apply" in a standard session, so Unlock could not be offered | A standard scan cannot read BitLocker | Opening it read E: with administrator rights: "Protection on", "Unlocked" |
| #41 Windows USB | "No drive letter appeared" | The build relied on automatic mounting | Reached "Extracting Windows files" |
| #3 Restore Disk Image | "Target disk size is unknown" on every disk | Disk rows carried no size | Confirmation names the image and "Target: 128.00 GB" (answered No) |
| #70 Flash | "Failed to delete mount point", stick left without its letter | Disk set offline before its volumes were locked | Raw flash of a fresh FAT32 stick with a letter: "Flash completed successfully" |
| #39 Flash | Stick left offline, eject error 21, "Speed: 0.0 KB/s" (F48) | Brought online while the writer still held it; no retry; speed baseline 0 | Same run: "Ejected (safe to remove): 1". Speed is unit-tested only |
| #62 GParted, SystemRescue | "aria2c exited with code 22" | SourceForge refuses a browser user agent; code 22 unnamed | GParted at 76%, 68 MB/s |
| #75 Download progress | 0%, no size or speed for a whole download | aria2 1.37's sizes end in "B" and were not read | "22.5 MB / 6.07 GB", 3.2 MB/s |
| #63 Browse ext | "Unable to read ext inode" | Raw volume refused an unaligned seek on a read-only handle | Root of Rig M's ext4 listed |
| #81 Recovery scan | Findings in the status bar, log empty; the live E: listed as lost | Helper output forwarded as progress; scan did not know live partitions | Findings in the log; "Partition 2 ... is not lost"; two deleted volumes found |
| #42 Check Disk | FAT32 U: "Scan failed (not supported)" | `Repair-Volume -Scan` reads NTFS and ReFS only | "Drive U: - not checked: it is FAT32 ... Run chkdsk U: (without /f)" |
| #74 Advanced Uninstall | Ticks lost when the search changed; a provisioned app listed twice unexplained | Table rebuilt without its ticks; provisioned row unlabelled | 7-Zip and VLC ticked under two searches, both in the batch |
| #60 Offline bundle | Failure only in the log; status bar stuck at 80% | Progress counted successes only | "Incomplete: 9 succeeded, 1 failed / Failed: adobereader (checksum ...)", progress gone |
| #59 Screenshot Settings | Eight blank pictures | Window pixels copied from a compositor-drawn window | 12 of 15 real, distinct pages. The first fixed run saved every page after the first as System > About (found): fixed by waiting for each page to be drawn. Installed apps, Gaming and WiFi are reported as failed pages: the VM has no Wi-Fi adapter, and the other two never left the page before within three 10 s tries (not investigated further) |
| #2 Data Recovery | Disabled with nothing selected (also Disk Benchmark, Make Bootable Media) | Needed a target it does not use | Data Recovery Source opened with nothing selected |
| #52 Migrate OS | First disk preselected even when too small | No plan check | Disk 2, 128 GB, preselected |
| #56 Disk table | Free space at the start of a disk listed last | Partitions then gaps | Rows in disk order, as the map |
| #30 File Explorer | Details spoke for Home while showing C:\SAK-Samples | Target kept when a path left it | Local Disk (C:) selected, Root C:/ |
| #18 Advanced Search | Folder tree opened expanded | Root expanded on load | Starts closed |
| #76 Advanced Search | Unread files only in the file log | Reasons not passed on | Unit-tested; the harness could not drive the search tree |
| #47, F39 SMART | "could not be determined for this drive"; Type blank or "ATA"; "N/A" and "--"; raw smartctl text | Fixed string; two markers | "PhysicalDrive0 (VBOX HARDDISK): ...", one "N/A", USB adapter named |
| #15, DF14 Hardware | Uptime 0 min, battery health 0.0%, "(0/0 slots)" | PowerShell 5.1 writes dates as `/Date(ms)/`; no health reported; the slot text went in 74ca2860 | Uptime 11 min, "health unknown, On AC power" |
| #37, F48 Port scan | Response 4021 ms with a 3000 ms timeout | Banner wait counted in the response time | 7, 4 and 2 ms with banner grab on |
| F17 Thermal | "0 degC", bars "0 / 100" for N/A | Unread sensor shown as 0 | "N/A" labels and bars |
| F33 Recovery wizard | Finish enabled with "I understand" unticked | Acknowledgement on the page before Finish | Review: Finish disabled with the box unticked, enabled once it is ticked |

**Not as reported.** #79, above.

**The capture harness.** Its privacy gate (site repo, `scripts/capture`, not committed) read a version such as
2.0.35.0 as an IP address and refused the picture. It now accepts a dotted number shown as a version and still refuses
a public address: `Test-PrivacyRules.ps1`, 17 cases under PowerShell 7 and 5.1, four drills red. Every proof picture
above passed it.

**Found on the way, still open.** The Migrate OS review page's "Blocked:" reason sits in a label too short for it and
is clipped. The restore log prints its summary twice and leaves the current-file bar at 94%. Manage BitLocker offers
Suspend and Resume together for a protected volume. Check Disk's summary says "0 could not be checked" beside a drive
it names as not checked. The Linux ISO dialog's version line still nests brackets (F49). The nightly workflow that
runs the live download check is not on the default branch, so it does not run on schedule until `dev` is merged.

**What no test here covers.** The raw volume seek, releasing a flash's handle before bringing the disk back, the
per-volume BitLocker wait and Settings' drawing are Windows behaviour with no unit seam; the VM runs are their proof.
The BitLocker read's consent prompt was answered by Windows policy in the VM (`ConsentPromptBehaviorAdmin` 0), as in
the certification rows; nobody pressed Yes. The live download check fetched the start of each fixed catalog entry
from the build PC, not a whole image. Internal SATA, NVMe, real SMART and a real Wi-Fi adapter have run on nothing.

### UI review round 2: the stress test, the re-check's regressions, and testpc1 (2026-11-05)

**The stress test.** Round 1's fix was not enough. In the capture VM a 1-minute run took 266 s to stop, a second was
still going at 300 s, and Full Suite's stress step ran 37 minutes; on testpc1 two runs were still going after 7 to 8
minutes, and the window stopped answering UI Automation. MSVC runs `std::async` jobs on the process's shared Windows
thread pool, which lets one busy thread per logical CPU run at once, and the CPU-bound stress jobs filled it. Windows
delivers incoming COM calls such as UI Automation's through that pool, and Qt reads a child process's output through
it, so the CPU temperature read that the run's clock made every 5 s never returned. Proved on this PC on two pinned
cores, without the app and without a stress run: with one spinner per CPU plus one on `std::async`, a pool job had not
started after 8 s and a QProcess round trip had not returned after 15 s; on threads of their own, 0 ms and 25 ms. Every
stress job now runs on a thread of its own (`DedicatedThreads`), the temperature is read on its own thread and gives
up when the run ends, and the clock waits on nothing but itself. The CPU benchmark's parallel pass left the pool too.
Unit tests measure the wall clock on short runs: a 6 s run ends within 2 s of 6 s while the read hangs, and Stop at
1 s ends a 1-minute run within 2 s.

**The stress test on testpc1, from 333199b2's package.** Runs ended on time: 60.7 s for 1 minute (twice) and 300.7 s
for 5. The harness's UI Automation waits still did not return until each run ended, so Stop was never pressed. A probe
in the console session found the app's window answering at once (WM_NULL 0 ms, a UIA read 0 to 3 ms), and the whole
below-normal half of the machine starving: the harness and the probe run from Task Scheduler at BelowNormal, and so
did the app they started, and a `cmd /c exit` from that class took 19 to 35 s, against 37 ms from a Normal process.
CPU-only and CPU-plus-memory runs were alike (commit 4.5 and 13.2 of 16.8 GB, no page reads), so memory was not the
cause. Sampled over ssh mid-run, the stress threads had base priority 5 and current priority 7: Windows had boosted
the below-normal threads by 2 while the app had the foreground, above every BelowNormal process at 6, the thermal
reading's own PowerShell included (every poll timed out during the run). The stress threads now run at idle
priority with boosting off. `aBelowNormalThreadKeepsRunningWhileTheStressRuns` reproduces the relation without a
foreground window: with the old priority, 150 ms of below-normal work took 5218 ms while the stress held both test
cores; at idle priority it takes its own time.

**The stress test on testpc1, from 7c5a7186's package (idle priority).** A 1-minute default run (CPU and 8.8 GB of
memory) ended 60.5 s after Start. The harness, still at BelowNormal, read "Elapsed: 00:25" through UI Automation 25 s
after Start, with no OCR fallback. A 5-minute run was stopped through the Stop button when the harness read
"Elapsed: 00:15": the app logged the run's end 16 s after its start, the harness read "Status: FAILED - Cancelled by
user" within 1 s of its click, and the window's picture shows it. The thermal reading's PowerShell, which timed out on
every poll during a run before, timed out on none. The Thermal Monitor then read CPU and GPU "N/A - not reported by this
PC" (testpc1's ACPI zone answers not supported, and it has no NVIDIA GPU) and the hottest disk 45 C. SMART read the
Seagate WARN with "Pending sectors awaiting reallocation: 16", the SK hynix PASS, and the enclosure N/A ("SMART cannot
be read through this drive's USB adapter"). Both USB disks are linked at High Speed (USB 2, 480 Mb/s) although both
are USB 3 devices (bcdUSB 3.20 and 3.00), which is why D: BENCH reads at 28.7 MB/s.

**Regressions from round 1.** R1: the disk map's legend shares the Log switch's row and the map keeps room for three
disks. R2: a size bar's label takes the colour with the higher WCAG contrast on its fill, and a mid grey that neither
text colour reads on (the lightened unallocated shade, 4.26:1) is darkened only as far as AA needs. R3: Qt's Aero back
arrow is kept hidden, and every Partition Manager wizard page has a subtitle, so all wizards title pages in one header.

**What testpc1 found.** SMART read FAIL for 16 pending sectors on a drive whose own check passed; FAIL is now only the
drive's own verdict, counts are WARN, and the Health cell says why. Thermal said a bare N/A; it now says why, reads the
thermal zone through the counters a standard user may read, no longer loses every reading when a disk refuses a
standard user, and takes a drive's temperature from the SMART scan when Windows gives none. Timed on testpc1 itself:
its USB NVMe enclosure (Best Buy NS-PCNVMEHDE) takes 12 to 17 s to answer a reliability-counter request, with
temperature 0, and its ACPI thermal zone answers WBEM_E_NOT_SUPPORTED. Every poll ran out its 10 s limit, so the
internal NVMe (36 C) and the Seagate (43 C) read N/A too. Each CIM request now has a 2 s limit; a disk out of time says
"did not answer in time"; a disk with no reading is not asked again, remembered by its unique ID (or serial), until a
disk arrives or leaves or a hardware or SMART scan runs; and "not supported" reads as not reported. The script then runs
in 4.8 to 5.9 s cold on testpc1 and 2.7 to 3.1 s once the enclosure is skipped.

**The disk benchmark on D: BENCH.** It uses no shared pool. It is slow because the thermal poll kept asking the same
USB enclosure for its counters: on testpc1 a 512 MB write-through to D: took 27.6 s alone, twice, and 376 s while a loop
asked that disk for its counters. The 3eccb7c5 package's logs show the run created its 1 GB file and finished the
sequential read, then spent 9 minutes in the sequential write until the capture closed the app. From 333199b2's
package the run on D: finished in 7 min 22 s: 54 s to create the file, 107 s for three reads, 161 s for three
write-through passes, and 120 s of timed random passes, at 28.7 MB/s read and 19.1 MB/s write. A raw baseline with
nothing else asking the disk gave the same, 28.7 and 18.9 MB/s, so nothing contends for it now. The enclosure reads far
slower than in the 3eccb7c5 pass (730 MB/s, unbuffered in both builds), so its link has changed since then.

**Functional leftovers from round 8.** Check Disk Errors counts an unsupported drive with the ones it could not check.
The restore log prints its summary once, and both profile pages finish their bars. Manage BitLocker offers only the
action that applies, and a suspended volume, which read "Protection off" and could not be managed, reads "Protection
suspended" and offers Resume. Advanced Uninstall no longer leaves a 0% bar. The Migrate OS review scrolls instead of
cutting its "Blocked:" reason. F49 was confirmed fixed by the re-check.

**Not reached this round, with what each needs.** F16 (a fixed-width symbol column per suite step), F21 (popup width
caps on the AI combos), F23 and F24 (one scrolling File Explorer details column, Details wording), F27 (one Close tone
across six dialogs), F28, F29 and F31 (a monospace block in the log window for box reports and scripts), F30, F32, F35
(empty-state text on four tables), F36 (picker start folders), F38 (one byte formatter in the duplicate summary), F40,
F41, F46; S7, S15 (contacts, Vulnerability, defrag and properties cells), S17 (three forms' label columns), S21 (File
Explorer Properties, Advanced Search results, File Organizer target), S25; N6 to N9, N12 to N18; DF10, DF11, DF12;
Screenshot Settings' Wi-Fi page on a PC with no Wi-Fi adapter, and its Installed apps and Gaming pages, which need the
VM. F18 is unchanged by round 1's decision. Round 1's untested fixes (S17 Static IP and DNS, S21 pickers, S22 finish
messages, DF7, DF8, DF9, DF14, the flasher warning title, the network icon) still have no test.

**What no test here covers.** The stress fix end to end (a 1-minute default run, Stop, and UI Automation answering
while every CPU is busy) and the thermal and SMART behaviour on real sensors were proved on testpc1 (above), not by a
test here; nor is the foreground boost itself, which needs a real foreground window. The thermal script's own
handling of a CIM time-out, "not supported" and each disk's UniqueId is checked here only as text; it was run on
testpc1 by hand (timings above), and the real-script test runs only where real hardware is allowed. The hidden Aero
arrow has no test: Qt creates it only in a real DWM window, never offscreen. The ISO save paths, the Linux ISO ready
text, the traceroute plural and the context chip's text have no test either.

### UI review round 3: recovery, Windows USB, Verify, the dark re-check, and the mediums (2026-11-05)

From review 2's capture (`observations.json`, `still_broken` and `worse`), the light and dark re-checks and round 2's
open list, on dev at 99ac494a. Commits 2bd18d45 to de6c7c2b. Every fix has a test, and every test was drilled red with
its fix broken in the source (62 drills; the capture harness's 4 below). The proofs ran on testpc1 through the window
with the capture harness.

**Partition Recovery.** The scan never wrote anything, and it did not propose the capture's write-back: that page
takes what a technician types, and the capture typed a live partition's place (1048576, 1073741824). Writing it was
already refused twice, by the queue validator and by the helper's script before New-Partition; neither had a test
that ran it, and the validator's end could wrap round on a huge typed size. What the scan reported was wrong. A boot
sector at a 1 MiB step that did not start a live partition read as a candidate, so one inside a live partition (a
disk image stored on it) or a lost volume whose size runs into a live one was listed as lost. A live BitLocker volume
was called FAT32: BitLocker writes a FAT32-shaped boot sector, FAT32 at offset 82 included, under the OEM name
-FVE-FS-. Each finding now says whether it is a live partition, inside one, running into one, or a candidate, with
the size its boot sector gives; BitLocker is named; a short read ends the scan. Proved on testpc1 (531143c5's
package) on a throwaway 4 GB VHDX with phase 1's layout: Partition 1 live under BitLocker at 1048576, 1073741824
bytes, and beside it at 1074790400 an NTFS volume deleted from the table. The scan logged "Partition 1 is at byte
offset 1048576 (BitLocker) and is not lost" and "Candidate partition boot sector at byte offset 1074790400 (NTFS,
size 1073741824 bytes)", and the live place typed into the write-back page was refused: "Not added to the queue:
Recovered partition candidate overlaps an existing partition". A first try selected testpc1's own disk 0 by a wrong
key (End moves along a table row, not down it): the read-only scan ran there, and the typed write-back was refused by
the OS-disk block and the overlap check; nothing was written.

**Windows USB, the safety check.** It ran Get-Disk in a fresh PowerShell with 5 s to answer. Timed on testpc1 against
its USB DISK 3.0 stick: 2.3 to 2.9 s idle, 4.8 to 5.9 s with every logical CPU busy at normal priority. With
99ac494a's package and that load, the build failed at once through the window with the capture's message: "Could not
verify target disk 3 is safe to erase. The target drive may be left unusable." The check now waits 30 s; when it
cannot answer it says why (no answer in time, or what Windows said) and that the drive was not changed, and the panel
warns that the drive may be unusable only once the diskpart clean has started. With 531143c5's package under a
harsher load (the app at the harness's BelowNormal against 24 Normal-priority spinners) the check ran out its 30 s and
said so, with "The target drive was not changed"; unloaded, the build ran through. The capture VM case was not run
again: the VM was free, and pre-round8 was restored with a throwaway 32 GB VDI on a VirtualBox USB storage
controller, but started headless the guest would not take the harness's 1680x900 display mode, so the harness
refused to run. pre-round8 was restored again and the VDI deleted rather than fight the VM's display; the cause was
reproduced and fixed on testpc1 instead.

Found on the way: the stick as handed over, raw-written before, was listed "[SYSTEM DRIVE]" and could not be
flashed. Every path on a volume with no file system answers ERROR_UNRECOGNIZED_VOLUME (1005, measured on testpc1),
which the system check read as "Windows may be here". Such a volume holds no Windows; access denied, not ready and
the rest still fail closed. Also, Clear-Disk did not clear that stick (it kept a whole-disk partition at offset 0);
diskpart's clean did.

**Windows USB, the layout (release blocker, fixed).** The unloaded build on testpc1 said "Flash completed
successfully" and left one NTFS partition (MBR, active) with \EFI\BOOT\BOOTX64.EFI on NTFS and a 6,868,632,137-byte
install.wim. UEFI firmware reads FAT32, so no Windows 11 PC with Secure Boot would start from it. The USB is now one
FAT32 partition on MBR, active for BIOS PCs; on a drive over 32 GB the partition is 32 GB, the most diskpart formats
FAT32 (the app has no FAT32 formatter of its own, so the cap was chosen over writing one). An install.wim of 4 GiB or
more is left out of the 7-Zip extraction, taken out of the ISO into a work folder on the PC, and split by Windows' own
DISM (/Split-Image, 3800 MB parts, /CheckIntegrity) into install.swm, install2.swm and so on; each part is hashed and
copied. An image under 4 GiB is copied as it is; an install.esd that large cannot be split and is refused. The final
check reads the drive: FAT32, \EFI\BOOT\BOOTX64.EFI, no install.wim left, and every part's size and SHA-256 (4505a84f).

The first real run failed as soon as the extraction ended, after the erase, with "CRITICAL: No Windows install image
found": the check after the extraction still asked for the install.wim the extraction now leaves out (6edd85d0).
DISM's split with the app's own arguments, by hand on testpc1 on the same ISO: exit 0 in 49 s, two parts, and DISM
/Get-ImageInfo on install.swm lists all 11 editions. Then, through the window with 6edd85d0's package on the pinned
stick (Windows 11 25H2 ISO, 7,736,125,440 bytes), the build ran in 21 minutes (format 20 s, extraction 3 min, split
and copy 16 min, read-back 2 min) and said "Flash completed successfully". Read from testpc1 after the app's eject and
a media reload, so from the stick and not the file cache: MBR; one partition at 1 MiB, type 0x0C FAT32, active, label
WINDOWS; \EFI\BOOT\BOOTX64.EFI, bootmgr, boot\BCD and setup.exe present; no install.wim and no file of 4 GiB or more;
install.swm (3,984,050,148 bytes) and install2.swm (2,839,447,229 bytes) with the SHA-256 the app logged as it wrote
them; DISM /Get-ImageInfo on install.swm lists all 11 editions.

The stick was built again with de6c7c2b's package, the final code, in 22 minutes: "Flash completed successfully",
and the same layout read back after a media reload, with install.swm and install2.swm matching the SHA-256 the app
logged for that run (DISM's parts differ between splits). It then started a PC. Hyper-V is on testpc1 now, but
Windows will not take the stick offline ("Removable media cannot be set to offline"), so it cannot be passed
through; the stick was copied byte for byte, read-only, into a throwaway VHDX of its exact size (31,042,043,904
bytes, SHA-256 of the whole stick 97164b30...). A Generation 2 VM with Secure Boot on (the MicrosoftWindows
template) and a virtual TPM, with that VHDX as its only disk, started from the MBR FAT32 layout through
\EFI\BOOT\BOOTX64.EFI into Windows 11 Setup. Through the VM's screen (the Msvm thumbnail call) and keyboard:
"Select language settings", "Select keyboard settings", "Select setup option" (Install Windows 11), "Product key"
("I don't have a product key"), and "Select Image", which lists Windows 11 Home, Home N, Home Single Language,
Education, Education N, Pro and the rest: Setup read the split image. The VM and the VHDX were then removed; Setup
installed nothing.

That run also showed two things fixed after its package. The status bar read "Ready" beside the bar for the whole
run, because the creator's steps reached only the page (54bd3241). The bar sat at 13% from the start of the
extraction to the end of the copy, about 15 minutes: the build reads 7-Zip's progress from stdout and ran it with
-bsp2, which writes it to stderr (measured on testpc1 with the bundled 7-Zip 26.05; the progress lines were also
logged as a 7-Zip error). It runs with -bsp1, and the split moves the bar per step and per part (ddeaca96). In the
de6c7c2b build both showed: "Extracting Windows files... 12%" on the page and the status bar with the bar at 19%,
then "Step 2/3: Copying install image part 1 of 2..." at 52%, and no 7-Zip error in the log.

**Verify System Files.** ScanHealth had 10 minutes; it has 30 inside the run's one 60-minute bound, and its percent
reaches the status bar as DISM prints it. A ScanHealth that runs out of time after SFC passed is incomplete, not
failed ("SFC found no integrity violations. DISM did not finish its component store scan in 30 min, so this check is
incomplete."). The capture's "S.A.K. Log stayed at Execution started with the bar at 50%" was the picture taken while
the run was still going: 50% is the panel's own bar during ScanHealth. On testpc1 through the window (6edd85d0's
package): SFC ran (2.5 to 3.5 min, no violations) and the status bar read "DISM: Scanning component store...
60.4%". The whole run then ended "Failed: Verify System Files - SFC found no integrity violations. DISM did not
complete a component store assessment." DISM's log shows it did: ScanHealth reported "The component store is repairable.", and
RestoreHealth /LimitAccess failed with 0x800f0915, "The repair content could not be found anywhere" (both re-run by
hand there with the same words). testpc1's component store is damaged and cannot be repaired without a source. The
result now says so: "DISM found damage in the component store and could not repair it from this PC. DISM said: Error:
0x800f0915 The repair content could not be found anywhere. A repair needs a source, such as Windows Update or a
Windows ISO of the same version." (de6c7c2b, tested with that PC's own DISM output). With de6c7c2b's package the
same run on testpc1 took 7.5 minutes and ended with that wording, in the log and on the status bar.

**The status bar.** A job's message ran out after 5 s while its progress bar still showed the job, which read
"Ready" at 5%. While the bar shows unfinished work, its message stays until the next one or the end of the work.

**RD1, the double alias.** `cssColor()` mapped any value equal to a light token to its palette role, so a colour
already resolved for the dark theme (#f8fafc, the dark text, is also the light surface token) was mapped again. Only a
token (`const char*`) reaches the aliases now; `cssColor(const QString&)` is deleted, and the style helpers' QString
overloads take a resolved colour as it is. The sweep, by deleting those overloads and building, found four callers:
the chips (now right), the transcript's Expand toggle (white on the user bubble had become the dark base colour), and
two that held tokens in a QString (the API key marker, the install summary heading), now passed as tokens. Every
`htmlColor()` caller passes a token. **DN1:** search highlights carry dark text, through one format both highlight
paths use. **DN3:** Flash Another sits under the details instead of at the foot of a page as tall as the tallest.

**The mediums.** test_mbox_parser's flake was the hardware guard: Qt named a temporary file
test_mbox_parser.KQSCsi, and the guard refused `\\?\C:\...KQSCsi` for containing "scsi"; device names are matched
where they start the path. Linux ISO cancel now removes the .iso and .aria2 at once, and Yes to overwrite replaces
the file. BitLocker Key Backup and Screenshot Settings show what they saved and where. A disconnected adapter's
speed, the largest 64-bit value, reads as unknown, and "Disconnected" fits. The Benchmark Drive list names a volume
by its own size and selects its first row. A killed disk benchmark leaves no file (a delete-on-close handle for the
run, and leftovers of gone processes removed at the next run). The restore page's title and both Cancel buttons
follow its end. Close Programs First names the program and says when it runs with no window. A package installer that
fails its declared checksum names the upstream package, and the offline result's status bar names the failures.
Application data paths show backslashes.

**Already fixed in round 2 (dac2667b, with tests):** Quick Partition and Map Users cells (F4, N2), Max online (F7),
the Migrate review (F8), the calendar legend in both themes (S12, DN2), the disk map (R1; RD2 not re-checked by
picture), the Linux ISO ready text (N11, DF15), the ISO save paths (S21, still untested), the traceroute plural (now
tested). **Not defects:** provisioned packages listed twice (labelled on purpose), Manage BitLocker's elevation prompt
in a standard session (round 8's design).

**Capture harness (site repo `scripts/capture`, not committed).** The privacy gate takes a dotted number as a version
on a line labelled Version, Installed, Fixed in or Affected, or beside such a label; a public address on such a line
without the label's colon, or on the next line, still fails. Test-PrivacyRules.ps1: 10 new cases, pwsh 7 and 5.1;
four drills red. The site's Windows install USB page and its shot waits now describe the FAT32 drive (working tree).

**Not reached this round, with what each needs.** The Windows USB's own read-back: on testpc1 the second part read
back in 17.5 s against 101 s for the first, so it came largely from Windows' file cache; the final check proves what
was written, not that the stick holds it (an unbuffered read, FILE_FLAG_NO_BUFFERING, or a dismount before the
read). Linux ISO "0%" at 0.3% (the bar is whole percent: a finer range or a percent label). The power plan, check
disk and verify box reports in a proportional font (F29, F31: a monospace block in the log window). Property columns
in Inspect, Properties, Defrag, Manage BitLocker and the Erase SSD method (S15, DF12, DN6, N13: a property table that
sizes its first column to its longest label and wraps values). Copy Disk's target slivers (F32) and Create
Partition's marker over its label. The Wi-Fi Password row's grey block, File Explorer's Properties and Safety text and
"Root: C:/" (F23, S21, N19), Address Book's Company column, the attachments header, VM SMART wording that differs
between runs (31). The benchmark starting on C: was not reproduced (the list now selects its first row). The re-check
leftovers round 2 listed: S7, S17, S25, the rest of S15 and S21, F16, F21, F23, F24, F27, F28, F30, F35, F36, F38,
F40, F41, F46, part of F39 and F34, N6 to N9, N12 to N18, DF10, DF11, D2, DF2, DF5, DF16, DN4, DN5, DN7, DN8, and
Settings' screenshot item (#59).

**What no test here covers.** The Verify step's streaming through runProcessStreaming (the tests replace the step);
the panel's "The target drive was not changed" after a failed check (a GUI lambda); Close Programs' window check
(EnumWindows on a real desktop); the offline result's status bar text; the delete-on-close file under a real kill
(the test closes the handle as a kill does). For the Windows USB: the FAT32 check and the UEFI file in the final
verification, 7-Zip leaving install.wim out and writing its progress to stdout, DISM's split, and the drive booting
run only on a real drive and a real 7-Zip and DISM; they were proved on testpc1 (above), not by a test here.

**Left behind.** testpc1: Hyper-V on (the owner allowed it), no VM; the recovery rig VHDX, the stick image, the
round's scripts and the copied ISO deleted; the console at 1024x768; the USB DISK 3.0 stick holds the Windows 11
FAT32 install media de6c7c2b built; de6c7c2b's package in C:\SAK. Its component store is damaged (above) and was
left as found. The capture VM is powered off at pre-round8, its throwaway VDI deleted.

### UI review round 4: read-back from the media, the property table, and round 3's open list (2026-11-06)

From round 3's open list and review 2's findings, on dev at 87c04b54. Every fix has a test; every test was
drilled red with its fix broken in the source: 53 drills, 50 planted by a script that restores every byte and
touches the file, and three inside test_partition_image_volume_lock (a buffered open, an unaligned start and the
file-tail length). Two survived the first run and their tests were tightened, then went red: the Full Suite's mark
column (the offscreen platform has no fonts of its own, so the four marks came out one width; the test now
requires one fixed width with room for the widest), and the calendar sidebar's stretch (at 700 px there was no
spare height, and with some the labels grew instead of the gaps; the test now measures a taller dialog from top to
top). Judgement calls and items that were not defects are named below.

**Read-back from the media (release item).** A check that reads back what was just written proves nothing about
the drive when Windows answers the read from the pages it still holds from the write. Measured read-only on
testpc1's USB DISK 3.0 stick (pinned by model, serial and size 31042043904): install2.swm, 2,839,447,229
bytes on its FAT32 volume, read with an ordinary buffered handle took 44.3 s and then 0.5 s (5.4 GB/s, the cache),
and with FILE_FLAG_NO_BUFFERING 44.2 s (61.3 MB/s, the stick). The raw device \\.\PhysicalDrive3 read 1 GiB in 16.2 s
buffered, twice, and 16.2 s unbuffered: Windows does not cache a raw disk handle. So the paths at risk were the ones
that read a file back:
- the Windows USB's final check of each install.swm part,
- the backup's check of each stored file (plain copy and codec container),
- the restore's check of each restored file,
- the clone and image read-back when the target is a file (Create Image).
They now read through one reader that opens the file unbuffered (`sak::MediaReadBackFile`, `sak::sha256FromMedia`
in sak_foundation; `Sak.MediaReadStream` in the clone/image script). Such reads must start on a sector boundary, be
a whole number of sectors long and land in a sector-aligned buffer: both read whole 4 MiB chunks from a chunk
boundary into a VirtualAlloc buffer, a file asking for the whole chunk (the read past its end comes back short), a
disk only as far as its end. Raw image flashing (Linux, Clonezilla and Ventoy media included) already opened the
device with FILE_FLAG_NO_BUFFERING and verifies through that handle; Restore Image and Copy Disk to a raw disk read
the disk while it is held offline, so nothing was cached there either; they use the new reader too.
Tests: a recorder in the test binary's import table (`tests/support/create_file_recorder.h`) sees the flags each
CreateFileW call passed, and the Windows USB check, the backup's two checks, the restore's check and the flasher's
device open must each open with FILE_FLAG_NO_BUFFERING; test_media_read_back reads every byte back at sizes either
side of a sector and a chunk, seeks, and refuses writes; the clone script's stream is compiled and run on a real
file by test_partition_image_volume_lock, which asks Windows for the handle's mode (FILE_NO_INTERMEDIATE_BUFFERING)
and drills the open, the chunk alignment and the file-tail length.
Then the whole build through the window on testpc1, with a package of this round's read-back code (SHA-256
6267c214...32a575fa) on the pinned stick and the Windows 11 25H2 ISO (7,736,125,440 bytes): format 22 s, extraction,
split and copy 18 min, and the final check passed, "SUCCESS: ALL FINAL VERIFICATIONS PASSED". Straight after the copy
it read install.swm (3,984,050,148 bytes) back in 98 s and install2.swm (2,839,447,229 bytes) in 67 s (40.7 and 42.4
MB/s); round 3's buffered check had read the second part in 17.5 s. After the app's eject and a media reload
(IOCTL_STORAGE_LOAD_MEDIA), Get-FileHash on the stick gave the same SHA-256 the app logged for both parts
(18c25a16... and 48472366...), with BOOTX64.EFI, bootmgr, boot\BCD and setup.exe present and no install.wim. The
cost: the unbuffered check takes about 45 s longer on this stick than a cold buffered read of the same parts (70 s
and 50 s), most likely because it waits on each 4 MiB read in turn, with no read-ahead from Windows (not measured
further).

**The property table (S15, DF12, DN6, N13).** Inspect, Properties, Disk Defrag, Manage BitLocker and Erase SSD all
build their table in createPropertiesTable. Its label column now takes its longest label, values wrap and each row
grows to what it holds, and a value's tooltip holds it whole. Tested in the four dialog tests that open them (a
label column narrower than its labels, or a row shorter than its wrapped value, fails).

**The log window (F29, F31).** A message's first line is the message; the lines under it are what a program wrote
(the power plan and Check Disk reports drawn with | and =, a dry run's script). They go in a block of their own in
Consolas, which every Windows has, so asking for it never sends Qt through the font alias table, and the block does
not wrap; a line wider than the window scrolls sideways. A refill and a line added live lay out the same. Quick
action lines reached the Log as "[06:51:00] [2026-11-05T06:51:00] Optimize Power Settings: ..."; the panel stamps
the time, so the run's line no longer carries a second one (quick_actions.log keeps its date and time).

**Fixed, each with a test.** Linux ISO download: the bar reads tenths below 1% ("0.3%"), rounded down like the whole
percent. Partition table: fitting the columns to their contents took the stretch off the last one, so the header
stopped at "Status" (F30); the four tables that fit their columns stretch the last one again. Copy Disk and Apply
bars draw no label in a segment too narrow for three characters of it (F32), and Create Partition's size handle no
longer splits its label: the label moves to the widest stretch beside the handles. Wi-Fi Manager: the Password row
kept a layout's own margins and stood 10 px in from the other fields with its label above them. File Explorer:
Properties, Safety and Evidence are labels scrolled together by the details scroller, not three text boxes each
scrolling on its own (F23); with nothing selected the preview says "No file selected. Select one to see it here."
(F24); a Windows volume's Root, Path and Safety Identity read with backslashes, an ext, HFS+ or APFS path stays
its own (S21); the
Hashes tab's label column has the large spacing (N15). Advanced Search: a search with no matches sent the status
bar (0, 0), the busy indicator, and left it running (N6); result paths read with backslashes (S21). File Organizer's
starting target reads with backslashes (N19). Address Book: fixed widths that added up to more than the list's pane
put Company behind a scroll bar; the columns take what they hold. Duplicate summary: one byte formatter for the
total and the groups (F38). Benchmarks: measurements in the body weight and each group's score in the score style
(F40). Full Suite: each step's mark sits in a column of one width, so the names start at one place (F16). Forms:
the diagnostics report's Notes box, the OST converter's three filter fields and the Windows ISO dialog's two groups
each share one label column (S17). Empty lists say what goes in them: Wi-Fi Manager's saved networks, the Windows
ISO builds, Pending Operations, and the backup wizard's Wi-Fi page before and after a scan that finds none (F35).
AI: the workflow combo's tooltip names the chosen workflow whole (DF11); a workflow's name is an 11 pt heading in the
290 px pane, not 13 pt (N17). Advanced Uninstall: commands, keys and package names are read-only one-line fields,
whole and copyable (N7); the Uninstall button is the danger tone like Force and Batch Uninstall, and a word joiner
keeps "Notepad++" whole in the bold name (N8); a Store package's publisher is its certificate's organization or
common name, and a Store-signed ID stays as it is (N9); the list has a key for its orange and red names, in the words
of their tooltips (DF10). Calendar: today's week header is the primary dark blue in light (4.7:1) and the dark
theme's text colour in dark, on today's fill (DF2). SMART: a drive smartctl could not read and one it read with
nothing to judge by both say "<drive>: SMART health could not be determined." and then why (observation 31).

**Not defects, with the reason.** N4, the attachments header: fixed in round 2 with a test (everyHeaderFitsItsColumn).
DF5, "Free" at 4.19:1: round 2's readableSegmentFill darkens the fill to AA, tested in both themes. N12, Media type
"SSD" in Erase SSD and "Unspecified" in Properties and Defrag: all three print disk.media_type; the capture had set
the rig non-rotational for the Erase SSD shot. N18, "8 GB threshold": the warning and Settings read one config key;
the capture had lowered it to 8 GB for that shot. DN7: the legend's Unallocated swatch is filled with the map's free
shade, #707d8d, 4.27:1 on the dark page and 3.84:1 on the light one; the 2.12:1 was the base colour, which the
swatch no longer uses. F21: a combo's popup reaching past its window is how Windows' own combos behave; Qt keeps it
on the screen. S7 and DN8: round 1 (bce065ab) made the explorer's selection the one shade and removed the theme's
selection paint under it; the darker reading was a selected row under the pointer, not reproduced here.

**Not reached this round, with what each needs.** F27 (one Close tone across six dialogs: a decision on which tone
Close takes, then six call sites). F41 (Help and Image Flasher cards centre their titles, Backup's left-align: one
card builder). F46 (the Email Tools folders pane changes width between states: the splitter's sizes saved and
restored). F39's rest (SMART's Type column reads N/A where the inventory reads ATA: the SMART report needs the bus
type the inventory has). F34's title indent (backup wizards x=23, Partition Manager wizards x=12). S25 and DN4 (tab
icons faint on the tab colour, and fragments of tabs under the scroll arrows: icon assets with a stroke that
reaches 3:1 on both tab colours). DN5 (the Linux card's penguin is black on the dark card: a dark variant of the
icon). N14 (a VM's battery reads "1 - health unknown"; SMART lists VBOX HARDDISK four times without drive
numbers). N16 (calendar chips show only the time and an ellipsis: the chip painter puts the subject first). The
BitLocker key folder picker is left with no starting folder on purpose (the system drive is usually the volume the
keys unlock); Windows opens it where the app runs, which for a portable tool is the technician's drive. Screenshot
Settings' Installed apps and Gaming pages, and the Wi-Fi page on a PC with no Wi-Fi adapter (#59), need the VM,
which this round did not use. DF16 needs nothing more: round 2 hid Qt's Aero back arrow in every wizard, so neither
theme draws one.

**T2 caught one regression.** The first push of this round (T2 42214861764) failed the accessibility audit in two
shards. File Explorer's three detail sections, labels now, had kept the accessible names their text boxes had, and
a label's name is what a screen reader says in place of its text ("hides its text", three findings). They carry
those words as descriptions now. test_file_management_explorer_panel audits each section, and
test_accessibility_audit's whole-window audit passes; this round's local test list had left it out. The audit's
printout also showed the Safety pane's "Identity: C:/Users/Username" line, S21 again; it reads with backslashes now. Both
are drilled red.

**What no test here covers.** That a real drive's slowness shows: the tests prove each check opens its file with
FILE_FLAG_NO_BUFFERING and reads every byte, and the timing on the stick was measured on testpc1 (above). The
partition dialogs' layouts were checked offscreen at the test's window size, not on every DPI. The log's fixed-width
block was checked by its formats, not by a picture. Three call sites have no test of their own: the Linux ISO
dialog putting percentText() on its bar (the function is tested), the Store package scan calling
publisherFromSubject() (the function is tested), and the File Explorer target Properties box's Root line.

**Left behind.** testpc1: the USB DISK 3.0 stick holds the Windows 11 FAT32 install media this round built, its
media loaded again after the app's eject; this round's read-back package in C:\SAK; the Windows 11 25H2 ISO in
C:\SakIso, kept on purpose for the final capture and the VM smoke test (a read-only copy of the offload drive's
installer, which the coordinator approved); the console back at 1024x768; this round's scripts, scheduled task and
display state file removed. The capture VM was not used.

### UI review round 5: the last open items, Screenshot Settings' pages, and the flake hunt (2026-11-06)

From round 4's open list, on dev at c6402fc9. Every fix has a test, and every test was drilled red with its fix
broken in the source: 44 guards, each planted by a script that restores every byte and touches the file. The first
30 were planted one per test function; Screenshot Settings' 14 new ones and its 9 earlier ones ran again one at a
time on the final code, each with a build of its own. One earlier drill guarded the wait this round replaced, and
went with it. Two drills survived their first run: one mutation of the Image Flasher card hit the wrong label,
and was replaced by one that undoes the fix; and putting back the old File Management drawing passed the dark-tab check,
whose share at 3:1 its bright boxes carried, so the test now also fails an icon with a fifth of its ink under 1.5:1.
Both then went red. Judgement calls and items that were not defects are named below.

**Screenshot Settings (#59).** Two of its fifteen Settings links were not pages. Opened on testpc1 (Windows 11 25H2,
build 26200) the way the app opens them, `ms-settings:apps-features` and `ms-settings:gaming` each left System >
About on screen, which is why in the capture VM Installed apps and Gaming "never left the page before" in three
10 s tries apiece; `appsfeatures`, `installed-apps`, `gaming-gamemode` and `gaming-gamebar` opened their pages. The
capture VM runs the same build, and no Windows 10 PC is at hand, so the links are held against Microsoft's
published ms-settings list ("Launch Windows Settings", learn.microsoft.com, read 2026-11-06), which gives these
fifteen pages one name on Windows 10 and 11: each page has its published name first and, where Windows 11 also
answers to another, that name next (Network status: network-status, network; Installed apps: appsfeatures,
installed-apps; Gaming: gaming-gamemode, gaming-gamebar; Privacy: privacy, privacy-general). Gaming captures Game
Mode, the gaming setting that changes how the PC runs. The list says Settings has a Wi-Fi page only with a Wi-Fi
adapter: the run lists the adapters first (the GetAdaptersAddresses call Network Adapters uses) and, with none,
leaves that page out as "this PC has no Wi-Fi adapter". Pages a PC does not have are named in the result, the log
and the report (NOT ON THIS PC), and are not failures. "1 monitors detected" reads "1 monitor detected", and the
report names its folder with backslashes.

The pictures were wrong as well, which the run's own report did not show. In the capture VM, with this round's
first packages, the report read 14 of 14 saved, and opened one by one, two pictures were of their page
(Personalization and Privacy): About was saved as Game Bar, Activation as About, Display as Activation half drawn,
Power and sleep as Activation, Storage as Display, Sound as Storage, Notifications as Sound, Network status half
drawn, Ethernet as Network status, Installed apps as Ethernet, Windows Update as a loading ring and Game Mode as its
title over an empty page. Settings opens every link in its one window, and the wait took a picture as drawn once it
was not the last picture saved and was the same 0.3 s later. Measured with a probe that opened every page the way
the app does and saved every picture that changed (testpc1 and the capture VM, 2026-11-06): after a link About stayed 0.4 to 1.2 s on testpc1 and 5.8 to 19.4 s in the VM; a page drawn half
way held at most 0.65 s on testpc1, and in the VM Installed apps held its title over an empty page for 3.83 s, then
six of its 32 apps for 3.62 s. So a half-drawn page was saved, the page went on drawing, and the next page's wait
took the rest as the next page; and the first page had nothing before it to compare against. What else held 3 s or
more in the VM was the page drawn (Storage with a loading ring on one row, Personalization before its wallpaper
preview loaded, Privacy 17 px short of the end of its slide-in). Every page differed from About in 21 to 45 % of the
window; About differed from itself by at most 4.8 % while it slid in, and by under 0.9 % from one window to the
next; Settings exited each time its window was closed, on both machines.

So each page is now opened in a Settings window of its own, on About (the window before is closed first, with
WM_CLOSE). About is learned at the start from two windows of their own that settle on the same picture, and every
later window must settle on that About. The page's link is then opened in that window and compared against the
About it showed when the link was opened: the picture is saved once it differs from that About in more than a tenth
of the window and has held still for 8 s, twice the longest half-drawn hold measured (About itself, once known,
needs 2 s).
A link that leaves About on screen for the whole 60 s wait in all three tries is a page this Windows does not have;
the next name is tried, and a page none of whose names opens is reported as "this page does not exist on this
Windows". A blank window, or a page that never holds still, is a failed try. Nothing is saved for either. The run
does not start while a Settings window is open ("Settings is open: close it, then run Screenshot Settings again"),
so it never navigates or closes one the user had open; if the two About windows never agree, it stops before any
page ("Settings did not draw its About page alike twice"). A run took about four minutes on testpc1 and fifteen in
the VM.

Proved with package bb0c56e3 (this round's code at 1b74bca1), through the window, every saved picture opened and
looked at. On testpc1 (a Wi-Fi adapter): 15 of 15 saved in about four minutes, the result read "Captured 15/15
settings pages (1 monitor detected)", and all 15 pictures show the page their name says, drawn in full (Ethernet as
Settings opens it, scrolled to its adapter's details). In the capture VM (no Wi-Fi adapter), restored from
pre-round8: 14 of 14 saved in 14 min 51 s, the report's NOT ON THIS PC section read "WiFi_Settings: this PC has no
Wi-Fi adapter", and all 14 pictures show the page their name says. Thirteen are drawn in full; Personalization's
preview still shows the stand-in wallpaper Settings draws before it loads the PC's own (the probe saw it change
after 5.4 s; in this run it held past 8 s). Storage took 4 min 46 s against about half a minute for most pages: in
the VM its Temporary files row computes for over a minute, and the picture saved shows it computed.

Found on the way: Settings opened from a task with no foreground window (the probe's scheduled task) leaves its
page out of its frame until it is brought to the front; the app is the foreground process when a person starts a
run and brings Settings to the front itself, so this is the probe's condition, not the app's, and it made the
probe's new windows slower to appear (17 to 22 s in the VM) than the app's. The VM's display took 1600x900 for
this round's earlier runs and 1680x900 for the final one, which ran through the whole harness. The harness's
20-minute wait in the guest ran past its time (the VM's timers run slower than its clock under load), so the
pictures and the report were read from the run folder once the app had written them.

**Fixed, each with a test.** F27, one tone per role: the theme makes every push button primary, so a dialog
button box's Close or Cancel, and a message box's No or Cancel, came out in the colour of the action beside them.
A button whose role only leaves a dialog (reject or no) now takes the secondary tone when it is polished, unless
it carries a style of its own (a Cancel that stops running work is the danger tone, and keeps it); a wizard's
Back and Cancel are secondary, Next and Finish primary; the Installation Summary's and the backup filter
details' Close are secondary. The judgement call: Close, Cancel and No only leave, so they are secondary
everywhere, and a dialog whose one button is Close has no primary button, as in Windows' own dialogs; the
primary tone marks the one button that does the work. F41: Help, Backup and Restore and the Image Flasher build
their cards with the one card builder: a 48 px logo with the title and description centred under it (two of the
three layouts already were). F46: Email Tools' item count ("4 search result(s) (filtered)") sat beside the
paging controls and set the Items pane's narrowest width, so the Folders pane moved between 293 and 240 px; it
has a line of its own and wraps, and no text it shows moves the splitters. F39 and N14: the SMART table names
each drive by its number and model ("PhysicalDrive0 (VBOX HARDDISK)"), the one naming the messages under it
already used; a drive smartctl could not read takes its model and bus from the hardware scan; Type is the bus
as the hardware scan names it, so the two views agree; and every warning starts with the drive it is about
("High number of unsafe shutdowns: 630" did not say which). The Battery row leaves out a name with no letter
in it (VirtualBox's battery is "1") and says "Health not reported" for a battery that gives no capacities. N16:
calendar chips put the subject first and the start time after it ("Oven repair visit, 8:00 AM"), one label for
the month and week views. S25 and DN4: the File Management tab icon's lines were a quarter of a pixel at the
tab's 20 px; it is redrawn on the 20 px grid with 2 px lines and 1 px box outlines, in a dark slate for the light
tab and a light grey and blue drawing for the dark one; Email Tools' "@" is a darker blue in light and keeps its
light drawing in dark. Selected, the white tab icon leaves out the parts drawn in white or near it, so Help's
question mark and About's "i" show in the tab's blue instead of making blank discs. DN5: the Linux card's
penguin is drawn in slate grey in the dark theme. Icons drawn for a theme follow a change of theme at once (the
tab bar and the cards). Thermal: see the flake hunt.

**Already fixed, and not defects.** F34's title indent (backup wizard titles at x=23, Partition Manager's at
x=12): fixed in round 2 with R3. A QWizard page with a subtitle titles itself in the header and one without titles
itself in the page, at another indent; every Partition Manager wizard page has had a subtitle since round 2
(wizardsTitleEveryPageInTheHeader), and every backup and restore page sets one, so all wizards title their pages
in one place. Review 2's pictures were taken before that round. S25's fragments of tabs under the scroll arrows:
not a defect. With eleven tabs and a 1280 px window the tab strip scrolls, and a strip that scrolls shows the tab
it would scroll to cut at the arrow, as Windows Terminal's and Edge's do; the cut label is what says there is
more that way. The tab icons themselves (S25, DN4) are fixed above. On the light tab (#cfd8e3) most tab icons are
drawn in mid tones that stand under 3:1 from it but read as shapes beside their tab's name; only File Management
and Email Tools were faint, and those two are held to half their ink at 3:1 and under a fifth below 1.5:1, as
every icon is on the dark tab.

**The flake hunt.** Six runs of the T2 labels (312 tests, -j 6) on c6402fc9 before any change: every run green,
no test failed once, test_mbox_parser included (round 3's fix holds). thermalPollsOnlyWhileShown did not fail in
those runs; reading it found why it failed once in round 4: ThermalMonitor::isRunning() was the timer or the poll's
watcher, and between a poll finishing on the thread pool and its result reaching the GUI thread neither runs, so a
started monitor read as stopped when the check right after show() lost the race. isRunning() is now started and not
stopped, or stopped with its last poll still landing; the test waits for the pool without the event loop, so that
moment is checked every run (with the old isRunning() it fails every time). After the fixes, four more
runs at cd5378bd: all green. Ten runs in all, 312 tests each (two skipped in every run, test_startup_budget and
test_single_instance_app, which start the app), and no test failed once. The run before the push, with Screenshot
Settings' fix (1b74bca1), passed the same way.

**What no test here covers.** Screenshot Settings' run itself (opening and closing each Settings window, the wait
on the real window, the Wi-Fi adapter list and leaving out the WiFi page) is Windows behaviour with no unit seam:
the decisions on what the window showed (the watch, the picture comparison, the About agreement), the page list,
the outcome lists, the message, log and report are tested, the order of the steps (close, About, the link) is held
by reading the source, and the run was proved in the capture VM and on testpc1 (above). The settle and wait times
rest on one day's measurement on two machines; a PC slower than the capture VM could still take a page drawn half
way for drawn. The month and week painters each draw the chip label through the
tested eventChipLabel(); no picture of them is read. The dialog tone policy is tested on a button box, a message box
and a wizard of the test's own, not on every dialog in the app. The tab icons were read offscreen at 20 px, not on
every DPI. The accessibility runtime audit (the app started with --accessibility-audit) was left to T2: this round
started no app on the workstation; test_accessibility_audit's whole-window audit passed in every local run.

**Left behind.** testpc1: this round's package (bb0c56e3) in C:\SAK, as the capture harness installs it, with its
copy in C:\SAKCapture\pkg and the run's output in C:\SAKCapture\out; C:\SakIso and C:\SAKCapture with its two tasks,
kept; the console back at 1024x768; this round's scripts, probe pictures, scheduled tasks, display state file and
C:\SAK-Samples\Settings removed. The capture VM: powered off and restored to pre-round8; the Mac keeps the
harness's copy of the package in ~/sak-capture/pkg, as every run leaves it. On the workstation: the package under
E:\SAK-Utility-Test-Scratch\round5, and the probe timelines and every picture both runs saved in its fix59 folder.

### UI review round 6: the release-candidate capture, its four Highs, and the reviewer's re-check (2026-11-06)

From the release-candidate capture of 090cabe0 (review3 `observations.json`) and the independent re-check of the same
pictures (`ui-review\recheck3.md`), on dev at 090cabe0. Every fix has a test, and every test was drilled red with
its fix broken in the source: 45 guards, each planted by a script that restores every byte and touches the file,
one at a time with a build of the test's own target and the whole test binary run through the no-dialogs wrapper.
One survived its first run: taking out the Aero arrow's immediate hide() changed nothing a test sees, because the
event filter installed beside it hides the arrow at every show; it was replaced by putting back round 2's
inherits("QVistaBackButton") check, which went red. Judgement calls and items that were not defects are named
below.

**The false "Restore failed" (High).** All 1198 files came back, then "netsh interface ip set address ... failed for
adapter 'Ethernet': Contained process descendants remained after primary exit", and the page read "Restore failed",
"Restore Stopped" and "The restore did not finish." Measured on testpc1 with a probe that starts console programs the
way the app does (no console, so CREATE_NO_WINDOW, in a kill-on-close Job assigned while suspended): the only process
netsh (and cmd, whoami) leaves in its Job is conhost.exe, the console host Windows starts for it, and it leaves 0 to
20 ms after the program, unloaded, with every CPU busy, and with the Job capped at 0.5% CPU. The capture VM ran at
macOS CPU_Speed_Limit 20 with the app at BelowNormal, where round 2 measured a BelowNormal process taking 19 to 35 s
to exit; a console host that missed the 1 s grace there turned a netsh call that had done its work into a failure
(the adapter ended as Manual 10.0.2.15/24, as it was asked to be). The starvation itself was not reproduced on
testpc1, and `netsh interface ip set address` was not run anywhere: changing a live adapter is forbidden on every
machine. The rule applies to every runProcess and runPowerShell caller that starts a console program, which is all of
them, so it is fixed in the runner: when a run's grace ends with only System32\conhost.exe left in its Job, the hosts
are stopped and the run is judged on the program alone (`onlyConsoleHostsRemain`, `WindowsProcessJob::
memberImagePaths`, which lists only live members). A process Windows is still tearing down stays in the Job's list
with its exit code and time set before it is signaled, and refuses its image name (measured here on the Job test's
own family: exit code 0, WAIT_TIMEOUT, ERROR_ACCESS_DENIED); it counts as exited, so a netsh in that state cannot
turn the console-host rule back into a failure. Any other leftover still fails the run, as before. The restore then
reports per step: network settings are a line of their own in the summary ("Network settings applied: 0 of 1", "Not
applied: Ethernet settings for 'Ethernet'") instead of file errors, the summary's first line is "Restore finished, but
not everything was restored." when anything was not, the log gives netsh's own words from standard output, and a
restore that ran to its end says "Restore Finished with Problems" with what was not done ("1 network setting was not
applied"), the bars full; only a cancelled or unreadable restore says "Restore Stopped" (RG3).

**The recovery pre-fill (High).** Not a defect of the app: the Candidate Restore fields start empty, and the
capture's shot file typed 1048576 and 1073741824 (`wiki/shots/partition-manager.json`), as round 3 found. What was
wrong is that the wizard took that place to a review saying Apply would create it; only Finish, through the queue's
validator, refused it. The page now runs the queue's own check (`PartitionSafetyValidator::validate` on the operation
Finish would queue, against the inventory the wizard opened on) as each field changes, says in red why a place
cannot be written back, and keeps Next off. Proved on testpc1 with Rig A built on the disposable Seagate (pinned by
model, serial and size 8001563221504): MSR at 17408, E: 3 GB at 16 MiB, F: 2 GB at 3238002688, the VM's
layout exactly. With this round's package, at 1048576 for 1073741824 the page read "This candidate cannot be written
back: Recovered partition candidate overlaps an existing partition." in red with Next off, in light and dark; at
6442450944 for 1073741824, in the free space after F:, it took the place and its Review read "Write-back candidate:
offset 6442450944, size 1073741824". Only Disk 2 has that place free, so the pictures also show which disk the
wizard read. Finish was not pressed. The shot files now type a place in Rig A's free space (6442450944, 1 GiB).

**Convert Dynamic Disk to Basic on a basic disk (High).** Offered in the ribbon and the disk menu for any disk, and on
a basic MBR disk with one volume its window went on as if the volume were dynamic. Had the window been accepted, the
operation was refused at the queue ("Dynamic-to-basic conversion requires one mounted simple dynamic volume"), and
had it reached the helper, its script refuses a disk that is not dynamic ("Disk N is not a dynamic disk now") before
it backs anything up, deletes a volume or runs diskpart; nothing would have changed. The ribbon button and the menu
entry are grayed out for a basic disk with the reason as their tip, and the action itself warns instead of opening.
Proved on testpc1 with Rig D, the disposable USB DISK 3.0 stick (pinned by serial and size 31042043904)
as Disk 3, basic MBR with one NTFS volume: with Disk 3 picked, its menu shows Convert Dynamic Disk to Basic grayed
out. Nothing was converted. Windows does not make a USB disk dynamic, so a dynamic disk's case is the unit test's
and the capture VM's.

**The light back arrow (High).** Round 2 hid Qt's Aero back arrow by asking each child whether it inherits
"QVistaBackButton". That class has no Q_OBJECT, so its meta-object is QAbstractButton's and the question is always
false: the hider never matched anything, in either theme. Light draws the arrow and dark does not because Qt starts
a wizard in AeroStyle only when Windows is in light mode (QWindowsStyle's SH_WizardStyle), marks the arrow to be shown
then, and setting ModernStyle before the window exists does not take that back. Proved on testpc1 with a small Qt
6.12 program in Technician's session (light Windows): the arrow is a direct-child QAbstractButton, not hidden right
after construction, visible after show with the round 2 code, and gone when the wizard's one direct-child button whose
meta-object is QAbstractButton's own is hidden. `test_app_theme` reproduces it offscreen with Qt's Windows style.
With this round's package on testpc1, in light and in dark, the backup wizard's Select Users page, the restore
wizard's first page and the Partition Recovery pages draw no arrow; the reviewer's measure (pixels within 12 of
#a3a3a3 in x 0-40, y 25-70) finds 20 in review 3's light pictures of the first two and 0 in these.

**RG1, Offline Deploy 2200 px wide (regression from round 3).** The failure label named the package and its download
URL unwrapped. It wraps in the width the page has (size policy Ignored), with the whole text as its tooltip.
**adobereader**: not broken upstream. Its installers, downloaded from the package's own URLs, match the SHA-256 its
script declares (x64 6FF26E9D..., x86 D5ADBDD1...). The script assigns `$MUIchecksum` and passes `$MUIChecksum`;
PowerShell ignores the case and the parser did not, so the checksum compared was the text "$MUIChecksum" and every
bundle refused the installer as altered. Variable lookup ignores case now, and a checksum still naming a variable is
reported as one S.A.K. could not read, not as the vendor's change. It stays in the default lists.

**Mediums.**
- Compare Panes in the palette: not as reported. In the failing tries dual pane was off (the probe pictures show one
  pane and no "Active pane" line): the app reopens its last session's tabs and panes, and the shot's Dual Pane click
  is a toggle, so on a second run it closed the second pane; Compare Panes is rightly unavailable then. Fixed what was
  wrong: the palette said "There are no commands containing compare" for a command that exists; a match that cannot
  run is now listed greyed with what it needs ("Compare Panes - Enable dual pane first."), and Dual Pane shows a check
  while two panes are open. The shot needs say so.
- System Inventory Report on the VM: no wait that never ends was found. The window had no quick-action bar and no
  dialog open, so the run never started: the folder picker returned no folder, and that was said only in the Log. It
  is said in the status bar too. The collectors keep their own limits (60 s, 10 s, 10 s). The VM case was not run
  again.
- A Partition Manager scan that finds no disks and gives warnings says so on the disk map, the table and the status
  bar ("The disk scan found no disks: Process timed out. Click Scan Disks to try again.").
- Public Release: filtered to the builds UUP dump titles "Windows 11, version NNHN (build)"; read from listid.php on
  2026-11-06, the first five entries were Insider Preview builds. Edition starts on Pro, else Home, else on nothing
  (X18).
- Notepad++ leftovers: Notepad++ records no InstallLocation and calls itself "Notepad++ (64-bit x64)" (read on
  testpc1), so `%APPDATA%\Notepad++`, which its uninstaller keeps when settings are kept, matched no name and the
  list stayed hidden. The folder its uninstaller or icon sits in names the program when that folder's name ties to
  the display name. Not run again on testpc1.
- The log: every line is flushed as it is written, not only errors.
- Bus types (also X1): Storage Health takes the bus from MSFT_PhysicalDisk.BusType by disk number, and
  Win32_DiskDrive's own InterfaceType only when that has none; the model-name guess that typed the USB enclosure
  as NVMe is gone, and MediaType comes from the same row. Erase SSD calls an SSD behind USB "SSD behind a USB adapter".
  The PowerShell queries themselves were not run here (the hardware guard); the mapping is tested.
- Windows USB: the wait for the new partition is 3 minutes, each look has 10 s, the page shows the time waited, and
  the error says to replug and try another port or drive. Not run again on the VM.
- Stress test: a stop reads "STOPPED - Cancelled by user" in the panel, the log and the report (a warning, not a
  critical issue); every finished run shows its own length ("Elapsed: 01:00") and ends the status-bar bar.
- The Log switch is a check box named "Log" for screen readers and UI Automation, checked while the log shows.

**Lows and the reviewer's items fixed.** Bars: Apply review and Copy Disk draw no segment narrower than 24 px (X5).
Backslashes in File Explorer's dual-pane status, Advanced Search's preview and the disk benchmark's log lines. "(0
bytes in 169s)" reads "(169s)". The backup summary's "Files skipped" was true as a count but counts filtered folders
and Windows' compatibility links too: it reads "Items skipped (filters and Windows links)". Run Details said "no
tool/provider health records" above provider lines: "no tool health records yet" (X8). Resize/Move's empty Status row
is hidden (X4, first half). Email Inspector's Items pane starts at 480 px, not 400 (RG2). Download & Build asks UUP
dump for the file list once more, 3 s later, after HTTP 400, 429 or 5xx, and not when Cancel comes in that wait.

**Not defects.** The recovery pre-fill (above). Provisioned packages listed twice (labelled on purpose) and VirtualBox's
"Unspecified" media type stay as decided.

**Not reached this round, with what each needs.** SMART naming a USB-bridged drive only "PhysicalDriveN" when no
hardware scan has run (the SMART run reading Win32_DiskDrive's models itself). Small cuts: Advanced Search's status
bar, the AI status "Context: pe", the Address Book's Email column, Map Users' "Merge Into Destinati" (N2), adapter
Status "Disconnect..." (`network_diagnostic_panel.cpp` measures before its style sheet applies), the vulnerability
table's last column (F18), long Path lines in File Explorer's Properties (F23: they need to wrap), Resize/Move's
Support line clipped at its descenders (X4, second half), and Copy Disk's target copy, now 24 px but still without
room for its label; the Partition Manager table and map fold (R1). The reviewer's X2 (disabled AI icons), X6, X7, X9
to X17, X19 to X21, S7/DN8 (the file list's own selection shade), S22 (stale status messages, including the raw
flash's "Ready" beside 95%), S24 plurals, S25's faint light tab icons, F21, F27's AI Close, F36, F38, F40, N6, N9 in the
backup wizard, N17 and DF11. The help_smartscreen picture shows "Unknown publisher": the capture package was unsigned,
so the picture is stale once the release is signed (the T3 signing step), not a code defect.

**Seen once, cause not found.** test_file_management_explorer_panel ended once with 0xc0000374 (heap corruption)
in viewModesSwitchAndPersistExplorerSettings, in a -j 6 run of the 25 suites this round touches with the package
being staged beside it. It did not fail again in 8 runs on its own, 3 runs at -j 8 beside the heaviest suites, or
the full suite (312 tests, -j 6) before the push. This round changed nothing that test drives (view modes and the
listing); it stays open.

**What no test here covers.** The console-host rule's wiring in the runner's settle step: the tests prove the rule,
the Job listing on a real family, and that a real leftover still fails; a console host that outlives the grace was
seen nowhere but the VM and was not reproduced, so the path that stops it and passes the run has no test of its own.
The restore's network step was tested with netsh faked: no adapter was changed anywhere. The bus and media read from
MSFT_PhysicalDisk (a real PowerShell query) is tested by its mapping, not run. The light arrow's absence in a real DWM
window, the recovery page's refusal and the grayed Convert Dynamic were proved on testpc1 (above), not by a test here.
The palette and Dual Pane fixes were checked offscreen, not run through the capture again; Notepad++'s leftover list,
the System Inventory Report on the VM and the Windows USB 3-minute wait were not run again.

**Left behind.** testpc1: this round's package in C:\SAK, as the capture harness installs it, with its copy in
C:\SAKCapture\pkg and the runs' output in C:\SAKCapture\out; C:\SakIso and C:\SAKCapture with its two tasks, kept;
the console back at 1024x768 and Technician's apps theme back at dark; D: BENCH (32 GB NTFS) on the Best Buy NVMe,
as it was; Rig A stays on the disposable Seagate (MSR, E: SAMPLE, F: DONOR) and Rig D on the disposable USB stick
(H: BASICMBR); this round's scripts, probes, wizard probe and scheduled tasks removed. The capture VM was not used.
On the workstation: the package, the probe pictures and every proof picture under E:\SAK-Utility-Test-Scratch\round6.

### UI review round 7: the explorer heap corruption, and round 6's open list (2026-11-07)

From round 6's open list and the reviewer's re-check (`ui-review\recheck3.md`), on dev at 20e330ea. Every fix has a
test, and every test was drilled red with its fix broken in the source, one guard at a time, by a script that
restores every byte and touches the file: 42 guards. One more survived: the row-height half of N2 (Map
Users) passed with its line taken out, even under the app's theme, so the line was removed and the clipped
descenders stay open (below); the column half went red (19 px for a 337 px box). Judgement calls and items that were not defects are
named below.

**The heap corruption (High).** test_file_management_explorer_panel ended with 0xc0000374 about one loaded run in
30. Windows Error Reporting had kept round 6's minidump (2026-11-07 00:07), and a loop of 30 loaded Release runs here
(build load and an ASan run beside it) produced a second at run 17. The release binary has no PDB, but relinking the
same objects with /MAP alone gives a binary that differs in 4 bytes (time stamp and checksum), so its map names the
dump's frames. Both dumps show the same stack: QtTest, viewModesSwitchAndPersistExplorerSettings,
switchThroughViewModesAndVerifyVisibility's first statement, `listAction->trigger()`, and inside Qt6Gui the end of
QAction::activate, where the action's QPointer guard drops the shared weak reference with `lock xadd` and, only when
that was the last reference, tail-jumps to operator delete; that delete is the free that found the heap corrupt. The
reference is the last one only when the action was destroyed during its own trigger. It was: the pane's
selectionChanged handler calls updateActionButtons() synchronously, and that rebuilt the View menu with
menu->clear(), deleting every View action, the item size slider and its row, while one of them was still being
delivered; each rebuild also left an empty QActionGroup in the menu. Qt guards its own frames against a sender
deleted in its slot, so the exact write that damaged the heap is in Qt's code and was not pinned down; what the dumps
prove is the deletion at the point of failure. The View menu is now built once and refreshed in place (text,
enabled state, blockers, check marks, the slider's range and value), and nothing in it is deleted.
viewMenuActionsSurviveARefreshDuringTheirOwnTrigger changes the selection while the List action's triggered() is
still being delivered and checks the action and the slider survive and the menu holds one action group; with the old
code it fails every time. Proof under load: after the fix, 120 of 120 loaded Release runs clean (before it, 1 in 30
here and 1 in about a dozen in round 6). AddressSanitizer (the Debug build, with the runtime hooking the process
heap too) found nothing in six runs of the suite before the fix, solo and loaded; Qt's own code is not
instrumented, which is why the dump, not ASan, found it.

The same pattern elsewhere (a sweep of every menu clear, action removal and synchronous widget deletion in the GUI):
the breadcrumb deleted the segment button being clicked, and with it the overflow menu whose entry was being
triggered, because a segment's click navigates and navigating rebuilt the breadcrumb; old segments now leave the
breadcrumb at once and are deleted from the event loop. The Sort flyout kept one more hidden "Group by" submenu every
time it opened (clear() does not delete a submenu); the old one is deleted as the flyout is rebuilt. The New,
Selection, Sort and tab menus rebuild only as they open, the context menus are stack menus run with exec(), and the
AI transcript and Partition Manager rebuilds already used deleteLater.

The four explorer crash reports from 2026-11-04 (and three from test_diagnostic_benchmark_panel and two from
test_quick_action_panels) are not this: each is QtTest's watchdog ending a hung test, its main thread in
QDialog::exec, mostly QFileDialog::getExistingDirectory, opened by a press with nothing to answer it. They fell
between 01:39 and 03:26 while 7a1afcf4 (04:02, "Let a press return before its dialog opens, on every panel") was being
made: queuing each dialog-opening press broke test drivers that answered from a zero timer, and that commit rewrote
them to wait for the dialog's loop. No watchdog dump since.

**The AddressSanitizer pass over the GUI suites.** The Debug build of all 31 suites that link sak_gui ran under ASan
(the explorer suite seven times). One finding, a test defect: test_image_flasher_panel stopped on DriveScanner's
one-instance assertion, because init() makes a panel for every test and four tests added since built a second panel
beside it. In Release the assertion is compiled out, the second scanner took over the static instance its device
notifications go through, and its destructor then cleared it under the fixture's scanner. The app has one panel; the
tests use the fixture's. The suite now passes under ASan.

**Fixed, each with a test.** Storage Health reads Windows' model and bus for every physical disk once per run
(the hardware scanner's disk query without volumes), so a drive smartctl cannot read is named "PhysicalDrive1
(NS-PCNVMEHDE)" with its bus when no hardware scan has run, and every drive's bus is spelled as the inventory spells
it, "NVMe" not "NVME" (X1's rest). Temperatures have one style, the degree sign, in the SMART table, the stress
results, the SMART warning, the stress abort reason and the HTML report (X17). CPU Benchmark has a "Score:" line in
the score style, like Disk and Memory, and its two thread results are measurements (F40). The Disk I/O drive box says
"Run Scan Hardware first" until a scan fills it (X15). A running stress test says so in the status bar, the bar set
first so the message stays beside it (X3). AI page: disabled icons follow one rule in both themes, the drawing's
silhouette in the disabled label's colour, read as the icon is drawn (X2); the popups take the width their entries
need, without the fixed 420 px minimum (F21); the workflow pane's Close is secondary (F27); its headings use the
pane's sizes, which setMarkdown() had replaced with Qt's own (N17); the workflow picker has the pane's width, with
Add under it (DF11); the AI status ends in an ellipsis when the status bar squeezes it, with the whole text in its
tooltip (S22, "Context: pe"). Network: the adapter Status column takes its contents' width, measured as the theme
draws it (S15, "Disconnect..."; the old width was 168 px for 175 under the theme); a finished port scan puts its
result in the status bar (S22). Backup and restore: Map Users' merge-mode column takes its combo's width (N2, "Merge Into Destinati"); one
byte format on the restore folder page and its summary, the per-user dialog and both workers' summaries (X7); the
restore Wi-Fi page says once that a backup has none and spells Wi-Fi one way, as the backup page now does (X20, S24);
the last step's two options are one form, each box beside its label (X11); Installed Applications names a Store
app's publisher by its organisation, with Advanced Uninstall's helper (N9); Ethernet settings show addresses whole
(S15); "Select Users to Back Up" and "back up" as the verb in the wizard's and the worker's texts (low). Image
Flasher: a raw flash's steps reach the status bar and its bar ends with the run, completed, failed or cancelled (S22);
"1 drive available" (S24); the Windows ISO download bar counts bytes, with tenths below 1% (X19); the settings
dialog's Restore Defaults is secondary (X10). Vulnerability Scanner: ten columns that fit a 1280 px window beside
Patch Recommendation, which stretches and wraps (F18, S15), and the empty table says what to do (X12). File Explorer
and Advanced Search: the file list and the sidebar select in the theme's selection colour (S7/DN8); the preview
caption gives sizes as the list does and sits in from the pane's edge (X6); metadata dates read as the lists' times
(X16); an incomplete search's status fits beside the progress bar (N6). Partition Manager: Convert MBR/GPT names the
disk and its present style and starts on the other style (X21); the optimize and BitLocker dialogs' Copy and Open are
secondary, so the Queue action is the one primary button (X10), and the optimize row is "In-app optimization" (X9);
Quick Partition's count is "Partition count:" (X13); the operations list scrolls down only, so no horizontal bar
covers "Initialize Disk" (R1). Email Tools' file scan uses the app's byte format (F38). Advanced Uninstall's Version,
Size and Install Date take their contents' width (S15). "1 package", "1 file" and the administrator prompts' reasons
no longer repeat the requirement the prompt's first line states; the data-folder refusal's title is "S.A.K. Utility:
data folder" (S24).

**Before the push.** The T2 labels (product, release-tooling, tooling, cert) three times at -j 6, 312 tests
each, all green, and the whole-tree static gates clean.

**Not defects, and judgement calls.** The backup wizard's "< Back" on Select Users is right: that is its second page,
after the welcome page, and every wizard's first page has Back disabled (QWizard's own rule). X14, the log window over
the main window's right edge on testpc1: the owner's ruling keeps the log a detached window that snaps beside the main
window, and testpc1's screen is narrower than the two windows side by side, so it overlaps rather than going off
screen; it sits beside the window on any screen with room. S22 (a) and (b), "Explorer loaded" and "7 adapters found"
on other tabs: fixed in round 6 (the status bar clears on a tab change).

**Still open, with what each needs.** F23: Explorer's details lines are selectable labels, and a QLabel wraps only at spaces; a long path needs a
selectable text widget that wraps anywhere (zero-width break characters would go into every path a technician
copies). The horizontal bar keeps the whole line reachable meanwhile. X4's second half (Resize/Move's Support line
clipped at its descenders) and Copy Disk's 24 px target segment with no room for its label: both need the painter or
the dialog's layout reworked and a picture to judge them. S25: Benchmark, Application Management, Image Flasher and
Backup draw their light-tab icons in pale tones (1.2:1 to 1.6:1 on the tab); they need light-theme drawings, kept to
the rule round 5 set for File Management (half the ink at 3:1, under a fifth below 1.5:1). F36: the BitLocker folder
picker starts in the working folder (C:\SAK when launched from Explorer); Documents was ruled out in round 4 because
it is usually on the volume the keys unlock, and starting on "This PC" (Qt's clsid URL) is the proposal. X10's rest:
the QR dialogs put Cancel before the action and the batch uninstall's Remove Selected and Clear Queue are primary.
RG2 and S15's Email Items sender: round 6 widened the pane to 480 px; not measured again. The 146 other "(s)" plurals
in the GUI (the reviewer's listed ones are fixed). N2's clipped descenders: offscreen, themed or not, the
rows already fit the combos, so whatever clips them on testpc1 (DPI, the cell widget delegate) needs a picture
there.

**What no test here covers.** The administrator prompts' reasons, the data-folder title and the two package confirmations are wording with no test
of their own. The Windows ISO byte count is tested at the dialog; the builder's signal was not run (it needs a real
UUP download). The breadcrumb and Sort-flyout fixes are tested offscreen, not clicked in a real window. Whether a
long workflow name now fits the picker is a picture's question: this offscreen platform has no font files and its
stand-in font is about twice as wide as Segoe UI. No picture was taken this round: the visual checks above
(DF11's fit, N2's descenders, X4, Copy Disk, S25) are for the next capture.

**Left behind.** testpc1 and the capture VM were not used this round and are as round 6 left them. On the
workstation: the two minidumps, the cdb output and the relinked map under E:\SAK-Utility-Test-Scratch\round7\dump,
the loop and drill logs beside them, and the Debug (ASan) build in lane2's build tree.

### UI review round 8: round 7's open list, the plurals, and pictures of what rounds 6-8 changed (2026-11-07)

From round 7's open list and the coordinator's calls on it, on dev at 9c218abf. Every fix has a test, and every
test was drilled red with its fix broken in the source, one guard at a time, by a script that restores every
byte and touches the file: 27 guards, the plural test by a planted "attachment(s)". Two survived their first run.
Growing Resize/Move to its layout's height-for-width changed nothing a test sees, because the wrapped labels'
minimum heights already make the window grow; it was removed. Putting back only Application Management's pale
arrow left 51% of its ink at 3:1; putting back its whole old drawing went red (0%). The last two guards came after
review 4 (S25 below): putting back round 8's first thin-stroke drawing of Benchmark and Diagnostics, then of
Backup and Restore, each went red.

**Plurals (S24, app-wide).** 264 string literals in 57 files said "file(s)", "match(es)", "director(ies)" and
the like, in the panels, the AI assistant's tool results, the actions' reports and the log; the app loads no
translations, so Qt's tr("%n item(s)", "", n) showed "(s)" too. Counts are spelled with sak::countOf ("1 file",
"3 files"), moved from widget_helpers.h to format_utils.h so core messages use it; a sentence whose verb followed
the count was reworded so the verb does not depend on it ("Not cleaned: safety screening refused 2 selected
items."); a label with no count says what it means ("Step 2: Select Target Drives", "Export formats:", "Copy
Selected Rows"). The stress report's CSV header "Duration (s)" reads "Duration (seconds)". "http(s)" (a URL
scheme) stays. test_plural_placeholders reads every string literal under src/ and include/, comments left out,
and refuses any such placeholder; a runtime string is built from these literals, so it answers for every message
the code can build. Batch Uninstall's header and the program count said "1 programs" and count through countOf
too. One grandfathered duplicate message changed in both its places (the PST and MBOX search warnings), so its
entry in scripts/error_message_duplicate_baseline.json was edited by hand to the new text; the four stale entries
a regeneration would also have dropped were left for their own change.

**F23, File Explorer's details lines.** Properties, Safety and Evidence are read-only, frameless text boxes
(FileExplorerDetailsText, a QTextEdit) that wrap at a word boundary or, when a line has none, anywhere
(WrapAtWordBoundaryOrAnywhere), with no scroll bar of their own and as tall as their text at the width they are
given (heightForWidth on a copy of the document), so the details scroller scrolls them together as before. No
character is inserted: selecting and copying a path gives the path as it is. Each section is named for a screen
reader, beside its text.

**F36, the BitLocker key picker.** It opens on This PC: FOLDERID_ComputerFolder as a clsid URL, the form Qt
documents for a Windows virtual folder, given to a QFileDialog's setDirectoryUrl. It takes only file: answers,
so a virtual folder cannot come back as a destination. Qt's own dialog, which the test drives, cannot open a
virtual folder and says so; the test reads that warning as proof the place was handed over, and the Windows
picker opening on This PC is the testpc1 picture.

**X10's rest.** The single QR wizard puts Cancel after Next and after Generate, the batch QR dialog after Batch
Generate, and both Browse buttons are secondary, so the action is each page's one primary button. Batch
Uninstall's Remove Selected and Clear Queue are secondary beside the danger-toned Start Batch Uninstall.

**X4's second half, Resize/Move's Support line.** The Support line is a wrapped label in a form row, and the
form gave the row less than the label needs at the row's width: offscreen it held one line of the four the
text needed at 533 px, with the dialog's layout reporting it fitted (648 of 648 px). On testpc1, Move partition
start's two-line text lost its descenders. A partition operation dialog now gives each wrapped label, as its
minimum height, what its text needs at its width, on every layout change and resize; the window's minimum
follows from its layout's, so the dialog grows with it. A second guard written beside it, growing the dialog to
its layout's height-for-width, survived its drill for that reason and was removed.

**Copy Disk's target.** On a target much larger than the source, each copied partition was a 24 px segment too
narrow for any name. When the copied partitions cannot each be named where they land, the Target bar draws the
copy as one segment named "Copy of Disk N", wide enough for its name (segments now take a floor each), then
the space left; a target near the source's size still shows them one by one.

**N2's descenders.** A table's rows are as tall as its cell widgets ask (the vertical header resizes to contents
in placeCellWidgetsInWholeCells), so a themed combo box in Segoe UI keeps its descenders. Round 7 could not show
this offscreen because the platform's stand-in font is not Segoe UI; the test now loads Segoe UI from Windows'
fonts folder and draws in it at 9 pt, and without the fix the combo is 29 px in a row for one that needs 33.

**S25, the light tab icons.** Benchmark and Diagnostics, Application Management, Image Flasher and Backup and
Restore are redrawn for the light theme in darker tones of their own colours; their old drawings are kept as the
"-dark" files the dark theme already picks. Near-white parts that were holes in the white selected-tab drawing
stay holes (Application Management's tray is now open rather than pale), so the selected tabs look as before.
Measured as the reviewer did, on review 3's light app_main_window (ink: pixels that differ from the #cfd8e3
tab): Benchmark and Diagnostics median 1.17:1 with none of its ink at 3:1, Application Management 1.24:1 and
none, Image Flasher 1.44:1 and none, Backup and Restore 1.55:1 and none. After the first redraw, the test's
reading of the 20 px icons on the light tab: 63%, 80%, 92% and 71% of their ink at 3:1, and
tabIconsReadOnTheirTabsInBothThemes held these four in light too (half the ink at 3:1, under a fifth below
1.5:1), as it held File Management and Email Tools. Review 4's light app_main_window on testpc1 read them the
reviewer's way, every pixel an icon touches counted in full: Image Flasher median 3.53:1 with 81% at 3:1,
Application Management 3.53:1 and 61%, but Benchmark and Diagnostics 2.80:1 and 38% and Backup and Restore 2.78:1
and 47%. The test had weighed each pixel by its coverage, so a stroke a quarter of a pixel wide (the stethoscope's
tube) or a 2 px ring anti-aliased in a 3.3:1 blue (the arrow) counted for little; read pixel by pixel offscreen,
the two were 37% and 43%, as on the real tab. On the coordinator's call, a follow-up (46e51d00) gives the tube,
the badge and the arrow strokes and darkens the blues and the gold, and the test now also reads the four by the
reviewer's measure and wants more than half their pixels at 3:1 on the light tab: 62% and 65% offscreen. One
light app_main_window taken on testpc1 from that commit's package (SHA-256 2AFCC9FD...5615), read the same way
on the real tab: Benchmark and Diagnostics median 3.90:1 with 64% at 3:1, Backup and Restore 4.91:1 and 66%,
Image Flasher and Application Management unchanged (3.53:1, 81% and 61%). All four now have a median of 3:1 or
better.

**RG2.** No code change: round 6 widened the Items pane to 480 px. In review 4's email_inspector_message and
_headers on testpc1, in both themes, every sender in the Items pane reads whole at 1280x860 ("Marisol Quint",
"Ines Caldera") and so does the From / Name header; the pane's horizontal bar is for the columns beyond it.

**Before the push.** The suites these changes reach, then the T2 labels three times at -j 6 (334 tests each: the
label pattern also took in the 21 tooling-extended and cert-tooling tests), all green, and the whole-tree static
gates clean. The commit hooks' cppcheck then asked for a const reference in the Wi-Fi test's helper; that test
was rebuilt and rerun before the commit. T2 run 42395865259 on c759cba2 passed. For the S25 follow-up, the
theme test, the labels once more at -j 6 (334, green), and T2 run 42403749219 on 46e51d00, which passed.

**Not defects, and judgement calls.** The row-height fix is in placeCellWidgetsInWholeCells, so it reaches every
table with cell widgets: Map Users, the Wi-Fi saved networks and Quick Partition's table (the AI context list is a
list, not a table); their rows are sized to their contents. Copy Disk names partitions one by one whenever each
can be named where it lands, and otherwise draws the copy as one segment; the Source bar is unchanged. In the
light S25 drawings, two pale fills that were holes in the white selected-tab drawing (Application Management's
tray, Benchmark and Diagnostics' badge) are left out instead of darkened, so the selected tabs look as before.
Wiki pages that quote the old wording (check-drive-health "Scanned 2 drive(s)", extract-email-attachments
"Saved 12 attachment(s)", flash-iso-to-usb "Step 2: Select Target Drive(s)" and "target drive(s)",
wifi-qr-codes "Select export format(s):") need the new words; this round edits only the site's shot files.
Found while measuring and not in the item list: in light, Help and Support's and About's tab icons are pale
discs (0 of their ink at 3:1 on the tab, read by the same test), and Partition Manager's has 40% at 3:1.

**Still open.** Nothing from round 7's list is left in code; the pictures below judge N2, X4, Copy Disk, S25, F36
and RG2. Read pixel by pixel as the reviewer reads them, other light tab icons sit under half at 3:1: Email Tools
43%, Network Management 42% and Partition Manager 35% offscreen, and Help and Support's and About's pale discs 0.
None was in this round's list; the test reports them and holds only the four S25 redrew to the new measure.

**What no test here covers.** The plural test reads literals; whether each reworded sentence reads well is
review, not test (the suites' own assertions cover the messages they already pinned, now in both forms where one
line added it). The Windows folder picker opening on This PC is a picture, not a test (Qt's own dialog cannot
open a virtual folder). The S25 numbers above are offscreen at 20 px; the pictures are the real tab.

**Review 4: pictures of what rounds 6, 7 and 8 changed, on testpc1.** From the Release package built at
c759cba2 (SHA-256 38787171...CE28), installed by the capture harness, and the main worktree's sources at that
commit for its label map. 95 wiki shots in both themes, 190 rows: 186 pictures (93 light, 93 dark), each passed
through the harness's privacy gate and looked at by eye, in E:\SAK-Utility-Test-Scratch\capture\review4 with an
index.json in review 3's form that names the item or items each picture proves. What the round 8 items show:
bitlocker_output_folder and screenshot_settings_output (F23: a folder path wraps inside its word in the Details
pane, no horizontal bar); bitlocker_folder_prompt (F36: the Windows picker opens on This PC, the drives side by
side); net_wifi_qr_wizard, _qr_output and _batch_qr (X10: Cancel last, Browse secondary, one primary button) and
app_mgmt_uninstall_batch (X10 and "2 programs"); partition_manager_move_dialog (X4: the two-line Support text
whole, the window taller) beside _resize_dialog; partition_manager_copy_disk_review (Copy Disk: the 238 GB disk
onto the 7.28 TB Seagate reads "Copy of Disk 1" then Unallocated); restore_wizard_map_users (N2: Segoe UI combos
whole, "Merge" with its descender); email_inspector_message and _headers (RG2, above); app_main_window (S25,
above); and plurals throughout ("Found 1 saved Wi-Fi profile.", "6 recoverable files found", "23 files, 7 file
types", "3 drives available", "Step 2: Select Target Drives", "Writing to 1 drive...", "Select export
formats:"). The other rows are the round 6 and 7 screens, each with its items in the index. Not captured, in
either theme: app_mgmt_uninstall_leftovers (the shot really uninstalls Notepad++, whose own uninstaller asks
questions only a person answers; at the 600 s wait the list still read "1 program"; review 3 could not capture
it either) and restore_wizard_progress (a real restore applies network settings over the link the capture runs
through). 64 rows ran testpc1 variants, kept in the round's scratch and named in each row: its own disk and folder
names, "Windows (C:)" for the VM's "Local Disk (C:)" with SAK-Samples reached by type-ahead in a tree too long to
show it, AnyDesk for the absent VLC in Batch Uninstall (Apple Software Update's version 2.7.0.3 read to the
privacy gate as an address), a click and Home in the ISO dialog's Builds list for the operator's click, and
pauses where a menu or the edition list was slower than the steps. One site shot file was edited, uncommitted, and
recorded in shot_edits.json: help.json's wait for help_data_folder_error now reads "S.A.K. Utility: data folder",
the title round 7 gave the box. The gate masked the real addresses and MACs (Network Adapters, both Ethernet
pages), the saved network's SSID, Admin's profile path and the restore summary's computer name; link-local
169.254 addresses and the disposable drives' serial numbers stay, as in review 3. Found while capturing, not
defects of the app: the harness's 10-minute batch limit cut the first sample backup (Admin's 4.9 GB), so the
runs took a longer limit; the Image Flasher's "Unmount drives on completion" ejects the stick's media, and Windows
then lists it with no media and size 0, so a load-media request went to the pinned stick between flashes; on
this stick Clear-Disk left an MBR disk, not RAW, so Quick Partition and Convert MBR/GPT show "Keep MBR" and "(now
MBR)" where the VM showed a RAW disk; and the light run's Optimize Power left High performance, so the dark run's
first try had nothing to switch, and Balanced was restored before its retry.

**Left behind.** On testpc1: D: BENCH (32 GB NTFS) and Rig A on the disposable Seagate (E: SAMPLE, F: DONOR,
BitLocker off again on F:); the console at 1024x768; Technician's apps and system theme dark; the Balanced power
plan; C:\SakIso; C:\SAKCapture with its SAKCapture and SAKCaptureElevated tasks (its output folder emptied, and its
package cache now holding the S25 check's package); C:\SAK, the harness's install of the 46e51d00 package from
the S25 check; Notepad++, which the uninstall shots need; and the disposable USB DISK 3.0 stick holding the
sample Alpine image the flasher shots wrote, its media loaded. Removed: the account Sam and its profile, the
sample files and folders on C:, D: and E: (D:\SAK-Samples held the BitLocker key backup of the throwaway F: key,
the sample backups and the Settings screenshots with the real SSID), C:\Program Files\SAK-Test, the round's job
folder and job task. The capture VM was not used and its snapshot was not touched.

### Certification rig: a BIOS install that failed, and a run that went on (2026-11-08)

The second final run, at f0118642, passed vhd 12/12, data 5/5 and boot-uefi, then built its BIOS install and failed in a way the rig did not see. The fixture's guest job logged `JOB STOPPED: DISM capture failed with exit code 21`, and `Invoke-GuestElevated` returned that log without failing, so the group went on to start a disk with no Windows on it. The run was stopped by hand; testpc1 was not reached.

**Why DISM failed, twice.** The fixture captured this Windows through a VSS snapshot of C: mapped as R:, which takes half an hour or more. C:'s shadow storage limit was 5.10 GB, 1% of the volume. Volsnap event 33 deleted shadow copies to stay under it at 22:48, 22:50, 22:57 and 23:02:55; at 23:02:52 System Restore's scheduled task (`srtasks.exe ExecuteScheduledSPPCreation`) had made a new snapshot, and the deletion at 23:02:55 took the oldest, the capture's. dism.log at 23:02:58: `R:\Windows\WinSxS\...\Microsoft.PackageManagement.MetaProvider.PowerShell.dll (HRESULT=0x80070015)`. The first fix set C:'s shadow storage to 40% before the snapshot, and the rerun at b5906c13 logged 102 GB (40%) at 02:32. At 03:12:05 another scheduled snapshot came in (VSS 8231, `taskhostw.exe`), volsnap deleted three copies "below the user defined limit" at 03:12:08, the limit read 5.10 GB (1%) again afterwards, and DISM failed at 03:12:08 with 0x80070006 on `R:\Windows\SysWOW64\WindowsPowerShell\v1.0\powershell_ise.exe`. System Restore puts its own limit back. No setting made in the guest keeps a shadow copy safe for the length of a capture, so the fixture no longer uses one: the rig clones the VM's system disk to a throwaway VDI with the VM off (`CloneSystemDisk`, `VBoxManage clonemedium`) and attaches it as a third disk; the fixture onlines it once through diskpart, which gives it a new signature for the one it shares with C:, sets it read-only, maps R: to its Windows partition's own device, checks the SYSTEM hive is there, and captures from that offline copy, with DISM's scratch on T:. The clone is detached and deleted afterwards, on failure too. Two trials on the VM, at about 03:25 and 03:35 on 2026-11-09, before the run: `clonemedium` of the system disk took 231 s; the clone came up as `offline=True reason=Collision`; `online disk` gave it a new GUID and `attributes disk set readonly` left it `readonly=True`; R: mapped to `\Device\Harddisk1\Partition3` with `SYSTEM hive present: True`; and `dism /Capture-Image` of `R:\Windows\System32\drivers` (572 files) "exited 0 in 17 s; wim 59.7 MB", the image reporting `Size : 136,795,997 bytes`. A full capture of the clone was started in the first trial and stopped after three minutes by design; its WIM was still 0 MB then, so the length of a whole capture from the clone is not yet measured.

**A third stop: the VM's Windows bugchecked (observed rig fault).** The rerun at f7619773 stopped at 04:48 on 2026-11-09, seven minutes into the vhd group, when the rig's next guest command found "The guest execution service is not ready": Windows had restarted. WER and the minidump: `BugCheck 0x139 (0x3, 0xffffd20c93d71e90, 0xffffd20c93d71de8, 0x0)`; WinDbg 1.2611 `!analyze -v` (run on testpc1): `FAILURE_BUCKET_ID 0x139_3_CORRUPT_LIST_ENTRY_KTIMER_LIST_CORRUPTION_nt!KiCancelTimer`, process `dwm.exe`, image `ntkrnlmp.exe` 10.0.26100.9711, stack all `nt` from `NtWaitForMultipleObjects` through `KiSwapThread` to `KiCancelTimer+0x108`. A timer queued on the desktop compositor's thread was corrupted, which points at a graphics or timer user such as VBoxWddm, not at a storage driver or this app: no storage driver, vhdmp or app process is on the stack, and the row's step client (vhd.quick-partition-custom) had already logged its last scan and exited. In the same minutes Windows Update installed Microsoft.WindowsAppRuntime three times (04:46:29, 04:47:21, 04:47:52) and the Edge installer failed (04:47:04). Before the next run, after restoring `pre-round8`, the VM was quietened, and the run's log holds the same record: 04:58:30 policy `HKLM\SOFTWARE\Policies\Microsoft\Windows\WindowsUpdate\AU` NoAutoUpdate=1 and `HKLM\SOFTWARE\Policies\Microsoft\WindowsStore` AutoDownload=2; wuauserv, UsoSvc, InstallService, edgeupdate and edgeupdatem stopped and Disabled; TrustedInstaller stopped and left on Manual, since a DISM or servicing step may need it; 04:58:34 task `\Microsoft\Windows\SystemRestore\SR` and the MicrosoftEdgeUpdate tasks Disabled, the one that was running stopped at 04:58:48. These are VM settings, not product or rig code, and the next restore of `pre-round8` undoes them.

**The rehearsal at f7619773, 2026-11-09.** Launched at 05:00 after that hygiene, it ran every group to the end in 409 minutes. On the VM: vhd 12/12 (38 min), data 5/5 (9 min), boot-uefi (22 min), boot-bios (99 min; the clone's full capture took 48 min, apply, bcdboot and bootsect 23 min). On testpc1: ssd-device 3/3 (232 min: ReTrim 1.2 min, the secure-erase overwrite 58.7 min at about 73 MB/s, the hardware wipe 172.2 min at about 25 MB/s with 19.1 MB/s sustained in places, the group 7.5 min inside its 240-min limit), hdd-device 2/2 (4.1 min; the defrag on the Seagate with Windows' media type `Unspecified` and the drive's 5425 rpm), and data-device 4/4 (4.5 min). Select accepted all 30 rows. The claim block it wrote said `CodeCompleteOnly`, because the worktree then held another fix round's uncommitted product edits and the status reads the tree's digest; against a clean checkout of f7619773 the same evidence computes `NamedDevicesValidated`, 12/12 and 18/18. A Reset Network defect found by the VM smoke the same day means another final run after its fix, so this run is a rehearsal: its evidence is kept outside the repository, and nothing under `certification/` or the claim block is bound to f7619773.

**Why the run went on.** `Get-RigJobFailure` now reads a guest job's log, and `Invoke-GuestElevated` fails the step on `JOB STOPPED`, `NOT DONE after`, a nonzero `exit`, or a log with no exit line, after showing the log. A run of rows may exit 1 for a failed row, because its group checks each row's report; a run of rows that stopped still brings back what it wrote, then fails. The BIOS build detaches its disks, deletes its scratch and its unbuilt disk, and stops its group when the fixture fails.

**A second reliance on the silence.** `Get-RigBootFacts` read a fixed `boot-facts.json` from the proof VM's disk. The UEFI and BIOS repair rows start the same disk twice, so a facts job that failed on the second start would have returned the first start's facts. It now deletes that file before the job, and a failed facts job fails the proof.

**Proof.** `test_partition_manager_rig_pc_target` gains ten checks: each failing log fails `GuestJob`, a clean one passes, rows that exit 1 come back, rows that stopped come back and fail, stale boot facts go first, and the fixture reads an offline clone, read-only, made with the VM off and deleted after. Eight drills, one guard each, each red in that test, the scripts restored byte for byte. Not tested here: the group's own cleanup after a failed BIOS build, which needs the VM.

### Partition Manager: a slow scan read as no disks, and the final run's two stops (2026-11-08)

The first final certification run at 17a40a4d stopped in its VM phase, on two faults. Neither touched testpc1.

**8 of 11 VHD rows: "The inventory scan found no disks".** Each step client's standard error said why: `Partition Manager inventory scan returned 0 disks, 1 warning` and `inventory warning: Process timed out`. It was the standard-user browsing scan, one powershell.exe under a 30 s limit (`kTimeoutProcessLongMs`), on a VM whose Mac host was throttled to 31-43% CPU. The guest's own clocks disagreed under that load: a client that ran 22 s by file time held a scan its timer stopped at 30 s. The same scan in the same VM, idle, with a fresh VHD as a row has one, took 10.4-11.7 s: `Get-PhysicalDisk` 4.3-5.3 s, compiling the dynamic-disk probe 0.8-1.4 s, loading the BitLocker module 0.4-0.8 s, partitions and volumes about 1.9 s. A product fault: a slow PC read as having no disks.

**The fix.** The scan writes a progress line on standard error as it starts each step, disk, partition and admin-only read (`SAK-SCAN-PROGRESS`). `InventoryScanLiveness` stops it only after 30 s with no progress line, or 5 minutes in all, for the browsing scan, for Apply's re-read in the elevated helper (whose progress frames carry the same lines, and whose quiet clock starts once the helper runs, not while UAC waits), and for the read-only scan. A scan stopped either way lists no disk, is marked `scan_did_not_finish`, and says "The disk scan did not finish: no progress for 30 s (last step: ...)" or "... within 300 s ..."; the panel adds "Click Scan Disks to try again." and Apply refuses on it as before. Each volume lookup and each disk's partition list runs as a storage job bounded at 20 s (`Invoke-SakBoundedQuery`), and fsutil's dirty-bit read and smartctl's rotation rate run bounded too (`Invoke-SakBoundedProgram`, shared with the defrag script), so one that does not answer is that volume's or that disk's error and the other disks still list. The panel shows "Scanning disk N of M" in the status bar and over the table. A standard-user scan no longer loads the BitLocker module, and the dynamic-disk probe compiles only when Get-Disk left a disk out. Not bounded: a per-volume BitLocker read and the first storage call that loads the module; a hang there trips the quiet limit, and the scan says it did not finish.

**Certification tooling.** The step client's refusal for an empty scan carries the scan's own warnings. A group stops at its first failed row, in the guest and in the group runner, and the rig brings back only rows that ran.

**boot-uefi: a sign-in that did not land.** The first boot proof of `external.boot-repair-uefi` reached sign-in, the rig typed the password once, and three minutes later the elevated task had not started: "is anyone signed in?". The screenshot taken before typing was black; Guest Additions report nobody signed in before the sign-in screen is drawn, and keys typed then are lost. The boot proof, a kept proof VM and its facts never checked that a sign-in landed, though the main VM's start did. `scripts/partition_manager_rig_sign_in.ps1` is now the one routine: type, wait up to 90 s for Windows to name a signed-in user, try four times, else stop as "did not sign in".

**Proof.** Added: `inventoryScan_aSlowScanThatKeepsMovingFinishes`, `inventoryScan_aScanThatGoesQuietDidNotFinish` (partial JSON written before the stall is not taken as a list), `inventoryScan_aScanPastItsCeilingDidNotFinish`, `inventoryScan_oneVolumeThatDoesNotAnswerIsThatVolumesError` (stand-in jobs, and a parse where one volume's lookup failed and both disks list), `inventoryScan_writesProgressAndSkipsWhatItCannotUse`, the panel's `aScanThatDidNotFinishSaysSo` and `aScanShowsWhichDiskItIsOn`, the step client's `step-empty-scan-says-why`, `test_partition_manager_rig_sign_in`, and the group stop in `test_partition_manager_rig_pc_target`. Eleven drills, one guard each, each red in its named test, sources restored byte for byte and rebuilt green.

### Partition Manager: a USB hard disk Windows cannot name, and the defrag row (2026-11-08)

The final certification's preflight found the defrag row could not pass on the rig's hard drive, and that a technician could not defrag it either. Windows reports the Seagate Expansion Desk 8 TB as `Unspecified`, because the USB bridge hides its type, and the validator, the defrag script and the matrix each required HDD. Windows' other sources do not settle it: `Win32_DiskDrive` says "External hard disk media" for SSDs in USB enclosures too, and the seek-penalty query fails on this bridge. smartctl does settle it, read-only on the PC: the Seagate reports 5425 rpm, and the Best Buy NVMe enclosure reports no rate. Owner's ruling, the same day: accept the drive's own rotation rate.

**The product.** A drive Windows reports as `Unspecified` counts as a hard disk only if it reports a nonzero rotation rate through the bundled smartctl. No rate stays not-HDD and is refused. A rate never overrules any other answer from Windows, and a model naming it an SSD still wins. Reading the rate takes administrator rights, so a standard-user scan leaves the drive pending: Media type and Optimization mode say "Unknown until Apply" and Queue Defrag is on, the same treatment as BitLocker. Apply's own scan asks the drive and the validator decides on that. One function, `Get-SakRotationRateRpm`, serves the scan and the defrag script, bounded at 30 s, and anything but a rate is 0. The on-screen strings are not new.

**The certification rule.** Changed only through `scripts/generate_partition_manager_matrix.py`. The check `windows_reports_a_hard_disk` is now `drive_reports_it_spins`: Windows reports HDD, or Windows reports `Unspecified` and the drive reports a nonzero rate. The row records Windows' media type exactly as Windows gives it and smartctl's `rotation_rate_rpm` as separate fields, and the verifier decides from both. No derived value goes in the Windows field. The rig stages the bundled smartctl with the binaries, because both the app and the rows now read it. A VirtualBox disk is still not accepted at all.

**Proof.** Added: `safetyValidator_defragTrustsTheDrivesOwnRotationRate` (USB hard disk allowed, USB SSD with no rate refused, Windows SSD with a rate refused, other Windows answers and a model naming an SSD not overruled), `safetyValidator_defragWaitsForApplyWhenTheScanCouldNotAsk`, `standardUserScanLeavesOnlyAnUnspecifiedDrivePending`, `scriptBuilder_defragAsksTheDriveOnlyWhenWindowsCannotSay`, `driveRotationRateFunction_readsWhatTheToolReports` (it runs the function against a stand-in that reads no disk), `applyDecidesDefragOnTheDrivesOwnRotationRate`, `diskDefragWaitsForApplyOnADriveWindowsCannotName`, and the `drive_reports_it_spins` cases in `test_partition_manager_row_evidence`, including a device with no rate failing. Sixteen drills, one guard each, each red in the named test, the sources restored byte for byte and rebuilt green.

**Not covered.** No test here runs smartctl against a real drive: the rows do that on the PC. The rate is what the drive says of itself, through its bridge, and a bridge that hides it leaves a real hard disk refused, as before.

### UI review round 10: review 5's findings, Cancel during a flash, and review 6 (2026-11-08)

From the independent review of round 9's pictures (`ui-review\recheck5.md`: 148 of 150 pictures read, five
regressions and 23 new findings) and the coordinator's item list, on dev at 5f01bfee. Every item was confirmed on
that commit first. Two commits: d8a44a0f (the items) and 823baafb (what review 6's first pictures showed d8a44a0f
had left). Every fix has a test, and every test was drilled red with its fix broken in the source, one guard at a
time, by a script that plants the mutant, builds, runs the tests, restores every byte in a finally and touches the
file (testpc2's W:\sak and lane2): 99 drills, 91 red at once. The eight that were not: rg6-send-built (the Send
button's icon at construction; updatePrimaryActionButton replaces it before the page shows, so the mutant changes
nothing); rg9-not-fitted (the first test called fitToHeight itself; it now checks the dialog as it opens: no scroll,
or as tall as the screen allows; red); z6-uninstall-refresh and z6-uninstall-two-primaries (the window-wide check
counts enabled buttons, and Advanced Uninstall's toolbar is disabled while its list loads; a direct test of the five
tools is red); z6-offline-install (Offline Deploy is a sub-tab the window-wide check does not open; a direct test is
red); z12-opaque (the frame alone; the list covers it, so the popup and its list both see-through is the defect, and
that mutant is red); z17-band (Qt's style sheet polish sets WA_StyledBackground itself; removing the transcript's
style sheet is the defect, red); z9-pane-bottoms (the inactive pane's second line no longer aligns the panes, the
footer sync does, and its mutant is red). Every guard's tests passed again on the restored code.

**Must-fix.**
- Z1, no Cancel while a flash wrote or waited for Windows to see a new Windows USB (safety).
  beginConfirmedFlash set the buttons before it showed the progress page, so updateNavigationButtons saw step 2:
  Cancel hidden, Back shown. The page switches first now: Step 3 shows a red Cancel and no Back for the whole
  write, the USB wait included. Cancel asks, No the default; then it is spent and the page says "Stopping the
  write..." until the writer says how it ended. The completion page reads "Flash cancelled" and what the drive
  holds: nothing written and the drive as it was, or writing had started and it needs flashing again or formatting
  (the raw writer's bytes-written count and the Windows USB writer's targetWasWritten() decide; a writer gone
  before it reported is taken to have written). Z3 with it: the write reports its progress from its start, so the
  status bar holds "Image Flasher: Writing to 1 drive..." for the whole write, as a running job's message does (it
  fell back to "Ready" after 5 s).
- RG9, the Windows ISO dialog ran past 768 and 900 px screens with its buttons below them. Its groups and progress
  sit in a frameless scroll area with Download, Cancel and Close below it, outside the scroll, and it opens at its
  content's height capped at the screen's available height less the window frame. Review 6 also found two filled
  buttons (Fetch Builds, Browse) beside the disabled Download & Build ISO: they are secondary.
- Z2, the light progress label (#0f172a) over a #3b82f6-#2563eb chunk at 2.6-3.5:1. The light chunk is
  #93c5fd-#60a5fa; dark keeps its deep fill and white label from the theme's gradient; the AI workflow bar takes the
  theme's.
- RG6, the AI page's Close/Stop (a blank square) and disabled Send and Rename Chat (hairlines): one-colour drawings
  of their own (button-close, -send, -rename, -attach), solid at 20 px enabled and disabled.
- RG7, Partition Manager's disk icon in dark: the table, action list, menus and disk map take sak::themedIcon, an
  icon engine that picks the theme's drawing when it paints.
- RG8, the backup's Installed Applications gave the Publisher what the longest names left: Version and Publisher fit
  their contents and the name takes the rest. The first test survived (one long name; Qt keeps a stretched section's
  old width when nothing is left); it now walks the name from a few words to wider than the page.

**Lows.**
- RG5 and Z7: each review-bar segment's floor is its label's width plus room; neighbours have a line between them;
  the map, legend and bars share one fill. Review 6 showed no line in the real Copy Disk wizard: the line took the
  preview's own Base colour, which a wizard page's style sheet makes transparent. It takes the application's base
  colour, and a test opens the real wizard in both themes and finds it. The table and map name a letterless
  partition "EFI", "MSR", "Recovery" or "Partition N".
- Y8's rest, App Data: name and path fit their contents, Size takes the rest, a wider path scrolls the list.
- Y20's rest and Z9, File Explorer. Type takes the name Windows gives the type, as File Explorer shows it ("Text
  Document", "PNG File", "File folder"; d8a44a0f's Qt MIME names read "Text/csv" on Windows). Name takes what the
  other columns leave, never under 160 px; a pane too narrow for that (about 320 px side by side with the details
  pane open) leaves out Tags, then Modified, then Size, and takes them back when it widens, never saving them hidden.
  Side by side, the panes' footers are held at one height, so both lists end on one line.
- Z4, dark tables: header in the border shade, a selected row #1e40af.
- Z5, a selected file's icon keeps its normal drawing on the light selection.
- Z6 and Z6a, one filled button per page or group box: Advanced Uninstall's Refresh, Batch, Select All, Deselect
  All and Settings; Network Adapters' backup and restore and the servers' Start; Advanced Search's regex, target and
  preference buttons; Offline Deploy's Install from Bundle; the wizards' Scan, Select All, Customize, Browse and
  Auto-Map; Wi-Fi Manager's Connect with Phone/Tablet and Scan Known Networks; the AI rail's browser extension button;
  the ISO dialog's Fetch Builds and Browse: secondary. Reset Network is red.
- Z8, Store apps by the DisplayName Windows' PackageManager gives, in the same PowerShell call; none, the name.
- Z10, the preview caption one gap below the Details/Preview switch, hidden when empty.
- Z11, the View menu's "Item size" in the border colour: the command bar's separator rule (`#fileExplorerCommandBar
  QFrame`) matched the label, a QFrame too, inside the button's menu. The rule names the separators; the row is on
  the menu's colour.
- Z12, the command palette is opaque (its style sheet now a style constant) and as tall as its results.
- Z13, a finished restore shows Finish only, its Cancel buttons disabled and hidden; round summary bullets.
- Z14, Benchmarks' Run buttons one gap below their bars, result lines at one pitch.
- Z15, every tab page paints its own background, so Log rows sit on the page colour.
- Z16, the AI status line: Context before the counts, the access mode as its box names it, Phase only while one runs,
  the turn and session in one form, and "none" for both until there is a turn (review 6: the idle line still ran
  past the status bar at 1280 px).
- Z17, the transcript band and chips take one fill; the chip's close X follows the theme.
- Z18, the light headers' icons for File Explorer and Advanced Search, Duplicate Finder, Advanced Uninstall, the
  Vulnerability Scanner, Network Adapters, Wi-Fi Manager and Benchmarks redrawn so their pale parts stand 3.2:1 on the
  page and their lines darker; the old drawings are the dark theme's. Action cards' logos are left as drawn.
- Z19, the leftovers are a "Leftover Items" group; "Loading installed programs..." only over an empty list.
- Z20, Email Inspector's page arrows together; the list starts unsorted.
- Z21, wrapped preview lines hang under their text.
- Z22, the findings table takes three quarters of the Vulnerability Scanner's split.
- Z23 and wording: Check Disk's summary one sentence a line; "Then select the users to back up."; "It cannot be
  written back."; a USB stick whose SMART a standard user cannot read is logged as a warning; Screenshot Settings
  names its file "Wi-Fi_Settings" (test_user_text_spelling refuses "WiFi" before a non-letter).

**Checks.** The raw flash's confirmation has No as its default and Enter answers No (drilled). Z6a, Z12 and Z17 are
held by the tests above; Z12 and Z17 are also pictured in review 6. Z6a's Select All and Deselect All, and Z19, sit
in Advanced Uninstall's leftovers step, which review 6 did not take (it needs a real uninstall): tests only.

**Review 6.** `capture\review6\{light,dark}\`, with `index.json` naming what each picture proves and the
package it came from: 35 shots of only the screens this round changed, in both themes, 70
pictures, each looked at; 44 on package r10a (d8a44a0f, SHA-256 1E4F53D9...4BDE) and 26 retaken on r10b (823baafb,
SHA-256 6E4306D6...6D8E) for the screens its commit changed. testpc2 took 64 of them; the VM took only the six
account-listing backup wizard pages (Select Users, Installed Applications, App Data) and is back at its pre-round8
snapshot, powered off. Z1's proofs are on testpc2's disposable Samsung Flash Drive (256 GB; pinned
by model, serial, size and bus before every write): flasher_progress (a 2 GB image mid-write, red Cancel, no Back,
the status bar at 6-9%), flasher_cancelled ("Flash cancelled" and "Writing had started, so the target drive is not
usable as it is...") and flasher_windows_usb_wait (Cancel during "Waiting for Windows to recognize the new
partition... 0 s of 180 s"). RG9 at 1366x768: flasher_windows_iso_builds_1366, 722x712 on a 768-line screen, groups
scrolling, Download, Cancel and Close in view; at 1600x900 it is 844 tall. Six rows have no picture:
backup_wizard_progress, restore_wizard_permissions and restore_wizard_progress need the VM's throwaway data disk
(the sample backup), which round 9's cleanup removed; their items are held by tests. The first pictures, on r10a,
are what found 823baafb's four fixes (the wizard's invisible dividers, "Text/csv" and the 320 px dual pane, the idle
AI line still cut, the ISO dialog's two filled buttons). Seen and left as judgement: a wide view's Name column
still cuts Screenshot Settings' 36-character file names (Name takes all the room the other columns leave; the full
name is in the tooltip and the details pane); Diagnostics' four one-click maintenance tools are filled, as review 5
saw them without a finding; the AI rail's Add is filled beside Load Key once a workflow is chosen (two sections).

**Static gates and suites.** All of ci.yml's static gates (lizard 1.24.3 from the main venv) green at both commits.
Local label suite, T2's exact labels ('^(product|release-tooling|tooling|cert)$'): 316 of 316 at 823baafb. The
broader unanchored set, which adds the 21 cert-tooling and tooling-extended tests: 337 of 337 at d8a44a0f and at
823baafb, the two app-launching tests skipped as always locally (823baafb's first run met
test_windows_runtime_dependencies' stale-build guard, after the local drills had relinked sak_gui.lib but not the
app; a full relink and rerun were clean). Two loaded -j 6 runs of the 20 changed test executables, each repeated
twice: green. T2: run 42503233394 (d8a44a0f) and run 42511319680 (823baafb) green.

### Partition Manager: steps Windows finishes after Cancel (2026-11-09)

A Wipe Disk's full format kept writing in Windows' storage service for half an hour after the app and its helper
were killed, while the app had said "Command cancelled" and "Partition operation batch cancelled". A VM run killed
each kind of step mid-way with Stop-Process -Force: `Format-Volume -Full`, `Optimize-Volume -Defrag` and `-ReTrim`, a
shrinking `Resize-Partition` and `Repair-Volume -Scan` went on in Windows; cipher.exe /w and convert.exe stopped at
once; an extend, Clear-Disk, a quick format and `Optimize-Volume -Analyze` end too quickly to matter.

- FIXED: each step that hands such work to Windows writes a marker just before and just after the cmdlet
  (`src/core/windows_continued_work.cpp`): `SAK-WINDOWS-CONTINUES|BEGIN|<work>|<bytes>` and `...|END|<work>`,
  through `[Console]::Out` (as pipeline output the End marker waited behind the cmdlet's returned object until the
  script ended; checked with a harmless script under powershell.exe 5.1 in both the command-line and stdin forms),
  the End marker from a `finally`, all on one line so a disk guard goes in front of both. Sites: Wipe Disk (the full
  format and the SSD ReTrim prelude), Wipe Partition, Format and Create with a full format, HDD defrag and its scan,
  SSD ReTrim, Resize when it shrinks, Split, the ext shrink, Check File System, Scan File Systems, the post-checks of
  Allocate Free Space, Change Cluster Size, Move, Primary/Logical, Volume Serial and Dynamic-to-Basic, and Check Disk
  Errors' scan. The helper already streams a step's stdout, so the executor reads the marker as it arrives (its relay
  is now a direct connection on the step's thread), and the controller holds the phase.
- FIXED: while a step is in that phase, Cancel is off (`PartitionManagerController::canCancel`), a cancel request is
  refused with the reason, and the panel says the step cannot be stopped once it has started and that Windows
  continues it even if S.A.K. Utility is closed, with when it started. The close prompt says closing will not stop it,
  asks "Exit anyway?" instead of offering "Exit after cancelling" (`RunningOperations` takes an optional note per
  operation), and exiting still stops the step's script and everything queued after it.
- FIXED: a step whose script ended (cancel, close, timeout, lost helper) with its phase open is reported as possibly
  still running in Windows, and the batch as "stopped", not "cancelled" (log, report, popup as a warning, assistant
  result). Check Disk Errors stopped during a drive's scan says Windows may still finish that read-only scan. The
  Optimize Drives dialog no longer calls the defrag and ReTrim "cancellable".
- Tests: `test_partition_manager_core` (`windowsContinued_*`, `partitionExecutor_streamedMarkerReportsTheWindowsPhase`,
  `..._stopDuringWindowsPhaseIsNotCalledCancelled`, `..._windowsPhaseReachesAnotherThread`),
  `test_partition_manager_controller` (`windowsPhaseTakesCancelAwayUntilItEnds`), `test_partition_manager_panel`
  (`windowsPhaseDisablesCancelAndSaysSo`), `test_running_work_exit_guard` (`workWindowsFinishesIsNotPromisedAStop`,
  `cannotStopTextForEveryIntent`), `test_check_disk_errors_action` (`aStopDuringTheScanSaysWindowsMayFinishIt`). 16
  drills, each guard broken on its own, its test red for that reason, restored byte for byte: the marker helper
  (every outliving kind unmarked), a marker on cipher.exe, `canCancel` ignoring the phase, the cancel refusal, the
  panel's phase connection, the notice's visibility, the close note, the prompt's question, `cannotStopNotes`, the
  batch's "stopped" message, the output-based phase check, the streamed Begin signal, the report's step status, Check
  Disk Errors' stopped message and its scan marker, and the controller clearing the phase at the batch's end.
- FIXED: a killed script also skips its own cleanup. The VSS backup helper (`Invoke-SakBackupViaShadow`) left its
  shadow copy and its `sak-shadow-<hex>` link in the temp folder; cipher /w left EFSTMPWP and its fill files on the
  volume. The scripts now write `SAK-CLEANUP|CREATED|<SHADOW|LINK|CIPHER>|<value>` the moment each exists (the
  shadow's ID as Create returns it, the link's path before mklink, cipher's folder only when it did not exist before
  cipher started) and `...|RELEASED|...` once their own finally has removed it. After a step ends without success,
  the executor runs a cleanup in the same helper (`src/core/partition_stop_cleanup.cpp`) for what is still claimed:
  the link only while it is a link, the shadow copy only by `Get-CimInstance Win32_ShadowCopy -Filter "ID='{id}'"`,
  cipher's folder only while it is a plain folder of plain files. A value that is not exactly what the scripts write
  (a GUID, a `sak-shadow-` + 32 hex path, one letter) is never followed. The step's result, the batch's message, the
  report and the assistant's result say what was removed and what was not, with why; a helper that is gone is not
  relaunched for it, and its leftovers are reported as not removed.
- INCOMPLETE (found on the way, older than this change): when Create succeeds but the new shadow copy cannot be
  read back, the backup helper falls through to a live copy and never removes that copy, even when the step
  succeeds. A stopped step now removes it; a successful one still leaves it.
- Live check on the VM (48 GiB VDI, real app and helper; pictures in
  `E:\SAK-Utility-Test-Scratch\certification-final\live-check\key\`): the phase notice, the disabled Cancel, the close
  prompt and the cipher cleanup passed. It found four more, fixed here:
  - FIXED (older than this change): Wipe Disk on a disk with no partition table failed at once with "Clear-Disk : The
    disk has not been initialized." The wipe reads the disk first, clears only one with a table, and starts a new one
    from Initialize-Disk; its SSD ReTrim does not ask a new disk for partitions. Wipe Disk was the only operation that
    clears first: Convert Partition Style already skipped Clear-Disk on a RAW disk, Initialize Disk never clears, and
    diskpart's `clean` runs only in Primary/Logical, on a disk that holds the partition being converted.
  - FIXED: the markers reached the Log window -- the phase markers through the report's step output, the cleanup's
    result lines as they streamed. The executor reads them and then drops them (`withoutScriptMarkers`,
    `isScriptMarkerLine`): from the streamed log, from each step's output, and so from the result, the report text,
    HTML and JSON and the assistant's result. A dry run still shows its script as it would run, the statements that
    write the markers included.
  - FIXED: the batch's "complete" result opened over a close prompt still saying a full format was running.
    `RunningOperations::notifyChanged` tells an open prompt when a phase begins or ends (it rewrites its question, note
    and button) and when a run is over, before that run's result opens (it closes; nothing is cancelled, and a second
    close exits). The panel's probe still says running while its result is read, by design (the controller blocks
    interaction until then), so the notice names the finished owner and the prompt leaves it out.
  - FIXED (older wording): "Partition changes is running. Exit anyway?" The prompt reads "Still running: <names>."
    and then a question with no pronoun, for every name registered with `RunningOperations::add` (twelve today) and any
    number of them.
  - NOT CHANGED, by design: a cancelled step stays queued ("1 Operation Pending") so it can be applied again or
    removed. Its queue line is the operation's summary alone, with nothing that reads as done.
- The live re-check passed F1-F4 (a RAW disk wiped twice, no marker in the Log window, the prompt rewritten at the
  phase's end, the new wording) and found two more, fixed:
  - FIXED: a cancelled step read "Failed: Wipe Free Space - Disk 1 Partition 2" over "Command cancelled. ...". A step
    now carries `cancelled`, set wherever a cancel stops it (the local script, the helper's task cancelled by the
    helper or by the executor, a cancel before anything was sent), and reads "Cancelled:" in the report text, HTML
    and JSON and in the assistant's step. A timeout stays "Failed:", and a stop during a phase Windows carries on
    stays "May still be running in Windows:". The assistant's apply result for a cancelled batch is its cancel result,
    not "FAILED".
  - FIXED: stripping the markers left the blank lines PowerShell's formatter had put around them (three empty lines
    above a table). A run of blank lines that held a marker collapses to the longest stretch the script wrote between
    markers; a run with no marker in it is the script's own and is kept.
- DESIGN DECISION: no time estimate; the panel says so. Get-StorageJob's PercentComplete for "Format Volume" climbs
  steadily, but reading it while the format runs needs `Format-Volume -AsJob` (its errors then arrive through
  Receive-Job on a destructive path) or a second runspace polling beside it, and neither can be proved without a rig.
  A defrag's percentage resets each pass, a shrink has no storage job, and a scan ends in seconds. The marker carries
  the size Windows works on for a later estimate.
- INCOMPLETE: a live run through the real helper on the VM -- a full format with Cancel going off at its marker and
  back on at the End marker, and a close during it -- was not done in this round (no VM in this lane). Tests drive the
  marker through the executor's real relay and the panel through the controller; the stdout behaviour of
  powershell.exe was checked locally with a script that touches no disk.

### Fix round S: what the VM smoke found (2026-11-09)

From the VM smoke at f7619773 (`E:\SAK-Utility-Test-Scratch\vm-smoke\results.md`). Each fix has a test that went red
with its guard broken, each guard drilled on its own and restored byte for byte (26 drills on testpc2 in `W:\sak`, and
the rest in lane2; logs in `E:\SAK-Utility-Test-Scratch\fixround-s\drills\`).

- FIXED, data-loss class (S1): Reset Network left a static adapter offline. `netsh int ip reset` clears an
  adapter's static IPv4 setup; DHCP stays off, so it came back with only 169.254.x.x, no gateway and no DNS, before
  and after the restart, and nothing warned. Reset Network now reads every adapter first
  (`src/core/network_reset_safeguard.cpp`, read-only cmdlets, the persistent store and the registry: language-neutral)
  and its question names each adapter with settings typed in by hand, IPv4 and IPv6, and any turned-off adapter
  Windows does not report. Before any change it saves them to `data\network-backups` and refuses to run if it cannot.
  After the reset it puts them back, each gateway with the metric it had (automatic stays automatic, below), turns
  DHCP back on where it was on, and checks that every adapter that was up has DHCP or an address that is not
  self-assigned, with every address typed in by hand back. An adapter that fails the check is a failure that names
  the saved file. Tests: `test_network_reset_safeguard` (fixtures captured on the VM), `test_reset_network_action`
  (the whole reset against faked processes answering with the VM's output), `test_network_diagnostic_panel`.
- FIXED (S2): a reset that worked reported "failed". `netsh int ip reset` and `int ipv6 reset` exit 1 on a stock
  Windows 11 26200: 33 items OK, one protected item "Access is denied.", and "Restart the computer to complete this
  action". That reads as done with a restart; any other failed item, a timeout, or a non-zero exit with output not
  recognised (another language) is still a failure. The check waits up to 90 s for the adapters instead of failing at
  5 s, and an adapter still restarting at the limit is a restart pending with a warning, not a failure. What the check
  prints and the verdict come from one reading. Fixtures: netsh's stdout byte for byte from the VM.
- FIXED (S3): an adapter with only a 169.254.x.x address read "Connected". It reads "No valid address", with a
  tooltip that says why.
- FIXED (S4): quick actions run through the elevated helper logged "(0s)". The controller times the request to the
  helper's answer.
- FIXED (N1-N4): the Windows ISO build list is in release order, newest first; the line under it reads "No build
  selected." instead of a blank band; Refresh Disks is drawn white on its blue button (1.04:1 before in dark, 5.21:1
  or more after, both themes over 3:1); Restore Settings from the toolbar starts on the backed-up adapter's name, then
  its type, then the first, and backups record the type.
- FIXED (H1, H2, scripts): each certification group has its own job limit, ssd-device sized from its pinned drive
  (600 minutes for the 256 GB drive), hdd-device and data-device 60, and a whole-disk wipe step is sized from its
  drive; the final run runs the VM rig's groups and the physical PC's as two chains at the same time
  (`docs/PARTITION_MANAGER_CERTIFICATION.md`). Tests: `test_partition_manager_row_evidence`,
  `test_partition_manager_rig_pc_target`, `test_partition_manager_certification_chains`.
- PROVEN on the VM (`E:\SAK-Utility-Test-Scratch\fixround-s\vm\`, pictures in
  `E:\SAK-Utility-Test-Scratch\capture\fixround-s\`), each pass from `pre-round8` with the guest hygiene on: static
  10.0.2.15/24, gateway 10.0.2.2, DNS 10.0.2.3: the question named them; the result "Network settings reset
  successfully; settings typed in by hand were put back - REBOOT REQUIRED"; after the reset and after a restart the
  same address, gateway (effective metric 281 as before) and DNS, DNS resolving, HTTPS 200, Winsock 28 entries,
  firewall 494 to 394 rules (`proof-static\`, which pinned the captured metric, 256, before the automatic-metric fix;
  `proof-gateway-reset\` is the static pass on the final code). DHCP: the same result without the put-back, DHCP on and working after
  the reset and the restart (`proof-dhcp\`). The adapter list after `netsh int ip reset` by hand read "No valid
  address" at 169.254.193.132. The VM was left at `pre-round8`, powered off.
- FIXED, found on the way: a static gateway's metric. Measured on the VM (`fixround-s\vm\gwmetric\`): Windows' own
  setting reads route print "Default", effective metric 281, Get-NetRoute 256 and the interface's DefaultGatewayMetric
  0; `netsh ... set address ... gateway=` with no `gwmetric`, which Set Static IP sent, pins 1 (effective 26), and
  `gwmetric=0`, which Restore Settings sent, pins 0 (effective 25), so on a PC with more than one adapter either took
  the default route. Only the address set with `gateway=none` and the gateway added as a route with no metric is
  automatic, so Set Static IP, Restore Settings and the assistant's static-IP action all do that now, and Reset Network
  records whether each gateway's metric was automatic (DefaultGatewayMetric 0 beside a route metric that is not) and
  puts it back that way. Tests: `test_network_adapter_admin` (the commands sent, recorded),
  `test_network_reset_safeguard`; four drills in lane2. On the VM from `pre-round8`, each from a fresh restore: the
  menu's Set Static IP ("Static IP set on Ethernet" in the app log) left route print "Default", Get-NetRoute 256 and
  registry metric 0 (`fixround-s\vm\proof-gateway\`), and Reset Network put back the address and then the gateway
  with the same: "Default", effective 281, after the reset and after a restart, DNS and HTTPS working
  (`fixround-s\vm\proof-gateway-reset\`).
- DESIGN DECISION: the disabled-adapter case. Windows reports no settings for a turned-off adapter, so Reset Network
  names it in its question and asks the technician to note any settings by hand; it does not read them from the
  registry and cannot put them back.

### Partition Manager: the final run's launch, a verify scan that waited 36 s, and steps Windows finishes (2026-11-09)

**The launch at 74220bf9.** The final run stopped at its first real step, before any group ran: it kept the chains
script's path in `$Chains`, then wrote its plan to `$chains`, one variable in PowerShell, and pwsh was handed a
dictionary as its script. 767db1c9 fixed it, made `scripts/check_powershell_syntax.ps1` fail on any variable written
under two casings in one scope, and runs the real launch against stand-ins (AGENTS.md, "A path only `-PlanOnly` ever
ran").

**The run at 767db1c9: vhd.partition-clone-region.** Ten vhd rows passed. The eleventh's clone succeeded ("Clone
Partition from \\.\T: to \\.\PhysicalDrive2 / Running full clone verification"), and the app then said "Post-apply
verification failed: The disk scan did not finish: no progress for 30 s (last step: physical disks)". The guest's
logs (`E:\SAK-Utility-Test-Scratch\certification-final\run-767db1c9\guest_clone_evidence.log`), guest times:
- 15:24:51.6 and 15:24:57.6: SetDisk took the target disk offline and online around the raw write; U: and V:
  dismounted and mounted again.
- From 15:24:57.6 the Storage Management log shows no storage query at all until 15:25:34.0, "StorageWMI provider
  started" (WMI-Activity 5857, wmiprvse pid 4680): 36 s after the verify scan began at about 15:24:58. The step
  client's own log: its last task started at 23:25:01 UTC, and the cancel came at 23:25:29.
- So Get-PhysicalDisk, unbounded and silent, waited on the Storage WMI provider loading again after the device
  change; the same call took 31 ms twice earlier in the row, and 41-198 ms on the idle VM afterwards. TrustedInstaller
  servicing started in the same window (its start type went to auto at 15:24:56), loading the VM.

**The fix: no call in the scan waits silently or without limit.** Each slow call in the inventory and verify scan
runs bounded, says every 5 s that it is still waiting (`SAK-SCAN-PROGRESS waiting: <step>, <n> s`), and stops at
90 s (`kInventoryQueryCapSeconds`, about 2.5 times the 36 s seen), reporting "did not finish (<step>)". The 30 s idle
limit stays for a scan that truly goes silent, and the 300 s ceiling is unchanged.
- Get-Disk, Get-Partition and Get-Volume run as CIM jobs. Get-PhysicalDisk has no -AsJob (found on the VM), so it,
  the reliability counters, Get-BitLockerVolume and its module load, and the dynamic disk probe run in a side
  runspace in the same process. smartctl and fsutil say they are waiting through `-OnWait`.
- Without the disk list or the dynamic disk probe there is no scan: at their limit it ends "The disk scan did not
  finish (<step>): ...", marked did-not-finish, never "no disks". The other reads become that disk's or volume's
  error, as before.
- A call left waiting holds its runspace, and an ordinary exit then waited on it (7 s for a stand-in sleep; for a
  call that never answers, never). A scan that left one waiting ends its own powershell.exe with TerminateProcess;
  the app and the helper each start the scan as a child powershell.exe, so nothing else is touched.
- On the VM, read-only, the bounded scan and the 767db1c9 scan gave the same inventory twice each (one disk, four
  partitions, three volumes, media type, reliability, BitLocker and dirty bit all known), in 5 s against 4 s.
- Tests: `inventoryScan_aSlowCallThatSaysItIsWaitingFinishes` (a job, a runspace call and a program, each slower
  than the idle limit), `inventoryScan_aCallPastItsOwnLimitSaysWhichStep` (a stuck runspace call in a .NET wait no
  pipeline stop can break, and a stuck job: did-not-finish by step, ended in under 9 s),
  `inventoryScan_aWaitingLineKeepsItsStep`, `inventoryScan_everySlowCallIsBoundedAndNamed`. Ten drills, each red:
  the three heartbeats, the two limits, the hard stop, the did-not-finish exit code, the waiting line's step, and the
  physical-disk and BitLocker bounds.

**testpc1: the SSD wipe outlived its app.** The run's physical-pc chain was stopped at 15:35 on the coordinator's
word, 29 minutes into `external.ssd-secure-erase`. Its full format kept writing at about 19 MB/s as a Windows
"Format Volume" storage job inside smphost after the step client, the helper and the scheduled task were stopped;
Stop-Service sat in Stop Pending, and ending smphost's own host process (pid 15448, `svchost.exe -k smphost`, hosting
smphost alone) stopped it at 14%. The NVMe was left GPT with its MSR and a 256,043,384,832-byte basic partition with
no file system; the next run's first device row clears the disk.

**Steps Windows finishes after a kill.** Measured on the VM, each step kind in its own powershell.exe killed
mid-way: Format-Volume -Full, Optimize-Volume -Defrag (and -ReTrim, the same job kind), a Resize-Partition shrink
(no storage job at all) and Repair-Volume -Scan all ran on to completion; cipher.exe /w and convert.exe stopped at
once. The app's Cancel had stayed enabled through all of them and reported "cancelled".

**Owner ruling, tonight only (2026-11-09).** Two build lanes: lane2 and lane3 each at `/m:4` and `ctest -j 3` while
both are active; the final gate at `/m:8` and `-j 6` with lane3 idle; lane3's worktree and build directory removed
after the fold. (Recorded here: `AGENTS.local.md` lives in the main worktree, which this run does not write to.)

**Live checks on the VM, through the app and its elevated helper**
(`E:\SAK-Utility-Test-Scratch\certification-final\live-check\`). On a 48 GiB throwaway disk, during Wipe Disk's 79 s full format the ribbon Cancel was disabled with the
notice "Wipe Disk - Disk 1: Windows is carrying out a full format (47.98 GB). This step cannot be stopped once it has
started, and Windows continues it even if S.A.K. Utility is closed. Started at 8:59 PM. No time estimate is
available."; the close prompt said closing would not stop it; the wipe completed. A cancelled Wipe Free Space reported
"Removed after the stop: cipher's temporary folder W:\EFSTMPWP." and the folder was gone. That pass found four faults,
fixed and checked again on the VM (`recheck\`): Wipe Disk failed on a RAW disk ("Clear-Disk : The disk has not been
initialized"), and now starts from Initialize-Disk; the Log window showed the internal markers, and now shows none; a
"complete" result could open over a close prompt still saying "running", and the prompt now rewrites itself at the
phase's end and closes with the run; and the prompt read "Partition changes is running", now "Still running: Partition
changes." for every caller. A cancelled step now reads "Cancelled:", not "Failed:". By design, unchanged: a cancelled
operation stays in the queue as pending, to be applied again or removed, and does not read as done.

**For after 0.9.3.**
- Show the full format's percent and an estimate by polling Get-StorageJob for its job from a side runspace. Tonight
  the panel says "No time estimate is available": the honest alternative, Format-Volume -AsJob, would change how a
  destructive step reports its errors.
- The assistant's apply-result path (`cancelledApplyResult` in `app_mutating_actions.cpp`) has no unit test.
- The marker strip on the elevated path has no direct test; the VM re-check's Log window is its only proof.
- A shadow copy that is created but cannot be read back is left behind by a step that succeeds (logged as INCOMPLETE in this file).
- The step client writes the storage objects it reads into its reports as Windows gives them, and each carries the
  local computer name: `"ServerName":"<name>"` and the host part of its ObjectId (`{1}\\<name>\root/...`). The
  certified evidence at ab9cc504 holds the lab VM's random name (DESKTOP-EB5HH3F, 50 times in 6 files) and the label
  TESTPC2 (4 times, `external.usb-removable`), accepted for 0.9.3 (no domain, user or address). The step client should
  drop ServerName and the ObjectId's host from what it serialises; and every future run's PcFile should list the PC's
  own computer name in `deny_names`, so selection refuses evidence that carries it.
- Decide whether release signing should sign the third-party GPL filesystem tools at all. `release.yml` signs every
  unsigned .exe and .dll, which changes the bytes of the e2fsprogs and hfsprogs binaries and hfsprogs' msys-2.0.dll
  that `tools/filesystem/manifest.json` pins and the application checks before it runs one ("Filesystem tool hash
  mismatch"). For 0.9.3 the release workflow re-pins the PACKAGE's manifest to the signed bytes, publishes the
  upstream-to-signed mapping (`filesystem-tools-signed-sha256.txt`), and asks the application's own manifest
  validation about the package before and after signing (`.github/release-tools/`). The alternative: the signing catalog
  skips manifest-pinned files and `verify_authenticode_signatures.ps1` accepts an unsigned file whose hash matches
  its pin, so the shipped manifest stays the repository's. That is a `scripts/` change, which the certification
  digest covers.

### Fix round N: the first nightly and the first release dry run (2026-11-10)

The release workflow and the nightly had never run (they can be dispatched only from `main`). Their first runs on
`main` 4f7daa47 found what follows; the owner ruled to fix all of it before release and certify the result again.
Each fix that changes behaviour has a test that went red with the fix taken out, each drilled on its own and restored
byte for byte; a deletion is proved by the build and both clang-tidy passes.

**Release dry run 42913905285.** The readiness gate refused the certification evidence ("the evidence is for other
code"): on the runner, `bundle_smartmontools.ps1` judged the tracked, correctly pinned smartctl.exe untrusted,
downloaded smartmontools again and rewrote the tracked `tools/smartmontools/README.txt` without its byte-order mark,
which moved the certification digest. The cause: it read `$LASTEXITCODE` after `& smartctl --version | ... |
Select-Object -First 1`, and PowerShell 7 does not record the exit code of a native command whose pipeline
Select-Object -First stops, so in a new session it is `$null` and `$null -ne 0` is true (measured: 40 of 40 fresh
pwsh 7.6.9 sessions; Windows PowerShell 5.1 sets 0). The application runs smartctl through QProcess and its own
scripts read `Process.ExitCode` under Windows PowerShell 5.1, so no customer path has it.
- `bundle_smartmontools.ps1` captures the output first and then the exit code, says which check failed, and leaves a
  file alone when its bytes or its text are already right (README in the tracked encoding). Test
  `test_bundle_smartmontools` (T2, offline: a pinned bundle in a new pwsh 7 session is accepted, nothing downloaded,
  no file rewritten) and `test_bundle_smartmontools_rebundle` (T4, downloads: `-Force` rewrites no file). Three
  drills red: the old check, the old README write, a plain copy over an identical smartctl.exe.
- `check_powershell_syntax.ps1` (T1 on changed scripts, T2 on the whole tree) now refuses `$LASTEXITCODE` read after
  a native command's pipeline is cut short by Select-Object -First or -Index, with no other native command between.
  Its only hits in the tree were the two in `bundle_smartmontools.ps1`. `test_powershell_syntax_gate` (pwsh and
  Windows PowerShell) covers five refused shapes, five passed ones and the two-casings rule, which had no test; five
  drills red.
- `release.yml` bundles smartmontools and iPerf3 into the runner's temp folder and compares them with the tracked
  binaries, and checks after bundling and before readiness that no step changed a tracked file (#3).

**Nightly 42913851120.**
- clang-tidy naming gate: clang's own diagnostics stopped it, and a local run of both passes the way the nightly runs
  them found more than CI had reached (the gate stops at its first failing pass). Missing designated fields
  (verify_system_files_action.cpp, process_runner.cpp, diagnostic_benchmark_panel.cpp, network_diagnostic_panel.cpp,
  user_migration_panel.cpp) are named; unused constants (organizer_panel.cpp, windows11_theme.cpp,
  network_reset_safeguard.cpp, pst_named_properties.cpp, uup_dump_api.cpp, uup_iso_builder.cpp,
  windows_iso_downloader.cpp) are deleted; an unneeded lambda capture (partition_operation_requests.cpp) is gone;
  `clonePreviewScaledBytes` and the one-floor `segmentSpans`, called only by the panel's test hooks, are deleted and
  the hooks call what production calls; three names follow the naming rules (`kDefenderTasks`, `theme_options`,
  `kInstance`; `theme_options` now takes its length from its entries, as the magic-number gate wants of a constant
  without the k prefix), and so do two static regexes in `thermal_monitor.cpp` (`kSafeIdentity`, `kDiskStatus`), a file on
  the core pass's must-stay-clean list that CI had never reached.
- Mutation catalogs: five mutants whose text had moved are retargeted (restore-image payload target, the APFS resize
  wording, SMART's warning boundary and NVMe media errors) or removed (`critical-threshold-boundary-ge-to-gt`: SMART no
  longer has a critical raw threshold), and `clone-preview-scale-wraps-product` moved into `saturatingMultiplyDivide`
  with the wrapper it named.
- `test_false_green_command_propagation`: `(Get-Command git.exe).Source` is an array where PATH holds two git.exe, as
  on the runner; reproduced locally with two on PATH and fixed with `-TotalCount 1`. The same lookup is hardened in
  `generate_compile_commands.ps1`, `test_startup_budget.ps1` and the toolchain action.
- `test_source_fingerprint`: the runner's TEMP is under an 8.3 short name (RUNNER~1), so the root arrived short while
  CMake named each input long, and every input read as outside its root. `verify_source_fingerprint.py` expands short
  names with GetLongPathNameW (names only; reparse points are still refused) before comparing. A new case checks both
  spellings each way; drill red.
- Debug + AddressSanitizer: no AddressSanitizer report. `test_network_reset_safeguard` called `error()` on a
  `std::expected` holding a value, because Qt 6.12's QVERIFY2 evaluates its message even when the check passes; it now
  uses the guard the other nine such calls use. The two MCP session suites each failed their built-in case with
  "Built-in MCP app is missing": it starts sak_utility.exe from the test's own folder, and in Debug the tests and the
  application build to different folders; `sak_stage_tools_for_debug_tests` now stages it (in Release they share
  one, and on a workstation the hardware guard skips the case, which is why only CI saw it). Three suites crossed
  limits set against Release: `SAK_TEST_TIMEOUT_SCALE` multiplies every TIMEOUT by 5 in the ASan job only (refused
  at configure without ENABLE_ASAN), measured in `tests/CMakeLists.txt`. The job now keeps a crash dump of any test
  that ends abnormally, prints a debugger stack for it, and uploads the QTest result files, none of which it kept
  before; the first run's three failures carried no detail.
- The explorer suite's Debug assert (in `openFolderInSecondPaneListsThatFolderInPaneB`, CI only, three runs of three)
  was `QList::takeFirst` on an empty list in Qt's `QHeaderViewPrivate::resizeSections`. The header's layout pass
  queues one width per column shown when it starts, then emits `sectionResized` as it goes, also for a column hidden
  since the last pass, which still holds its width. `FileExplorerDetailsView` refitted from that signal and showed
  columns it had dropped for room, so the pass met a shown column it had queued no width for: an assert in Debug,
  undefined behaviour in Release. The refit now runs once, queued, after the pass has returned. Two Release tests
  force the pass with the view's own calls (the splitter's narrow-then-wide resizes, and the header menu hiding a
  column in a narrow pane) and check that no emission changes which columns show: both red on the old code, green
  three runs of three on the fix. On CI, the nightly's ASan build of the explorer suite with the fix (temporary branch
  probe-asan-explorer, run 42948322870) passed fifteen runs of fifteen, 124 cases each with no crash dump, where it
  had asserted on every run before; the branch and its runs' artifacts are deleted. A sweep of the GUI found no
  other slot on a header signal or on a view's resize that shows or hides a section or changes a resize mode.
- `test_dedicated_threads` failed once on unchanged code under a -j 4 T2 shard: it times the shared thread pool while
  its own spinners hold two cores. It now runs alone (RUN_SERIAL) and prints the latency it measured. With the jobs
  put back on the shared pool the probe never started within its 3000 ms (three of three); on threads of their own
  it started in 0-100 ms, so its bound is 2000 ms, not 1000: a busy machine gets twenty times that, still short of
  "never". Thirty runs beside the full T2 label set at -j 6: 30 passed, 0-237 ms; again on the round's final tree,
  30 passed, 0-989 ms.
- Added by the owner: the selected main tab drew its icon as a flat white silhouette (`tabIcon`'s QIcon::On
  pixmap, UI review S25), which lost every line inside the drawing. It now shows the icon's own drawing. Those colours
  fail on the old blue fill (in the light theme 0-15% of an icon's pixels at 3:1), so the selected tab is filled like
  the page under it (light #ffffff, dark #172033) with a 2 px accent outline; every tab has the 2 px border,
  transparent until selected, so no tab moves. `selectedTabIconsKeepTheirDrawing` selects each tab in both themes and
  fails on an icon reshaped or in fewer colours than its own drawing, and on the 3:1 rule read on the real fill: red on
  all 22 before, green after (weakest: light Application Management 0.59 of its pixels, light Partition Manager's
  weakest quarter 0.46).

### The About tab's testing line (2026-11-11)

The screenshot recapture after 18614fca found the About tab still saying "Partition Manager has not yet been tested
through the app on real hardware. Back up first." (`src/gui/main_window.cpp`), false since the certification tested
it on two real disks. On the owner's ruling its Testing line now quotes the generated "What the site may say" block of
`docs/PARTITION_MANAGER_CERTIFICATION.md`: all six sentences, so the limits (internal SATA drives were not tested;
SSD erase is TRIM plus overwrite, not an ATA or NVMe sanitize) and "Back up before changing a disk." are in it.
`aboutTestingTextQuotesTheCertification` (test_main_window_help) reads that block from the document at test time
(`SAK_CERTIFICATION_DOC`) and fails when an About sentence is not one of the block's in its order, when a limit (a
sentence with "not") or the "Back up" sentence is left out, or when "Apple-certified" appears. Red on the old line,
red with the sanitize limit dropped and with "Back up" reworded, green on the new line. When new evidence changes
the block, the test fails until the About line follows it.

A sweep of every user-visible string in `src`, `include` and `resources` (the About, Help, licence and credits
HTML, tooltips and status text, the wiki link, the AI assistant's instructions, skills, workflows and tool
descriptions) for "not yet tested", "real hardware", "certif", "uncertified", "HardwareCertified", "VM-only",
"tested", "experimental" and the like found no other stale certification claim. "certification" is left only as an
internal sidebar key (shown as "Writable Mac Disks") and in code and comments, and the APFS safety note's "validated
with Apple's own tools" says what the block says.

Partition Manager's file-system registry (`src/core/partition_file_system_registry.cpp`), shown in Properties and
Inspect as "Blocked filesystem actions" and "Required bundled tools", was checked entry by entry against what ships
(`tools/filesystem/manifest.json`: e2fsck, mke2fs and resize2fs for ext2/3/4, newfs_hfs and fsck_hfs for HFS+/HFSX;
`scripts/stage_portable_release.ps1`: sak_apfs_writer_cli and sak_hfs_writer_cli). On the owner's ruling:
- XFS read "Format and repair remain blocked until the bundled tools have been tested" and listed xfs_repair as a
  required bundled tool; Btrfs read "Deep btrfs check requires manifest-approved btrfs" and "Repair remains disabled
  until destructive VM and lab testing proves safe scenarios" and listed btrfs. Neither tool ships. Each now reads
  "<XFS|Btrfs> format, repair and the deep check (<tool>) are not available because S.A.K. Utility includes no
  <XFS|Btrfs> tools", with no required tool.
- HFS+/HFSX: "... remain blocked pending testing of each operation" and "... remain blocked in this milestone" now
  say the same operations "are not available".
- Linux swap: "resize remains partition-only until operation-specific proof exists" now reads "resize changes only
  the partition, not the swap area inside it".
- ext2/3/4 named other file systems' writes ("XFS/Btrfs/APFS write workflows and HFS+ file writes are not enabled by
  ext tool approval", two of which exist now); it now says what is blocked for ext: "Writing files inside an ext
  volume is not available: S.A.K. Utility reads and copies out ext files only".
- Unchanged, as true and promising nothing: NTFS, FAT12/16/32, exFAT (none blocked, no tools), ReFS (no entry: the
  generic "no registered filesystem workflow"), APFS (its size, Fusion, sealed, case-sensitive and locked-volume
  limits; sak_apfs_writer_cli ships) and the unidentified entry.
`fileSystemRegistry_requiresOnlyToolsThatShip` (test_partition_manager_core) reads the manifest and the staging
script at test time and fails when an entry names a tool that does not ship for it, when a manifest tool is missing
from an entry it serves, or when a blocked action promises a future ("until ... tested", "pending testing",
"milestone", "yet") or an approval. The registry pins and the XFS Properties/Inspect rows in test_partition_manager_panel
are updated. Drills: the whole old registry, xfs_repair alone put back, and the swap promise alone put back each
turned the tests red.

The 317211fc dev nightly (43047447744) failed its T4 CTest labels job on two tests:
- `test_linux_iso_catalog_live`: "HTTP 0" from releases.ubuntu.com for the Ubuntu 26.04 desktop and server ISOs.
  That was Canonical's outage, not ours: from the workstation the same hour, two of the host's three addresses
  (185.125.190.37 and .40) did not answer on 443, while 91.189.91.108 answered 200 for both ISOs. Left as it is.
- `test_process_capture_output_windows_powershell`, case stdout-exact: "Exact-boundary output child failed (expected
  '0', got '1')". The Python fixture (`tests/support/process_capture_deadline_fixture.py`) waited 2 s for the outer
  test's acknowledgement, while the outer side (`scripts/test_process_capture.ps1`) gives itself 10 s to produce it,
  so a slow Windows PowerShell 5.1 outer side under T4's load lost the race and the fixture exited 1. Each fixture
  wait now outlasts its outer window by 5 s: 15 s for the output acknowledgements (outer 10 s), 35 s for the
  deadline cases' bound.ack (outer 30 s watchdog), and the self-expiry watchdog 45 s (the largest receipt delay, two
  output acknowledgements and a margin), reasoned at the constants. Drill: with the old 2 s wait and the outer side
  held 3 s before output-ready.ack, stdout-exact failed with the nightly's exact message (and minimum-exact on the
  fixture's traceback); with the fix, both passed, as they do without the delay. All twelve process-capture tests
  pass in both shells, and the Windows PowerShell output test passed 20 runs of 20 (17-27 s each) beside two
  back-to-back runs of the full T2 label set at -j 6 (322 of 322 both times). The 317211fc nightly's ASan job
  passed, 297 of 297 with no crash dump.

The 77a92478 dev nightly (43065407990) failed its T4 CTest labels job on
`test_source_fingerprint::test_header_change_reconfigures_on_build` (the stamp did not change after a header edit and
`cmake --build`), passed by the two nightlies before it. Measured with the same fixture: MSBuild's ZERO_CHECK runs
CMake again only when an input is at least a millisecond newer than `CMakeFiles/generate.stamp`; an input dated 1 ms
before it, equal to it or 100 ns after it went unnoticed (3 of 3 each), 1 ms to 2 s after it was noticed (3 of 3
each). Windows dates a write by its clock tick, so the test's edit, written the instant configure returned, could
tie the stamp. The test now dates the edit one second past the newest configure output (no sleep); drilled red 3 of
3 with the edit dated to tie the stamp, green 3 of 3 with the fix.

To stop finding one intermittent failure per nightly, a flush on a temporary branch (probe-flush, run 43072540193,
77a92478 plus one workflow file, since deleted) ran the nightly's T4 CTest labels job as six parallel copies with
each test repeated up to three times until it failed, the T4 static job once, and the eight T2 build + test shards
with each test repeated up to twice. T4 static and all eight T2 shards passed. Two tests failed, nothing else:
- the fingerprint case above, in four of the six copies (fixed above);
- `test_linux_iso_catalog_live`, once in copy 6: Fedora's redirector gave no answer in 30 s; it passed in every
  other copy. The second upstream outage in a day after Canonical's, so on the coordinator's ruling the live check
  now asks a URL a second time, after 5 s, only when the first try got no HTTP answer at all (a timeout or status
  0), and logs each retry in the test output ("upstream retry: ...") so a flaky upstream stays visible. Any HTTP
  status is final on the first answer, so a dead address (404) or a refusal (403) still fails at once.
  `catalogDownloadCheckRetriesOnlyTransportFailures` (T2, offline) scripts the answers: no answer then 200, and
  HTTP 0 then 206, pass with one logged retry; 200 passes at once; 404 and 403 fail on the first answer; no answer
  twice, HTTP 0 twice, and no answer then 404 fail. Drills: one try only, retrying every status, and a third try
  each turned it red.

### Security round: an administrator's S.A.K. on a drive other accounts can write to (2026-11-11)

Owner rulings this round answers (2026-11-11): fix every app-side item of the security brief before 0.9.3; S.A.K.
runs as administrator straight from its folder, often a flash drive ("it needs to run securely from the flashdrive
with nothing copied to the user's machine"), and "the temp files cannot live on a user's pc not even temporarily
unless it's in the app directory". Items 5 (iPerf3, LAN Transfer, the browser bridge's hello frame) and 6 (treating
the remote side as hostile), `scripts/sign-exe.ps1` and `requirements-gates.txt` were done in a parallel round; their
entries are theirs. The one item of 5 done here is the elevated pipe's per-frame deadline.

One shared primitive carries the C++ half: `sak::no_follow` (`include/sak/no_follow_fs.h`). A `HeldDirectory` is
opened without following a link, checked to be exactly the folder named (no link anywhere from the drive or share
root down), and held without FILE_SHARE_DELETE, which pins it and every folder above it (measured: renaming an
ancestor of a held folder is refused). A `StagedFile` is created CREATE_NEW under a random name in a held folder and
published by a rename relative to the held folder's handle (NtSetInformationFile; kernel32 refuses a FILE_RENAME_INFO
with a RootDirectory, error 87, measured). `removeTree` removes a link as itself and never descends into it.
`writeHeldReadOnlyFile` writes a new file, then holds it open for reading, sharing reading only, and reads it back.
The PowerShell half is `sak_script_types.dll` (`Sak.SafeFiles`, `Sak.ShadowMapping` and the types the scripts used
to compile with Add-Type), built from `src/core/partition_scripts/sak_script_types.cs` and loaded from its bytes. The
durable rule is in AGENTS.md ("Elevated code never follows a link, and nothing of S.A.K.'s lives outside its
folder").

| Item | What was wrong | Fix | Test | Drill (red, restored byte for byte, green) |
|---|---|---|---|---|
| 4a.1 | The run-temp cleanup (at exit and of earlier runs' folders) used `QDir::removeRecursively`, which in Qt 6 follows a junction: a junction left in `data\temp` turned an elevated cleanup into a recursive delete of whatever it named (drilled: the canary was deleted). | `no_follow::removeTree` removes a link as itself and never descends into it; earlier runs' folders are removed through the held `data\temp`. | `test_no_follow_fs` removeTree cases; `test_config_manager::staleRunFoldersNeverFollowAJunction`; VM `ntfs-stale-junction` | primitive drills; `4a-run-dacl`, `4a-temp-processwide` |
| 4a.2 | The elevated helper and its scripts worked in `<program>\data\temp` with fixed or guessable names any account that can write the drive could pre-empt. | Every run (the app, unelevated too, and the helper) makes its own `data\temp\run-<pid>-<128-bit random>`: CREATE_NEW, held, never a link, protected DACL on NTFS (SYSTEM and Administrators, plus the person when not elevated); TEMP and TMP point there for the whole process and what it starts; removed at exit and at the next start if a run was killed. Nothing goes to %TEMP% or C:\Windows\Temp (owner ruling). | `test_config_manager::runTempIsProcessWideAndProtected`; VM: owner Administrators, protected, SYSTEM and Administrators only; a limited token's junction, file and rename in it refused | `4a-run-dacl`, `4a-temp-processwide` |
| 4a scripts | diskpart scripts, APFS/HFS+ payloads, the FileVault password, Wi-Fi profiles: files another program reads by name, written in place where they could be swapped before the reader opened them; Add-Type compiled C# into the temp folder and loaded it; the shadow-copy link was an `mklink /D` in the temp folder. | Each such file is written CREATE_NEW and held read-only (no writer, no delete) until its reader is done (`writeHeldReadOnlyFile`, `writeHeldSessionTempFile`, `[Sak.SafeFiles]::WriteHeldReadOnly`); measured that diskpart (`_wfopen`) and netsh read through the hold. The scripts' C# (including the storage scan's dynamic-disk probe, which the scan compiled even unelevated) ships as `sak_script_types.dll`, pinned by hash, loaded from its bytes. The shadow copy is reached through a drive letter `DefineDosDevice` maps in the helper's logon session, removed in the same `finally` and at the helper's next start if a run was killed. | `test_no_follow_fs::heldReadOnlyFileOpensForReadersAndRefusesWriters`, `test_script_types` (6), `test_partition_manager_core` (diskpart, payload, credential, shadow, `stopCleanup_onlyShadowCopyDevicesAreStaleMappings`), testpc1 netsh measurement | `4a-diskpart-hold`, `4a-held-reopen-share`, `cs-holdreadonly-share`, `cred-hold`, `cred-removed`, `4a-shadow-device` |
| 4a UUP | The Windows-via-UUP workspace had a deterministic name in `data\temp` and was reused as found. | Reused (so a download resumes) only when it is one S.A.K. made: on NTFS owned by Administrators or SYSTEM with a protected DACL; on FAT, where nothing can be told apart, every file is hashed again before it counts. Otherwise removed (a link as itself) and made new. | `test_uup_iso_builder::workspaceThatIsAJunctionIsRemovedNotFollowed`, `foreignWorkspaceIsNotReused` | `4a-uup-foreign` |
| 4a.3 | The helper's logs in `data\logs` had predictable names opened for append, so a planted link redirected an elevated write. | The log folder is held without following a link; each log is created CREATE_NEW and held deny-write for the session (`FileLogSink`). | `test_logger::logFolderThatIsAJunctionIsRefused`, `openLogDeniesOtherWritersButNotReaders`; the TSan row uses an in-memory sink (`test_logger_concurrency`) | `4a3-logger-folder`, `4a3-logger-share` |
| 4b B1 | File Organizer created category folders and renamed files into them with no link check. | Category folders are opened strictly below the held target folder; each move is a rename relative to the held folder, replacing only on "overwrite". | `test_organizer_worker::junctionCategoryFolderIsRefusedAndItsTargetUntouched`, `junctionCategoryFolderReceivesNoNewFile` | `B1-organizer` |
| 4b B2/B3 | Backup files staged at the predictable `<dest>.sakpart` opened with Truncate; the destination opened with Truncate; the profile backup's pass-through copy and the restore's copies and renames used `QFile::copy`/`rename`, which follow a link (even a dangling one). | `StagedFile` under a fresh random name in the held folder, published by rename; `copyFileTo`/`moveTo` everywhere in profile backup and restore. | `test_backup_file_codec` (3); `test_user_profile_backup_worker::backupNeverWritesThroughAJunction`; `test_user_profile_restore_worker::restoreNeverWritesThroughAJunction`. The drills found that both junction tests pass with `QFile::copy` put back: each worker refuses a link in the destination's folders before any copy, so what the no-follow copy closes is a link planted at the file's own name after that check, which no test can time. `backupCopiesWithNoLinkFollowingCall` and `restoreCopiesWithNoLinkFollowingCall` (`tests/support/link_following_calls.h`) now fail on any Qt copy or rename in either worker's source. | `B2B3-codec-revert`, `B3-backup-copy`, `B2-restore-copy` (red only after those two tests) |
| 4b B4 | Partition move/backup ran `New-Item -Force` then `robocopy /MIR` into the chosen root. | `New-SakBackupFolder` (no `-Force`, then held); robocopy `/E /XJ`, never `/MIR` into a chosen root. | `test_partition_manager_core` (backup script assertions); one copy of these functions now (the move/backup and the manifest scripts had two) | `B4-mir`, `B4-new-folder` |
| 4b B6 | Create Image opened the destination file with `FileMode::Create`. | The folder is held and the file made with `[Sak.SafeFiles]::CreateReplacing`: an ordinary file is replaced by name, a link refuses. | `test_partition_manager_core::scriptBuilder_buildsCloneVerificationScript`; `test_script_types::createReplacingRefusesALinkAndReplacesAFile` | `B6-createreplacing`, `cs-holddirectory` |
| 4b B7 | Email export wrote attachments with `QFile::open(WriteOnly)`. | The output folder is held; each file is a new file in it. | `test_email_export_worker::sidecarAttachmentsNeverFollowAJunction`, `junctionOutputFolderIsRefused` | `B7-email-revert` |
| 4c | An elevated S.A.K. ran whatever program files sat in its folder, often a flash drive other accounts can write to; elevated children searched the current folder and PATH. | Before anything runs as administrator (Run as Administrator, the helper, and an elevated start itself), every .exe and .dll in the folder (not `data\`) is opened, held deny-write/deny-delete for the elevated side's life, and accepted only by (i) its pinned path and SHA-256 (the build's manifest; a shipped file missing from it fails `everyShippedFileTheBuildCopiesIsPinned`), (ii) the running program's own signature, or (iii) on an unsigned build, the three first-party programs by name; anything else refuses, naming the file. Elevated processes: `SetDefaultDllDirectories`, `SetDllDirectory("")`, Qt plugins only from the program folder, a module audit after start, current directory System32, `NoDefaultCurrentDirectoryInExePath`, and `/DEPENDENTLOADFLAG:0x1000` on all four programs. | `test_program_integrity` (13), `test_elevation_hardening` (2), `test_process_runner::elevatedChildStartsInSystem32WithoutCurrentDirectorySearch`; VM: planted DLL refused on NTFS, FAT32 and exFAT | `4c-rule-iii`, `4c-pin-hash`, `4c-broken-signature`, `4c-tree-junction`, `4c-hold-share`, `4c-audit-program`, `4c-audit-roots`, `4c-broker-verify`, `4c-restart-verify`, `4c-child-env`, `4c-child-cwd`, `4c-dependentloadflag` |
| 4d | No check of who signed the helper before launching it. | Same signer as the running program: a trusted chain needs the same subject and EKUs; an untrusted one the identical leaf certificate. | `test_program_integrity::sameSignerNeedsTheSameIdentityOrTheSameCertificate`; VM on a test-signed package: clean elevates, an unsigned helper and one signed by another publisher refuse | `4d-ekus`, `4d-leaf` |
| 5 (pipe) | The elevated pipe read each chunk with its own timeout, so a sender trickling bytes held it indefinitely. | One absolute deadline per frame (`readPipeBytesBefore`). | `test_elevated_pipe_protocol::dribbledFrameStopsAtItsOneDeadline`, `wholeFrameInTimeIsRead` | `5-frame-deadline` |
| FAT | Found by the VM proof: FAT32 and exFAT refuse `FileAttributeTagInfo`, which every no-follow check read, so a clean package on such a drive would not run as administrator at all. | Refused tag info falls back to `FileBasicInfo` with tag 0 (C++ `attributesFromAnswers`, C# `RequireOrdinary`); a reparse attribute with no readable tag still refuses. | `test_no_follow_fs::attributesAreReadOnEveryFileSystem`; `test_fat_volumes` (CI elevated step: real FAT32 and exFAT VHDX; its set-up has not passed yet, see the VM table); VM | `fat-attributes` |
| HFS+ | Since 2026-08-31 every raw-device HFS+ staging script failed at `New-SakSparseImageFile` (`[ref]$Owned` no caller passed); and on a FAT program drive staging cannot work. | The unused `[ref]$Owned` removed (a first fix made it optional with a `$null` default, which does not bind either: the new caller test caught that, and the VM showed the original failure through the app, `shots\hfs-format-live-failure-before-fix.png`); `Assert-SakStagingVolume` refuses a non-NTFS/ReFS drive and a short one before the target is read. | `hfsStaging_everyCallerRunsTheStagingFunction`, `verifyHfsStagingVolumeCheck`, `generatedScripts_callTheirOwnFunctionsWithDeclaredParameters` (every generated script's own-function calls: declared parameters, every [ref] passed) | `hfs-staging-volume`, `hfs-staging-owned`, `guard-undeclared-param`, `guard-unpassed-ref` |
| HFS+ tool runner | Found by the VM proof once staging worked: HFS+ Format through the app failed with "Cannot convert the "System.Object[]" value of type "System.Object[]" to type "System.Int32"". `Invoke-SakCheckedHfsTool` passed the tool's output down the pipeline and then returned its exit code, so every caller got an array. Present since the 2026-06-13 base (`c4cdefc6`): together with the rows above and below, the app's HFS+ Format and Repair have never worked. | The tool's output goes to the console (`[Console]::Out.WriteLine`); the function returns only the exit code. | `hfsStaging_repairReadsTheToolsExitCode` (runs the script's own function against a stand-in tool) | `hfs-tool-runner-output` |
| Raw partition writes | Found by the VM proof: Format to APFS of an NTFS partition failed through the app ("Unable to zero APFS format target: Unknown error"), and HFS+ Format of one with "Access to the path is denied." (`shots\hfs-format-live-failure-access-denied-b21.png`). Windows mounts the file system it knows (NTFS, FAT32, exFAT) when a partition is opened, drive letter or not, and the scripts dismounted only a lettered volume. Through that file system a write into its own sectors is refused, and one over the partition's last sectors comes back short with no error (measured: 1,044,480 of 1,048,576 bytes, also after a lock and dismount without extended DASD access). Present since the 2026-06-13 base (`c4cdefc6`): every test and certifier wrote image files or partitions Windows had no file system on. | A writable partition handle takes the volume first: extended DASD access, `FSCTL_LOCK_VOLUME` (refused while anything else has the partition open: "The partition is in use, so Windows will not hand it over: close File Explorer windows and programs using it, then try again"), then `FSCTL_DISMOUNT_VOLUME`. The C++ writer (`WindowsRawDevice`: the APFS writer and the HFS+ file writer) and the scripts' `Sak.RawPartitionWrite` (the HFS+ staged copy) both do it; a short raw write now says so instead of "Unknown error". | `test_raw_partition_write` (CI elevated step; NTFS, FAT32 and exFAT VHDX: first and last MiB through both writers, read back; both refuse a partition in use; its set-up has not passed yet, see the VM table); the same checks as guest scripts on the VM; `rawDeviceClassifier_canonicalizesExtendedDeviceSpellings`; `test_script_types::rawPartitionWriteTakesOnlyPartitions`; HFS+ script assertions | `raw-partition-classify`, `hfs-copy-takes-partition`, `cs-rawpartition-ispartition`; on the VM `raw-partition-take`, `cs-rawpartition-take` |
| Script loader | Found by the VM proof: with the partition lock in, HFS+ Format stopped at "Unable to find type [Sak.RawPartitionWrite]." (`shots\hfs-format-live-failure-unloaded-type-b22.png`). The HFS+ staging scripts never loaded `sak_script_types.dll`; the guard checked only that each type a script names is in the DLL. Extended, the guard also caught this round's own payload holds (the APFS root-file and HFS+ payload scripts named `Sak.SafeFiles` without loading it) before any build left the tree. | The HFS+ staging functions and both payload scripts load the DLL first; the guard now refuses a script that names a type without loading the DLL before it (outside a function body, in text order). | `generatedScripts_callTheirOwnFunctionsWithDeclaredParameters` (load before use) | `guard-unloaded-type` |
| PowerShell module path | Found when the tool-runner test ran under the T2 runner: Windows PowerShell 5.1 started with PowerShell 7's `PSModulePath` finds 7's `Microsoft.PowerShell.Utility` first and has no `Get-FileHash` (measured), which the HFS+ tool check and other partition scripts call. S.A.K. started from a PowerShell 7 window, and CI's runner, passed that path to every script. | A Windows PowerShell child gets no `PSModulePath` and builds its own (`process_runner`, every launch through it); other children keep it. | `test_process_runner::runPowerShell_childBuildsItsOwnModulePath`; `hfsStaging_repairReadsTheToolsExitCode` under the T2 runner | `ps-modulepath` |
| APFS repair offer | Found by the VM proof: for a container the app had just formatted, Check Non-Windows File System showed only the read-only metadata. The panel offered "Queue generated APFS repair" only for one fixed layout (space manager block 10, volume block 6, OIDs 102-104) that the writer no longer produces at 256 MiB. From the 2026-06-13 base (`c4cdefc6`); the tests fed that text, never a container the writer made. A first fix offered it for any container the writer formatted; the b28 VM rerun then showed the option and failed at Apply ("APFS writer helper failed with exit code 1"), because `repair-raw` handles only one space-manager chunk (`appendGeneratedGeometryBlocker`: 4096-byte blocks, at most 32,768 blocks, 128 MiB). | The scan reports who formatted each APFS volume ("APFS volume formatted by: S.A.K. Utility APFS writer", from `apfs_formatted_by`); the panel offers the repair only when that is the writer and the scanned block size and count pass `PartitionApfsWriter::repairGeometryBlocker`, the same function the writer's guard now calls, so the two cannot drift. Otherwise the metadata dialog's "Repair" row says why: "S.A.K. can repair only APFS containers it formatted itself, up to 128.0 MB. This container was formatted by something else (a Mac, for example), so only the read-only metadata check is offered." or "... This container is 256.0 MB, so ...". | `test_partition_manager_panel` (containers the writer really formats, read by the production detector: 64 MiB offered; 256 MiB and a foreign formatter get the metadata dialog with those exact words) | `apfs-repair-gate`, `apfs-formatter-detail`, `apfs-repair-geometry`, `apfs-repair-reason-row` |
| Running image | Found by the operation-proof agent on testpc2: the certification step client (`partition_manager_live_certifier`) never recorded its own program file at start, so the 4c check had nothing to compare with and refused every elevation it asked for, saying a file in the folder was not part of S.A.K. | The step client records itself first thing in `main()` (the opsproof patch, with a self-test check); a program that never recorded itself is refused as what it is, "S.A.K. did not record its own program file when it started; an internal error" (`program_check_failed`), never as a file in the folder; every program and test that can reach an elevation records itself, and a guard fails on one that does not. | `partition_manager_live_certifier --self-test` (`step-client-vouches-for-itself`); `test_program_integrity::uncapturedProgramRefusesAsItsOwnFault`, `everyProgramThatCanElevateRecordsItself` | `step-client-capture`, `uncaptured-refusal-truthful`, `capture-guard` |
| Audit e1 | The read-only generated-script audit (2026-11-11): `Invoke-SakFilesystemTool` ran the bundled tool with `2>&1` under Stop, and e2fsprogs print their version banner to stderr (resize2fs always, e2fsck and mke2fs mostly), so the first line threw NativeCommandError: ext Format, Grow, Shrink and Repair stopped there. | Stop is relaxed for the native call only; the lines go to the log and `$LASTEXITCODE` decides, as in the diskpart and HFS+ runners. The post-format fsck call too. | `generatedScripts_toolRunnerSurvivesStderrAndKeepsTheExitCode` (the script's own function, a stand-in tool that writes a banner to stderr and exits 0, then 3) | `e1-tool-runner-stderr` |
| Audit e2 | `Dismount-Volume`, which Windows PowerShell 5.1 does not have, ran before every lettered target of swap Format, ext Format/Repair/Grow/Shrink, ext Create and every APFS script; an unlettered target went on with its file system mounted. | The script takes the partition (`[Sak.RawPartitionWrite]::Release`: write-through handle, lock, dismount; refused with a plain message while anything has it open); a format by a bundled tool first clears the old file system's first and last MiB (`ClearFileSystem`), so Windows does not mount it again under the tool; swap writes its header through the taken partition. The static guard now checks that every command a script calls exists in Windows PowerShell 5.1. | the guard; script assertions (ext format, shrink, create, APFS, swap); `test_raw_partition_write::scriptReleaseAndClearTakeThePartition` | `e2-take-not-dismount` |
| Audit e3 | HFS+ staged format and the raw-device writer wrote with no lock or dismount. | The "Raw partition writes" row. | as there | as there |
| Audit e4 | `Get-SakAttachedSystemPartition` returned its "is now active" notice along with the partition. | The notice goes to the log (`[Console]::Out`). | `generatedScripts_valueFunctionsReturnOnlyTheirValue` (stand-in Storage cmdlets) | `e4-boot-pick-leak` |
| Audit e5 | The writer-helper wrappers ran the helper with `2>&1` under Stop: its output and exit code never reached the log. | As e1. | `generatedScripts_writerWrapperReportsTheHelpersExitCode` (the wrapper's own text pointed at a stand-in) | `e5-writer-wrapper-stderr` |
| Audit e6 | `Get-SakHfsAllocatedBytes` returned 0 on any error, which turned the staging free-space check off. | An unreadable header (a damaged volume is what repair is for) asks for room for the whole partition. | `generatedScripts_valueFunctionsReturnOnlyTheirValue` | `e6-hfs-allocated-fail-closed` |
| Audit e7 | The staged image's written ranges were parsed from fsutil's translated output, so HFS+ staging could not work on a non-English Windows. | `Sak.SparseFiles` (`FSCTL_SET_SPARSE`, `FSCTL_QUERY_ALLOCATED_RANGES`); no fsutil. | `generatedScripts_sparseRangesComeFromTheFileSystem`; `test_script_types::sparseRangesAreReadFromTheFileSystem` | `e7-sparse-ranges-dll`, `e7-cs-setsparse` |
| Audit e8 | The writer wrappers built their argument list in the automatic `$args`. | `$cliArgs`; the guard refuses an assignment to `$args`, `$input`, `$_`, `$PSItem`, `$this`. | the guard | `e8-args-assign` |
| Audit e9 | Merge made its destination with `New-Item -Force` and checked for a link around it. | Made new and held (`New-SakBackupFolder`), copied with `Invoke-SakRobocopy`, which stops on a code of 4 or more before the source is removed. | `scriptBuilder_buildsMergeScript` assertions | `e9-merge-hold` |
| Script types | Found by the same guard in this round, before any build left the tree: moving the Add-Type blocks into the DLL left Copy Partition naming `Sak.CopyVolumeLock`, a type the script used to compile as a renamed copy of `ImageVolumeLock` and the DLL did not have. | `Sak.CopyVolumeLock` in the DLL wraps `ImageVolumeLock` and words its refusals for Copy Partition; the guard now also checks that every type a generated script names is one the DLL defines. | `generatedScripts_callTheirOwnFunctionsWithDeclaredParameters` (types), `test_script_types::typesLoadWithoutAddType`, `copyVolumeLockSpeaksForCopyPartition` | `guard-missing-type` |
| Lettered non-Windows volume (opsproof fix2) | Found by the operation proof on testpc2 (b28, ops.format-ext4): after a good Format to ext4 of a lettered partition, the scan's dirty-bit (fsutil, error 87) and BitLocker ("Element not found") reads failed on the RAW volume; their warnings came before the raw probe identified ext4, made the post-apply scan non-authoritative ("Post-apply verification failed") and refused every later Apply. The same for any lettered ext, HFS+, APFS or swap volume (a customer's ext4 stick). | The coordinator's patch: the volume-state warnings are added after the raw probe and skipped for a volume it identified as a file system Windows does not mount; a RAW volume nothing identified still warns. The b30 VM proof then found the same at Add to Queue: ext repair on a lettered customer ext4 volume (basic-data type, so Windows letters a RAW volume) stopped with "Not Added to the Queue: BitLocker protection and lock state could not be determined". The safety validator's BitLocker blocker and unknown-dirty-bit warning now skip such a volume too, through one shared test (`PartitionFileSystemRegistry::identifiedNonWindowsVolume`). | `inventoryWarnings_skipVolumesWindowsCannotProbe` (ext4 by raw signature: no warning; unidentified RAW: both); `safetyValidator_identifiedNonWindowsVolumeIsNotUnknownState` (the same two volumes at queue time) | `fix2-skip-dirty-bit`, `fix2-skip-bitlocker`, `fix2-validator-bitlocker`, `fix2-validator-dirty` |
| Partition type after a non-Windows Format (owner ruling through the coordinator) | Format to ext2/3/4, Linux swap, HFS+ or APFS left the partition a Windows data partition with its letter, so Windows mounted a RAW volume over it and offered "You need to format the disk in drive T:". | Every drive letter and folder path removed before the partition is taken (the b32 VM proof: APFS Format of a lettered RAW or freshly formatted NTFS partition failed at Apply, "APFS writer helper failed with exit code 1", because File Explorer held the lettered volume and the writer's lock was refused for its 10 s), and again after the tool or writer, then the file system's own type (GPT Linux file system 0FC63DAF, Linux swap 0657FD6D, Apple HFS+ 48465300, APFS 7C3457EF; MBR 0x83, 0x82, 0xAF); a disk with no partition table is refused. Measured on testpc1 for all seven: the type change alone also drops the volume and letter, the raw partition path still opens, RawPartitionWrite takes it and the write reads back, and Format-Volume then fails ("No matching MSFT_Volume objects found"). So Windows Format first sets a Linux or Apple type back to a Windows data partition (GPT basic data; MBR 0x07, or 0x0C for FAT32), waits for the volume and fails plainly if none comes; any other type is left alone. Create of a non-Windows file system is not a window path (F2, the second fixer). | `generatedScripts_partitionTypeStepsRunAgainstStandIns` (both steps in Windows PowerShell 5.1 against stand-in Storage cmdlets), `scriptBuilder_nonWindowsFormatTakesItsPartitionType`, `scriptBuilder_windowsFormatRestoresAWindowsDataType`; elevated `test_raw_partition_write::formatRoundTripSetsAndRestoresThePartitionType` (the app's own ext4 then NTFS Format scripts on a lettered MBR partition) | `type-step-format`, `type-step-access-paths`, `type-step-letters-first`, `type-restore-windows-format`, `type-restore-volume-wait` |
| Merge and the volume copies (opsproof F10, fix5) | Found by the operation proof on testpc2 (b28, ops.merge): Merge stopped with robocopy exit 9, "ERROR 5 ... Copying File U:\System Volume Information\WPSettings.dat Access is denied", on an ordinary NTFS volume; it failed closed (no Remove-Partition). Not a regression of this round: at the base the certified copies ran `robocopy /MIR` and Merge `robocopy /E`, neither with an exclusion. | The coordinator's patch: `Invoke-SakRobocopy` leaves out `(Join-Path $from 'System Volume Information')` and `(Join-Path $from '$RECYCLE.BIN')`, the root only, as `Get-SakFileManifest` already did; the same names deeper down are copied. The same helper serves the cluster-size, volume-serial and allocate copies. | `generatedScripts_volumeCopyLeavesOutOnlyTheRootVolumeFolders` (the scripts' own Invoke-SakRobocopy and Get-SakFileManifest in Windows PowerShell 5.1 over a stand-in root holding both folders at the root and deeper down; the real robocopy, with /COPYALL given as /COPY:DAT because copying auditing information needs a right an unelevated test lacks); the text check in `scriptBuilder_buildsMergeScript` | `fix5-root-volume-folders` |
| APFS Format without a volume name | Found by the b34 VM proof: Format to APFS of a RAW or unlabelled partition failed at Apply with only "APFS writer helper failed with exit code 1". The Format dialog starts from the partition's current label, and the writer refuses an empty name ("APFS format requires a non-empty volume name"; reproduced by hand on the VM and on an image locally). | Refused at Add to Queue: "An APFS volume needs a name: type one in Volume label". | `safetyValidator_apfsFormatNeedsAVolumeName` | `apfs-format-needs-name` |
| Helper start timeout (opsproof F13) | On testpc2 with Driver Verifier on, a Type ID change was refused with "Elevated helper did not respond in time": the client gave the helper 10 s to open its pipe, and the helper checks every program file first. On the VM, the first start after a fresh unpack with Defender on took about 1.4 s (0.3 s of it the helper's own start); a slow USB drive, Defender's first scan of the helper or a busy PC can take far longer. | `kPipeConnectTimeoutMs` 30 s (the client's wait for the pipe and the helper's wait for the client), and the broker logs "still waiting for the administrator helper to start (N s of 30 s)" every 5 s. The per-frame deadlines are unchanged. | `test_elevated_pipe_protocol::testProtocolConstants` | `f13-connect-timeout` |
| Defender (opsproof, testpc2) | Defender on testpc2 quarantined `tests/support/partition_image_volume_lock_fixture.ps1` (this round's version) as Trojan:PowerShell/Fleisnam.E, which broke the build's code-digest step there: the file carried the literal `[System.Reflection.Assembly]::Load(` next to the Add-Type C# its drills compile. `partition_os_migration_fixture.ps1` had the same pair. | Both fixtures check the scripts' loader by the DLL's name instead, so neither carries the reflective-load text. `test_defender_clean` (tooling-extended) scans the tests and scripts trees and the program folder with Defender (`-DisableRemediation`) and fails on a detection or a scan that could not run. On the VM, with real-time protection on and signatures updated to 1.463.261.0: the b34 package (C:\SAK) and both trees clean; a generated-style loader through AMSI loads the types with no detection; the control, the quarantined blob written as a .ps1, is detected as Trojan:PowerShell/Fleisnam.E. | `test_defender_clean` | the control |
| Function defined before use (opsproof F14, fix6) | A regression of this round, found by the operation proof on testpc2 (b28, ops.cluster-ntfs): Change Cluster Size and Allocate Free Space, both certified, failed on every run with "New-SakBackupFolder : The term 'New-SakBackupFolder' is not recognized". Their setup called the function the round introduced before `robocopyManifestFunctionsScript()`, which defines it, came in the script; nothing was destroyed (it stops before Format-Volume). The static guard checked that own-function calls name declared parameters, not that the definition comes first. | The coordinator's patch puts the functions first in both builders. The class is closed in the guard: every call a generated script makes outside its functions to one of its own functions must come after that function's definition, and after the definitions of every own function it calls in turn, across the whole corpus. | `generatedScripts_callTheirOwnFunctionsWithDeclaredParameters` (`Get-SakOrderProblems`; it also requires the corpus to hold such calls), and the patch's order assertions in the allocate and cluster script tests | `f15-define-before-use` (this exact break; named before the finding was renumbered F14) |
| Long scripts and the Storage cmdlets (opsproof F17, fix8) | Since ae87377b (2026-11-03): a script over 30,000 characters runs from standard input, and the reader ran it as `& ([scriptblock]::Create($sakScript))`. Its `$ErrorActionPreference = 'Stop'` then stayed in a child scope the Storage module's CDXML cmdlets do not see, so a failed Remove-Partition, New-Partition, Format-Volume or Resize-Partition without its own `-ErrorAction` went on and the script exited 0: Apply reported success (proved on testpc2 by the operation proof). The helper's RunPowerShell task builds its command with the same `sak::powerShellInvocation`. No script in the generated-script corpus is that long (the guard now names any that is); Migrate OS and the HFS+/APFS file writes with a large payload are. | The coordinator's patch dot-sources the script, so it runs in the scope a short script runs in; the reader's own variables (`$sakReader`, `$sakScript`) are removed first, so the script finds only `$sakStdinScriptBlock`. The exit code comes through. | `test_process_runner::powerShellInvocation_longScriptReadsItselfFromStandardInput`; `runPowerShell_longScriptRunsAndKeepsItsExitCode` (real hardware only: exit 7 kept, a throw stops, `Get-Partition -DiskNumber 99999` under the script's Stop stops it, the reader's variables are gone), passed elevated on testpc1 through the same code path the helper uses | `f17-dot-source` |
| Restore Image and the corpus (opsproof F20, fix10) | A regression of this round in a certified operation, found by the operation proof on testpc2 (b28, vhd.image-restore): every Restore Image stopped at once with "Unable to find type [SakLockedFilePath]"; nothing was written. The branch never loaded `sak_script_types.dll` before the content pin named the type. The static guard that checks exactly that ("uses a type before loading the DLL") missed it: no corpus input built a valid Restore Image script, so the guard never saw one. | The coordinator's patch loads the DLL first in that branch. The class is closed with a coverage guard: every operation type builds at least one real script from the corpus, and each named branch appears in one (Format Windows, ext, HFS+, APFS, swap; Check ext, HFS+, APFS repair; Resize Windows and ext; Create Image in both capture modes; Restore Image; Copy Disk to a disk; Copy Partition from a volume; Migrate OS block by block and through an image; the backup of Change Cluster Size, Allocate, Move, Primary/Logical, Serial and Dynamic to Basic; the Merge copy). The corpus gained the inputs for those, so the static checks (own-function calls and parameters, define before use, types loaded before use, commands that exist in Windows PowerShell 5.1) now see each one. | `generatedScripts_corpusBuildsEveryOperationAndBranch`; the patch's order assertion in the pinned Restore Image test; elevated `test_raw_partition_write::restoreImageThroughTheGeneratedScript` (the app's own Restore Image script, a 2 MiB image file onto a whole 64 MiB virtual disk with its identity pinned as the panel pins it, then the disk read back as the image): passed on testpc1 with the b36 package's DLL, and with the loader line left out it failed there with "Unable to find type [SakLockedFilePath]" | `f20-restore-loads-types` (red: the guard, "uses SakLockedFilePath without loading sak_script_types.dll before it" for three corpus scripts, and the assertion); `f20-corpus-coverage-image` (without the image inputs: "no corpus input builds: Create Image; Restore Image; Migrate OS; Create Image, locked volumes; Create Image, offline disk; Restore Image; Migrate OS, block by block; Migrate OS, through an image"; a first drill that dropped only the Restore Image input stayed green, because the raw-disk copy inputs build a Restore Image script too). The guard also fails if an operation type is added after the last one it counts; the testpc1 run above, red then green |
| Flush after the dismount (coordinator ruling) | FAT32 and exFAT answer FlushFileBuffers with ERROR_NOT_READY (21) once their file system is dismounted, and both writers took that as success. | Only that code, only on a partition the writer itself took and dismounted, and only when every block written since the last flush reads back as written (SHA-256 per 4 KiB block, recorded as each write is made; a partial block is recorded as it will read after the write): otherwise the flush fails, "The partition did not flush, and the block at offset N does not read back as written". C++ (`WindowsRawDevice::syncToDevice`) and C# (`TakenPartitionStream.Flush`). | `test_raw_partition_write` FAT32 and exFAT rows of both writers (the comment says which rows pass through the check) | `flush-readback-cpp`, `flush-readback-cs`, both on testpc1 (elevated): with a recorded hash that cannot match, the FAT32 and exFAT rows fail with "The partition did not flush, and the block at offset 0 does not read back as written" and NTFS (whose flush succeeds) passes; with the real code all three pass |

Measured along the way:
- FAT32 and exFAT refuse `GetFileInformationByHandleEx(FileAttributeTagInfo)`; NTFS answers it (VM, 2026-11-11:
  `[Sak.SafeFiles]::HoldReadOnly` and `HoldDirectory` failed on X: and Y: and held on C:). `FileBasicInfo` answers
  on all four.
- In Windows PowerShell 5.1 a `[ref]` parameter that is not passed is `$null`, and assigning through it throws under
  `$ErrorActionPreference = 'Stop'`; giving it a `$null` default instead fails to bind ("Reference type is expected
  in argument").
- diskpart reads its `/s` script with the C runtime's `_wfopen` (its import table), which shares reading and
  writing, so it opens through S.A.K.'s read-only hold; a writer and a delete are refused
  (`heldReadOnlyFileOpensForReadersAndRefusesWriters`, `heldScriptRefusesWritersAndAllowsReaders`; FAT on the VM).
- `netsh wlan add profile filename=` reads through the hold too: testpc1, 2026-11-11, a throwaway user=current
  profile added (exit 0) and deleted with the file held; a writer refused meanwhile; the control (the file opened
  with no sharing) made netsh fail, so the test tells; the profile list identical before and after.
- `/DEPENDENTLOADFLAG:0x1000` on an exe: a DLL only on PATH or in the current folder no longer loads
  (STATUS_DLL_NOT_FOUND), one beside the program still does (two-file stand-in, link.exe and lld-link).
- HFS+ format, repair and file changes have stopped at their first step since 2026-08-31 (R5 IDX33):
  `New-SakSparseImageFile` set `$Owned.Value` with no caller passing `-Owned`, which throws under
  `$ErrorActionPreference = 'Stop'` (measured in Windows PowerShell 5.1) before the target is read. Fixed with the
  staging check by removing the unused parameter; the new test runs every caller's call and would have caught it.
  Before that they failed later, at the tool runner and at the partition write (rows above): the app's HFS+ Format
  and Repair never worked, and Format to APFS worked only on a partition Windows had no file system on.
- A partition opened for writing (`\\?\GLOBALROOT\Device\HarddiskN\PartitionM`, NTFS, no drive letter; VM,
  2026-11-11): a 1 MiB write at the start succeeded; one over the last MiB wrote 1,044,480 bytes and reported
  success, with and without `FSCTL_LOCK_VOLUME` plus `FSCTL_DISMOUNT_VOLUME`; on the same partition with no file
  system Windows knows (RAW) the same APFS format succeeded. With `FSCTL_ALLOW_EXTENDED_DASD_IO` added, before the
  lock or after the dismount, both MiB were written whole; on RAW that control is refused (error 87) and is not
  needed. After the handle closed Windows found no file system it knew there (`logs\raw-lock.log`,
  `logs\raw-lock2.log`).

The Apple sentence (owner ruling through the coordinator, 2026-11-11). "Writes to Apple file systems were
validated with Apple's own tools." came from `Get-PmAppleSentence`, emitted whenever
`certification/APPLE_FILESYSTEM_CAPABILITY_MATRIX.json` had a certified capability. That evidence is the HFS+ and
APFS write engine on earlier code (H-a..H-h 2026-06-14 to 06-28, A-a..A-h 2026-06-26 to 08-31, the H8/A8 physical
gates 2026-06-28), run by certifiers and the writer tools on images and a USB disk; even
`external.hfs-file-apply-physical` (2026-06-10) staged with its own FileStream steps, not the app's script. No
evidence ran the app's raw-device HFS+ format, repair or file change, and the final v0.9.3 run had no Apple row, so
next to "On the v0.9.3 code ... ran through the app" the sentence overstated the current code. It now reads
"Separately, on earlier code (June to August 2026), S.A.K.'s HFS+ and APFS write engine was validated with Apple's
own tools.", with the months and the file systems taken from the matrix and a certified capability with no date
stopping the wording (`test_partition_manager_certification_status`). The About tab, README and the certification
document quote it; the recertification regenerates the block.

The raw-device HFS+ file-change operations (`PartitionOperationType::HfsReplaceFile`, `HfsGrowFile` and the rest of
the HfsXxx family) are built only by tests and certifiers: nothing in the app creates them, so their staged scripts
are not a user path. A person changes files on an HFS+ partition through File Management, which uses the in-process
`PartitionHfsFileSystemWriter` and no staging script. The family stays, covered by the new caller test and the static
guard; keep or remove is the owner's call after the release.

INCOMPLETE, after 0.9.3 on the owner's ruling: certification rows that run the app's own HFS+ and APFS format, repair and
file-change paths through the step client, so the Apple sentence can one day be about current code.

VM proof (2026-11-11, VirtualBox "Windows 11" on the Mac, restored to `pre-round8`, guest hygiene applied, restored
and powered off afterwards; no snapshot taken or deleted). Package `SAK-Utility-v0.9.3-secfix-5585dca5-wt` staged by
the release workflow's two scripts from lane2's build (zip SHA-256 `2A74926E48F976E901B2B0CC9F4A4C06DDB16DC0E3418E45B0805CB4700F5485`),
unpacked to C:\SAK (NTFS), X:\SAK (FAT32 VHD) and Y:\SAK (exFAT VHD), plus C:\SAKSigned, a copy whose 23 unsigned
program files were signed with a test certificate trusted on that VM only. Each start below is the app started with
Technician's elevated token (the guest's SAKCaptureElevated task); the attack is from its limited token. Evidence:
`E:\SAK-Utility-Test-Scratch\secfix-vm\` (`logs\<proof>-<step>.log`, `shots\<proof>-launch.png`, `logs\timeline.log`).

| Proof | What was planted | Result |
|---|---|---|
| `ntfs-stale-junction` (4a.1, 4a.2) | `data\temp\run-999996-...\link`, a junction to `C:\SecCanary` | at the elevated start the stale run folder was removed and the canary stayed (1 entry, same bytes); the run's own folder: owner Administrators, protected DACL, SYSTEM and Administrators only; from the limited token a junction, a file and a rename in it were each refused (access denied); removed at exit |
| `ntfs-temp-junction` (4a) | `data\temp` itself a junction to the canary | "S.A.K. Utility could not create its temporary folder in its data folder: C:\SAK\data\temp is a link (a junction or symbolic link), so it was not used"; nothing created through it, canary intact |
| `ntfs-planted-dll` (4c) | `sak_extra.dll`, an unsigned DLL that is not S.A.K.'s | elevated start refused: "S.A.K. won't run as administrator while C:\SAK\sak_extra.dll is in its folder; it isn't part of S.A.K." |
| `signed-clean` (4d) | nothing (test-signed package) | elevated start, main window, run folder protected as above |
| `signed-helper-unsigned` (4d) | the helper swapped for the unsigned build's | refused, naming `C:\SAKSigned\sak_elevated_helper.exe` |
| `signed-helper-other-signer` (4d) | the helper re-signed by a second trusted test publisher | refused, naming the helper |
| `unsigned-helper-swapped` | on the unsigned package, the helper signed by another publisher | refused (rule iii accepts only an unsigned first-party program) |
| `fat32-clean`, `exfat-clean` on the first package | nothing | refused: "S.A.K. won't run as administrator while X:\SAK\bz2.dll is in its folder" (and Y:): FAT32 and exFAT refuse `FileAttributeTagInfo` (`before-fat-fix\`). Fixed (FAT row above); package `...-wt` rebuilt (zip SHA-256 `BDDA5D4957E53FCD4189B760FE831AF765EACA5B1B335541CD8909DEE1147F69`) |
| `fat32-clean`, `exfat-clean` after the fix | nothing | elevated start, main window; the run's folder made on the volume (no ACLs there, as expected) |
| `vm-drill-partition-lock` (raw partition writes) | the APFS writer CLI built with the volume lock switched off, then the package's own; the scripts' DLL compiled with a plain FileStream, then the package's own; each against Disk 4's NTFS partition, formatted NTFS again before each | drilled CLI: "Unable to zero APFS format target: Windows wrote only 1044480 of 1048576 bytes at offset 267386880: the rest is past the end of the partition as this handle sees it"; package CLI: ok. Drilled DLL: "Access to the path is denied." and the last MiB on disk unchanged; package DLL: written, and the last MiB read back through the disk equal (`logs\vm-drill-partition-lock.log`) |
| elevated suites on the package | `test_no_follow_fs`, `test_script_types`, `test_fat_volumes`, `test_raw_partition_write` with SAK_TEST_ALLOW_REAL_HARDWARE=1 | On this VM `test_no_follow_fs` 25/25 and `test_script_types` pass; the two virtual-disk suites could not set up here or on testpc1 at first. The cause was the tests' own set-up, not the machines: `diskpart(create) + makeVolume(...)` as one sum, whose operands C++ may evaluate in either order, and MSVC ran `makeVolume` first, before the disk existed ("The system cannot find the file specified"). Two statements now, with a comment. On testpc1 (a real PC; 64 MiB virtual disks in TEMP only, removed after): `test_fat_volumes` 10/10, `test_no_follow_fs` 25/25, `test_script_types` 11/11, and `test_raw_partition_write` 14 of 15, its FAT32 row of `scriptReleaseAndClearTakeThePartition` refused: "The partition is in use". The check had read as passing in two earlier runs, because under the default Continue a refused `ClearFileSystem` failed only its statement and `'CLEARED'` still printed; it now runs under Stop, matches whole lines, and says how long the hold lasted: taken on the first retry after the 2 s refusal, about 3 s after the file on the volume was closed. The take now tries for 10 s (50 x 200 ms, C++ and C#). The final package of this round (b38, `SAK-Utility-v0.9.3-secfix-63c0f806-wt`, zip SHA-256 `7E7F75A238A43C88C945695D4CA37EBF2BA8A9DB27407999DE709FEC558BC04E`) with that build's test programs, on testpc1, 2026-11-12: `test_raw_partition_write` 16/16 (with the partition-type round trip and Restore Image), `test_fat_volumes` 10/10, `test_no_follow_fs` 25/25, `test_script_types` 11/11, and `test_process_runner`'s two long-script cases. Test programs and package must come from one build: with newer test programs on an older package, `programFolderOnTheVolume` refuses the package's `sak_script_types.dll` ("it isn't part of S.A.K."), since the C# build is not byte-for-byte repeatable. |

Live proof through the app's own window (owner ruling through the coordinator, "Option A", 2026-11-11). Same VM;
package `SAK-Utility-v0.9.3-secfix-5585dca5-wt` rebuilt from this tree (zip SHA-256
`9065BF0299C0DEB4EF7DD250F694A71989356E637E785775F663BC270D3223BA`), unpacked to C:\SAK (NTFS) and started with the
elevated token; the site repo's capture harness clicked through Partition Manager and File Explorer as a person
would. Targets: two throwaway 512 MiB virtual disks, Disk 3 (HFSPROOF) and Disk 4 (APFSPROOF), each with a 256 MiB
NTFS data partition and no drive letter. Each result was read back by tools that are not the operation: the bundled
`fsck_hfs -n -f` on a read-only copy of the partition, and `partition_filesystem_probe_certifier --expect` (the
production reader) on the partition itself. No Apple tool runs on Windows, so the APFS read-back is the production
reader only. Evidence: `capture\<tag>\` (pictures and the window's accessibility tree) and `logs\verify-<tag>.log`.

| Operation (window) | On the way (each fixed above, picture kept) | Result | Read back |
|---|---|---|---|
| Partition Manager > Format Partition > HFS+, Disk 3 partition 2 (NTFS) | "The property 'Value' cannot be found" (`hfs-format-live-failure-before-fix.png`); "Cannot convert ... System.Object[] ... to System.Int32" (`hfs-format-live-failure-tool-runner.png`); "Access to the path is denied." (`...-access-denied-b21.png`); "Unable to find type [Sak.RawPartitionWrite]." (`...-unloaded-type-b22.png`) | batch complete; helper task success (`capture\hfs-format-b24`) | fsck_hfs exit 0, "The volume HFSPROOF appears to be OK."; probe: HFS+, valid volume header (`verify-hfs-format-b24b.log`) |
| Check Non-Windows File System > Queue HFS+ repair, Disk 3 partition 2 | (as above: never ran) | batch complete; success (`capture\hfs-repair-b24`) | fsck_hfs exit 0, OK; probe HFS+, no blockers (`verify-hfs-repair-b24.log`) |
| File Management > File Explorer > Add Raw/Image (the HFS+ partition) > New > New Folder "SECFIX-PROOF" | | the folder listed (`capture\fm-change-b24`) | fsck_hfs exit 0, OK; probe lists `/SECFIX-PROOF` (`verify-fm-change-b24.log`) |
| Format Partition > NTFS, Disk 4 partition 2 (control: diskpart through the helper) | | success | the APFS format below found NTFS there |
| Format Partition > APFS, Disk 4 partition 2 (NTFS) | "APFS writer helper failed with exit code 1" ("Unable to zero APFS format target: Unknown error") | batch complete; success (`capture\apfs-format-b24`) | probe: APFS, 65,536 blocks of 4 KiB, one volume "APFSPROOF", no blockers (`verify-apfs-format-b24.log`) |
| Check Non-Windows File System on that APFS container | | NOT OFFERED: only the read-only "APFS Metadata (Last Disk Scan)" dialog (`capture\apfs-repair-b24\diagnostics`) | see below |
| (b28) Format Partition > APFS, Disk 4 partition 2 (NTFS, 256 MiB) | | success (`capture\apfs-format-b28`) | probe: APFS, passed (`verify-apfs-format-b28.log`) |
| (b28) Check Non-Windows File System > Queue generated APFS repair, that 256 MiB container | | offered (the gate fix), then Apply failed: "APFS writer helper failed with exit code 1" (the writer's repair handles one space-manager chunk, 128 MiB) | the gate now also asks the writer's geometry (the "APFS repair offer" row) |
| (b28) Format > ext4; Check > Queue ext repair; Format > Linux swap (Disk 3) | | success each (`capture\ext-format-b28`, `ext-repair-b28`, `swap-format-b28`) | bundled `e2fsck -fn` exit 0; swap signature SWAPSPACE2, version 1, probe passed |
| (b30) Resize/Move ext4 256 to 400 MB, then 400 to 200 MB | the size box reads "400 MB" (flow fixed) | success each (`capture\ext-grow-b30`, `ext-shrink-b30`) | `e2fsck -fn` exit 0 after each |
| (b30) Format > ext4 over ext4 | | success (`capture\ext-format-b30`) | partition type Linux file system (0FC63DAF), no volume, no letter; `e2fsck -fn` 0 |
| (b30) Format > NTFS of that Linux-typed partition | | success (`capture\ntfs-from-ext-b30`) | type back to basic data; probe NTFS |
| (b30) Format > ext4 of a lettered NTFS partition (E:) | | success (`capture\ext-format-lettered-b30`) | letter gone, Linux type, `e2fsck -fn` 0 |
| (b30) Format > Linux swap over swap | | success (`capture\swap-format-b30`) | type Linux swap (0657FD6D), no volume, SWAPSPACE2 |
| (b30, b32) Check > Queue ext repair on a lettered customer ext4 volume (basic-data type, E:, made outside S.A.K.) | b30: "Not Added to the Queue: BitLocker protection and lock state could not be determined" | b32: queued, applied, verified (`capture\ext-repair-lettered-b32`) | `e2fsck -fn` 0 |
| (b32) Format > NTFS of a customer Linux-typed partition (made outside S.A.K.) | | success (`capture\ntfs-customer-linux-b32`) | basic data, NTFS, probe passed |
| (b32, b34) Format > APFS of a lettered RAW and a lettered NTFS partition | b32: failed after 10 s (Explorer held the lettered volume); b34: the letters now go first, and it failed in 3 s: the volume had no label, and the writer refuses an empty name | b35: refused at Add to Queue without a name ("An APFS volume needs a name: type one in Volume label", `capture\apfs-format-unnamed-b35`); with a name, success on a 100 MB container (`apfs-format-named-b35`) and on a lettered 150 MB NTFS partition (`apfs-format-lettered-b35`) | probe APFS, type APFS (7C3457EF), no letter (`verify-apfs-format-named-b35.log`, `verify-apfs-format-lettered-b35.log`) |
| (b35) Check > Queue generated APFS repair, the 100 MB container the app formatted | | success (`capture\apfs-repair-small-b35`) | probe APFS, passed (`verify-apfs-repair-small-b35.log`) |
| (b35) Check Non-Windows File System on a container over 128 MiB | | the read-only metadata dialog, no repair (`capture\apfs-check-large-b35`, `apfs-check-150-b35`) | the panel tests pin its "Repair" row words |
| (b34) Merge Partitions, Disk 3 partition 3 (F:, files including nested `System Volume Information` and `$RECYCLE.BIN`) into partition 2 (E:) | (the F10 exit 9 was found by the operation proof) | success (`capture\merge-b34`) | partition 2 256 to 496 MB; every file under E:\Merged-Partition-3 with the same SHA-256, nested folders included (`logs\prep-b34-after-merge.log`) |
| (b34) Reformat for New Serial Number, E: | first try: "Backup directory does not exist" (a folder that did not exist; the queue-time check is F14, the second fixer's) | success (`capture\volume-serial-b34b`) | serial 0xe4de9be3 to 0x18edf146, every file identical (`logs\prep-b34-after-serial2.log`) |
| (b35) Change Cluster Size, E: to 8 KB | (F14 was found by the operation proof) | success (`capture\cluster-b35`) | 4096 to 8192 bytes per cluster, every file identical (`logs\prep-b35-after-cluster.log`) |
| (b35) Allocate Free Space, 50 MB from Disk 4 partition 3 (G:) to partition 2 (F:) | | success (`capture\allocate-b35`) | F: 150 to 200 MB, G: recreated 200 to 150 MB, every file on both identical (`logs\prep-b35-after-allocate.log`) |

APFS repair through the window (found by this proof, fixed; see the "APFS repair offer" row). The panel offered "Queue generated APFS repair" only for one fixed layout the writer no longer produces, so the option never appeared (from the 2026-06-13 base, `c4cdefc6`). It is now offered for a container S.A.K.'s writer formatted whose geometry the writer's own repair accepts: one space-manager chunk, 128 MiB. The b28 rerun showed the option for a 256 MiB container and the Apply then failed ("APFS writer helper failed with exit code 1"), which is why the geometry is part of the gate now; for any other container the metadata dialog says why there is no repair.

Tool-only defect (no app path reaches it): `sak_apfs_writer_cli repair-image`, the image-only repair, reports a healthy container as a failure ("APFS repair did not find any incorrect supported object checksums", exit 1; measured on a 64 MiB container the writer had just formatted). No generated script calls it: the app's repair runs `repair-raw`, which does not have that blocker; only `scripts/test_sak_apfs_writer_cli.ps1` and the probe certifier call the image path. Left for after the release.

Known limitations (documented, not open defects):
- HFS+ format, repair and file changes need S.A.K. on an NTFS drive: they stage an image of the partition in the
  data folder, and only NTFS and ReFS hold a sparse file (FAT32 also caps a file at 4 GiB). They refuse before the
  target is read, naming the drive and its file system, and ask for room for the volume's allocated blocks first.
  For the wiki notes list.
- The Windows USB creator's WIM split now needs room on the drive S.A.K. runs from; its existing free-space check
  names the folder. The same holds for what programs S.A.K. starts put in TEMP (an installer unpacking itself,
  Chocolatey's downloads): it lands in the run's folder on that drive and goes when the run ends.
- Before each elevation the check reads every program file (about 150 MB): on the VM's FAT32 virtual disk an
  elevated start took about 6 s to its main window; on a slow USB 2 stick the first read takes longer, and Windows
  caches it after.
- While S.A.K. runs as administrator, its program files are locked: they cannot be changed, replaced or deleted
  until it exits (the same for the helper's life). Deliberate: that hold is what makes the check mean anything.
- A program file is accepted by its pinned path and SHA-256 (the files the build does not make: the Qt runtime and
  plugins, the VC runtime, vcpkg's DLLs, the bundled tools, as the build has them), or by carrying the running
  program's own signature. Release signing signs every one of those that ships unsigned (vcpkg's bz2, liblzma and
  z, and the bundled tools' unsigned files), so in a signed release those pass by the signature, not the pin; the
  Qt and VC runtime files keep their vendors' signatures and pass by the pin.
  An unsigned (developer) build, having no signature to compare, also accepts its own three other programs unsigned,
  by name only: `sak_elevated_helper.exe`, `sak_apfs_writer_cli.exe` and `sak_hfs_writer_cli.exe`. So on an
  unsigned build a swapped helper is not caught; the 4d check is a signed release's.

Residual risks (stated):
- Same account: another process of the same user, unelevated, can still do what that user can do to the program's
  folder before S.A.K. starts; the check then refuses an elevation, but an unelevated run trusts its own folder as
  any portable program does.
- Started as administrator from Explorer (right-click, Run as administrator) rather than through S.A.K.'s own Run as
  Administrator or helper: Windows resolves the program's imports before any S.A.K. code runs, and for a DLL that
  is not one of Windows' KnownDLLs (version.dll, dwmapi.dll, uxtheme.dll and the like) it looks in the program's
  folder first. A DLL planted there under such a name runs its DllMain as administrator before S.A.K.'s start-up
  check, which then refuses the run, naming it. No program can close this from inside itself; S.A.K.'s own
  elevation paths check the folder before they elevate, and the module audit ends a run in which anything outside
  the rules was loaded. `/DEPENDENTLOADFLAG` keeps PATH and the current folder out of that search.
- FAT32 and exFAT keep no ACLs and hold no links: on such a drive any local account can read or change a temporary
  file in `data\temp` while it exists. A file another program reads by name is held read-only from creation until
  that program is done, so it cannot be changed in that time; the HFS+ staging image (not on FAT, see above) and
  the USB creator's split WIM are written by the tools themselves. The FileVault password file exists for the
  operation's length, readable by local accounts on FAT; it is overwritten with zeros and removed afterwards, which
  flash wear levelling may not erase physically.
- Programs S.A.K. starts inherit TEMP and TMP pointing into `data\temp`, so their own temporary files land there
  too; what they write elsewhere is theirs (below).
- What Windows itself records outside the program's folder when any program runs, S.A.K. included (Windows'
  records, not S.A.K.'s files, and not something a portable program can prevent): the Prefetch file, the
  Background Activity Moderator and Application Compatibility entries, the UserAssist and MUICache entries Explorer
  keeps for a program it launched, the Windows Error Reporting record if it crashes (S.A.K.'s own crash dumps go to
  `data\crashes`), and event-log records such as a UAC elevation; plus whatever a feature exists to change on the
  PC (a restored profile, a Wi-Fi profile added, a package installed).
- The TSan row now runs the logger through an in-memory sink (`test_logger_concurrency`); the Windows file sink
  itself is covered by `test_logger` under the normal suite.

### Security round sec2: listeners, hostile remote data, signing and gate pins (2026-11-11)

A parallel round to the one above, on the same owner rulings: items 5 and 6 of the security brief (the network
and IPC listeners; treating the remote side as hostile) and the two items "also inside the digest" (`sign-exe.ps1`,
`requirements-gates.txt`). It was built on its own branch from 5585dca5 and cherry-picked onto this round's tree in
the merge round below. Every finding was re-read in the code at 77a92478 before it was fixed; all were real. Each
fix has a test that went red with the fix taken out and green with it restored.

#### 5. Network and IPC listeners

**iPerf3 server.** It listened on every address the PC had, kept a peer that connected and went
quiet for as long as it liked, and started whether or not its inbound firewall rule was added
(unelevated, `netsh` refuses, and Windows then asked the user whether to let `iperf3.exe` through,
public networks included). Now (`bandwidth_tester.cpp`): `-B <address>` binds it to the one
adapter address chosen in the panel, `--idle-timeout 30` drops a silent peer and goes back to
listening, and a server other PCs can reach starts only after its rule is in place. The rule also
names the bound address (`localip=`). Without the rule the server is not started and the panel
says why: "iPerf3 server not started: Windows Firewall did not add its inbound rule (...). Adding
it needs S.A.K. running as administrator." A loopback server needs no rule (Windows Firewall does
not filter loopback). Tests: `test_bandwidth_tester` (the argv; Windows' own listener table shows
127.0.0.1 alone; with the rule refused, no server and the message).

**LAN Transfer server.** It listened on `QHostAddress::Any`. It now listens on the chosen adapter
address and refuses a wildcard. Test: `test_network_diagnostic_controller` (the listener table
shows 127.0.0.1 alone; Any refused).

**"Listen on" (new UI, small).** Neither server had any choice of interface, so each server row in
the Network Diagnostics panel gains a "Listen on:" list of the connected adapters' IPv4 addresses
(Bandwidth tab, iPerf3 group, before Start Server; LAN Transfer tab, server group, before Listen
Port). Each list starts on the adapter holding the default route and remembers the address that
server was last started on (`data/config/ui_state.ini`, `NetworkDiagnostics/*ServerListenAddress`).
Tests: `test_network_diagnostic_controller` (choices, preference), `test_network_diagnostic_panel`
(default, per-server memory). Screens to retake: Network Diagnostics > Bandwidth, and Network
Diagnostics > LAN Transfer.

**Browser bridge pipe.** The handshake read the first frame against the 64 MiB native-messaging
limit and checked the token, and only then the peer: any same-user process that opened the pipe
held its single instance for the 30 s deadline and could make the server allocate up to 64 MiB.
Now the peer (our own binary, launched by Chrome) is checked the moment it connects, before a byte
is read, and the hello's length prefix is refused above 4 KiB before anything is allocated.
Replies keep the full limit (they may carry screenshots). Tests: `test_browser_bridge_pipe` (a
60 MiB prefix is dropped at once with no allocation of 1 MiB or more; Windows PowerShell as a
foreign peer is dropped at once and the real relay is admitted right after).

#### 6. Treating the remote side as hostile

**Installer downloads.** The internalization engine (installers and `.nupkg`s) and the direct
downloader held each download whole in RAM, up to 4 GiB, to hash it before writing. They now share
`PackageInternalizationEngine::downloadVerifiedFile`: the body streams to a file in the process's
temp folder (`QDir::tempPath()`, the per-run folder the app points TEMP at), then is copied into
place through a `QSaveFile` while it is hashed, so the bytes that land are the bytes that were
checked, and nothing is committed on a mismatch. An installer with no usable checksum is now
refused before it is downloaded rather than after. `runNetworkTransfer` gained a body sink, and
refuses to hold any response that may exceed 512 MiB in memory: a caller that could get one must
stream it. Tests: `test_package_internalization_engine` (64 MiB over loopback with no Qt allocation
of 1 MiB or more, staged in the temp folder and never beside the target; a mismatch leaves
nothing; the cap stops a streamed body), `test_bandwidth_tester` (the in-memory ceiling).

**HFS+ leaf chains.** None of the four leaf walks (extents overflow, catalog listing, catalog
consistency scan, attributes scan) remembered the nodes it had visited, so a leaf linking back
into the chain re-read the same records up to the 200,000-node cap: a listing repeated entries, a
scan counted them again, and the extents load appended them to every fork's extent list. Each walk
now stops at a node reached twice: "HFS+ <tree> leaf chain loops back to node N". Test:
`test_partition_manager_core` (`hfsFileSystemReader_refusesLeafChainLoops`, all four walks).

**zlib.** The APFS decmpfs decoder (inline and ZLIB_RSRC chunks) used `qUncompress`, which grows
its buffer to whatever the stream holds, and compared the size afterwards. The same shape was in
the HFS+ decmpfs chunk decoder and the PST 4K block reader. All three now use one
`inflateZlibExactly` that inflates into the declared size plus one byte and stops there. Tests:
`test_bounded_inflate`, `test_partition_manager_core` (APFS and HFS+ bombs), `test_pst_parser`
(a 32 MiB bomb declaring 4 KiB: no allocation of 1 MiB or more).

**APFS extended attributes.** A B-tree node's table entries were bounds-checked one by one but
never against each other, so many entries could point at one record: a 1 MiB leaf of 100,000
entries naming one 64 KiB attribute value had the scan hold 100,000 copies (gigabytes). And two
records for one attribute both survived, with the decmpfs one (the file's content) decided by scan
order. Now a node whose entries overlap is structurally invalid, and a second record for one
(object, name) is refused. Test: `test_partition_manager_core`
(`apfsFileSystemReader_refusesAliasedOrRepeatedXattrs`, both on writer-made images patched and
re-checksummed).

#### Also inside the digest

**sign-exe.ps1.** It accepted any valid signature on the Artifact Signing dlib, which signtool runs
with signing rights, and any valid signature on the exe it had just signed. Now every DLL in the
dlib's folder must be signed by Microsoft (the client's own DLLs are "Microsoft Corporation", the
VC runtime it carries "Microsoft Windows"), and the signed exe must be signed by the release
publisher, `$SakPublisherSubject` in `authenticode_signer.ps1` (the publisher
`verify_authenticode_signatures.ps1` requires of every packaged binary; since fix round 6 the
certificate's full subject), and timestamped. Test: `test_sign_exe_signers` (release-tooling): the
checks on real signed files, and `sign-exe.ps1` itself run in a sandbox with a stand-in `az`,
stopping at a Chocolatey-signed dlib.

**requirements-gates.txt.** Every package pip installs from it, the three tools and the twelve they
pull in, is pinned to one version and to the SHA-256 of every file PyPI publishes for it, so pip
runs in hash-checking mode. Proved on testpc2 in a fresh venv: installs and runs clang-format
23.1.3, lizard 1.24.3 and pre-commit 4.7.0; a wrong hash and an unlisted dependency are both
refused. The CI action that reads the clang-format pin parsed `clang-format==(.+)$`, which the new
line continuation would have broken (" \" captured with the version); it now reads the version
only.

#### Proof (testpc2, W:\sak at the sec2 tree)

- Build: Visual Studio 2022 / Qt 6.12.0, Release, BUILD EXIT 0, 293 executables.
- Targeted tests (console session, standard-user token): 15/15 green.
- Drills: 26 guards, each broken alone, red, restored byte for byte, rebuilt, green: 23 C++
  (zlib x4, HFS+ walks x4, APFS x2, downloads x4, pipe x2, servers and panel x7) and 3 PowerShell
  (sign-exe). One first attempt (iPerf3 `-B` removed) did not compile, so its green proved
  nothing; it was rewritten to compile and went red.
- T2 labels (product, release-tooling, tooling, cert), `-j 6`: 323 of 324 passed;
  `test_partition_manager_rig_pc_target` failed for testpc2's own state, not this change: the
  final certification left `C:\SAKCert\disposable-machine.json` there, so the rig script passes
  its disposable-machine check and stops at its administrator check, where the test expects the
  "runs only in a VirtualBox" refusal. sec2 changes none of the scripts involved.
- clang-tidy naming gate, both passes (LLVM 23.1.3): non-core 155/155 TUs clean; core 171/171
  healthy, 15 ratcheted TUs clean.
- ci.yml static gates, whole tree: all pass (hygiene, registration, qrc, PowerShell syntax,
  clang-format, lizard, ASCII, secret regex, licenses, blocking, GUI tokens / magic numbers /
  stylesheet literals, magic numbers, dialog buttons, logged message boxes, error-message
  uniqueness, build-system lint).

#### Residual risks

- Before the merge, `QDir::tempPath()` was the user's %TEMP%, so a partial download was staged
  there. Resolved in the merge round (follow-up c): it is the app's per-run folder.
- The offline deployment build kept its work folders in the chosen output folder
  (`<output>\_work`, `<output>\_sak_temp_XXXXXX`). Resolved in the merge round (follow-up b).
- iPerf3 and the LAN server bind IPv4 adapter addresses only (the list offers no IPv6).
- The LAN transfer server still adds no firewall rule of its own; bound to one address, Windows
  asks about it as before.
- An oversized embedded APFS extended attribute is not refused; the memory it takes is now linear
  in its size (no aliasing).
- https download callers are proven at the shared helper (`downloadVerifiedFile`), not each caller:
  the tests have no TLS loopback server.
- iperf3's own handling of a hostile client is upstream's; the idle limit and the bind narrow who
  can reach it and for how long.
- The exe timestamp check moved into `authenticode_signer.ps1` unchanged; no validly signed file
  without a timestamp was at hand to drill it.

### Release signing isolation and workflow pinning (2026-11-11)

From the security audit of a brief forwarded by the owner, who ruled that signing moves to OIDC.

- `release.yml` is four jobs. **build** (read-only token, no secrets, no environment, `persist-credentials: false`)
  does everything up to the signing catalog, including the filesystem tool check before signing, with no GitHub
  Actions cache: the toolchain action's new `cache: 'false'` turns off the pip, Qt, vcpkg and pinned-download caches,
  so nothing another workflow wrote reaches what ships. It hands on the unsigned package (one zip, which keeps its
  empty and dot-named folders, such as `tools/chocolatey/.chocolatey`, that a folder artifact drops) and the release
  check tools, for one day. **sign** runs in the `release` environment with `id-token: write` only and no checkout:
  download-artifact, an unpack with .NET's own ZipFile, azure/login (OIDC, `allow-no-subscriptions`), the signing
  action with `cache-dependencies: false` and `exclude-environment-credential: true`, an inline check that every
  catalog file is Valid, signed by the release publisher (exactly, since fix round 6) and timestamped, and the
  signed zip handed on for one day. The
  pins of azure/login and the signing action are win-app-migrator's. **verify** (read-only, no environment) re-pins
  the packaged filesystem tools between the application's own check before and after, verifies Authenticode, runs
  the signed readiness gate from a build/Release laid out from the signed package, and builds the archive and
  SHA256SUMS. **publish** (tags only, `contents: write`, not in the environment) re-checks the uploaded zips, the
  binaries' signatures and every SHA256SUMS line, then creates the release. The repository does not attest, so
  neither does this. A tag that disagrees with VERSION is refused before anything is built.
- The `release` environment exists and admits `v*` tags only. AZURE_CLIENT_ID and AZURE_TENANT_ID stay repository
  secrets (they are IDs, and secrets cannot be read to copy them). AZURE_CLIENT_SECRET is no longer referenced; OIDC signed
  v0.9.3, and on 2026-11-15, with the owner's OK, the secret was deleted from both places it lived: the GitHub
  repository secret and the client secret of the Azure signing app. The app now signs in by its federated
  credential alone. Azure must hold a federated credential for
  `repo:RandyNorthrup/S.A.K.-Utility:environment:release` on the signing app registration; nothing here can see it.
- A pre-release tag (one with a hyphen, such as `v0.9.3-rc.1`) runs build, sign and verify and stops before
  publish: that is the dry run of signing now that the environment refuses a manual run from a branch. A manual
  run from a branch builds and checks the unsigned package and skips the signing job.
- Elsewhere: `persist-credentials: false` on every checkout in ci, nightly and secret-scan; the TruffleHog action
  pinned to the 3.99.7 image by tag and digest (it ran `latest`); gitleaks in secret-scan checked against a pinned
  SHA-256 rather than the same release's checksums file; OpenCppCoverage installed as 0.9.9; Python as 3.14.10
  rather than "3.14"; and expressions moved out of `run:` blocks into `env:` (the version in release, the shard
  numbers and job results in ci). The old single job's unused `id-token: write` is gone with it.

### Merge round: the security rounds, the workflow hardening and the operation fixes on one tree (2026-11-12)

On lane2 at 8e33392b (the security round above, gate green), in this order: sec2's seven commits and the workflow
hardening's five, cherry-picked; the follow-ups below, each with a test that fails without it, drilled red with the
fix broken in the source and green with every byte restored; then opsfix's branch, merged; then one gate.

**Cherry-picks.** sec2 (a991c37e, 7d43b936, 3eb68a6d, 8bdfea89, 6fa760d2, 567354ed, 5c85add1) and gh-hardening
(5f776451, a2fc5a43, 0adf96cc, 10040c24, acff82a8). Git merged every file the brief expected to conflict
(`CMakeLists.txt`, `tests/CMakeLists.txt`, `tests/README.md`, `test_partition_manager_core.cpp`, and
`.github/actions/windows-build-env/action.yml`, where sec2's clang-format pin regex for the hashed requirements file
and the hardening's tool pins both stand) without a conflict; the one conflict was this file, where both rounds
added a section at the same place: both are kept, the security round first. sec2's notes are folded into the sec2
section above and the CHANGELOG, and `docs/security-sec2-notes.md` is gone (it said nothing they do not). The merged
tree built (0 errors, 0 warnings) and passed T2, 330 of 330, before any follow-up.

| Follow-up | Fix | Test | Drill (red, then green) |
| --- | --- | --- | --- |
| a. sec2's four `removeRecursively` tree deletes | `sak::no_follow::removeTree` in `OfflineDeploymentWorker::removeOwnedWorkDir` and in the internalization engine's work-folder reset and its `_rels` and `package` cleanup. | `removeOwnedWorkDir_neverFollowsAJunctionInside`, `cleanNugetArtifacts_neverFollowsAJunction` (`_rels` itself a junction, and one inside `package`), `resetWorkFolder_neverFollowsAJunction`: a canary behind each junction survives. | `a-offline-work-removetree`, `a-engine-reset-removetree`, `a-engine-rels-removetree`, `a-engine-package-removetree` |
| b. Offline Deployment's work folders (owner: no work file outside the app's folder) | A bundle's and a direct download's work folders are new ones in the run folder (`newWorkDirPath`, under `QDir::tempPath()`), not `<output>\_work` or `<output>\_sak_temp_*`. Before either starts, when no installer's size is known yet, the drive holding the run folder needs 1 GiB free; then each download whose server declares its size (Content-Length) is checked before its body is taken, for that size, twice when its copy into place lands on the same drive, plus 64 MiB (`downloadWorkBytes`, asked through the transfer's new `on_size_declared`). Either refusal reads: "Not enough free space for the work files: S.A.K. keeps them in its own folder (...), and that drive has ... free; at least 1.00 GB is needed. Free some space on the drive S.A.K. runs from, or run it from a larger one." An installer taken from inside a package is placed by a no-follow copy that is read back (`placeVerifiedCopy`); a downloaded one was already hashed as it was copied into place. | `newWorkDirPath_isANewFolderInTheRunFolder`; `bundle_refusesWhenTheRunFolderIsShortOfSpace` and `directDownload_refusesWhenTheRunFolderIsShortOfSpace` (the refusal names the run folder, not the output, and nothing is made in either); `placeVerifiedCopy_keepsOnlyACopyThatReadsBack`; `downloadVerifiedFile_needsRoomForItsDeclaredSize` (a stand-in for the free space: one byte short of the need is refused before the body is taken, nothing left at the target or staged; exactly the need downloads) | `b-bundle-work-in-run-folder(-2)`, `b-space-check-shared`, `b-bundle-runs-the-check`, `b-direct-runs-the-check`, `b-work-dir-root`, `b-placed-copy-verified-2` (the first version of that drill did not compile, so it proved nothing and was rewritten), `b-size-declared-hookup`, `b-download-checks-declared-size`, `b-download-second-copy`, `b-download-margin` |
| c. Downloads stage in `data\temp\run-*` | Nothing new to fix: the test runs the app's own startup step (`app_paths::establishSessionTempDirectory`), so it proves Qt reads the TEMP the app set and the partial file is in the run folder while the download runs. | `downloadVerifiedFile_stagesInTheRunFolderTheAppSetsAtStartup` | `c-run-folder-temp` (TEMP and TMP not set), `c-download-staging-dir` (staged beside the target) |
| d. `test_partition_manager_rig_pc_target` on an approved PC | The rows script takes `-ApprovalPath` (same default); the test names a missing file of its own (the refusal on any machine) and one naming another machine (refused for that, so the file named is the one read). The approval on testpc2 is left alone. | the test itself | `d-rig-approval-path` |
| f. The Defender guard in CI | The nightly T4 job builds the program too and runs `test_defender_clean` over `tests`, `scripts` and `build\Release` in its own step, excluded from its ctest step. Where Defender is not running the step writes a warning into the job summary and passes with `-AllowMissingDefender`; `test_defender_clean.ps1` now also fails where Defender's service or antivirus is off, not only where its scanner is missing. Whether a hosted runner has Defender running is not known yet: it shows on the first nightly. | `test_defender_clean_status` (tooling, T2): with `Get-MpComputerStatus` answering "off", the scan fails, or passes saying NOTHING WAS SCANNED only when allowed | `f-defender-not-running` |
| i. Must-run-elevated | `ci.yml` runs `test_raw_partition_write` whole and `test_process_runner::runPowerShell_longScriptRunsAndKeepsItsExitCode` elevated in their shard, reads every case's PASS line, and uploads the proof; the T2 result job requires it, as for `test_fat_volumes` and the real-helper test. | On testpc1 with the b38 package and its test programs, the workflow's own step bodies (taken from `ci.yml` unchanged, run in Windows PowerShell 5.1 there): FAT 10/10, raw writes 16/16, the long-script case 3/3; the result job's check then printed OK for the three, and a problem only for the real-helper test, which that run did not plan. | The same check with the Restore Image PASS line deleted from the proof: "test_raw_partition_write: no PASS for RawPartitionWriteTests::restoreImageThroughTheGeneratedScript()" |

**Sweep for work files beside a chosen destination.** Fixed: Offline Deployment (above). Found and left, being the
output itself under construction rather than work files, each published only when complete: `QSaveFile`'s
temporary sibling (the verified download, the manifest, the AI store's atomic writes), `no_follow::StagedFile`'s
`.sakpart` (backups and restores), and the Windows-via-UUP converter's `<iso>.partial` beside the chosen ISO (its
workspace is already in the app's data folder). The disk benchmark and stress test write their test files to the
drive under test by design. Everything else temporary uses `QDir::tempPath()` or `QDir::temp()`, the run folder.

**Residual 5 (the C# DLL is not byte-for-byte repeatable).** The release workflow is consistent: its build job
builds `sak_utility` (with the helper and `sak_script_types.dll`, whose pin `cmake/script_types_pin.cmake` writes
from the DLL that build made) and the probe certifier the signed readiness gate drives in one `cmake --build`, stages
the package from that same `build\Release`, and builds `sak_filesystem_manifest_check` on its own, which compiles
only the filesystem tool manifest code (no program integrity, no DLL pin) and checks the repository's own manifest.
After signing, the DLL's bytes change and the same-signer rule accepts it. Only a person mixing builds (newer test
programs on an older package) hits the mismatch; AGENTS.md now says so.

**opsfix (h).** Merged at e5664dc2, its 20 commits since f39224a7, as 34ab4a62. One file conflicted,
`test_partition_manager_core.cpp`, six hunks, each kept both sides: the slot list (this round's corpus tests and
opsfix's Resize tests), the corpus (this round's coverage inputs and opsfix's writer-names payloads, both appended),
the generated-script checker (both counters, a summary line printing " ORDERED n STORAGE-VERBOSE n", and opsfix's
writer stand-in checker after it), and the guard's assertions (neither count may be 0). Everything else merged
without a conflict; opsfix's Windows Format already set this round's Windows data type back before its take. The
merged tree built clean and passed T2, 331 of 331.

**Hide on the shared removal (g).** Hide's own loop over the access paths is gone: it runs
`PartitionScriptBuilder::removePartitionAccessPathsScript`, the function a non-Windows Format runs before it takes
the partition, then hides and reads the result back as opsfix wrote it. Tests: opsfix's
`generatedScripts_hideRemovesThePathsFirstAndUnhideGivesALetter` (the whole Hide and Unhide scripts in Windows
PowerShell 5.1 against stand-ins) and the Hide text check, which now requires the shared function's text before
`-IsHidden $true`. Drill: `g-hide-uses-shared-removal`.

**opsfix's open items (j, k, l).**
- j. clang-tidy's naming check found 24 camelCase parameters and local constants on lines opsfix wrote in
  `partition_script_builder.cpp` and `partition_safety_validator.cpp` (opsfix counted 25). Each is renamed with its
  uses, by the check's own fixes for those declarations only: the two files go from 216 findings after the merge to
  192, below the 208 before it. `filesystemToolCallScriptWithArgsExpression`, left without a caller when opsfix
  removed the non-Windows Create builders and reported unused by clang (which fails the tidy gate), is removed.
- k. The ext VM gate and the physical cross-file-system validation read only `e2fsck`'s exit code. The shared
  storage helper gains `Get-SakE2fsckOutputProblem` ("likely to be corrupt", "physical size of the device", or
  "Abort? no" is a failure, opsfix's F11 rule) and `Assert-SakE2fsckPassed`, and all ten `e2fsck` runs in the two
  scripts go through it. Test: `test_partition_manager_storage_helpers` (the operation proof's output, each line
  alone, a clean run, and every call in both scripts). Drills: `k-e2fsck-corrupt-line`, `k-e2fsck-physical-size`,
  `k-e2fsck-abort-no`, `k-ext-gate-reads-output`, `k-physical-reads-output`.
- l. In practice the assistant could not run any backup-first operation: Move and Allocate Free Space (the only two
  in its list; Change Cluster Size, Serial, Primary/Logical and Dynamic to Basic are not) were refused by the safety
  validator with "requires an off-volume backup directory" even when the model named one, because only Partition
  Manager's queue binds the backup folder's volume (`backup_volume_guid`, an app-owned field the model may not send)
  and checks it again before Apply. Not a weaker run, a refusal with a misleading reason. `assistantPartitionOperation`
  now refuses all six first: "Move Partition copies the volume's files to a backup folder first, and S.A.K. checks
  that folder's drive only when the person queues the operation in Partition Manager, so the assistant does not run
  it. Ask the person to queue it in Partition Manager.", and the tool's payload description says so.
  `overwrite_confirmed` matters only to Create Image's existing-file check, not an assistant operation. Test:
  `assistantRefusesTheBackupOperationsPlainly`. Drills: `l-assistant-backup-refusal`, `l-assistant-description`.

**Screens to retake.** Network Diagnostics > Bandwidth (iPerf3's "Listen on" list, the refusal when Windows
Firewall did not add the rule: "iPerf3 server not started: Windows Firewall did not add its inbound rule (...).
Adding it needs S.A.K. running as administrator.", and a silent peer dropped after 30 s); Network Diagnostics >
LAN Transfer ("Listen on"); the About tab (its Testing item's sentence on Apple's own tools); Offline Deployment's
two new refusals ("Not enough free space for the work files: ...", and "Nothing was started: S.A.K. keeps the work
files in its own folder (...), and could not tell how much free space that drive has."); and the
assistant's new refusal of the backup-first operations (j, k, l above), which shows in its chat.

**Residuals recorded, not fixed.** "Listen on" lists IPv4 addresses only; the LAN server adds no firewall rule of
its own; an oversized embedded APFS extended attribute is not refused (its memory is now linear in its size); https
download callers are proven at the shared helper, not each caller (no TLS loopback in the tests); whether a hosted
runner has Defender running shows on the first nightly.

**Gate.** One run, alone on the PC, on 1af44e9c: full build, 0 errors and 0 compiler warnings; T2 labels at -j 6, 331 of
331; cert-tooling 6 of 6; tooling-extended 17 of 17 (test_defender_clean among them); both clang-tidy passes,
non-core 155 of 155 TUs clean, core 174 of 174 healthy with 5,291 measured findings (5,304 before the merge round)
and 21 ratcheted clean; every ci.yml static gate, 18 of 18; the hooks on every commit; the pre-push secret scan.
The first attempt stopped at clang-tidy's core pass: "missing field 'helper_operation' initializer" in the
designated initializer opsfix's read-only check route builds in partition_manager_controller.cpp (a compile
diagnostic MSVC does not give); the fields are named (1af44e9c) and the whole gate ran again.

### After the merge round: T2's bootsect.exe, the nightly's stale mutants, the volsnap settle, and opsproof's final run (2026-11-12)

On lane2 after 9170b149 (the merge round above), from GitHub's first runs of the merged tree, the operation proof's
crash investigation, and opsproof's final run on 9170b149 (F18's script half, F27 to F32). Each fix has a test that
fails without it, drilled red with the fix broken in the source and green with every byte restored. After the
drills, lizard's length and complexity limits moved six tests' new parts into tests of their own
(`fileSystemTools_hfsReadOnlyCheckIsStaged`, `scriptBuilder_hideOnMbrUsesTheTypeByte`,
`generatedScripts_mbrHideAndUnhideUseTheTypeByte`, `generatedScripts_logicalToPrimaryCountsDataPartitionsOnly`,
`generatedScripts_wipeFreeSpaceRemovesCipherFolderWithoutFollowingLinks`, and helpers for the resize cases, the
capture-failure runner and the HFS+ raw test) and split the resize-as-data functions in two; the assertions are the
ones drilled.

**T2: "calls bootsect.exe, which Windows PowerShell 5.1 does not have".** The generated-script guard
(`generatedScripts_callTheirOwnFunctionsWithDeclaredParameters`) asked the machine it ran on whether a native tool
exists, and GitHub's Windows Server runner has no `bootsect.exe`. It now asks Windows PowerShell 5.1 about cmdlets,
functions and aliases only, and `kClientSystem32Tools`, a committed list of 16 inbox System32 tools found on this
project's Windows 11 Pro PCs, about native tools; a tool not on the list is a finding wherever the guard runs (test:
`generatedScripts_commandGuardAsksTheListNotTheHost`; drill `gh-guard-host-independent`). The product: every route
that runs `bootsect.exe` checks it exists first and refuses plainly, "This Windows has no bootsect.exe (...), which
... needs, so nothing was changed": the running Windows' BIOS boot repair (which now runs the checked path), an
attached disk's BIOS repair, and Migrate OS to an MBR disk (`Assert-SakBootsectPresent`). Test:
`generatedScripts_biosRoutesRefuseWithoutBootsect`, all three in Windows PowerShell 5.1 with `bootsect.exe` absent
and stand-ins that would show a disk touched. Drills: `gh-bios-repair-checks-bootsect`, `gh-target-boot-assert`,
`gh-migrate-checks-bootsect`, `gh-attached-checks-bootsect`.

**Nightly T4: four mutation-catalog find-strings matched nothing.** Each is re-pointed at the code that now does
its job, and each was run as its catalog states it:

| Mutant | Re-pointed at | Killed by |
| --- | --- | --- |
| `partition_manager_controller.json` batch-preview-ignores-projected-inventory | the queue's preview line, now followed by `appendQueuedBackupBlocker` (opsfix) | `queueChecksEachOperationAgainstTheLayoutBeforeIt` (new): Delete All Partitions then Initialize Disk, which only the projected layout allows. Re-pointed alone it survived: opsfix's batch test now creates NTFS, which the scan's layout allows too. |
| `pst_block_decoder.json` 4k-exact-size-check-inverted | `inflateZlibExactly`'s size comparison (`bounded_inflate.cpp`, since sec2) | `unicode4kCompressedBlockInflates`, `unicode4kDecompressSizeMismatchFailsClosed` |
| `pst_block_decoder.json` 4k-exact-size-check-disabled | the same comparison | `unicode4kDecompressSizeMismatchFailsClosed` |
| `pst_block_decoder.json` 4k-decompress-failure-isEmpty-masked | inflate's own result (`(result < 0 && result > 0) || ...`, so the variable stays used and the mutant compiles; the first version, the condition deleted, did not compile). Equivalent under qUncompress, not now: a stream that inflates to exactly the declared length with a broken adler32 would be accepted. | `unicode4kCorruptChecksumFailsClosed` (new) |

Each was run as its catalog states it (built, its suite through `run_ctest_no_dialogs.ps1`): all four killed.
`run_all_mutation_catalogs.py --validate`: PASS, 61 catalogs. AGENTS.md: re-point a stale mutant, never delete it.

**The volsnap settle.** The operation proof's crash investigation (2026-11-12; its report is outside the repository)
found that on Windows 11 26100 removing a whole disk within seconds of an online scan (`chkdsk /scan`,
`Repair-Volume -Scan`) can leave a volsnap timer queued in a freed volume device object: five bugchecks across
testpc1, testpc2 and the VM. A scan-then-detach loop crashed testpc2 in its second round; with 10 s between the scan
and the detach, 24 rounds under the same load did not. After every online scan S.A.K. runs, the script now says
"Letting Windows finish with the volume before reporting the result (a drive removed right after a scan can crash
Windows)." and waits `kVolumeScanSettleSeconds` (15) before it goes on or reports the result: Check File System
(Repair-Volume for NTFS and ReFS, chkdsk without /f for FAT32 and exFAT), Scan File Systems (after each volume), the
closing scans of Defragment and of Allocate Free Space, Change Cluster Size, Move, Primary/Logical, Serial and
Dynamic to Basic, and Check Disk Errors. Check File System's result on a drive that can be unplugged (Windows calls
it removable, or it is on USB, SD, MMC or 1394) ends with "Wait a few seconds after this finishes before unplugging
the drive."; a drive inside the PC gets no such line. The settle runs in a finally around the scan
(`volumeScanSettledStatement`), passed or thrown, and a scan that threw then stops its script with its own words
(the coordinator's call the same day: a person who reads "failed" is as likely to pull the drive at once; the first
commit, 70b478cf, waited on the success path only).

| Test | What it proves |
| --- | --- |
| `generatedScripts_volumeScanSettlesBeforeDone` | The whole Check File System script in Windows PowerShell 5.1, NTFS and FAT32 passing, NTFS and exFAT throwing: the scan, its End marker, the message, `Start-Sleep -Seconds 15`, then the result in that order; a throw surfaces with its own words after the wait, and the script goes no further. |
| `generatedScripts_everyOnlineScanSettles` | Every script the corpus builds: each Repair-Volume -Scan or chkdsk call sits between volume-scan markers, Begin and End pair up, the Begin marker opens the settle's try, and its finally, right after the End marker, is the settle. Check File System and Allocate Free Space must be among the scripts with scans. |
| `buildScanVolumeScript_isReadOnly` | Check Disk Errors: the scan in the settle's try, the settle in its finally, before the result line. |
| `checkFileSystemSaysToWaitBeforeUnplugging` | The result's line for USB and for a removable SATA drive, none for NVMe. |

Drills, each red then green with every byte restored: `vs-settle-removed-from-scan-line` (both new core tests),
`vs-settle-removed-at-allocate-site` (the corpus guard alone names Allocate Free Space), `vs-settle-before-the-scan`
(both), `vs-settle-one-second` (the runtime test and Check Disk Errors' test),
`vs-settle-removed-from-check-disk-errors`, `vs-panel-note-never-added`, `vs-panel-note-for-every-drive` (NVMe got
the line), `vs-panel-usb-not-unpluggable`.

**F27: every ext Resize on GPT failed, with a false message.** Opsproof's final run on 9170b149: "Windows did
not give the partition its type back ... This operation is only supported on data partitions", the partition
still Linux-typed and its old size. `Invoke-SakResizeAsDataPartition` (opsfix 39759560) set GPT's
no-default-letter attribute before the basic-data type, and Windows sets that attribute on a data partition only
(StorageWMI 42011); its finally repeated the error and called it a type that did not come back. Now (opsproof's
patch, taken as written): the data type first, then the attribute; on the way back the attribute while the
partition still has the data type, then its own type; and "did not give the partition its type back" only when
the type read back really differs (otherwise the resize's own failure, or that the attributes could not be set
back). The unit test's stand-in had taken the attribute on any type, so it proved nothing about this: a stand-in
proves only what it models. It now refuses the attribute on a GPT partition that is not basic data, and a new
case (an access path Windows will not remove, on MBR) shows the message is not claimed when the type is back.
`PartitionScriptBuilder::resizeAsDataPartitionFunctionScript` is public so that Windows itself can be asked:
`test_raw_partition_write::resizeAsDataGivesAnExtPartitionItsTypeBack` (elevated, must-run in CI) makes a
Linux-typed GPT partition on a VHDX as S.A.K.'s ext Format leaves one (no letter, the attribute set), grows it
through the app's own function and reads back its type, attributes, letters and size, then asks for more than the
disk holds and reads back the same, with Windows' own reason and not the false message.
On testpc1 (elevated, the test program beside the merged package): red with the function as it was on
9170b149, with opsproof's own words ("RESULT THREW Windows did not give the partition its type back
({0fc63daf-8483-4772-8e79-3d69d8477de4}): This operation is only supported on data partitions."), green after.
Windows reads a Linux-typed partition's attributes its own way (the no-default-letter attribute set before the
type change reads False, and the partition reads hidden), so the test compares the partition with what Windows
read before the resize, not with a fixed line; the first green run on testpc1 showed that. Core drills:
`f27-attribute-before-type`, `f27-restore-type-before-attribute` (red recorded; the round was stopped during its
green build to take F29-F32, with the file restored byte for byte and rebuilt green before every later run),
`f27-type-back-message`.

**F28: Check Non-Windows File System failed on every healthy HFS+ volume.** Opsproof's final run on 9170b149:
"fsck_hfs -n -f //?/GLOBALROOT/Device/Harddisk4/Partition2 ... Device is not a block device ... exit code 8".
Since F25 the read-only check runs in the helper through the generated script, and the staging that repair and
format use was not applied to it; fsck_hfs opens a block device or a file only. Now (opsproof's patch, with the
long-task timeout added): the check reads the partition into a sparse image in the run folder (TEMP, which S.A.K.
sets to it), runs `fsck_hfs -n -f` on the image through `Invoke-SakCheckedHfsTool` (only exit 0 passes), removes
the image, and writes nothing back. A run folder on a FAT32 or exFAT drive is refused before anything is read,
in the same words as repair and format, which now name the check too ("S.A.K. stages HFS+ format, check, repair
and file changes as an image of the partition in its own data folder ... Run S.A.K. from an NTFS-formatted
drive"). `runReadOnlyCheckThroughHelper` hands the helper the operation, and that operation builds the staged
check; the run's output and failure reach the result in their own words
(`test_partition_manager_controller::hfsReadOnlyCheckRunsTheStagedScript`). The script: the F28 assertions in
`fileSystemTools_sayWhenTheyCouldNotOpenThePartition` (staged, `-n -f` on the image, no write-back, the image in
the run folder and removed, the drive checked first) and `hfsStaging_everyCallerRunsTheStagingFunction` (the check
among the callers). Windows itself: `test_raw_partition_write::hfsReadOnlyCheckStagesAndWritesNothing`
(elevated, must-run in CI): an HFS+ partition the app's own Format made on a GPT VHDX, checked through the app's
own script; healthy passes, a damaged volume header (file count and free-block count) fails, the partition's
SHA-256 is the same after each check, no image is left, and with the run folder on a FAT32 volume the check
refuses in those words and makes no image.
On testpc1: red with the check unstaged, as on 9170b149 ("Device is not a block device", "Filesystem tool exit
code: 8" on the healthy volume), green after. Core drills: `f28-check-not-staged` (core and controller tests),
`f28-check-writes-back`.

**F18's script half: Convert logical to primary always stopped at Apply.** Opsproof's final run on 9170b149:
"Primary/logical conversion requires a single data partition on the disk", before any change. fix9 taught the safety
validator that the extended container Windows lists beside a logical partition is not a data partition; the script's
own count, `@(Get-Partition -DiskNumber N)`, still included it (since 4500612f8). The two now share one rule in
`partition_manager_types`: `isExtendedPartitionContainer` (the validator, on the scan's Type) and
`dataPartitionsOnlyPowerShell` (the script, on the disk's Type at Apply), from one constant and the same test. Test:
`scriptBuilder_buildsOfflineMoveAndMetadataScripts` runs the generated script's own two counting lines in Windows
PowerShell 5.1 against a stand-in Get-Partition (a logical partition with its extended container passes, one primary
passes, two logical partitions in one container are refused); the validator's logical-with-container case already
ran. Drills: `f18-script-counts-extended`, `f18-shared-rule` (the shared constant broken: the validator's test and
the script's both failed).

**F29: a capture whose snapshot Windows aborted got only DISM's words.** Opsproof's VM final run: with the shadow
storage at its minimum, volsnap aborted the Image-route capture snapshot (event 36, "shadow copy storage could
not grow due to a user imposed limit") and DISM exited 3 ("The system cannot find the path specified"), not 433,
so `Get-SakCaptureFailureMessage` (opsfix e142bd5b) said nothing of the snapshot. Opsproof's patch, as written:
433 or 3, still only with a volsnap 33 or 36 for that volume since the capture began; exit 2 still gets nothing.
Test: `test_partition_os_migration::imageCaptureFailureSaysWhatStoppedIt` gains the ABORTED case (exit 3 with a
volsnap 36). Drill: `f29-exit-3`. The VM's rerun on the settle build (26e12127) still failed F29: Windows
aborted the snapshot (volsnap 36 at 18:34:58) before the capture began (DISM's error at 18:35:08; the shadow
storage filled while the target was being formatted), and the catch read volsnap's events and dism.log from the
capture's start, so the only event was dropped. Opsproof's fix19, as written: `Open-SakSnapshots` records
`$script:sakSnapshotTaken` just before the snapshot is created, and the catch reads from then, falling back to the
capture's start. Test: `imageCaptureFailureReadsFromTheSnapshot` checks the script reads from the snapshot's time.
Drills: `f29b-events-from-capture-start`, `f29b-snapshot-time-not-recorded`.

**F30 (serious): Hide on an MBR disk hid every partition on it.** Opsproof on testpc2 with a two-partition MBR VHDX:
Set-Partition -IsHidden and -NoDefaultDriveLetter are the whole disk's attributes on MBR, so Hide of one partition
hid all of them and took all their letters. Now (opsproof's patch, with the refusal moved before anything changes):
on MBR one partition is hidden by its type's hidden form (01, 04, 06, 07, 0B, 0C, 0E become 11, 14, 16, 17, 1B, 1C,
1E) and shown by its own; a type with no hidden form is refused before its paths are touched, "S.A.K. hides an MBR
partition by its type, and type 83 has no hidden form, so nothing was changed"; GPT is unchanged. Tests:
`generatedScripts_hideRemovesThePathsFirstAndUnhideGivesALetter` (the stand-ins now have a disk style and an MBR
type: MBR Hide sets 17 after the paths go and never -IsHidden, MBR Unhide sets 07 and gives a letter, an 83
partition is refused with nothing removed) and, against Windows itself,
`test_raw_partition_write::hideOnMbrHidesOnlyThatPartition` (the app's own Hide and Unhide of partition 1 of a
two-partition MBR VHDX: partition 1 hidden with no letter and type 17 while partition 2 keeps its letter and stays
visible; Unhide gives partition 1 type 07 and a letter back). On testpc1: red with Hide by the attribute, as on
9170b149 (after Hide of partition 1: "P1 True - 07" and "P2 True - 07", partition 2 hidden and its letter gone, as
on testpc2), green after. The whole elevated suite on testpc1 with the final program: 19 of 19. Core drills:
`f30-hide-by-attribute-on-mbr`, `f30-unhide-by-attribute-on-mbr`, `f30-unsupported-type-not-refused`.

**F31: Merge took the free space after the source too.** Owner's decision through the coordinator: fix it. Merge
grew the target to its supported maximum, so two 256 MiB partitions on a 1 GB disk became 1008 MiB. It now ends
where the source ended: `$mergedSize = source offset + source size - target offset`, read before the source is
removed (opsproof's patch). Test: `scriptBuilder_buildsMergeScript` (the resize to $mergedSize, never SizeMax, the
size taken before the removal). Drill: `f31-merge-grows-to-max`.

**F32: Wipe Free Space left cipher's EFSTMPWP folder at the volume root.** Opsproof's patch removed it with
`Remove-Item -Recurse -Force`, which in Windows PowerShell 5.1 goes through a junction and deletes what is behind
it; that was not taken. The folder goes only when this run made it and cipher exited 0, through the script's own
no-follow removal (`Remove-SakTreeNoFollow`: a junction or link, or the folder itself being one, is removed as the
link), and a failure to remove it is a warning, since the free space was wiped. Tests:
`stopCleanup_scriptsMarkWhatTheyMakeAndUnmake` (the removal after cipher, only for a folder this run made, through
the no-follow function, no -Recurse anywhere) and the function itself in Windows PowerShell 5.1 on a folder holding
a read-only file and a junction to a folder with a canary, then on a folder that is itself a junction: the tree
goes, the canary stays. Drills: `f32-removal-follows-links` (the canary behind the junction was deleted),
`f32-remove-item-recurse`.

**The settle in the certification tooling, and on the failure path.** The readback harness (`Test-RbVolumeHealth`
in `scripts/partition_manager_readback.ps1`) runs Repair-Volume -Scan and `chkdsk /scan`, and the rows then detach
their VHDX: the pattern of crashes 3 and 4, and very likely the VM's 0x139s during earlier certification runs. The
coordinator's call: wherever scripts/ runs an online scan and then takes a volume or disk down, wait 15 s first,
through one shared helper. `Wait-RbVolumeScanSettle` (the readback) logs "Letting Windows finish with the volume
before going on (15 s; a disk removed right after a scan can crash Windows)" and waits; `Test-RbVolumeHealth`'s two
scans run in a try whose finally calls it, and the certification rig's boot-facts job, which runs Repair-Volume -Scan
inside a throwaway VM that is then powered off and its disk detached, does the same with the function's text copied
from the readback (`Get-RigReadbackFunctionText`), not a second definition. Those are the only online scans in
scripts/. `test_partition_manager_scan_settle` (cert-tooling, pwsh and Windows PowerShell 5.1) reads every script in
scripts/: each online scan, as code or as a job's text, sits in a try whose finally calls `Wait-RbVolumeScanSettle`,
with no take-down (Dismount-DiskImage, -IsOffline $true, mountvol, a VirtualBox detach or controlvm, Remove-
PartitionAccessPath) between the scan and that finally; then it runs the readback's scan against stand-ins, passing
(scan, chkdsk, the wait, then the dirty bit) and throwing (the wait, then the same error), and runs the rig's copy of
the wait on its own. In the product, the same call put the settle in a finally around every online scan (above).
Drills, each red then green with every byte restored: `pf-settle-success-only` (the product's
wait after the scan, not in a finally: the runtime test's throwing routes, the corpus guard and Check Disk Errors'
test), `pf-settle-swallows-the-error` (a catch in the settle's try: the scan's error no longer stopped the script),
`h-readback-no-settle`, `h-readback-settle-success-only`, `h-takedown-before-settle` (a mountvol line between the scan
and its wait), `h-rig-no-settle`.

**Gate.** One run, alone on the PC, on 2cc767d5 (the code; the naming commit and this section came after):
configure; full build, 0 errors and 0 compiler warnings; T2 labels at -j 6, 331 of 331; cert-tooling 6 of 6;
tooling-extended 17 of 17; the mutation label 1 of 1 and `run_all_mutation_catalogs.py --validate` PASS (61
catalogs); both clang-tidy passes, non-core 155 of 155 TUs clean, core 174 of 174 healthy; every ci.yml static
gate, 18 of 18; the hooks on every commit. Core's measured naming findings rose from 5,291 to 5,295 there: the
four camelCase names opsproof's F28 function brought. f6b5d1ba renames them; the naming gate then measured 5,291
again, and `test_partition_manager_core` passed 449 of 449. The elevated cases ran on testpc1 (above): the whole
`test_raw_partition_write` suite, 19 of 19.

### The Debug + ASan nightly on 9170b149: two tests that never ended, tests with no time limit, and the Debug layout (2026-11-12)

Nightly 43277300774 on 9170b149 (the one on 9aa97f95 was 297 of 297): the Debug + ASan job ran into
its 330-minute limit, and six suites failed. Reproduced in a local Debug + ASan build configured as
the nightly's is (`-DENABLE_ASAN=ON -DSAK_TEST_TIMEOUT_SCALE=5`), run through
`scripts/run_ctest_no_dialogs.ps1`. None of it is a product hang. Each failure is the Debug build's
layout, which the security round (19b982d1) made matter; a Release package already has every file
beside its programs and was not affected.

**The writer CLI tests never ended, and test_single_instance_app's first instance did not start.**
The security round linked sak_utility, the helper and both writer CLIs with
`/DEPENDENTLOADFLAG:0x1000`: they resolve their imports only from their own folder and System32,
never PATH. A Debug build imports vcpkg's Debug DLLs (`zd.dll`, and for sak_utility also
`bz2d.dll`), which only PATH held: the build staged the Release names (`z.dll`, `bz2.dll`) beside
the programs. `dumpbin /dependents` of the nightly's programs as built locally: each CLI's one
import not beside it was `zd.dll`. Under ctest without `--interactive-debug-mode 0` a missing
import is a Windows error box that waits for an answer, so the CLIs never ended and sak_utility
never started ("The first instance did not start within 90 s"). Each configuration now stages its
own vcpkg DLLs beside sak_utility and both writer CLIs (`SAK_VCPKG_DEBUG_RUNTIME_DLL_GROUPS` in
CMakeLists.txt, staged for each of the three, so a build of one CLI alone has them too); every
import of the four programs resolves beside them or in System32 (dumpbin, checked locally). A
Release build stages what it did.

**Neither test had a time limit.** 283 of 361 tests set no TIMEOUT, ctest has none of its own
here (no `include(CTest)`), and `SAK_TEST_TIMEOUT_SCALE` multiplies only limits that exist. Every
test now has one: a test that sets none gets `SAK_TEST_DEFAULT_TIMEOUT`, 300 s, and configure fails
for a test registered without one (the check runs after the last `add_test`). 300 s is 4.7 times
the slowest such test in Release (`test_file_explorer_archive_service`, 64 s on the workstation)
and, scaled to 1500 s under ASan, 7 times the slowest such test there
(`test_file_management_explorer_panel`, 204 s on that nightly). `test_app_theme`, 21 s in Release
but 1182 s and 1760 s on the last two ASan nightlies, sets its own 600 s (3000 s scaled). ctest
4.4.5 ends a test's whole process tree at its limit: a test whose child slept 90 s holding its
output ended at its 8 s limit, with no process left. The writer CLI tests would now have failed
after 25 minutes, not 330.

**test_elevation_hardening ("helper is missing"), test_script_types, and all 22 of
test_partition_manager_core's failures.** Debug test programs ran from `build/tests/Debug`, while
the product looks for the helper and `sak_script_types.dll` beside the running program (security
round). Release's tests sit beside the app in `build/Release`; Debug's now sit beside it in
`build/Debug` (`CMAKE_RUNTIME_OUTPUT_DIRECTORY_DEBUG`), with `Qt6Testd.dll` and `qoffscreend.dll`
staged there as Release stages `Qt6Test.dll` and `qoffscreen.dll`, and the step that copied the
tools and sak_utility.exe into `tests/Debug` is gone. Core's
`inventoryScan_aCallPastItsOwnLimitSaysWhichStep` ("no progress for 6 s") was the same cause: the
scan ends itself through `Sak.ScanProcess` from that DLL, and without it the quiet limit ended it
instead. The bootsect.exe PROBLEM in that run was fixed in 2b392fed (above).

**test_program_integrity (7 failures).** It named Release's files (`Qt6Core.dll`,
`platforms\qwindows.dll`, `z.dll`); it now names the build's own (`Qt6Cored.dll`, `qwindowsd.dll`,
`zd.dll` in Debug). The program manifest pinned only Release's vcpkg DLLs, so a Debug build's
`zd.dll`, `bz2d.dll`, its own `liblzma.dll` and the ASan runtime failed the shipped-file check and
the module audit. A Debug build now compiles a list of its own (`cmake/program_manifest.cmake`,
under `_DEBUG`: vcpkg's `debug/bin` in place of `bin` and, with ENABLE_ASAN, the ASan runtime); the
Release list is line for line what it was. The helper-missing case was the layout above.

**Tests and drills.** Locally, Debug + ASan as the nightly configures it, through the no-dialogs
wrapper at -j 6: the `product` and `fuzz-extended` labels, 304 of 304 (303 passed; the
skipped one is test_single_instance_app, which starts the application and so runs only where
`SAK_TEST_ALLOW_REAL_HARDWARE` is set: its cause is read from sak_utility's imports above).
test_partition_manager_core 528 s, test_app_theme 1188 s. Drills, each red with the fix broken and
green with every byte restored: `asan-debug-dlls-release-names` (Debug staged the Release names:
both CLI tests red, the CLI exiting -1073741515, STATUS_DLL_NOT_FOUND, at once under the wrapper),
`asan-dlls-staged-for-the-app-only` (the CLIs built alone, as before: the same), `asan-tests-in-tests-debug`
("helper is missing", test_script_types red), `asan-integrity-release-names` (5 cases red: "open
failed" and the copies), `asan-debug-manifest-is-release` (the audit names the ASan runtime; the
shipped-file check names bz2d.dll, the ASan runtime and zd.dll), `asan-no-debug-offscreen`
(test_elevation_hardening 0xc0000409, "no Qt platform plugin could be initialized"),
`asan-no-debug-qttest` (the audit names Qt6Testd.dll from Qt's own folder) and
`no-default-timeout` (configure: "These tests have no TIMEOUT, so a hang would wait out the whole CI
job"). The first round's greens of the three test_program_integrity drills failed on `z.dll` and
`bz2.dll` that the first drill's red half had staged in `build\Debug`; with those removed all three
ran again, red then green. A fresh Debug build never has them, and a Debug tree from before this
change needs them deleted once: the shipped-file check names them.

**A missing DLL fails at once, and is found before the tests.** The coordinator's addition, in the
same change. Every ctest call in the workflows and under `scripts/` now passes
`--interactive-debug-mode 0` (ci.yml's T2 shards and registration query, nightly.yml's T4 job,
the coverage, branch-coverage, mutation, shard-planning, skip-audit and AI smoke runners), so a
test program that cannot load a DLL exits with 0xC0000135 instead of waiting on a box. One call
keeps the default: the nightly's Debug + ASan test step. Measured on testpc1 (2026-11-13, a
throwaway crash probe, LocalDumps set as that job sets it, then removed): at error mode 0 Windows
Error Reporting wrote a dump for an access violation and for a fail-fast; at 0x0003, what the
flag gives, it wrote neither; at 0x0001 it wrote one. ctest can give only 0x0003, so the flag
there would have left that job's dump and stack steps nothing to read. That step says so in a
`ctest-error-mode-exempt:` comment, and what guards it instead: every test's TIMEOUT, and a new
step before it. `scripts/check_ctest_error_mode.ps1` (a T2 static gate, `test_check_ctest_error_mode`)
fails on a ctest call without the flag (15 calls found: each form the tree uses, its flag on a
continued line included), allows the exemption only in nightly.yml, only with the words dump,
TIMEOUT and check_program_imports in it, and only once, and fails when it finds no workflow call
at all. `scripts/check_program_imports.ps1` reads each executable's import and delay-import tables
from the file (no dumpbin), follows the DLLs beside it transitively, and fails naming each
executable and each DLL that is neither beside it nor in System32 (API sets aside). ci.yml's
shards, nightly's T4 job and the ASan job run it on their output folder before their tests:
locally 305 executables in Release and 299 in Debug pass, in about 15 s. Drilled by moving
`zd.dll` out of the Debug folder: it named sak_apfs_writer_cli, sak_hfs_writer_cli and
sak_utility (60 missing imports in all), and passed with the DLL back. `test_check_program_imports`
runs it on a real writer CLI alone (red, naming its zlib and Qt DLLs), with the DLLs it names
copied in (green), with its zlib DLL removed again (red, naming z.dll, and zd.dll against the Debug
build), on a stand-in import table (a DLL beside the program is followed and its own missing import
named with it), and on a folder with no executables (red). Drills, each red then green with every
byte restored: `imports-not-transitive`, `imports-anything-resolves`, `imports-empty-folder-passes`,
`ctest-flag-any-value`, `ctest-exemption-anywhere`, `ctest-exemption-no-reasons`,
`ctest-no-continuation`, `ctest-strings-read-as-calls`, `ctest-two-exemptions-allowed`,
`ctest-vacuous-passes`, `ci-t2-without-flag`, `mutation-runner-without-flag`,
`nightly-exemption-without-timeout`. Not drilled: the delay-import table, since no executable here
has one to remove.

**Gate.** Alone on the PC, on 99f69abc with this change uncommitted: configure; full Release build, 0 errors
and 0 compiler warnings; T2 labels at -j 6, 333 of 333; cert-tooling 8 of 8; tooling-extended 17 of 17; the
mutation label 1 of 1 and `run_all_mutation_catalogs.py --validate` PASS (61 catalogs); the clang-tidy naming gate,
non-core 155 of 155 TUs clean and core 174 of 174 healthy (5,291 measured, unchanged); every ci.yml static gate,
19 of 19, the new one included; the hooks on the commit. The first T2 run took 9 minutes, against 5 for the same
suites minutes before and after, with every long suite 2 to 4 times slower than it runs: something else loaded the
PC, and it lost `test_partition_manager_release_claims` to process capture's cleanup budget and
`test_partition_image_volume_lock_selected_mbr_unpinned_guid` to its 210 s limit; run again, all 333 passed, those
two in 36 s and 16 s. The Release T2 run before the ctest flag and the import check were added (the same CMake and
test changes): 331 of 331. The coverage job has no import step: it builds RelWithDebInfo, whose tests run from
`build/tests/RelWithDebInfo` with Qt on PATH, and its sixteen core suites start none of the four programs. release.yml
runs no ctest.

### Merge of ops: the Partition Manager operation proof onto lane2 (2026-11-13)

The `ops` branch (89139e37, 73 commits since 5585dca5) merged into lane2 after the ASan fix: the
operation-proof driver (`scripts/run_partition_manager_operation_proof.ps1`), its plan, rows,
checks, VM hygiene and Defender records, and the `-OperationProof` paths of the certification
runner and the rig. Where both sides changed a file, lane2's version is kept. The step client
(`partition_manager_scenario_step.cpp`) had reached lane2 already (3259cccc, the opsfix commits,
the fix1 patch), so the merged file is lane2's; its one conflict, the assistant route, keeps
`sak::assistantPartitionOperation` (e3c021ed) over the `makeOperation` call that commit replaced.
`tests/CMakeLists.txt` and `test_partition_manager_live_certifier.ps1` carried the same change on
both sides. The certification runner's one conflict, its param block, keeps both lane2's
`-ApprovalPath` and ops's `-OperationProof`.

Made to hold lane2's rules, which ops's scripts predate, each a T2 or cert-tooling test that
failed on the merge as it came:

- **The settle** (`test_partition_manager_scan_settle`, cert-tooling). The operation proof's own
  readers ran chkdsk's and Repair-Volume's online scans with no settle after them, and rows then
  take their virtual disks down. Each scan now settles in a finally through
  `Wait-RbVolumeScanSettle`; `-NoSettle` keeps the volsnap drills' own timing (Drill D none,
  Drill E its `-SettleSeconds`), as `Close-OpsRowVolumes -NoSettle` already did, and
  `Close-OpsRowVolumes` waits through the shared helper instead of its own 15 s sleep. The rows
  and the checks refuse to load without the readback, which the runner loads first. The guard
  itself: it now lists scripts by extension (Windows PowerShell 5.1 ignores `-Include` beside
  `-LiteralPath`, so its 5.1 run had been reading every file under scripts/, the plan's data
  among them), and a comment naming the readback no longer counts as loading it. Drills, each
  red then green: `ops-chkdsk-without-settle`, `ops-refs-scan-without-settle`,
  `ops-checks-without-readback` (red only once comments stopped counting), `guard-include-listing`.
- **No `-ErrorAction SilentlyContinue` in a `run_partition_manager_*.ps1`**
  (`test_partition_manager_storage_helpers`, cert). The driver had eight. Listings of a folder
  that may not exist yet (the PC's claims, the run's output, the runs folder) test for it first
  and stop on any other error; a stale virtual disk is dismounted only when Windows has it
  attached; the run's own temporary files (a job script removing itself, the unpacked package,
  the scratch folder) use `-ErrorAction Ignore`, as the group runner removes its job file.
- **Certification rows stop at the first that fails** (`test_partition_manager_rig_pc_target`,
  cert): the runner now runs every row only under `-OperationProof`; the test reads that form.

Not run here: the operation proof itself (testpc2 and the VM). Its `-PlanOnly` lists 116 rows
(device 3, none 2, testpc2 102, vm 9) and the plan agrees with the row bodies.

**Checks**, on the merge staged, alone on the PC: configure and the Release build, 0 errors and 0 compiler
warnings (the code digest changes, as expected); cert-tooling 8 of 8; `test_partition_manager_row_evidence`, its
operation-proof guard included; the T2 labels, 333 of 333; `-PlanOnly`; every ci.yml static gate, 19 of 19; the
hooks on the merge commit. Drills for the two T2 fixes, red then green: `ops-driver-silentlycontinue`,
`runner-stops-proof-rows-too`.

### v0.9.4 lane L6, phase A: the quality ratchets and where the burn-down starts (2026-11-16)

The owner wants the whole quality backlog done for v0.9.4 (`clang-tidy`, naming, coverage, mutation),
which the 2026-10-24 ruling had left out of the release bar. Seven lanes were editing product code,
so phase A builds and measures only: no product source changed. Phase B, the burn-down, starts when
the coordinator says the other lanes have merged; its plan is `docs/QUALITY_BURNDOWN.md`. Every
measurement below ran on testpc2 against main f2c45ff9 (v0.9.3), LLVM 23.1.3, at BelowNormal priority
beside the other lanes.

**clang-tidy ratchet (`scripts/clang_tidy_ratchet.py`, baseline `scripts/clang_tidy_baseline.txt`).**
Every finding of the root `.clang-tidy`, core and naming included, is held by file, check and
identity (the check, the message and the whitespace-collapsed text of the flagged line, so a finding
keeps its identity when code above it moves; since 2026-11-18 the message is made checkout-neutral
first, identity version 2, because clang names a lambda or an unnamed struct by its absolute path,
line and column, which made 49 rows of a baseline written on a test PC new and stale in any other
checkout and with any edit above them). A finding the baseline does not hold fails even when
a fixed one leaves the total equal; a baselined one that no longer fires fails until the same change
lowers the baseline (`--update-baseline`, which refuses while any finding is new). The check also
compares the baseline with the one it replaced (`scripts/ratchet_history.py`: the push's base in
T2, otherwise the version before its last change), so a hand edit that raises it fails. The run must
be healthy (no compiler error, every selected translation unit completed) or nothing is compared.
T2 (`ci.yml` `tidy-changed`) analyzes the translation units a push changes, a changed header through
one translation unit that includes it, and skips the toolchain when no C or C++ file and nothing the
ratchet reads changed; T4 (`nightly.yml` `tidy-ratchet`) analyzes all of them and uploads the finding
inventory. The manual hook `clang-tidy-ratchet` is the local twin. It is not a commit hook: it
compiles every file it analyzes, and this PC runs no clang-tidy (owner, 2026-11-14).
- Found and fixed on the way: the root `HeaderFilterRegex` never matched a first-party header on
  Windows (clang names one `<root>\include\sak/x.h`), so no header finding had ever been reported; on
  one translation unit, 88 findings with the old filter and 115 with the fixed one. The naming gate
  keeps its translation-unit scope. `run_clang_tidy.ps1 -GeneratedInputsOnly` runs each product
  target's moc step and builds `sak_script_types` instead of building `sak_utility_autogen`, which
  under Ninja compiled every library it links with fourteen compilers on testpc2.
- **Measured (testpc2, main f2c45ff9, LLVM 23.1.3, 330 translation units, no compiler error, about
  two hours at BelowNormal beside the other lanes): 20,660 findings in 675 files** (15,533 in 297
  source files, 5,127 in 378 headers), 108 checks: readability 12,632, cppcoreguidelines 2,921,
  modernize 2,131, misc 1,181, bugprone 635, performance 618, portability 371, google 159,
  clang-analyzer 8, cert 4. Largest checks: `readability-identifier-naming` 8,469,
  `readability-trailing-comma` 2,797, `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access`
  2,293, `modernize-use-designated-initializers` 1,327, `readability-redundant-lambda-parameter-list`
  806, `misc-const-correctness` 755, `portability-avoid-pragma-once` 371, `bugprone-signed-bitwise`
  328. The 2026-08-30 count (5,624) ran under core's naming override and saw no header; on those
  terms today's count is 10,241, most of the growth from checks LLVM 23 added or widened.
- **Naming: 8,469** = core sources 5,292 + headers 3,177 (116 files) + non-core sources 0. PANEL-6
  (`include/sak/ai_assistant_panel.h`) is 116 of them.
- Drills on testpc2, each alone in `src/core/recycle_bin.cpp`, every planted byte restored and its
  SHA-256 checked, the clean tree green before and after: a new finding planted (red: two new
  findings); the flagged C array renamed so its finding no longer matches its row while the same
  check fires once on the new text, total equal (red: one new, one still baselined); the plant
  committed on a scratch commit and judged against `HEAD~1` the way T2 judges a push (red); a row
  written into a committed baseline by hand (red: "accepts findings the baseline it replaced did
  not"). Unit suites: `test_clang_tidy_ratchet` (29), `test_ratchet_history` (4).

**Coverage ledger (G14; `scripts/coverage_ledger.py`, ledger `scripts/coverage_baseline.json`).**
Line AND branch coverage of every native product suite, from a clang-cl source-based coverage tree
(`scripts/build_coverage_tree.ps1`; MSVC emits no coverage mapping), folded per file into 15
subsystems (`scripts/coverage_subsystems.json`), each with a line and a branch floor. No
subsystem's rate may fall by more than the measured tolerance; a file the ledger does not list is
new code and must meet its subsystem's floor; `update` only raises; the history check refuses a
lowered rate or a raised tolerance, except one step `lower` records with its reason on an owner's
ruling (network, 2026-12-09: the hosted runner's coverage run took the WlanOpenHandle error
branch at every evaluation; docs/COVERAGE_BASELINE.md).
T4: the nightly's coverage job builds the tree, runs the suites as a standard user and runs the
ledger (manual hook `coverage-ledger` after a local coverage build). The full measurement, the
reasons for every exclusion and the limits are in docs/COVERAGE_BASELINE.md.
- **Measured (testpc2, main f2c45ff9, 261 tests, all passing, binaries proven fresh): 45.0% of
  lines (103,075 / 228,931), 35.9% of branches (26,215 / 72,973)**, 13 subsystems measured:
  ai 74.59 / 63.40, browser-and-desktop-mcp 68.40 / 52.90, email 66.94 / 57.86, network 62.18 /
  55.69, threading 61.15 / 57.00, cleanup-and-uninstall 57.41 / 52.19, actions 56.66 / 50.69,
  core-other 53.69 / 47.21, elevation-and-process-containment 52.32 / 42.91,
  downloads-and-media 45.24 / 38.50, gui 41.45 / 23.23, apple-filesystems 18.35 / 13.41,
  partition-safety 17.17 / 12.93 (line % / branch %). `src/tools/` and `src/main.cpp` are in no
  test executable and are not measured. Tolerance 0.5 points (2.0 for
  elevation-and-process-containment), from two pairs of identical runs.
- Found and fixed on the way, in `scripts/run_branch_coverage.ps1`: profiles were lost to
  process-ID reuse (`sak-%p.profraw`; identical runs 7.3 points apart; now `sak-%p-%m`), the
  missed-branch step overflowed the 16M-character capture limit (now `llvm-cov show
  -output-dir`), and a second `ctest.exe` on PATH under the developer environment stopped the
  run (now the first in PATH order). 20 test targets clang-cl refuses to compile and 11 tests
  that cannot run under coverage on a loaded PC are excluded with their reasons; fixing them is
  phase B.

**Mutation sweep (G18; `scripts/mutation_sweep.py`, baseline `scripts/mutation_sweep_baseline.json`).**
The sweep generates mutants from operator rules (ROR relational, LCR logical connector, UOI
negation removal, COND condition negated, BOOL literal flipped, AOR arithmetic, SDL statement
deleted) over each subsystem's files, samples them by identity hash where a subsystem is large,
and runs them through the existing harness (`run_mutation_test.py --sweep-report`): baseline build
and test first, then each mutant built and tested, the source restored byte for byte. No
established C++ mutation tool runs on this MSVC/Windows product (Mull and Dextool need a
clang-built Linux or macOS toolchain), so the generator is ours and the harness's safety rules
(snapshot, marker, recovery, owned processes) are unchanged. A mutant that does not compile is
STILLBORN and leaves the score: it is never counted as killed (score = killed / (killed +
survived)). After a build that exits 0, every target executable must be newer than the mutant or
the run stops: an older one is the unmutated program and would read as a survivor. Measured on
testpc2 (RelWithDebInfo; main f2c45ff9):

| Subsystem | Score | Killed | Survived | Did not compile | Run of generated |
|---|---:|---:|---:|---:|---:|
| command-guard (`src/ai/ai_command_guard.cpp`) | 79.7% | 47 | 12 | 6 | 65 of 65 |
| cleanup-guard (`include/sak/leftover_cleanup_guard.h`) | 91.7% | 33 | 3 | 4 | 40 of 69 |
| redaction (`src/ai/ai_secret_redaction.cpp`) | 82.4% | 28 | 6 | 6 | 40 of 98 |
| credential-store (`src/ai/ai_credential_store.cpp`) | 72.4% | 21 | 8 | 1 | 30 of 119 |
| partition-safety (`src/core/partition_safety_validator.cpp`) | 96.3% | 26 | 1 | 3 | 30 of 750 |

- **Survivors** (each is a test gap, listed by id in `scripts/mutation_sweep_baseline.json`):
  command-guard's 12 are all in the quote, escape and clause scanner (lines 86 to 156: the
  backtick/caret escape in single quotes, the doubled-quote check at a command's last character,
  `current->append` deleted, `&` call-operator clauses). redaction: the Slack, Stripe, GitHub
  fine-grained and Google key patterns can each be deleted (four `result.replace` lines, 42 to
  60) and the quoted-value and start-of-text bounds can move by one. credential-store: every
  `>` size limit can become `>=` (lines 119, 415, 449), the DPAPI output-size check's `||` can
  become `&&`, `SecureZeroMemory` and `LocalFree` can be deleted, the `pbData != nullptr`
  check inverted, and a failed `QFile::remove` reported as success. cleanup-guard: the
  path-length and scheduled-task-name limits (`>` to `>=`) and the either-name wildcard check
  (`||` to `&&`).
- **partition-safety, measured 2026-11-17 after the layout fix.** `test_partition_manager_core`
  needs the tools bundle and `sak_script_types.dll` beside its executable, which only the Release
  layout provided, and Release is no answer (/GL and /LTCG made one mutant's relink take 15
  minutes). b85ecc78 puts RelWithDebInfo tests beside their program too; the sweep then ran on
  testpc2 (W:\l6\mut2, RelWithDebInfo, unmutated baseline green first, every mutant's executable
  proven newer than the mutant): 26 killed, 3 did not compile, 1 survived of the 30-mutant sample.
  The survivor, `ror-056b3a45a43f`, is an equivalent program: `movePartitionExceedsDisk`'s
  `start > disk.size_bytes` to `>=` (line 1631) differs only at `start == disk.size_bytes`, where
  the original's last clause is `size > 0`, true because `size == 0` already returned true.
- **leftover_cleanup_item_guard.h is not swept and has no direct test.** It was first configured
  with cleanup-guard, but `test_leftover_cleanup_guard` never compiles it: all six of its decided
  mutants "survived" on an unchanged executable, and the seventh, re-run after the freshness
  proof existed, stopped the run ("older than the mutant"). Nothing tests `cleanupItemRefusal`
  except a source-text check in `test_advanced_uninstall_controller`. Phase B writes the test,
  then adds the header back.
- **Verdicts re-decided.** A retroactive audit of every mutant build log (each must show the
  mutated unit compiled and the executable linked) found, besides the item-guard mutants above,
  one redaction mutant (`sdl-04becaa8490f`) recorded STILLBORN from a build that was killed
  (exit -1, no compiler error); re-run, it was KILLED.

**Drills.** Every gate was seen to fail on testpc2, each drill alone, its planted bytes restored and
checked by SHA-256, the clean state green before and after. A drill whose build failed would
count as not run; none did. clang-tidy ratchet: the four above; the naming gate's new header
skip removed, its test fails. Mutation harness (2026-11-16): each new guard reverted alone (a
denied query of a job-verified PID, STILLBORN for a mutant that does not compile, a crash under a
mutant as KILLED, the per-mutant sweep report) and its test fails. Coverage ledger: the same fresh
tree measured without `test_ai_orchestrator` fails ("ai: lines fell from 74.59% to 71.77%",
exit 1) while a second identical run passes. Mutation sweep gate: in command-guard, a QSKIP at
the top of `AiCommandGuardTests::binaryReadCheckIsClauseAndQuoteScoped` (the one test that kills
`sdl-dbb3fce7f2e3`) and that verdict forgotten: the mutant survives and the sweep fails ("new
surviving mutant sdl-dbb3fce7f2e3", "score fell from 79.66% to 77.97%", exit 1); the test
restored byte for byte: killed, 79.7%, exit 0. The first attempt at that drill proved nothing:
the sweep folded its stale part report back in on `--resume` and the forgotten mutant never ran,
so the part report is now deleted once merged. New tool contracts were each seen red against
the tool without the change before green: part-report cleanup and re-run of a forgotten verdict
(`test_mutation_sweep`), `--max-mutants` batches, per-subsystem tolerance and its history check
(`test_coverage_ledger`), the freshness proof (the call removed from the harness: the wiring
test fails), two `ctest.exe` on PATH (`test_coverage_runners.ps1`). Freshness, after the
coordinator's false-green notice: every mutant build log of the four finished sweeps was audited
(the mutated unit compiled and the executable linked); the two verdicts it could not prove were
re-decided (a redaction STILLBORN from a killed build: KILLED; an item-guard "survivor": never
compiled into its test, which removed that header from the sweep). Unit suites on testpc2:
`test_clang_tidy_ratchet` 29, `test_ratchet_history` 4, `test_coverage_ledger` 18,
`test_mutation_sweep` 21, `test_mutation_runner` 96, `test_clang_tidy_naming_gate` 18,
`test_coverage_runners.ps1` under pwsh 7 and Windows PowerShell 5.1.

**Proposed to the owner, not done.** (1) Retire `scripts/clang_tidy_naming_gate.ps1` and its core
clean-file manifest: the ratchet holds the same thing (a non-core file has no naming row, a clean core
file has none) and more. (2) Retire `scripts/run_coverage.ps1` (OpenCppCoverage, MSVC, line only, a
curated test set) and its manual hook, superseded by the ledger. (3) No commit-stage clang-tidy hook:
it would compile each changed file on the committing PC, minutes for a widely included header, past
T1's 60 s, and the workstation runs no clang-tidy by the owner's rule; T2 is the earliest automatic
tier. (4) A T1 check that a staged baseline only goes down would be cheap but its only subject is a
ledger; the ratchets already compare each baseline with the one it replaced in T2 and T4.
Outcome (2026-11-17, approved): (1) done in 29ec0a86, (2) in aeb0377d; (3) and (4) stay not done.

### v0.9.4 lane L6, phase B: the burn-down on L6-only files (2026-11-17)

Phase B began before the other lanes merge, on files no other lane worktree has changed since
f2c45ff9 (re-mapped before each step; 463 such files with findings, 8,137 findings, at 20:15).
The plan, the decisions and the procedure are in `docs/QUALITY_BURNDOWN.md`, "Phase B so far".

- **Done:** clang-tidy batch 1 (a19b94c3, eleven files, baseline 20,660 to 20,649) and batch 2
  (9740a549, fifteen files, to 20,619), each built on testpc2 (RelWithDebInfo, sak_script_types
  alone first, every build exit 0, every test executable newer than the build start) with its
  tests run in the scheduled-task context (standard-user token). The layout fix b85ecc78
  (RelWithDebInfo tests beside their program; coordinator-approved) made the partition-safety
  sweep run: 96.3%, one survivor, a proven equivalent (4e3e55e1; table above). The coverage ledger
  now requires every recorded suite to run and pass (86c34985), and the mutation harness checks the
  executable the build places (06632286).
- **Decisions:** the owner put `cppcoreguidelines-pro-bounds-avoid-unchecked-container-access`,
  `performance-enum-size` and `bugprone-throwing-static-initialization` after v0.9.4 (not fixed,
  not suppressed; the ratchet holds them). Naming and `modernize-use-nodiscard` go after the lanes
  merge. `portability-avoid-pragma-once` is off (coordinator decision, 2026-11-17; efbde365
  re-baselined from a full run, 20,619 to 20,248, exactly its 371 rows).
  `google-runtime-int`: non-Windows-signature sites fixed, Windows-signature sites given inline
  tool-limit suppressions with their reasons.
- **Waves A and B** (approved): clang-tidy's own fix-its over the L6-only translation units,
  exported and filtered (L6-only files only; no edit on a line carrying a finding the wave does not
  remove; in B, no signature change in a header another lane's file includes), then one build,
  the tests and a full ratchet run that lowers the baseline.
- **Test-PC limits met:** a full clang-tidy run at `-j 2` takes about two hours on testpc2, the
  most a lane may hold a build slot, so full runs go in chunks, each in its own slot, merged with
  the ratchet's own health check and baseline logic.

### Lane L8: hardware certification breadth for v0.9.4 (2026-11-16)

The owner's answers (2026-11-16): there is no internal SATA drive; testpc1 may become any rig, unattended,
without reinstalling its own Windows. So L8 widens what the certification evidence covers without a new
drive, and says exactly how.

- **Supplementary rows, not a new level.** The certification matrix gains a third group,
  `supplementary_gates`, written by `scripts/generate_partition_manager_matrix.py` like the rest. Each
  supplementary row copies a level-bearing row's steps and checks and runs that row's body; only what it may
  run on is narrower. The claim level stays computed from `vhd_scenarios` and `external_gates` alone, exactly
  as before: a Windows 10 guest or an emulated SATA bus is breadth of rig and bus, not a stronger statement
  about hardware, so neither may raise or hold back the level. An accepted supplementary row adds only its own
  generated sentence to what the site may say; a missing or rejected one adds nothing. The integrity check
  holds every supplementary row to a `win10.` or `sata.` copy of an existing row, never a physical claim, and
  never accepting a real device.
- **`win10.*`** (20 rows): 11 of the 12 VHD rows, the 5 data rows and the 4 boot rows, in a Windows 10 Enterprise
  22H2 evaluation guest (build 19045) built unattended in Hyper-V on testpc1. A row's report must say the
  guest ran build 19045. Clear-disk-wipe has no Windows 10 copy: Hyper-V presents every rig disk, a fixed
  VHDX too, as thin-provisioned on its virtual SCSI bus, and the app rightly refuses Wipe Disk's full format
  there ("Not added to the queue: Wipe Disk needs a full format...", trial 2026-11-16). USB has none either:
  Hyper-V has no virtual USB storage.
  On testpc1, whose C: is also the owner's Windows, every Hyper-V disk creation, clone, merge, guest job and
  rows step refuses to leave under 10 GB free (counting what the dynamic rig disks may still grow by), and the
  BIOS fixture's system-disk copy is a differencing disk on a frozen rig checkpoint, removed with the copy
  (owner, 2026-11-16).
- **NVMe Sanitize rows (2026-11-17, owner: supplementary).** `sanitize.refused-mounted` and `sanitize.block-erase`
  in a `sanitize-device` group right after `ssd-device` on the physical PC, on L1's Sanitize Disk (lane2
  923afae1). The live row checks the claim files and refuses a drive with a mounted volume rather than remove
  one; the drive's own Sanitize Status log page is read independently. Crypto Erase is not tested: the pinned
  drive offers Block Erase only.
- **Evidence privacy (2026-11-17).** The coordinator found testpc2's NVMe drive's Get-Disk UniqueId raw in
  three published rows (`external.hardware-wipe`, `external.ssd-retrim`, `external.ssd-secure-erase`, in
  `*.client.json`). The step client now hashes every disk unique id, serial, device path and volume GUID it
  records, and scrubs any copy of one from free text before writing a report; selection refuses a row that
  holds a pinned drive's UniqueId or serial, read live by the final run and held in memory. The three rows
  are replaced by the final recertification; evidence/ is not hand-edited and history is not rewritten.
- **`sata.*`** (7 rows): the SSD and data device rows on a VDI behind VirtualBox's Intel AHCI controller in the
  macOS rig's Windows 11 VM, a new evidence class `emulated_sata` that requires Windows to report bus SATA and
  model VBOX HARDDISK. It is emulated, not a drive. The words say so, and "Internal SATA drives were not
  tested" stays in every combination (`scripts/test_partition_manager_supplementary_wording.ps1`).
- **NVMe Sanitize.** The pinned Samsung MZVL2512HCJQ (testpc2 disk 0) reports Sanitize Block Erase supported
  (SANICAP 0x2), Crypto Erase and Overwrite not; Format NVM's secure erase is per namespace and has no
  cryptographic erase (FNA 0x00). Lane L1 adds the operation (IOCTL_STORAGE_REINITIALIZE_MEDIA, block erase).
  Its live row runs only inside the final certification, after the copy-back, when W: (a partition of that
  drive, holding every lane's build tree) is gone, and before the device chain remakes W:.
- **The Mac had no room** for a second VM: 141 GiB free of 932 (15.1%), and the floor is 15%. The Windows 10
  rig is therefore Hyper-V on testpc1, with dynamic VHDX and each boot group's throwaway disks deleted after it.
- The About and README sentences change only with the final recertification's evidence commit, as for 0.9.3.

### v0.9.4 Advanced Uninstall: precise footprints, shared items kept, every change journaled (lane L10, 2026-11-16 to 17)

Owner, 2026-11-16: make Advanced Uninstall precise and safe, from WinAppMigrator's logic (MIT, same owner,
re-implemented in C++, credited in `THIRD_PARTY_LICENSES.md`). Where WinAppMigrator widens to more evidence when
the narrow kind is missing, S.A.K. refuses or stays narrow, since what it finds can be deleted.

Done (`v094-l10-uninstall`: a5ac014e Chocolatey and the panel, 08cc3ba1 Advanced Uninstall, 3dbc314e other accounts,
offline Windows and a complete snapshot, c25ac758 and 8e767c8a shortcuts and reparse points):

1. **Shared items are kept** (`leftover_cleanup_guard.h`, `leftover_shared_item_guard.{h,cpp}`). By name:
   WinAppMigrator's SHARED_FOLDER_NAMES, NEVER_OFFERED and its prefixes, what is below `Microsoft`, `dotnet` and
   the rest, the shared folders in `Common Files`, and SHARED_REGISTRY_KEYS, plus a file type's key and a class's
   `shell`/`shellex` containers (a program's own verb or handler stays deletable; a Start Menu's own folders are
   kept, the program folders in them are not). By record: a file Windows Installer's component database lists for
   another product (every account's components, permanent components included), a folder holding one, a SharedDLLs
   count above 1 (exactly 1 is flagged Risky and unselected), a folder inside or holding another installed program's
   folder (HKLM in both views, HKCU, and every loaded HKU hive), a registry key another product's components are keyed
   on. Fail closed: when any of those records cannot be read, files, folders and keys are kept. The scanner marks kept
   items report-only with the reason; CleanupWorker reads the evidence once per run and refuses them again, so the GUI
   and `software.clean_leftovers` both get it. CleanupWorker's own per-type screen is now the shared
   `cleanupItemRefusal` (it was a copy).
2. **The installer's own record, captured before the uninstaller runs** (`install_record_parsers.{h,cpp}`,
   `install_footprint.{h,cpp}`): Windows Installer components for the ONE account the program is installed for
   (refused, not widened, when that account has no record of it), a Burn bundle's packages by their dependency keys
   (chained runtimes left out), an Inno Setup `unins###.dat` (framed parse; an unrecognized or malformed log is
   refused, never scanned for path text), an NSIS AdvUninstLog `uninstall.log` when the uninstaller is NSIS's (any
   line that is not a plain absolute local path refuses the log), App Paths entries whose program is in the
   footprint, and the folders the files reduce to (`minimalInstallRoots`). A machine-wide program's log is used only
   where only administrators can change it; a per-user program's footprint is held to its own profile and HKCU.
   UninstallWorker captures it before the native uninstaller (Standard and Forced modes); what of it is still there
   becomes leftovers the installer itself named, and every one goes through item 1.
3. **What ties a program into Windows, by what it points at** (`windows_integration_scan.{h,cpp}`): services and
   drivers by ImagePath (and a hosted service's ServiceDll), scheduled tasks from the task XML files, COM classes
   (both views; a class with any server not the program's is not its), their ProgIDs, AppIDs no other class names,
   type libraries, URL protocols and file classes by what they open, verbs on `*`, `Directory`, `Folder` and `Drive`,
   shell extension handlers, approved and icon-overlay entries, firewall rules by program, fonts registered from the
   program's folder, ODBC drivers and data sources, Run values, and the all-users Startup, Start Menu and Public
   Desktop shortcuts by their parsed `.lnk` target. The program's folders are the footprint's and its proven install
   folder; when none is known, the old name matches for services, tasks, firewall rules and Run values still show but
   are report-only. A read the scan cannot make marks it incomplete, and the uninstall report now names each phase
   that could not be read completely (it said only "one or more phases" before, which the first live run could not
   act on).
4. **Recorded before every change, with an undo safe to run again** (`uninstall_change_journal.{h,cpp}`): a registry
   key tree is exported whole (every value's type and bytes) before RegDeleteTree, a value before it is deleted, a
   service's definition and key, a task's XML, every firewall rule definition the narrowed netsh delete removes, and
   what each file or folder was. What cannot be recorded is left in place. The journal is
   `data\uninstall-journal\run-<random>\journal.json` (admin, SYSTEM and the running account only), written through
   `sak::no_follow`. `software.undo_leftover_cleanup` (journal id from the clean result) writes back missing keys and
   values, re-creates a missing service (not one that ran as an account whose password it would need) and task, and
   writes firewall rule definitions back (Windows Firewall reads them when it next starts); running it again changes
   nothing. The headless `software.uninstall_program` now makes a restore point the way the GUI path does (or reuses
   one from the last 24 hours) and refuses when it cannot.
5. **Verified after removal**: `software.clean_leftovers` re-checks every footprint captured this session that names a
   cleaned item and reports what the installer recorded that is still present (`footprint_verification`).
6. **Every account's data** (`user_accounts.{h,cpp}`): the signed-in person is explorer.exe's owner in this session,
   not the elevated account; programs installed for other accounts are listed from `HKEY_USERS\<SID>` (source "Win32
   (another account)"), read from the hive Windows has loaded or, for an account nobody is signed in to, through a
   lease (item 7); their footprint reads that hive and profile, and the person's AppData is scanned when S.A.K. runs
   as another administrator. What of another account's may be deleted is item 7.

Tests (fakes for the registry, file system and Installer, `tests/support/fake_system_records.h`):
`test_leftover_shared_item_guard`, `test_install_record_parsers` (WinAppMigrator's Inno and install-root cases
ported, plus malformed logs that must refuse), `test_install_footprint`, `test_windows_integration_scan`,
`test_uninstall_change_journal`, `test_user_accounts`, and new cases in `test_leftover_cleanup_guard`,
`test_cleanup_worker` and `test_leftover_scanner`. Gate on testpc2 (2026-11-17, the final tree): build exit
0 (`sak_script_types` first), the 25 suites the change reaches 25 of 25 passed, each program shown newer than the
build's start or than every input it has; 39 drills, one per rule (every shared-item rule, the Inno and NSIS
refusals, the account and profile bounds, the COM server rule, the journal's keep-what-is-there, the Chocolatey
shim, shipped-bundle, tools and own-package rules, the panel's buttons, the read-gap reporting): each mutation
built, its named test failed, 39 of 39 red, none invalid, each drilled file put back to its exact text.
Gate for the owner rulings, the snapshot and the shortcut fixes (testpc2, 2026-11-17, round 9, the tree checked
byte for byte against the workstation's before building): build exit 0 (`sak_script_types` first), the 29 suites
the change reaches 29 of 29 passed, 29 of 31 programs built in this round and the other two (`test_program_integrity`,
`test_hardware_guard`) built in round 8 from inputs unchanged since; 26 more drills (D40-D65: the snapshot's link,
last-level, gap and phase rules; the lease shape, sweep and SID mapping; NTFS only, the copies deleted, the running
Windows refused; another account's confirmation, HKCU rules, uninstaller and headless refusal; unloaded hives; the
hive-load guard; the shortcut walk, leaf, "already gone", size, listing and read cap; the reparse screen and its
narrowing to two tags), each built and red; three that a round's build or a failing test made worthless (D57, D58,
D61) and one whose mutated build failed (D60) were run again until valid. 65 drills in all, 65 red.

**FIXED, major (blocked Advanced Uninstall): a `choco install` locked the technician out of every
elevation.** Found by L5's live run on the v0.9.3 release bytes (2026-11-16): Application Management's
`choco install 7zip` ran the bundled choco.exe with `ChocolateyInstall` set to `tools\chocolatey`, so its
shims (`bin\7z.exe`, `bin\7zG.exe`, unsigned) and the package went in among S.A.K.'s program files, and the
program-file check (program_integrity.h) refused every elevated start from then on, Advanced Uninstall
included. Now (`chocolatey_layout.{h,cpp}`): Chocolatey's install root is `data\chocolatey`, which the check
does not cover and from which no S.A.K. process loads anything; `tools\chocolatey` stays the bundled,
verified copy, and choco.exe is still started only by its full path after its signature check. What choco.exe
and a package's install script run from the install root (the helper scripts; shimgen, 7z and checksum in
`tools\`) is copied from the bundle before every run (bytes compared); the configuration and Chocolatey's own
package (`lib\chocolatey`, which other packages name as a dependency) only the first time. A copy that already
has Chocolatey's state in `tools\chocolatey` has it moved to `data\chocolatey` at startup, before any check:
what is inside its state folders (lib but its own package, lib-bkp, lib-bad, .chocolatey, extensions, .cache,
logs) and the bin shims of programs a package holds or asks for by name (`Install-BinFile` in its install
script: 7zip.install's `7z.exe` lives in Program Files, so only its script names it). A bundle as shipped (its
`lib\chocolatey`, `redirects\`, empty `.chocolatey` and `logs`) is left untouched. Anything else (a planted
.exe or .dll beside choco.exe) is not moved, so the check still refuses it and names it; what cannot be moved
(the same package already in both places) is reported with the exact folders to move by hand.
`test_chocolatey_layout`. The live runs below found three of these rules: the first build would have moved the
shipped bundle on a fresh copy's first start, left shimgen and 7z out of the install root, and kept
7zip.install's shims (L5's exact case) where the check refuses them.

**ADDED: Application Management can uninstall a Chocolatey package.** Also from L5's run: only the AI
assistant called `uninstallPackage`. The panel's "Uninstall Selected" button (beside "Add Selected to Queue")
acts on the selected search result, behind the same elevation gate and a confirmation, on a worker thread
(`ChocolateyUninstallWorker`) through the same `ChocolateyManager::uninstallPackage` the assistant's action
uses; like every package control it is off while any package operation runs, and when one ends the
selection's buttons follow the selection again (they stayed off until it changed, the live run found, for "Add
Selected to Queue" too). `test_app_installation_panel::uninstallSelectedFollowsTheSelectionAndAnyRunningOperation`.
Live proof (2026-11-17, the staged portable package of the final build, on a throwaway Windows 11 Pro 25H2
Hyper-V VM on testpc1, checkpoint `clean-os`; every step driven through the real window by UI Automation, the
app started elevated each time the way a technician starts it, `--startup-smoke-test` as the elevation probe):
elevated start, exit 0; Application Management searched `jq`, queued it and installed it (`jq` and its shim
`jq.exe` in `data\chocolatey`, nothing new under `tools\chocolatey`); elevated start, exit 0; "Uninstall
Selected" on the `jq` row, confirmed, uninstalled (lib and shim gone), the buttons back afterwards; elevated
start, exit 0. Then `7zip.install` through the panel (its installer ran; shims `7z.exe` and `7zG.exe` and two
dependency extensions in `data\chocolatey`); elevated start, exit 0; Advanced Uninstall of the 7-Zip 26.06 it
installed (restore point made, the uninstaller run silently, its two leftover keys journaled and removed,
verification clean); elevated start, exit 0. The 0.9.3 layout made by hand (the packages and both shims moved
under `tools\chocolatey`): the elevated start moved them out and ran, exit 0. A planted `planted-helper.exe` in
`tools\chocolatey\bin`: refused, "S.A.K. won't run as administrator while ...planted-helper.exe is in its
folder", exit 1; removed: exit 0. The same packages in both places: refused with the folders to move by hand.

**Owner rulings, 2026-11-17: yes to both** (they replace the "INCOMPLETE, needs an owner ruling" list this entry had).

7. **Accounts nobody is signed in to** (`hive_lease.{h,cpp}`, `user_accounts.{h,cpp}`): such an account's NTUSER.DAT
   is loaded for the length of a read under a lease-named key, `HKEY_USERS\SAK_<16 hex>`, never under its SID, with
   the backup and restore privileges enabled only for the load and unload call, and is always unloaded. While a lease
   is held S.A.K.'s registry access reads `HKEY_USERS\<SID>\...` through it, so the rest of Advanced Uninstall names
   the account's keys by its SID either way. The program list leases each unloaded profile for its read; an uninstall
   or cleanup of that account's items leases it for the run; the undo leases the accounts its journal names. Every
   Advanced Uninstall run starts with a sweep that unloads any key of exactly a lease's shape a crashed run left, and
   touches nothing else. Every leftover says which account it belongs to (`account_sid` / `account` in
   `software.scan_leftovers`, "(account PC\name)" in the panel); one of another account (a key in its hive, a file in
   its profile) is deleted only when the technician confirms that account: one question per account in the panel,
   `confirm_accounts` in `software.clean_leftovers`. CleanupWorker works the account out from the path itself, never
   from the item, and judges another account's key by the rules that account's HKCU key gets. Another account's
   program is never run by its own uninstaller (it would run as the elevated account and remove nothing of theirs):
   the panel uses Forced mode for it, `software.uninstall_program` refuses it with the reason, and the worker refuses
   Standard mode for it. No test binary can load a real hive: the test hardware guard refuses RegLoadKeyW.
8. **Offline Windows** (`offline_windows.{h,cpp}`, `software.offline_inventory`): for a drive from a dead PC, its
   SOFTWARE hive and each profile's NTUSER.DAT, each with its .LOG1 and .LOG2, are copied (the drive only read) into
   `data\offline-hives\run-<random>`, a folder only Administrators and SYSTEM can open, loaded as leases, read for
   the machine's programs (both views) and each account's, unloaded, and deleted. NTFS only: on FAT32 or exFAT it
   refuses with a plain message, since no protected folder is possible there; the running Windows and a drive with
   no Windows are refused too. The report says whether the volume was attached read-only. Inventory and report only,
   never a deletion.

Tests: `test_hive_lease` (a fake loader: the lease shape, always unloaded, the SID mapping, a failed load holds
nothing, the sweep unloads only what a crashed run left and not this run's leases, a lease that would not unload is
swept next run), `test_offline_windows` (a fake host: machine and per-account programs, system components left out,
copies only from the drive into the protected folder, unloaded and deleted, FAT32/exFAT/running Windows/no Windows
refused, a hive that will not load noted and the copies still deleted), and new cases in `test_user_accounts`
(unloaded profiles, an account key's SID, whose each path is), `test_cleanup_worker` (another account's leftover left
unless confirmed, its key judged as its HKCU key, the bare and _Classes account keys refused), `test_uninstall_worker`
(another account's program never run by its uninstaller), `test_ai_assistant_panel_tool_dispatch` (the headless
refusal; 76 actions), `test_hardware_guard` (RegLoadKeyW refused).

**Registry snapshot: complete on a clean Windows, and a real gap named** (`registry_snapshot_engine.{h,cpp}`). Traced
on the clean Windows 11 25H2 VM with the walk ported rule for rule into a probe (2,226 keys, the same 44 failures on
each of three runs): 43 were Windows' own registry links (WOW6432Node's shared keys -- `Classes`, `Clients`,
`Policies`, `RegisteredApplications`, met from both roots, and 34 under `Microsoft` -- and `HKCU\Software\Classes`),
each refused (correctly) and counted as a failure; the 44th was a Windows key at the walk's last level that even
READ_CONTROL is refused on
(`HKLM\SYSTEM\CurrentControlSet\Services\ADOVMPPackage\Final`). Now a link is never followed and never recorded (so a
cleanup can never be pointed at one), and is not a gap, since what lies behind it is outside the walk; a key at the
last level that will not open is recorded by the name its parent listed and is not a gap either, since its children
are beyond the depth cap. Everything else that cannot be read is a gap, named with its path and reason
("HKLM\...: access denied", "...: its subkeys changed while they were read", the key budget), in the report: "Leftover
scan incomplete:
registry snapshot (HKLM\SOFTWARE\X: access denied) could not be read completely", and for the before-uninstall
snapshot its own line. `test_registry_snapshot_engine` (a tree of the test's own shaped like the clean Windows 11:
complete; links neither followed nor recorded; an unreadable key within reach named; a changed child list named) and
`test_leftover_scanner` (the gap in the phase's name).

**Found by the live runs below, FIXED: Qt treats a `.lnk` shortcut as a link to its target.** `QFileInfo` takes a
shortcut's size, type and existence from the program it opens, `isSymLink()` is true for it, and a folder listing
leaves out a shortcut whose program is gone unless it asks for `QDir::System`. Three consequences:

- **A Start Menu folder of shortcuts was never deleted.** CleanupWorker took each shortcut for a reparse point, its
  handle check then found an ordinary file and refused ("Target type changed before identity-bound deletion"), and
  the folder stayed (VS Code's, below). A shortcut whose program the uninstaller had already removed looked "already
  gone" and was skipped, and the deletion screen every item passes (`filePathDeletionRefusal`) refused a shortcut as
  "a symlink/junction path". The folder walk and the leaf checks now read each entry's own directory record
  (`FindFirstFileExW`, `GetFileAttributesW`) and the screen the leaf's own reparse tag (`cleanupLeafIsLink`): only a
  symbolic link or junction is unlinked as a link, and a shortcut is deleted as the small file it is, its program
  never touched.
  `test_cleanup_worker::permanentMode_shortcutsAreFilesNotLinks` (shortcuts saved by the Windows shell: one to a
  program still there, one to a program removed, in a folder and on their own).
- **Every shortcut to a program over 1 MB was unreadable to the integration scan.** `LiveSystemRecords::readFile`
  sized "Remote Desktop Connection.lnk" as mstsc.exe and refused it, and with it Task Manager's, Edge's and
  Notepad++'s shortcuts on the clean VM: every report said the integration scan was incomplete, and a program's own
  Start Menu shortcut, when the program is that big, was never found. The file is now read by Win32 as its own
  bytes. `test_windows_integration_scan::liveReadOfAShortcutIsItsOwnBytes` (a shell-saved shortcut to a target over
  the cap; the drill putting Qt's size back turns it red, which confirms the cause).
- **The leftover shortcut was not found.** The name-matched scans of the standard folders (Program Files, Desktop,
  Start Menu) and the Startup folder listed a `.lnk` only while its program existed, so the one an uninstaller
  leaves behind, pointing at what it removed, was never offered, and a shortcut was sized as its program. They list
  with `QDir::System` now and size each file as itself (`own_file_entry.h`).
  `test_leftover_scanner::scan_shortcutIsFoundAndSizedAsItself`.

**Live proof of both rulings and the snapshot** (2026-11-17, the staged package of each round's build with the proof
harness beside it, on the throwaway Windows 11 Pro 25H2 VM on testpc1; the workers the headless actions drive; the
other-account program list and crash sweep on round 6's build, the three-program, offline and FAT32 runs on round
7's, which has both scan fixes, the confirmed other-account cleanup and undo on round 9's, the final one):

- **An account nobody is signed in to.** A second local account, an ordinary user, was made in the VM and VS Code's
  per-user installer (Inno Setup) run as it by a one-off scheduled task, so Windows loaded its profile for the
  install and unloaded it after. HKEY_USERS held no lease before or after any run. The program list read the
  account through a lease and listed "Microsoft Visual Studio Code (User) 1.146.0, account PC\L10Second", keyed by
  the account's SID. Its Advanced Uninstall (Forced, as the panel chooses for another account): the uninstaller not
  run, the log saying why; the footprint from its Inno log (3,278 files, 430 registry records) read through the
  lease; four leftovers, two folders in its profile and two keys in its hive, each naming the account. Not
  confirmed: all four left in place, "it belongs to account PC\L10Second, which was not confirmed for this
  cleanup", verification reporting both folders still there. Confirmed (the final build): both folders, the Start
  Menu one of shortcuts included, and both keys removed, the keys exported to the journal first, verification
  clean (the first build left the Start Menu folder: the shortcut defect above). The undo leased the account the
  journal names and wrote both keys back ("27 registry entries written back", "1 registry entries written back");
  run again: "already in place: nothing to write back". A run that ended with a lease loaded (the harness loads one
  and exits): the next program list unloaded it ("left loaded by an earlier run") and touched nothing else.
- **Offline Windows.** The VM's `apps-installed` checkpoint exported to a standalone VHDX, set read-only on the host
  and attached through a differencing child, the disk set read-only in the guest. The inventory of `D:\`: NTFS,
  read-only volume yes, account Technician; the work folder `data\offline-hives\run-<random>` with the DACL
  `D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)` (protected, SYSTEM and Administrators only); SOFTWARE and Technician's
  NTUSER.DAT copied with their .LOG1 and .LOG2; six programs (VLC, 7-Zip, Edge, WebView2 and Notepad++ for the
  machine, OneDrive Technician's); no lease left; the work folder deleted. A FAT32 volume holding a
  `Windows\System32\config\SOFTWARE`: refused with the plain message, nothing read. The exported disk's SHA-256 was
  the same before and after.
- **A clean Windows reports complete.** 7-Zip 9.20 (MSI), Notepad++ 7.9.5 and VLC 2.2.8 uninstalled as in the
  real-app proof below: none of the three reports says "incomplete" (before this round every one did: the
  registry snapshot on all three, the integration scan on 7-Zip's).

**Real-app proof** (2026-11-17, same VM, checkpoint `apps-installed` with three real installers from their
vendors: 7-Zip 9.20 x64 MSI, Notepad++ 7.9.5 NSIS, VLC 2.2.8 NSIS; the Advanced Uninstall workers the headless
actions drive, in a copy of the package beside it; the checkpoints restored after every run):

- 7-Zip 9.20 (MSI): footprint before the uninstaller from Windows Installer (18 records, 10 files present, the
  shell-extension handlers, the Approved entry, both App Paths views) and App Paths. A file in its folder was
  given a SharedDLLs count of 2, as a second installer sharing it would leave it. Restore point "SAK: Before
  uninstall 7-Zip 9.20 (x64 edition)" made and listed by Windows; msiexec removed it; the folder still present
  was kept by the scanner ("kept: SharedDLLs says a file in it is used by 2 programs") and refused again by
  CleanupWorker when handed to it selected; the shared file survived. Verification: 9 of 10 recorded items
  gone, the kept folder reported still present.
- Notepad++ 7.9.5 (NSIS, no log; per-user settings key and AppData folder planted as its first run writes
  them): the uninstaller left its folder and the settings key; both removed, the key exported to the journal
  first; verification clean. Undo: "2 registry entries written back", the key back with both values; undo
  again: "already in place: nothing to write back". The folder is reported as not kept by the journal (the
  proof deleted without the Recycle Bin).
- VLC 2.2.8: its `uninstall.log` lists paths relative to the install folder, not AdvUninstLog's absolute ones,
  so it was refused and nothing in it used (WinAppMigrator would find no absolute path in it either); the
  uninstaller left nothing.
- Chocolatey's 7zip.install (7-Zip 26.06): see the Chocolatey proof above.
- Every run here reported its scan incomplete when first made (the registry snapshot on all three, and for 7-Zip
  the Remote Desktop Connection shortcut the integration scan could not read). Both are traced and fixed above; the
  same three runs on the build with both fixes (round 7) report complete.

### Fix batch 6: what the signed v0.9.3-rc.2 run found (2026-11-15)

Release run 43744620769 (tag v0.9.3-rc.2) built the package and signed it through OIDC Artifact Signing, every catalog
file Valid and timestamped. Its verify job then stopped at its first step, the filesystem tool re-pin, which refused the
5 signed e2fsprogs and hfsprogs tools ("changed without a valid release signature", status Valid): the publisher pin
held CN and O and was compared exactly, and the certificate's subject carries the validated identity's locality, state
and country after them. The verifier, a later step, would have refused every first-party binary on the same pin. (The
comments at `scripts/authenticode_signer.ps1` and `scripts/test_verify_authenticode_signatures.ps1` that say rc.2's
verify job refused the first-party binaries are corrected after 0.9.3: they are code the certification covers.) A dry
run on testpc2 and check A on the VM, given the real subject, passed everything else
(E:\SAK-Utility-Test-Scratch\rc2-checkA\). On lane2 from d3b5e074 (main's tree), one commit per item. Built and tested
on testpc2 only (the owner's rule since 2026-11-14), W:\fix6; every fix drilled red with the fix taken back out, the
file's bytes then restored and checked by SHA-256.

**1. One publisher pin: the certificate's full subject.** `$SakPublisherSubject` in `scripts/authenticode_signer.ps1`
is now the full subject of the Artifact Signing certificate, and the only place it is written.
`verify_authenticode_signatures.ps1` (the verify job, the publish job's check, the signed readiness gate) and
`.github/release-tools/repin_signed_filesystem_tools.ps1` each had their own copy of CN and O; given no publisher,
they now read `$SakPublisherSubject`, and refuse an empty one. The sign job has no checkout, so the build job reads
the pin from the same file and hands it on as its `publisher` output. The sign job's check compared loosely (any
subject containing `CN=Randy Northrup`); it now compares exactly with that output, and requires the catalog to name
the four first-party programs, so a certificate that is not the pin stops the release right after signing, not at
verify. `test_verify_authenticode_signatures` (release-tooling) now runs all three where the release runs them, on
real signed files (choco.exe, whose certificate subject also carries a locality, state and country): the verifier, the
re-pin on a one-tool package whose tool changed when signed, and the sign job's check step read out of release.yml and
run as the runner runs it, with the pin the build job's step hands on. Each accepts the signer's full subject and
refuses its CN and O alone and the same subject in another locality, state or country; the verifier and the re-pin
given no publisher refuse another signer naming `$SakPublisherSubject`; the sign check refuses an empty publisher and
a catalog without sak_utility.exe; and the pin must be a full subject (CN, O, L, S, C). `test_sign_exe_signers` reads
that the verifier has no default of its own and takes `$SakPublisherSubject`. Drills (9), each red: the pin back to CN
and O (the shape check); the verifier's own default back (its refusal named CN and O, and `test_sign_exe_signers`
failed too); the verifier comparing by prefix (CN and O alone accepted); the re-pin's own default back; the re-pin by
prefix; the build job's output written as CN and O; the sign job's `PUBLISHER` not taken from the build job; the sign
check by prefix; the sign check without its catalog check (a catalog without sak_utility.exe accepted). Against the
rc.2 signed package itself, on testpc2: the build job's step hands on the real subject; the verifier with its default
pin passes, where d3b5e074's refuses all 5 first-party binaries (rc.2's verify job stopped before it); the re-pin
with its default re-pins the 6 signed filesystem tool files and writes the same packaged manifest and mapping as the
dry run did with the subject passed in, where d3b5e074's refuses; the sign job's new check passes its 23 files with the build job's
output and refuses CN and O alone. Drilled there too: with the pin back to CN and O the verifier refuses rc.2's 5
first-party binaries again, and the sign check by prefix passes CN and O alone.

**2. The docs that named the short subject** -- the release bar's signature line and two earlier rounds' notes here --
now name `$SakPublisherSubject`.

**3. A version resource on every program.** Only sak_utility.exe had one, so the UAC prompt for the elevated helper
showed its bare file name, and the two writers had none either. One template, `resources/sak_version_info.rc.in`, and
`sak_add_version_resource(<target> <description>)` in CMakeLists.txt now give all four the same resource
sak_utility.exe had (company, product, copyright, file and product version from project(), the fourth number 0), with
a description each: "S.A.K. Utility - Elevated Helper", "S.A.K. Utility - APFS Writer", "S.A.K. Utility - HFS+
Writer", and sak_utility.exe's unchanged "S.A.K. Utility - Swiss Army Knife Utility" (its block moved from
`sak_utility.rc.in` to the template). `test_program_version_resources` (product) reads `(Get-Item).VersionInfo` of
every `sak_*.exe` beside sak_utility.exe, so a program added later is checked too, and requires the four: company,
product, its own file and internal name, the version as text and as numbers, and a description of its own that starts
"S.A.K. Utility - ". Drill: the helper's `sak_add_version_resource` taken out, reconfigured and rebuilt: the test
failed on the helper alone, every field empty and its numbers 0.0.0.0; restored, reconfigured and rebuilt, it passed.
On testpc2's build each of the four reads its own description, S.A.K. Utility, Randy Northrup, 0.9.3 and 0.9.3.0.

**4. Text only: what release signing changes.** `program_integrity.h`, `program_integrity.cpp`,
`cmake/program_manifest.cmake` and the known-limitations list above said the manifest's files are ones "a release does
not change". Signing signs every unsigned `.exe` and `.dll` in the package. Comparing rc.2's unsigned and signed
packages file by file, exactly the 23 files of its signing catalog changed: the four programs and
`sak_script_types.dll`, vcpkg's bz2, liblzma and z, and 15 bundled tool files (7z.exe and 7z.dll, e2fsck, mke2fs,
resize2fs, fsck_hfs, newfs_hfs and msys-2.0.dll, iperf3 and cygwin1.dll, smartctl, aria2c, UUPMediaConverter,
libwim-15.dll and cdimage). Those pass an elevation's check by the same-signer rule in a release, not by their pins;
the Qt and VC runtime files keep their vendors' signatures and their pins. The text now says so. Behaviour is
unchanged: check A proved elevated starts from NTFS, FAT32 and exFAT, and the planted DLL refusal.

**5. SHA256SUMS lists what is published.** It listed `SAK-Utility-v0.9.3-Windows-x64.zip`, which the release workflow
has not uploaded since the v0.9.2.0 change (63b148f4; v0.9.1.9 and earlier published both), beside
`SAK-Utility-Windows-x64.zip`, which it does. README and every page of sakutility.com link the stable name and
`SHA256SUMS.txt` only, so the stable name stays the one download: the verify job's alias step now names it in place of
the versioned zip's line (the same bytes; it refuses unless that line is there once with the zip's hash), so the file
lists the download and the two programs inside it. The publish job's check found the versioned zip in its downloaded
`dist/` and passed it; it now copies exactly what it uploads into `upload/`, checks every line against that folder or
the zip's contents, and Create release uploads `upload/*` and nothing else (`fail_on_unmatched_files`). Rerun against
the dry run's files on testpc2, as the dry run ran them: the new alias step on rc.2's archive writes the sums of the
zip and the two programs, and the new publish check passes them, uploading the zip, `SHA256SUMS.txt` and the
filesystem tool mapping; on rc.2's own `SHA256SUMS.txt` the new check refuses ("SHA256SUMS names
SAK-Utility-v0.9.3-Windows-x64.zip, which is neither uploaded nor in the zip") where d3b5e074's passed it. Drills,
each red: the check reading `dist/` again passed rc.2's sums; the alias step appending its line again left the
versioned line, which the check refused.

**Gate** on f47dd909, on testpc2 (12 cores) in W:\fix6: configure and the Release build of every target, 0 errors and
0 warnings; the T2 static gates of ci.yml, 19 of 19; the hooks on each commit; cert-tooling 8 of 8; the four tests
this round touches (`test_program_version_resources`, `test_program_integrity`, `test_verify_authenticode_signatures`,
`test_sign_exe_signers`), through ctest. The Partition Manager code digest at f47dd909, from
`scripts/partition_manager_code_digest.py` in the build tree and in a fresh worktree of it:
dbdc84c401648f731d709f0694e7c01ad7025dfb0645eaf5638a8ffca0bb37d6 (1635 files); items 1, 3 and 4 change it, so
Partition Manager is recertified on this head. The T2 labels (product, release-tooling, tooling, cert), run over ssh:
325 passed, 2 skipped by design (`test_startup_budget`, `test_single_instance_app`) and 8 failed, each for how testpc2
runs them, not for this round: at d3b5e074, built there with the same configuration and run the same way, the same 8
fail in the same functions. An ssh session is an elevated administrator, so `test_ai_command_tool_planner` (the
read-only PC policy), `test_ai_execution_broker` (a child it expects unelevated), `test_permission_manager` (the owner
a new file gets) and `test_quick_action_controller` (its administrator actions then run in-process, not through the
helper) see the token T2 removes with `invoke_unelevated.ps1`; `test_keep_awake`'s power request fails there with
error 50 (not supported); testpc2's Defender has its antivirus off (`test_defender_clean_status`); and
`test_register_native_host` and `test_partition_manager_rig_pc_target` look for a refusal's words in an error record
that the ssh console wraps ("... does not look like a 32-char lower-case" / "Chrome extension id", "... has no" /
"machine_uuid"). Run through `invoke_unelevated.ps1` over the same ssh session (after the grant ci.yml gives the
workspace), 19 failed instead: that filtered token cannot resolve the junction fixtures under the session's TEMP or
read WMI there, so it is no runner either. T2 on the push is the run that counts.

**Not proved off a runner.** The build job's `publisher` output reaching the sign job
(`needs.build.outputs.publisher`), the sign step after a real Artifact Signing run, and the publish job's upload of
`upload/*` with `fail_on_unmatched_files`: every step body ran here as the runner runs it, against rc.2's real files,
with the environment set by hand, but GitHub's expressions and the release action's glob run only on a tag, and a
pre-release tag stops before the publish job, so its first real run is the release itself. The UAC prompt showing
"S.A.K. Utility - Elevated Helper": the resource is read off the built file here; the prompt itself needs the signed
package on the VM. The Debug configuration of `test_program_version_resources` (the T4 nightly's Debug with ASan) was
not built here.

### Fix batch 5: what the retakes of 9af638b6 found (2026-11-14)

On the `fix3` branch from 9af638b6 (lane2's head and dev), one commit per item; each item closes its kind
across the app, not only the instance the retakes found. Every fix was drilled red with the fix taken back out
and green with every byte restored.

**E. A timed status message ran out behind the box shown with it.** Offline Deploy's refusal started its 5 s
status-bar message as its warning box opened, and the box did not stop that time: anyone who read the box for
longer than 5 s came back to "Ready". The message was also the refusal's whole sentence, cut after "Free some
space" at 1280 px. The app's convention is that MainWindow owns every timed message (`updateStatus`), so the fix is
there, for all of them: a timed message's time now runs only while no modal window is open (an application event
filter on modal windows showing and hiding), and it gets its whole time once the last one closes. So the message
begins when the box closes; it is still timed. Where a box says a message whole, the status bar says a short form
of it that fits at 1024 px: Offline Deploy's "<action>: <short form>", "Build Offline Bundle: not enough free space
on V:" (`OfflineDeploymentWorker::errorShortForm`, with the engine's `workSpaceRefusalShortForm`; each short form
is read off the format string that makes its message, `sak::shortFormOf`, so the two cannot drift), and a finished
run's counts without the failed packages, which its box lists. The sweep: 88 places show a timed status message in
the same function as a message box (two scans, a window of lines and the whole function), and the controllers'
messages that a panel's box follows. Each now waits for the box. Where the bar's text was long and the box says it
whole, it is now the short form: Offline Deploy's refusals, failures and finished runs; Partition Manager's queue
and Apply refusals ("Not added to the queue", "Not applied"), and how a run or a read-only check ended, while the
box says the reasons or the result (the controller's own lines, which the certification reads, are unchanged); the
Diagnostics and network reports ("Diagnostic reports saved", "Network report saved"; the box says where). Already
short, with the box saying the detail: Advanced Uninstall's failures, File Organizer's, Image Flasher's, App
Installation's, the AI Assistant's and Advanced Search's. The rest are in branches that never show both, or show
the box first and the message after it. Tests: `test_main_window_help` holds a box open for twice a message's time
at 1024x768 and finds the message whole after it, then gone; every refusal and failure Offline Deploy reports is
measured against the status bar's room at 1024 px, for each action and with the drive named as Windows names it or
as "the drive S.A.K. runs from" (the first run found one 4 px too long, and the short forms were shortened);
`test_app_installation_panel`, `test_partition_manager_panel`, `test_diagnostic_benchmark_panel` and
`test_network_diagnostic_panel` check each status said while its box is open. Drills (12, and the two Partition
Manager ones again after their connections moved to `connectControllerRefusals`): the modal check; the event
filter; the Offline short form, the engine's and the worker's; the finished run's names; each Partition Manager
lead; each report.

**F. A progress bar read 100% after a refusal.** The status bar's progress bar had one way to end, its maximum, so
Offline Deploy's refusal, which the worker reports after it has said a run started, read 100%; (0, 0), sent to hide
the bar, was its busy state. `MainWindow::resetProgress` hides the bar at once with no value, as it is when idle,
and each panel sends it through a new `progressReset` signal when its work was refused, failed or was cancelled
before it ran to its end; a finished run still ends at its maximum. Swept across every panel with a progress bar
(an agent read every bar's refused, failed-before-start and cancelled-before-start paths, and each was checked):
in the status bar, Offline Deploy's refusals and failures (100%); an online install that installed nothing, all
skipped (busy) or cancelled before its first package (full); File Organizer's and the duplicate scan's failed and
cancelled runs (left at 0% until the next run); a failed or cancelled Advanced Search (busy); Advanced Uninstall's
failed and cancelled operations (100%); a stopped benchmark (100%), and one that failed before its first step,
which left the bar where it began and the panel locked (no completion follows a failure; it now ends the run);
Image Flasher's refused, failed and cancelled writes (100%) and a Windows image with no drive (0%); Partition
Manager's Apply refused or cancelled at its check and a run that did not pass (100%); the OST converter, which sent
(0, 0) to hide the bar (busy after every run). In the panels: an AI workflow that ran none of its phases is shown
idle, not "Failed: 0/3 complete" or a full bar kept from the run it resumed; Image Flasher's progress page starts
each run empty (a refusal showed the last run's "Written: 3.2 GB / 3.2 GB"); the Linux and Windows ISO dialogs put
their bars and text back after a failed download or build. Left as they were, and why: a stress test whose worker
fails (no test can hold the panel in a running stress test without running one); Partition Manager's verification
result missing (unreachable); the profile backup's and restore's runs refused inside the worker's start (the
wizard checks the password before that page) and the restore's app page when Chocolatey cannot start (it needs
elevation and Chocolatey, and says "0 succeeded, N failed" beside the bar); the network panel's bar, which nothing
sends, and the AI Assistant's, which is not connected to the status bar. Every other bar ends hidden or reset.
Tests at 1024x768: `test_main_window_help` (the bar after a refusal, in the dark theme, and every panel's reset
reaching it, with every tool tab built) and `test_app_installation_panel` (each refusal row); and each panel's ends
in its own suite. Drills, as batches, each mutation with a test function of its own: 25 mutations, 21 functions
red; then the two connections, 2 of 2 red.

**G. A disabled slider kept the enabled blue.** In Resize with a size that cannot change (FAT32) the size box was
greyed and the size handle's knob was still the enabled blue: the theme's QSlider handle rules had no disabled
state. A disabled slider's handle now takes the theme's disabled text colour, the colour of the greyed box's text
(`kWindows11ThemeSliderDisabledStyles`), outlined a step lighter in the dark theme, whose groove is close to that
colour; this covers every slider (Partition Manager's size, location and amount handles, File Explorer's view
size). The palette's disabled Highlight is the disabled colour too, so what draws itself in Highlight goes grey
when disabled: the size bar's drag handles. The Log switch draws itself; disabled, its track is the disabled
colour, on or off. Contrast against the tokens: light knob #94a3b8 2.35:1 on the page, 2.56:1 on a dialog, 1.72:1
on its groove; dark knob #475569, outlined #64748b, 2.36:1 on the page (outline 3.75:1) and 2.15:1 on a panel
(outline 3.42:1), outline 2.18:1 on the groove. A disabled control is outside WCAG 1.4.11; each stays visible and
apart from the enabled blue (3.37:1 light, 4.85:1 dark) by hue. The other custom-painted controls were swept: the
disk map's tiles and segments, the layout previews, the email calendar views, the transfer speed graph and the
splash are never disabled; the status center button's progress arc follows the palette; the window-fitted combo
box is drawn by the style. Paint tests (`test_partition_manager_panel`, each in light and dark): the FAT32 Resize
knob has no accent pixels and has the disabled colour's, NTFS keeps the accent; Create Partition's size bar,
disabled, has no accent pixels; the Log switch, disabled, has none. Drill (4 mutations, 6 rows red): the light
rule, the dark rule, the palette, the switch; the knob's two rows again after the test's handle reading moved to a
helper of its own (lizard).

**Live, on testpc2 (the package of 478dcd71).** Two throwaway virtual disks on the spare Samsung W:, which was
pinned by model, serial and size before each was made (the WD boot disk was not touched); the claims were tagged
fix5 and removed afterwards, with the disks. S.A.K. ran from the 512 MB NTFS V:, and the 256 MB FAT32 U: was the
partition to resize. Build Offline Bundle with the Kiosk / POS preset was refused for want of space. Its box, held
open for 10 s, said the whole refusal ("... V:, which has 303.8 MB free; at least 1.00 GB is needed ...";
`fix5_offline_box_held_10s.png`). Half a second after the box closed, the status bar read "Build Offline Bundle:
not enough free space on V:", whole, with no progress bar, in light and in dark (`fix5_offline_status_after_box.png`);
6 s after it closed the bar read "Ready" (`fix5_offline_status_after_its_time.png`): the message had its 5 s from the
box's closing. Resize/Move of the FAT32 partition, as administrator: the target size greyed and the size handle's
knob grey, in light and in dark (`fix5_resize_fat32_knob.png`). The pictures are under
E:\SAK-Utility-Test-Scratch\capture\fix5-478dcd71\ (`light`, `light2`, `dark`).

**Gate**, on b1743aa6, alone on the workstation: configure and the Release build, 0 errors and 0 compiler
warnings; cert-tooling 8 of 8; the naming gate (non-core 155 of 155 TUs clean, core 175 of 175 healthy); clang-tidy
with every check on the 19 product TUs this round changed, no finding on a line it added or changed (the first gate,
on 478dcd71, found five and a path the secret scan refuses: b1743aa6 fixes them, with no change in behaviour); every
ci.yml static gate, 19 of 19; the hooks over the 47 changed files; the skip audit. The T2 labels: 333 of 334. Debug
with ASan for the 14 suites this round touched: no AddressSanitizer report, and 13 passed. Two timing checks failed
on the workstation, which was busy with other work. The owner then stopped every local run, and both were counted
on testpc2 (12 cores), from 9af638b6 and from this head, built there side by side with the same configuration and
run there on the same load, the two sides alternating:
- `test_ai_assistant_panel_tool_dispatch`'s `destroyingPanelWhileToolRunsDrainsCleanly` (Debug with ASan), which
  checks that a 200 ms tool is still running once the test sees it start, failed in 2 of 4 runs of the whole suite
  on the workstation. On testpc2, the function alone: 0 failures in 20 runs at 9af638b6 and 0 in 20 at this head;
  started 3 s after five suites that load the PC beside it: 0 in 20 and 0 in 20; the whole suite: 0 in 5 and
  0 in 5 (about 6 min a run).
  This round changes nothing that function runs: the AI Assistant panel's one change is in
  `finishWorkflowProgressUi`, which a tool turn does not reach, and E's and F's status-bar changes are in
  MainWindow, which the suite never constructs. The head is no worse, so nothing was bisected or changed.
- `test_stress_test_worker` (Release), whose below-normal thread must get its 150 ms of work done while the stress
  runs, failed under -j 6 on the workstation and passed twice alone there. This round does not touch the stress
  worker, its test or the stress-test paths of Benchmark and Diagnostics (F changed the panel's Stop and benchmark
  failure, E its reports' status). On testpc2, started 3 s after five suites that load the PC beside it: 0 failures
  in 10 runs at 9af638b6 and 0 in 10 at this head. A pre-existing timing margin of a PC loaded past what -j 6 gives
  it; left as it is.

testpc2's Build Tools have no ATL/MFC libraries, and the .NET Framework compiler that builds
`sak_script_types.dll` treats the missing folder named in LIB as an error (CS1668 under `/warnaserror+`); that one
target was built there with `LibraryPath` set to a folder that exists, which gives the same DLL. Everything else
built as on the workstation. The trees, the claims and every file of the round were removed from testpc2
afterwards; W: is its empty WORK volume again.

### Fix batch 4: what the final capture of d8c27a15 found (2026-11-14)

On the `fix3` branch from bfd57ed5 (lane2's head, d8c27a15 with its recertification), one commit per item, each
test drilled red with the fix broken and green with every byte restored.

**A. Offline Deployment's refused Build was invisible.** At 1280x860 (`app_mgmt_offline_space_refusal.png`) a
Build Offline Bundle refused for want of space said so in the log only ("ERROR: Not enough free space for the work
files: S.A.K. keeps them in its own folder (V:\SAK\data\temp\run-7832-89d4...), ..."); its "Failed:" line stood
below the buttons, out of view, and the status bar still read "Ready". Partition Manager and the network panel
report a refused or failed action the same way: a warning box (`showWarningLogged`) titled with the action, with
the reason as its text; Partition Manager's failed apply and the network panel's "Enable Failed", "DNS
Configuration Failed" and the rest. Offline Deploy now does that too (`app_installation_panel.cpp`,
`onOfflineOperationError`): a refused or failed Build Offline Bundle, Direct Download or Install from Bundle opens
a warning box titled with the button that started it, which needs no scrolling at any window size, and the status
bar says "<action>: <reason>"; the "Failed:" line stays for after the box is closed. A run the person cancelled
gets no box. A run that ends with packages failed ("Incomplete: 9 succeeded, 1 failed / Failed: adobereader
(...)") is said in a warning box too, as Partition Manager's failed apply is. The refusals name the drive and
S.A.K.'s work folder, not the run folder's random name: "Not enough free space for the work files: S.A.K.'s work
folder is on V:, which has 304.1 MB free; at least 1.00 GB is needed. Free some space on V:, or run S.A.K. from a
larger drive." and "Nothing was started: S.A.K.'s work folder is on V:, and S.A.K. could not tell how much free
space that drive has." (`PackageInternalizationEngine::workSpaceRefusal`, with `workDriveName`); so do the four
refusals of the work folder itself (one S.A.K. did not make, a link, one it cannot create, one it cannot write).
The log keeps the whole folder: a line "S.A.K.'s work folder: <path>" before the error, and the free-space
refusal's own log line. Tests (`test_app_installation_panel`, `offlineRefusalIsSaidInView`, at 1024x768): Build
short of space, Build with the free space unknown, Direct Download short of space and Install from Bundle with an
unreadable manifest each open a warning box titled with the action, no larger than 1024x768, whose text has the
reason and not the run folder, and the status bar says it; the log has the folder (`test_offline_deployment_worker`
also checks the drive and the log for both refusals, and the unknown-space one is new there). Drills, each red then
green with the bytes restored: no warning box on a refusal; the refusal naming the folder instead of the drive; the
folder not logged; no box for a run with failures.

**B. Resize/Move on a partition whose size cannot change offered free space it cannot use.** The capture
`partition_manager_resize_fat32_fixed.png` showed a 2.00 GB FAT32 partition with "Adjacent free after: 21.89 GB",
a "Max online" bar of "2.00 GB current + 21.89 GB free" across its whole width in the colour of space to grow into,
and a size handle that looked live, though Windows neither shrinks nor grows FAT32. Where the queue refuses every
size change (`resizeSizeFixed`, `partition_manager_panel.cpp`): the file system's rule refuses both ways (FAT32,
exFAT, and a file system S.A.K. does not resize or could not identify: "UDF", "RAW", "Unknown"), or an APFS
partition, which grows only, has no free space after it. Then Max online is the current size, drawn in the muted
colour, and reads "2.00 GB, the current size: free space not usable for FAT32"; "Adjacent free after" reads
"21.89 GB, not usable for FAT32" (wrapping in its row, so the longer text never widens the dialog); the target size,
the size handle and the Target bar's drag handle are off. The bars keep the partition and the free space after it as
their scale, so the current size stands in proportion to the space it cannot use. HFS+ offers no Resize at all, so
it has nothing to mislead. NTFS, ReFS, ext and an APFS partition with room after it are as they were. The size
preview now also tells a screen reader its rows ("Current: ...; Target: ...; Max online: ..."), which the test reads.
Tests (`test_partition_manager_panel`): `resizeShowsNoUsableFreeSpaceWhereTheSizeCannotChange` opens Resize for
FAT32, exFAT, UDF, RAW, HFS+, APFS with nothing after it, APFS with room, NTFS, ReFS and ext4, and checks the size
controls, the Max online text, the "not usable" texts, and the pixels of the usable colour in the preview (none for a
fixed size, some otherwise); `newResizeFreeSpaceTextsFitTheResizeDialog` fits the longest texts at 1024 px. Drills,
each red then green with the bytes restored: never fixed; Max online left at current plus free; the size controls
left live; the usable colour; the free space not said to be not usable; ext treated as fixed; the label unwrapped.

**C. Check File System's result did not say what the check found.** The capture
`partition_manager_check_fs_unplug_note.png` showed a clean check of an NTFS USB stick as "Partition operation batch
complete" and "Eject the drive in Windows before you unplug it.", nothing more. Every route of the volume scan now
ends with a verdict line ("Volume check E: online scan: NoErrorsFound", "Volume check E: read-only chkdsk: None";
`volumeScanStatement`, `partition_script_builder.cpp`), and `PartitionExecutor::successSummary` reads a passed run's
steps back as one sentence a volume (`volume_check_outcome.cpp`, new): "Drive D: No errors found (read-only
chkdsk).", "Drive E: No errors found.", "Drive E: Errors found (Windows reports ScanErrorsFoundNeedSpotFix). Repair
recommended (this check does not modify the disk).", or "Drive E: Not checked (Windows answered "ScanNeedsRetry",
which is not an answer about the drive)." Errors found, or no answer, are a warning box though the run passed
(`PartitionExecutionResult::findings_need_attention`). Problems a read-only chkdsk finds, and a drive it could not
check, already stopped the script with their own words ("chkdsk found problems on D: Reading only, it fixed none of
them (exit 3).", "D: is in use, so it was not checked. ...", the snapshot sentence), shown as a warning; they are
unchanged. The eject line stays for a drive that can be unplugged. The words are Quick Actions' Check Disk Errors'
own: "No errors found", "Errors found and fixed by Windows while the drive stayed online", "Errors found (Windows
reports ...)", "Errors found by a read-only chkdsk, which fixed none of them" and "Repair recommended (this check does
not modify the disk)" now come from `volume_check` in both, with the RepairStatus reading Check Disk Errors had
(`repairStatusFinding`); its report reads exactly as before. Routes: NTFS and ReFS on a fixed drive (the online
scan), FAT32 and exFAT (chkdsk), NTFS on a removable drive (chkdsk), each through the generated script and stand-ins.
ext (e2fsck -n) and HFS+ (fsck_hfs -n) run through Check Non-Windows File System's read-only check, which ended in the
status bar alone ("Filesystem check complete"): its end now opens a result, "The ext4 file system: No errors found
(read-only e2fsck).", "The ext4 file system: Errors found by a read-only e2fsck, which fixed none of them. e2fsck
found errors in the file system and left them uncorrected (exit code 4).", fsck_hfs's "found corrupt and needs to be
repaired" read the same way, and "Not checked." with the reason for a check that could not open the partition, did
not run, or was stopped (`toolCheckOutcome`; `PartitionFileSystemToolRunner::problemIsAFinding` tells e2fsck's answers
about the file system from its failures to give one). The APFS metadata check (and XFS and Btrfs, which share it)
said "Result: No sanity warnings" or "Warnings found": now "No errors found (read-only, in the metadata the last disk
scan read)" or "Errors found by a read-only metadata check, which fixed none of them (see Findings)"; the HFS+ catalog
check likewise ("Not checked (see Blockers)" when it could not read the catalog).
Survey of the other Partition Manager operations whose result is the thing asked for. Ended on a bare "Partition
operation batch complete", now fixed: Scan File Systems (one sentence a volume, or "Disk 3's reliability counters were
read; it has no volume with a drive letter to scan."), and Partition Recovery Scan ("The recovery scan of Disk 3
found no lost partition.", or how many possible lost partitions and each candidate's line, up to ten, the rest in
the log). Said nothing at all, now a result: Check Non-Windows File System's read-only tool check. Had a result row in
other words, now in the shared ones: the metadata and HFS+ catalog checks. Not of this kind, left: Disk Benchmark,
Space Analyzer, Properties and Inspect show their own dialogs with what they read; Create Image, like every queued
operation, ends on "batch complete" after Apply, its result being the image file it wrote; Optimize SSD and Defrag
are actions, not checks. The status bar shows a result of several sentences on one line.
Tests: `test_partition_manager_core` (`generatedScripts_volumeScanSaysWhatEachRouteFound`, the generated script run
by Windows PowerShell 5.1 against stand-ins on each route, the verdict read back as its sentence;
`executorSaysWhatAReadOnlyRunFound`, Check File System, Scan File Systems with and without volumes, a recovery scan
with and without candidates, and a run with no check; `readOnlyToolCheckSaysWhatItFound`, e2fsck clean, errors left
as the elevated run reports them, a partition it could not open, fsck_hfs's corrupt volume and an exit code alone);
`test_partition_manager_panel` (`checkFileSystemSaysWhatTheCheckFound`: the result box on a USB stick says the
sentence and the eject note, information for no errors, a warning for errors found; `nonWindowsCheckSaysWhatItFound`:
the read-only tool check's end opens a result, information or warning; the metadata check's Result row);
`test_check_disk_errors_action` unchanged in what it expects, and its shared-statement test now names the variable
Check File System keeps the scan's answer in. Drills, each red then green with the bytes restored: the executor's
summary skipping Check File System; findings shown as information; the tool check's end not connected; e2fsck's
errors read as "not checked"; the metadata Result in the old words; the shared "No errors found" changed (Check Disk
Errors and Partition Manager both red); the chkdsk route's verdict line naming an empty variable; the recovery scan's
candidates unread.

**D. The v0.9.3-rc.1 release dry run stopped at its readiness gate.** Run 43600917371 (the tag on main 9277c08b)
failed in the build job at step 20, "Release readiness gate from clean extracted package", with "Accessibility
runtime audit failed with exit code 1: No audit output written. STDOUT: System.Object[] STDERR: System.Object[]";
nothing was signed or published. The coordinator's reading holds, from the code. `check_release_readiness.ps1` ran
`check_accessibility_patterns.ps1` without `-ExePath`, so the audit started `build/Release/sak_utility.exe`. A hosted
runner is an elevated administrator, so `hardenProcessStart` (`main.cpp`) runs `ProgramHold::verify` on the
program's folder and every folder below it before it writes "parsed-arguments", and `build/Release` holds the test
programs and the `clean-smoke-extract` and `clean-readiness-extract` folders, whose programs are not first-party by
name and not pinned at those paths: the app refused and exited 1. Steps 17 and 18, the smokes from the clean extract,
passed on the same runner. And the branch for a missing audit built an array that held the stdout and stderr arrays,
so `-join` printed each as "System.Object[]" and the refusal's "Fatal: ..." line on stderr was lost; the timed-out
branch joined flat arrays, and both now build their text in one function (`Get-AuditFailureLines`). One more fault
was found while fixing it: with no audit file, comparing "nothing" with `-notmatch` answers nothing, so a program
that exited 0 having written no audit would have passed; the header is now always a string. The elevated run on
testpc2 found a third: the app writes its audit as one line, which, as the output of an `if`, came back as a string,
and `[0]` of a string is its first character, so the clean package's own passing audit ("SAK_ACCESSIBILITY_AUDIT_OK
missing=0 ... checked=2807") was refused; the test's stand-in had written several lines. The file is now read into an
array by assignment, and the stand-in writes one line.
T2 never ran the audit elevated against a populated folder: ci.yml's "Accessibility runtime audit" runs it through
`scripts/invoke_unelevated.ps1` with a standard-user token, and `hardenProcessStart` returns at once when not
elevated, so the other programs in `build/Release` never mattered there. T2 stays as it is: it audits what a
standard user starts, and it stages no package; the elevated folder check is covered by `test_program_integrity`
and `test_elevation_hardening`, and by T3, which audits the package that ships.
The fix: given `-PackageRoot`, the audit runs a copy of the package in a new folder of its own under the temp folder,
which holds the package and nothing else, and removes it afterwards, so the package gets no `data` folder from the
run (`verify_portable_release_smoke.ps1` refuses one). A package's program is bound to HEAD's commit time instead of
the checkout's file times: the verify job checks out after the build and the signing, which is why it re-dated a
copy in `build/Release`; that line is gone. With `-RequireSignedPackage` the signatures are checked before the audit
runs anything of the package; they were checked before the smokes only, and the audit ran first. The verify job's
signed gate would have failed the same way at rc.2: its `build/Release` held the signed package, the unsigned probe
certifier and the package's own folder.
Every T3 step that starts a program, and from where. Build job: "Verify build output" runs `smartctl.exe` and
`aria2c.exe` `--version` (bundled third-party tools, no folder check); 17 runs no program of S.A.K.'s
(`verify_portable_release_smoke.ps1` reads the package; its runtime-DLL check reads imports); 18 runs
`sak_utility.exe` from `build/Release/clean-smoke-extract`, the package only; 20 runs `sak_utility.exe` for the
accessibility audit (now from a copy of `build/Release/clean-readiness-extract`), `partition_filesystem_probe_certifier.exe`
and the bundled `newfs_hfs`/`fsck_hfs` for the filesystem self-tests (none of them checks its folder; only
`sak_utility.exe`, `sak_elevated_helper.exe` and the live certifier do), and `sak_utility.exe` for the two smokes, from
the clean extract; 23 runs `sak_filesystem_manifest_check.exe` from `build/filesystem-manifest-check/Release` (built
from `partition_file_system_tool_manifest.cpp` alone, no folder check), which reads the staged package and runs nothing
of it. Verify job: the re-pin checks before and after run the same manifest check from `RUNNER_TEMP\sak-release-tools`;
the signed readiness gate runs the audit from a copy of the signed package, the certifier and the HFS tools from
`build/Release` as laid out, and the smokes from `build/Release/SAK-Utility-v<version>`, the package only. No step starts
`sak_elevated_helper.exe` on its own; an elevated app does not need it. Test (`test_accessibility_audit_runner`,
release-tooling, so T2): a stand-in `sak_utility.exe`, compiled by Windows PowerShell's Add-Type, refuses with a
"Fatal:" line when a stray program sits in its folder, as an elevated S.A.K. does. The failure text carries the Fatal
line and no "System.Object[]"; one that exits 0 with no audit fails; with `-PackageRoot` it runs from a copy that holds
the package only, the copy is gone afterwards and the package unchanged, and a program older than HEAD's commit is
refused; the readiness gate passes `-PackageRoot` and checks a signed package's signatures before the audit. Drills,
each red then green with the bytes restored: the audit script as it was at bfd57ed5 (red with the dry run's own text,
"No audit output written. STDOUT: System.Object[] STDERR: System.Object[]"); the arrays unflattened; the package run in
place; the gate passing no package; the signatures checked after the audit; the header read as "nothing" again; the
one-line audit read back as a string (red with the text testpc2 printed).

**Live proofs (package dc8700ea, `SAK-Utility-v0.9.3-dc8700ea-Windows-x64.zip`, SHA-256 616D7B69...F6F89DDD).** A, on
testpc2 as a standard user through the capture harness: the package installed to V:\SAK on a throwaway 512 MB VHDX
(`W:\fix4\space.vhdx` on the spare Samsung; W: pinned as the Samsung by model, serial and size,
the VHDX by its file, model "Msft Virtual Disk" and size 536870912 before it was formatted; claims tagged fix4), Build
Offline Bundle with the Kiosk / POS preset opened a warning box titled "Build Offline Bundle": "Not enough free space
for the work files: S.A.K.'s work folder is on V:, which has 304.0 MB free; at least 1.00 GB is needed. Free some
space on V:, or run S.A.K. from a larger drive."; with it closed, the status bar read "Build Offline Bundle: Not enough
free space ...". The VHDX was detached and removed. C, on testpc1 elevated through the capture harness: Check File
System on the stick D: (USB DISK 3.0, pinned by model, serial and size before and after) said "Drive D:
No errors found (read-only chkdsk)." and "Eject the drive in Windows before you unplug it."; the stick is still the
empty, healthy NTFS USBSTICK. The display was set to 1600x900 for the capture and back to 1024x768. D, on testpc2
elevated over ssh, as a hosted runner is, with the package's clean extract and a checkout at dc8700ea (the later
follow-ups applied to its working tree, so HEAD's time stays before the package's build): bfd57ed5's audit script on a
build-like folder with one stray program failed with the dry run's own text, "No audit output written. STDOUT:
System.Object[] STDERR: System.Object[]"; the fixed script on the same folder said "STDERR: Fatal: S.A.K. won't run as
administrator while W:\fix4\build-release\test_stray.exe is in its folder; it isn't part of S.A.K."; with
`-PackageRoot` it passed. That run found the one-line audit fault above. The build job's readiness sequence,
`check_release_readiness.ps1 -PackageRoot` with the workflow's pinned gitleaks and trufflehog, then passed the secret
scans, blocking patterns, PowerShell syntax, the accessibility check (the audit from a copy of the package,
elevated), style tokens, style literals, both magic-number checks (after ffe0e154 named the verdict line's groups,
which this run found), logged boxes, lizard, licenses, the tool manifest, the probe certifier self-test, the HFS image
validation and the three matrix checks; `verify_partition_manager_certification.ps1` then stopped with "Partition
Manager evidence does not match ... the evidence is for other code": B and C change Partition Manager's code, so the
evidence certified at d8c27a15 no longer applies until the full recertification. The two package smokes after it
(`verify_portable_release_smoke.ps1`, `run_portable_e2e_smoke.ps1`) passed, run on their own from the same clean
extract, elevated. A shallow clone first gave gitleaks three findings attributed to its base commit (the extension's
public key and two test fixtures, which `.gitleaksignore` pins by the commits that added them); with the whole
history they matched. The full build also found the live certifier's own source list missing `volume_check_outcome.cpp`
(d381e3cc).

**Gate on db04318a.** The Release build, 0 warnings; T2 labels 334 of 334; cert-tooling 8 of 8; the naming gate
passed (non-core 155 of 155 TUs clean, core 175 of 175 healthy, 21 ratcheted clean); clang-tidy with every check
over the 11 product files this round changed, 839 distinct first-party findings and none on a line this round added
or changed (the first full run found 25 there, trailing commas, a loop for `std::ranges::any_of`, a redundant lambda
parameter list and a const local that blocked a move, and the naming ratchet one, `drive_letter`; db04318a fixed
them); the 19 static gates; pre-commit over the 33 files changed since bfd57ed5; the static skip audit. Debug+ASan,
the binaries this round touches: test_app_installation_panel 12 passed, test_offline_deployment_worker 33,
test_package_internalization_engine 32, test_partition_manager_panel 156, test_partition_manager_core 455 (10
skipped, as in Release), test_check_disk_errors_action 21, test_partition_manager_controller 35, no failure and no
sanitizer report. Earlier runs of this gate also found the live certifier's source list (d381e3cc) and, run on
testpc2, the magic-number gate on `volume_check` (ffe0e154).

### Fix batch 3: what the screenshot retakes and the 1db87df4 recertification found (2026-11-13)

On the `fix3` branch from 1db87df4, one commit per item, each test drilled red with the fix broken and green
with every byte restored.

**iPerf3 server refusal.** Unelevated, a server on an address other PCs can reach said "iPerf3 server not
started: Windows Firewall did not add its inbound rule (The requested operation requires elevation (Run as
administrator).). Adding it needs S.A.K. running as administrator." Three faults: the status bar's permanent
widgets (the Standard label and Run as Admin) cut it off at "S.A", so the instruction was lost; netsh's own
sentence gave nested brackets and ".)."; and it named administrator rights as the cause even when S.A.K. was
elevated and the rule failed for another reason. Now (`bandwidth_tester.cpp`): unelevated, such a start is
refused before anything runs (no stale-rule sweep, no server process, no netsh) with "Run as Admin to start the
iPerf3 server: adding its firewall rule needs administrator rights.", leading with the action and naming the
status bar's button by its own text. Elevated, a rule Windows still does not add says "iPerf3 server not
started: Windows Firewall did not add its inbound rule: <netsh's words>." with netsh's trailing punctuation
dropped, so it ends with one full stop, and no claim of a cause. Loopback is unchanged: no rule, so no
administrator. The Bandwidth tab says it before Start Server is pressed: Start Server's tooltip ends "(requires
admin on this address, for its firewall rule: Run as Admin)", as Reset Network's says "(requires admin)", and the
stopped server reads "Server: Stopped (needs Run as Admin)", for a non-loopback Listen on address only.
Tests: `test_bandwidth_tester` (unelevated, refused at once with no process started and nothing late; elevated,
injected with `setElevatedForTesting`, the rule attempted and refused by the test hardware guard, netsh's reason
and no administrator claim; loopback unelevated starts; `serverNeedsElevation` for IPv4, IPv6 and loopback; the
message's punctuation for a reason ending in ".", ")", "!", ";", "...", spaces or nothing),
`test_network_diagnostic_panel` (the note on a LAN address and not on 127.0.0.1, and Start Server's refusal).
Drills: `iperf-no-up-front-refusal`, `iperf-sweep-before-refusal`, `iperf-loopback-needs-admin`,
`iperf-old-admin-claim`, `iperf-punctuation-kept`, `panel-no-admin-note`, `panel-note-ignores-loopback`.

**vhd.clear-disk-wipe on the 1db87df4 recertification.** Its step `refused_on_thin` failed: 9623ad18 moved Wipe
Disk's thin-provisioned refusal from Apply to the queue, so the step client reported "Not added to the queue: Wipe
Disk needs a full format, and Windows does not allow one on a thin-provisioned disk, such as a virtual disk file.
Nothing was changed." as Failed, while the row still asked for `failed` (an Apply that failed). The cert agent's
static check of every step against the queue refusals that 9623ad18, 66ecdd53, f5e55dfd, 51b318da and opsfix
moved found this one alone. The row body and the matrix generator now both say `refused` (the matrix regenerated,
never edited), and no matrix step expects `failed` any more; `expectedFailure` stays. The row's readback still
proves the thin disk unchanged: its raw table and its file manifest before and after. A refused step needs no
helper connection (`Test-PmStep`), which a queue refusal never makes. And so the class cannot recur silently: a
step that expected Apply to fail and was refused before Apply now reports "expected Apply to fail; it was refused
at queue: <text>" (or "at apply"), self-test `step-a-failure-refused-at-queue-says-so`. Tests:
`test_partition_manager_row_evidence` reads every row body's `Invoke-CertStep -Step ... -Expect` (to the end of
the call, past a multi-line `-Choices` table) and the matrix, and requires them to agree, this row a refusal in
both; it accepts a queue-time refusal for a `refused` step (no execution, no helper), names a matrix that still
asks for `failed`, and refuses a refused step whose client failed. Drills: `thin-row-body-expects-failed`,
`thin-matrix-expects-failed`, `evidence-wants-a-helper-for-refusals`, `body-reader-first-line-only`,
`step-client-plain-queue-wording`. Not drilled: the two call sites of the new wording (no local test reaches a
real queue refusal), only the function both call.

**Network Diagnostics' report test, a flake on the Debug+ASan nightly (43501912348, 1db87df4).**
`generateReportWaitsForARunningDiagnostic` failed "'driver.saw_message_box' returned FALSE". The test started a
real adapter scan (`scanAdapters`, off the GUI thread) and clicked Generate Report, counting on the scan to be
still running. Generate Report's click is connected `Qt::QueuedConnection`, and the scan's end reaches the
controller queued too (`QThread::finished`, then `removeOperation`): a scan that ended before the click put its
end ahead of the click in the queue, `sendPostedEvents` delivered it first, the report saw nothing running and
asked for details instead of saying a diagnostic runs. Forced: `QTest::qSleep(3000)` after the scan started
turned the old test red with exactly the nightly's failure. Now the diagnostic is one the test holds running: the
DNS cache read, whose one PowerShell call a `ScopedProcessFaultInjector` holds in its worker until the test lets
it go, after the click has been answered. The same forced 3 s sleep leaves the new test green, and letting the
read go before the click turns it red (drill `report-test-releases-before-the-click`, red then green with every
byte restored). Fifty runs of the whole suite under load (18 CPU burners on a 20-thread PC, 36 minutes): 50
passed.

**The same suite started real servers.** `listenOnStartsOnTheDefaultRouteAndRemembersEachServer` pressed Start
Server for both servers for real: the nightly's log shows netsh.exe and powershell.exe ("QProcess: Destroyed while
process ... is still running") and "Failed to add firewall rule for port 5201: " with nothing after the colon, and
an elevated run would have added a real inbound firewall rule to the PC. Start Server now reaches the
controller's `setServerStartRecorderForTesting` seam in that test, which records which server, port and address
it was asked for and starts nothing; the test checks the iPerf3 server was asked for 10.8.0.2 and the LAN server
for 192.168.1.20, that no QProcess exists under the panel, and, as before, that each address is remembered for
its own server. The empty reason was netsh stopped mid-run (its QProcess destroyed with the panel), which exits
with no output: `BandwidthTester::netshFailureReason` always says why (netsh's words, or "netsh was stopped before
it finished", or "netsh exited with code N and said nothing"), for the add and the delete. Sweep: the guard was
built, for one run and never committed, to print every process the suite starts; after this change
`test_network_diagnostic_panel` starts three, all `iperf3.exe -c 127.0.0.1 -p 5201` clients from the three
bandwidth-button tests, which point at loopback where nothing listens on purpose (refused at once, no traffic off
the PC); no netsh, no PowerShell, no server; `test_network_diagnostic_controller` starts none. Drills:
`controller-starts-the-iperf3-server-anyway`, `netsh-stopped-says-nothing`.

**Check File System on an NTFS USB stick (the capture `partition_manager_check_fs_unplug_note`).** It failed
with "Repair-Volume : A snapshot error occurred while scanning this drive. Run an offline scan and fix. Activity
ID: {...}". Confirmed on testpc1's stick (D: USBSTICK, USB DISK 3.0, removable, elevated): `Repair-Volume -Scan`
throws FullyQualifiedErrorId `StorageWMI 43012,Repair-Volume`, `chkdsk D: /scan` exits 11, and plain `chkdsk D:`
says "Shadow copying the specified volume is not supported ... Running CHKDSK in read-only mode" and exits 0: the
online scan reads a volsnap snapshot and Windows takes none of a removable drive. The opsproof check-ntfs row ran
on a fixed VHD, never on a stick. Now (`volumeScanStatement`): an NTFS volume Windows calls removable is locked
(`Sak.ScanVolumeLock.LockAndDismount`: FSCTL_LOCK_VOLUME, which fails while any other handle is open, so a drive
in use is refused "D: is in use, so it was not checked. Close the files and programs using it, then check it
again. Nothing was changed."), dismounted, the handle closed so chkdsk takes the volume itself, and read by chkdsk
with no /f, /r, /x or /scan. Its result is one of three: exit 0, no problems found; problems found ("chkdsk found
problems on D: Reading only, it fixed none of them (exit 3).", from chkdsk's own "found problems", "found
errors", "Errors found" or "is corrupt"); or "chkdsk could not check D: (exit N): <its last line>". A fixed NTFS or
ReFS volume keeps `Repair-Volume -Scan`, and a snapshot it cannot take (StorageWMI 43012) reads "Windows could not
take the snapshot it reads D: through, so D: was not checked. Nothing was changed.": a read-only check does not
pass on "Run an offline scan and fix" as its own advice. The 15 s settle wraps both routes, passed or failed.
Messages: `PartitionExecutor::scriptFailureReason`, which the elevated path already used, drops a cmdlet's name
("Repair-Volume : "), "Activity ID: {...}" and PowerShell's "Exception calling ..." wrapper, and the in-process
path (S.A.K. itself elevated) now gives the same words (`localFailureMessage`) instead of the whole of standard
error. The unplug note, shown with the finished result, reads "Eject the drive in Windows before you unplug it."
instead of "Wait a few seconds after this finishes before unplugging the drive." Sweep of where PowerShell error
text reaches the person: in Partition Manager, every script failure goes through `scriptFailureReason`, on both
paths; outside it, Quick Actions' Check Disk Errors had the same snapshot failure on a stick, fixed separately
(below), and the other paths that show a process's standard error each have their own (below).
Tests: `test_partition_manager_core` `generatedScripts_volumeScanOnARemovableDriveNeedsNoSnapshot` (Windows
PowerShell 5.1 runs the generated script against stand-ins for Get-Volume, the lock, chkdsk and Repair-Volume:
the lock before chkdsk and no Repair-Volume; in use refused with chkdsk never run; problems found; not checked; a
fixed drive's snapshot error in S.A.K.'s words; no /f, /r, /x or /scan anywhere); `test_partition_os_migration`
(a captured snapshot error and a captured in-use refusal, both paths); `test_partition_manager_panel` (the note);
and the elevated `test_raw_partition_write` `readOnlyCheckWithoutASnapshotLocksAndWritesNothing` (in CI's
must-run-elevated lists): on a 600 MiB VHDX through Windows itself, the fixed route runs Repair-Volume -Scan and
settles, the forced removable route runs chkdsk read-only, finds no problems and settles, a file held open makes
it "in use" with chkdsk not run, and the file's SHA-256 is unchanged; with SAK_TEST_REMOVABLE_NTFS_LETTER it also
checks a real removable drive, expecting SAK_TEST_REMOVABLE_NTFS_EXPECT (none, problems or in-use). testpc1, its
stick, elevated: none (exit 0, "found no problems"), in-use (a file held open on the stick: the plain refusal,
chkdsk not run), the whole suite (20 passed), problems (one file record on the stick deliberately damaged by
zeroing its FILE signature, confirmed first by a separate read-only chkdsk, exit 3, "Errors found. CHKDSK cannot
continue in read-only mode."; S.A.K. said "chkdsk found problems on D: Reading only, it fixed none of them (exit
3)."), then the stick reformatted to an empty NTFS USBSTICK with its 4096-byte clusters and checked again: no
problems. Each run settled 15 s. Drills: `removable-ntfs-takes-the-snapshot-scan`,
`removable-check-skips-the-lock`, `chkdsk-problems-said-as-not-checked`, `snapshot-error-passes-on-windows-advice`,
`cmdlet-name-reaches-the-person`, `activity-id-reaches-the-person`, `in-process-failure-gives-all-of-stderr`,
`unplug-note-says-after-this-finishes`; on testpc1, `stick-takes-the-snapshot-scan` (the stick's own run red with
the snapshot error) and `lock-refusal-not-called-in-use`.

**APFS Resize dialog (the capture `partition_manager_resize_apfs_refusal`).** The target size went down to 1 MB
and Add to Queue then refused the shrink ("S.A.K. cannot shrink APFS partitions"), and the dialog said "Windows
online resize cannot move partition start", which is not how an APFS partition is resized. The size bounds now
come from the queue's own rule (`resizeDirectionQueueable`, which asks `PartitionFileSystemRegistry::
windowsResizeBlocker`, the rule the safety validator applies, about a 1 MB step each way; ext is resized by
S.A.K.'s own tools both ways): an APFS partition starts at its own size and grows only, and a FAT32 or exFAT one,
which Windows neither shrinks nor grows (F4), keeps its size, with the reason in place ("Windows cannot shrink or
grow FAT32 or exFAT partitions. ..."; for an APFS partition with nothing after it, "S.A.K. grows an APFS partition
only into free space that follows it, and there is none after this one."). The Windows online resize note is for
NTFS and ReFS only; other file systems read "Queued only until Apply." The size format stays the panel's own
("1.00 GB" next to "1.0 MB" is deliberate, review 4, `test_one_byte_format`): not offering 1 MB is the fix.
Every file system checked: `resizeOffersOnlySizesTheQueueTakes` opens Resize for NTFS, ReFS, FAT32, exFAT, APFS,
ext4 and HFS+ and requires the smallest and the largest size offered to be sizes the queue takes (one the queue
resizes neither way, such as HFS+, is offered only its own size, or no Resize at all);
`resizeGrowsAnApfsPartitionOnly` (minimum the current size, a grow accepted, no Windows online resize text) and
`resizeSaysWindowsCannotResizeFat32` (one size only, the reason, no Add to Queue). Drills:
`apfs-offers-sizes-below-its-own`, `fat-offers-a-grow`, `apfs-says-windows-online-resize`,
`fixed-size-gives-no-reason`.

**Change Partition Type ID on GPT (the capture `partition_manager_type_id_prompt`, 446 px).** The prompt "New GPT
type GUID, such as {ebd0a0a2-b9e5-4433-87c0-68b6b72699c7}:" broke the GUID at a hyphen. The example is now on a line
of its own ("New GPT type GUID, such as the basic data type:" then the GUID) in a label that never wraps:
QInputDialog turns word wrap on when it first lays itself out, so the prompt is laid out first and wrap then turned
off, and the dialog is never narrower than the GUID. Its hyphens are plain, so a copy is the GUID itself (no U+2011),
and the label is selectable by mouse and keyboard. Test `typeIdPromptKeepsTheExampleGuidWhole`: the GUID on the last
line with plain hyphens, the label selectable and unwrapped, and the dialog made 446 px and 200 px wide still as
wide as the GUID at its own font. Drills: `type-id-prompt-wraps`, `type-id-guid-in-the-sentence`,
`type-id-label-not-selectable`.

**Fit checks for this batch's texts, and the status bar.** The texts items 5 to 7 added fit where they are shown
at 1024 and 1280 px: `newCheckTextsFitTheResultBox` (Check File System's results on a USB drive: in use, the
snapshot one and problems found, each with the eject note), `newResizeTextsFitTheResizeDialog` (the FAT32 and APFS
reasons) and `newTypeIdPromptFitsItsDialog`. Each dialog is narrower than a 1024 px screen less the frame
allowance, and no label is cut off (a wrapped one has the height its text needs at its width; an unwrapped one the
width of its longest line). The offscreen test platform draws every glyph as a box as wide as the font is tall,
about twice a real font's width, so these are conservative. The status bar: a timed message
(`QStatusBar::showMessage`, which every panel's status message with a timeout uses) is drawn only up to the bar's
first visible permanent widget (`QStatusBarPrivate::messageRect`). On the AI Assistant tab that is the AI status
label, an expanding `ElidingLabel` that took the free space: at 1280 px the message had about 77 px, so every timed
message there was cut after a dozen letters, in every build with the AI Assistant. The label is shown only on that
tab, so the iPerf3 refusal on the Network tab was limited by the Theme, Standard and Run as Admin widgets instead.
Now `MainWindow::updateAiStatusBarVisibility` also requires the bar to have no timed message, and runs again on
`QStatusBar::messageChanged`: worked out afresh each time, never toggled, so a message replacing a message keeps it
aside, a message clearing brings it back, and a message on another tab, where the label is not shown, does not show
it. Its neighbours are right-aligned, so nothing moves but the label. The capture's pictures were taken with the
label hidden and are not affected. Measured, `iperfAdministratorMessageFitsTheStatusBar`, with the AI label present
before the message: the text's width in Segoe UI at the theme's size as Windows itself draws it (GDI,
`GetTextExtentPoint32W`), against the message's room in the laid-out bar. At 1280 px the room is 739 px: the iPerf3
refusal needs 522 px and the longest other timed message ("Disk inventory changed while the operation was being
reviewed. Refresh and confirm it again.") 545 px, both whole. At 1024 px the room is 483 px: their leading clauses
fit ("Run as Admin to start the iPerf3 server", 225 px; "Disk inventory changed while the operation was being
reviewed.", 373 px), and by this measure the last 39 and 62 px are cut. The room is measured with the box glyphs,
which make the Theme, Standard and Run as Admin widgets wider than they are on screen, so the real room is larger
and the cut smaller or none. `aiStatusLabelStandsAsideOnlyWhileAMessageShows` covers the label's state. Drills:
`ai-label-stays-beside-a-message` (the measure fails at 77 px), `ai-label-not-told-of-messages`,
`resize-reason-not-wrapped`. Not drilled: the result box is Qt's own QMessageBox, which wraps any text, a long
unbroken word included (a drill that made the eject note one 85-character word left it fitting), so nothing in
S.A.K. can cut it; that test stands as the measurement.

**Keyboard route in Partition Manager (testpc1 and testpc2).** After a click on a disk map tile the focus stayed
on "Partition disk map", Tab went Log > Disk 0 tile > Disk 0 partition 1 and never to the disk table, and Up and
Down did nothing among the tiles. Cause: the map is drawn again on every selection (`rebuildDiskMap`, hide and
`deleteLater`), so a clicked tile, which took the focus (`Qt::StrongFocus`), was deleted under it; the focus fell to
the map's scroll area, and the new tiles came at the end of the window's tab order. Now nothing in the map takes the
focus (tiles and segments have no focus policy, the scroll area `Qt::NoFocus`), so it looks the same and has no
focus ring; a click on a tile or segment, and its menu, give the table the focus at the row selected
(`selectTargetFromMap`), wherever the focus was (the tab bar, testpc2; a control in the panel; the map, testpc1).
The table is the keyboard route: Tab moves on from it (`setTabKeyNavigation(false)`, so not along a row's seven
cells), the arrow keys move between rows, and Shift+F10, the Menu key and Windows' own keyboard menu request open
the current row's menu, the one a right-click on it opens (`eventFilter`, `showCurrentRowContextMenu`; for
Windows' own request, whatever position it names). Checked: no `setTabOrder` and no `setFocusProxy` in the panel;
the map's row frames and bars take no focus. Tests: `keyboardReachesTheDiskTableFromEveryControl` (the panel as a
page of a tab widget: Tab and Shift+Tab from the tab bar and from every focusable control reach the table, every
stop inside the panel), `tabMovesOnFromTheDiskTableAndBack`, `mapClickGivesTheDiskTableTheKeyboard` (tile and segment clicks with the focus first on the tab bar or a ribbon
button, then Tab and Shift+Tab, and a tile's menu closing), `keyboardOpensTheRowMenuARightClickOpens`. Drills:
`map-tile-takes-the-focus`, `map-click-leaves-the-keyboard-behind`, `table-tab-walks-the-cells`,
`table-menu-key-not-handled`, `map-scroll-area-is-a-tab-stop`, `table-out-of-the-tab-order`. Sweep of every main
tab on testpc1 (offscreen, the main window built there, since it builds every panel, disk inventory included; a
diagnostic never committed): Tab from the tab bar reaches the page's main list or table on File Management
(Category Mappings Table), Partition Manager (Pending operations, then the disk table), Benchmark and Diagnostics
(SMART Health Table), Email Tools (Email Folder Tree), Application Management (Package Search Results) and Network
Management (Ping results); Backup and Restore, Image Flasher, Help and Support and About have none. Not the same
cause, so not changed here: on the AI Assistant tab Tab stops in the message box, which takes Tab as text (Ctrl+Tab
leaves it); and from the tab bar Tab first visits its scroll arrows and the status bar's Theme button.

**Check Disk Errors on an NTFS USB stick, from the same code as Check File System.** Found in item 5's sweep:
Quick Actions' Check Disk Errors counts a removable drive as scannable and ran only `Repair-Volume -Scan`, so on a
stick it reported "Scan failed (A snapshot error occurred while scanning this drive. Run an offline scan and
fix.)", passing on Windows' advice and checking nothing. One implementation now, three statements in
`PartitionScriptBuilder` that both build from: `volumeScanTargetStatement` (the drive, its Get-Volume, and whether
it is NTFS on a drive Windows calls removable), `onlineVolumeScanStatement` (Repair-Volume -Scan, a StorageWMI 43012
in S.A.K.'s words), and `readOnlyVolumeCheckStatement` (lock, dismount, chkdsk without /f, its verdict in
`$sakScanVerdict`: None, Problems or NotChecked, the lock's refusal unwrapped from "Exception calling ..."). Check
File System's `volumeScanStatement` is now those three; Check Disk Errors' `buildScanVolumeScript` runs the target,
then the read-only check for a removable NTFS drive or the online scan otherwise, each inside the 15 s settle, and
reports the read-only verdict as "ReadOnlyCheck": "Drive D: (check) No errors found (read-only chkdsk)", "Drive D:
(warning) Errors found by a read-only chkdsk, which fixed none of them" with "Repair recommended", or "Drive D: - Not
checked (D: is in use, so it was not checked. ...)". Tests: `test_check_disk_errors_action`
`aRemovableNtfsDriveGetsCheckFileSystemsReadOnlyCheck`, `aRemovableNtfsDriveNotCheckedSaysWhy` and
`aFixedDriveKeepsTheOnlineScan` (Windows PowerShell 5.1 runs Check Disk Errors' script against stand-ins for
Get-Volume, the lock, chkdsk and Repair-Volume, and the action's own parser makes the report), and
`bothChecksAreBuiltFromTheSameStatements` (each script contains the shared statements verbatim); the elevated
`readOnlyCheckWithoutASnapshotLocksAndWritesNothing` runs the real action (`OneVolumeCheckDisk`, its volume list
narrowed to one) over the VHDX, online, forced removable and in use, and over the stick by
SAK_TEST_REMOVABLE_NTFS_EXPECT. testpc1, its stick, elevated, Check File System and Check Disk Errors each: none
("Drive D: (check) No errors found (read-only chkdsk)"), in use ("Drive D: - Not checked (D: is in use, so it was not
checked. ...)", the plain sentence), the whole suite (20 passed), problems after one MFT record was damaged again
("Drive D: (warning) Errors found by a read-only chkdsk, which fixed none of them"), and none again after the stick
was reformatted to an empty NTFS USBSTICK; the VHDX's online route and every route settled. Drills, each turning both
callers' tests red where the part is shared: `shared-removable-test-broken`, `shared-problems-not-recognized`,
`shared-snapshot-words-dropped`, and Check Disk Errors' own `check-disk-read-only-verdict-unreported`. Not drilled
locally: the lock's refusal unwrapped, since a stand-in throws plain text; testpc1's in-use run shows the plain
sentence in both reports.

**One cleaner for PowerShell errors a person reads.** `PartitionExecutor::scriptFailureReason`'s cleaning is now
`sak::readablePowerShellError` (process_runner), which it calls: the error's message without the lines after it
("At line:", "+ ..."), the cmdlet's name in front, a Write-Error's position in front (from a -Command script that
is the whole script, then " : "), a Storage cmdlet's "Activity ID: {...}", or PowerShell's "Exception calling ..."
account of a .NET method's exception. Applied only where PowerShell error text reaches a dialog, a status line or
a report, with no other change to those paths: the DNS cache read (`DnsDiagnosticTool::cacheReadFailureMessage`,
the Network panel's error), a restore point that failed (`RestorePointManager`'s failure message; the once-a-day
limit is still read from the whole text), the bootable USB's drive-letter query (`WindowsUSBCreator::
driveLetterQueryFailure`, its error), Check Disk Errors' drive with no result (its report), and Partition Manager's
inventory scan (`StorageInventoryWorker::scanFailureWarning`, shown on the disk map). Each is shown with a record
captured on testpc1 as S.A.K. runs PowerShell (no console, output redirected; read-only: a DNS name not cached, disk
number 99, the restore point script with a type Windows refuses, so none was made, and Repair-Volume -Scan of the
stick): `test_process_runner` `readablePowerShellErrorKeepsOnlyTheMessage` (all of them, and the in-use refusal),
`test_dns_diagnostic_tool` `cacheReadFailureSaysWhyInReadableWords`, `test_restore_point_manager`
`aFailedCheckpointSaysWhyInReadableWords`, `test_windows_usb_creator` `driveLetterQueryFailureSaysWhyInReadableWords`,
`test_check_disk_errors_action` `aDriveWithNoResultSaysWhyInReadableWords`, `test_partition_manager_core`
`inventoryScanFailureSaysWhyInReadableWords`. Left as they are, since none shows a PowerShell error record to a
person: `network_adapter_admin`, `wifi_setup_script` and `ethernet_config_manager` (netsh's own text),
`microsoft_defender_action` (MpCmdRun's), `optimize_power_settings_action` (powercfg's), `backup_bitlocker_keys_action`
(the log only), the USB creator's disk-safety probe (it shows `$_.Exception.Message`, which has neither a cmdlet's
name nor an Activity ID: captured, "No MSFT_Disk objects found with property 'Number' equal to '99'. ...") and its
volume-label and 7-Zip lines (the log), `thermal_monitor`, `uninstall_worker`, `verify_system_files_action`,
`reset_network_action`, `generate_system_report_action` and Partition Manager's controller output (the log only),
and the elevated helper's "Failed to start elevated PowerShell" (PowerShell did not run, so there is no record). Drills:
`cleaner-keeps-the-cmdlet-name`, `cleaner-keeps-the-write-error-script`, `dns-shows-the-whole-record`,
`restore-point-shows-the-whole-record`, `usb-drive-letter-shows-the-whole-record`,
`check-disk-no-result-shows-the-whole-record`, `inventory-warning-shows-the-whole-record`.

**clang-tidy on what this batch changed (item 13, part one).** The full check set of `.clang-tidy`, run over the
13 product files this batch changed, reported 1086 distinct findings at fe6af332, 10 of them on lines changed since
1db87df4: redundant `()` on three lambdas and two missing trailing commas (the disk map's activation lambdas, the
status bar's `messageChanged` slot), two `const` locals that stopped a return's automatic move
(`netshFailureReason`, `scanFailureWarning`), the nested `?:` of Resize's 1 MB probe, now `resizeProbeTarget`, and
two `static_cast`s of `QEvent` in Partition Manager's `eventFilter`, now `isKeyboardMenuRequest`, which checks the
event's type first and then casts with `dynamic_cast`, checked for null. Behaviour unchanged (the item 6 and item 9
tests pass as they were; drill `keyboard-menu-request-ignores-the-menu-key` turns the item 9 test red). After: 1076
distinct findings in those files, none on a line changed since 1db87df4. The naming gate is the project's tidy gate
and passes; the rest is the files' own older debt.

**The AI Assistant's message box held Tab (item 12, from item 9's sweep).** Tab in "AI message input" typed a
tab character, so the keyboard could not leave the box by Tab (Ctrl+Tab could): a keyboard trap, and nobody types a
tab into a chat message. The box (`QPlainTextEdit`) now has `setTabChangesFocus(true)`: Tab and Shift+Tab move the
focus on and back. Enter, Ctrl+Enter and Up/Down go through the panel's own key filter (`composerKeyAction`) before
the box sees them and keep their meaning. Nothing is drawn differently, so the AI tab's pictures stand. Test
`tabMovesTheFocusOffTheMessageBoxAndBack`: Tab moves the focus off the box and Shift+Tab brings it back with the
draft untouched, Ctrl+Enter adds one line and no tab, and Enter with nothing typed sends nothing and adds no line.
Drill: `ai-message-box-keeps-tab`. The item 9 sweep, run again on testpc1 with this build and now noting whether Tab
gets back to the tab bar: on the AI Assistant tab Tab goes AI run details > the transcript > AI message input >
Attach and on, back to the tab bar in 16 stops (before, it stayed in the message box); every other tab as before.

**The inventory scan tests' margins (item 13, part two).** `inventoryScan_aSlowScanThatKeepsMovingFinishes`
failed once on the workstation while a package was being zipped beside it: its stand-in stepped every 500 ms
against a 1.5 s quiet limit, and the limit's clock starts with the PowerShell process, so a PowerShell slow to start
on a loaded PC spends the headroom before the first step. The product's own quiet limit is 90 s
(`kInventoryScanIdleLimitMs`): this was the test's margin, not a product risk. Now: 250 ms steps against 3 s (twelve
steps of headroom, and room for a slow start), 32 steps that run past 2.5 times the limit, which the test requires;
`inventoryScan_aScanThatGoesQuietDidNotFinish` 3 s instead of 1.5 s, so a slow start still writes the first step
the warning names; `inventoryScan_aScanPastItsCeilingDidNotFinish` a 4 s quiet limit against 200 ms steps (it was
2 s) and the ceiling at 6 s (it was 3 s), so the ceiling and not a slow start stops it;
`inventoryScan_aCallPastItsOwnLimitSaysWhichStep` allows 20 s (it was 9 s) against a call that would run 120 s;
`inventoryScan_quietIsLoggedAndStoppedAtNinetySeconds` logs every 1 s (it was 100 ms, back to back with the check
that it did not log twice) and reads the seconds it counts as a number. The others have no timing or wide margins
(the slow-call test's 8 s limit against a 1 s heartbeat). Load runs on testpc1, the ten inventoryScan_ functions
20 times with a busy loop on each of its 12 logical processors and a zip loop beside them, the same load both
times: 0 of 20 runs failed before the change and 0 of 20 after; the single failure on the workstation did not reproduce there, and the wider margins hold under the same load.

### UI review round 9: review 4's findings and the screens no picture had covered (2026-11-07)

From the independent review of round 8's pictures (`ui-review\recheck4.md`: two regressions and 28 new findings) and
the coordinator's item list, on dev at a4049894. Every item was confirmed on that commit first. Every fix has a
test, and every test was drilled red with its fix broken in the source, one guard at a time, by a script that
restores every byte and touches the file. 78 guards, each red in the end. Eight did not go red on their first run.
Y2's pending suite steps survived because the change was not one (see Mediums); it and its test were taken out. Y9
survived because offscreen, without the theme, a row is short enough that the old list's minimum height held three;
the test now applies the theme first, and the old code then shows two whole rows in 74 px. Y13 survived because the
target list fitted the offscreen window even with the page stack as tall as its tallest page; the test now also
checks that the stack asks for the height of the page it shows. Three Y3 guards changed one colour of a redrawn icon
and the rest of the drawing carried it (light AI Assistant, dark Backup and Restore, dark Partition Manager); each
now restores the whole old drawing and goes red. The dark stethoscope tube's guard survived even with the whole old
drawing restored (56% of the icon's pixels at 3:1), which is why the quarter rule below was added; with it, red. One
guard (light Partition Manager) first failed to build because the test executable was still locked by the run before
it; rerun, red. The guards of the functions split for lizard (Y13's page fitting, Y17's two checks, Y18, Y21 and
Y23) ran on the split code.

**Mediums.**
- RG4, the AI workflow picker's list. Qt's Windows styles open a combo box's list at the box's own width, and
  round 7 had taken out the 420 px minimum, so the list cut its names behind its scroll bar and its 18 rows ran
  39 px past the window. The AI page's five pickers are now WindowFittedComboBox: the list opens at its widest
  entry's width (the view's own measure of its items, its frame and, when the rows scroll, its scroll bar), capped
  at the window, and keeps inside the window, beside the field where it fits and otherwise on the roomier side, cut
  to fit. The field ends a name too long for it in an ellipsis (DF11's rest: with the side panel's scroll bar
  beside it the picker cut "Technician Service Report (5 phas" through a glyph); the whole name is in the list and
  the tooltip.
- Y1, disabled menu entries. The theme's QWidget colour applied to every menu entry, so a disabled one kept the
  enabled label and only its icon faded; Convert Dynamic Disk to Basic on a basic disk read as usable. QMenu::item:
  disabled now takes the disabled label's colour, #606f85 on the light menu and #94a3b8 on the dark one, as a
  disabled button's label does. It is in the application's style sheet, so every menu and context menu has it.
- Y2, "Downloading Windows UUP files..." in emerald #059669, 3.60:1 and 3.89:1. Both ISO dialogs' download phase
  takes the success text token (#117f3a light, #16a54b dark); the emerald token had no other user and is gone.
  The purple and running-blue phase colours reach AA in both themes and are now held by the test with it. The
  sweep of raw colour tokens used as text found the benchmark suite's pending steps in the disabled-text token,
  which looked like #94a3b8 (2.56:1) on the light page. Not a defect: a style sheet takes that token as
  palette(midlight), the muted colour, as it takes the muted token, so the steps already read at the muted
  colour. A change to the muted token and its test survived the drill for that reason and were taken out.

**Byte formatting (Y10, X7).** Six formatters became one: sak::formatBytes in format_utils.h ("512 B", "1.5 KB",
"4.88 GB", "7.28 TB": KB and MB to one decimal, GB and TB to two), with a qint64 overload that shows a negative
size as such. formatBytesCompact, the backup wizard's own GB formatter ("4.9 GB", "0.0 GB"), the AI page's integer
"(3 KB)", Advanced Search's "242 bytes", Partition Manager's own precision constant and a dozen local
QString::number(.../1024...) sites in the workers, the ISO tools, the flasher and the reports now call it.
test_one_byte_format reads every string literal under src/ and include/, comments left out, and refuses one that
puts a byte unit after a placeholder ("%1 MB") or after a number built in code (" MB"), which is how a size is
formatted by hand, so a seventh cannot appear; rates ("MB/s"), spin box suffixes and nine messages that name a
setting in the unit it is set in ("File limit: %1 MB") are listed in it with the reason. Tests that pinned the
old wording ("0 bytes", "500 bytes/s", "Total size: 42 bytes", "60 bytes / 100 bytes") pin the one style now.

**Wording (Y11, Y19, Y20).** "WiFi" was in 88 string literals; it reads "Wi-Fi" in all of them, and the adapter
type the data keeps ("WiFi" in JSON exports, the AI tools' arguments and comparisons) is shown through
sak::adapterTypeLabel. The backup and restore pages that keep every adapter's IP settings say "Network Adapter
Settings" and "network adapters", the backup's button is "Scan Adapters", and the restore says "network settings
for 'Wi-Fi'". test_user_text_spelling refuses "WiFi" and a lowercase "ethernet" in any string literal (a Settings
address such as ms-settings:network-ethernet is not wording). Y20's rest: "Found 1 saved Wi-Fi profile" has no
full stop; Email Inspector says "3 results" as its list does; Compare Panes lists only the sections with entries
and says when both panes match; Space Analyzer hides a Type column with one value in every row; Copy Partition's
review says a raw device or image target is "as large as the source" (was "custom/unknown"); and Copy Disk and
Migrate OS name a disk "Disk 1 (\\.\PhysicalDrive1)" in both the bar and the summary.

**Lows.**
- RG5: a partition with no letter showed "*:" in its floor-width segment. The review bars name it as Windows
  does: "EFI", "MSR", "Recovery", else "Partition N".
- Y3: every tab icon now has most of its pixels at 3:1 on its tab in both themes, read pixel by pixel as the
  reviewer reads them; round 8's test held only four on the light tab. Light: AI Assistant (0% at 3:1 offscreen; the
  reviewer never saw it unselected), Help and Support, About, Partition Manager, Email Tools and Network Management
  are drawn in darker tones, with the old drawings kept as the "-dark" files the dark theme picks. Help's question
  mark and About's "i" are drawn bolder so the selected tab's white drawing still has a glyph-shaped hole (with the
  darker discs, the anti-aliased glyph fell under the near-white floor and the selected icons became blank discs,
  which the test caught). Network Management's outline was a quarter pixel wide at 20 px, all anti-aliased edge; it
  is a whole pixel. Dark: Partition Manager and Network Management lighter, Backup and Restore's arrowhead a lighter
  blue (its share was 50%), and Benchmark and Diagnostics' stethoscope tube drawn in light grey at the light
  drawing's width (it was #36404d, about 1.3:1 on the dark tab). The tube is a small part: with the old drawing the
  whole icon still had 56% of its pixels at 3:1, and its drill survived. The test now also reads each quarter of an
  icon that holds a tenth of its ink and wants a third or more of that quarter's pixels at 3:1, so no part of a
  drawing can be mostly lost behind the rest: the old tube's quarter read 0.15, and every drawing now reads 0.41 or
  more (light Benchmark and Diagnostics 0.41 and Partition Manager 0.42 are the least). A third, not a half, is a
  judgement: a quarter's share is not the whole icon's, and half would ask round 8's approved light drawings to be
  redrawn again. Offscreen readings (whole icon, weakest quarter), light then dark: light AI Assistant 0.79 and
  0.70, Backup and Restore 0.65 and 0.58, File Management 0.96 and 0.93, Partition Manager 0.61 and 0.42, Image
  Flasher 0.81 and 0.75, Benchmark and Diagnostics 0.62 and 0.41, Email Tools 0.57 and 0.55, Application Management
  0.58 and 0.50, Network Management 0.86 and 0.83, Help and Support 0.75 and 0.68, About 0.88 and 0.87; dark AI
  Assistant 0.81 and 0.70, Backup and Restore 0.51 and 0.47, File Management 1.00 and 1.00, Partition Manager 0.88
  and 0.81, Image Flasher 0.82 and 0.75, Benchmark and Diagnostics 0.71 and 0.51, Email Tools 0.61 and 0.60,
  Application Management 0.88 and 0.83, Network Management 0.89 and 0.88, Help and Support 0.87 and 0.87, About 0.80
  and 0.78. Dark Backup and Restore is the closest to the bar; its remaining misses are the anti-aliased edges of
  its ring. Panel headers follow the theme as the tabs do.
- Y4: an enabled button icon is a one-colour glyph in its button's label colour (white on the toned buttons),
  through the same toneGlyphPixmap the selected tab uses, so Attach, Instructions and Clear look alike.
- Y5: the File Explorer details pane's text, headings and preview start at one inset, 12 px; a styled label
  indents its text by half an "x" unless told not to, which put the headings 6 px right of their lines.
- Y6: only the active pane's footer says "Active pane"; the other is reset to its own summary.
- Y7: Advanced Search's preview is set in Consolas, so its line numbers line up.
- Y8 and Y16: tables size their columns to what they hold and give one column the rest (fitColumnsToContents):
  the backup's Installed Applications, App Data and network adapters, the restore's folders, network adapters
  and applications, Advanced Uninstall's Publisher, the SMART table and the Vulnerability Scanner, whose
  Published column shows the day and whose recommendations wrap whole (a word-wrapping delegate sizes the row).
- Y9: the ISO builds list shows four whole rows in every state.
- Y12: one primary button per surface: File Organizer's and Duplicate Finder's pages, Application Management,
  the email file scan (Open Selected) and the flasher, whose Settings and Back are secondary. The raw flash's erase
  confirmation has a red Yes and No as its default, as Batch Uninstall's destructive action is red.
- Y13: Image Flasher's step buttons have their own row above the Log switch, and the page stack is as tall as the
  page it shows, so the target list ends above the row.
- Y14: Check Disk says one sentence per drive (the raw "NoErrorsFound" is gone); Optimize Power names Windows'
  "High performance" plan as Windows does.
- Y15: the AI status bar says "Last turn: ..." and "Session: ...".
- Y17: Resize/Move says the Support text once, full width, with no label beside it.
- Y18: the flasher settings have one field column, the widest label's, and give each unit once ("Buffer size:"
  with "64 MB").
- Y21: every page's first group box or table sits 12 px inside its pane. The four the review named (Benchmark and
  Diagnostics, the network adapters, File Organizer, the Vulnerability Scanner) and, found by the same test, the
  eleven network tool pages, Wi-Fi Manager and App Installation's Online Install and Offline Deploy tabs. The File
  Explorer is left out: it is a file manager's shell (sidebar, panes, details pane) laid out to its own 8 px gaps,
  with no group boxes.
- Y23: until Scan SMART has run, the Thermal drive row says "N/A - not read yet; Scan SMART reads it", not "not
  reported by this PC".
- Y24: the restore's two option boxes share one width (made good after review 5's first pictures; below).
- Y25: the workflow pane's document no longer repeats the pane's title as its H1.
- Y26: a score bar is blank until there is a score and no longer names the baseline; the Score line names it
  ("baseline Samsung 980 PRO = 1000"); CPU lists its two results one a line.
- Y27: a finished backup leaves only Finish (no Cancel, no spent Start Backup); going back from the page gives
  the earlier pages their Cancel again.
- Y28: a path in the Details pane carries a zero-width break chance after each backslash and a word joiner after
  each hyphen, so "C:\SAK-Samples\Docs" breaks after a backslash, not at "SAK-"; detailsText() and a copy strip
  them, so what is copied is the path as given (round 8's "no character is inserted" no longer holds on screen,
  and holds for everything that leaves the pane). The data recovery review's path takes the same marks.
- N9: a Store app with no O= in its certificate's subject is named by its package manifest's
  PublisherDisplayName, as the Store names it, not "CN=5699BA41-...".
- S22: the hidden File Explorer sub-tab no longer posts "Explorer loaded 32 items" to the status bar while File
  Organizer shows; a panel forwards status only while visible.
- DF11's rest is under RG4.

**Not defects, and judgement calls.** Y22 (a 100% bar beside finished messages): the bar holds at 100% for 1.5 s
and then hides; the pictures were taken inside that hold, and the disk-menu shot follows a right-click that came
within it. No change; review 5's pictures are taken after the hold. One byte style app-wide, "B", short as the
lists already were, and a progress line's "60 B / 100 B" with it. The download phase is success green, as the item
list said, rather than a new informational colour. "*:" is replaced by real names rather than left blank: a
technician reading a migrate bar needs to know which sliver is the EFI partition. The Support text is full width
without a label rather than top-aligned beside one: it is a sentence, not a value. Y28's marks are invisible
characters in the text shown, not a custom text layout: Qt's line breaker follows Unicode's rules, which allow a
break after a hyphen and none after a backslash, so the marks are the smallest change that breaks a path where a
person would, and they never leave the pane. Y12: one primary per surface, the action that does the surface's
work; Clear All and other destructive or secondary actions are secondary or danger-toned.

**Before the push.** The suites these changes reach, then the T2 labels three times at -j 6, 336 tests each
(test_startup_budget and test_single_instance_app skip themselves), the second and third with the whole-tree static
gates running beside them: all green, and the 19 static gates clean. The first label run, on the build before the
function splits for lizard, had eight suites red: six pinned the old byte wording and now pin the one style; the
Details test compared the shown path without taking out its break marks; one test read CPU's two result lines on a
hidden tab, where nothing is laid out. The rest were real and are fixed, each with a guard above: the details
headings' 6 px indent, the 8 px insets of Wi-Fi Manager, the network tool pages and App Installation's inner tabs,
the light AI Assistant tab icon at 0% (never seen unselected in a review picture), Network Management under half in
both themes, and the selected Help and About tabs gone to blank discs once their discs were darkened. The commit
hooks' cppcheck then asked for a pointer to const in the File Explorer test's Safety-pane helper; that test was
rebuilt and rerun before the commit.

**Found by review 5's first picture.** T2 run 42439404645 on efd9ea3a passed. The light app_main_window from that
commit's package then showed the disabled Rename Chat icon as an "!". Y4's glyph rule had taken the selected tab's:
every pale part of a drawing (every channel 185 or more) is left out as a hole. Rename Chat's drawing is a white
field holding a pale blue selection (#c2e8ff) and a thin cursor, so only the cursor was left. A button's glyph now
leaves out only what is drawn white (every channel 240 or more), and it decides that on the drawing at four times
its size, then scales the glyph down: read at button size, Run Details' white "i" is nowhere a whole pixel wide, no
whiter than a pale fill, and it would have been filled in. buttonGlyphsKeepTheirPaleFills checks both, and three
guards went red: the old floor, no oversampling, and enabled icons left in their own colours (Y4's guard, moved to
the new code). The selected tab keeps its own floor, 185, under which the artwork's light fills are its holes. Then
the labels three times at -j 6 (336 each, the first beside the static gates), green.

**Found by review 5's light pictures, before the dark ones.** T2 run 42447591779 on 1c532c64 passed. Looking at the
light restore pictures from that commit's package found two of this round's own items not done. Y24:
restore_wizard_permissions still showed the two option boxes 145 px and 115 px wide. The fix had set both to the
wider one's size hint when the page was built, before the theme's style sheet had polished them, so the hints lacked
its padding and each box took its own larger hint on screen; the test compared those same unpolished hints and
passed. The page now gives both boxes one width when it is entered, read after polishing them, and the test shows
the page in the theme and compares the boxes' real widths. Y19: the restore's plan on that page said "Ethernet
adapters (4)" for four adapters of which two were Wi-Fi and Bluetooth, and the restore welcome page ("Networks &
Ethernet"), the network page's integrity message, the backup's log ("Saved 4 Ethernet configurations") and the
restore worker's messages said Ethernet for the same settings. They say "network adapters" and "network adapter
settings" now, and test_user_text_spelling refuses "Ethernet" in any string literal of the user-profile backup and
restore sources. Four guards went red: the widths set without polishing, the widths not set on entry, the plan's old
line, and one worker message put back; all four again on the final code, after the session that wrote them stopped
(VS Code crashed late on 2026-11-07 and took the round's agent with it; a second session finished the round).

**Found by review 5's pictures, and by the label runs.**
- File Explorer's command palette listed a command that cannot run yet ("Compare Panes - Enable dual pane first.")
  in full-contrast text, #0f172a and #f8fafc, as dark as the commands that run. Round 6 had made it a disabled row,
  and its test checked the row's flags, not how it is drawn: the theme's text colour overrode Qt's disabled palette,
  as it had for menu entries (Y1). QAbstractItemView::item:disabled now takes the disabled label's colour in both
  themes, beside Y1's rule, so every list, table and tree draws a row it cannot use greyed (Partition Manager's
  boot-disk entry in a target list and the restore's unmatched applications were already meant to read that way).
  disabledListRowsLookDisabled reads a themed list's two rows as Y1's test reads a menu's.
- The view menu's Dual Pane read the same on and off: under the theme a checked entry with an icon draws the icon
  where the tick goes. Round 6's "Dual Pane shows a check" held for the action's state, which its test read, and not
  on screen. The entry has no icon now and shows a tick, as Hidden Items and File Extensions do; the layouts keep
  their icons (one exclusive choice, which the view button shows with its own icon). dualPaneMenuItemShowsItsState
  also checks that no on/off toggle in the menu carries an icon.
- test_worker_base failed once in the label run beside the static gates: its direct-destruction probe, a child that
  must wait out the 15 s stop deadline and then stop through qFatal, was allowed 5 s for starting a Qt process and
  Windows' fail-fast handling, and took more. The bound only has to catch a destructor that never stops, so it allows
  45 s now. A guard that makes the destructor wait forever still goes red.
- The last label run before this one (suite9e) timed out test_partition_manager_panel at 155.65 s (120 s limit; 7 to
  12 s in every other run). Its log stops after scanFileSystemsIsDiskLevelOnly passed, so it stalled in
  spaceAnalyzerExposesCommercialViews, which only writes, scans and removes two files in a temporary folder, or in its
  cleanup. The process took 35 s to die after ctest's kill, as one held in the kernel does, not one looping in the
  test. At that minute Windows Update failed a Store install and deleted the oldest C: shadow copy, and the machine
  logged GPU and network-driver live kernel dumps shortly after (VS Code crashed then). It did not happen again: 25
  runs idle and 25 beside 16 busy threads, with QtTest's own watchdog set to name a stalled function, all passed in 7
  to 13 s, as did every label run since. No code change; recorded as not reproduced.
- Y12's rest: review 4 named Quick Partition among the surfaces with too many strong buttons, and round 9 left it
  out; review 5's picture showed the preset row's Save in the primary tone beside Add to Queue. Load, Save and
  Delete are secondary now (quickPartitionHasOnePrimaryButton, drilled red).
- T2 on 5e10f6d7 failed twice before building anything: every shard's Toolchain step got "504 Gateway Time-out"
  from GitHub's release downloads (ripgrep, cppcheck), as did a download from the workstation. The pinned CI
  downloads now go through .github/actions/windows-build-env/pinned_download.ps1: a copy restored by actions/cache
  (keyed by the pinned SHA-256) is used only when it hashes to the pin; a download is tried up to four times,
  10, 30 and 60 s apart, when the server answers 5xx or not at all; any other HTTP error, and any file that is not
  the pin, fails at once. ripgrep, CMake and cppcheck in the toolchain action, nightly's LLVM and release's
  gitleaks and trufflehog use it; secret-scan.yml's curl retries the same outages. test_pinned_download (tooling)
  holds the helper's rules against a stand-in for Invoke-WebRequest, five guards drilled red; the workflows
  themselves are proved by T2 once GitHub's downloads answer.
- Leftovers after an MSI uninstall. winget now installs Notepad++ from its MSI: "Notepad++ (x64)", an Uninstall
  key named by its product code, no InstallLocation, UninstallString "MsiExec.exe /X{...}". On testpc2, with the
  restore point and auto-clean unticked, S.A.K. removed it and its scan reported nothing ("0 programs", "Ready", no
  Leftover Items) while %APPDATA%\Notepad++ (8 entries) stayed: review 3's fallback names a program by the folder
  its uninstaller sits in, for an MSI System32, and "notepad++ (x64)" is no folder's name. Two changes. Before
  the native uninstaller runs (Standard and Forced), and in the assistant's
  leftover preview, LeftoverScanner::withWindowsInstallerLocation asks Windows Installer for the product's
  InstallLocation and, when that is empty too, the installed paths of the components listed in its cached package
  (opened read-only): the nearest folder above each that is named for the product (its leaf, or a "Vendor\App"
  pair equal to the name, so "Google\Chrome" never widens to "Google" and "Notepad++\plugins" never stands for
  "Notepad++"), the one holding the most components; registry key paths are skipped. That folder becomes the
  install location and is screened like any other. Second, the display name without a trailing architecture tag
  ("(x64)", "(x86)", "(64-bit)", "(32-bit)", alone or together) is a name-only match: at least four letters or
  digits, not the publisher, a well-known vendor or a shared folder name, and unused while any other installed
  program has that name (its display name with or without the tag, its install folder or its uninstaller's
  folder, read from the registry when the scan starts; an incomplete read refuses it). Anything found only through
  it is Risky with "matched only by the name ..." in its description, so it is never ticked and never
  auto-cleaned. Four tests in test_leftover_scanner, nine guards drilled red (the match, self not counted as
  another program, each of the three ways another program has the name, Risky, the pair rule, the nearest folder,
  registry paths skipped), all nine again after the code was reshaped for the magic-number and lizard gates.
  The labels at -j 6 then failed test_stage_portable_release and test_windows_runtime_dependencies on the new
  msi.dll import until windows_runtime_dlls.ps1 listed it as a System32 DLL; with it, 337 of 337 and the static
  gates green.
- Judgement, not changed (Y20's rest): Compare Panes' message box still wraps "staff-list.csv" at its hyphen. Y28's
  word joiners keep a path whole in the Details pane because every way out of the pane strips them; a message box's
  text is also logged and copied with Ctrl+C, so marks put there would leave with it. A hyphen is an ordinary break
  point in a message.
- The whole-tree lizard gate run from lane2 reported 17 parse desyncs in files nobody had changed: lane2 has no .venv,
  so run_lizard.py ran the first lizard on PATH, the user site's 1.21.2 (AGENTS.local.md: broken). With the main
  tree's 1.24.3 first on PATH it passes. Not a code issue; the desync check made the wrong tool fail loudly.

Then the labels at -j 6, 336 tests a run: before the last three fixes, one run beside the static gates
(test_worker_base red, above) and one green; with them, two runs, the first beside the static gates, green; and,
after cppcheck asked for the two option boxes to be named rather than looped over, one run, green. The run
before that one failed test_partition_manager_live_certifier ("Raw source sidecar hash mismatch") only because
commits were made while its build ran: pre-commit put the committed versions of the unstaged files back for a
minute, and the build compiled and fingerprinted that mix. AGENTS.md now lists the trap.

**What no test here covers.** Whether each reworded line reads well is review, not test. The icon readings are
offscreen at 20 px; the pictures are the real tab. A list opening beside its field is measured on the offscreen
platform's screen; review 5's ai_workflow_list and ai_access_options show it on the real one.

**Review 5: pictures of what round 9 changed, and of the screens no picture had covered.** 75 shots in both themes,
150 rows: 148 pictures (74 light, 74 dark), each passed through the harness's privacy gate and looked at by eye, in
E:\SAK-Utility-Test-Scratch\capture\review5 with an index.json in review 4's form that names the item or items each
picture proves and the run, machine and package it came from. Every package was built from lane2's build tree at a
pushed head and installed by the harness: r9b (1c532c64, SHA-256 E7529BA7...A7CD) for 88 pictures, the first
session's runs and this session's first testpc2 runs; r9c (5e10f6d7, 177F31BF...D609) for 50, the retakes after the
Y24, Y19, palette and Dual Pane fixes; r9d (d0862b35, 112DCD96...482C) for 8, Quick Partition and the light
benchmark, USB wait and NSIS leftovers retakes; r9e (555e2d38, CB936969...C42B) for the 2 MSI leftovers pictures.
Machines: testpc2 for 82, the capture VM for 42 (the restore wizard, the pages that list accounts, Rig A), testpc1
for 24 (the first session's, before it stopped). 67 rows ran variants, named in each row: testpc2's spare
Samsung NVMe as W: WORK for the benchmark, its disposable Samsung Flash Drive (256 GB; pinned
before every write, large-drive threshold 512 GB) for the flasher and Quick Partition, a 1.2 MB test image labelled
WIN11_SAK_TEST for the USB wait (testpc2 has no Windows ISO), a 2 GB random image so the flasher is pictured
mid-write, the tenths shot taken 2 s into a real UUP download, and on the VM a copy of the sample backup with one
folder taken out so the restore ends with problems without touching the network. What round 9's items show: the
restore's two option boxes one width, "Network adapters (1)" and "Wi-Fi & Network Adapters" (Y24, Y19); the backup's
last page with Finish only (Y27); "Restore Finished with Problems" with one verdict (RG3/N10); the command palette's
"Compare Panes - Enable dual pane first." greyed and Dual Pane's tick; Offline Deploy with no bar held at 100%; the
flasher at 6% of a 2 GB image; "0.0%" and "0.1%" on the UUP download bar (X19); the disk benchmark on W: and its log
"Starting disk benchmark on W:\..." with one backslash; "Waiting for Windows to recognize the new partition... 0 s of
180 s"; Quick Partition's Load, Save and Delete secondary beside Add to Queue (r9d); Notepad++'s leftovers listed
for its NSIS build (r9d) and its MSI build (r9e, through the folder Windows Installer gave), both
%APPDATA%\Notepad++ and HKLM\SOFTWARE\WOW6432Node\Notepad++, Safe. Not captured, in either theme:
partition_manager_no_disks (the message needs a disk scan that fails and finds no disks; no test machine fails its
storage scan without breaking its storage stack; test_partition_manager_panel aScanThatFoundNoDisksSaysWhy holds
it). The gate masked addresses and MACs in net_adapters_table and backup_wizard_ethernet and the saved networks'
names in backup_wizard_wifi. Found while capturing, not defects of the app: the harness runs a shot elevated only
when its notes name administrator rights, so the USB wait and tenths shots first ran unelevated; a "Cancel" step
matched a disabled control of that name (the button is "Cancel Flash"); NSIS draws its buttons as Win32 buttons
that UI Automation lists as panes, so the uninstaller's prompts were answered by class name and BM_CLICK; winget
now installs Notepad++ from its MSI, which is how the MSI gap above was found; the VM did not sign in by itself
after a restart.

**Seen in the pictures, not changed.** For the next review to judge: Advanced Uninstall's list page has three
primary buttons (Refresh, Batch, Settings; Y12 named other pages); the finished restore still offers "< Back" and
"Cancel" beside Finish; Partition Manager's main table and disk map label a partition with no letter "*:" (RG5
named them in the review dialogs only); the flasher's page during the partition wait shows one line and no Cancel;
a benchmark run as a standard user logs "ERROR: Failed to read SMART data for PhysicalDrive2" for the USB stick;
the leftovers pictures are taken while the program list refreshes, so the removed program's row shows under
"Loading installed programs..."; File Explorer's Name column cuts the settings screenshots' names while Type says
"File" for a PNG; and Screenshot Settings still names its Wi-Fi file "WiFi_Settings" and says so in its "Not on
this PC" line.

**Left behind.** On testpc2: W: and its build tree; the harness's standing setup (C:\SAKCapture's scripts and its
SAKCapture tasks, C:\SAK with the r9e package, C:\SakWork's setup scripts); C:\SAK-Samples, empty; the Balanced
power plan; the console at Intel primary 1600x900 again (it had drifted during the round to the virtual display as
primary at 1920x1080 with the Intel output at 1024x768 beside it, and display.ps1 set put back the README's layout);
and the disposable Samsung Flash Drive as Disk 2, cleared (Clear-Disk leaves it MBR with no partitions), its media
loaded. Removed: Notepad++ (both builds), its settings, registry keys and the uninstallers' temp files, the
samples and outputs, C:\SampleBackup, the round's job folders (C:\SAKCapture\r9, C:\SakWork\r9f) and job task, and
the claim lines. The capture VM is back at its pre-round8 snapshot, powered off, its clone disks detached and
deleted; ~/sak-capture-r9 stays on the Mac for its owner to remove. On testpc1 this session removed what the round
had put there, C:\SakIso with it, though the brief kept that for the final capture and the VM smoke; testpc1 was
then left as it was, and the final capture copies the ISO there again.

### Behavior audit 2026-10-24 -- owner decisions

A read-only audit looked for code that makes the app behave unlike a normal Windows tool, or
that exists for reasons that no longer apply. Owner decisions (2026-10-24):

- Approved as a class: remove dead code, dialogs and config keys; non-Windows `#else` branches;
  duplicate implementations (three zip paths, four NuGet feed clients, two Generate Report
  features, two Qt deploy routes, three quick-action controllers); package files nothing loads
  (`UUPDownload.exe`, Mesa `opengl32sw.dll`, `D3Dcompiler_47.dll`, unused Qt plugins and CRT
  DLLs, dev scripts, Chocolatey dev state, `portable.ini`); the ignored AI policy staging;
  test-only hooks in release builds; env-var escape hatches. Each is proved unused first.
- Approved UI changes: ask before exit when work is running and cancel it cooperatively; theme
  follows Windows with one saved Light/Dark/System setting (the per-panel Dark switches go);
  1px borders replace the app-wide drop-shadow effect. The default tab is unchanged.
- Approved disk-tool changes: rename features to what they do (e.g. "Surface Test" is a
  filesystem check, "SSD Secure Erase" is TRIM plus overwrite) and run read-only checks
  immediately; one elevated helper per session instead of a UAC prompt per operation; remove the
  USB maker's bcdboot step and duplicate "set active" and wait for the volume instead of fixed
  sleeps; remove the internal certification checklist from the Secure Erase dialog.
- Approved AI changes: no live token-count POSTs while typing (show the last response's usage);
  least-privilege default access mode ("Chat and Research"); the tool circuit breaker is
  per-session in memory instead of persisted for 24 h.
- Decided (owner delegated): keep `sak_app_action` (the core AppActionRegistry seam the GUI and
  assistant share) and retire the AI-only manifest path `app_run_action` and
  `resources/ai/app_manifests`, moving any action the registry lacks into it. Done (254c7160).
- Behavior fixes needing no decision: poll sensors only while their tab is visible; drive
  rescans on device-change notifications instead of a 5 s timer; program sizes from the
  registry's EstimatedSize; WiFi, restore-point and AI session-list work off the GUI thread;
  incremental transcript and log-window updates; settings in the portable INI, never the
  registry; TEMP redirected only for the children that need it; one data root with no silent
  `%LOCALAPPDATA%` fallback; log pruning at startup; a declined UAC prompt is not an error;
  smoke and audit modes run the same startup work users get; info-level startup breadcrumbs
  move to debug.

#### Disk-tool package status (2026-10-24)

- DONE (6942b5b6): honest names. "Surface Test" is "Scan File Systems", "Partition Alignment" /
  "Align All Partitions" is "TRIM SSD Volume" (the disk-row entry, which could only refuse, is
  gone), "SSD Secure Erase" is "Erase SSD (TRIM + Overwrite)" with a method row saying it is not
  an ATA/NVMe sanitize, "Change Serial Number" is "Reformat for New Serial Number". Enum IDs and
  the certification matrix are unchanged: the matrix name of `external.ssd-secure-erase` is bound
  by its imported evidence report (`gate_name`), so renaming it would break that evidence.
  Check File System and Scan File Systems run immediately through
  `PartitionManagerController::runReadOnlyOperation`, which refuses anything the planner does
  not classify read-only. Found and fixed on the way: a non-Windows "check" (the bundled tool's
  repair) was classified read-only and shown as "Read-only" in the Apply review.
  Decided (owner 2026-10-25), DONE (d7a8c134): Scan File Systems is disk-level only (ribbon
  enabled for a disk; disk menu only; the script builder refuses a partition target), and Check
  File System is the per-partition scan. Both stay read-only and immediate. The unallocated
  menu's Scan File Systems, which could only fail for want of a drive letter, is gone.
- DONE (6942b5b6): the erase dialog no longer shows the certification lab's checklist or its
  Copy button; the non-Windows metadata "check" is labelled as last-disk-scan results (re-running
  needs the raw access only the elevated scan has, so it is not re-run from the dialog).
- DONE (799fe10d): one elevated helper per session for Partition Manager's scans, apply
  preflight/verification scans and queued operations (`ElevationBroker::sessionBroker`; other
  inventory callers -- File Management, Organizer, Advanced Search -- share it too). A helper
  near its 5-minute idle timeout is retired before a task is sent, never handed one. Still per
  feature: the AI panel keeps one long-lived broker for elevated PowerShell, and the application's
  one quick-action controller owns one broker for every quick action, kept for its lifetime
  (a4136249; until then each of four controllers started a broker per elevated run and closed it
  when the run ended). Not changed, with
  reasons: the Image Flasher writes raw disks in-process and so requires the whole app elevated
  (restart-as-admin gate); SMART runs smartctl unelevated and reports "re-run with administrator
  privileges". Routing either through the helper needs a new privileged helper task (raw image
  streaming, smartctl execution), which is new attack surface, not a straightforward change.
  Live UAC-count proof needs an interactive VM run; CTest covers the reuse policy and the
  executor wiring (the inventory worker's switch to the session broker is by review).
- DONE (8f7875ef): the USB maker has no bcdboot step (install media has no Windows directory for
  it to use) and sets "active" once, at partition creation; fixed sleeps are replaced by a
  bounded wait (60 s) for the new partition's volume and the drive letter, failing with an error
  that names the disk. It still extracts with the 7z.exe inside the bundled portable Chocolatey
  (`tools/chocolatey/tools/7z.exe`), whose advisories are tracked in item 2 above.
- DONE (4bd3468c): the drive scanner has no 5 s timer; it rescans on disk and volume
  device-interface arrival/removal (`GUID_DEVINTERFACE_DISK`, `GUID_DEVINTERFACE_VOLUME`) through
  a 750 ms single-shot debounce, and re-runs once if a change lands mid-scan. Smoke and audit
  modes now start it.
- DONE (780e67a7): the APFS writer's three always-set attestations are one `writable` flag;
  raw opt-in, target confirmation and the evidence ID still gate. The test-only execution-
  evidence validator and the unread `required_evidence` prose are deleted.
- DONE (780e67a7): partition/filesystem test hooks compile only under
  `SAK_PARTITION_FS_TEST_HOOKS`; `test_release_binary_test_hooks` scans the release libraries and
  the exe. Other `*ForTesting` functions outside the partition/filesystem headers (path_utils,
  permission_manager, process_runner, smart_disk_analyzer, app_readonly_actions, AI panel) are
  not in this package and remain.
- DONE (92ffd385): `SAK_DEV_SOURCE_TREE` and the smartctl `tools/generic` fallback are gone
  (the assistant's workflow check used the same fallback; it now asks the analyzer).
- OPEN: HFS+ partition edits through Partition Manager still stage the whole partition in
  %TEMP%. The per-file HFS+ edit dialogs already moved to File Management, which writes the raw
  partition directly; the Partition Manager `Hfs*` operation types are reached only through the
  queue API, and the staging path is also what runs bundled `newfs_hfs`/`fsck_hfs` format and
  repair, which need a file. Moving the zero-skip copy into C++ with a free-space check, and
  retiring or rerouting the `Hfs*` script path, changes a raw write-back on real partitions; it
  cannot be proved safe with image-only tests in this change, so it was left fail-closed as is.
- FIXED (dcc0c67c; found 2026-10-25): `test_startup_budget` and
  `test_windows_runtime_dependencies` hard-coded `build\Release\sak_utility.exe`, so in a tree
  configured anywhere else they tested whatever binary sat in `build\Release` (a stale-binary
  trap) or failed with "input missing". The CTest registrations now pass
  `$<TARGET_FILE:sak_utility>` (and its directory as the release dir), and
  `scripts/assert_built_target.ps1` refuses an empty, missing, out-of-tree or stale target (older
  than the newest `sak_*.lib` beside it); `test_assert_built_target` pins each refusal.
  `scripts/check_startup_budget.ps1` run by hand still defaults to `build\Release`.

#### Behavior package status (2026-10-25)

- DONE (4947cf97): the thermal readout polls only while the Diagnostics panel is shown
  (start on show, stop on hide) at its own `kThermalReadoutPollIntervalMs` (5 s; it borrowed the
  2 s peer-discovery constant), the query runs on a pool thread, a missing sensor is warned about
  once (again only if it changes), a failing query once until it succeeds, and the smoke/audit
  skip is gone (`test_diagnostic_benchmark_panel`, `test_thermal_monitor`). Kept the PowerShell
  seam rather than in-process WMI: one of the three sources is `nvidia-smi`, and the reliability
  counters come from Storage cmdlets, so WMI in-process would cover only the CPU zone.
- DONE (334f0463): the program list no longer walks install folders (Win32 or UWP); it shows
  the registry's EstimatedSize (0 = unknown). Program Properties has an Install Folder Size row
  with a Measure button that walks that one folder on a pool thread, cancelled when the dialog
  closes, and cached per folder for the session (`test_program_enumerator`,
  `test_advanced_uninstall_panel`).
- DONE (8c5da388): the continuous WiFi scan's first scan runs on the controller's worker thread
  (it ran synchronously on the GUI thread inside `startContinuousScan`), and the Network panel's
  adapter scan runs in smoke and audit modes too, still off-thread
  (`test_network_diagnostic_controller`, `test_network_diagnostic_panel`).
- DONE (4cfc4f7c): the detachable log window stays on the screen's work area when opened beside
  a maximized main window, opens without activating (no `activateWindow`/`raise`), is not
  rebuilt on tab switches while hidden (refilled once on show, in one edit block), and the
  uncalled capped `appendLog()` is deleted (`test_detachable_log_window`). The MainWindow wiring
  (`onTabChanged` calling `replaceLog`) is by review: no test constructs MainWindow.
- DONE (e77adb72): one info-level startup line, `Main window displayed - application ready in N
  ms` (from process creation); main's construct/show/font timings and the Organizer, App
  Installation and Diagnostics panel construction breadcrumbs are debug, and the 7-line banner
  is one version line. `test_startup_budget` checks the real app's log. `MainWindow::setupUi`'s
  phase lines followed in ecaf2b99 (UI package status below).
- DONE (76167775): `AppInstallationPanel` no longer skips its connections and Chocolatey
  initialization under the accessibility audit (UI package status below).

#### Portable and lifecycle package status (2026-10-25)

- DONE (1cd0e976): no registry settings, no process-wide TEMP, one data root. UI state that 35
  bare `QSettings` and the Quick Actions block wrote to HKEY_CURRENT_USER goes to
  `data/config/ui_state.ini` (`sak::PortableSettings`) or ConfigManager; existing HKCU values are
  not migrated, only no longer written. TMP/TEMP are no longer redirected for the whole app;
  the Chocolatey children get `data/temp/session-<pid>`, removed at exit, and startup removes
  session folders of dead processes. The data root is decided once with no fallback: an
  unwritable portable folder is an error the user is told about, and the app exits. The unused
  `portable.ini` is no longer staged or in the repo. Drill note: the "no process-wide TMP"
  source check sits after the stale-session check in the same test, so its drill was masked by
  that one; the stale-session drill went red.
- DONE (0fe1805c): old session logs are pruned when the logger starts (newest 30, 200 MB).
- DONE (72878a61): declining the UAC prompt from Run as Administrator no longer shows
  "Elevation Failed". The decision function is tested; the MainWindow call site is by review.
- Fixes for the 2026-10-24 audit defects above: 76ca7a52, 4e47cf6c, 04109495, 4f3af0fc,
  c4edbb04.

#### UI package status (2026-10-31)

- DONE (c2a22e87): the theme follows Windows. One saved setting, `ui/theme` in ConfigManager's
  portable `data/config/Utility.ini` (`system`, `light` or `dark`; unset or unreadable means
  System), chosen from the status bar's Theme button (a System / Light / Dark menu). System follows
  the Windows app theme live through `QStyleHints::colorSchemeChanged`; Light and Dark are requested
  from Qt (`QStyleHints::setColorScheme`), so the title bar follows too. The Dark switch that
  `MainWindow` added beside every panel's Log switch is gone; it was never saved, so there were no
  keys to remove. Every built tab renders in both themes: inline styles name colours through
  `palette()`, painted colours come from the palette at paint time, and the status and note tints
  have dark counterparts. A review of every tab and inner tab in both themes (45 each) found two
  light-only colours, both fixed: the dark palette's Dark role, which the File Explorer uses for its
  secondary text, was a surface shade; and the disabled-button fill was an opaque light slate.
  `test_app_theme` switches the real window live, checks no widget keeps a colour of the other theme
  in its own style sheet, checks muted text and disabled buttons in each theme, and can save every
  tab as PNG for review.
- DONE (ac7640a4): 1px borders replace the app-wide drop shadow. The application filter that put a
  `QGraphicsDropShadowEffect` on group boxes, cards and rounded filled widgets (the whole File
  Explorer matched) and the InfoButton popup's own effect are gone; every surface they decorated
  already draws a 1px token border (`test_app_theme`).
- DONE (51daad6b): shortcuts and the wheel. The Ctrl+Shift+1 collision was one of five: the main
  window's application-wide Ctrl+1..9, Ctrl+Shift+1, Ctrl+Tab and Ctrl+Shift+Tab were each also a
  File Explorer binding, so with focus in the explorer Qt fired neither. A window shortcut now steps
  aside while the focused panel binds the same sequence. There was no application-wide wheel filter:
  the main tab bar switched panels on the wheel and the AI panel kept a per-widget copy for seven
  controls. One policy (`sak::ui::installWheelPolicy`) replaces both: the wheel never moves focus,
  an unfocused combo/spin box/slider passes the wheel to the view it sits in, a tab bar never
  switches on the wheel (`test_window_input`).
- DONE (ecaf2b99): `MainWindow::setupUi`'s phase lines, the per-panel "creating"/"initialized"
  lines, the lazy-tab build times and the smoke-only breadcrumbs (MainWindow and AI Assistant) are
  debug. The one info line is `Main window displayed - application ready in N ms`; the smoke-only
  `MainWindow startup: all tool panels materialized` stays info because the portable e2e smoke
  requires it. `test_startup_budget` refuses each breadcrumb in the real app's log.
- DONE (76167775): `AppInstallationPanel` runs its connections and Chocolatey initialization in
  every mode, and so do the remaining audit-only skips (MainWindow's window-state load/save and
  tab-bar wiring, the OST Converter's settings). `test_app_installation_panel`; the accessibility
  audit passes.
- DONE (b051f99c): one instance per data folder (`sak::SingleInstanceGuard`). A second launch on the
  same data folder asks the running instance to restore and come to the foreground, and exits 0; a
  copy in another folder runs side by side. Two session-local named objects named after the data
  folder's final path (junctions and case resolved, SHA-256): a mutex the instance owns, and an
  auto-reset event a second launch sets. Both carry a same-user DACL with a Medium no-write-up
  label, so an elevated instance and an unelevated launch can open each other's objects. Elevation
  handoff: Run as Admin (and the elevation gate) relaunches `sak_utility.exe` through
  `ShellExecuteEx` "runas" with the current arguments plus `--elevated-relaunch`, then quits. The
  relaunch waits up to 60 s on the mutex instead of signalling; the old instance never releases it,
  so ownership passes only when that process has ended -- after ConfigManager's settings are written
  in static destruction -- and the administrator copy never reads `Utility.ini` while the old one
  writes it. A declined UAC prompt leaves the old instance running and still owning the mutex. The
  elevated helper (`sak_elevated_helper.exe`) and the win32 MCP / browser-host modes of
  `sak_utility.exe` (which return before any of this) are not guarded. A user's own "Run as
  administrator" while an unelevated instance runs is a second launch: it brings that window
  forward, whose Run as Admin button does the handoff. `test_single_instance_guard`,
  `test_single_instance_app` (the real app: a second launch exits 0 and says so; an
  `--elevated-relaunch` launch waits for the first instance and then starts); the UAC path itself
  needs an interactive run.

#### Dedup package status (2026-11-01)

The duplicate implementations approved for removal as a class (behavior audit above). Each group
kept the most hardened copy, routed every caller to it and deleted the rest; lines are the
deletions of that group's commits (`git show --numstat`).

- DONE (af313a2f; -2848 lines): zip. Kept the explorer's in-process engine (FileExplorerArchiveService:
  bounded central directory, entry/expansion caps, zip-slip and junction refusal, rollback). The
  .nupkg extract/repack (.NET ZipFile in a PowerShell child) now calls it; a skipped entry fails a
  package. UserDataManager's Compress-/Expand-Archive backup API had no caller since dec179d8 and
  is deleted with its test; its one live function (scanForAppData) moved into its only caller.
  Chocolatey 2.7.5 installs a repacked .nupkg (directory entries, no OPC parts). The advanced
  search's own zip reader is a different job (reads entry text from an already-bounded buffer for
  search, never writes) and stays.
- DONE (7d17abbe; -577 lines): NuGet. Kept the paginated FindPackagesById client (every rel=next
  page, same origin, well-formed body), now PackageInternalizationEngine::fetchFeedVersions; version
  resolution, both .nupkg hash lookups and both verified downloads use it. Fixed by the merge:
  resolution and the hash lookup read page 1 only. Version resolution keeps its 3 attempts (a Stop
  now ends the wait); the hash is looked up before the download.
- DONE (1bfcc2e8; -218 lines): Qt deploy. Kept scripts/deploy_qt_runtime.ps1 (validated windeployqt
  plan), now called by stage_portable_release.ps1 on the staged exe; the unused CMake install route
  is deleted. The package no longer ships platforms/qoffscreen.dll (a test-suite plugin the
  stager's directory copy swept in).
- DONE (472bc697; -243 lines): elevation. One check (ElevationManager::isElevated, four forwarding
  wrappers and canElevate deleted), one UAC request (launchElevated, shared by the relaunch and the
  elevated helper; a decline is elevation_denied for both), one relaunch (requestElevatedRestart,
  shared by Run as Admin and every elevation gate: a gate now asks about running work first and
  shows nothing when UAC is declined). Broker ownership is unchanged; see the quick-action item.
- NOT a duplicate, left as is: the two Generate Report features. The Diagnostics panel's
  "Generate HTML Report" (`DiagnosticReportGenerator`) renders the results of scans the technician
  ran -- benchmarks, SMART verdicts, stress test, findings, ticket fields -- as HTML/JSON/CSV;
  "Generate Report" (`GenerateSystemReportAction`, also the assistant's read-only
  `action.generate_system_report`) collects a live inventory -- Windows licence status, uptime,
  network adapters, volumes -- into a text file. Five hardware fields overlap; neither can replace
  the other without new collection work, so neither is redundant as the approval requires. The
  shared name and the fixed `C:/SAK_Backups` were decided under "behaves like a normal Windows
  tool" and are done: see the cleanup package status below.
- DONE (harness d61b093c, consolidation a4136249): the three quick-action controllers. The
  harness came first: each panel takes the controller it runs on, the output folder lives on the
  QuickAction base, ElevationBroker's task entry points are virtual and the controller builds its
  broker through a factory only `SAK_CORE_TEST_HOOKS` builds can replace, and
  `test_quick_action_panels` drives every panel flow (click, confirmation, folder choice, run,
  completion, exit cancel) through a real controller with fake actions and a fake broker
  (`tests/unit/quick_action_fakes.h`), passing on the per-panel controllers before anything was
  consolidated. Then MainWindow creates one controller with the ten built-in actions
  (`createAppQuickActionController`) and hands it to the three panels and the assistant (a
  shared_ptr: the assistant panel can outlive the window while its workers drain). A request is
  a `QuickActionRun` {action, owner, output folder}; every signal carries its run and callers
  react only to their own owner token (`connectRunsOf`; a fixed token per panel, a fresh one per
  assistant call); every request ends in exactly one `runFinished`, with the run's own result by
  value. Fixed by it, each with its drill: the cross-caller folder (a queued run wrote into the
  folder set last on the shared action object; it is now applied from the run as it starts), the
  assistant bridge settling on another caller's run of the same action and its Stop/timeout
  cancelling whatever ran, a refused BitLocker folder silently falling back to the previous one
  (an unsafe folder now refuses the run before the helper), results read back from an action a
  later run could be writing, and action warnings emitted to nobody. A request while another
  runs is queued and announced ("Queued: X - waits for Y to finish"). Removed with the per-panel
  controllers, each with no product caller: the scan route (`scanAction`), `getActionsByCategory`,
  `setLoggingEnabled`, `setBackupLocation`, `isExecuting` and `require_confirmation`.
  Broker ownership (decided here): the controller is the one owner of the broker its
  administrator actions use, created on the first elevated run and kept for the controller's
  lifetime, so a session's quick actions share one helper and one UAC prompt while the helper is
  inside its idle timeout (ElevationBroker retires one near it). No other feature uses it. A
  cancel of the run using it reaches the helper task (a panel's cancel on exit through
  RunningOperations, the assistant's Stop or timeout); destroying the controller at exit cancels
  the running task, joins within the 10 s bound and destroys the broker, which shuts the helper
  down; an overrunning worker goes to ThreadCustody with its action and the broker. Live UAC
  behaviour (one prompt for two queued administrator actions) needs an interactive VM run;
  CTest covers reuse, per-owner cancel and exit cancel with the fake broker. Proof at 7cac75ea:
  full build, T2-label suite 279/279, stage, archive, clean-extract portable smoke and startup
  E2E, accessibility audit and startup budget (build tree, unelevated), the ci.yml static gates.
  The readiness gate stops at the certification state block in this worktree, which lacks the
  main checkout's external evidence.

Fixed in the kept copies on the way (each its own guard and drill): the archive engine wrote
archives QZipWriter cannot encode (65,536+ entries read back as 0, 4 GiB+ wrapped), and followed
directory junctions when compressing (2b98a864).

#### Cleanup package status (2026-11-01)

Dead code, package files nothing loads, repository leftovers and two owner-ruling fixes, approved
as a class (behavior audit above). Each removal was proved unused first; lines are the commit's
deletions (`git show --numstat`; whitespace-insensitive where a block was only unwrapped).

- DONE (0249712e; -1,320 lines): dead dialogs, functions and settings. `SettingsDialog` and
  `LogViewer` (nothing included or built either), `MainWindow::setProgressVisible` and
  `QuickActionController::scanAllActions` (no caller), User Migration's "Settings" popup (its
  thread count, MD5 verification and backup location were read by no backup code), the settings
  keys only those used or nothing read (`backup/*`, `quick_actions/*`, `organizer/preview_mode`,
  `duplicate/*`, `ui/restore_window_geometry`, which nothing set) and the unconnected
  `ConfigManager::settingChanged`. `ConfigManager::removeRetiredKeys` drops them from an existing
  `Utility.ini` on load (the precedent was `show_system_drive_warning`).
- DONE (30aa413a; -647 / +102 lines): non-Windows `#else` branches, the `SAK_PLATFORM_WINDOWS` /
  `PLATFORM_WINDOWS` machinery and `SAK_WIN_REGISTRY_TESTS` (64 files). The build-system lint now
  forbids a platform conditional in every first-party source instead of a 26-file allowlist.
- DONE (9d173ce0; -79 lines): the env-var escape hatch `SAK_LEFTOVER_TECHNICIAN_OVERRIDE` and the
  `technician_override` argument it honoured; leftover cleanup's proof-of-scan has no bypass. No
  other escape hatch is left in a production path: the remaining environment reads are Windows
  locations (`SystemRoot`, `LOCALAPPDATA` and the like), the win32 MCP mode switch the AI layer
  sets for its own child, and the two startup-smoke variables below.
- DONE (abd4eebd): package diet. Package 158 files / 209,978,320 bytes (200.3 MB) -> 148 files /
  184,497,349 bytes (176.0 MB); ZIP 103,401,619 -> 93,315,042 bytes. Left out, each proved unused by
  dumpbin and by the modules a staged app loads (accessibility audit, interactive session, live
  HTTPS): Mesa `opengl32sw.dll`, `D3Dcompiler_47.dll`, `generic/qtuiotouchplugin`,
  `networkinformation/qnetworklistmanager`, `tls/qcertonlybackend`, `concrt140.dll`,
  `msvcp140_codecvt_ids.dll`, the retired `tools/mcp` README, and Chocolatey's runtime state.
  Kept because they load: `qwindows`, `qmodernwindowsstyle`, `qsvgicon`, the gif/ico/jpeg/svg
  image formats and `qschannelbackend`. The stager's dependency check now covers every binary the
  app process loads (`-WholePackage`) and found `qwindows.dll` importing `mscms.dll`, which the
  classifier lacked. Proof on the trimmed package: stage, archive, extract, portable smoke,
  startup E2E, runtime dependencies, accessibility audit (`missing=0 checked=1950`), and an HTTPS
  request through the package's own Qt runtime (`test_linux_iso_downloader`
  `testDirectUrlReachable_Ubuntu`, run from a package copy, loaded only `qschannelbackend`).
- FIXED on the way (abd4eebd): `check_startup_budget.ps1` forces Qt's offscreen platform, which a
  package has not shipped since 1bfcc2e8, so against a package it sat at Qt's missing-plugin
  message box and reported a hung startup after 60 s (also on the untrimmed package). It refuses
  such a folder at once; the gate stays a build-tree gate (4.9 s of 15 s here), and a package is
  timed by `run_portable_e2e_smoke.ps1`.
- DONE (7e163c49; -1,127 lines): repository leftovers. Dev scripts `tools/count_methods.py` and
  `tools/decompose_execute.py` (both broken, and shipped because tools/ is copied wholesale),
  `package_mappings.json` with the test-only `PackageMatcher::exportMappings`/`importMappings`,
  `.vsignore` (no tool reads it), `scripts/create-release-tag.ps1` (unreferenced; it accepted tags
  the release rule forbids), six icons no code names and `resources/icon.icns`, stale
  `.gitignore` rules (and the UUP converter `.exe` exception, which the later `*.exe` rule
  overrode), the unreachable GCC/GNU-driver CMake branches with `SAK_ENABLE_MARCH_NATIVE`, the
  `ENABLE_UBSAN`/`ENABLE_TSAN` options (one only printed SKIPPED, the other could only fail
  configure) and the unread `SAK_BUILD_TYPE`. Configure now refuses a GNU-style driver. The local
  Chocolatey state (`tools/chocolatey/logs`, `bin/_processed.txt`, `bin/RefreshEnv.cmd`) was
  deleted from the main checkout and is excluded from the build's tools copy (abd4eebd).
- DONE (3dd86c2e): the two Diagnostics reports have distinct names -- the Scan Report ("Export
  Scan Report", HTML/JSON/CSV of the scans run) and the System Inventory Report (the live-inventory
  quick action; the assistant's id is now `action.system_inventory_report`) -- and the Full Suite
  step that only aggregates results is "Aggregate Results". The inventory report asks for a folder
  each time (starting in Documents) instead of writing to a fixed `C:/SAK_Backups`, and the
  completion status names the saved file; the assistant keeps writing to the session's artifacts.
- DONE (47dc2624): the intermittent `sessionPickerListsSessionsOffTheGuiThread` was the test's wait
  (a count of 1 that the constructor's draft row already satisfied), reproduced on demand and
  fixed; the suspected product race does not occur (see the infrastructure item below).
- Not found: the "job-object loop guard" named for this package. Nothing in the tree, docs (archive
  included), ignored files or commit messages since 2026-10-20 carries that name or describes a
  loop guard around a Job object. Closest: `ContainedProcessQuarantine::retryRetained` (a retry
  over quarantined Jobs) has no product caller, only the MCP test fixture's drain; quarantined
  owners stay until exit by design (kill-on-close), so it was left.
- DONE (a6b5f4ef): `ConfigManager::resetToDefaults`, and `ConfigManager::clear` (also test-only),
  are `resetToDefaultsForTesting` / `clearForTesting`, compiled only under `SAK_CORE_TEST_HOOKS`
  into the two config suites (the fa5db306 pattern); `test_release_binary_test_hooks` refuses a
  `ForTesting` member of ConfigManager in sak_core.lib. Moving them was simpler than removing them:
  the suites need a way to rebuild the defaults from outside the class.
- DONE (790d5577): Screenshot Settings asks for a folder every run (starting in Documents) instead
  of writing to the fixed `C:/SAK_Backups`, and its completion (and BitLocker Key Backup's) names
  the folder it saved to. A capture folder it cannot create now ends the run before any Settings
  page opens; it was logged and every capture then failed on its own.
- Left, with reasons: `SAK_STARTUP_SMOKE_HEADLESS` and `SAK_STARTUP_SMOKE_CI_HEADLESS` are
  two names for the gates' headless smoke mode, not an escape hatch (one name would do; the e2e
  smoke's tests pin both); seven File Explorer icon-registry entries
  (`view-*-28`, `favorite`, `properties-security`) are requested by nothing but a test.
- FIXED (19b9aeab; the product was never broken): `test_linux_iso_downloader`
  `testGitHubVersionCheck_Network`. Its "15 s wait" called `processEvents(AllEvents, 100)` 150
  times, which returns as soon as no event is pending, so it gave up in milliseconds and said "did
  not respond within 15 seconds"; the catalog's destructor then aborted the still-pending reply,
  and that abort was the logged "Network metadata request cancelled". The app's version check
  (LinuxDistroCatalog::checkLatestVersion, reached from a GitHub-hosted ISO download) runs in the
  GUI event loop and was fine. The test now waits with `QTest::qWaitFor` past the product's own
  30 s transfer timeout and reports the check's own error. Live run against api.github.com
  (opt-in, once): Ventoy v1.1.18 resolved in 344 ms.
- Fixed-drive-path sweep (2026-11-01), every `"X:\"`/`"X:/"` literal in product code. Treated the
  way the inventory report was: no fixed location is assumed.
  - DONE (790d5577): Screenshot Settings' `C:/SAK_Backups` (above); MainWindow and the panel carry
    no `C:/SAK_Backups` any more.
  - DONE (7cac75ea): leftover cleanup's protected system folders were written for a C: install only
    (`LeftoverScanner::kProtectedPaths`); with Windows, ProgramData or Users elsewhere only the
    container NAME stayed Risky (the leaf check), so a leftover under `D:\ProgramData\Microsoft`
    was classified like any other folder. They are now also rebased onto this machine's folders
    from the known-folder API (`protectedPathsFor(liveSystemFolders())`); the C: entries stay.
  - DONE (7cac75ea): Partition Manager's Rebuild MBR / Boot Repair passed `C:\Windows` to bcdboot
    and the script builder fell back to it when none was named. The panel passes the running
    system's Windows folder (GetWindowsDirectoryW via `windowsDirPath`), and the builder refuses a
    boot repair with no `windows_path`.
  - DONE (7cac75ea): the email file scanner skipped `C:\Backups` and `C:\Email Backups` on the claim
    that the profile paths covered them; it scans every writable drive's.
  - DONE (7cac75ea): `StressTestConfig::disk_test_drive` defaulted to `C:\`; it has no default, and
    the worker already refused an empty target (every caller names the technician's drive).
  - Left, with reasons: `systemDriveLetter()` in `app_mutating_actions.cpp` reads
    `%SystemDrive%` and falls back to `C` when it is unset (Windows sets it for every process,
    and the flash refusal it feeds also checks the disk's own system/boot/EFI flags);
    `leftover_cleanup_guard.h` reads `%SystemRoot%` with a `C:/Windows` default, but only to ADD
    a non-standard Windows folder name -- the `windows` tree is refused on every drive by
    `cleanupCriticalTreeRegex` either way; the BitLocker recovery document's
    `Unlock-BitLocker -MountPoint 'C:'` is an example line for the reader, not a path the app
    uses. The first two would be better read from GetWindowsDirectoryW; neither assumes C: when
    Windows reports its own location.
- DONE (3c08e191, 28fee6ed), found here (dead code, the approved class). `QuickAction::scan()`:
  no caller in `src` or `include`, directly, through `&Action::scan`, a connect or
  `invokeMethod("scan")`; only `test_quick_action`'s stub called it. Removed from the interface and
  the eight actions, with what only it fed (`ScanResult`, `lastScanResult`, `scanProgress`,
  `scanComplete`, the `Scanning` and `Ready` statuses, `scanResultFor`). The scan logic `execute()`
  uses stayed: volume detection, drive enumeration, the active-plan query. `quick_action_result_io`:
  no includer outside its own suite, so it and the suite are gone.

### Open release infrastructure

- Intermittent, cause unidentified: the full-history trufflehog scan in `scripts/scan_secrets.ps1`
  exited 1 twice on 2026-11-01 with no finding and no "finished scanning" line, and passed on the
  four runs after that with the same flags. It fails closed, so the cost is a repeated push or
  readiness run, not a missed secret. Every run also logs "a detector ignored the context timeout"
  for its PrivateKey detector on `tools/uup/aria2/libssh2-1.11.1.tar.xz`, passing or not; the two
  are not shown to be related.
- Tiered gates: the local tiers (T1 commit hooks, T1p pre-push, manual-stage T2-T4 twins), the
  meta-gate retirements, CTest labels, resource locks and parallel runs are in place
  (2026-10-24). Done 2026-10-24: `.github/workflows/ci.yml` runs T2 on every push to `dev` and
  `main` and every PR (sharded build, anchored label selection); `release.yml` is T3 on tags;
  `nightly.yml` is T4. Open: `release.yml` and `nightly.yml` can be dispatched only from the
  default branch, so neither has run yet.
- Found 2026-11-10, before the first signed run: release signing signs the unsigned filesystem tools whose SHA-256
  `tools/filesystem/manifest.json` pins, so a signed package's ext and HFS tools would have been refused by the app
  ("Filesystem tool hash mismatch"), and no T3 step checked packaged tool hashes after signing. `release.yml` now
  builds a check from the application's own manifest validation
  (`.github/release-tools/filesystem_manifest_check`), runs it before signing, requires it to refuse the signed tools,
  re-pins the package's manifest to the signed bytes (`.github/release-tools/repin_signed_filesystem_tools.ps1`), runs it
  again, and publishes the upstream-to-signed mapping. Whether to sign these tools at all is on the "For after
  0.9.3" list. Swept the same day: of the 22 unsigned .exe and .dll files the release signs (the four `sak_*`
  binaries, zlib, bzip2 and liblzma, and 15 bundled third-party files), only the six under `tools/filesystem` are
  pinned at runtime. The application finds the elevated helper by its image path, and runs 7-Zip, aria2c, the UUP
  converter, iperf3 and smartctl after a path-containment check only; its one signer check is on choco.exe, which
  Chocolatey signed, so the signing catalog leaves it alone. Build-time pins (`bundle_uup_tools.ps1`,
  `bundle_iperf3.ps1`, `bundle_smartmontools.ps1`) are checked before signing.
- Found 2026-11-10 by the first `release.yml` dry run: its readiness gate refused the certification evidence ("the
  evidence is for other code") because "Bundle smartmontools" rewrote the tracked `tools/smartmontools/README.txt`
  in the checkout, and the certification digest covers it. The release workflow now bundles smartmontools and iPerf3
  into the runner's temp folder and requires the tracked binaries to match those pinned copies byte for byte, checks
  that no step has changed a tracked file (after bundling and before readiness). The script's own fault is fixed in
  "Fix round N" above.
- Intermittent, cause unidentified: once in a `-j 8` full suite (2026-10-24)
  `test_advanced_uninstall_controller` failed because `ConfigManager::sync` got a settings access
  error on the shared `data/config/Utility.ini`, at the serial tail with no other CTest test
  running; seven serial reruns of the same sequence passed and Defender real-time protection is
  off. If a user's machine can hold that file the same way, a settings save fails visibly
  rather than silently, but it fails.
  Investigated 2026-10-25 (still open, not reproduced): inside one process ConfigManager is the
  only object on `Utility.ini` (UI state now has its own `ui_state.ini`, and the Quick Actions
  settings moved into ConfigManager). A second writer exists only across processes: two app
  instances at once (there is no single-instance guard), or CTest suites sharing
  `build/Release/data`. Every suite found writing there is in the `portable_data_root` lock;
  `test_file_management_explorer_panel` joined it when it started writing `ui_state.ini`.
  2026-10-31 (b051f99c): the app-instance route is closed. A second launch on one data folder no
  longer starts a second instance, and Run as Admin no longer overlaps the closing instance (which
  could still be saving its window state to `Utility.ini` while the elevated copy started and read
  it): the elevated copy waits until the old process has exited. What remains is the CTest route:
  the test executables are not the app, take no instance claim, and share `build/Release/data` with
  any app started from that folder during a run -- the `portable_data_root` lock orders the suites
  among themselves, not against a developer's running app. Whether such an app was behind the one
  2026-10-24 failure cannot be established now; the item stays open until it recurs with a cause or
  a run of full suites shows it gone.
- FIXED 2026-11-01, a test timing assumption, not a product race:
  `test_ai_assistant_panel_tool_dispatch` `sessionPickerListsSessionsOffTheGuiThread` failed once
  under `-j 6` (`itemText(0)` did not start with "Listed chat"). The panel's constructor lists the
  default store, which can leave exactly one row (the "AI Session  (new)" draft), and the case
  waited for a count of 1, so a slow pool passed the wait before its own listing landed.
  Reproduced on demand by holding the listing 1.5 s in the manifest-read hook (the same assertion
  failed); the case now waits for its own row. The suspected product race, a replaced listing's
  queued finished() making the GUI thread wait on the new listing's result(), does not occur: a
  probe that left the first finished() queued, replaced the future and held the new listing 5 s
  returned from the event loop at once (Qt drops the replaced future's call-out).
- One shared core library so first-party sources compile once instead of once per test target.
- Done 2026-10-24: the Current Certification State block in `docs/PARTITION_MANAGER_CERTIFICATION.md`
  is generated from the computed claim level and both certification matrices, the T3 check fails
  when it is stale, and the regex-over-prose claim checks are retired.
- Done 2026-10-30: `vcpkg.json` pins zlib, bzip2 and liblzma through its builtin-baseline,
  installed per build tree; the CI binary cache is keyed on the runner image, the triplet and
  vcpkg.json with no catch-all restore key. clang-format and the nightly clang-tidy are one LLVM
  release, 23.1.3 (`requirements-gates.txt` for CI and the local `.venv`; `nightly.yml`).
  cppcheck is 2.22.0, its MSI pinned by SHA-256 in `.github/actions/windows-build-env`; the
  whole-project gate floor is 180 of its 189 checkers (2.22 runs 186 over this tree).
- Done 2026-10-24: certifier and writer-CLI script tests delete their run folder when they pass,
  keep failures for diagnosis, and cap leftover failed runs at the newest three
  (`scripts/run_folder_retention.ps1`). They once held over 1 TB under `build/test_results`.
- Refresh `THIRD_PARTY_LICENSES.md` against what actually ships (MSVC runtime, 7-Zip, cygwin1.dll
  and others are missing; Qt section names 6.5). Mesa opengl32sw and D3Dcompiler no longer ship
  (abd4eebd).

## Current gate boundary: Wave 69 (2026-10-24)

Commits 6e71d676 (held waves 32-68), a8b64bbd (MCP containment), 7567e23f (test environment
fixes) and ac21ea2d (secret-scan tool resolution) were pushed to `origin/dev`. Gate on the final
tree: all-target Release build exit 0, 249/249 native CTests (build/wave69-full-ctest.stdout.log)
and 51/51 script CTests after the script fixes (build/wave69c-script-ctest.stdout.log). No
package, VM, accessibility or signing gate has run on these bytes.

## Previous gate boundary: Wave 68 source candidate (2026-09-25)

W67c is the last complete local gate: Release build and 300/300 CTests passed,
but its fresh native package smoke timed out. Wave 68 has only targeted app
builds and copied portable-runner contract tests; its native 30-second smoke
still fails. Font warmup/census removal and a narrower alias-only removal
were both restored under the owner's keep-only-if-verified condition. A
targeted Release app rebuild passed for restored source, but no complete
source gate followed. Current-binary package, accessibility, Windows 11 VM,
Windows 10, hardware, security and signing gates remain open. The archived R5
document holds item history; `docs/GUI_STARTUP_FIELD_NOTES.md` owns the timing detail. Future
plans under `docs/future/` remain parked.

## Historical package/VM proof: Wave 44 (2026-09-23)

The archived R5 document holds item history. Wave 44 passed a full
VS2022 Release build and all 287 registered CTests. Fresh portable ZIP staging,
static/runtime dependency checks, native Windows startup from staged and
extracted folders, and exact 159-file ZIP/extract hash comparison passed. On
the Windows 11 x64 VM, the transferred ZIP hash matched, 159 files extracted,
package startup smoke passed, and the app's accessibility audit reported
`SAK_ACCESSIBILITY_AUDIT_OK missing=0 checked=1950`. Evidence is under
`build/wave44-*`, including `build/wave44-vm-windows-startup-evidence.md`.
The retained Wave44 ZIP and `build/wave44-real-package-archive.log` still hold
its archive and binary hashes. A Wave45 staging-test attempt removed the old
global `Release/SHA256SUMS.txt`; it must not be cited as a current manifest.

Wave 45 changes ProcessRunner and the elevated helper after these package/VM
receipts. Wave 44 is historical proof, not proof of the current binary.
Neither wave certifies interactive
console UI, Windows 10, raw disks, external Apple media, hardware, live model
calls, signing, or the whole release. Seven vendor `/w` override warnings and
their 48 revealed strict diagnostics remain open, as do ProcessRunner process-
tree certification and portable-staging path replacement. The 25 reviewed local Qt
skips are not treated as executed external or destructive tests.

## Wave 48 local/Windows 11 scope (2026-09-24, not release certification)

The current-source VS2022 Release build and all 287 CTests passed. An earlier
full run failed 1/287 when integer-rounded MCP cleanup timed out before its
deadline; passing the original QDeadlineTimer to the semaphore fixed that
defect. Focused test passed 20 repeats and a copied-source early-return drill
went green/red/restored-green. Skip audit found 25 reviewed skips, none stale.
Whole-tree cppcheck, stale-inline-suppression reveal, dead-code probe, full
repository secret scan, and extracted-package Gitleaks scan passed.

Archive now builds and verifies candidate ZIP/checksum before publication,
retains prior outputs for checked rollback, and refuses incoherent prior
manifests or unresolved recovery markers. Owned PS7/5.1 fixtures exercised
compression and separate ZIP/checksum publish failures, same-name and new-name
releases, and copied-source rollback/prior-binding red drills. Fresh 157-file
ZIP had exact extraction hashes, no bundled logs, static/runtime check pass,
and native startup pass. Windows 11 VM matched ZIP/app hashes, passed native
startup and accessibility audit (`SAK_ACCESSIBILITY_AUDIT_OK missing=0
checked=1950`), and left no owned process or crash/temp/log items. Exact
evidence is `build/wave48-transaction-package-vm-evidence.md`.

One other fresh local stage of this same app binary timed out under the
unchanged 30-second native startup gate. Its later local/VM successes do not
erase that failure. Cold/intermittent startup is INCOMPLETE and blocks a
reliable release claim. Two-file archive publication is not crash-atomic;
interrupted transactions fail closed pending explicit recovery. The staging
path-swap race also remains open. Wave47 is historical for the older app and
archive script, not proof of current bytes.

Subsequent smoke-only startup phase diagnostics now flush the before/after Qt
and font-query boundaries, and the portable runner requires ordered markers.
Its 41 mocked contracts and copied-guard red drill pass. These newer source
bytes completed an all-target Release build and fresh 157-file stage/static
check. The first native stage then timed out under the unchanged 30-second
limit while complete CTest was concurrently running. Its flushed log stops at
the first GUI-thread font-family query after successful Qt initialization.
The complete CTest subsequently passed 287/287. Two independent fresh stages
of the same app hash passed the native smoke under PowerShell 7 and Windows
PowerShell 5.1 after CTest ended. See `build/wave49-startup-phase-evidence.md`.
The same W49 ZIP passed exact 157-file local extraction hashes, static/native
smoke, and extracted-directory Gitleaks. Windows 11 VM transfer/extraction
hashes matched, native smoke passed, and accessibility audit reported
`missing=0 checked=1950`; two runtime log items were retained after the audit,
so post-audit pristine state is not claimed. The earlier first-run timeout is
not resolved. Wave48 binary receipts are historical for these bytes.
Another uncontended fresh default-backend extract also timed out at the first
font query. An explicit-GDI arm passed, but a following A/B/B/A same-binary
comparison passed all four arms; no backend switch is justified yet. The
unchanged 30-second native startup reliability gate remains a release blocker.
After those W49 binary receipts, source-only cleanup removed the ineffective
DirectWrite override and escape hatch. Its old-code red/new-code green source
contract passed on both PowerShell hosts. W50 then passed a full Release
build, 287/287 CTests, current ZIP hash/extraction, and Windows 11 VM
native/accessibility checks. The first fresh local ZIP extraction still timed
out at the unchanged 30-second native gate: its forced font-family query
took 28839 ms. See `build/wave50-baseline-evidence.md`. W49 receipts are
historical for W50 bytes; the underlying timeout remains unresolved.
The owner-approved W51 lazy-font candidate compiled and passed 12 matched
fresh-ZIP native A/B/B/A runs, but whole-startup means were nearly equal and
neither arm reproduced the rare timeout. Under the owner's keep-only-if-
verified condition, it was reverted to exact W50 source hashes. The current
all-target build now exits 0, but the rebuilt app SHA256 is
`128403965F367238348DFA64B7CC0703FB68A6014E6F7169A9BBBBF656D6612C`.
The version header embeds build date/time; W50 package/VM receipts do not
certify these new bytes. W52 now has exact 157-file local extraction hashes,
static/runtime checks, an extracted-directory Gitleaks pass, and Windows 11
VM hash-matched native startup plus accessibility audit (`missing=0
checked=1950`). Final complete CTest passed 287/287; skip audit found 25
reviewed skips. The uncontended fresh local ZIP-extract native smoke passed in
22.823 seconds under the unchanged 30-second limit. See
`build/wave52-restored-evidence.md`. Earlier first-run timeouts remain a
release blocker; this later pass does not establish reliable startup.
Wave53 then removed five unnecessary nested test-launch policy overrides;
the app hash stayed unchanged, so W52 package/VM proof still binds to its
binary. The complete Release build and 287/287 CTest passed for the latest
test-script bytes; skip audit found 25 reviewed skips, none stale. Other
policy overrides and the startup reliability blocker remain open.
Wave54 removed nine additional test-only policy overrides with focused
red/green guards and real PS7/PS5 and Python test passes. The app binary is
unchanged; its full Release build and 287/287 CTests passed before Wave55.
Wave55 then repaired the portable-stage regression fixture's unbounded copy
of historical Release packages/ZIPs. Its unchanged 240-second CTest had
approached timeout at 221.77 seconds; the bounded fixture passed a focused
registered run in 84.74 seconds, and the full PS7/PS5 scripts passed with
independent exclusion drills. The first full gate failed 1/287 when a
different combined false-green test reached its 60-second timeout; staging
passed in 105.64 seconds under the same slow run. Portable and Ledger scopes
were then registered separately on PS7/PS5 without increasing their limits;
focused runs pass. The new full Release build and 289/289 CTests passed; in
that slow full run the split scopes took 16.55-22.83 seconds and bounded
staging 94.76 seconds under their unchanged limits. Skip audit found 25
reviewed skips. The actual production path-swap/crash-recovery risks are
unaffected.
Wave56 removed two more unneeded policy overrides from the review-unit and
release-readiness child launchers. Exact red/green guards plus isolated
success/failure and review timeout fixtures passed on PS7/PS5. No destructive
readiness workflow was invoked. The latest all-target Release build and
289/289 CTests passed, with 25 reviewed skips and none stale; hardware/VM
policy overrides remain individually open.
Wave59 removed the unnecessary Bypass flag from the VirtualBox guest-admin
inline probe. Its exact guard was red/green and the automation-VM security
fixture passed under PS7/PS5. No provisioning or destructive VM path was
executed. Its all-target Release build passed, but full CTest failed 1/290
when the second 18,043,854,848-byte APFS scratch image could not resize on
the system temporary drive. The failure log is retained at
`build/wave59-partition-core-failure.txt`; this is not a green release gate.
Wave60 routes that large test's images through the explicit
`SAK_TEST_IMAGE_SCRATCH_ROOT`. A focused run on D: (`Storage 4TB`, exFAT)
allocated both images but hit Qt Test's 300-second function timeout. The
failed-run images were removed after exact path/content checks; the log is
retained at `build/wave60-apfs-focused.txt`. With the documented Qt Test
timeout raised to 900000 ms, the same focused case passed on D: in 518182 ms;
its temporary directory cleaned itself up. The subsequent full D: diagnostic
was stopped after 174/290 tests: its partition-core test had 46 failed
assertions, and 13 test executables had failed under an all-exFAT temporary
environment. This is not a complete gate. The same full partition-core test
passed 322 assertions, zero failures on E: NTFS in 138731 ms. A direct
capability-based copy fix now has a successful targeted build, old-red/new-
green 8 KiB copy proof on D: exFAT, 4/4 APFS reader fuzz assertions on D:,
and 322 passing partition-core assertions on E: NTFS. It is not yet a full
gate: complete latest-source Release/CTest on E:, capacity/failure-cleanup
proof, and current-binary VM/package checks remain open. A separate new-image
sizing path still marks sparse only as a best effort, then resizes without a
non-sparse capacity preflight; its partial-image failure cleanup is also open
under R5-IDX-37. The copy fix does not close that create path.
Wave61 local gate then passed an all-target Release build and all 290 CTests
with temporary files on E: NTFS, in 1904.85 seconds. The skip audit found
5242 passed Qt functions and 25 reviewed skips, none stale. The built app
SHA256 is `8DD34358DBD3A5C2F9FDA5C5BEA2513689D9AA651AC0842856DF82C0F68D0C4A`.
The D: exFAT copy regression and APFS reader fuzz case passed on the fixed
binary. The fresh W61 package staged 157 files; ZIP SHA256
`3F4D4D893C5966F11277C2A9745E3FA762C83EBA226B5740D926166B555817D6`
matched on `WIN-11-VM`, and all 157 extracted member hashes matched locally
and on the VM. Local and VM native startup passed. The VM accessibility audit
exited zero with `missing=0 checked=1950`; its fetched status artifact hash
matched. The VM retained two log items/three extra runtime files after the
audit, not a pristine post-audit package. Details:
`build/wave61-local-and-vm-evidence.md`. Dense-capacity/failure-cleanup
drills, the separate APFS new-image capacity defect, reliable cold startup,
hardware and release gates remain open. This is local/package/Windows 11 VM
proof only, not full-app certification.
R5-IDX-38 also blocks file-backed APFS and HFS+ durability claims: the current
`flushDeviceBuffers` QFile branch flushes Qt buffers but does not call the
Windows `FlushFileBuffers` API for the OS file cache. Current green tests and
package startup do not prove those image writes durable across power loss.
New APFS image-format paths also close/hash the QFile without a checked OS
flush; a hash of cached bytes is not durable-write evidence.
Wave62 removed four blanket execution-policy bypasses from the certification
gap report's suggested commands. The real generated-list assertion went red
on the old text and the full certification-tool self-test passed under PS7
and Windows PowerShell 5.1 without overrides. No VHD or hardware command was
run. Host-side runbook commands now inherit policy; fresh extraction uses a
single-use path rather than deleting a fixed folder. The two UNC in-guest
Bypass examples still require separate proof or a direct fix. A fresh
complete Release/CTest gate for the changed script/test bytes is still
required; the W61 app/ZIP/VM proof binds unchanged binaries only.
That W62 all-target build exited zero, but complete CTest failed 1/290:
`test_process_capture` reached its existing 60-second timeout. A focused
registered rerun also timed out at a different subcase. W63 splits its core,
ownership, deadline, output, stdin and environment contracts into 12
separately bounded PS7/PS5 CTests (300 total), with no limit increase or
assertion drop. The focused 12/12 run passed. An initial CMake loop gave a
false static doc count (292 vs 300 live); explicit registrations now make
both doc-accuracy and live CTest JSON count 300. Full Release/CTest and skip
audit were still open at that point. W62 is not a green gate.
The first explicit W63 scoped run failed 1/12 in PS7 output. A repeated
output run showed the fixture's two-second Python receipt setup expired
before `parent.json` appeared; the test had hidden that original exception.
Controlled three-second parent and termination-utility receipt delays proved
the old waits red and bounded ten-second fixture-only waits green. Neither
production capture deadlines nor the 60-second CTest limits changed. Focused
PS7/PS5 output scopes passed after the fix. Each was then repeated five
times (10/10 green) under unchanged limits.
The final W63 all-target Release build exited zero and all 300 CTests passed
in 1613.35 seconds. Skip audit: 5242 passed Qt functions, 25 reviewed skips,
none stale. The app SHA stayed
`8DD34358DBD3A5C2F9FDA5C5BEA2513689D9AA651AC0842856DF82C0F68D0C4A`,
but the rebuilt helper SHA is now
`467AFBB372A9E8327531F3C8F0F7355E05B1FFD17380C504463A2BD098F1D778`.
Fresh W63 package/VM checks now bind the new helper: ZIP SHA256
`142B5B089986DA7C856FED559F67CF50A1447FB7A73E170EEA13742798FF3927`,
157/157 extracted member hashes matched locally and on Windows 11 VM,
native startup passed in both places, and the VM accessibility audit reported
`missing=0 checked=1950` with a fetched matching status hash. Two VM log
items/three extra runtime files remained after audit; see
`build/wave63-local-and-vm-evidence.md`. R5-IDX-35 through R5-IDX-38,
R5-IDX-40 and external/release gates remain open.
Wave64 has a gated shared APFS/HFS+ QFile flush fix. A read-only handle
test went red on the old Qt-only flush and green when the helper called
Windows `FlushFileBuffers` after Qt flush. The newly created APFS format path
still needs its own checked flush. The full partition-core test passed 322
assertions on E: and targeted cppcheck passed. The all-target Release build
then exited zero and all 300 CTests passed in 1924.96 seconds, with 25
reviewed skips and none stale. Current app/helper SHA256 values are
`3EE453FF4F755DAE13BB5D5421DD13C2E5A9B7A6A3B469F55F12BDA14B988FD3`
and `67B7E4546D11841B9F605046E4DE0EDEE14F43607FBA5992D475759F2EE0C622`.
Whole-project cppcheck passed with zero normal findings, 183/186 active
checkers and zero stale inline suppressions; dead-code probing found zero
high-confidence unique definitions. Fresh W64 ZIP SHA256
`04966536B01DBDA45D9D861F5EC229B255615FD8327E1AAD7A8DEAC72AB63BD5`
had 157/157 matching extracted files locally and on Windows 11 VM. Native
startup and VM accessibility (`missing=0 checked=1950`) passed on current
app/helper hashes. Two VM log items/three extra runtime files remained
after audit; see `build/wave64-local-and-vm-evidence.md`. This is not
physical power-loss certification, and the new APFS image-format path still
lacks its own checked OS flush.
Staging took 142.70 seconds under 240, and archive recovery took 171.41
under 180, versus 65.18/73.28 in W63; this sharply reduced timing
margin is open as R5-IDX-41, not a reason to raise limits. An isolated
focused rerun passed in 77.34/104.81 seconds, so the slow-run cause remains
unidentified. W63 package/VM proof is historical for the W64 binaries.
Wave65 moves the `/dev/sda` raw-looking-input assertion out of an inactive
non-Windows test arm and removes only that dead branch. A compile-successful
mutation of the production classifier made the now-active Windows test red;
exact source restoration rebuilt it green. This is a test-coverage fix, not
Linux application support. Full Release/CTest and current-package binding
were still open at that point.
The caller audit then found both Windows raw-device openers passing `/dev/...`
through to `CreateFileW`. Separate non-existent-path read/write tests were
red on the old OS error, and a whitespace-padded `/dev/sda` classifier test
was red. A shared canonical raw-open check now refuses these before native
open. Uppercase `/DEV/...`, backslash `\dev\...`, and padded mixed-case
spellings then made the classifier/read/write tests red on the old code;
normalized case-insensitive classification now routes them to that same
refusal. All three targeted tests and the full 324-function partition-core
test pass on E:, with no scratch residue. The all-target Release build and
300/300 CTests passed in 2361.54 seconds; skip audit found 5244 passed Qt
functions and 25 reviewed skips, none stale. Current app/helper SHA256 are
`9F52E92C8C35EAAE6047CC664B724BDF8E92983E7DB81D5FD2EC8DB621A8AC96`
and `332CFC4B96BDCAA73A72B30B9F880932F3C1290B6BBCBB8613D368C91B354DB0`.
Whole-project cppcheck passed with 183/186 active checkers, zero normal
findings and zero stale inline suppressions; dead-code probing found zero
high-confidence unique definitions. Fresh W65 ZIP SHA256
`7406BD0CEB3688E4DF2BBE1A4239B95D05E5AE2EF7B6A0B822CC4750EC4CDE45`
had 157/157 matching extracted members locally and on Windows 11 VM.
Native startup and accessibility (`missing=0 checked=1950`) passed on
current app/helper hashes. Two VM log items/three extra runtime files
remained after audit; see `build/wave65-local-and-vm-evidence.md`. W64
binary receipts are historical. The raw-path item is closed, but APFS/HFS+
capacity/durability, staging reliability and external/release gates remain.
W66's read-only cppcheck reveal removed the two broad missing-include
exceptions only in a private scan. It exposed 260 project and 5753 system
include diagnostics; 252 project names were generated Qt MOC files, while
the eight non-MOC names resolved under the real generated/vendor include
roots. The live suppressions and gate were not changed. Direct include
routing and a narrow, red-drilled MOC classifier remain open under R5-IDX-33.
The subsequent narrow QR include-root change removed its private-reveal
diagnostic, while a live LZFSE root candidate exposed a finding in vendored
code and was rolled back without a suppression. The all-target W66 Release
build and complete 300/300 CTest passed; whole-tree cppcheck, dead-code and
skip audits passed too (`build/wave66-local-evidence.md`). The rebuilt
app/helper hashes exactly match the W65 package-bound binaries, and neither
changed QA file is a ZIP member. W65 native/VM runtime receipts still bind
those binaries; the unproved LZFSE/generated/system include routing and
global algorithm-style exception remain under R5-IDX-33.
W67 subsequently changed `ai_command_guard.cpp`, a test source and the
registered QR reveal test. Focused builds/tests and private analyzer reveals
pass, but complete W67 CTest timed out `test_review_ledger` at 180 seconds
(299/300 passed, exit 8); the full gate is RED and package/VM binding for
these code bytes remains OPEN. W65/W66 runtime receipts are historical for the current
source candidate. A transient cppcheck capture-file cleanup lock remains
unfixed. The R5 tracking document was reconstructed from a verified Wave 41
Git object after a full-disk write failure; its recovery overlay, not older
historical checked markers, controls current claims. The three certifier
self-tests also retained unbounded image run folders in `build/test_results`;
successful-run cleanup is open and external evidence under `artifacts/` was
not deleted.
W67b then passed `test_review_ledger` in 85.99 seconds in the complete suite,
but `test_mutation_runner` failed its exact descendant-exit postcondition:
the complete gate remained 299/300, exit 8. Bounded Job member handle pinning
and fail-closed negative guards are now a focused-tested candidate under
R5-IDX-45. The full gate and current package/VM binding remain open.
W67c then passed the complete all-target Release build and 300/300 CTests
(skip audit: 5244 pass, 25 reviewed skips, none stale). Whole-tree cppcheck
and dead-code gates passed; the algorithm-style reveal fell to 280 without a
new suppression. A fresh 157-file stage passed static/runtime checks, but
its default 30-second native startup smoke timed out at the first font
database query (`build/wave67c-package-native.log`). One log remained, no app
process. Current package/VM and release readiness stay RED/OPEN; do not cite
W65 native/VM receipts for the changed W67c app binary.
Historical Wave57 adds explicit recovery for versioned interrupted archive transactions:
normal publication still refuses stale markers, while an operator-requested
recovery validates lock/snapshot/output hashes and either keeps a complete
candidate pair or restores the prior pair. Owned hard-crash/tamper fixtures
pass under PS7/PS5. Archive and staging scopes are separately registered
(290 CTests), with unchanged limits. Full Release build and 290/290 CTests
passed. The current-script W57 ZIP has exact 157-file local extraction,
static/runtime/native smoke and Gitleaks passes; Windows 11 VM ZIP/app/helper
hashes matched, with native smoke and accessibility audit passing. See
`build/wave57-archive-recovery-evidence.md`. Staging path replacement,
physical crash durability, elevated-helper live action and reliable cold
startup are not certified by those checks.

Interrupted archive recovery is operator-requested, not automatic. After
confirming no publisher is running, keep the exact lock and transaction
directory intact and invoke the archive script with the original build root
and package name plus `-RecoverInterrupted`. The command refuses an absent,
active, unversioned, wrong-name or tampered record; never delete the marker
or force a new archive over an unproved pair. Recheck the resulting ZIP and
`SHA256SUMS.txt` hashes before using them. `-CleanMutableRuntimeData` cannot
be combined with recovery. This runbook is for versioned process-interrupted
transactions only, not a power-loss certification or a path-swap workaround.
No W51 candidate full-suite or VM certification is credited.

This proves only local plus one VM path. Windows 10, visible interactive UI,
raw-disk and adapter APPLY, external media/hardware, live model, signing, and
the release matrix remain open. ProcessRunner cancellation and timeout cleanup
have separate copied-source red drills with outer Job containment; the
elevated-helper live action path has not been exercised on the VM. Do not
archive R5-P7-20 or mark the release certified on this scope.

## PUBLISHED CREDENTIAL: macOS cert-rig VM password (accepted risk, SETTLED)

The section that stood here described this as a PRE-PUSH blocker and stated that the finding was
being left failing rather than allowlisted. Both statements stopped being true on 2026-08-26 and
nothing updated them, which is exactly the staleness R5-IDX-7 tracks -- and worse here, because a
reader checking the project's security posture would have been told a control was armed that had
been deliberately, and correctly, stood down. Recorded as R5-IDX-20.

- WHAT: the macOS cert-rig VM password and its SSH hostkey fingerprint, committed in
  `docs/APFS_LIVE_RECERT_FOLLOWONS.md` (introduced at commit 08035cf1, flagged by
  `scripts/scan_secrets.ps1` on a full-history run as `generic-api-key`).
- WORKING TREE: redacted 2026-08-25. The doc points at the UNTRACKED `temp/creds.md`, so no
  FUTURE commit carries the credential. The historical blob is untouched and always will be.
- PUBLISHED. The branch was pushed to `origin/dev` on 2026-08-27 and commit 08035cf1 is an
  ancestor of it, so the credential is on GitHub now. This was an owner decision, not an
  accident: the VM is reachable only from inside his LAN, so he accepted the exposure as low
  risk rather than rewrite 1594 commits ("scrubbing the history sounds bad"). Options (2)
  rewrite history and (3) never push are therefore both spent.
- ALLOWLISTED, with authorization. The fingerprint
  `08035cf1...:docs/APFS_LIVE_RECERT_FOLLOWONS.md:generic-api-key:109` is entry 4 in
  `.gitleaksignore`, recorded there as a REAL credential accepted as low risk rather than
  dressed up as a false positive. It is one exact `commit:file:rule:line` fingerprint, so it
  silences that one historical finding and nothing else; a path glob or a bare rule name there
  would disarm the scanner for every future secret in the file, and that is still forbidden.
- WHAT NOW STOPS THE NEXT ONE: the `gitleaks-staged` pre-commit hook, added alongside the
  allowlist entry, scans the staged diff before a commit exists. The full-history scan could
  only ever report a credential that had already been committed; this one refuses it at the
  point it would enter history.
- NOT BEING ROTATED, and that is a decision rather than an omission. The owner ruled on
  2026-08-27 that the password stays: the certification-rig VMs are reachable only from this
  machine's local network, are not exposed on any external route, and hold nothing beyond the
  rigs themselves. The published string is a credential to a LAN-only target, which is the same
  basis on which the allowlist entry was authorized the day before. Nothing is waiting on
  anyone, and no agent should re-raise it as an open action.
- WHAT WOULD CHANGE THAT: if a cert rig is ever reachable from outside the LAN, or reused for
  anything beyond certification, the risk this decision accepted no longer holds and the
  password must be rotated before that happens. That is the condition to check, not the calendar.
- Tracked as R5-IDX-20, now closed.

## Automated Gates

Required before a release candidate is published:

- Full Release build succeeds.
- Full CTest suite passes with zero failures.
- Secret scan passes.
- Blocking-pattern guard passes.
- Accessibility, raw style-token, raw style-literal, GUI magic-number, global magic-number, logged dialog, Partition Manager certification-matrix-integrity/commercial-destructive-feature-matrix/external-checklist/external-lab-package/certification-gap-report/VHD-preflight/certification-artifact-bundle/feature-matrix/evidence-payload/release-claim/strict-handoff, and Lizard gates pass.
- Third-party license audit passes.
- The download library is current (coordinator, 2026-11-17): right before the release candidate
  is built, `test_image_catalog_freshness` runs (tooling-extended) and every entry's listing,
  checksum and signature is proved live. Any failure or flag (a pin behind the vendor, a newer
  release line, a key expiring within 90 days) blocks the candidate until the pin, its fixture and
  its tests are moved and the run is clean.
- Dr.Web LiveDisk (coordinator, 2026-11-17): Doctor Web publishes only an MD5 beside a file it
  rebuilds daily, and on 2026-11-17 its CDN served the new ISO while the .md5 still named the old one
  (S.A.K. refused every copy and said so plainly; an hour later the .md5 named the copy it had
  served). At the pre-rc
  freshness and live pass, drweb-livedisk must download and verify; if it still mismatches, the
  entry is marked unavailable in the catalog with that reason rather than shipped broken.
- Full driver-level APFS (A1-A8) and HFS+/HFSX (H1-H8) write is Apple-certified - Apple `fsck_apfs`/`fsck_hfs` + macOS-kernel mount at every milestone, with physical-USB destructive + crash-interruption + rollback at the A8/H8 track gates (evidence `external.apfs-a8-physical`, `external.hfs-h8-physical`). Capability status is owned by `certification/APPLE_FILESYSTEM_CAPABILITY_MATRIX.json`; the archived driver plan is its narrative realization record; this is a distinct scope from the Partition Manager destructive-operations claim level.
- Partition Manager non-native filesystem tools remain blocked unless
  `tools/filesystem/manifest.json` has pinned id/version/upstream/license/source-hash/binary-hash/file-system/operation metadata,
  matching bundled binary hashes, and hashed `runtime_files` for companion
  DLL/license/source/helper artifacts. CMake requires the manifest at configure
  time, `scripts/check_partition_filesystem_tool_manifest.ps1` rejects missing
  metadata, path traversal, missing binaries, hash mismatches, and unmanifested
  files under `tools/filesystem`, `scripts/check_third_party_licenses.ps1`
  requires license coverage for any approved manifest tool, and portable
  staging/smoke checks require the manifest in the release package. Current
  manifest approval includes e2fsprogs 1.47.4 `e2fsck` for ext2/ext3/ext4
  `check-read-only` and confirmed `repair`, `mke2fs` for confirmed `format`,
  and `resize2fs` for confirmed `resize`; it also includes hfsprogs
  540.1.linux3-6+sak-msys `newfs_hfs` for HFS+/HFSX confirmed sparse-staged
  `format` and `fsck_hfs` for HFS+/HFSX confirmed sparse-staged `repair`.
  Confirmed ext format, repair, adjacent grow, and same-start shrink now route
  through Pending Operations, safety validation, Apply review, elevated
  PowerShell execution, manifest/hash revalidation, and explicit confirmation,
  with destructive VM raw-media proof and destructive physical USB proof passed
  on 2026-06-05. HFS+/HFSX format/repair routes through the same queue,
  raw-target identity, manifest/hash, Apply review, and confirmation model with
  sparse staging, image-level tool proof, and physical raw-partition HFS mutation
  proof recorded. ext includes
  read-only directory listing, selected-file extraction, bounded recursive
  directory export through original parser code, and allowlisted elevated
  read-only raw-probe retry when the normal process cannot open
  `\\.\PhysicalDriveN`; Linux swap includes read-only header
  version/page-size/UUID/label metadata plus confirmed original SWAPSPACE2 v1
  format through Pending Operations, raw target identity, Apply review,
  generated UUID/label metadata, page-size selection, and explicit
  confirmation; XFS/Btrfs includes read-only superblock metadata, lightweight
  sanity notes, and original-code metadata consistency reports from captured
  probe data; APFS includes read-only container superblock, checkpoint ring
  indexes/windows, object-map OID, visible object-map tree-anchor metadata,
  visible referenced root/non-root B-tree node-header metadata, root
  `btree_info_t` metadata, volume-OID metadata, bounded probe-window
  volume-superblock candidate metadata, referenced-object-header preflight for
  known OIDs found in the probe window, lightweight
  block-geometry/checkpoint-window sanity notes, original-code metadata
  consistency reports, metadata object-checksum validation on APFS object
  blocks, volume browse, selected-file extraction, and bounded recursive
  directory export; HFS+/HFSX includes read-only header metadata,
  catalog consistency checks, attributes B-tree key scans with fork/inline
  metadata reporting, catalog listing, selected data/resource-fork extraction,
  selected attribute-value extraction, bounded recursive directory export with
  `.rsrc` sidecars, catalog/data/resource/attribute extents-overflow
  resolution, image-only data-fork overwrite, data/resource-fork
  allocated-block grow/shrink replacement, bounded initial-extent allocation
  growth, explicit zero-length truncate, constrained empty-file and empty-folder
  create/delete, single-leaf catalog rename/move, bounded file create with data-fork allocation, allocated-file
  delete, optional released-block zeroing for file/folder-tree delete, bounded folder-tree delete, inline-attribute and fork-backed-attribute
  replacement/growth with read-back verification through `sak_hfs_writer_cli.exe`,
  selected raw-partition staged data/resource-fork, single-leaf catalog rename/move, bounded create/delete with optional released-block zeroing, and
  inline/fork-backed-attribute mutation including bounded growth through the HFS File queue/apply path, and
  confirmed sparse-staged `newfs_hfs` format plus `fsck_hfs` repair. HFS File
  Apply must stage the direct or wrapped HFS logical volume span, not the whole
  containing partition, and physical proof is recorded at
  `artifacts/partition-manager-certification/vm-lab/external-evidence/external.hfs-file-apply-physical/report.json`
  with data/resource/inline-attribute raw read-back hashes plus optional secure
  released-block zeroing proof for file/folder-tree delete and final root-listing
  absence. Journaled HFS+
  `fsck_hfs` exit code 8 may be tolerated only on this explicit journaled
  HFS File mutation workflow and only with final read-back proof. APFS has a compiled fail-closed writer certification preflight,
  original Fletcher-64 APFS object checksum calculation/stamping/verification,
  deterministic image-only mutation plan generation, generated-layout
  queue/apply root-file, empty root-directory, root-directory child-file, and
  volume-label mutation proof; the full A1-A8 APFS driver track - inline
  compression, credential-gated encryption, in-place file + directory mutation,
  snapshots, multi-volume, clones/sparse/hard-links, and in-chunk resize - plus
  the H1-H8 HFS+ track (streaming B-trees, underflow merge, hard-links/symlinks,
  attribute overflow records, big-endian journal replay, wrapper write,
  decmpfs read+write) are Apple-certified (see
  `docs/archive/APFS_HFS_FULL_DRIVER_WRITE_PLAN.md`). Deep XFS/Btrfs tool checks and
  XFS/Btrfs writes remain blocked; APFS Fusion/Tier2, container shrink +
  chunk-adding grow, and arbitrary non-generated Apple-media mutation at the
  Apply layer stay fail-closed by design.
- APFS writer infrastructure is release-allowed only while fail-closed:
  `PartitionApfsWriter` may compute/stamp/verify object checksums, build a
  deterministic image-only mutation plan shape, build a new APFS image-only
  format scratch image for certification, validate structured image-only
  execution evidence, and expose only generated-layout create/format,
  checksum-repair, bounded root-file write/patch/delete, empty
  root-directory create/delete, root-directory child-file write/patch/delete,
  volume-label change, snapshot create/delete/revert, file clone,
  file hard-link, and in-chunk container resize actions through UI/queue/apply.
  (Corrected 2026-08-30: the list ended at volume-label change and was closed
  with "only", but `partition_manager_panel.cpp:10285-10291` reaches snapshot
  create/delete/revert and container resize from the APFS Container dialog, and
  `ApfsCloneRootFile`/`ApfsHardlinkRootFile` are declared operation types. Those
  shipped with the A1-A8 certification, so the code is not exceeding policy --
  but a readiness doc that UNDERSTATES which destructive operations are
  UI-reachable is wrong in the direction that matters, since a reviewer using it
  to decide what needs certifying would never look at snapshot-revert or resize.) The certifier-generated format image must detect as
  APFS, report nonzero spaceman free bytes, round-trip the requested volume name,
  list the generated root directory, and read back the seeded multi-block proof
  file through the read-only APFS browser. The certifier-only write lane may copy
  a generated APFS image to a separate scratch image, add, replace, byte-range
  patch, or delete one bounded root regular file, add/patch/delete one bounded
  regular child file inside a supported generated root directory, preserve
  existing bounded root regular files/directories, zero the previous generated
  file-data region on delete, and prove create/add/replace/patch read-back plus
  delete negative-read-back, empty-directory read-back, and sibling preservation
  for generated images.
  The hidden existing-image format lane may overwrite only after destructive
  wipe confirmation and must prove post-format APFS detection plus empty-root
  browse. The raw-capable target API and read/write raw-device opener must stay
  fail-closed unless the request carries raw-target opt-in, non-image-only writer
  options, destructive evidence, and raw hardware certification evidence. The
  APFS raw-format validation lane must run only through
  `scripts/run_partition_manager_apfs_raw_format_validation.ps1` or its UAC
  launcher on pinned expendable APFS GPT media; passing this lane is required
  before any APFS raw format/write/patch/delete, empty-root-directory create/delete,
  root-directory-child-file write/patch/delete, volume-label change, or repair
  certifier claim can be made. The previous 2026-06-12 PDT / 2026-06-13 UTC
  51 GB JMicron run `run-20260612-192652` is retained as Windows-side evidence
  only because Apple kernel validation later rejected the large generated
  spaceman geometry. Current Windows-side proof passed on a JMicron USB enclosure
  (serial withheld), disk 2 partition 2, 134,217,728 bytes, at
  `artifacts\file-management-live-certification\disk2-apfs-128mb-raw-format\report.json`;
  Apple-native validation has since been completed across the full A1-A8 driver
  track, incl. the A8 physical-USB destructive/crash/rollback gate
  (`external.apfs-a8-physical`), so the 128 MiB JMicron run is retained as the
  I1-era Windows-side evidence the multi-CIB/CAB geometry later superseded. The accepted lane uses bounded APFS detection/root-listing readback, generated-layout-gated
  root-file write/readback, generated-layout raw root-file byte-range patch,
  generated-layout empty root-directory create/delete with empty-listing and
  root-absence proof, root-directory child-file write/read/patch/delete proof with
  SHA-256 `f22535d6b86d4744537a0f58cdfc613162efa764610a9b191b53d5762a63566e`,
  patched child-file SHA-256
  `1d45dc05a258a2e29a7b77cdf5a6763e8f6ac138ee0c4066d6aaf6115eb45d27`,
  non-empty directory delete blocker proof, intentional generated metadata block
  199 checksum corruption, in-place checksum repair across the generated
  metadata block set with
  patched-file read-back, generated-layout raw volume-label change with relabeled
  root-listing proof and patched-file hash preservation, raw root-file delete
  with negative read-back, and an intentional full raw-device SHA-256 skip on a
  one-spaceman-chunk target. The
  certifier-only repair lane may
  restamp recognized APFS metadata object checksums in a separate generated
  scratch image and must prove corrupt-browse failure before repair plus
  post-repair listing/read-back; it is not raw-media APFS repair approval.
- APFS read-only browsing must fail closed on corrupt APFS metadata object
  checksums. File extent payload blocks are not validated as APFS object blocks.
- File Management cross-filesystem proof is destructive and remains outside
  CTest. The latest live lane wrote to pinned expendable physical media through
  `scripts\run_file_management_live_filesystem_certification.ps1`: APFS on
  a JMicron USB enclosure, disk 2 partition 2, passed File Explorer
  create-directory, write/read, duplicate finder scan, advanced search,
  delete-file, negative read, and delete-directory at
  `artifacts\file-management-live-certification\disk2-apfs-script-after-fix\file-management-live-certification.json`;
  HFS+ on the Best Buy NVMe enclosure, disk 3 partition 3, passed the same
  lane plus rename at
  `artifacts\file-management-live-certification\disk3-hfs-script-after-fix\file-management-live-certification.json`.
  APFS destructive File Management proof is Apple-native certified across the
  A1-A8 driver track (incl. the A8 physical-USB gate, `external.apfs-a8-physical`);
  the earlier 128 MiB Windows-side run is retained as I1-era evidence.
  File Organizer generic moves remain local/mounted-file-API only.
- 2026-07-12 File Explorer command-route certification closed the Files-like
  plan's live-cert lane. The bridge now write-enables any known-size in-range
  APFS raw/image target (size superblock-derived for raw partitions),
  S.A.K.-generated and real Apple-created (foreign) alike. Evidence: foreign-APFS
  full destructive command route on a 7.45 TB real newfs_apfs container with
  Apple-derived `apfsck -cw` EXIT 0 clean
  (`artifacts\file-management-live-certification\disk2-foreign-apfs-destructive\`);
  HFS+ destructive command route (adds rename/read-after-rename) on a 256 MiB
  Apple-HFS partition with bundled `fsck_hfs` and probe `--hfs-check` clean
  before and after
  (`artifacts\file-management-live-certification\disk1-hfs-file-management-cert\`);
  ext4 read-only copy-out and XFS/Btrfs metadata-only blockers on WSL-built
  images
  (`artifacts\file-management-live-certification\ro-ext-xfs-btrfs-20260712\`).
  Unknown-size / out-of-range / snapshot-frozen / Fusion / locked-encrypted APFS
  targets stay read-only with exact blockers. Full local CTest is 257/257
  (corrected 2026-08-30; this said 142/142, the same stale figure the README
  test badge carried).
- Partition Manager ext/HFS+/APFS image browsers must open both normal image
  files and read-only Windows raw partition aliases through
  `openFileOrRawDeviceReadOnly`; physical Apple proof requires HFS+ and APFS
  root listing and can require selected-file read proof, HFS+ selected-attribute
  proof, plus APFS bounded export proof with
  `scripts/run_partition_manager_physical_apple_probe_validation.ps1 -RequireHfsFileProof -RequireHfsAttributeProof -RequireApfsFileProof -RequireApfsExportProof`.
  Current physical proof read `/.fseventsd/0000000000d34037` from the
  expendable APFS partition and recorded SHA-256
  `d5b58364da8b5f9e7996bcc9494db9f93a76484fc137e5aa6153809b8935c0d4`;
  APFS bounded export proof exported `/.fseventsd` with 6 files,
  0 directories, 6 scanned entries, and 67906 bytes.
  (Corrected 2026-08-30: these figures said the APFS proof read `/Fonts/00TT.TTF` at 25056 bytes with sha `d075a134...` and exported `/Fonts` with 63 files / 1 directory / 64 scanned entries / 21161830 bytes. That file and hash are the HFS+ proof's -- `hfs-read-00tt.json` in the same evidence directory records them against HFS+ -- so an HFS+ read was attributed to APFS. `/Fonts/00TT.TTF` does exist on the APFS partition (`apfs-list-file-candidate-directory.json` lists it at 25056 bytes; the operator copied files to both Apple partitions), but no APFS READ of it with a recorded hash exists, and the `/Fonts` export figures appear in no artifact at all. The APFS proof picks its subject by bounded candidate search, so the final run selected `/.fseventsd` instead. Quote the artifact, not the filename: this proof rewrites its own subject every run.) The same report records HFS+
  detection, root metadata, `total_bytes=127724052480`,
  `free_bytes=125197647872`, and selected-file proof for
  `/polyhavenassets_blendermarket_v1.2.0  (Blender 4.5+).zip` with SHA-256
  `72222f9f83d177ea9a2970edb756ab9f3f9f6b00a12f47af63259f215d970709`.
  HFS+ selected-attribute proof also passed by reading inline attribute
  `com.apple.decmpfs` for file ID 1894 at 16 bytes with SHA-256
  `e2aed0d76e90c81c39f9916d56a8f1631c440aec356877ea7dae197b069ea64f`; the
  report records `validation_requirements` showing HFS file, HFS attribute,
  APFS file, and APFS export proofs were required.
  The five-partition APFS physical lane also passes the all-partition APFS
  file/export proof flags using bounded recursive candidate search, including
  hidden Apple metadata directories when no visible regular file is present.
- APFS free-space reporting must stay verified both for probe-window
  space-manager objects and for checkpoint data outside the first 2 MiB probe
  window. The current physical regression command is
  `scripts\run_partition_manager_physical_apple_probe_validation.ps1 -DiskNumber 3 -AllowMissingHfs -ProbeAllApfsPartitions -RequireAllApfsPartitions`;
  it passed against five APFS partitions on a second expendable non-boot USB
  disk and recorded nonzero `free_bytes` for every APFS partition under
  `artifacts\partition-manager-certification\vm-lab\external-evidence\external.apple-apfs-multipart-physical\report.json`.
- Partition Manager non-native write payloads must use the exact selected
  `\\?\GLOBALROOT\Device\HarddiskN\PartitionM` raw partition alias. Missing,
  forged, or mismatched paths are blocked by safety validation and script
  generation before Apply, and queued ext repair keeps the destructive target
  field read-only.
- Partition Manager ext browse is read-only and preserves symlink metadata by
  displaying targets and exporting `.symlink.txt` sidecars; it does not follow
  symlinks or create links on Windows.
- QRC resource verification passes.
- Portable package smoke passes from a clean extracted folder.
- Startup E2E smoke passes from the packaged folder.
- All packaged `.exe` and `.dll` files have valid Authenticode signatures, and the first-party
  `sak_*` binaries are signed by exactly the release publisher, `$SakPublisherSubject` in
  `scripts/authenticode_signer.ps1` (the certificate's full subject), the publisher sakutility.com
  names. Bundled third-party tools keep their vendor's signature.
- `SHA256SUMS.txt` is regenerated after signing.

Use:

```powershell
$version = (Get-Content VERSION -Raw).Trim()
$packageName = "SAK-Utility-v$version"

powershell -NoProfile -File scripts/stage_portable_release.ps1 `
  -BuildDir build\Release `
  -PackageName $packageName

powershell -NoProfile -File scripts/create_release_archive.ps1 `
  -BuildDir build\Release `
  -PackageName $packageName

$extract = Join-Path 'build\Release' ('clean-readiness-extract-' + [guid]::NewGuid().ToString('N'))
if (Test-Path -LiteralPath $extract) { throw "Extraction target already exists: $extract" }
Expand-Archive -LiteralPath "build\Release\$packageName-Windows-x64.zip" -DestinationPath $extract

powershell -NoProfile -File scripts/check_release_readiness.ps1 `
  -PackageRoot $extract `
  -RequireSignedPackage
```

`check_release_readiness.ps1` expects a clean package folder. Startup smoke
creates normal runtime folders such as `data\logs` and `data\temp`, so run the
aggregate readiness gate against a fresh extract when validating the ZIP.

For unsigned local preflight, run the same command without
`-RequireSignedPackage`; signed package validation remains required before
publication.

Partition Manager certification defaults to a non-mutating plan-only harness run
so release readiness can run on ordinary CI and developer shells. When a strict
elevated disposable-VHD report already exists, verify that archived VHD evidence
against that report instead of generating a new plan-only report:

Default readiness also writes `external-evidence.template.json`,
`external-evidence.checklist.md`, an `external-evidence/` per-gate lab package,
`vhd-preflight.json`,
`certification-gap-report.json`, `certification-gap-report.md`, and
`certification-artifact-bundle.json` under the selected certification root, then
verifies that the Markdown checklist contains every external gate, safety
contract, required evidence key, required value hint, and artifact path from the
same certification matrix. The JSON manifest remains the verifier input; the
Markdown checklist is the human lab run sheet generated from the same matrix.
The lab package contains one run-sheet directory per external gate and is
verified by `scripts/check_partition_manager_external_lab_package.ps1`; each
directory includes a `report.template.json` scaffold for the local evidence
report. After lab operators save completed per-gate `report.json` files, run
`scripts/update_partition_manager_external_manifest_from_reports.ps1` to import
them into the external manifest; the importer rejects wrong IDs, stale matrix
contracts, missing evidence keys, blank values, wrong required values, and
missing verification summaries. Pass `-ChecklistPath` and
`-OutputChecklistPath` so the importer writes a paired checklist for the
imported manifest; it also refreshes the per-gate run-sheet README and
`report.template.json` manifest references under the evidence root. The package
does not count as evidence until the imported JSON manifest is filled with
passed, non-empty payload values plus real artifact paths or HTTPS URLs.
The gap report is the current machine-verified list of incomplete VHD and
external gates, including evidence keys, safety contracts, and next commands.
Those next commands are status-aware: once strict VHD evidence is complete, the
report moves operators to external evidence collection, per-gate `report.json`
import, and the strict hardware handoff instead of asking for another VHD run.
The artifact bundle hashes the current status, harness report, VHD preflight,
gap report, external manifest, and lab checklist so release handoff artifacts
cannot silently drift apart.
The VHD preflight report records whether the current host has administrator
rights, required Storage cmdlets/tools, enough temporary drive letters, and
enough workspace for the elevated disposable-VHD certification run. Default
readiness records blockers without failing a non-admin developer shell; use
`scripts/test_partition_manager_vhd_preflight.ps1 -RequireAdministrator
-RequireReady` immediately before starting a strict VHD run.
Partition Manager certification runs on the rig, and its evidence is committed. `docs/PARTITION_MANAGER_CERTIFICATION.md` has the procedure, and readiness checks what was committed.

## Clean VM Manual QA

Run on a fresh Windows 10/11 x64 VM with no repo checkout and no developer
environment variables:

Latest VM smoke evidence: on 2026-06-02 PDT, VirtualBox 7.2.8 VM
`SAK-PM-Lab-Win11` booted Windows 11 25H2 and launched
`\\vboxsvr\sakrepo\build\Release\sak_utility.exe` from a read-only shared
folder. `SAK_STARTUP_SMOKE_OK` passed, and the visible Partition Manager UI
rendered 3 disks, including two RAW 4 GB data disks, in
`artifacts\partition-manager-certification\vm-lab\sak-utility-share-partition-manager-mouse-fixed.png`.
That smoke proved read-only shared-folder startup and non-admin inventory. It
did not prove destructive guest mutation because the guest token was not
administrator.

Follow-up destructive VM smoke passed on 2026-06-02 07:44 PDT in the same VM
after UAC elevation produced `is_admin=true`. The smoke mutated only disposable
4 GB VirtualBox data disks 1 and 2 after boot/system/model/size guards, verified
GPT NTFS create/format/resize/delete/clear on disk 1, verified MBR
FAT32-to-NTFS conversion and clear on disk 2, and left both data disks RAW,
non-boot, and non-system. Evidence:
`artifacts\partition-manager-certification\vm-lab\partition-vm-admin-report.json`.
This does not replace the 18 external VM/hardware/lab gates required for
the hardware-certified claim level.

AI Assistant VM live E2E passed on 2026-06-03 PDT / 2026-06-04 UTC in the
same `SAK-PM-Lab-Win11` Windows 11 VM from shared root `\\vboxsvr\sakrepo`.
The package-only harness read the OpenAI key from the provided key file without
writing it to reports, then passed `test_openai_responses_client.exe` with live
Responses API plain-response and function tool-loop smoke, portable startup
smoke, runtime accessibility audit, and the AI smoke checklist. Evidence:
`artifacts\ai-assistant-vm-smoke\run-20260604-033445\ai-assistant-vm-smoke-report.json`.

AI Assistant current-binary host/live quality pass completed on 2026-06-04 UTC:
Release `sak_utility`, `test_ai_subagent_runner`, `test_ai_chat_title`,
`test_ai_prompt_assembler`, `test_ai_orchestrator`, `test_ai_workflow_evals`, and
`test_openai_responses_client` built successfully; targeted CTest passed 7/7;
live OpenAI plain response and function tool-loop CTest passed using the key
file without printing the key; host package/live smoke passed at
`artifacts\ai-assistant-vm-smoke\run-20260604-060003\ai-assistant-vm-smoke-report.json`.
The latest local follow-up on 2026-06-07 PDT / 2026-06-08 UTC passed the full
Release CTest suite at 136/136, release readiness, `git diff --check`, and the
Release app/helper rebuild after the APFS empty root-directory writer slice,
HFS secure-delete physical proof, docs sync, and lizard refactors.
The follow-up multi-agent quality pass removed the production UI serial-only
cap for workflow delegates: read-only delegate phases can now run up to three
parallel subagents with a fresh OpenAI model client per subagent, while
mutating and conditional phases remain serialized by the orchestrator.
The latest chat-continuity pass now persists assistant response ids into
transcript metadata and restores the last assistant response id when a saved
chat is reopened, preserving Responses API `previous_response_id` continuity
for follow-up turns instead of detaching the reopened chat from server-side
conversation state.
The latest UI polish pass also adds result-bubble copy buttons, Enter-to-send
with Ctrl+Enter newline behavior, New Chat draft reset semantics, visible
background-agent counts, workflow-selection role preview without a role dropdown,
first-prompt role inference with explicit user role-switch support, and an exact composer-side
`Ctx: x/y` context-window meter tied to the selected model through OpenAI
`/v1/responses/input_tokens` so operators can judge when summary/report
compaction is needed.
The current local package proof staged `S.A.K.-Utility-0.9.1.9` (STALE: `VERSION`
is 0.9.3 and the recipe below produces `SAK-Utility-v0.9.3`; this proof
predates the version bump and needs re-running before release), passed portable
dependency smoke, passed portable startup E2E smoke, passed package-root release
readiness, and rebuilt `S.A.K.-Utility-0.9.1.9-Windows-x64.zip` after the
refactors.
Current staged-package hashes:
- `sak_utility.exe`: `E587E51085199FF18027AF43883DFAA9FD6841FE2129DE0F72A953A7357D9277`
- `sak_elevated_helper.exe`: `EC64933550AC73948F6113E4F7E800EF3BF4EDD084409168F330465DCF53B045`
- `S.A.K.-Utility-0.9.1.9-Windows-x64.zip`: `1DA03D804D0A9EA87DB950BDE49D70482A4BE2D6DB59E532C75F0403D9819261`
The earlier current-binary VM rerun attempted a blank-password guest-control
login and failed before launching the in-guest harness. Do not use blank
guest-control auth for this VM. The fixed host path uses a real guest password
file resolved from the VM unattended metadata or `temp\vm-auth`, then passes it
to `VBoxManage guestcontrol --passwordfile`. For production-grade noninteractive
VM gates, the token must already be a direct administrator token. Keypress-based
UAC acceptance is fallback-only and must be enabled explicitly with
`-AllowUacKeypressFallback`; normal reruns should use the dedicated automation
VM created by `scripts/new_partition_manager_automation_vm.ps1`. This is not a
blocker for non-destructive AI Assistant readiness because the current-binary
local and host package/live smoke passed.

Partition Manager ext filesystem write support has a dedicated destructive VM
gate. Preferred host-driven run:

```powershell
powershell -NoProfile -File `
  scripts\launch_partition_manager_vm_gate_host.ps1 `
  -Gate ext-filesystem `
  -DiskNumber 1 `
  -FileSystem ext4
```

The host launcher resolves the real VM guest password file, validates
guest-control auth, requires a direct administrator token, runs the destructive
runner through guestcontrol, and waits for a fresh report. If the legacy lab VM
only provides a filtered token, the launcher fails before deleting stale
evidence unless `-AllowUacKeypressFallback` is supplied explicitly. Manual
in-guest launch is still valid from the `SAK-PM-Lab-Win11` desktop:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File `
  \\vboxsvr\sakrepo\scripts\launch_partition_manager_ext_filesystem_vm_gate_local.ps1 `
  -DiskNumber 1 `
  -FileSystem ext4
```

The elevated runner verifies the bundled e2fsprogs hashes, formats a raw ext4
partition, runs the confirmed repair command path, grows the partition with
`resize2fs`, shrinks the file system before shrinking the partition, rechecks
the filesystem, clears the disposable disk, and writes
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.ext-filesystem-write\report.json`.
Latest evidence passed on 2026-06-05 against
`\\?\GLOBALROOT\Device\Harddisk1\Partition2` with exit code 0 for format,
repair, read-only checks, grow, shrink, and cleanup. Keep future non-ext writes
blocked until operation-specific proof exists.
An unattended direct-admin rerun also passed in dedicated VM
`SAK-PM-Automation-Win11` on 2026-06-05 PDT / 2026-06-06 UTC. The host report
`artifacts\partition-manager-certification\vm-lab\host-launch\ext-filesystem-20260605224315.json`
records `launch_mode=direct-admin`, `direct_admin_token=true`, and
`uac_accept_sent_at=null`; the gate report is
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.ext-filesystem-write\report.json`.
The host launcher now retries Guest Additions desktop readiness before starting
guestcontrol work so a cold-boot VM does not fail on one early `waitrunlevel`
miss.

Linux swap raw-partition automation rerun passed on 2026-06-05 PDT /
2026-06-06 UTC in dedicated VM `SAK-PM-Automation-Win11`. The VM creation report
records `direct_admin_guestcontrol_verified=true`, the host launch report
records `launch_mode=direct-admin`, `direct_admin_token=true`, and
`uac_accept_sent_at=null`, and the gate report records `status=Passed`,
`detected_file_system=Linux swap`, raw target
`\\?\GLOBALROOT\Device\Harddisk1\Partition2`, and cleanup back to RAW. Evidence:
`artifacts\partition-manager-certification\vm-lab\automation-vm\SAK-PM-Automation-Win11-20260605210356.json`,
`artifacts\partition-manager-certification\vm-lab\host-launch\linux-swap-20260605220305.json`,
and
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.linux-swap-format-vm\report.json`.

Linux compatibility validation for the same bundle passed on 2026-06-07 UTC with
`scripts/run_partition_manager_ext_linux_validation.ps1 -DistroName archlinux`
for ext2, ext3, and ext4. The harness used Windows-bundled `mke2fs` and
`resize2fs`, then Linux `e2fsck`, `dumpe2fs`, and loop mount accepted each
grown/shrunk image, wrote a fixture file, rechecked clean, and bundled Windows
`e2fsck` rechecked clean after the Linux write. Evidence:
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.ext2-linux-validation\report.json`,
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.ext3-linux-validation\report.json`,
and
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.ext4-linux-validation\report.json`.
This validation does not create a runtime WSL dependency.

Linux-created XFS/Btrfs metadata validation passed again on 2026-06-07 UTC with
`scripts/run_partition_manager_linux_metadata_validation.ps1 -DistroName archlinux`.
The harness used Linux `mkfs.xfs` and `mkfs.btrfs` to create disposable images,
then `partition_filesystem_probe_certifier.exe` validated S.A.K. raw detection,
metadata fields, and sanity lines for XFS and Btrfs from Windows. Evidence:
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.linux-metadata-validation\report.json`.
This validation does not create a runtime WSL dependency. It supports the
in-app original read-only metadata consistency check from captured probe data,
but does not approve deep XFS/Btrfs tool checks, format, repair, or write
support.

Filesystem probe helper offset validation is now part of the local release
gate. `partition_filesystem_probe_certifier.exe` accepts
`--input-offset-bytes`, reports `input_offset_bytes` in JSON, and reads from the
offset for regular files and raw Windows device paths. It also accepts
`--hfs-check` for HFS+/HFSX consistency and attribute metadata output and
HFS+ selected-attribute read arguments for file ID/name proof when matching
attributes exist on media. The generated-fixture
self-test `scripts/test_partition_filesystem_probe_certifier.ps1` is wired into
CTest as `test_partition_filesystem_probe_certifier` and into release readiness;
it creates a tiny padded ext2 fixture, verifies deterministic offset report
fields, and confirms invalid offset input fails. A lab-only Sonoma 14 DMG HFS+
fixture also passed at byte offset 134250496 with sane HFS+ header metadata.
The unpacked Tahoe installer `SharedSupport.dmg` is a compressed UDIF with an
HFS+ payload and is useful for future container-extraction validation only; it
is not bundled or required at runtime.

Physical Apple filesystem validation is optional and read-only:

```powershell
powershell -NoProfile -File `
  scripts\run_partition_manager_physical_apple_probe_validation.ps1 `
  -DiskNumber 2
```

The current physical run passed on 2026-06-07 UTC against a
non-boot external USB NVMe GPT disk with one Apple HFS partition and one Apple
APFS partition. The script used `GLOBALROOT` partition aliases, detected HFS+
and APFS with sane metadata, required HFS file, HFS attribute, APFS file, and
APFS export proof, and wrote
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.apple-filesystem-physical\report.json`.
The latest APFS physical probe also verifies free-space reporting from the APFS
space manager: `total_bytes=127992487936`, `free_bytes=127866097664`.
This optional gate is not part of the 18-gate commercial destructive matrix and
does not approve unbounded HFS+ folder-tree delete, complex HFS+ file delete,
HFS+ B-tree split/rebalance, broad HFS+ allocation growth beyond the bounded initial-extent slice,
inline/broad HFS+ attribute growth, compressed-file writes,
arbitrary APFS mutation, non-generated APFS file-write, or APFS
resize behavior. The APFS writer helper exposes generated/minimal APFS
create/format, generated-image root-file create/replace/byte-range patch/delete,
empty root-directory create/delete, root-directory child-file write/patch/delete,
and volume-label change with read-back, directory-empty, old/new-label, or
negative-read-back hashes, generated-layout
raw root-file write/patch/delete, empty root-directory create/delete, and
root-directory child-file write/patch/delete plus volume-label change
queue/apply routes, and generated-layout checksum repair only. Production helper
physical proof is Apple-native certified across the A1-A8 driver track to a
24 TiB cap, incl. the A8 physical-USB destructive/crash/rollback gate
(`external.apfs-a8-physical`). The earlier 128 MiB JMicron Windows-side run
(`artifacts\file-management-live-certification\disk2-apfs-128mb-raw-format\report.json`)
and `run-20260612-192652` are retained as the I1-era Windows-side evidence the
multi-CIB/CAB geometry later superseded.
The production helper does not blanket-enable protected/compressed/snapshot/
multi-volume APFS mutation; each is reached only through its own certified
operation-specific route (A3 snapshots, A4 multi-volume, A5 compression, A6
credential-gated encryption - all Apple-certified), never blanket-on.
Fusion/Tier2 multi-device stays out of scope and unsupported incompatible
feature flags remain fail-closed.
APFS and HFS+/HFSX are now full driver-level write-certified (A1-A8 / H1-H8 -
see `docs/archive/APFS_HFS_FULL_DRIVER_WRITE_PLAN.md`). Release wording must keep
XFS/Btrfs to read-only metadata, and may state full driver-level APFS + HFS+/HFSX
read/write with the standing hard boundaries: APFS Fusion/Tier2 multi-device out
of scope, encryption credential-gated, sealed-system and case-sensitive volumes refused,
and APFS container shrink + chunk-adding grow as documented follow-ons. (Corrected
2026-11-01: this said sealed volumes had a typed override and that Apply was limited to
generated layouts. Neither is in the code.)

APFS image-offset proof also passed on 2026-06-06 UTC against
`temp\Sonoma 14.dmg` using `--input-offset-bytes 1233310720`; evidence:
`artifacts\partition-manager-certification\tool-tests\sonoma-apfs-offset-probe.json`.
The Tahoe `SharedSupport.dmg` `NXSB` hits were rejected as direct APFS proof
because no 4096-byte-aligned superblock hit with sane block geometry was found.

HFS+/HFSX physical destructive tool proof uses
`scripts/launch_partition_manager_physical_hfsprogs_validation_local.ps1` and
`scripts/run_partition_manager_physical_hfsprogs_validation.ps1`. The launcher
uses Windows `runas` UAC auth, not keypress automation; the runner requires
admin, `-Force`, non-boot/non-system disk guards, USB media by default, and
serial or friendly-name guards for large disks. The proof formats sparse staging
images as HFS+, HFSX, then HFS+ again by default, runs `fsck_hfs`
repair/final read-only checks on those images, copies allocated metadata ranges
to the selected raw partition, verifies S.A.K. HFS detection with
`partition_filesystem_probe_certifier.exe` after each case, and writes
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.hfsprogs-physical-destructive\report.json`.

Physical cross-filesystem destructive validation is optional and must target
known expendable external media:

```powershell
powershell -NoProfile -File `
  scripts\launch_partition_manager_physical_cross_filesystem_destructive_validation_local.ps1 `
  -DiskNumber 2 `
  -ExpectedSerialNumber <serial> `
  -ExpectedFriendlyNamePattern "Best Buy|NS-PCNVMEHDE" `
  -Force
```

The launcher uses Windows UAC `runas` auth, not keypress automation. The
elevated runner requires admin, `-Force`, non-boot/non-system checks, USB media
by default, and serial/friendly-name guards for large disks. The current run
passed on 2026-06-05 PDT / 2026-06-06 UTC: ext2, ext3, and ext4 were formatted,
repaired, read-only checked, grown, shrunk, and probe-verified after each stage;
Linux swap SWAPSPACE2 metadata was written, reread, probe-verified, and the disk
was cleared back to RAW. Evidence:
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.cross-filesystem-physical-destructive\report.json`.

Linux swap format compatibility validation passed on 2026-06-05 PDT with
`scripts/run_partition_manager_linux_swap_format_validation.ps1 -DistroName archlinux`.
The harness wrote an original SWAPSPACE2 v1 header to a disposable image using
the same metadata layout as the app formatter, then S.A.K.
`partition_filesystem_probe_certifier.exe`, Linux `blkid`, and Linux
`swaplabel` all recognized the image as swap with matching label, UUID, version,
and page-size metadata. Evidence:
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.linux-swap-format-validation\report.json`.
This validation does not create a runtime WSL dependency and does not replace a
future raw-disposable-partition VM proof if Linux swap format is raised to a
separate destructive-media certification gate.

Linux swap raw-partition VM proof now has a dedicated destructive runner and
launcher. Preferred host-driven run:

```powershell
powershell -NoProfile -File `
  scripts\launch_partition_manager_vm_gate_host.ps1 `
  -Gate linux-swap `
  -DiskNumber 1 `
  -PageSizeBytes 4096
```

Manual in-guest launch is still valid from the `SAK-PM-Lab-Win11` desktop when
guest UAC is available:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File `
  \\vboxsvr\sakrepo\scripts\launch_partition_manager_linux_swap_vm_gate_local.ps1 `
  -DiskNumber 1 `
  -PageSizeBytes 4096
```

The elevated runner writes original SWAPSPACE2 v1 metadata to an app-style raw
partition target, rereads and verifies the header, runs
`partition_filesystem_probe_certifier.exe` against the raw target, clears the
disposable disk back to RAW, and writes
`artifacts\partition-manager-certification\vm-lab\external-evidence\external.linux-swap-format-vm\report.json`.
Latest evidence passed on 2026-06-05 PDT against
`\\?\GLOBALROOT\Device\Harddisk1\Partition2`; the host launch report is under
`artifacts\partition-manager-certification\vm-lab\host-launch\` and redacts the
password value. This gate is separate from the image-level Linux
`blkid`/`swaplabel` validation above.

Eighteen matrix-backed external gates now pass in VM-lab evidence. The first
imported batch covered:
`external.bitlocker`, `external.bitlocker-mutation`,
`external.file-level-data-recovery`, `external.allocate-free-space`,
`external.cluster-size-change`, `external.hdd-defrag-execution`,
`external.usb-removable`, `external.ssd-retrim`,
`external.ssd-secure-erase`, `external.partition-move`,
`external.primary-logical-conversion`, `external.volume-serial-number`,
`external.dynamic-to-basic`, and `external.hardware-wipe`.
Evidence lives under
`artifacts\partition-manager-certification\vm-lab\external-evidence\`, with
imported manifest
`artifacts\partition-manager-certification\vm-lab\external-evidence.imported.json`
and paired imported checklist
`artifacts\partition-manager-certification\vm-lab\external-evidence.imported.checklist.md`.
The imported status was reported as `HardwareCertified` at the June checkpoint: 18/18 external
gates and 12/12 VHD scenarios were recorded as passed. Current R5 verification rejects the old
image-restore proof because it copied VHD containers instead of exercising the application
controller. The replacement controller-driven report and supplementary refusal/offline fixtures
passed host validation at their frozen source checkpoint. After the CTest launch repair changed
the bound build configuration, the rebuilt helper repeated the complete VHD matrix and five
supplementary cases; current-source host validation passed again.
 The September 8 checkpoint supported `VhdDataDiskCertified`, not a permanent current claim.
 The 2026-09-19 `CodeCompleteOnly` (11/12) state was a source-freshness refusal after the
 MCP header changed; the earlier report remains historical. On 2026-09-25 the Windows 11 VM
 strict disposable-VHD run passed 12/12 scenarios with the W68 controller binary and its
 403-file source manifest. The host independently verified the copied report under
 `artifacts/partition-manager-certification/vhd-strict/run-20260925-121253/` against that same
 explicit binary/manifest. The current VHD-only claim is `VhdDataDiskCertified`; no external
 manifest is implicitly selected.
 The historical 18-row external manifest is retained but is not fresh current-application proof.
Release remains incomplete on current external/hardware and whole-application E2E evidence.
The historical external-gate batch completed on 2026-06-03 PDT:

- `external.os-migration-reboot`: target-only cloned OS VM booted with UEFI
  firmware to Guest Additions run level 3.
- `external.boot-repair-uefi`: disposable UEFI BCD/fallback-loader removal
  produced a no-boot symptom, and offline `bcdboot` repair restored boot.
- `external.boot-repair-bios`: disposable BIOS/MBR `\Boot\BCD` removal
  produced Windows Recovery `0xc000000f`, and offline `bcdboot` plus
  `bootsect` restored boot.
- `external.system-mbr2gpt`: disposable BIOS/MBR boot VM validated and
  converted disk 0 with `mbr2gpt` exit code 0, changed MBR to GPT, and the
  converted disk booted under a fresh EFI VM to Guest Additions run level 3
  after VirtualBox UEFI boot-file normalization.

Strict release readiness with
`-RequirePartitionVhdEvidence -RequirePartitionExternalEvidence` passed at that checkpoint;
that historical run does not itself prove the current source or the stronger image-restore contract.
The historical machine-readable release evidence snapshot is tracked under
`artifacts\partition-manager-certification\vhd-strict\run-20260602-194934\`
and `artifacts\partition-manager-certification\vm-lab\external-evidence\` so a
clean checkouts retain the provenance. That snapshot alone no longer supports a current
`HardwareCertified` claim; use the current matrix and R5 evidence requirements.

1. Extract the release ZIP into a clean folder.
2. Run `sak_utility.exe`.
3. Confirm the app starts without Qt/plugin/runtime errors.
4. Confirm `data\logs` is created under the portable folder.
5. Open AI Assistant and confirm provider diagnostics render.
6. Run a package search request and verify no install occurs.
7. Run package install request only after explicit install wording.
8. Run Network Diagnostics ping/DNS/port-scan safe tools.
9. Run Diagnostics hardware scan and generate a report.
10. Run Backup wizard dry path through validation without writing outside the selected target.
11. Run App Management scan/export.
12. Confirm About panel includes third-party attribution.
13. Close and reopen the app; verify settings and sessions remain portable.
14. Verify no files are written under the source repo or developer profile except standard Windows logs.

## Rollback And Versioning

- Release tags must use `v<major>.<minor>.<patch>.<build>` and match `VERSION`.
- A release is rollback-safe only when the previous signed ZIP remains available.
- If a release is pulled, mark the GitHub release as draft or delete the asset,
  publish a replacement patch version, and document the reason in release notes.
- Never overwrite a published ZIP for the same tag. Rebuilds require a new tag.
- Keep at least one previous known-good release artifact available.

## App-Control Rule

App-control workflows ship only when the manifest action is backed by either:

- a documented CLI with tested arguments, or
- a tested Win32 GUI automation workflow with stable selectors and failure
  evidence.

If neither exists, the manifest must expose observation/status only and fail
explicitly for the unsupported action.
