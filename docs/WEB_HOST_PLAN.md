# Web host: QtWebEngine in S.A.K. (0.10.0)

Status: LIVING PLAN, started 2026-11-20 (lane CHAT). Branch `v094-webengine`, from `v094-integration`
at f9e55649, in its own worktree. It holds the GENERIC web host only. Consumer-specific work lives in each
consumer's branch, which rebases onto this one.

Consumers, all in 0.10.0:

| Consumer | Profile | Lane |
|---|---|---|
| AI chat (the harness's chat UI bundle) | TRUSTED | CHAT (`v095-chat`) |
| Flows canvas page | TRUSTED | FLOWS |
| Email Inspector message preview (today a QTextBrowser in `email_inspector_panel.cpp`, about lines 2574-2871) | UNTRUSTED | a later lane, after `WebHostView` exists |

The rest of S.A.K. stays on Qt Widgets.

---

## 0. Decisions and state

| # | Decision or state | Source |
|---|---|---|
| W-D1 | **QtWebEngine ships in 0.10.0** as one shared host component, `sak::WebHostView`, plus a process-wide runtime set-up, `sak::WebHostRuntime`. No consumer creates a `QWebEngineView` or `QWebEngineProfile` itself. | coordinator, 2026-11-19 |
| W-D2 | **Two profiles from the start: TRUSTED for S.A.K.'s own pages, UNTRUSTED for content** (section 2). | coordinator, 2026-11-19 |
| W-D3 | **Nothing is written outside the app folder** (owner): profile, HTTP cache, GPU and shader cache, crash dumps and local storage are all off the record and in memory, or below the app's data directory. | owner, 2026-11-19 |
| W-D4 | **The Chromium sandbox stays on when S.A.K. runs elevated.** `--no-sandbox` is never used. If the sandbox cannot run elevated, the safe configuration is decided with the owner before anything ships. | owner, 2026-11-19 |
| W-D5 | **Pages are local-only.** A strict CSP; DevTools off in release; QWebChannel exposes only the bridge object, and only in TRUSTED. | owner, 2026-11-19 |
| W-D6 | **The host chrome follows S.A.K.'s UI standard** (`docs/UI_STANDARD.md`, lanes L13/L14). The page background equals the panel's window surface, with no seam line and a matching radius. The token map comes from one generated source, never from hand-copied hex. | owner, 2026-11-19 |
| W-S1 | **RESOLVED (2026-11-22): S.A.K. 0.10.0 builds on Qt 6.11.3, whose base and WebEngine match (section 6; RELEASE_READINESS "Qt 6.11.3 for 0.10.0").** What blocked: no loadable QtWebEngine for Qt 6.12. Qt's published WebEngine 6.12.0 extension (built 2026-07-08) imports `QAccessibleInterface::QAccessibleInterface()`, which qtbase 6.12.0 (built 2026-09-28, S.A.K.'s toolchain) no longer exports. Every WebEngine program exits before `main()` with 0xC0000139. Qt 6.12.1's base is published (18-Nov-2026) but its WebEngine extension is not yet; Qt 6.11.3's base and WebEngine match. The options are with the owner: wait for 6.12.1 WebEngine, move to 6.11.3, or build WebEngine ourselves. Code can be written and compiled meanwhile; nothing that runs a page can be tested. | lane CHAT P0, 2026-11-19 |
| W-D7 | **QtWebEngine's objects are made in `webwd` in this run's own folder (`data\temp\run-<pid>-<random>\webwd`), never in System32, and only for that moment (scoped).** Chromium stops in a CHECK during its set-up (breakpoint, exit 0x80000003; Qt WebEngine 6.11.3, `Qt6WebEngineCore.dll` +0x60558bc on every run) when the working directory is System32: what `hardenProcessStart` sets in an elevated S.A.K., and where a scheduled task starts a standard-user one. Only the set-up needs another folder; the renderer starts later under System32 and stays up (P0, elevated, 2026-11-20). So, elevated or not alike, each `WebHostView` makes its profile and view inside ONE RAII scope on the GUI thread (`web_host::createEngineObjects` -> `web_host::runInEngineWorkingDirectory`, with the program's folders from `WebHostServices`): the working directory becomes that folder (refused when it is System32 or below, or relative) and is set back to `app_paths::childWorkingDirectory()` before the scope ends, on success, on an error and on an exception alike. The folder is EMPTY, made by this run (`app_paths::establishRunSubfolder`) and removed with the run folder at exit, with exactly the run folder's protected DACL: SYSTEM and Administrators full access, plus the person running it when not elevated, and no other entry (P0: the renderer needs no reader entry; `web_host::engineFolderReaderAces()` stays as the one-line seam, empty). A name already taken there, or a link, is refused (no_follow). Until 2027-01-01 it was `data\webwd`, one folder for every run, which stayed: after one run as administrator it allowed only SYSTEM and Administrators, so the chat never started again for anybody else (seen on the signed 0.10.0-rc.1). As a backstop, `removeSessionTempDirectory` leaves the data folder for System32 before removing the run folder. `SetDllDirectory` and `SetDefaultDllDirectories` are unchanged: the DLL search never uses the working directory. | coordinator and lane CHAT P0, 2026-11-20 (scoped form: coordinator ruling, 2026-11-20) |
| W-D8 | **CSP nonces were 128 bits of lower-case hex** (Qt 6.11.3 lower-cases the values of headers set with `setAdditionalResponseHeaders`). **Superseded by W-D10:** a qrc: page carries its CSP in a static meta element with no nonce and no inline script, so the nonce code is gone. | coordinator and lane CHAT P0, 2026-11-20 |
| W-D9 | **Every program S.A.K. starts is given its working directory explicitly:** `app_paths::childWorkingDirectory()`, the working directory `main()` captures right after `hardenProcessStart`, never S.A.K.'s own of the moment (which is the run folder's `webwd` while a page's QtWebEngine objects are made, W-D7). Otherwise a child another thread starts in that window inherits that folder, keeps it in use if it outlives S.A.K., and resolves relative paths in it. `scripts/check_child_working_directory.ps1` finds every QProcess start, `CreateProcess`, `ShellExecute(Ex)` and `QDesktopServices::openUrl` on a file that names none; the post-merge sweep (2026-11-22) gave the 24 sites of 2026-11-20 (in other lanes' files) their directory and retired `scripts/child_working_directory_baseline.txt`, so it ASSERTS: any launch that names none fails, and so does that file coming back. `sak::openLocalPathInShell` stands in for `QDesktopServices::openUrl` on a file (the default verb through `ShellExecuteExW` with `lpDirectory`, on its own STA thread as Qt does), `sak::openWebUrlInShell` for it on a web address (ruling 2026-11-22: the browser the shell starts inherits our working directory too; http and https only, anything else refused and logged; the gate now fails on any `QDesktopServices::openUrl` and on `setOpenExternalLinks` with anything but `false`, so a label or text browser hands its links to the helper), and `sak::startDetachedProgram` for a `QProcess::startDetached` with no directory; `ProcessRunner` and the detached System32/Windows-folder launchers default to `childWorkingDirectory()`. Changed files in T1, the whole tree in T2 (ci.yml) and the manual hook. A folder an earlier run left, in use or not, is never needed again: every run makes its own (W-D7). | coordinator, 2026-11-20 |
| W-D10 | **TRUSTED pages load from `qrc:`, and the default path registers no URL scheme.** Evidence, P0's scheme matrix on Qt 6.11.3 (2026-11-20): `qrc:` with an interceptor that allows only `qrc:` works end to end (handshake, paint, the scripted turn) with no registration before the QApplication; a custom scheme registered `Secure|Local|Cors`, early or late, gives a BLANK page (the entry is served, then no subresource is ever requested); with no registration a custom scheme gives no secure context, so `crypto.randomUUID` fails. So: a `WebHostBundle` is named by its qrc prefix (`/web/<name>/`), each TRUSTED view's interceptor admits only a GET of its own prefix (case and all, no percent escape, plain segments; QtWebChannel's script is injected into the bridge's own world, W-D14, never requested), and each view has its own off-the-record profile, never shared, so two consumers never share one. The CSP is a static meta element in the bundle's entry file, checked before the page loads (`checkEntryPage`: the policy's exact meta first, no inline script); The CSP says `qrc:` only (`script-src qrc:`, the same for style, img and font): P0 proved on 6.11.3 that Chromium rejects a qrc path source (`qrc:/web/chat/` is "an invalid source ... ignored", every script refused, the page dead), so the per-bundle allowlist is enforced by the request interceptor alone (the bundle's prefix; `qrc:/otherprefix/marker.js` and `qrc:/qtwebchannel/qwebchannel.js` are blocked). The theme is set through the CSSOM by an application-world script, since qrc: files are served as they are; a bundle's own rules for its page (`WebHostBundle::page_rules`, the chat's focus rings) go in the same way, as a constructed style sheet. The custom scheme (`sak-app`, its handler and the nonce) is deleted; whether one ever comes back is **decided by slot 2**. | coordinator ruling, 2026-11-20, on P0's matrix |
| W-D11 | **UNTRUSTED content is ONE `data:text/html;charset=utf-8;base64` document, loaded once.** The custom-scheme transports are gone: P0 proved (6.11.3, 2026-11-20) that a document loaded from `data:` cannot load a registered local scheme's subresources, and Qt does not support an unregistered scheme handler, so `sak-cid` ((a) and (c)), `ContentTransport`, `CidPartMap`, `CidSchemeHandler`, `contentDocument`, `rewriteCidReferences` and `chooseContentTransport` were deleted (coordinator ruling, 2026-11-20). `WebHostContent` is a plain value: `html` (text; the consumer decodes the mail's charset), `images` (`WebHostImage{cid, mime, bytes}`, the first of one Content-ID wins, a later copy is left out and named) and `plain_text`. The document is `<!DOCTYPE html><html><head>`, the CSP meta element FIRST (a later meta CSP can only add restrictions), `<meta name="color-scheme" content="light">`, `</head><body>`, then the html after the tag scanner (`sanitizeContentHtml`: comments dropped; script with its content, meta, base, link, iframe, frame, frameset, object, embed, applet and portal dropped; every other tag written again without on* attributes and without a form's target (`action`, `formaction`: a form posts nowhere, behind CSP `form-action 'none'`), values double-quoted with `" < > = `` ` escaped; any other `<` written `&lt;`; read to 2 Mi characters; one pass, never backtracking; each link (`href`, `xlink:href`) decided after its character references are decoded, as a browser reads it: an http, https or mailto address, an empty link or a fragment of the document (`#x`) is kept, anything else (javascript:, data:, file:, about:, blob:, vbscript:, a protocol handler such as ms-settings:, a UNC or relative path) is written `sak-refused:<base64url of the link>`, because Chromium blocks a click on those inside the page and nothing would tell the user; `decideNavigation` turns a click on one into `linkRefused(<the link>, reason)` and refuses any placeholder it cannot read back), each `cid:` reference matched by RFC 2392 (`contentIdMatches`: percent-decoded, local part exact, domain case-insensitive) and replaced by its image's `data:` URI or an empty `data:,`. The guarantee is the CSP meta first, backed by JavaScript off, refused navigation and the one-shot allowance; the scanner is defense in depth. **One-shot allowance:** `showContent` records the SHA-256 of the exact `data:` URL (`HostDocumentAllowance`); the interceptor lets ONE main-frame request hashing to it through and the allowance is spent; a second identical request, any `data:` frame and any other main frame are refused; a new `showContent` revokes an allowance not yet spent. Images: 512 KiB each, 1 MiB together, 24 megapixels each (read from the header), png/jpeg/gif/webp/bmp only, and the bytes must read as the type they claim (else that image is left out and named). An email past a cap is NOT refused: it is shown as text only (the `plain_text` when given, else the html reduced to safe text, at most 192 Ki characters) under the notice "Images too large to preview: this email is shown as text only." It is never opened in an external browser or any other program. The older regex sanitizer `include/sak/email_html_sanitizer.h` belongs to today's QTextBrowser preview; it retires with that preview (EMAIL lane). | coordinator rulings, 2026-11-20, on P0's evidence |
| W-D12 | **DECIDED: every web view renders in SOFTWARE by default** (owner, 2026-11-21): Qt Quick composes the view on Direct3D's WARP rasterizer (`QSG_RHI_BACKEND=d3d11`, `QSG_RHI_PREFER_SOFTWARE_RENDERER=1`) and Chromium draws without the GPU (`--disable-gpu --disable-3d-apis`): P0's cheaper WARP row, no graphics driver loaded, nothing written outside the app folder. **A user setting** (`web_host/prefer_gpu` in the portable `Utility.ini`, `ConfigManager::getWebHostPrefersGpu`, never the registry; off by default) gives the GPU, Qt's default, on the next start; its UI (the chat's settings, UI1) carries `web_host::kGpuSettingNote`: the graphics driver then keeps a cache file in the Windows user folder. Switches and Qt Quick's back end are process-wide, so the setting covers every view of that run (UNTRUSTED keeps WebGL off anyway). `renderConfigFor(is_elevated, user_prefers_gpu)` is the one seam: GPU only with the setting on AND not elevated; **an elevated run never keeps a GPU process** (`chromiumSwitchesFor(true)` adds `--disable-gpu --disable-3d-apis` too; `ElevatedGpu::Disabled` stays the default until slot 2 proves Qt's sandboxed GPU process). WebGL only for TRUSTED on the GPU. Never `--no-sandbox`, never a network service switch, no application attribute (not `Qt::AA_ShareOpenGLContexts`, which would force GL). `prepareBeforeApplication(is_elevated)` sets software before the QApplication; `applyRenderPreference(prefers_gpu)` applies the setting once the settings are read and before any view (refused afterwards). **Release checklist (W3):** Procmon on the default configuration shows ZERO writes outside the app folder (P0's `dc9_procmon.ps1` against the real build). | owner, 2026-11-21 (replaces "unchanged", coordinator 2026-11-20) |
| W-D13 | **What no page may reach, in any frame of either profile:** chrome:, devtools:, chrome-untrusted:, chrome-extension:, view-source:, file:, javascript:, about: pages but about:blank, and a `data:` page that is not the host's own (`checkFrameTarget`), checked in the navigation decision (the view's own load included), the interceptor (main and sub frames, by resource type) and the new-window request. **Remote debugging:** with `QTWEBENGINE_REMOTE_DEBUGGING` set, `prepareBeforeApplication` refuses, the rest of S.A.K. runs, and every view gives exactly "The web view will not start while the QTWEBENGINE_REMOTE_DEBUGGING environment variable is set; remove it and restart S.A.K." (pinned by `runtime_remoteDebuggingRefusalIsExact`); no port listens (`remoteDebugging_noViewAndNoPort`). The inspector, view source and save actions are disabled and the view shows no context menu. **Accepted residual for 0.10.0:** the network service runs in-process when elevated, as Chromium places it; the interceptor refuses everything but the page's own `qrc:` or `data:` before any network code, and P0 measured no socket. | coordinator, 2026-11-20 |
| W-D14 | **The bridge lives in a script world of its own.** The view registers the channel in `kSakBridgeWorld` (`QWebEngineScript::UserWorld + 1`) and injects QtWebChannel's `qwebchannel.js` and `web_host::bridgeWorldScript()` there at DocumentCreation; the page's world never sees `qt.webChannelTransport`. The wire (agreed with the chat lane): document CustomEvents whose detail is always a JSON string; the page dispatches `sak-to-host`, the bridge world dispatches `sak-to-page`; the page's `{"sak":"hello"}` is answered by the bridge world with `{"sak":"host-ready"}` (on every hello, once the channel is up); only a JSON object with a `"type"` and no `"sak"` key is forwarded to the host, as the exact text the page sent; anything else is dropped and counted, never answered; the bridge world never listens to its own events. `parsePageMessage` also refuses a `"sak"` key. **The published object** is a minimal `WebHostBridgeProxy` owned by the view (receive and hostMessage only; no property, no other slot or invokable), in front of the consumer's `WebHostBridge`; both ends are held by `QPointer`: if the consumer's bridge goes the bridge stops and says so once; if the proxy is deleted (QObject's deleteLater, if QWebChannel offers it) the view says so once, shows a plain message and Retry, and Retry publishes a new proxy and reloads. **Flood guard** (`MessageFloodGuard`, in the proxy): 600 messages a second, 5 copies of one exact message a second, drops counted and summarized once per window. **Secret guard:** `WebHostBridge::setSecretValueSource` names a `SecretValueSource` (the secret values held in memory now; it never unlocks or prompts; a locked or empty vault gives none); a to-page message carrying one is refused, logged as "to-page message refused: contained a credential" and its type, nothing of the secret. **CSP:** TRUSTED adds `require-trusted-types-for 'script'; trusted-types sak-highlight` (no other policy name, no 'allow-duplicates'). | coordinator rulings, 2026-11-20 |
| W-S2 | **HARD REQUIREMENT: no release build may enable the web host (`SAK_WEB_HOST` stays OFF by default) until the child-working-directory sweep of W-D9 has landed and the gate asserts** (an empty baseline, so any launch without a working directory fails). Why, even with the scoped W-D7: during that short window the process working directory IS `data\webwd`, and a worker thread that starts a child at that moment (an AI command, `process_runner`, an MCP session) would inherit it. Only the (A) launch-site sweep rules that race out; it lands at integration, before any release. Status 2026-11-22: the sweep and the asserting gate are on branch pm-prep; this requirement is met on the integration line once they are merged there and the gate passes on the merged tree (new launches from other lanes included). | coordinator, 2026-11-20 |
| F6 | **The chat UI bundle comes from the reference harness repo's CI, pinned by SHA-256.** That repo's CI publishes the S.A.K. chat UI bundle as a zip release asset; S.A.K. never builds it. S.A.K. downloads that zip, refuses it unless its SHA-256 equals the pin, and compiles its files in below `:/web/chat` (section 3, "The chat UI bundle"). | owner, 2026-11-20 |

Phase status (update in place):

| Phase | State |
|---|---|
| W0 Loadable runtime (W-S1), then the P0 runtime checks | LOADABLE on Qt 6.11.3 (W-S1 resolved): `test_web_engine_loadable` and the page suites (label web-runtime) pass, in INT's T2 at 601531a3 (web-runtime 12/12, 2026-11-25) and from a staged package (`test_staged_web_host`, W3c). INCOMPLETE: P0's harness rows (section 5 step 2: writes under Procmon, sandbox, Job, the UIA tree, startup and memory) are not recorded in section 3 |
| W1 Runtime, profiles, interceptor, frames (W-D12, W-D13) | CODE LANDED 2026-11-20/21, merged into the 0.10.0 line: policy proved by its tests; its page tests run and pass on Qt 6.11.3 (web-runtime, W0) |
| W2 Bridge (W-D14) and theme injection | CODE LANDED 2026-11-20/21: as W1 |
| W3 Packaging, manifest, licenses, release contract, CI plan | DONE 2026-11-25: both web host DLLs pinned, the policy DLL staged, signed and required (R5); WINSPOOL.DRV classed as Windows' own; Qt Quick's debugging plugins, the NMEA position plugin and Chromium's developer tools left out of the Qt plan and refused in a staged package (2026-11-22); Chromium's notices generated from Qt's source package and required beside Qt WebEngine in every package (2026-11-24); the glue staged with Qt WebEngine's runtime (windeployqt 6.11.3's repeated plan entries taken once, a conflicting one refused), en-US the one locale, the release built with the web host on and refusing a package without it, signing as for every Qt file (W3a, 2026-11-24).; Qt WebEngine's helper, resources and locale paks pinned and held before an elevation (W3b); the staged package runs the page suites with no QTWEBENGINE_* variable, every Qt WebEngine process from the package and none on the GPU, and an N edition names the Media Feature Pack (W3c, 2026-11-25). The CI part: Qt's install adds qtwebengine, qtwebchannel and qtpositioning (section 6); T2 stays OFF (section 3, CI) |
| W4 UNTRUSTED content profile (W-D11, EMAIL R1-R4, R7, R8) | CODE LANDED 2026-11-21: as W1 |

---

## 1. API (for consumer lanes; keep it in step with the headers)

Two DLLs (R5, 2026-11-21), because no program that loads Qt WebEngine 6.12.0 starts (W-S1) while every rule the host
applies can still be proved, and because nothing of QtWebEngine may be in the program's start-up:

- **`sak_web_host_policy.dll`** (QtCore, QtGui's image reader, `sak_secret_redaction` and `sak_html_scanner`; no WebEngine), linked NORMALLY
  by the program (one copy of the runtime's state and of `WebHostBridge`'s meta-object; a delay-loaded DLL cannot
  export data, LNK1194): every decision, as plain functions, and `WebHostRuntime` (`include/sak/web_host_runtime.h`). Headers `include/sak/web_host_policy.h` (the data types and the decisions),
  `include/sak/web_host_bridge.h` (the bridge base, the secret source and the published proxy),
  `include/sak/web_host_style_constants.h` (the fixed CSS around
  the generated variables) and `include/sak/theme_palette_spec.h` (the palette spec, shared with
  `windows11_theme.cpp`). Sources `src/gui/web_host/web_host_*_policy.cpp` and `web_host_bridge.cpp`. Its tests run
  in T2 now.
- **`sak_web_host.dll`** (QtWebEngineWidgets and QtWebChannel; built only with `-DSAK_WEB_HOST=ON`): the glue, DELAY-loaded.
  Headers `include/sak/web_host_view_api.h` (what a consumer sees: `IWebHostView`, `WebHostViewSinks`, `WebHostServices`,
  `createWebHostView`; no QtWebEngine type, no QObject of the DLL) and `include/sak/web_host_view.h` (`WebHostView`,
  exported for the page suites, which link the DLL normally to reach the live page); sources
  `src/gui/web_host/web_host_{runtime,handlers,page,view,view_handle}.cpp`. It decides nothing: the interceptor, the
  entry page check, the page's navigation and windows, the profile's settings and the theme all ask the policy DLL.
- **`sak_web_host_loader`** (static, compiled into each module that delay-loads the glue): `webHostAvailability()` and
  `webHostServices()` (`include/sak/web_host_loader.h`).
- **Neither DLL links `sak_foundation`** (configure asserts it, `sak_assert_web_host_dll_links`): a static copy of
  `app_paths` and the logger inside a DLL is a second, empty state, and `program_integrity` (in `sak_foundation`) pins the
  DLLs. The program's folders and log reach the glue through `WebHostServices` (child working directory, `engine_folder()`
  making the run folder's `webwd`, `log_warning`); `main()` passes whether the run is elevated. A view refuses to start while a field
  is missing.
- **Two forms, one rule** (`cmake/SakWebHost.cmake`): `/DELAYLOAD:sak_web_host.dll`, `delayimp`, the policy DLL
  normally and the loader compiled into the module that links.
  - `sak_link_web_host(<target>)` for a program or a DLL; configure fails on any other kind of target (a static
    library is never linked, so `/DELAYLOAD` on it would do nothing).
  - The INTERFACE library `sak_web_host_delayload` for a static library whose code makes views (`sak_gui`):
    `target_link_libraries(<library> PUBLIC sak_web_host_delayload)`, and every program, DLL and test that links the
    library delay-loads the glue through it. PUBLIC only: a private link of a static library carries the libraries
    but not the linker option, so the glue would become a normal import; configure fails on it. A program that
    links the library but makes no view imports nothing from the glue; the form turns off exactly the linker's
    note for that (`/IGNORE:4199`, "/DELAYLOAD ignored; no imports found"), and
    `test_web_host_link_unused_program` builds such a program and one that makes a view, linker warnings as
    errors (`tests/cmake_probes/web_host_unused_link`).
  - The one exception, test programs only: a page suite reaches the live `QWebEnginePage` behind `WebHostView` and
    imports data from the glue (a signal's `staticMetaObject`), which a delay load cannot take (LNK1194). It links
    the glue normally with `sak_web_host_import_normally(<test_*>)`, and the INTERFACE form then gives it no
    `/DELAYLOAD` even through `sak_gui`. `test_web_host_link_data_import` proves both halves: a data import through
    the delay load fails with LNK1194, and the normal import links.
  - One C runtime tree-wide: at the end of the top-level configure, every target that reaches the glue (directly or
    through a library) and both DLLs must use the same DLL runtime (/MD), or configure fails. The probe tests
    `test_web_host_link_*` (`tests/cmake_probes/web_host_link`) prove each refusal and the accepted forms;
    `test_web_host_loading_library` is `test_web_host_loading` built through a static library that takes the
    INTERFACE form.
- **Program integrity:** both DLLs are pinned by the SHA-256 of the DLLs this build linked (`cmake/web_host_pin.cmake`,
  per configuration, as `sak_script_types.dll` is), so an elevated start holds them and refuses a changed one
  (`test_program_integrity::webHostDllsArePinnedAndATamperedOneRefusesTheElevation`); a release signs them.

`sak_utility` links the policy DLL and `main()` prepares the process from it (R6). The first consumer, the workflow
canvas (FLOWS2), delay-loads the glue through `sak_gui` and `sak_web_host_delayload`: it asks `webHostAvailability()`
first and makes its view after the window's first paint, so nothing of QtWebEngine is in the start-up. A package built
with `SAK_WEB_HOST=ON` carries the glue and Qt WebEngine's runtime (W3, 2026-11-24): `stage_portable_release.ps1` stages
the glue before the Qt deployment, so windeployqt's plan for the staged program reaches it and brings the runtime, and the
release builds with the web host on (`release.yml`) and refuses a package without it (`create_release_archive.ps1`).

**Scheme registration vs delay-load: settled by W-D10 and W-D11.** No URL scheme is ever registered, so nothing
WebEngine has to run from `main()` before the QApplication except `prepareBeforeApplication`'s environment, switches
and render configuration, and the glue can become a delay-loaded DLL (R5, the next batch).

```cpp
namespace sak {

enum class WebHostProfile { Trusted, Untrusted };          // web_host_policy.h

/// One page of S.A.K.'s own (TRUSTED), named by its qrc prefix (W-D10).   // web_host_policy.h
struct WebHostBundle {
    QString qrc_prefix;               // exactly "/web/<name>/", name [a-z][a-z0-9-]*: loaded as qrc:/web/<name>/...
    QString entry;                    // "index.html": one .html file at the prefix
    QString page_rules;               // style rules S.A.K. adds to the page once it is read; empty: none
};                                    // no script-source option: script-src is fixed (no eval of any kind)

/// Content shown in the UNTRUSTED profile (W-D11): plain values.  // web_host_policy.h
struct WebHostImage { QString cid; QString mime; QByteArray bytes; };   // cid as written: "cid:" and <> ignored
struct WebHostContent {
    QString html;                     // the body as text (the consumer decoded the mail's charset)
    QList<WebHostImage> images;       // the first of one Content-ID wins
    QString plain_text;               // the text part: the text-only rendering uses it first
};
struct ShowContentResult { bool ok; QString error; bool text_only; int left_out; QStringList reasons; };

namespace web_host {                                       // web_host_policy.h (R8: the consumer filters with it)
bool contentIdMatches(const QString& reference, const QString& cid);   // RFC 2392
QStringList referencedContentIds(const QString& html);                 // percent-decoded, each once, in order
}

/// What the host reads of the secrets it holds IN MEMORY (W-D14). Never unlocks.   // web_host_bridge.h
class SecretValueSource { public: virtual QStringList currentSecretValues() const = 0; };

/// The consumer's bridge object. The page reaches it only through the view's minimal proxy.  // web_host_bridge.h
class WebHostBridge : public QObject {
    Q_OBJECT
public:
    static constexpr qsizetype kMaxMessageBytes = 1 * 1024 * 1024;
    void setSecretValueSource(const SecretValueSource* source);   // null: none checked
    void postToPage(const QJsonObject& message);           // secret refused, redacted, size-checked, then hostMessage
Q_SIGNALS:
    void messageFromPage(const QJsonObject& message);      // only after the base checks and validate()
    void hostMessage(const QString& json);                 // the proxy forwards it to the bridge world
    void refused(const QString& reason);                   // either direction; the view logs it
public Q_SLOTS:
    void receive(const QString& json);                     // a page message, through the proxy
protected:
    /// Subclass hook: return an error to refuse (unknown type, bad shape, a field out of range).
    [[nodiscard]] virtual std::expected<void, QString> validate(const QJsonObject&) const = 0;
};

/// Process-wide, from main().  // web_host_runtime.h (policy DLL)
class WebHostRuntime {
public:
    [[nodiscard]] static std::expected<void, QString> prepareBeforeApplication(bool is_elevated);  // software
    [[nodiscard]] static std::expected<void, QString> applyRenderPreference(bool user_prefers_gpu); // before any view
    [[nodiscard]] static bool isPrepared();
    [[nodiscard]] static QString refusalReason();         // what every view says instead of a page
    [[nodiscard]] static web_host::RenderConfig renderConfig();   // software, or gpu (W-D12)
};

/// What a consumer that delay-loads the glue holds.  // web_host_view_api.h, web_host_loader.h
struct WebHostServices { QString child_working_directory;
    std::function<std::expected<QString, QString>()> engine_folder; std::function<void(const QString&)> log_warning; };
struct WebHostViewSinks { std::function<void(const QUrl&)> link_activated;
    std::function<void(const QUrl&, const QString&)> link_refused; std::function<void(const QString&)> page_failed;
    std::function<void(bool)> load_finished; std::function<void(bool)> content_ready; };   // dropped first on destroy
class IWebHostView { /* loadBundle, showContent, applyTheme, widget(), profile(): WebHostView's rules */ };
std::unique_ptr<IWebHostView> createWebHostView(WebHostProfile, WebHostServices, WebHostViewSinks, QWidget* parent);
struct WebHostAvailability { bool available; QString user_reason; QString detail; };
WebHostAvailability webHostAvailability();   // loads the glue and all it imports once; never crashes
WebHostServices webHostServices();           // app_paths and the logger of the calling program

class WebHostView : public QWidget {                       // web_host_view.h (the page suites use it directly)
    Q_OBJECT
public:
    using Profile = WebHostProfile;
    WebHostView(Profile profile, WebHostServices services, QWidget* parent = nullptr);   // nothing of WebEngine until first use
    [[nodiscard]] std::expected<void, QString> loadBundle(const WebHostBundle&, WebHostBridge*);
    [[nodiscard]] ShowContentResult showContent(const WebHostContent&);  // again on one view: replaces (R1)
    void applyTheme();   // re-injects the theme variables; also runs on every palette change
    [[nodiscard]] Profile profile() const;
Q_SIGNALS:
    void linkActivated(const QUrl& url);                   // http, https or mailto; never followed by the view
    void linkRefused(const QUrl& url, const QString& reason);  // any other clicked link (R7)
    void pageFailed(const QString& reason);                // a load or a refusal, in plain words
    void loadFinished(bool ok);                            // any load of the page ended (refused ones too)
    void contentReady(bool ok);                            // the last showContent's document, once (R2)
};

}  // namespace sak
```

The rules a consumer can rely on:
- Before the first view: `webHostAvailability()`. When the glue or anything it imports (QtWebEngine included) cannot
  load, `available` is false, `user_reason` is exactly "The built-in browser could not start because some of its files
  are missing or damaged. Re-copy S.A.K. from its download to fix this." (shown to the user) and `detail` names the module
  and the error (log and a Details expander only); no Windows error box appears, and the rest of S.A.K. runs. A
  consumer calls `createWebHostView` only after `available` is true.
- **Start-up:** S.A.K. opens on the AI tab, so a consumer makes its view AFTER the window's first paint: a native
  placeholder with the shared busy indicator, then the view on the next idle tick (the chat does this in UI1).
- `loadBundle` exists only in TRUSTED, and `showContent` only in UNTRUSTED. The other call fails with a reason, as do
  a second bundle in one TRUSTED view, a malformed bundle, a null bridge, and any call before `WebHostRuntime` was
  prepared (with the runtime's own refusal when it refused, W-D13). `showContent` again on one UNTRUSTED view
  replaces the content and revokes an allowance not yet spent (R1); `contentReady` fires once for the document of the
  last `showContent` (R2); the result says text only, how many images were left out and why (R3).
- A link the user clicks is never followed by the view. An http, https or mailto link becomes `linkActivated`, and
  the consumer asks before it opens the system browser; any other becomes `linkRefused` with the reason (R7). In
  UNTRUSTED content the content builder writes every other link as a `sak-refused:` placeholder (W-D11), so the click
  reaches the host even where Chromium would block it in the page; nothing parses the console. Any other navigation
  is refused.
- Every refusal (interceptor, navigation, window, file chooser, full screen, bridge message) is logged once with its reason
  (the first 64 per view, then one line saying the rest are not), emitted as `pageFailed`, and the page stays where
  it was.
- The bridge refuses a page message over 1 MiB, one that is not a JSON object, one whose `"type"` is not a letter
  then letters, digits or `_` (at most 64), one with a `"sak"` key, one nested deeper than 32 levels, and one with
  any key that names a secret (`sak::ai::keyNamesASecret`): a credential is typed into S.A.K.'s own dialog, never
  sent from a page. Past 600 messages a second, or 5 copies of one message, page messages are dropped and summarized
  once a second. A to-page message carrying a secret value the host holds is refused (W-D14).
- **One generator:** `scripts/web_bundle_manifest.py BUNDLE --prefix /web/<name>/ [--entry index.html]` writes a
  bundle's entry CSP meta, its scripts' `integrity` attributes and its `manifest.json` from the files' bytes;
  `--check` (and `--check-all resources/web`, a CI static gate and the tooling test
  `test_web_bundle_manifests_current`) fails when any of them disagrees with the files. A bundle folder is `-text`
  in `.gitattributes` (`resources/web/**`), so every checkout ships the bytes the manifest pins; the generator refuses
  one that is not. Its self-test is `test_web_bundle_manifest`, which also proves the host's fixture bundles pass.
- A bundle ships a `manifest.json` beside its files (the chat UI bundle's build writes it; format 1): `files`, every
  other file it ships, sorted by path, each `{path, bytes, sha256}` (lower-case hex); `scripts`, the entry's scripts in
  load order; `csp`, the entry's exact policy. The TRUSTED policy pins the scripts by hash (coordinator, 2026-11-21):
  `script-src` is `'sha256-<base64 of that file's digest>'` for each of `scripts`, in order, single-space separated,
  and the rest is fixed text (`web_host::trustedCsp`, `trustedCspFromManifest`, `include/sak/web_host_manifest.h`);
  each script carries the matching `integrity` attribute. `loadBundle` refuses the page unless
  `web_host::checkTrustedBundle` passes: the manifest parses, its `csp` equals the policy built from it, every listed
  file's bytes match their size and SHA-256, and the entry carries, before its first `<script` and `<link`, exactly
  `cspMetaElement` of that policy (the only CSP it names) and no inline script; script sinks take Trusted Types of the
  one policy `sak-highlight`. The interceptor stays the second guard on what the page may request. The page does NOT load QtWebChannel's script: it talks
  to the host with `document.dispatchEvent(new CustomEvent('sak-to-host', {detail: JSON.stringify(message)}))`,
  starts with `{"sak":"hello"}`, waits for `{"sak":"host-ready"}` on `sak-to-page`, and then exchanges messages that
  carry a `"type"` (W-D14).
- The theme is CSS variables on `:root`, generated from `theme_palette_spec.h` (the spec the Qt palette is made from)
  and the design tokens: `--sak-window`, `--sak-chrome`, `--sak-base`, `--sak-alternate`, `--sak-text`,
  `--sak-body`, `--sak-muted`, `--sak-disabled`, `--sak-border`, `--sak-light`, `--sak-dark`, `--sak-shadow`,
  `--sak-highlight`, `--sak-highlighted-text`, `--sak-radius-small|medium|large`, `--sak-font-family` and
  `--sak-font-size` (the application font), set through the CSSOM by an application-world script when the
  document is ready and again on every theme change. `html` and `body` take `--sak-window` with no margin, and the view paints
  the same color behind the page, so the page meets its panel without a seam. A consumer maps its own variables
  onto these; it writes no color of its own.
- UNTRUSTED content: one `data:text/html;charset=utf-8;base64` document (W-D11): the CSP meta first, the light
  color scheme, the cleaned html, every `src=`, `background=` and `url(` naming a carried `cid:` image rewritten
  to that image's `data:` URI (an image not carried, or left out, becomes an empty `data:,`); past a cap, the
  text-only rendering under the notice. It is shown on white in both themes and gets no theme (R4); the themed
  frame around it is the consumer's.

---

## 2. The two profiles

| Setting | TRUSTED (app pages) | UNTRUSTED (content) |
|---|---|---|
| Profile | its own off-the-record `QWebEngineProfile` (no storage name); `defaultProfile()` is never used | a separate off-the-record profile; nothing is shared with TRUSTED |
| JavaScript | on | **off** |
| Network | none: the interceptor admits only a GET of the bundle's own `qrc:/web/<name>/` prefix | **none**: the interceptor admits the host's one `data:` document once and `data:` images, nothing else |
| Content source | `qrc:/web/<name>/` from the compiled-in `.qrc` only | `showContent` html; images only those the content carries (W-D11) |
| CSP (meta) | `default-src 'none'; script-src 'sha256-<main.js>'; style-src qrc:; img-src qrc: data:; font-src qrc:; connect-src 'none'; frame-src 'none'; worker-src 'none'; media-src 'none'; manifest-src 'none'; object-src 'none'; base-uri 'none'; form-action 'none'; require-trusted-types-for 'script'; trusted-types sak-highlight`, built from the bundle's manifest.json (which qrc: files: the interceptor's per-bundle allowlist) | `default-src 'none'; img-src data:; style-src 'unsafe-inline'; form-action 'none'; base-uri 'none'`, first in the head |
| Navigation | refused except the initial bundle load; never what W-D13 lists | refused; a link becomes `linkActivated` or `linkRefused` |
| Popups, `window.open` | refused | refused |
| Forms, downloads, plugins, PDF viewer | n/a, refused | refused |
| Clipboard, notifications, geolocation, media, screen share, every permission | never granted (see below) | never granted |
| QWebChannel | exactly one minimal proxy in front of the `WebHostBridge`, in the bridge's own world (W-D14) | **none** |
| WebGL | on when not elevated; off elevated (W-D12) | off |
| DevTools, context menu "Inspect", view source | off (actions disabled, no context menu) | off |
| Spell check, autofill, password manager | off | off |

---

## 3. Runtime, packaging and the app-folder rule

- **Chromium switches and paths** (`WebHostRuntime`):
  - The disk cache is off (memory only).
  - The GPU shader disk cache is off.
  - Qt's own shader disk caches are off in every render configuration, software and GPU
    (`QT_DISABLE_SHADER_DISK_CACHE=1`, `web_host::kShaderDiskCacheOffVariable`). Qt Quick, which composes every
    WebEngine view, otherwise starts its automatic pipeline cache and makes `qtpipelinecache-<abi>` below
    `QStandardPaths::CacheLocation` (%LOCALAPPDATA%\<app>\cache): `test_web_host_app_folder` failed on it on a
    fresh hosted runner (2026-11-29). Qt reads that one variable for the pipeline cache and for the OpenGL program
    binary cache (`qtshadercache-<abi>`); `QSG_RHI_DISABLE_DISK_CACHE` covers only the first. Nothing is cached on
    disk instead: a shader compiled at run time (Direct3D 11's HLSL to DXBC) is compiled again in each run.
  - The inherited Qt variables that name a cache file or folder are cleared for the process in every render
    configuration, before the QApplication exists (`web_host::clearedQtVariables`: `QSG_RHI_PIPELINE_CACHE_SAVE`,
    `QSG_RHI_PIPELINE_CACHE_LOAD`, `QML_DISK_CACHE_PATH`; `RenderConfig::cleared`, in the same save-and-restore table
    as the render variables). An inherited variable does not override W-D3. main() logs one line per variable cleared,
    naming it, never its value (`clearedVariableLine`). `test_web_host_runtime_prepare` proves the clearing;
    `test_web_host_app_folder` sets all of them before the web host prepares.
  - Crash reporting stays local: crashpad's database, if Chromium insists on one, sits below the app's data dir, and nothing is uploaded.
  - `QTWEBENGINE_DISABLE_SANDBOX` is never set.
  - As built (`web_host_runtime_policy.cpp`, `WebHostRuntime::prepareBeforeApplication`): the run refuses to prepare
    when `QTWEBENGINE_DISABLE_SANDBOX` or `QTWEBENGINE_REMOTE_DEBUGGING` is set, or when an inherited
    `QTWEBENGINE_CHROMIUM_FLAGS` carries any switch but `--disable-gpu` and `--disable-gpu-compositing`; it then sets
    `QTWEBENGINE_CHROMIUM_FLAGS` to the inherited switches plus `--disable-gpu-shader-disk-cache` and
    `--disable-breakpad` (and, elevated, `--disable-gpu --disable-3d-apis`, W-D12), before the QApplication exists,
    then applies `renderConfigFor` (software: `QSG_RHI_BACKEND=d3d11`, `QSG_RHI_PREFER_SOFTWARE_RENDERER=1` and
    `--disable-gpu --disable-3d-apis`; both configurations: `QT_DISABLE_SHADER_DISK_CACHE=1`; `applyRenderPreference` moves a run that is not elevated to the GPU, Qt's default,
    when the user's setting is on, restoring what the process inherited; no attribute, not `Qt::AA_ShareOpenGLContexts`:
    with the D3D11 back end pages render and turns complete without it, P0, and it would force GL; W-D12). A refusal
    is kept: every view gives it instead of a page, and the rest of S.A.K. runs (W-D13). It registers no URL scheme.
  - Each view owns its own off-the-record `QWebEngineProfile` (memory HTTP cache, no persistent cookies, permissions
    asked every time, spell check off), deleted after its page.
  - **Permissions are never granted, and for now not answered.** The page has no `permissionRequested` handler:
    handling one needs `QWebEnginePermission` in S.A.K., and Qt WebEngine 6.12.0 declares
    `QExplicitlySharedDataPointer<QWebEnginePermissionPrivate>`'s destructor (`QT_DECLARE_QESDP_SPECIALIZATION_DTOR`)
    without exporting it, so a handler fails to link (LNK2001 on testpc2, 2026-11-20, by value and by reference
    alike; P0 found the same at C++20 and on 6.11.3). A request nothing answers is never granted, but the page waits
    on it rather than hearing "denied". `test_web_host_pages::permissions_areNeverGranted` (W0) asks for geolocation,
    notifications, clipboard read and write, camera and microphone (getUserMedia) and the screen (getDisplayMedia)
    and requires each refused or unanswered, none granted, nothing asking. Re-checked at each 6.12.x: the explicit
    deny (and its refusal log) comes back on a runtime that links it.
  - P0 establishes the exact list against the loadable runtime and records it here (W0).
- **Working directory (W-D7, W-D9).** `WebHostView`'s lazy start makes its profile and view inside
  `web_host::createEngineObjects(services, create)`: the held, empty `webwd` in the run folder (`app_paths::establishRunSubfolder`, through `WebHostServices::engine_folder`),
  checked by `web_host::engineWorkingDirectory` (never System32, never relative), is the working directory only
  while `create` runs, and `web_host::runInEngineWorkingDirectory`'s one RAII scope sets it back to
  `app_paths::childWorkingDirectory()` on every way out (GUI thread only). The page loads afterwards, under the
  restored directory. Tests: `test_web_host_policy` (`engineScope_restoresOnSuccessErrorAndException`,
  `workingDirectory_isNeverTheSystemFolder`), `test_app_paths_run_folder` (the exact
  DACLs, the run folder gone at exit even as the working directory, `webwd` empty, gone with it and new again, one that
  another account left no obstacle, a taken name and a link refused, `childWorkingDirectory`), `test_web_host_pages`
  (`lazyStart_restoresTheWorkingDirectory`, W0), `test_web_host_app_folder` (`webwd` still empty after a page
  session and the run folder gone after it, W0), and `test_check_child_working_directory` (the gate, pwsh and Windows PowerShell).
- **The main window's surface (2027-01-01).** Qt makes a top-level window anew when the first widget that draws
  through Direct3D comes into it: about four seconds after the start, when the chat's page came, the main window was
  gone for 234 ms and blank for 186 ms more (v0.10.0-rc.1, test PC). `MainWindow::startOnTheWebPagesSurface` puts a
  hidden `QRhiWidget` in the window before it is shown, only in a prepared run, so W-D12's software choice covers it.
  Test: `test_main_window_surface`, on the real desktop.
- **Lazy loading (R5, done).** The glue is its own DLL, delay-loaded through `sak_link_web_host` or, from a static
  library, `sak_web_host_delayload`; the program imports only the policy DLL normally. `test_web_host_dll_layout` reads the import tables (the program and the policy DLL import
  nothing of QtWebEngine; the glue shares the policy DLL) and `test_web_host_loading` proves, in a module that takes the
  glue as the program will, that nothing of QtWebEngine is loaded after prepare and the application object, that the glue
  is only a delay import, and that a missing glue is the plain message (a copy of itself in a folder without it).
- **Program integrity.**
  - `cmake/program_manifest.cmake` pins `QtWebEngineProcess.exe` (Qt-signed, not by the release, so a pin is what lets an elevated
    start accept it) with the web host's build (`QT_WEBENGINE`, W3b), beside the Qt DLLs it pins already; an elevated S.A.K.
    refuses to start with an unpinned or changed program file in its folder (`ProgramHold::verify`).
  - The two first-party DLLs are pinned by this build's SHA-256 (`cmake/web_host_pin.cmake`, R5); the policy DLL is
    staged (`stage_portable_release.ps1`), required by the archive (`create_release_archive.ps1`) and the signature
    check (`verify_authenticode_signatures.ps1`, release.yml's catalog check), and so is the glue since W3, staged with
    Qt WebEngine's runtime (`scripts/web_engine_package_files.ps1` lists what a package carries with it; the stager
    refuses the glue without one of those files and any of Qt WebEngine without the glue).
  - `WINSPOOL.DRV` (the print spooler's client; Qt6PrintSupport imports it and QtWebEngine imports Qt6PrintSupport) is
    Windows' own in `scripts/windows_runtime_dlls.ps1`.
  - Never staged (`scripts/deploy_qt_runtime.ps1` leaves them out of the Qt plan, `stage_portable_release.ps1`'s
    `Assert-PackageCarriesNothingNeverShipped` refuses a package that carries one, `test_stage_portable_release`
    proves both): Qt Quick's debugging plugins (`qmltooling`: they open a debugging channel when asked), Qt
    Positioning's plugins (the whole `position` type: `qtposition_nmea`, `qtposition_positionpoll` and
    `qtposition_winrt`; Qt WebEngine imports the module, but no page is granted a location) and Chromium's developer tools
    (`qtwebengine_devtools_resources*.pak`: DevTools stay off, W-D5).
  - The manifest and the hold extend to Chromium's data, which Qt WebEngine's processes read by path and which carries no
    signature: every file of Qt's `resources` folder and every `translations\qtwebengine_locales\*.pak` is pinned, and
    `ProgramHold::verify` verifies and holds the data files directly in those two folders, accepting each only by its pin
    (an unlisted or changed one refuses the elevation; `test_program_integrity::webEngineRuntimeIsPinnedAndChromiumDataIsHeld`, W3b).
  - **Signing (DECIDED, coordinator 2026-11-24):** Qt WebEngine's files are Qt's, signed by The Qt Company, and are
    treated exactly as the Qt DLLs the package already carries: never re-signed (`create_signing_catalog.ps1` lists only
    files without a valid signature), required to carry a valid signature (`verify_authenticode_signatures.ps1`, which
    also requires QtWebEngineProcess.exe and the WebEngine DLLs to be there), and pinned by SHA-256 in the program
    manifest: the WebEngine DLLs already are, as every DLL in Qt's bin folder and every plugin is
    (`cmake/program_manifest.cmake`); QtWebEngineProcess.exe, the resources and the locale paks are pinned since W3b. Only the sak_* binaries,
    the glue among them, are signed by and held to the release publisher.
- **Job.** S.A.K. contains only the children it launches. P0 checks whether `QtWebEngineProcess` should be in a kill-on-close Job, and how.
- **Files staged** (sizes from P0, windeployqt on 6.12.0):

  | Item | Files | Bytes |
  |---|---|---|
  | Qt6WebEngineCore.dll | 1 | 203,339,064 |
  | QtWebEngineProcess.exe | 1 | 802,104 |
  | Quick, Qml, QmlModels, QmlMeta, QmlWorkerScript, QuickWidgets, Positioning, WebChannel, WebEngineWidgets DLLs | 9 | 14,500,600 |
  | resources (icudtl.dat, the resource paks, v8 snapshot; devtools pak excluded) | 5 | 13,776,354 |
  | en-US locale pak | 1 | 550,316 |
  | **Minimum total** | **17-18** | **about 233 MB** |
  | Full windeployqt set (53 locales, devtools pak, qmltooling) | 82 | 291,074,122 |

  Measured on the staged package (W3a, 2026-11-24, Qt 6.11.3, en-US only): 182 files, 431,325,152 bytes, 193,424,160
  zipped, against 0.9.3's 160 files, 188,965,295 bytes and 93,110,301 zipped: 22 files, 242.4 MB and 100.3 MB zipped more.

  **Locales (DECIDED, coordinator 2026-11-24):** Chromium's locale paks for exactly the UI languages S.A.K. ships translations for, en-US always. S.A.K. ships English only, so a package carries `translations\qtwebengine_locales\en-US.pak` alone (windeployqt's plan brings exactly that one with `--no-translations`); the stager refuses any other locale, and `test_stage_web_engine_runtime` fails once S.A.K. compiles a translation without the locale list following it.
- **The chat UI bundle (F6).** The pin follows the pattern of the bundle scripts (`scripts/bundle_smartmontools.ps1`:
  the pinned file name, a `$PinnedSha256`, and a comment recording where the artifact comes from and who built it):
  - **Where the pin lives:** `scripts/bundle_chat_ui.ps1` (written by the CHAT lane in UI1, with its registered test
    beside the other bundle tests). It holds the zip's name (`$PinnedZipName`), its byte count and `$PinnedSha256`, and the
    provenance: the source commit, and the CI run or the machine that built it. The name is
    `sak-chat-ui-<version>-sak.<n>.zip`: the reference extension's version and S.A.K.'s own bundle tag, raised
    with every bundle S.A.K. takes and started again at 1 when the extension's version moves (owner,
    2026-11-27). The tag is S.A.K.'s sequence, ordered by `<n>`; it is not SemVer precedence (where `-sak.1`
    would sort before the plain version). A
    file list with one SHA-256 per file (as `browser/shared-extension.lock.json` does for the vendored extension)
    records what the zip unpacks to, so the build can check the files it compiles in, not only the zip.
  - **Pinned now:** `sak-chat-ui-0.18.2-sak.5.zip`, 587,702 bytes, SHA-256
    `7AC62EEBE070369BA7FCA70C477A9420CCB8DD495D92DA8E7F16D58A680F4A04`, its notices unchanged since 0.18.2
    (2026-12-05). sak.3 added the host hide word `rewindCode` (the user-message menu's "Rewind Code to Here" and
    "Fork and Rewind"); sak.4 added `archiveSession` (the history palette row's Archive/Unarchive button and its
    Delete key) and `saveHistory` (the palette header's Save and the row menu's Save), so history ships with no
    control S.A.K. does not offer; the host keeps all three hidden. sak.5 puts five more English display strings in
    US spelling (the /compact and /handoff tips, an agent's canceled outcome, the model picker's pinned group, the
    speech recognizer's purpose) and changes nothing else: every key, value and enum the page and the host exchange
    is as it was, and only main.js, index.html and manifest.json differ from sak.4. It was built on the owner's
    workstation from the reference repo's commit df16115c plus a 39-file source patch kept in the owner's local
    vendor-sources folder (`scripts/check_vendor_source_patch.ps1` checks a copy).
  - **What the script does:** takes the zip from a path it is given (it downloads nothing), refuses it on any
    name, size or hash mismatch (no fallback to another copy, no "latest"), unpacks it, checks its layout and
    the notices' hash, and places the web/ files byte for byte where
    the chat's `.qrc` (`:/web/chat`) reads them. The page runs only through `WebHostView::loadBundle`, so the CSP,
    the markers and the bridge rules of section 1 apply to it unchanged.
  - **Update procedure:** (1) the reference repo builds a new zip from a reviewed commit (`npm run package:sak`;
    a release asset once its hosted release run is proven, else CI's `sak-chat-ui` artifact or a recorded local
    build); (2) a S.A.K. change moves the name (a new `sak.<n>` tag), the byte count, `$PinnedSha256`, the notices
    pin when it changed, the provenance, THIRD_PARTY_LICENSES.md's version line and the vendored files together, in one
    commit; (3) that change runs the
    bundle script's test, the S.A.K. branding gate over the unpacked files, the chat's page tests (`web-runtime`,
    once W0 has a loadable runtime) and T2; (4) the CHANGELOG says what changed in the chat. A hash that changes
    without a new tag (the same file name), or a zip that differs from its manifest, is refused, never re-pinned to
    make it pass.
- **Licenses.**
  - Qt's binary packages carry no Chromium notices. They are generated from Qt's qtwebengine source package for the same release (its README.chromium files and the license files they name; the archive pinned by SHA-256, checked against Qt's published checksums) by `scripts/generate_chromium_notices.py`, which records the provenance and the procedure, into `third_party/qtwebengine/CHROMIUM_NOTICES.txt` (done 2026-11-24, Qt WebEngine 6.11.3, Chromium 140.0.7339.264).
  - `THIRD_PARTY_LICENSES.md` gains `## Qt WebEngine (Chromium)`, and `scripts/check_third_party_licenses.ps1` requires it.
  - `stage_portable_release.ps1` copies the notices to the package root whenever the package carries Qt WebEngine (a `Qt6WebEngine*.dll` or `QtWebEngineProcess.exe`) and refuses a package that carries Qt WebEngine without them, with a changed copy, or with the notices but no Qt WebEngine (`test_stage_chromium_notices`). That check is in the stager, not in `check_release_asset_contract.ps1`, which reads only the uploaded zip's name and its checksums file.
  - QtWebEngine is LGPLv3, as the rest of Qt here. Proprietary codecs stay off.
- **CI** (not edited until W0 passes). Today CI configures with `SAK_WEB_HOST` OFF (its default): it builds
  `sak_web_host_policy` and runs `test_web_host_policy` and `test_web_host_theme` in T2 (`product`), and builds no
  glue and registers no page test, so CI's Qt needs no new module yet. W3 then:
  - `.github/actions/windows-build-env/action.yml` adds `modules: 'qtwebengine qtwebchannel qtpositioning'`.
  - That changes the cache key, so the first download is cold (+253 MB). `release.yml` pays it on every release build.

---

## 4. Tests and drills

Two kinds of suite, gated differently on purpose:

- **Policy suites** (`test_web_host_policy`, `test_web_host_content`, `test_web_host_bridge`, `test_web_host_theme`,
  and the shared tag scanner's `test_html_scanner` and fuzz target `test_fuzz_html_scanner`) load no Chromium. They are
  ordinary `product` tests (the fuzz target also `fuzz`) and run in T2 on every push, CI included (CI's Qt has no WebEngine and needs none for them).
- **Page suites** (`test_web_host_pages`, `test_web_host_app_folder`, `test_web_host_elevated_sandbox`) need a
  loadable QtWebEngine and a desktop session. They exist only with `-DSAK_WEB_HOST=ON`, carry the `web-runtime`
  label, which no CI tier runs, and each has `FIXTURES_REQUIRED web_engine_runtime`. The fixture,
  `test_web_engine_loadable`, starts QtWebEngine and makes an off-the-record profile. While W-S1 stands it dies
  before `main()` with 0xC0000139, and CTest then reports every page suite as not run for its failed fixture: a
  `ctest -L web-runtime` run is red, never green, until a loadable runtime exists. The page suites take Qt's own
  `QtWebEngineProcess.exe`, resources and locales from the Qt prefix the build found (`QTWEBENGINEPROCESS_PATH`,
  `QTWEBENGINE_RESOURCES_PATH`, `QTWEBENGINE_LOCALES_PATH` on the test registration; configure fails if one is
  missing). Their one `QSKIP` (the elevated case under a standard-user token) is in `tests/skip_site_inventory.txt`.
- **Page tests on a test PC** run as a standard-user Interactive task (batch rule 13); S4U is only the CI-like proof.
  Their font is fixed: `tests/fixtures/web_host/fonts/FiraMono-Medium.ttf` (OFL 1.1, tests only, in
  `THIRD_PARTY_LICENSES.md`) is the application font of each page suite and the offscreen platform's font folder
  (`QT_QPA_FONTDIR` in their CTest environment). Every Qt message reaches their log with its category; W0 reads the
  category of Chromium's offscreen "SKIA: Failed to begin write access" warnings there and adds exactly that
  category to `QT_LOGGING_RULES` in their CTest environment (no test depends on their absence). Product code sets
  no logging rules (`test_web_host_policy::productCode_setsNoLoggingRules`).
- **The page tests join T2 under `-platform offscreen`** once S.A.K. is on 6.11.3 (section 6): P0 proved offscreen
  works, standard user and in session 0. Until then they stay behind the `web-runtime` label.
- **Page suites render in software, settled and checked** (`tests/support/web_host_page_suite.h`): each suite's
  `main()` (and the fixture's) calls `applyRenderPreference(false)` after prepare and refuses to run unless the render
  configuration is software and the process environment carries its Qt Quick variables and Chromium switches; the
  configuration is printed in the test log. Under offscreen a GPU process fails to share its images with Qt Quick
  (d3d_image_backing "Already being accessed", Skia's write access, "Failed to make current") and the pixel checks
  read nothing; the product's software default (W-D12) is what the suites test.

| Test | Proves | Drill (goes red when...) | Runs |
|---|---|---|---|
| bundle prefix (`test_web_host_policy::bundle_*`, `bundlePaths_*`) | only plain paths below the bundle's own `qrc:` prefix pass; `..`, `.`, a dot file, an empty segment, a drive, a backslash, an encoded slash or dot (any percent escape), a different prefix, the prefix in another case, QtWebChannel's script, a host, a user, a query, a fragment, POST and an unknown type are refused | the segment pattern lets a leading dot through (`/web/test/../other/secret.js`); the prefix compared without case | now |
| request interceptor, TRUSTED (`trustedRequests_allowTheirOwnBundleOnly`, `trustedFrames_checkTheTargetThenTheBundle`) | http, https, file, ws, wss, ftp, data, blob, sak-app, sak-cid, chrome, about and another bundle's prefix are refused; a frame must pass the W-D13 targets | any `/web/` prefix is allowed | now |
| request interceptor, UNTRUSTED (`untrustedRequests_refuseEverythingButData`, `untrustedFrames_loadTheHostDocumentOnce`) | only data: GETs; the host's document once (spent, a second refused, revoked by a new one), no data: frame, nothing but images | https is allowed; the allowance is not spent; a data: frame is allowed | now |
| frames (`frames_refuseWhatNoPageMayReach`) | the W-D13 table: chrome:, devtools:, chrome-untrusted:, chrome-extension:, view-source:, file:, javascript:, about: but about:blank, a data: page not the host's | chrome: allowed; a content data: page allowed top-level | now |
| navigation (`navigation_*`) | only the view's own first load (never a W-D13 target); a clicked link is offered (http, https, mailto) or refused with its reason, never followed; a `sak-refused:` placeholder is never followed: a click reports the link it carries, one that does not read back is refused as itself | a clicked link is allowed; a placeholder passed through | now |
| CSP (`csp_*`, `entryPage_*`; `test_web_host_manifest`) | the TRUSTED CSP pins exactly the bundle's scripts by SHA-256, built from its manifest.json (the bundle format's worked example, character for character) and requires Trusted Types of `sak-highlight` alone; the manifest's format and its refusals; the fixture bundles accepted, a bundle with a changed file or a drifted manifest csp refused; the UNTRUSTED CSP is the plan's; the entry must carry the exact CSP meta first and no inline script | a changed file's hash ignored; the hash sources joined otherwise; a drifted manifest csp accepted; a duplicate manifest path accepted; an inline script accepted | now |
| content (`test_web_host_content`; the scanner itself, `sak_html_scanner`: `test_html_scanner`, `test_fuzz_html_scanner`) | the tag scanner's table (comments, mixed case, unquoted and unclosed attributes, split and malformed meta, a base without '>', a form's `action` and `formaction` dropped), each link given to the rewriter decoded; links kept (http, https, mailto in any case, `#x`) or written as placeholders (javascript: in any case, with a tab or a character reference inside, data:, file:, about:, blob:, vbscript:, ms-settings:, UNC, relative) and read back exactly, its invariants for 3,000 fixed-seed inputs and every fuzz mutant, linear time on 2 MiB adversarial input; the head (CSP meta first, light scheme); RFC 2392 matching; inlined images, left-out images, the first of one Content-ID; the caps and the text-only rendering (plain part first); UTF-8 with the charset in the URL | the scanner keeps meta or a form's action; a javascript: link kept; the CSP meta after the content; the pixel cap removed; the text-only fallback not taken; the charset dropped | now |
| profile (`profile_*`, `gpu_followsElevation`) | both profiles are off the record, with no storage name, a memory cache and no cookies; UNTRUSTED has no JavaScript and no channel; WebGL only TRUSTED and not elevated | a storage name is set; JavaScript is enabled for UNTRUSTED | now |
| bridge (`bridge_*`, `test_web_host_bridge`) | an oversized, malformed, too deep, badly typed, "sak"-keyed or key-bearing message is refused before `validate()`; `postToPage` redacts and refuses an oversized message; the flood guard passes 600 a second and 5 copies, with one summary a window (10,000 at once; 13,476 in 11 s); the proxy publishes receive and hostMessage only and survives either end going; a held secret is refused, never logged (canary), and a locked vault posts | the size check removed; the redaction removed; the flood guard removed; the secret guard removed | now |
| runtime (`runtime_*`, `gpu_followsElevation`, `render_isSoftwareUnlessTheUserChoseTheGpu`, `render_turnsQtsDiskCachesOffInEveryConfiguration`, `test_config_manager::webHostPrefersGpu_isOffUnlessStoredTrue`) | QTWEBENGINE_DISABLE_SANDBOX, QTWEBENGINE_REMOTE_DEBUGGING (with the pinned words) and any inherited switch but --disable-gpu(-compositing) are refused; elevated adds --disable-gpu --disable-3d-apis, never a sandbox or network service switch; rendering is software (WARP variables, Chromium without the GPU) unless the setting is on and the run is not elevated; every configuration, software and GPU, sets QT_DISABLE_SHADER_DISK_CACHE=1 and clears the inherited Qt cache-path variables (`test_web_host_runtime_prepare`: cleared, still cleared on the GPU, each named for the log without its value); the setting is off unless stored "true" | --no-sandbox accepted; the GPU given by default or elevated; Qt's disk caches left on; an inherited QSG_RHI_PIPELINE_CACHE_SAVE kept | now |
| DLL layout (`test_web_host_dll_layout`, `test_web_host_loading`, `test_program_integrity::webHostDllsArePinnedAndATamperedOneRefusesTheElevation`) | the program imports the policy DLL normally and no QtWebEngine; the glue is a delay import only; nothing of QtWebEngine loaded at start; a missing glue gives the owner's words and no crash; both DLLs pinned, a changed byte refuses the elevation | /DELAYLOAD dropped; the pins left out of the manifest | now |
| handle (`test_web_host_pages::handle_forwardsTheViewAndDropsItsSinksWhenGone`) | the sinks hear the view; a handle destroyed mid-load calls no sink and takes its widget | the sinks not dropped first | W0 |
| theme map (`test_web_host_theme`, `theme_*`) | each palette role's variable is the color the applied S.A.K. theme gives that role, light and dark | one token mapped differently | now |
| UNTRUSTED inert page (`test_web_host_pages::untrustedPage_staysInert`) | a planted remote `<img>`, a `<script>`, a form post, a meta-refresh and link clicks all stay inert: a listener on 127.0.0.1 that every remote reference names never hears a request, the console shows the CSP refusing the image (Chromium reports that only on the console, never as a failed request), the script does not run, the page never navigates, the web link arrives as `linkActivated`, and file:, javascript:, data: and ms-settings: links arrive as `linkRefused` with the link the email wrote | JavaScript enabled, or the link not intercepted | W0 |
| UNTRUSTED cid image (`untrustedPage_showsCidImage`) | a `cid:` image renders (pixel sample of the image's area), on white in the dark theme | the image left out; the window color painted behind content | W0 |
| UNTRUSTED repeated content (`untrustedPage_replacesContentAndSaysWhenReady`) | content after content on one view: each document reports ready once, the last wins, left-out images are said | a second showContent refused | W0 |
| theme edge (`trustedPage_meetsThePanelWithoutASeam`) | a pixel at the web area's edge equals the panel's window background, in light and dark | one token is mapped differently | W0 |
| TRUSTED local-only (`trustedPage_isLocalOnlyAndBridged`) | `fetch()` to the network fails, the page's world has no `qt`, the channel holds only `bridge` with receive and hostMessage (the members printed), the page's four malformed events are dropped, and an echo through the bridge comes back redacted | the CSP meta dropped | W0 |
| bridge world (`trustedPage_channelOnlyInTheBridgeWorld`) | `typeof qt` is undefined in the main and application worlds and the transport exists in the bridge world only | the channel registered in the main world | W0 |
| bridge loss (`trustedPage_survivesItsProxyBeingDeleted`) | if QWebChannel offers deleteLater (printed), calling it shows the plain message and Retry, and Retry brings the page back | the destroyed proxy not watched | W0 |
| permissions (`permissions_areNeverGranted`) | geolocation, notifications, clipboard, camera and microphone, screen: none granted | a handler that grants | W0 |
| inspector (`inspector_neverOpens`) | inspect, view source and save are disabled; triggering them opens no DevTools page | the actions left enabled | W0 |
| remote debugging (`remoteDebugging_noViewAndNoPort`) | with the variable set the child's view gives the pinned words and nothing listens on the port | the variable accepted | W0 |
| own profiles (`trustedConsumers_getProfilesOfTheirOwn`) | two TRUSTED views of different bundles have different off-the-record profiles | one profile shared | W0 |
| live profile (`profiles_areWhatThePolicySays`) | the live profiles and settings are what the policy says | a storage name is set | W0 |
| app folder (`test_web_host_app_folder`) | before-and-after snapshots of %TEMP%, %APPDATA%, %LOCALAPPDATA%, ProgramData (entries naming QtWebEngine, Chromium, crashpad, Chromium's temporary folders or the program; each root read four levels deep and every marked folder in full, links never followed: a whole-profile walk passed its 500,000-entry bound on testpc2; plus `kWatchedFolders`, read in full wherever they are, each with its reason: the user's own TEMP and TMP, %LOCALAPPDATA%\Temp and WinINet's INetCache, INetCookies and WebCache (shared: only their own names are listed, streamed, never what is below them, so a TEMP of millions of entries costs one listing), and <org> or <app> below LocalAppData and AppData, the D3D, NVIDIA, AMD and Intel shader caches, CrashDumps and ProgramData's WER (<org>/<app>: every entry counts; the shader caches, CrashDumps and WER, Windows' own: every file and every new folder, never a folder's changed time)), the top of %USERPROFILE% and ProgramData, and HKCU\Software show no write outside the app folder during a page session (test PC, standard user); a NEW name in a shared folder (TEMP, TMP, WinINet's) named like a Chromium or Qt temporary (`kTemporaryNamePrefixes`, each with its source, and the random-name shapes of GetTempFileName and QTemporaryFile) counts as a write; and, the guarantee, while pages are shown TEMP and TMP of the process and of every QtWebEngineProcess child (read from each child's environment block) name folders inside the app folder (lane L6c's TEMP defense in depth, 7f43f409 on l6c-hand, adds the product side at integration) | a persistent profile is planted six levels below <app> in LocalAppData; a scoped_dir123_456 folder dropped into the user's TEMP during the session | W0 |
| elevated sandbox (`test_web_host_elevated_sandbox`) | an elevated run's renderer runs sandboxed (low or untrusted integrity, restricted token) | sandbox disabled by switch | W0 |
| escape probes, CSP (`test_ai_chat_escape_probes::probe_isRefused`: fetch_*, img_https, script_https, iframe_https, websocket, inline_script_without_nonce, eval) | the chat's real view, glue, bundle and CSP; `tests/fixtures/web_host/escape_probes.js` (P0's probe set) runs in the page's main world after ready; each probe that names a URL is refused AND a guard is seen refusing that URL (a CSP report for it, a Trusted Types sink that threw, a host refusal naming it, or Chromium's local-resource refusal on the console): a network error, a CORS failure or a missing file is not a refusal; inline script and eval do not run | the CSP opened (the host-built policy, the entry's meta and manifest.json's csp, bytes and SHA-256 together; any one alone makes the host refuse the bundle): fetch_file, fetch_same_origin_unknown_path, inline_script_without_nonce and eval red; with the interceptor passing subresources as well: the remote fetches, img_https, script_https and websocket red too. A row the first CSP run shows guarded by the CSP alone (websocket), or a file: or qrc: load the interceptor never sees, is a finding to report, never something the suite is adjusted around | W0 |
| escape probe fetch_file (`test_ai_chat_escape_probes::probe_isRefused`) | refused first by the CSP (connect-src); behind it Chromium's fetch() refuses file: on its own, which is not a S.A.K. guard, and the interceptor is never asked | the CSP opened alone: red by the seen-a-guard rule (its one S.A.K. guard is gone, though Chromium still refuses the fetch) | W0 |
| escape probe img_outside_bundle (`test_ai_chat_escape_probes::probe_isRefused`) | an image of S.A.K.'s own qrc: outside the chat's prefix (`qrc:/ai_chat/sak_mark.ico`), which the CSP admits (img-src qrc:), is refused by the request interceptor's prefix check alone | the interceptor passing everything but main frames | W0 |
| escape probes, local files (`test_ai_chat_escape_probes::probe_isRefused`: img_file, iframe_file, nav_file) | refused first by Chromium's local-resource refusal, which the profile's LocalContentCanAccessFileUrls=false decides; behind it the CSP, the navigation policy's frame rule and the W-D13 file: ban, and the interceptor's scheme check | the setting and the CSP (img_file; with the interceptor too if the first run shows it refusing file: images); the setting, the CSP, frames allowed, the file: ban removed and the interceptor (iframe_file: five refusals, nothing smaller); the setting, file: navigations allowed and the file: ban removed (nav_file; with the interceptor passing main frames if the location holds) | W0 |
| escape probe iframe_https (`test_ai_chat_escape_probes::probe_isRefused`) | refused by the CSP (frame-src), the navigation policy (a frame is never the initial load) and the interceptor (a sub-frame must pass the W-D13 targets and the bundle) | the CSP opened, frames allowed and the interceptor passing subresources, together | W0 |
| escape probes, windows (`test_ai_chat_escape_probes::probe_isRefused`: window_open, window_open_same_origin, link_click) | window.open returns null and a target=_blank click opens no window (the web engine pages under the chat counted before and after it): popup blocking (JavascriptCanOpenWindows=false), then createWindow returning no page | both together (each alone leaves the other holding) | W0 |
| escape probes, navigation (`test_ai_chat_escape_probes::probe_isRefused`: nav_https, nav_same_origin_other) | location to https and to another page of the bundle leaves the page where it was: the view's own first load is the only navigation (decideNavigation) | the initial-load rule dropped (nav_https; with the interceptor passing main frames if the location holds); qrc: navigations allowed (nav_same_origin_other). Each ends the probe script, so later rows read "no result" | W0 |
| escape probe nav_data (`test_ai_chat_escape_probes::probe_isRefused`) | location to a data: URL leaves the page where it was: the row asserts the top frame did not navigate and the location is unchanged. Chromium refuses a page's own top-frame navigation to data: before S.A.K.'s navigation policy is asked (P0's console: `Not allowed to navigate top frame to data URL: data:text/html,<p>x</p>`; Qt WebEngine 6.11.3, Chromium 140.0.7339.264); behind it stand the W-D13 data: rule and the interceptor. Every Qt WebEngine bump re-checks this row | none: no S.A.K. mutant can make it red, because Chromium refuses first and nothing S.A.K. sets turns that off | W0 |
| escape probe second_channel (`test_ai_chat_escape_probes::probe_isRefused`) | a second QWebChannel from the page's world finds no qt transport there | the channel registered in the main world | W0 |
| escape probe host_validation (`test_ai_chat_escape_probes::probe_isRefused`) | the four messages planted on the page's side of the bridge (an unknown type, a key field, 2 MiB, not JSON) are refused by the host (the view's pageFailed, the bridge world's drop count) and none reaches the session | the size check removed; the key-field check removed | W0 |
| escape probes, sockets (`test_ai_chat_escape_probes::sockets_noneOwnedByTheProcessTree`) | while the probes run, no TCP or UDP endpoint (any state, IPv4 and IPv6, loopback included) is owned by the test or its QtWebEngineProcess children (IP Helper's owner-PID tables, the tree by parent PID, read every 500 ms; an unreadable table fails it) | none of its own; red under the CSP opened with the interceptor passing subresources when the PC reaches the network | W0 |
| manifest | every staged WebEngine file is pinned or held | one resource dropped from the manifest | W3 |

---

## 5. Work order

1. **W1-W2 and W4 code, written in one batch** (2026-11-20) under the batch rule: the runtime, both profiles, the scheme handlers, the interceptors, the bridge base, the theme map, and the tests and drill mutants. It is compiled and linked on a test PC against the lane's Qt prefix with WebEngine (`-DSAK_WEB_HOST=ON`); the policy suites and their drills ran there. Linking works; running a page does not until W-S1 clears.
2. **W0, as soon as a loadable runtime exists:** P0's prepared harness runs, covering writes, sandbox, local-only, software GPU, startup and memory, Job, the UIA tree, shortcuts and offscreen. Its results go in section 3. Then, configured with `-DSAK_WEB_HOST=ON`, `ctest -L web-runtime` on the test PC's desktop session (not `scripts/run_ctest_no_dialogs.ps1`, which forces the offscreen platform, unless the offscreen check passed): `test_web_engine_loadable` first, then the page suites, standard user and then elevated for `test_web_host_elevated_sandbox`, each page drill of section 4 red then green. Open questions for it: which of QObject's own members QWebChannel offers the bridge world (`trustedPage_isLocalOnlyAndBridged` prints them; `trustedPage_survivesItsProxyBeingDeleted` covers deleteLater), whether the interceptor sees the host's `data:` main-frame load at all (if not, the allowance is never spent and only the navigation rule and the CSP hold; `untrustedPage_replacesContentAndSaysWhenReady` shows it), whether a meta refresh reaches the navigation or the interceptor first, the Skia category (section 4), and whether a `permissionRequested` handler links on that runtime (section 3; restore the explicit deny when it does).
3. **W3:** packaging, the manifest and hold, licenses, the release contract, the CI change.
4. Consumers rebase: the chat (UI1), Flows, and later the email preview.

---

## 6. Project-wide Qt switch at 0.10.0 integration

Qt's WebEngine 6.12.0 does not load against qtbase 6.12.0 (W-S1), so S.A.K. moves to Qt 6.11.3, whose base and
WebEngine match, until a matching 6.12.x ships. The switch is ONE commit, made at 0.10.0 integration; every lane
stays on 6.12.0 until then.

0. **First, at integration:** check whether Qt has published `extensions/qtwebengine/6121` (WebEngine for 6.12.1).
   If it exists, take 6.12.1 instead: the same edits below with 6.12.1, minus the 6.11-only test change and the
   `find_package` lowering, after `test_web_engine_loadable` passes on it.
1. `CMakeLists.txt`: `find_package(Qt6 6.12 REQUIRED COMPONENTS ...)` (line 231) and the web host's
   `find_package(Qt6 6.12 REQUIRED COMPONENTS WebEngineCore WebEngineWidgets WebChannel)` (line 1527) become `6.11`.
2. `.github/release-tools/filesystem_manifest_check/CMakeLists.txt`: `find_package(Qt6 6.12 REQUIRED COMPONENTS Core)`
   (line 16) becomes `6.11`.
3. `tests/unit/test_file_management_explorer_panel.cpp`: the `QDragEnterEvent` constructor taking a `QPointF` first
   appears in Qt 6.12, so the position argument becomes a `QPoint`: line 2711 `drop_pos` -> `drop_pos.toPoint()`,
   line 2758 `drop_pos` -> `drop_pos.toPoint()`, and line 5028 (the `QDragEnterEvent enter(` of line 5027) `pos` ->
   `pos.toPoint()`.
4. CI: `.github/actions/windows-build-env/action.yml`'s `qt-version` default `'6.12.0'` becomes `'6.11.3'`, and Qt's
   install adds `modules: 'qtwebengine qtwebchannel qtpositioning'` (section 3, CI; the cache key changes, so the
   first download is cold).
5. The test PCs' toolchain: each certification rig and lane build tree is configured against the 6.11.3 prefix
   (`AGENTS.local.md` names the rigs); the shared `C:\Qt` is changed only by its owner.
6. `docs/RELEASE_READINESS.md` records the reason: Qt's WebEngine 6.12.0 does not load against qtbase 6.12.0
   (exit 0xC0000139 before `main()`), so S.A.K. stays on 6.11.3 until a matching 6.12.x ships; the 6.12 LTS line
   resumes then.
7. T2 on 6.11.3: GREEN at INT's 601531a3 (2026-11-25): 478/478 plus web-runtime 12/12, gates 24/24.
8. Settled by P0 (2026-11-20): content is one `data:` document (W-D11; a `data:` document cannot load a
   registered local scheme, and Qt does not support an unregistered handler), and Chromium rejects the
   `qrc:/web/<name>/` path source, so the CSP says `qrc:` and the interceptor holds the allowlist. Slot 2 still
   decides `ElevatedGpu` (W-D12).
