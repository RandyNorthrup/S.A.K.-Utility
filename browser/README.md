# S.A.K. Utility Browser Control

The assistant's browser-control surface, modeled on how OpenAI Codex drives
Chrome: the model works off a filtered DOM (interactable elements with stable
ids) and acts on elements by id, not screen pixels. Actions are injected at the
DevTools-protocol level, so the user's own mouse and keyboard are never taken
over -- the agent gets its own cursor.

## Lane L3 handoff (v0.9.4, 2026-11-17)

State for an agent taking lane L3 over. The lane's record (what was done and proven) is in
`docs/RELEASE_READINESS.md` ("v0.9.4 lane L3"); this is what is in flight. Lane L3b took it over on
2026-11-17 to fix an independent review of `sak-host` (H1-H2, M1-M4, L1-L5, T1-T2); its record is
"Review fixes (lane L3b)" in the same section. Lane L3c took it over on 2026-11-18 to fix a second
review of L3b's work (M4 through a sibling site's cookies, L2's reply shape, five lows, three notes);
its record is "Re-review fixes (lane L3c)" there.

**Repositories.**
- S.A.K.: worktree `SAK-l3-browser` (beside the main checkout), branch `v094-l3-browser`, not
  pushed. Commits: 384c9687 (protocol 2), b119fb6d (browser host), 7aab0dca (e2e harness), 9a9b887b
  (docs), 84604f29 (the coordinator's CRX re-sign, since retired), b4f208ba (one extension for both
  apps: retirement, vendored build, store install, status, manual install, Edge), 83ecffa8 (live
  tests), the docs commit after it, and L3b's commits: the extension's host policy on S.A.K.'s
  side (installer, panel gate, harness, tests), the re-vendored build, and docs; then L3c's: the
  build re-vendored from 676a10c with the threat model's isolation text (80617c76), and docs.
- chrome-control-mcp: clone `chrome-control-mcp-sak` (in the same folder), branch `sak-host`
  (7bf0413, 1a3158b, a3a9f54, 9bf5478, 073d94d; L3b: ff3225c the review's fixes and the
  administrator's policy, 73e8af7 docs, 2131189 a test's formatting, b1baeb5 the policy's timing in a
  comment and SECURITY.md; L3c: 9b1cf6f the re-review's fixes, 676a10c docs), local only. That
  clone has no pre-commit hooks installed: L3c ran its `.pre-commit-config.yaml` over its commits
  by hand (`pre-commit run --from-ref b1baeb5 --to-ref HEAD`; prettier and eslint run on testpc2). The coordinator reviews it and opens the PR; the
  owner tags the release, which publishes 1.16.0 through that repo's store pipeline
  (`scripts/store_package.mjs`, `scripts/cws_publish.mjs`, secret `CWS_SERVICE_ACCOUNT_JSON`). No
  agent pushes or tags.
- `browser/shared-extension` is vendored from `sak-host` 676a10c by
  `browser/vendor-shared-extension.ps1` (it adds `managed_schema.json`); re-vendor after any
  `sak-host` commit that changes `browser/extension`, and from the published 1.16.0 commit before
  release.

**Decisions (owner, through the coordinator).** One extension for both apps (chrome-control's
store item `mbkacllnbffbadcajpkkpelifdkfgcbd`); S.A.K.'s own copy retired; the release ships the
unpacked shared build as `browser-extension\` for the manual install; Edge gets only the manual
install (Edge's policy refuses a Chrome Web Store id on an unmanaged PC; no Edge Add-ons listing
exists -- the owner was asked); chrome-control's server is left unchanged.

**Test PCs.** Builds, tests and browsers run only on testpc2 (`W:\l3`, `C:\SakWork\l3`), never
on the workstation: a build takes one of two build slots through the FIFO queue
(`C:\TESTLAB_CLAIMS\slot-queue.txt`, edited only under an exclusive file lock) and the claim file
`C:\TESTLAB_CLAIMS\SAK-Utility-l3.txt`; ssh/scp at least 65 s apart; a test run counts only after
BUILD EXIT 0 with its programs relinked by that build; cleanups delete exact paths of L3's own only.
The lane's scripts for this (build, verify, drills, live runs, queue) were kept in the session's
scratchpad and copied to `C:\SakWork\l3` on testpc2, which is where to find them. chrome-control's
checks: `l3c_task.ps1 l3c_cc.ps1` runs `cc_full.ps1` (npm ci, prettier with its patch saved,
format:check, eslint, test:js, then every drill in `cc_drills.json`, 53 since L3c; L3b's 40 are kept
as `cc_drills_l3b.json`) and `cc_prefix.ps1` (this round's tests against the extension as it was
before). `l3c_task.ps1 l3c_live.ps1` runs the policy-gate and two-apps live runs and lists the
browser policy keys before and after. Before L3's runs testpc2 had `HKCU\Software\Policies\Google`
(empty) and no Chrome, Chrome for Testing or Edge policy key under HKCU or HKLM.

**Open items.**
- The store dashboard: 1.16.0 changes the single purpose's wording and the nativeMessaging,
  storage and identity.email justifications. chrome-control-mcp's `docs/CHROME_WEB_STORE.md`
  ("Dashboard answers for 1.16.0") has them drafted for the owner to enter; nobody has submitted
  them.
- Before release: chrome-control-mcp 1.16.0 published, re-vendored, and the live runs repeated
  against the store install itself (Chrome stable, a clean profile, S.A.K.'s Turn on).
- At merge: unify the installer's no_follow writes with L4's `app_paths` helpers.

## Pieces

- The extension is chrome-control-mcp's (the owner's, MIT): one Chrome MV3 extension serves
  both chrome-control-mcp and S.A.K. Utility, each through its own native host
  (`com.chromecontrolmcp.browser`, `com.sak.browsercontrol`) with its own sessions, tabs, tab
  group and clipboard; neither app sees the other's, and the toolbar switch stops both. It runs
  in the user's own Chrome profile (so it inherits their logins), attaches the DevTools protocol
  to the tabs the assistant holds, and draws the agent cursor. Its source and its node suites
  live in chrome-control-mcp; S.A.K.'s own copy (`extension/`, the signed CRX in `dist/` and
  `pack-extension.ps1`) retired on 2026-11-17 (owner ruling: one extension for both).
- `shared-extension/` -- that extension, vendored byte for byte from a pinned chrome-control-mcp
  commit, with one change: the manifest's `key` is the Chrome Web Store item's PUBLIC key, so an
  unpacked load gets the store id, `mbkacllnbffbadcajpkkpelifdkfgcbd`. `shared-extension.lock.json`
  pins it (repository, branch, commit, version, id, and the SHA-256 of every file). The build
  checks the folder against the lock (`cmake/verify_shared_extension.cmake`; any extra, missing
  or changed file, or anything that looks like a private key, fails the build) and stages it
  beside the program as `browser-extension\`, which the release zip carries. Never edit it:
  re-vendor with `vendor-shared-extension.ps1 -Source <chrome-control-mcp checkout> -Commit <sha>`
  (a clean checkout at exactly that commit; it reads the commit's blobs, so the bytes do not
  depend on how a checkout wrote line endings), then set `kBrowserExtensionVersion` to its
  version. `test_shared_extension` holds all of this.
- `native-host/` -- the native messaging host manifest and a registration
  script. The host itself is the app binary (`sak_utility`; the standalone
  `sak_win32_mcp.exe` was folded into it): when Chrome launches it with the calling
  extension's `chrome-extension://<id>/` origin as an argument, it runs in
  native-host mode (length-prefixed frames) instead of its MCP JSON-RPC mode.

The message framing, the DOM/tool contract, the pipe transport, and the relay are
implemented and unit-tested in C++ under `src/win32mcp/` (`native_messaging`,
`browser_contract`, `browser_bridge`, `browser_bridge_pipe`, `browser_bridge_relay`,
`browser_control`, `browser_uploads`). The relay <-> pipe <-> session loop is covered end to
end by `test_browser_bridge_relay` (a fake extension). This extension is the real other end.

The bridge is shared with the owner's chrome-control-mcp (same author, same C++ and Qt):
protocol 2, tab binding, `browser_find`, `browser_fill_form`, the `changes` report on every
action, `snapshot: true` and `if_changed`, `browser_release`, the assistant's own clipboard,
console and network logs, `browser_upload` without a file dialog, recording, and the toolbar
switch that stops every session came from there, and since 2026-11-17 the extension itself is
chrome-control-mcp's. S.A.K. keeps its own installer, its output redaction, its confirmation
gate, and no updater; nothing of it lives on the PC outside the program's folder except what
`docs/SECURITY_THREAT_MODEL.md` ("Browser control") lists.

## Installing (one click; "Load unpacked" only as the fallback)

Modern stable Chrome ignores `--load-extension`, and on a PC no organization manages it refuses
a force-installed extension from outside the Chrome Web Store (seen on testpc2, 2026-11-17). So
the app force-installs chrome-control-mcp's Chrome Web Store item,
`mbkacllnbffbadcajpkkpelifdkfgcbd`, through Chrome policy in the current user's registry (HKCU)
with the store's update URL, sets the extension's own policy that lets it reach S.A.K.'s host
(`sakHostEnabled`, below), and registers S.A.K.'s native host with that id as its allowed origin,
in one step. Chrome downloads and updates the extension itself. A technician who already has
chrome-control-mcp's store extension keeps that one: it is the same extension.

**The administrator's switch.** The extension connects to S.A.K.'s host only while its own browser
policy holds `sakHostEnabled: true` (chrome-control-mcp 1.16.0, `managed_schema.json`;
`HKCU\Software\Policies\Google\Chrome\3rdparty\extensions\<id>\policy`, and Edge's under
`Microsoft\Edge`). `Software\Policies` is writable by administrators only, so a program running as
the user that registers `com.sak.browsercontrol` gets nothing (verified on testpc2: see
`docs/SECURITY_THREAT_MODEL.md`, "One extension for two apps"). Turn on writes the value -- also
when it reuses a copy Chrome already has, and for the manual install -- and Turn off removes it,
so both need S.A.K. running as administrator: the panel offers the restart as administrator
(`m_browser_control_elevated`, the usual elevation gate) before it changes anything, and the
assistant's install and uninstall tools say so plainly. Chrome reads the value when it starts; a
Chrome already running picked it up within 17 s when it was written in the browser's first seconds,
and not within two minutes when written later (testpc2), so every turn-on asks for a Chrome restart
(the manual install's steps too). The live check reloads Chrome's policy from `chrome://policy`.

- `BrowserExtensionInstaller` (`src/win32mcp/browser_extension_installer.*`) sets the host policy
  first (refused for want of rights, nothing else is written), writes the host manifest in
  `data\browser_extension` beside the program (without following a link), adds S.A.K.'s single
  `ExtensionInstallForcelist` entry (never touching other policies), and registers the native
  host. `uninstall()` removes only what S.A.K. wrote -- the host policy first, and the policy keys
  it leaves empty -- and what S.A.K. 0.9.3 and older left in `%LOCALAPPDATA%\SAK` (those files by
  name only). Setup without the host policy reads as partly set up (Finish setup writes it). It is
  unit-tested against a throwaway HKCU key in `test_browser_extension_installer`, including a key
  locked as `Software\Policies` is for a standard user.
- The fallback, when Chrome cannot reach the store (offline, or an organization's policy blocks
  it): the program folder's `browser-extension\`, loaded with Developer mode and "Load
  unpacked". Its manifest carries the store's public key, so it is the same id and the same
  native-host registration accepts it.
- The relay records the version of the extension that answered and when
  (`data\browser_bridge\extension_seen.json`, refreshed once a minute while a port stays open).
  `describeBrowserControl` (`src/win32mcp/browser_control_status.*`) turns that, the setup state,
  the copies in each Chrome and Edge profile, the machine's Chrome policy and the manual folder into
  the status a technician reads: off, waiting for a Chrome restart, Chrome closed, connected, an
  older extension (Update), two copies in Chrome, an organization's policy in the way, partly set
  up, or a manual install under way. `test_browser_control_status` covers every state.
- The assistant panel offers the actions each state allows (Turn on, Finish setup, Update, Turn off,
  Install manually) and re-reads the status every 5 s while it waits on the browser. Install
  manually registers the host without a policy, opens the `browser-extension` folder, copies its
  path and opens the browser's Extensions page. Microsoft Edge gets that manual install from its own
  button: Edge's policy refuses a Chrome Web Store id on an unmanaged PC (testpc2, Edge 157), so the
  host is registered under Edge's key too. Turn off confirms from what is left on the PC. The
  assistant has the `browser_extension_install` / `browser_extension_uninstall` /
  `browser_extension_status` tools (install/uninstall require a human confirmation in every
  access mode; status carries the same headline and next step).
- No private key is involved anywhere in S.A.K.: the store signs its own build, and the
  vendored folder carries only the store's public key. The release stager and the package smoke
  check refuse any `.pem`, `.p12` or `.pfx` in the package.

The manual `native-host/register_native_host.ps1` + "Load unpacked" flow below remains
for development.

## Topology

Two processes speak on each side of a hardened named pipe:

- The browser host: the one MCP server process (the app binary in `SAK_WIN32_MCP_MODE`, with
  `SAK_WIN32_MCP_BROWSER_HOST` set by the provider gateway) that every `browser_*` tool call
  goes to, so a snapshot and the click that uses its ref are one session. It creates the pipe,
  publishes a rendezvous record (`data\browser_bridge\browser_bridge-<pid>.json` beside the
  program), and turns a tool call into a command frame. Other server processes publish none.
- Chrome launches a SECOND instance of the same binary in relay mode when the extension opens the
  native port. The relay offers the extension the servers whose records it finds
  (`bridge_offers`), connects to the one the extension names (`attach_session`), verifies the
  server is this same executable, and pumps frames between Chrome and the pipe.

The extension holds tabs per session: the ones the assistant opened, and the ones it was given
(the active tab on its first call, one it took with `browser_select_tab`). Every command is
bound to a tab (`tab_id`); a call naming none acts on the session's own current tab, never on
the tab the technician brought to the front, and a tab another session holds, or one that has
closed, is refused by name.

## Protocol

Protocol 2. The relay speaks first: `bridge_offers {protocol, servers}`; the extension
answers `attach_session {session, version, profile_name}`; the relay sends `bridge_ready
{protocol, version}` or `bridge_unavailable {error}`, and `bridge_servers` whenever the set of
running servers changes. Then strict request/reply: for every `{type:"command", id, cmd,
tab_id, ...}` frame the extension sends `progress` beats while it works and replies exactly
once with `{type:"result", id, cmd, tabId, domEpoch, goneTabIds, payload}` or
`{type:"error", ...}`. The extension (`BRIDGE_PROTOCOL` in `background.js`) and the native
side (`kBrowserBridgeProtocol` in `native_messaging.h`) must agree; a mismatch refuses every
command and says which side to update, and an extension older than its server reloads itself
once it is idle. The toolbar button pauses the bridge: every session is stood down and nothing
reaches a server until it is switched on again.

## Try the read path (unit 6)

1. Build the app: `cmake --build build --target sak_utility --config Debug`.
   (There is no `sak_win32_mcp` target any more -- the standalone host was folded into the
   app binary; see the note at `CMakeLists.txt:1379`.)
2. Load the extension: `chrome://extensions` -> enable Developer mode -> "Load
   unpacked" -> select `browser/shared-extension` (or the build's `browser-extension`). Its id is
   the store id, `mbkacllnbffbadcajpkkpelifdkfgcbd`.
3. Register the host (PowerShell):
   `./browser/native-host/register_native_host.ps1`
   (its default id is that one; add `-ExePath` for a non-Debug build).
4. Start the MCP server so the pipe + rendezvous exist (normally the app does this; for a
   standalone smoke, run `build/Debug/sak_utility.exe` and leave it reading stdin).
5. Reload the extension. Open its service-worker console (Inspect views on
   `chrome://extensions`) and confirm `[SAK] bridge ready, protocol 2`.
6. Drive a snapshot: paste one JSON-RPC line into the server's stdin (from step 4):
   `{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"browser_snapshot","arguments":{}}}`
   The reply's text is the filtered DOM outline of the session's tab (roles, names, and
   `[ref=eN]` handles). `browser_read` and `browser_navigate` work the same way.

To remove the host registration:
`./browser/native-host/register_native_host.ps1 -Unregister`.

## Input (unit 7)

The assistant can also act on the page: `browser_click`, `browser_type`,
`browser_press_key`, and `browser_scroll`. These are injected at the DevTools-protocol
level (CDP `Input`), so the user's real mouse and keyboard are never taken over, and the
agent draws its OWN cursor on the page -- a neon-pink pointer with a pulsing halo, a
viewport frame, and an "AI CONTROL" badge -- so the user can see at a glance that the
page is being driven and where it is acting. Targets come only from the latest snapshot's `[ref=eN]` handles (validated by the
bridge), never from page content; `browser_type` requires a ref so page-controlled focus
cannot redirect typed text.

`browser_click_at` (unit 9) is the coordinate fallback for targets with no ref (canvas,
image maps): it clicks at pixel coordinates the model read from the most recent
`browser_screenshot`. Those coordinates are screenshot (device) pixels, so the extension
divides them by the dpr captured WITH that screenshot before dispatching the CSS-pixel CDP
click. The screenshot is bound to a render fingerprint (tab, dpr, scroll offset, document
URL, and whether it was full-page); `browser_click_at` re-reads that fingerprint at click
time and fails closed if anything moved -- a different tab, a dpr/zoom change, a scroll, a
navigation, or a full-page (document-coordinate) screenshot -- asking for a fresh viewport
screenshot rather than clicking stale coordinates. It is an input tool and takes the same
hard confirmation gate as the other input actions.

Confirmation policy: every input action requires an explicit human confirmation in the
app in EVERY non-chat access mode, including Unattended (where only read-only browser tools
may auto-run; navigation asks too). The prompt is the app's trusted UI -- untrusted page
content can never grant permission. The classifier fails CLOSED: any win32 tool not on the read-only
allowlist requires confirmation, so a new automation tool cannot silently act as the user.

## Dialogs (unit 10)

A JavaScript dialog (`alert` / `confirm` / `prompt` / `beforeunload`) pauses the page until
CDP answers it, so with the Page domain attached the extension must respond or every later
command on the tab would wedge. An `onEvent` handler answers automatically by type: `alert`
and `beforeunload` are accepted (an alert only has OK; accepting `beforeunload` lets a
navigation the automation is driving proceed), while `confirm` and `prompt` are dismissed so
a page can never auto-confirm a destructive action. `browser_dialog` arms the response for
the NEXT dialog (one-shot) -- call it with `action:"accept"` (and optional `text` for a
prompt) just before the step that opens a `confirm`/`prompt` you want accepted -- and
reports the last dialog handled. It is gated as an input tool, so accepting a dialog takes
the same hard confirmation as the other input actions.

## Screenshot (unit 8)

`browser_screenshot` captures a PNG of the active tab via CDP `Page.captureScreenshot`
(`full_page:true` clips to the document height, capped at the Skia edge limit). It
rasterizes at the browser level -- no `getUserMedia` / display-capture prompt and no OS
screen grab, so it sees only the tab, never other windows or the desktop. It is classified
read-only (ungated). The PNG returns as an MCP `image` content block (not a base64 blob in
text); the bridge caps the payload size and fails closed on an empty capture.
