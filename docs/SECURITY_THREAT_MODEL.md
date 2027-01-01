# S.A.K. Utility Security Threat Model

## Scope

This threat model covers the portable Windows application, elevated helper,
AI assistant, MCP provider gateway, web pages and email shown in the window,
Workflows, bundled tools, package manager flows, and release packaging.

[ASSURANCE_CASE.md](ASSURANCE_CASE.md) argues that the controls below are in place,
[ARCHITECTURE.md](ARCHITECTURE.md) shows the parts, and [CRYPTOGRAPHY.md](CRYPTOGRAPHY.md)
lists every algorithm.

## Assets

- Local machine integrity, including elevated operations.
- User files, backups, exported reports, and diagnostic artifacts.
- AI provider API keys and sign-in tokens, kept in the app folder's key vault (`data/credentials/model_vault.sakvault`).
- Tool results, command transcripts, screenshots, and replay traces.
- Release artifacts and bundled third-party binaries.

## Trust Boundaries

- Standard-user UI process to elevated helper.
- AI model output to local tool execution.
- MCP provider boundary to local Win32 automation.
- Package metadata/downloads to local installer execution.
- Remote documentation providers to prompt context.
- Web content in the window (the chat page, the Workflows page, an email) to the program.
- A workflow file from another drive or person to the steps S.A.K. runs.
- Build system to portable release artifact.
- Elevated Advanced Uninstall to other accounts' registry hives and profiles.
- An offline Windows drive (a dead PC) to this PC's registry and data folder.

## Required Controls

- Elevated operations must go through explicit brokered tasks or approval gates.
- AI tools must enforce policy before execution, including installed-before-install.
- Package checksum mismatch must never be bypassed by the assistant.
- MCP providers must be manifest-defined and tool allowlisted at runtime.
- App-control actions must be manifest-gated and only enabled for tested workflows.
- Secrets must be redacted before logs, traces, reports, and replay artifacts.
- Runtime health/backoff must be visible so failed tools do not retry endlessly.
- Portable packages must not contain local provider overrides or mutable runtime data.
- Release binaries must be Authenticode signed before publication.
- Owner ruling 2026-11-17, other accounts: a hive Windows has not loaded is loaded only
  under a lease-named key (HKEY_USERS\SAK_<16 hex>, never the account's SID), with the backup
  and restore privileges enabled only for the load and unload call, and always unloaded; the
  next Advanced Uninstall run sweeps any lease a crash left, touching no other key. Deleting
  another account's leftover (a key in its hive, a file in its profile) needs the technician to
  confirm that account; the cleanup works out whose a path is from the path itself, and judges
  another account's key by the rules that account's HKCU key gets. Another account's program is
  never run by its own uninstaller (it would run as the elevated account). No test binary may
  load a real hive (test hardware guard).
- Owner ruling 2026-11-17, offline Windows: its hives (with .LOG1/.LOG2) are copied, read only,
  into S.A.K.'s data folder, in a folder only Administrators and SYSTEM can open, loaded as
  leases, read, unloaded and deleted. NTFS only: FAT32 and exFAT are refused, since no protected
  folder is possible there. The offline drive is never written; the result is a report, never a
  deletion.
- Leftover cleanup and the assistant's delete/recycle screen (`filePathDeletionRefusal`) refuse
  a leaf that carries a reparse point of any kind (symbolic link, junction, mount point, app
  execution alias, cloud placeholder), read from the entry's own attributes without following
  it, after checking every ancestor. A `.lnk` shortcut carries none and is deleted as the file it
  is; nothing in a cleanup ever opens or touches the program a shortcut points at. Qt's
  `QFileInfo` must not decide this: it judges a shortcut by its target.

## High-Risk Flows

| Flow | Primary Risk | Required Mitigation |
|---|---|---|
| PowerShell/cmd execution | Arbitrary local modification | command guard, access mode, approval gates, trace |
| Package install | Unwanted install or checksum bypass | explicit install intent, installed check, checksum hard fail |
| Elevated helper | Privilege escalation | narrow task protocol, input validation, signature verification |
| MCP Win32 automation | UI control outside intended app | provider allowlist, app manifests, availability preflight |
| Remote docs MCP | Prompt injection from docs | read-only provider, no API key, citations/context separation |
| Email preview | A message runs script, loads a tracker or reaches the program | JavaScript off, no network, no channel to the program, one fixed document, Chromium's sandbox; see "Web pages and email" below |
| Chat and Workflows pages | Model text or a workflow's text runs as script and answers a question for the technician | bundled pages only, pinned scripts, no network, high-stakes questions only in a native dialog; see "Web pages and email" below |
| Workflows | A workflow from somebody else runs something harmful, or hides how dangerous it is | review before an import is saved, every step judged as an assistant's tool call, the higher of two risk classes counts; see "Workflows" below |
| Replay trace | Secret leakage | strict redaction and max-size caps |
| Portable packaging | Dev path or local state leak | release smoke, secret scan, package mutable-data guard |
| Other accounts' hives (Advanced Uninstall) | A hive left loaded (the person gets a temporary profile at sign-in), another account's data deleted unasked | lease-named load, always unloaded, crash sweep; per-account confirmation; account worked out from the path |
| Offline Windows inventory | Writing to a dead drive; another Windows' registry readable by anyone | read-only copies into an Administrators+SYSTEM folder, NTFS only, copies deleted, report only |
| Windows image servicing (UUP, elevated DISM) | DISM reaching the running Windows or a disk; a mount server outliving S.A.K. | `dismArguments` allows six image-file commands on paths in the run folder only (never /Online, /Apply-Image, a device or a volume); only /Mount-Image lets DISM's children (wimserv.exe) leave the kill-on-close Job, dism.exe itself stays in it; every mount is discarded at the end of the run, on success, failure and cancel; stale S.A.K. mounts below data\temp are discarded before the next run and reported, other programs' mounts are never touched, /Cleanup-Mountpoints is never run; a converter virtual disk a killed run left attached is detached (at start and before a build converts) only when its file, resolved through a handle with every link followed, is below this install's data\temp, its run is gone, the folders down to it open strictly and it is a VHD (`run_virtual_disks`); a disk backed anywhere else is never touched |
| Browser control (bridge protocol 2) | Hostile page steers the assistant; another process drives the bridge; a session acts in the technician's or another session's tab | see "Browser control" below |
| Model vendor credentials (API keys, sign-in tokens, the app folder's key vault) | Theft from the drive or the PC; a key sent to the wrong host | the vault `data/credentials/model_vault.sakvault` is the only store (owner ruling D15: plain by default and said so, an optional passphrase; never DPAPI, the Credential Manager, the registry or profile folders), origin-bound use, no-follow writes, exact-value redaction, `docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md` 4.3 |
| Browser sign-in callback (`ai_oauth_loopback`) | Another local program or page completes or hijacks a sign-in | 127.0.0.1 only, a random port, alive only while the sign-in waits; one request taken (8 KiB cap), the exact path and the sign-in's state required, PKCE S256, a 10-minute deadline, a fixed page with no script; the browser never inherits an elevated token (`ai_browser_launch`: the desktop shell or nothing) |
| Sign in with ChatGPT plan tokens | Plan exposed to other tools or users | readable only by the assistant's own turns (`ModelCredentialCaller`), never through the MCP server, the browser bridge or any callable API (a static test checks their sources); one-time revocable consent for unattended use; the ID token verified against the issuer's JWKS before anything is stored; sign-out revokes at OpenAI (plan 4.7) |

## Web pages and email

Three parts of the window are web pages in Qt WebEngine (Chromium): the AI chat, the Workflows page and the email
preview. All go through one component, `WebHostView`, with two kinds of profile. The decisions and their tests are in
[WEB_HOST_PLAN.md](WEB_HOST_PLAN.md); the rules are plain functions in `sak_web_host_policy.dll`.

What an attacker can supply: the whole of an email, and the text a model or a workflow puts into the program's own
pages.

- **The program's own pages** (`TRUSTED`) are compiled into the program. A page may load files of its own bundle and
  nothing else: no server, no file on the PC, no other bundle. Its content policy names the hash of each script, so text
  that turns into a script does not run.
- **An email** (`UNTRUSTED`) is one document built by S.A.K. JavaScript is off. It may load nothing but the pictures
  S.A.K. put into it, and it has no channel to the program. Script, frames, forms and event attributes are taken out
  first as well. A link that is not a web or mail address is refused and shown as refused.
- **Pictures from the internet** in an email are off. When the technician turns them on, S.A.K. fetches them itself,
  from public addresses only, with size limits, and puts them into the document.
- **The channel** between a page of the program and the program carries JSON messages only. It lives in a script world
  the page cannot reach, drops a flood of messages, and refuses to send a page any text that holds a stored key.
- **No page gets a permission** (camera, location, notifications, clipboard and so on), a new window or a download.
- **A page cannot approve something dangerous.** Steps that can erase data, that lead to an administrator prompt, or
  that start Unattended are asked in a native dialog of the program.
- **Chromium's sandbox is always on**, also when S.A.K. runs as administrator. S.A.K. refuses to show a page when
  Chromium's remote debugging was turned on from outside.
- **Nothing is kept.** Profiles are in memory: no cookies, no cache and no history on the disk.

What is left: a flaw in Chromium itself. Email is the content an attacker controls fully, which is why it gets no
script and no network. Qt's security updates for Chromium come with each new Qt version.

## Workflows

A workflow is a list of steps the technician, the program or the assistant can run. It is stored as JSON in
`data\flows`, and can be moved between drives as one `.sakflow` file.

What an attacker can supply: a workflow file somebody is talked into importing, or a change to the files of a drive
that was out of the technician's hands.

- **There is one way to run a step.** A workflow step becomes the same kind of tool call as the assistant's and goes
  through the same permission engine, approval questions, command checks and log (`flow_harness_host`). Workflows cannot
  start anything themselves.
- **The author cannot play down a risk.** The class used is the higher of what the author wrote and what S.A.K. finds in
  the real command with its values filled in. A workflow whose stated risk is too low cannot be saved or run
  (`flow_lint`, rule `risk-too-low`).
- **Values cannot break out of a command.** A placeholder that could reach a shell without being escaped stops the
  workflow from being saved or run (rule `unsafe-template`).
- **An import is shown before it is saved:** every command with its risk, every part it adds, and what clashes with
  something already there. Nothing that exists is replaced (`flow_bundle`).
- **Step by step** asks before every step, with no "always". **Run all** asks once, at the start, in a native dialog that
  lists every package step; it then refuses steps that can erase data, and package steps that were not on that list.
- **A step for one disk** is tied to that disk. It is refused when the disk is no longer the same one.
- **The built-in workflows** are compiled into the signed program and cannot be changed on the drive.
- **A change log** in the run's folder records each step that changed the PC.

What is left: a person who reads the review and runs a harmful workflow anyway. Someone who can write to the drive can
change a stored workflow; the questions above are asked again for the changed steps.

## Browser control

The assistant drives the technician's Chrome through the shared Chrome Control MCP extension, the
Chrome-launched relay (`sak_utility.exe` started by native messaging) and the browser host: the one
win32 MCP server process every `browser_*` tool call goes to (`SAK_WIN32_MCP_BROWSER_HOST`). The
code is shared with the owner's chrome-control-mcp (bridge protocol 2); S.A.K.'s rulings sit on top.

- **Page content never grants permission.** Pages, their console and network logs, file names and
  dialogs are untrusted data. Only the app's own confirmation prompt approves an action: every
  input tool (click, type, fill_form, upload, clipboard, drag, dialog, ...) is confirmed in every
  access mode, and a tool on no list is confirmed by default (`AiProviderGateway`).
- **Every command is bound to a tab.** Element refs belong to the tab their snapshot or find came
  from; a call names its `tab_id`, and one that names none acts on the session's own current tab,
  never on whichever tab the technician brought to the front. A tab the technician closed or took
  back is refused by name, and a tab another assistant session holds is refused naming that it is
  held. One browser session per assistant: all `browser_*` tools run in the browser host, so a
  snapshot and the click that uses its ref are the same session.
- **The bridge pipe** is current-user and SYSTEM only, with a Medium no-read-up/no-write-up label;
  the server checks that the connecting process is this same executable, launched by Chrome, before
  it reads a byte, and refuses a hello over 4 KiB from its length prefix. The relay checks that the
  server is this same executable too.
- **The technician's stop switch.** The extension's toolbar button pauses the bridge: every session
  is stood down at once (tabs the assistant opened are left open, borrowed ones handed back) and no
  server is reached until it is switched on again; the paused state survives a browser restart.
- **The assistant's clipboard is its own.** Copy, cut and paste in the assistant's tabs, and the
  page's clipboard API there during its input commands, use a clipboard the extension holds for
  that session; nothing the assistant does reads or writes the technician's system clipboard.
- **Uploads** read files on this PC (as administrator when S.A.K. runs elevated) and give them to a
  page. The confirmation names every path; no file dialog opens, and no path reaches the page. A
  file over 2 GiB is refused.
- **Output redaction** (`WIN32_MCP_REDACT_SENSITIVE_OUTPUT`, the shared `sak_secret_redaction`
  rules) applies to every browser tool result, console and network logs included.

### One extension for two apps

The extension is chrome-control-mcp's, from the Chrome Web Store (id
`mbkacllnbffbadcajpkkpelifdkfgcbd`); S.A.K.'s own extension is retired. One extension serves both
apps, each through its own native host (`com.chromecontrolmcp.browser`, `com.sak.browsercontrol`):

- **S.A.K.'s host is off unless an administrator turns it on.** A native host's name belongs to
  whoever registers it, and any program running as the user can register
  `com.sak.browsercontrol` under the user's own registry key with the extension's id as its
  allowed origin; on most PCs nobody has, so such a program would silently get the whole command
  set (the debugger, cookies including HttpOnly ones, downloads). So the extension opens a port to
  S.A.K.'s host only while its own browser policy holds `sakHostEnabled`
  (`chrome.storage.managed`, the extension's `managed_schema.json`), which lives under
  `Software\Policies` -- writable by administrators and SYSTEM only. On testpc2 (2026-11-17) a
  process with the technician's standard token was refused creating that key under HKCU and HKLM,
  writing a value on `HKCU\Software\Policies`, taking ownership of it, changing its permissions,
  deleting it and renaming it; Chrome 157, Chrome for Testing 157 and Edge 157 on that PC (joined
  to no domain) handed the value to the extension (when started with it, or after Chrome reread its
  policy: on its own schedule, or from `chrome://policy`), and Chrome
  applied such a value to an extension installed from the Chrome Web Store (`chrome://policy`:
  Platform, Current user, Mandatory, OK). S.A.K. writes it when browser control is turned on --
  also when it reuses a copy Chrome already has, or for the manual install -- and removes it on
  Turn off, so it needs to run as administrator for both: the panel offers the restart as
  administrator, and the assistant's tools say so, before anything is changed.
- What that leaves: once on, the host's registration is still the user's to change, as every
  user-level native host's is, so a program running as the user could point
  `com.sak.browsercontrol` at itself while browser control is on. That is the same exposure every
  native host has, and such a program can already change the user's Chrome in other ways.
- Each host has its own ports, sessions, tab groups and clipboards. Neither app's tab list, its
  count or its numbering shows the other's tabs; a window holding only the other's tabs is not
  listed, and window tab counts leave them out. A command naming such a tab by id is refused in the
  words used for an id that names no tab, and `findTab` answers for it exactly as for no tab, so it
  cannot be probed. No command reaches one: grouping
  the active tab, focusing a window whose active tab it is, and closing a window holding one (or
  another session's tab) are refused. A reply, progress frame or server list goes only to the port
  its command came on; nothing is relayed from one host to the other.
- What a session can still infer: when the other app holds a window's active tab, a listing shows
  no active tab there and taking the active tab is refused as in use by another application; when
  the front window holds only the other app's tabs, its listing is empty. Neither says which app,
  which tab, or what is in it.
- The toolbar switch stops both. The profile's identity (its account email, which Chrome Control
  MCP uses to name a profile) is never sent to S.A.K.'s host, in any field of the extension's own:
  an unrenamed profile is named to S.A.K. by the generated name. A tab's title is page content, not
  the profile's identity: a technician's own tab whose title shows the email (a mail inbox's)
  shows it to either app that lists that tab. A reload for a newer server waits until no session of
  either app is using the extension. A session that ends mid-command (the toolbar pause, the policy
  removed) is marked ended first, so that command holds, groups and attaches to no tab afterwards;
  tabs an earlier extension worker parked for S.A.K. are handed back when a new worker finds the
  policy off.
- Shared because it is the profile's: both apps drive the same Chrome profile, so its sign-ins,
  cookies and site settings are shared, as they are with the technician. While one app holds a tab
  on a site (the address it shows or the one it is loading), the other's `browser_cookies` and
  `browser_permission` calls for that site (its host, a domain above or below it, a trailing dot
  making no difference) are refused. A cookie of a domain above that site also reaches its
  neighbors (`.google.com`'s sign-in cookies reach `mail.google.com` and `accounts.google.com`), so
  for any other site a cookie listing leaves such cookies out and says how many (`withheld`), and
  removing or setting a cookie of that name is refused. Otherwise those calls reach the profile's
  cookies and settings, and either app can open a page of its own on a site the technician is
  signed in to.
- S.A.K.'s host lets in that one id (`allowed_origins`), and the relay checks the caller's origin
  against it before anything else. The release's manual-install folder carries the store's public
  key as its manifest `key`, so a copy loaded by hand has the same id; no private key is in the
  release.
- Where Chrome Control MCP is not installed, or S.A.K. is not, the extension's attempts to reach the
  missing host are silent and back off to hours (chrome-control-mcp's own suites test this). The
  same holds when the portable folder is moved or deleted with browser control left on: the
  registration names a program that is gone, and the extension asks again after ten minutes,
  doubling to six hours. Turning browser control off and on in S.A.K. from the new folder, then
  the extension off and on with its toolbar button (or a Chrome restart), connects at once.

### What browser control leaves outside the program's folder (exceptions to the portable rule)

S.A.K. keeps its state in its own folder. Browser control needs a few things Chrome and Edge read
only from fixed places, so they are the stated exceptions, written only when the technician turns browser
control on and removed in full when it is turned off:

| Where | What | Why it cannot be in the program's folder |
|---|---|---|
| `HKCU\Software\Google\Chrome\NativeMessagingHosts\com.sak.browsercontrol` | default value: the host manifest's path in `data\browser_extension` | Chrome finds a native-messaging host on Windows only through this registry key. |
| `HKCU\Software\Microsoft\Edge\NativeMessagingHosts\com.sak.browsercontrol` | the same value | Edge looks under its own key; it is written so the manual install works in Edge too. |
| `HKCU\Software\Policies\Google\Chrome\ExtensionInstallForcelist` | one value, `mbkacllnbffbadcajpkkpelifdkfgcbd;https://clients2.google.com/service/update2/crx`, only when no Chrome profile already holds the extension | Chrome installs an extension without the user's click only by policy, and reads policy only from the registry. |
| `HKCU\Software\Policies\Google\Chrome\3rdparty\extensions\mbkacllnbffbadcajpkkpelifdkfgcbd\policy` and the same under `Microsoft\Edge` | `sakHostEnabled` (REG_DWORD 1); on Turn off the value goes, and so does each of these keys left empty (never one that holds anything else, never the browser's policy key itself) | The extension's own policy, the switch that lets it reach S.A.K.'s host; an extension reads policy only through the browser, which reads it only from here. Writing it needs an administrator, which is the point. |
| Chrome's own profile | the installed extension and its `chrome.storage` | Chrome keeps every installed extension in the user's profile. |

When a profile already holds the extension (Chrome Control MCP's, from the store, or one loaded by
hand), S.A.K. writes no force-install entry and uses that copy, so turning browser control off never
takes away the copy Chrome Control MCP relies on; it still writes the extension's host policy,
without which that copy never connects to S.A.K. To find such a copy S.A.K. reads, and never writes, each
Chrome profile's `Preferences` and `Secure Preferences`, and the machine's Chrome policy (to tell
when an organization's machine policy overrides or blocks the per-user entry).

Everything else is in the program's folder: the host manifest (`data\browser_extension`, written
without following a link), the bridge's rendezvous records (`data\browser_bridge`, one per server
process, written and removed without following a link), the relay's sighting of the extension
(`data\browser_bridge\extension_seen.json`: the version that answered and when, written the same
way, read only to tell the technician whether Chrome is connected; nothing is decided on it), and
the manual-install folder (`browser-extension\`, the vendored shared build, checked against its
lock file at build time). Turning browser control on or off also removes what S.A.K. 0.9.3 and older
left: the retired extension's force-install entry, its update manifest, and the three files in
`%LOCALAPPDATA%\SAK` (by name only, then the folder if that left it empty).

**Store install on any PC, with a fallback.** Chrome force-installs an extension from outside the
Chrome Web Store only on a PC an organization manages; elsewhere it marks the policy `[BLOCKED]`
("This computer is not detected as enterprise managed ...", seen on testpc2 with Chrome 157 and
Edge 157 on 2026-11-17, for S.A.K.'s retired self-hosted package). A store-hosted extension has no
such limit, which is why S.A.K. installs the store copy. When Chrome cannot get it (no internet, or
an organization's policy in the way), the panel says so in plain words and offers the manual
install: it registers the host, opens the `browser-extension` folder, puts its path on the
clipboard and opens Chrome's Extensions page, and the technician turns on Developer mode and loads
the folder. Chrome then shows its notice about developer-mode extensions, which the panel explains.

## Vendor security duties

- **Sign in with ChatGPT (OpenAI).** OpenAI's Sign in with ChatGPT Terms (effective 2026-11-04) require
  that OpenAI be told promptly when a vulnerability affects users who signed in with ChatGPT through
  S.A.K. (requirement R-SIWC-8 of `docs/AI_PROVIDERS_AND_SIGN_IN_PLAN.md` 4.7). When a security finding
  touches the sign-in flow (`src/ai/ai_chatgpt_sign_in.cpp`, `ai_oauth_loopback.cpp`,
  `ai_browser_launch.cpp`, `ai_id_token.cpp`), its token storage (the app folder's key vault under
  `data/credentials`), the plan route (the `openai-plan` vendor row and the Responses wire's plan rules),
  or anything that could expose a plan token or the issued client id, the maintainer:
  1. reports it to OpenAI promptly, before or with the fix and never only after a release, through
     OpenAI's published security disclosure route (https://openai.com/security/disclosure/, checked at
     the time of the report), saying which S.A.K. versions are affected and whether tokens may have been
     exposed;
  2. records the report date and the route used in the finding's entry in `docs/RELEASE_READINESS.md`;
  3. tells affected technicians in the release notes to sign out and sign in again when tokens may
     have been exposed (sign-out revokes the refresh token at OpenAI).

### What Windows itself rewrites when the technician acts (accepted, owner ruling 2026-11-21)

Windows rewrites four values under `HKCU\Software\Microsoft\Windows\CurrentVersion\Internet Settings\ZoneMap`
with the data they already hold: ProxyBypass=1, IntranetName=1, UNCAsIntranet=1 and AutoDetect=0. Process
Monitor on testpc2 showed this happens when urlmon sets up its security zones, triggered by Windows
PowerShell 5.1 importing the Storage module (any Storage cmdlet: reports, scans, Partition Manager
operations), by the shell behind a file or folder dialog, and by a Recycle Bin delete. S.A.K. does none of
these unless the technician starts the action, and every Windows program that shows a
file dialog or deletes to the bin does the same, so the owner accepted it as Windows behavior. The only
case that ran unasked was the thermal poll while Benchmark and Diagnostics was open. It now lists the
disks through CIM (`MSFT_PhysicalDisk`) and never loads the Storage module. `test_thermal_monitor`
(`thePollLoadsNoStorageModule`) keeps it that way.

Every Windows PowerShell 5.1 process S.A.K. starts also creates or rewrites one small file:
`%LOCALAPPDATA%\Microsoft\Windows\PowerShell\StartupProfileData-NonInteractive`. powershell.exe itself asks .NET for
this multicore-JIT startup profile on each start. Its location comes from the Local AppData known folder, so no
PowerShell switch or variable moves it, and the .NET Framework multicore-JIT settings do not stop it (Process Monitor,
testpc2, 2026-11-21). Only pointing the child's USERPROFILE elsewhere moved it, but that also moves every known
folder the script sees, including Documents, Desktop and AppData, so it was rejected for its blast radius. The owner
accepted the file as PowerShell behavior (ruling 2026-11-21).

## Release Gate

Before release, run:

```powershell
cmake --build build --config Release --target sak_utility --parallel
ctest --test-dir build -C Release --output-on-failure
$version = (Get-Content VERSION -Raw).Trim()
$packageName = "SAK-Utility-v$version"
powershell -ExecutionPolicy Bypass -File scripts/stage_portable_release.ps1 -BuildDir build\Release -PackageName $packageName
powershell -ExecutionPolicy Bypass -File scripts/create_release_archive.ps1 -BuildDir build\Release -PackageName $packageName
$extract = "build\Release\clean-readiness-extract"
Remove-Item -Recurse -Force $extract -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $extract | Out-Null
Expand-Archive -LiteralPath "build\Release\$packageName-Windows-x64.zip" -DestinationPath $extract -Force
powershell -ExecutionPolicy Bypass -File scripts/check_release_readiness.ps1 -PackageRoot $extract
```

For signed release candidates, use:

```powershell
powershell -ExecutionPolicy Bypass -File scripts/check_release_readiness.ps1 `
  -PackageRoot $extract `
  -RequireSignedPackage
```
