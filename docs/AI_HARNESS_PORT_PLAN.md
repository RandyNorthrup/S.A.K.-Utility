# AI harness port and chat UI (0.10.0)

Status: LIVING PLAN for lane CHAT. The new chat is a 0.10.0 must-ship that replaces today's AI panel entirely
(owner release plan, 2026-11-19: 0.10.0 carries L4, this port, Flows, the UI overhaul and the burn-down; v0.9.4
is a small safety patch). Started 2026-11-19 from a read-only design
study. Branch `v095-chat`, from `v094-integration` at f9e55649. It is rebased onto the
generic web host branch `v094-webengine` (docs/WEB_HOST_PLAN.md there) and onto the 0.10.0 integration line. Update this file in place: the decision table in section 0 and the phase status in
section 0.2 are the truth for this lane, and `git log` is the truth for what landed.

Path conventions:
- Paths are S.A.K. paths.
- `PANEL` = `src/gui/ai_assistant_panel.cpp`, 14,076 lines at f9e55649.
- `PANEL.h` = `include/sak/ai_assistant_panel.h`, 1,317 lines.
- "The reference harness" is the owner's own agent harness and chat UI, which this work ports. Its
  module-by-module source map is kept outside this repository, by owner rule (D-C14).
- "The chat UI bundle" is the reference harness's web UI, built with an S.A.K. host profile (phase
  M1) and vendored here.

Scope (owner, 2026-11-19):
- Port all of the reference harness and its chat, except the multi-device, fleet, team and remote
  parts.
- The chat UI is 1:1 with the reference, animations included.
- The rest of S.A.K. stays on Qt Widgets.

---

## 0. Decisions

### 0.1 Decision table

These are owner rulings unless a row says otherwise. They are final; do not re-ask them.

| # | Decision | Date | Where it lands |
|---|---|---|---|
| D-C1 | **The harness is ported to C++,** module for module. Embedding Node or a JS engine is rejected. It would mean a second, unsigned, elevated runtime, a second copy of L4c's provider work, and a process boundary in front of every S.A.K. tool. | study, 2026-11-19 | 2, 4 |
| D-C2 | **Chat UI option A.** The chat UI bundle runs in a `QWebEngineView` with `QWebChannel`, inside the existing Widgets panel. The owner accepts the size ("big-name tools are larger, with bloat"). QML in a `QQuickWidget` (option B) is the fallback only if P0 fails a hard requirement, and the coordinator is told before any switch. | owner, 2026-11-19 | 3, P0, UI1 |
| D-C3 | **Port everything except multi-device, fleet, team and remote.** That covers the loop, steering and the queue, the "every call gets an output" invariant, the tool scheduler, the repeat guard, streaming, the permission and approval engine as one service, observation packing and recall, the context meter, **auto-compaction**, sessions (resume, fork, rewind), question cards, todos, the palette and `web_fetch`. Performance, compaction, speed and efficiency behavior comes over as the reference has it. | owner, 2026-11-19 | 2 |
| D-C4 | **The Skip list is approved:** memory, hooks, plugins, goals and schedules, the checkpoint store, the auto-reviewer, best-of-N, verification, code intelligence, loading workspace instruction files, and the ACP and headless front ends. | owner, 2026-11-19 | 2 |
| D-C5 | **Caps follow the reference** wherever S.A.K.'s are smaller, unless an S.A.K. safety rule needs the smaller value. Section 0.3 lists each cap and what was kept. | owner, 2026-11-19 | 0.3 |
| D-C6 | **Unattended asks two things, both up front: one danger confirmation and one restore-point question per session.** There are no per-step prompts and at most one UAC prompt. **Catastrophic steps are refused** in Unattended: a tool error plus a one-line notice, with no prompt, and the command never reaches the broker. L4c implements this for v0.9.4 as `sak::ai::UnattendedSession`. This lane's approval service absorbs it without changing its behavior. | owner, 2026-11-19 | H2, 8 |
| D-C7 | **Assisted asks before every command.** No "always" choice is offered for commands. | owner | H2 |
| D-C8 | **API keys live only in L4c's vault,** `data/credentials/model_vault.sakvault` on the drive. The passphrase is optional and off by default. Nothing is stored on the PC (L4c D15). The chat UI never sees a key. | owner, 2026-11-19 | 4.2 |
| D-C9 | **Temp and cache files stay inside the app folder.** That includes QtWebEngine's profile, HTTP cache, GPU and shader cache, crash dumps and local storage. Each is either under the app's data directory, or off the record and in memory. P0 proves this with before-and-after snapshots. | owner, 2026-11-19 | P0, 3.3 |
| D-C10 | **The new chat ships in 0.10.0** and replaces today's AI panel entirely. (First ruled "v0.9.5, not v0.9.4"; the owner's release plan of 2026-11-19 moved it.) The branch name `v095-chat` stays. | owner, 2026-11-19 | -- |
| D-C11 | **Panel status goes to the main window's status bar.** While a panel is active, its status is shown in the main window status bar through the shared mechanism lane L13 is building in `main_window`. No panel draws its own status bar or strip. The chat routes its persistent status row there: run state, context-meter text, cost, and key or provider state. The chat UI keeps only its in-transcript status word and heartbeat animation. The host profile removes the bundle's own composer status and cost strip. | owner, 2026-11-19 | 5, UI1 |
| D-C12 | **S.A.K. branding only** (owner's correction, 2026-11-19; it replaces a broader first version of this rule). S.A.K. never names or brands itself after the reference harness product. That rules out its product name, its repository name, and citations of its source paths, in shipped files, in the UI, and in this public repository. In the chat UI, the host profile replaces the harness product's name, logo and brand assets with S.A.K.'s; hiding them is not enough. **Meta's models and agents are also named Muse, and the harness is built around them.** Every Meta Muse model or agent label, model id, API term, model-specific behavior, fixture and vendor doc stays exactly as it is. A string whose meaning is unclear is kept and listed for the coordinator, never stripped. | owner, 2026-11-19 | 5, M1, UI1 |
| D-C13 | **The branding gate matches only the harness product's name,** never the bare model-family word. It matches the product's repository name in its hyphenated, spaced and run-together forms, case-insensitively, plus citations of that repository's paths. The exact patterns live only in the gate script. This plan does not spell them, because the rule keeps the name out of this repository. It scans the packaged output, including inside the chat UI bundle and every shipped prompt and template file, and fails on a hit. The bundle's release build carries no source maps and no comments naming the harness product. Nothing on the wire names it: User-Agent, app-attribution headers, OAuth and device-code client names, MCP `clientInfo`, telemetry. L4c owns the gate script (v0.9.4); UI1 extends it to the bundle and adds the drill. | owner, 2026-11-19 | UI1, 7 |
| D-C14 | **The repository uses neutral wording for the harness.** Class, file and namespace names, comments, docs, this plan and commit messages say "the harness" or "the chat UI bundle". The map from S.A.K. modules to their reference sources lives in the gitignored `AGENTS.local.md` or in the lane's scratch notes. | owner, 2026-11-19 | all |
| D-C19 | **No agent or role concept.** Owner: "we will not be using multi-agent orchestration across devices, and we will not have a default agent or agents or roles." Not ported: a default agent, custom agents, agent or role presets, persona pickers, per-role models, role-based routing, and any agent selector, nor the reference's agent and role registry. The host profile removes those surfaces. S.A.K.'s existing internal `delegate_subagent` tool (shipped in v0.9.3) stays as an internal tool with no roles and nothing a user can select. If keeping it would pull in role machinery, that is reported to the coordinator. | owner, 2026-11-19 | 2, 5 |
| D-C20 | **The selection chain is provider, then model, then reasoning effort, then thinking.** Each step depends on the one before it. (a) Provider: only providers with a credential in the vault, or keyless local ones such as Ollama. The TOP entry of the list is "+ Add provider...", which opens L4c's Accounts dialog (D-C24). (b) Model: from that provider's catalog and live list (L4c's picker seams). (c) Reasoning effort: shown only when the model supports it, with only its levels. (d) Thinking: shown only when the model supports it, as on/off or a budget, per its capability. Controls that are unavailable are hidden, not disabled. Changing the provider resets the model, and changing the model re-validates effort and thinking. The choices are remembered in the app folder's settings, never on the PC. A change made mid-run applies from the next turn, never silently mid-turn (fixes D10). L4c's capability data (`ai_model_capability`, the vendor catalog) is the only source; nothing is hard-coded. L4c's v0.9.4 picker follows the same chain. | owner, 2026-11-19 | 5, UI1, H4 |
| D-C21 | **Only the core single-session harness is ported:** the loop, events and items, approvals, the tool runner and scheduler, streaming, retries, compaction, recall, sessions and resume, question cards, todos, the palette and `web_fetch`. Nothing comes from team, devices, fleet, remote, runners and SSH, accounts, the estimator, the companion or relocate; agents and roles are out too (D-C19). In the chat UI bundle, those components are **excluded from the S.A.K. build**: their code, strings and assets are tree-shaken out, not just hidden. M1 records the bundle size before and after. Anything borderline (core, but entangled with team or device code) is listed with a proposal to cut it, not port it. | owner, 2026-11-19 | 2, 5, M1 |
| D-C22 | **S.A.K. chrome around the chat follows the UI standard** (`docs/UI_STANDARD.md`, lanes L13/L14). Panel-level actions and toggles sit right-aligned in the Log footer row, in the order [panel actions] [Back] [Next] [primary]. Panel status, counts and color legends go in the main window status bar. There is one outlined chevron style and one field height, rounded table headers and scrollbars, and no elevation banner. Browser Control's install and status (today a rail section) becomes a footer action plus status-bar text. The session picker never repeats labels: it shows "New chat" and titled chats. The chat UI bundle's own internal layout stays 1:1; these rules cover what S.A.K. renders natively. New form labels carry no trailing colon, and buttons read plain "Back", "Next" and "Skip". | owner, 2026-11-19 | UI1, H6 |
| D-C23 | **Seamless theme.** The host profile maps the chat UI's colors onto S.A.K.'s surface tokens: one window background, one card surface, one inset surface, plus hover and selection, exactly as `docs/UI_STANDARD.md` defines them, in both themes. The web area matches the panel around it, with the same background, no seam line, and a matching radius. The map is ONE generated or shared source (the web host's theme map, docs/WEB_HOST_PLAN.md W-D6), never hand-copied hex. A pixel sampled at the web area's edge equals the panel background, in both themes. | owner, 2026-11-19 | M1, UI1 |
| D-C24 | **An "Add" action beside a drop-down becomes the TOP entry of that drop-down.** For workflows: there is no separate Add button. Picking a workflow attaches it to the next message at once, shown as a removable chip. The top entry, "+ Add workflow...", opens an import or create flow that writes into the app folder's user workflow location. The provider list works the same way ("+ Add provider..."). | owner, 2026-11-19 | H5, UI1 |
| D-C25 | **The generic QtWebEngine host is its own branch,** `v094-webengine` (worktree `SAK-v094-webengine`), shared with Flows and the email preview. It owns packaging, the app-folder profile, the elevated sandbox, local-only pages and CSP, the bridge base, theme injection, licenses, the release contract and CI. It exposes `sak::WebHostView` with TRUSTED and UNTRUSTED profiles. UI1 builds the chat view on it; only chat-specific work stays on `v095-chat`. | coordinator, 2026-11-19 | UI1 |
| D-C26 | **Meta's "Muse Code" coding-harness subscription is never offered.** Meta's terms do not allow S.A.K. to use it (L4c's plan). The chat UI bundle's S.A.K. build excludes that backend entirely: picker, settings, actions, strings, docs link (M1, exclusion proof part "Muse Code backend"). The S.A.K. codec refuses any backend other than the model API. Meta's model names and ids stay where models are listed. | coordinator, 2026-11-20 | M1, H1 |
| D-C27 | **High-stakes approvals are native-only.** Script in the chat page can read and send bridge messages, so a web approval must never unlock danger. Starting Unattended, the restore-point question, every catastrophic step's confirmation in Assisted, and anything that leads to a UAC prompt are answered only by a host-owned native Qt dialog (`IAiNativeConfirmPresenter`; the real dialog lands in UI1, and L4c's Unattended start dialog becomes its Unattended-start handling when L4 merges). The chat may show a look-alike card; a web-channel answer to it is refused and logged, and with no native dialog the step is refused. Routine Assisted cards may be answered from the web card: each decision names one pending request's host-issued id and is accepted once; an unknown, settled or reused id is refused and logged. | coordinator, 2026-11-20 | H2, UI1 |
| D-C28 | **Workflows is a sub-tab of the AI panel,** not its own main-window tab. FLOWS2's b8 adds a Qt Widgets sub-tab row to the AI panel, "Chat" (today's content) and "Workflows" (FlowsPanel), behind a small seam, addPage(title, widget). UI1 replaces only the Chat page's insides with the web chat. The sub-tab row stays Qt Widgets, outside the web view, and is NOT duplicated inside the chat UI bundle. The main status bar is shared (D-C11): the AI status (run state and model) shows while the Chat page is active, and Workflows' status while its page is active. | owner, 2026-11-20 | UI1 |
| D-C29 | **Web views render in software by default** (owner, 2026-11-21). On Intel GPUs the driver writes its shader cache to the Windows user folder on every launch when the chat view uses the GPU; today's S.A.K. never does. So the chat, the Flows canvas and the email preview default to WARP plus Chromium software rendering, and nothing lands outside the app folder. A user setting, kept in the app folder's settings store, switches the CHAT to the GPU, with a plain note that the graphics driver then saves a cache file in the Windows user folder. Elevated runs keep the GPU off regardless. Measured cost of the default: idle 0 % with the composer unfocused, and about 4-6x the GPU path's CPU while a reply streams. The release checklist's Procmon check runs on the default and must show zero writes outside the app folder (docs/WEB_HOST_PLAN.md on `v094-webengine`). | owner, 2026-11-21 | UI1 |
| D-C30 | **Trusted bundles are pinned by hash.** script-src lists exactly the bundle files' SHA-256 values, generated from the bundle's manifest.json. The entry page's CSP meta must equal the host's builder output for that manifest, or the host refuses the page. The request interceptor stays as the second guard. A tampered file is refused (tested, drilled). | coordinator, 2026-11-21 | M1, UI1 |
| D-C31 | **The chat view is created after the first window paint.** S.A.K. opens on the AI tab, so UI1 shows a native placeholder with the shared busy indicator, then creates the web view on the next idle tick. If the restored tab is not the AI tab, creation stays fully lazy. The start-up median must match the WebEngine-off build within noise. (P0 measured +84 MB and +51 modules at start when the view was created at launch.) | coordinator, 2026-11-21 | UI1 |
| D-C32 | **The chat handshake order is fixed:** page hello, host-ready, ONE restoreState (the saved state or null), ONE uiTable (always; English carries no table), then ready, then init. Anything else in those positions is a contract error: one error state, nothing mounted. The bundle never answers a malformed message. The transport is string CustomEvents on `document` ('sak-to-host', 'sak-to-page') between the page and the host's private JavaScript world. | coordinator, 2026-11-20 | UI1 |
| D-C33 | **ask_user and flow questions are Routine; high-stakes decisions are approvals, never questions (D-C27 via the approval service).** A question card is answered from the web card, each card id accepts one decision, and an unknown, settled or reused id is refused. Nothing in a question unlocks a step that can erase data or leads to a UAC prompt: those are approvals, answered natively. | coordinator, 2026-11-25 | H5 |
| D-C34 | **Phase F: what the old AI Assistant panel keeps and drops.** The new chat keeps attachments, the Report and context notes. Dropped: the legacy session memory (`memory.md`; old chats' files stay on disk), the Details window (its health lines go to the log), and Up/Down prompt recall. `ai_transcript_view` is deleted once the new chat replaces it. | owner, 2026-11-27 | F |
| D-C18 | **The agent presents as S.A.K.'s AI assistant.** Where a ported prompt gives the assistant the harness product's identity, that identity becomes S.A.K.'s AI assistant. This applies to system-prompt identity lines, subagent names and descriptions, skill text, tool descriptions, compaction and summary prompts, palette entries and question-card copy. These texts are rewritten, not copied verbatim. Text about Meta's Muse models or agents is kept exactly, and a Meta model naming itself in its reply is never rewritten. Every ported prompt and text resource is audited. A test assembles the full system prompt for each mode and agent type and checks that it carries the S.A.K. assistant identity and not the harness product's. | owner, 2026-11-19 | H4, H5, H7 |
| D-C15 | **No attribution is needed for the reference harness:** the owner owns it. Third-party packages inside the chat UI bundle keep their notices under their own names (section 7). | owner, 2026-11-19 | 7 |
| D-C16 | **Commit locally only.** No pushes and no PRs. The coordinator decides when anything is pushed. | coordinator | -- |
| D-C17 | **Naming of phases.** The chat-view phase is **UI1**, so it does not collide with L4c's unattended fix "U1". | coordinator, 2026-11-19 | 6 |

### 0.2 Phase status

Update a row in the same commit that changes the phase's state.

| Phase | State | Evidence |
|---|---|---|
| Plan | This document | 436d1cf3, db774123, and later commits |
| P0 Web view spike | DONE: GO for option A on Qt 6.11.3 (owner chose 6.11.3 until a matching 6.12.x WebEngine ships). Proven: the sandbox when elevated and not, local-only (all escape probes refused with the isolated-world bridge), software rendering, Job containment, offscreen page tests, accessibility (2,828 elements, 0 issues), and the pin and hold of the WebEngine files. Size: +36 files, +249 MB unpacked, +111 MB zipped. Open items moved to UI1: deferred creation (D-C31), hash pins for the web DLLs, staging clean-up, shortcuts (not measurable on the shared console) | lane scratch report (not versioned) |
| M1 Host profile (reference repo, its own gates) | DONE, with two owner decisions open (0.4 F5, F6): a Qt WebChannel host bridge, a host profile, branding replaced, no agents, the selection chain, the status strip removed, excluded parts tree-shaken (each proven absent), the protocol exported as JSON Schema (protocol version 1), a sak build with a size budget (main.js 958 KiB, main.css 78 KiB, release zip 666 KiB, no source maps), and screenshot scenes in light, dark and reduced motion | reference repo, branch sak-host-profile, a175066e, ab90e845 and df16115c (plus the 0.18.2-sak.1 source patch, UI1) |
| H1 Conversation model and event schema | DONE: `AiAgentEvent` (23 kinds), `AiTranscriptItem`, `AiConversation` (fail-closed reducer), strict JSON codec, tests `test_ai_agent_event` and `test_ai_conversation`. Left out: schedulesChanged, goalChanged, approvalCaution (D-C4); elicitationRequested/Settled (S.A.K.'s MCP client has none); approvalUpdated, effortChanged, approvalModeChanged (only the reference's external CLI-protocol backend emits them); viewGap (UI-controller only). The schema check is in: the protocol's JSON Schema from the reference harness repo at 07c94bd1 is vendored as test data with its SHA-256 (tests/fixtures/ai_protocol_schema), and `test_ai_protocol_schema` checks every event and item kind the codec encodes against it; the 9 excluded kinds decode as known-but-excluded (`ExcludedType`), not unknown | this commit |
| H2 Approval service core | DONE: `AiPermissionEngine` (pure judge, fixed step order, S.A.K.'s three modes, Unattended per D-C6), `AiApprovalService` (async request/decide with re-judge, cancel/cancelAll settle once), high-stakes questions native-only (D-C27, 955e8394), `AiRestorePointService` (the restore point moved out of `PANEL`: async and blocking, a timeout never counts as created, one delivery per request). Built-in workflow provenance pinned by the shipped manifest hash (lifts only the indirection gate of a byte-for-byte pinned step). Start-Process, its aliases and Invoke-Item are indirection only when what they launch is computed; a literal launch stays a risky change. Drills PV-D1, PV-D2, H2-RP1, H2-RP2, SP-D1 to SP-D3. Persisting pending approvals through `AiHumanGateStore` is H6 | 19bb1594, 955e8394, this commit |
| License plan for QtWebEngine and the bundle | TEXTS LANDED: `THIRD_PARTY_LICENSES.md` has `## Qt WebEngine (Chromium)` (D-C25, on `v094-webengine`) and `## Chat UI bundle components` (UI1), and `scripts/check_third_party_licenses.ps1` requires both. The Chromium notices file is generated from Qt's qtwebengine source package (`third_party/qtwebengine/CHROMIUM_NOTICES.txt`, `scripts/generate_chromium_notices.py`), and the stager ships it in, and requires it of, every package that carries Qt WebEngine (this commit). No package carries Qt WebEngine until W3 stages its runtime | de478a53, 091556fb |
| Web host (generic) | MERGED into the 0.10.0 line; its own phase status is docs/WEB_HOST_PLAN.md section 0 (W3 packaging done: notices, W3a staging, W3b pins, W3c staged run and the N-edition reason; W0 loadable on Qt 6.11.3, P0 harness rows not recorded) | ba0c859e on v094-webengine, merge 37dd71bd; a8fd734a, b406f5bd, 971e532c, 1cc539a2 |
| UI1 Chat view | MOUNTED (the chat mount): on a build with the web host the AI panel's Chat page is the chat view, built after its first paint, on `AiChatSessionHost` (the approval service with the native high-stakes dialog, the vault's unlock dialog, the open chat's `AiChatSessionBundle`; a new chat without reloading the page through `AiChatForwardingSession`; the chat's one tool runner, H3's `makeProductToolRunner` on its own `AiToolServiceHost`; the session tools ask_user, todo_write and recall_output, the item log started with each new chat and its write failures said on the page, the workflows listed from the Workflows tab's chat runs (FLOWS2's catalog), joined at the chat's first show through AiFlowChatRunsForwarder; H5's open-question cards on the page through the forwarder; the app's one `AiChatRunRoutes`, each open chat's session tools attached by its id and the runner's chat_runs, a run's card answered through the same forwarder; the chat's MCP idle reap, the panel's `AiMcpIdleReaper` shared with the old chat, an arm made during a reap kept for after it; H6's report export, the page's /report written for the open chat by its bundle and offered as Open report, Open folder and Save a copy... in the view's footer row (`AiChatReportBar`); H4's attachments, the host's native dialog and the open chat's context store, never a page path, and the Instructions action adding an instruction file; H7's compact end to end, the page's context meter and /compact and the overflow's Compact offer reaching the open chat's own `AiCompaction`, each refusal (nothing to compact yet, a reply still running, a compaction already running, a report asked for while the chat compacts) said on the page in the session's words and logged, `test_ai_chat_compact` on a loopback vendor; a workflow attached to the next message (D-C24), HOST-NATIVE FOR NOW: `AiChatWorkflowChip` in the chat view's footer row beside the report actions, its picker listing only the Workflows tab's runs' catalog (the forwarder's, which the model's catalog now reads too) under its top entry "+ Add workflow...", which only shows the Workflows tab and never attaches, the chip removed by its Remove button or Delete, kept per chat on the chat's id (a new chat starts with none), one deleted from the catalog taken off with a notice before the next send, and the send carrying exactly one pre-round call, H5's `aiAttachedWorkflowHostCall`, which the session judges (an unlisted workflow refused in its words); a later in-page chip (a bundle change) would replace only the widget, and the host's pre_round wiring stays, this commit), with the page's access-mode and provider/model pickers (`ai_chat_picker_catalog`, L4c's `ModelSelection::modelsOf`), the open-question cards' and compact commands, the stopping notice, links opened only after the host's check, Chat settings (GPU, question wait), the old chat's tools in the footer, Browser Control in a dialog, the escape probes on the real view (`test_ai_chat_escape_probes`), and the test registration gate's direction 5 (a test that builds the main window or the AI panel takes the program's resources). The chat UI bundle 0.18.2-sak.1 vendored and pinned (S.A.K.'s own tag on the extension's 0.18.2: the editor's full "/" palette folded out with every string naming another agent or editor, /report and an Instructions row shown, which the host handles; built by the bundle's S.A.K. host profile on the owner's workstation (2026-11-29) from the reference repo's commit df16115c plus a 31-file source patch kept in the owner's local vendor-sources folder (SHA-256 FDD682E5D4A8A60A7C4E397004DA9E49B12F8B1A74D5DBC2EF9209A2853490F5, 44,814 bytes, 31 files; the 31 files' own manifest hashes to CB65E09BCF8CD4E9BDAF3B8369FFA5294DB99A42194E1623D6CCF4465725DD53), with Node v24.20.0 and npm 11.19.0: `npm ci`, the build-time `npm run reference:generate` (2 generated files), `npm run package:sak`; zip SHA-256 84FEA50557CE30DE72FF0A62D8A1043782324CE5FD1F9304705A5ED66A3DFC5D, 587,508 bytes; `scripts/check_vendor_source_patch.ps1` checks a copy of the patch), its licenses as before, and the branding gate's bundle scan (D-C13) now also refusing another coding agent's or editor's name in the bundle's display text. Then RE-VENDORED as 0.18.2-sak.3 (coordinator's option b for fork and rewind): sak.3 adds one host hide word, `rewindCode`, which hides the user-message menu's "Rewind Code to Here" and "Fork and Rewind" (the two items that send rewindCode), and the host keeps it in its hidden list so fork and rewind can show without them; no new strings (the 14 string tables are byte-identical to sak.1's); the only schema change is that word in hostProfile's hidden surfaces; built on the owner's workstation (2026-12-01, the second workstation build, approved by the owner) from df16115c plus a 35-file source patch in the owner's local vendor-sources folder (SHA-256 4C65EF961F116AE54B2B097717476D9117C9E0647B9B3098187F92DFB3F004DC, 56,346 bytes, 35 files; the 35 files' manifest hashes to 267AA577C5D61839892682462FB77AA6C0F59162703FDA3F5D28DE73931A2F32), with Node v24.20.0 and npm 11.19.0: `npm ci`, the build-time `npm run schema:sak` (1 generated file) and `npm run reference:generate` (2), `npm run package:sak`; zip `sak-chat-ui-0.18.2-sak.3.zip`, SHA-256 CA450F60663E075631C7CACE320AB2BA3B1F8031F9CA2F730655C93E0C062774, 587,571 bytes, notices unchanged. Then RE-VENDORED as 0.18.2-sak.4 (coordinator: history ships in 0.10.0 with no dead controls; archive as a feature comes later): sak.4 adds the host hide words `archiveSession` (the history palette row's Archive/Unarchive button and its Delete key) and `saveHistory` (the palette header's Save and the row's right-click Save), and the host keeps both in its hidden list, so history can show without them; a message that still asks for either (setSessionArchived, sharingAction saveHistory) is refused at the chat's bridge; no new strings; the only schema change is the two words in hostProfile's hidden surfaces; built on the owner's workstation (2026-12-02, the third workstation build, under the owner's approval for sak.3 by the coordinator's ruling) from df16115c plus a 38-file source patch in the owner's local vendor-sources folder (SHA-256 F8677EE05577DF4969713440A2F31B22867801621126F025776CB1EFFB1341F8, 68,699 bytes, 38 files; the 38 files' manifest hashes to F0A3974D639576CCE35AA932226A8AE894999CA4B1C4AB60130969CDB6A83A59), with the same tools and steps as sak.3; zip `sak-chat-ui-0.18.2-sak.4.zip`, SHA-256 AC91F977A993B1F0614A64D130275514171788DF3E6B599747226FC28A1F5003, 587,696 bytes, notices unchanged. Then RE-VENDORED as 0.18.2-sak.5 (US English everywhere): sak.5 puts five more English display strings in US spelling (the /compact and /handoff palette tips, Summarize and Distill; an agent's outcome, Canceled, as its statuses already read; the model picker's group, Pinned Favorites; the native speech purpose, recognizer) and changes nothing else: every key, status, outcome and kind value, theme-role key, redaction literal and schema enum stays as it was, so the host and the page exchange the same words; no new strings (the 14 translation tables are byte-identical) and no schema change; only main.js, index.html and manifest.json differ from sak.4 (main.js SHA-256 BD72685E04FC9EA58DBE9355CB2798AF9BC16A9F644E2603B0320D9A2DC60533, the page policy's script-src sha256-vXJoXgT8nqWNvpNVyyeYr5vBap9kTiYDsDINmi3GBTM=); built on the owner's workstation (2026-12-05, the fourth workstation build, under the owner's capped workstation-build ruling by the coordinator's ruling) from df16115c plus a 39-file source patch in the owner's local vendor-sources folder (SHA-256 37537A4E878B857F78C876990E352A0AC531A69A18CA7BEAD99D9BB53C0E3A92, 71,637 bytes, 39 files: sak.4's 38, 4 of them changed again, and the one unit test that pinned an old string; the 39 files' manifest hashes to 85C677663ED674261A7F0028394876169C11B28EFA15A61F6A4DE623EC6C3BCB), with the same tools and steps as sak.4; zip `sak-chat-ui-0.18.2-sak.5.zip`, SHA-256 7AC62EEBE070369BA7FCA70C477A9420CCB8DD495D92DA8E7F16D58A680F4A04, 587,702 bytes, notices unchanged. FIRST-PASS translations for the owner's review (machine translations of the new Instructions row, instructionsItem | instructionsItemDetail, JSON-escaped): see the list under F6. Unattended on the mounted chat (rp): `ai::UnattendedSession`, the Workflows tab's own, on `AiChatSessionHost` (the danger question, the restore point created through the host's `AiRestorePointService` off the GUI thread with a "Creating a restore point" notice, the failure question whose default button and Escape are Stop by the shared `UnattendedPrompt::default_choice`, the questions asked window modal without a nested event loop, one hold on the AI and flow broker's helper for the whole session so one UAC prompt, ended on every chat switch, a second pick refused while a start is under way, its question closed when the chat or the host goes), `restorePointMaker()` for FLOWS2; the Workflows tab joins the chat's host and its one runner when opened first (no view made, no chat folder), and `test_ai_panel_web_mount` (web-runtime) is the first test of the shipped build's panel wiring (Workflows first, the panel mount, a smoke turn through the keyless LM Studio row (lmstudio, qwen3-0.6b) on a loopback server). The Workflows tab on the chat's restore point and helper (rp-c): `connectWorkflowsToChat` fills `FlowToolRunnerSource`'s `restore_point` (the host's `restorePointMaker()`) and `elevation_holds` (the chat's `AiElevationHolds`), so an Unattended run from the Workflows tab or from a chat makes its restore point through the chat's one `AiRestorePointService` and holds the one AI and flow helper (one UAC prompt); `test_ai_panel_web_mount` proves the tab's restore point is the same service (refused as already running while the chat's is being made), with a fake creator and no broker, never a real restore point or UAC. INCOMPLETE: the Chat settings store on H5's, rename and Resume, fork, rewind and history follow in the next commits; open-as-user (H6); the desktop UIA walk and the mounted screenshots (test PC) | 091556fb, e2b1360f, 146d6ba4, ee3772e9, merge 546a37b4, this commit |
| H4 Turn engine | IN PROGRESS. Batch 1 landed: `AiTurnLoop` (Requesting, AwaitingModel, Judging, AwaitingApproval, RunningTools, Continuing, Finalizing; one finalize; the continuation posted so a Stop in the gap is seen; 50 tool rounds), `AiSteeringQueue` (D4-D6), `AiToolScheduler` on H3's `IAiToolRunner` (4 parallel reads, call-order rows), `AiRepeatGuard` (3, canonical key), errorKind from `ModelRequestFailure` (only auth touches the key state), `turnRetry` from the transport's `retrying`, the system prompt (D-C18) and the product `AiAgentSession` behind `IAiAgentSession`; tests `test_ai_agent_session`, `test_ai_tool_scheduler`, `test_ai_steering_queue`, `test_ai_turn_error`, `test_ai_repeat_guard`, `test_ai_system_prompt`, `test_ai_model_client_failure`. Batch 2: the output-limit continuation (0.3). Batch 3: `AiTurnRequestComposer` (the product request builder), `AiVaultGate` with the native `AiVaultUnlockDialogPresenter`, and `AiChatSessionBundle` (the product session wired to ModelClient, H3's runner, the approval service, the vault and the chat's store); the wired-path H2 rulings tested through the session's scheduler. The pre-round batch: the host's own calls before a turn's first request (`AiTurnStart.pre_round`, `ai_host_call.h`) run through the tool stage under the single finalize, a HostNote's output reaching the first request in a delimited, escaped `UNTRUSTED_HOST_TOOL_OUTPUT` frame after a fixed lead-in from a table (never caller text), a FunctionOutput's joining the chain once (a call already settled is never run again), calls that never entered the stage handed back in the outcome to stay pending; dismissed question cards (`AiQueuedMessage.host_notes`) framed the same way; every turn's own message admitted by its first request with the id its acceptance carried; the history wiring in `AiChatSessionBundle` (naming, open with restore and the item log, fork and rewind). B3b: `UnattendedSession::beginAsync(chat_id, listed, done)` over the prompt and restore-point seams, a canceled or destroyed start never answering, the restore-point worker joined at shutdown. INCOMPLETE: B3b follows FLOWS2's committed begin(chat_id, listed) (QStringList today) when it lands | this commit |
| H6 Item log, fork, rewind, approval resume | IN PROGRESS. B1+B2 landed: the item log `items.jsonl` (`AiSessionItemLog`: every folded event but the transient ones, item events as the folded snapshot, the turn cursor whenever it changes; append-only, written by ConversationStore's one link-refusing writer, now `ai_conversation_record_log`), restore through the reducer (`aiRestoreItemLog`, fail-closed per line; a turn running at close ends cancelled, its open rows interrupted, its open cards resolved, and the closing is logged), `AiAgentSession::restore`, `renameSession` (sessionNamed; the first message titles a default chat), old chats read-only, fork and rewind (`aiForkSession`, `aiRewindSession`), turns.jsonl records tagged with their turn (`TurnItem::turn_id`); tests `test_ai_session_item_log`, `test_ai_session_fork`. INCOMPLETE: approval resume (D12, batch 3, after H4's B3) | this commit |
| H5 Workflows, subagents, questions, todos | IN PROGRESS. Batch 1: `AiQuestionRegistry` (one owner of every question card; each card settles exactly once; one decision per id; in memory only, so a restored chat has no open card), `ai_question_rules` (the ask_user arguments, the answer and clarification rules, the model texts), `AiTodoState` (todo_write, replaced wholesale, todoChanged before the call settles), `AiSessionToolRunner` (ask_user and todo_write in front of H3's product runner, read-class in every mode, never reaching it) and `aiSessionToolDefinitions()`; tests `test_ai_question_rules`, `test_ai_question_registry`, `test_ai_todo_state`, `test_ai_session_tool_runner`, `test_ai_session_questions`. Batch 2: `AiSessionRunItems` (delegate_subagent calls as subagent items from H3's call events and progress notes; a workflow run's events through `IAiChatRunEvents` as its workflow item, checklist, notices and question cards; every item completes exactly once, a run never answers its own card, anything foreign is refused and counted) and `AiChatRunRoutes` (run events routed by chat id, each card's answer back to its run once); test `test_ai_session_run_items`. Batch 3: cards that never block the turn -- a card defers after the setting's seconds (Utility.ini `ai/questions.deferAfterSeconds`, 10..3600, 0 never) and the model is told, a late answer comes back as a user message, asking the same thing joins the waiting card, at most 20 open cards (the oldest expires), turn ends remind the oldest open card at most twice, and a dismissed card travels as a framed host note, never the user's words; the page's open-card snapshot (`ai_open_questions.h`); an attached workflow (D-C24) is the turn's pre-round host note, and the session refuses every pre-round entry but an attached workflow's own call for a listed workflow; the chat session factory puts the chat's own tool runner in front of the shared one; tests `test_ai_question_deferral` and more in `test_ai_session_questions`, `test_ai_chat_session_factory`, `test_ai_agent_session`. recall_output: the chat's own runner answers H7's recall (read-class in every mode, the recall's framed page verbatim as the call's output, refused without a handler), bound by the chat session factory to its AiCompaction. Path G: removed by FLOWS2's B7 (fd050d144), checked gone at 9518a9fbd and pinned by a panel test. INCOMPLETE: offering the session tools outside the local-tool modes (H4's request building) | batches 1-3 da3aec530 (with H3's 1f008761d picked); recall_output b45016e07 (CI https://github.com/RandyNorthrup/S.A.K.-Utility/actions/runs/46306291659 and https://github.com/RandyNorthrup/S.A.K.-Utility/actions/runs/46315148312) |
| H3 Tool runner | DONE but for run_workflow: the contract `IAiToolRunner` (every accepted call settles exactly once as output, error, cancelled or interrupted; settlement observers), the product runner `AiFamilyToolRunner` over `AiToolDispatcher` with `IAiToolFamilyHandler`, and the headless families: download_file, sak_package_manager, sak_offline_downloader, the three command tools (hosted execution and elevation brokers), sak_app_action, sak_skill, sak_session_search, take_screenshot, sak_provider_gateway (no panel gates; questions through prepare and the approval service) and delegate_subagent (child calls settle once and spend against the parent cap). `makeProductToolRunner(services)` for the turn engine, `AiElevationHolds` (only the last holder stops the shared helper), and the tool-dispatch tests ported to the families. Drills H3-D1 (settling skipped on Stop), H3-D2 (a call settled twice) and the family drills. INCOMPLETE: run_workflow binds to the Workflows engine's run_flow when its interface lands; the old panel loop, `invokeOnGuiThreadBlocking`/`runOnGuiThread` and the semaphore marshal go in F, with the panel | 08f2930c, this commit |
| H8 Guarded web_fetch | DONE: `web_fetch` reads one public https page (no credentials, no local or reserved name, every DNS answer judged public and the connection pinned to it, redirects re-checked per hop, a host change handed back to the model, text only, size and time capped); download_file resolves and pins through the same path. Drills H8-D1 to H8-D3 and H8b-D1 to H8b-D3 | this commit |
| H7 Context: compaction, the context meter, observation packing | IN PROGRESS. Batch 1 (a3bcf79b6, the pure parts): `AiAutoCompactPolicy` (the reference's cost model as it is: debt and saving carried, cooldown 2 requests, occupancy 1/2, near-window 9/10, one todo transition per decision, a failure refusing until tool work or a new task; unpriced models near-window only), the latch `kAiAutoCompactionEvaluated` = false (F1), the compaction record in turns.jsonl (`TurnItemKind::Compaction`, append-only; an older S.A.K. refuses a history holding one), `aiCompactedTurnItems` (records applied in order, whole trailing turns kept within min(20,000, 8% of the window) tokens), the fork rule (`aiCompactionForkCut`), the summary plan and prompts (D-C18), `aiPackHistory` and `aiRecallOutput`, the context meter. Batch 2 (aa479dea2, on the merge of h4-engine 416b52de7): `IAiContextStage` and `AiCompaction` wired into `AiTurnLoop` and `AiAgentSession` (the user's compaction as a turn, Stop, messages queued meanwhile; automatic compaction only behind the latch, at the settled boundary or once after an overflow; the vendor's chain dropped after a summary; the meter from the vendor's count), `IAiAgentSession::compact()`, the overflow's Compact action, `ModelClient::capabilityFor`, the projected history. 0c49d6de4: the live runs' key path as `LiveKeyVault`. Batch 3 (ba442b5fc): the paired evaluation (F1) with its dry runs in T2 and its live driver (label live-ai). Tests `test_ai_compaction_policy`, `test_ai_compaction_history`, `test_ai_observation_pack`, `test_ai_context_meter`, `test_ai_compaction`, `test_ai_model_client_capability`, `test_ai_compaction_eval`. Batch 4 (lane H7G, 2026-12-07, on d5cb27a99): the live paired run passed for both vendors, so the latch is on (`kAiAutoCompactionEvaluated` = true; numbers in F1). INCOMPLETE: recall_output dispatched through H5's `AiSessionToolRunner` (H5); the Compact action in the chat page (the chat mount lane); `test_ai_chat_pages` (its compact() refusal) pending INT's test-PC batch, as the workstation has no WebEngine prefix | a3bcf79b6, 416b52de7, aa479dea2, 0c49d6de4, ba442b5fc |

### 0.3 Caps: the reference's values against S.A.K.'s

| Cap | S.A.K. at f9e55649 | Reference | Decision |
|---|---|---|---|
| Tool rounds per user message | 12 (`kMaxToolTurnsPerUserMessage`, `PANEL.h:1310`) | 50 | **50.** No S.A.K. safety rule needs 12: every call is still judged by policy and the approval service, and the repeat guard still applies. |
| Tool calls accepted from one response | 32 (`kMaxToolCallsPerResponse`, `PANEL.h:1313`) | no cap | **Kept at 32 only until H3.** Its stated reason is that each synchronous call nests one dispatch frame (`PANEL.h:1311-1312`). H3's async runner removes that nesting, so H3 removes the cap. Until then, over-cap calls get an output each (D1 fix), they are not dropped. |
| Identical repeated calls before the guard stops them | 4 (`AiToolLoopDetector::kDefaultRepeatThreshold`) | 3, with a canonical-JSON key | **3,** with the reference's canonical key, in one unified guard |
| Parallel read-class tools | 1 (serial) | 4 | **4,** read-class tools only. Everything that changes the machine stays serial; that is S.A.K.'s policy, not a cap. |
| Command output sent to the model | 256 KB, then a summary | observation packing with on-demand recall | **The reference's packing and recall** |
| Tool output shown in the chat | 2,400 / 1,600 characters (`src/ai/ai_tool_result_recorder.cpp:16-19`) | 12 lines / 2,000 characters, then "Show more" | **The reference's values** |
| Stream idle deadline, retries, Retry-After | none (120 s total) | 300 s idle, per-wire retry tables, Retry-After capped at 60 s | Already ported by L4c (`ModelTransport`) |
| Output-limit continuations | none | 1 | **1.** Landed in H4 batch 2: opt-in per request (`accept_output_limited`, only the turn engine sets it; every other caller keeps the "did not complete" refusal), the wires return the text so far with `output_limited` and drop every tool call of the cut reply, and a second cut fails the turn |
| Auto-compaction thresholds | no compaction | cooldown 2 requests, minimum occupancy 1/2, near-window 9/10, tail and summary bounds | **The reference's values** (see F1) |

### 0.4 Findings to talk through with the owner

- **F1. Auto-compaction ships behind a quality latch in the reference.** RULED (owner, 2026-11-20): (b). S.A.K. runs its OWN paired evaluation of auto-compaction before release and turns it on if it passes. The owner wants compaction working, not latched. The evaluation is planned in H7 (section 6). Evaluation design (coordinator, 2026-11-25), fixed before any live run: the reference's task set is JavaScript fixes verified by Node in a workspace with its own file tools, and S.A.K. is a technician tool with other tools, so the set is ported in STRUCTURE one to one (accept and held-out splits, the two long-output tasks, the floors) as S.A.K. technician tasks on S.A.K.'s own tools with seeded tool outputs and fact verifiers, plus two accept and two held-out long-context tasks that force compaction and ask for facts from before it. The policy is given a 32k-token evaluation window (the model's own window is untouched), so the economics fire on cheap runs: the evidence comes from a 32k policy window, not from real windows. Pass: both arms hold both floors (0.75 accept, 0.75 held-out), the automatic arm compacted on every long-context task, its recall of pre-compaction facts is at least 0.75 and at least the manual-only arm's minus one fact, and its input tokens on the long-context tasks are no more than the manual-only arm's. The coordinator shows the owner the numbers before the latch flips. Dry runs (ba442b5fc, `test_ai_compaction_eval` in T2, a scripted model with a faithful or a lossy summary): a faithful summary passes the long-context tasks, a lossy one fails the recall criterion, an arm that never compacts is not engaged, an arm under a floor fails and a missing split is incomplete. The first dry run caught a design flaw before any live spend: exports of 25,000 characters were packed after two whole sends (observation packing, 8,000 characters), so the context stayed near 12,000 tokens and never reached the near-window line; a long-context task now reads eighteen exports of about 7,450 characters, which ride whole. Live results (batch 4) follow. Live run 1 (B4, 2026-12-01, testpc2, integration tip bb22290e6; reports kept by lane H7): openai:gpt-5.4-mini and gemini:gemini-3.8-flash (the providers' own lists and pricing pages, read that day), 8.00 USD cap per vendor. An earlier start was cut off after 300 s by QtTest's own per-function watchdog inside the first pair, with no report and about $0.5-1.5 spent (fixed in 63271de03). OpenAI verdict FAIL: manual-only accept 89% (8/9) held, held-out 71% (5/7) fell; automatic accept 100% (9/9) and held-out 86% (6/7) held; it compacted on 3 of the 4 long-context tasks (heldout-context-network ended failed in both arms), its recall of facts from before compaction was 75% (6/8; manual-only 100%) and fell, its long-context input was 2,486,384 tokens against 3,042,343 (18% less) and held; spend $0.91 from the run's ledger. Gemini verdict FAIL: every request failed (16 per arm, no tokens, $0). The reports do not record why a turn failed. The latch stays off. Next: record each failed turn's reason in the report, find the Gemini failure, run again. Run 2 (2026-12-01, OpenAI alone) showed, through the failed-turn reasons (c92778b1f), why run 1's last long-context task failed: the live driver gave a whole pair one chat spend ledger, so the chat's $1 cap refused every long-context task after the pair's first $0.91 (fixed in 9658a8c66: each run is its own chat; the pair's limit is the budget). Run 3 (2026-12-01, testpc2, tree 8750f027 of 9658a8c66, openai:gpt-5.4-mini, 8.00 USD cap) is B4's OpenAI half: verdict PASS. Manual-only accept 89% (8/9) and held-out 100% (7/7); automatic accept 89% (8/9) and held-out 86% (6/7), every floor held; the automatic arm compacted once on each of the 4 long-context tasks, recalled 100% of the facts from before compaction (8/8; manual-only 100%), and its long-context input was 3,024,969 tokens against 4,025,533 (25% less); no turn failed; spend $1.17 (about $3.00 recorded over runs 1 to 3, plus run 1's unrecorded start). The Gemini half waits for billing on the Gemini test key (its free tier allows 20 gemini-3.8-flash requests a day, and the model answered 503 under load); S.A.K.'s Gemini requests were checked correct against three Gemini 3.x models. The latch stays off until both halves pass and the owner has seen the numbers. Run 4 (2026-12-07, testpc2, d5cb27a99, tree 0b62864160cd7f3945c51f6ce5207999dea087c0, Qt 6.11.3; lane H7G, reports kept by it) completes B4: both vendors in one run of 43.8 minutes, 8.00 USD cap per vendor, after one Gemini request that answered HTTP 200 (no 429). openai:gpt-5.4-mini verdict PASS: manual-only accept 100% (9/9) and held-out 100% (7/7); automatic accept 100% (9/9) and held-out 86% (6/7), every floor held; the one failed task, heldout-long-middle-rule in the automatic arm, is not a long-context task ("the answer does not state the result"); the automatic arm compacted on each of the 4 long-context tasks (events 1, inventory 1, drivers 2, network 1), recalled 100% of the facts from before compaction (8/8; manual-only 100%), and its long-context input was 3,071,758 tokens against 4,028,328 (23.7% less); no turn failed; 369 requests, $1.26. gemini:gemini-3.8-flash verdict PASS: every floor at 100% in both arms (accept 9/9, held-out 7/7); the automatic arm compacted on each long-context task (events 2, inventory 2, drivers 1, network 2), recalled 100% (8/8; manual-only 100%), and its long-context input was 2,866,508 tokens against 4,127,611 (30.6% less); no turn failed; 481 requests, $2.25. Both halves passed on the release code; the owner had ruled "Turn it on in 0.10.0" on a pass, so the latch is on (`kAiAutoCompactionEvaluated` = true).
- **F2. Encoded or downloaded commands in Unattended.** RULED (owner, 2026-11-20): (b). In Unattended a command whose content cannot be inspected (an encoded command, a downloaded-then-run script, anything the obfuscation classifier flags) is refused like a catastrophic step: the tool error "refused in Unattended: its content cannot be inspected; switch to Assisted to run this" plus a one-line notice, and it never reaches the broker. Assisted asks with its own note. Landed in `AiPermissionEngine`. Was: S.A.K.'s catastrophic check cannot see inside an encoded command (`-EncodedCommand`) or a script that is downloaded and then run. Under D-C6 as written, such a command runs in Unattended without asking. Options: (a) keep that, as L4c's U1 is written; (b) refuse them in Unattended like catastrophic steps, which is the lane's recommendation and fails closed; (c) ask, which breaks "no per-step prompts".
- **F3. "Allow for this session" never appears.** RULED (owner, 2026-11-20): (a). No session rule; the engine stays as it is. Was: With S.A.K.'s three modes no read-class call ever asks, so the session choice has nothing to attach to. Options: (a) keep it so: no "always" anywhere; (b) in Assisted, web fetches and downloads ask once per host and offer a session choice, as the reference does.
- **F4. The Win32 desktop-input and clipboard tools confirm in every mode today, Unattended included.** RULED (owner, 2026-11-20): (b). Refused in Unattended, because they can drive another app into a destructive action the gate cannot see: the tool error "refused in Unattended: it drives another app or the clipboard; switch to Assisted to run this" plus a one-line notice. Assisted keeps confirming them. Landed in `AiPermissionEngine` (`desktop_control`, from the Win32 plan's requires_confirmation); H3 wires the flag. Was: Under D-C6 they would run unasked. Options: (a) allow them; (b) refuse them in Unattended; (c) keep confirming them, which is an exception to "no per-step prompts". H3 wires whichever is chosen.
- **F5. A size cap in the reference repo** (M1). RULED (owner, 2026-11-20): (a). That repo's activation growth cap is raised to 3.5 KiB, with the reason recorded there (reference repo commit a46faa58).
- **F6. How S.A.K. gets the bundle** (M1). RULED (owner, 2026-11-20): (a). The reference repo's CI publishes `sak-chat-ui-<ver>-sak.<n>.zip` and its `.sha256` as release assets (a46faa58; the zip is byte-for-byte reproducible; `sak.<n>` is S.A.K.'s own bundle tag, owner 2026-11-27). S.A.K. downloads it pinned by SHA-256. The pin and its update procedure live in docs/WEB_HOST_PLAN.md on `v094-webengine`. The hosted release run is unproven until the reference repo's first release.
  - **0.18.2-sak.3** (2026-12-01): the second workstation build, approved by the owner; it adds the host hide word `rewindCode` and no strings, so there is nothing new to translate.
  - **0.18.2-sak.4** (2026-12-02): the third workstation build, under the owner's approval for sak.3 by the coordinator's ruling; it adds the host hide words `archiveSession` and `saveHistory` (history ships in 0.10.0 with no dead controls; archive as a feature comes later) and no strings. Of the zip's 23 files, 19 are byte-identical to sak.3's; main.js changes only by the two words' gates (the normalized sak.3-to-sak.4 main.js diff is kept with the build record in the owner's local vendor-sources folder), and the schema, index.html and manifest.json follow from it. Pinned in `scripts/bundle_chat_ui.ps1`.
  - **0.18.2-sak.5** (2026-12-05): the fourth workstation build, under the owner's capped workstation-build ruling by the coordinator's ruling; it puts five more English display strings in US spelling (Summarize, Distill, Canceled, Pinned Favorites, recognizer) and changes no key, value, schema or translation table, so there is nothing new to translate. Of the zip's 23 files, 20 are byte-identical to sak.4's; main.js changes only by the five values (the normalized sak.4-to-sak.5 main.js diff is kept with the build record in the owner's local vendor-sources folder), and index.html and manifest.json follow from it. Pinned in `scripts/bundle_chat_ui.ps1`.
  - **0.18.2-sak.1, first-pass translations for the owner's review** (the Instructions row, machine translated; locale: instructionsItem | instructionsItemDetail, JSON-escaped so this file stays ASCII):
    - cs: "Pokyny\u2026" | "P\u0159idat soubory s pokyny, kter\u00e9 \u0159\u00edd\u00ed tento chat"
    - de: "Anweisungen\u2026" | "Anweisungsdateien hinzuf\u00fcgen, die diesen Chat steuern"
    - es: "Instrucciones\u2026" | "A\u00f1adir archivos de instrucciones que gu\u00edan este chat"
    - fr: "Consignes\u2026" | "Ajouter des fichiers de consignes qui guident ce chat"
    - hu: "Utas\u00edt\u00e1sok\u2026" | "Utas\u00edt\u00e1sf\u00e1jlok hozz\u00e1ad\u00e1sa, amelyek ezt a cseveg\u00e9st ir\u00e1ny\u00edtj\u00e1k"
    - it: "Istruzioni\u2026" | "Aggiungi file di istruzioni che guidano questa chat"
    - ja: "\u6307\u793a\u2026" | "\u3053\u306e\u30c1\u30e3\u30c3\u30c8\u3092\u5c0e\u304f\u6307\u793a\u30d5\u30a1\u30a4\u30eb\u3092\u8ffd\u52a0\u3057\u307e\u3059"
    - ko: "\uc9c0\uce68\u2026" | "\uc774 \ucc44\ud305\uc744 \uc548\ub0b4\ud558\ub294 \uc9c0\uce68 \ud30c\uc77c\uc744 \ucd94\uac00\ud569\ub2c8\ub2e4"
    - pl: "Instrukcje\u2026" | "Dodaj pliki z instrukcjami, kt\u00f3re kieruj\u0105 tym czatem"
    - pt-br: "Instru\u00e7\u00f5es\u2026" | "Adicionar arquivos de instru\u00e7\u00f5es que orientam este chat"
    - ru: "\u0418\u043d\u0441\u0442\u0440\u0443\u043a\u0446\u0438\u0438\u2026" | "\u0414\u043e\u0431\u0430\u0432\u0438\u0442\u044c \u0444\u0430\u0439\u043b\u044b \u0438\u043d\u0441\u0442\u0440\u0443\u043a\u0446\u0438\u0439, \u043a\u043e\u0442\u043e\u0440\u044b\u0435 \u043d\u0430\u043f\u0440\u0430\u0432\u043b\u044f\u044e\u0442 \u044d\u0442\u043e\u0442 \u0447\u0430\u0442"
    - tr: "Talimatlar\u2026" | "Bu sohbete y\u00f6n veren talimat dosyalar\u0131 ekleyin"
    - zh-cn: "\u6307\u4ee4\u2026" | "\u6dfb\u52a0\u6307\u5bfc\u6b64\u804a\u5929\u7684\u6307\u4ee4\u6587\u4ef6"
    - zh-tw: "\u6307\u793a\u2026" | "\u65b0\u589e\u5f15\u5c0e\u6b64\u804a\u5929\u7684\u6307\u793a\u6a94\u6848"
- **F7. Getting a loadable QtWebEngine** (P0). RULED (owner, 2026-11-20): use Qt 6.11.3 now, and move to 6.12.x as soon as Qt publishes a matching WebEngine. The switch is ONE commit at 0.10.0 integration, with its exact edits in docs/WEB_HOST_PLAN.md. P0 proved on 6.11.3 that WebEngine loads and that the renderer stays sandboxed when S.A.K. is elevated. Two more facts came from P0: a System32 working directory crashes WebEngine during set-up, and `qrc:` pages work end to end where a registered custom scheme comes up blank. Both are handled in that plan (W-D7, qrc default).

- **F8. The GPU driver cache against "nothing on the PC"** (P0). RULED (owner, 2026-11-21): software rendering by default, with a user setting for the GPU (D-C29).

---

## 1. What is wrong with S.A.K.'s chat today (evidence at f9e55649)

### 1.1 One class does everything

`PANEL` holds 424 `AiAssistantPanel::` definitions:
- workflows, 89 (`PANEL:10426-12328`, progress UI `:12948-13102`);
- tool execution, 69;
- persistence, trace, report and run details, 48;
- UI construction, 32;
- the tool loop, 26;
- approvals, 24;
- MCP and browser, 22;
- request building and attachments, 16 each;
- the restore point, 15.

The only panel test is `tests/unit/test_ai_assistant_panel_tool_dispatch.cpp`: 10,560 lines and 353 functions, reached through a friend class. It does not cover `onSendClicked`, `onResponseReady`, `onRequestFailed`, the busy prompt, steering or session switching.

### 1.2 At least nine ways to ask the user, with no single owner

All of the custom approval prompts go through one modal, `showApprovalPrompt` (`PANEL:827-850`).

| # | Path | Where |
|---|---|---|
| A | Command | `authorizeCommandForAccessMode` `:6463` -> `confirmCommandWithUser` `:6713` |
| A2 | Sensitive package | `:6440-6459`. It returns `true` before the access-mode and catastrophic checks. |
| B | A tool, from a worker thread | `confirmToolCallWithUser` `:6754`, a blocking marshal to the GUI thread |
| C | A workflow phase, on the workflow worker | `authorizeWorkflowToolPhase` `:11137-11183` |
| D | The restore-point offer and its failure prompt | `:6923-6973`, `:7107` |
| E | Turning on Unattended | `:12457` |
| F | Workflow resume | a QMessageBox, `:10682` |
| G | Workflow inputs | `QInputDialog` and `QFileDialog` loops, `:1517-1546`, `:10461`, `:10495`. Removed by FLOWS2 B7 (fd050d144) with `AiWorkflowClarifier`: Send takes the attached workflow to the AI, which asks for what is missing in the chat. H5 checked at 9518a9fbd that no part of it is left, and `test_ai_assistant_panel_tool_dispatch` pins it (`sendingWithAnAttachedWorkflowOpensNoPromptAndAsksTheAi`). |
| H | Busy send | a QMessageBox `exec`, `:5553` |

How they differ:
- A reads the access mode live; B and C use a snapshot taken at dispatch.
- No prompt raises or alerts the window. A prompt raised by a worker while the app is in the background waits silently.

### 1.3 GUI-thread hacks

- `Qt::BlockingQueuedConnection` in `invokeOnGuiThreadBlocking` (`PANEL:6120-6135`), with 13 callers. It returns `false` on failure and only logs it.
- Elevated PowerShell runs on the GUI thread, while a worker waits on a `QSemaphore` with no timeout (`:7505-7519`).
- The restore point runs on the GUI thread: UAC plus up to 180 s (`:7165`).
- Teardown pumps events for up to 30 s (`:3824-3837`).
- There is a busy-state gap in the continuation. `finishToolTurnAndContinue` resets the turn, then posts the continuation (`:9405-9415`). In between, Stop cancels nothing and Send can start a second request.

### 1.4 User-visible defects

| ID | Trigger | Symptom | Where |
|---|---|---|---|
| D1 | Stop during a tool turn, the loop cap, an oversized batch, or a dropped result | `previous_response_id` points at calls that never got outputs, so later messages in that chat fail until New chat | `:13833-13886, 13527, 9394` |
| D2 | A restore point is created | The window freezes for UAC plus up to 180 s | `:7165` |
| D3 | Elevated workflow PowerShell runs | The window freezes for the whole command | `:7505-7519` |
| D4 | Steering applied, but the run ends without another request | "Steering saved" is shown, but the steering is never sent | `:5583, 13923` |
| D5 | The busy prompt is answered after the run has ended | Steering leaks into the next prompt and a queued prompt is lost | `:5553-5631` |
| D6 | A queued prompt is dispatched | It overwrites the composer, and the prompt shows twice | `:5646` |
| D7 | A continuation fails early | "Running tool..." spins forever | `:904-926, 14047` |
| D8 | Policy blocks, declines, a context warning | Shown only in the Log window | `:9930` |
| D9 | Any failure | A red "Request failed" never clears | `:14060, 14064` |
| D10 | The model, effort or access mode is changed mid-run | A continuation silently switches model | `:5233-5254` |
| D11 | Enter is pressed while busy | A modal busy prompt appears instead of Stop | `:3986` |
| D12 | Resume is clicked on an approval gate | The button is enabled, then says "no longer active" | `:5202-5227` |
| D13 | An approval is raised from a worker while the app is in the background | A silent wait, and Enter rejects | `:6760, 11166, 6865` |
| D14 | A long URL, path or base64 string in a reply | It cannot wrap and is clipped | `src/gui/ai_transcript_view.cpp:507-509` |
| D15 | More than 120 s of reasoning with no bytes | "Operation canceled" | `src/ai/openai_responses_client.cpp:1153` (L4c's transport fixes it) |
| D16 | No compaction exists, yet messages say "compact explicitly" | A dead-end instruction | `:13547, 14035` |

---

## 2. Port inventory

Key:
- **Port** = the reference's behavior and contracts in C++.
- **Adapt** = the reference's contract bound to an existing S.A.K. subsystem.
- **L4c** = done or in flight in lane L4c; not redone.
- **Skip** = approved by the owner (D-C4).

| Subsystem | S.A.K. today | Decision |
|---|---|---|
| Agent loop: one turn object with its own cancel signal, bounded rounds, a single finalize that emits exactly one `turnCompleted{terminal, reason, errorKind}` and then starts the next queued turn | `onResponseReady`, `handleResponseToolCalls`, `dispatchNextToolCall`, `continueAfterToolCalls` | **Port** as an `AiTurnLoop` state machine, with the caps in 0.3 |
| Session seam: send, steer, cancel, compact, decide approval, answer question, events; host start, resume, fork, read | none | **Port** as `IAiAgentSession` / `AiAgentHost` |
| Event model: one validated event union (turn and item lifecycle, text deltas, approvals, questions, usage) and item snapshots | transcript lines, `AiTranscriptView::Message` | **Port exactly** (H1). The chat UI bundle consumes these shapes. |
| Steering, queued turns, withdrawn turns | `m_pendingSteeringMessages`, `m_queuedUserMessages` | **Port** (fixes D4-D6) |
| Every call gets an output: skipped, stopped and incomplete calls are each settled | none | **Port** as a hard invariant with its own tests (fixes D1) |
| Tool classes (read, edit, shell, network, spawn) | `AiToolDispatcher`, `AiToolCallRouter`, `AiToolPolicy` | **Adapt.** S.A.K.'s tools and policy stay; each tool gains a class. |
| Tool scheduler: reads in parallel up to 4; preparation and settlement in call order | serial dispatch | **Port** |
| Repeat guard with a canonical-JSON key | `AiToolLoopDetector` | **Adapt** into one guard |
| Shell runner and process-tree kill | `AiExecutionBroker`, `WindowsProcessJob`, leases, elevation broker | **Keep S.A.K.'s** (Job-contained, certified). Add streamed tool output and the `interrupted` state. |
| Permission engine: a pure verdict function and one judge with a fixed order; re-judge after the answer; only an offered choice approves | nine prompt paths (1.2) | **Port** as `AiPermissionEngine` + `AiApprovalService` (H2) |
| Session rules ("allow for this session") | none | **Adapt:** read-class tools only. Never for commands (D-C7). |
| Retry and backoff | none | **L4c** (`ModelTransport`). The engine needs a `retrying(attempt, delayMs, reason)` signal from L4c to emit `turnRetry`. |
| Providers, codecs, prices, paid gate and budget, vault, sign-in | `ModelVendorRegistry`, `IModelWire`, `ModelPriceBook`, `ChatSpendCap`, `ModelCredentialStore`, sign-in | **L4c** |
| Streaming: a 16 ms delta batcher that flushes before any other message; tool calls only from a complete response | L4c `ModelClient::responseTextDelta` | **Port** the batcher |
| Compaction, manual and automatic | none (D16) | **Port both** (D-C3; F1 for the latch) |
| Observation packing and `recall_output` | 256 KB cap | **Port.** Offered to the model in every mode, Chat and Research included (owner, 2026-11-27). |
| Context meter (`contextUsage` event) | log only | **Port.** The ring stays in the composer; its text goes to the main status bar (D-C11). |
| Session store, resume, fork, rewind | `AiConversationStore`, `AiRunStateStore`, L4c `TurnHistoryStore` | **Adapt:** a versioned item log beside `turns.jsonl`, written through `sak::no_follow`. **Fork and rewind follow the reference's model** (coordinator, 2026-11-25): both make a NEW chat from the source's finished turns up to a cut (rewind cuts before the chosen card and hands its text back to the composer); the source is never changed, apart from one appended `rewoundInto` note after a rewind, so nothing is ever destroyed, and undo is reopening the source. A pending approval is never replayed: on resume it is judged again by `AiPermissionEngine` under the mode and rules of that moment, its old id is dead, and nothing runs when a chat is opened (H6) |
| Question cards (`ask_user`) | `QInputDialog` loops, `AiWorkflowClarifier` | **Port.** Workflow inputs become question cards. Offered to the model in every mode, Chat and Research included (owner, 2026-11-27). |
| Todos (`todo_write`) | workflow progress widget | **Port.** Offered to the model in every mode, Chat and Research included (owner, 2026-11-27). |
| Workflows and playbooks | `AiWorkflowTemplate/Store/Clarifier`, `AiOrchestrator` | **Adapt:** S.A.K.'s engine, rendered as `workflow` items |
| Subagents | `AiSubagentRunner`, `delegate_subagent` | **Keep S.A.K.'s** internal tool, with no roles and nothing a user can select (D-C19). Its structural refusals stay (`docs/AGENT_CONTROL_FIELD_NOTES.md` section 8). It is rendered as a `subagent` item. |
| Agents and roles: default agent, custom agents, presets, personas, per-role models, role routing, agent selector | none | **Skip** (owner, D-C19: "we will not have a default agent or agents or roles") |
| Model selection | `PANEL` model, effort and access combos (D10) | **Port** the palette, bound to the provider, model, effort, thinking chain (D-C20) |
| Skills | `AiSkillStore` | **Adapt:** surfaced in the `/` palette |
| Slash palette | none | **Port** with S.A.K.'s list: /compact, /new, /model, /mode, skills, workflows |
| Web fetch with an SSRF guard and DNS pinning | hosted search only | **Port** (H8) |
| MCP client | `AiMcpStdioSession`, pool, `AiProviderGateway` | **Keep S.A.K.'s** (certified) |
| Logging and redaction | `sak::log*`, `redactSecrets` | **Keep S.A.K.'s.** Provider text never reaches the log unredacted. |
| Memory, hooks, plugins, goals and schedules, checkpoint store, auto-reviewer, best-of-N, verification, code intelligence, workspace instruction files, ACP and headless front ends | -- | **Skip** (D-C4) |
| Multi-device, fleet, team, remote, SSH runners, accounts, estimator | -- | **Excluded** by scope |

### 2.1 The old workflows in the Workflows tab (lane FLOWS, B7)

The old phase-list workflows convert into Workflows documents with `FlowLegacyConverter`
(`src/flow/flow_legacy_converter.cpp`, read by `FlowLegacyReader`). The technician's own old
workflows (`data/ai/workflows`) are converted the first time the Workflows tab opens
(`FlowLibrary::convertLegacyWorkflows`); the 25 old built-ins are not, because the shipped
built-ins in `resources/flows/store` are their reviewed conversions
(`tests/fixtures/flows/converted`). How a phase converts:

- a phase with a tool: an action, 1:1 (same tool, operation and arguments, byte for byte);
- `delegate`: a plain step (the AI does it in a chat run, the technician in a standalone one);
- `overseer`: a check;
- `cleanup` with no tool: a plain step that always runs;
- a condition on `<phase>_succeeded` / `_failed`: a decision on that step's result; any other
  flag was never set by the old runner and becomes the technician's choice;
- role and agents: dropped (no roles, D-C19).

No old built-in converts entirely 1:1: each has at least one plain step. Two have no action at
all.

| Old workflow | Actions (1:1) | Plain steps |
|---|---|---|
| approved_bloatware_adware_removal | 3 | analyze_target, leftover_review, report, cleanup |
| audio_device_troubleshooting | 3 | analyze_audio, critic, report, cleanup |
| browser_issue_cleanup | 3 | analyze_browser_evidence, critic, report, cleanup |
| bsod_investigation | 1 | analyze_bugcheck_events, research_modules (technician's choice), next_tests, cleanup |
| build_offline_deployment_bundle | 2 | report, cleanup |
| clean_uninstall | 2 | analyze_install, uninstall_plan, leftover_review, cleanup |
| disk_space_cleanup_triage | 3 | analyze_targets, critic, report, cleanup |
| download_offline_installer | 2 | fallback_research, report, cleanup |
| drive_health_deep_check | 2 | analyze_health, repair_plan, cleanup |
| driver_device_troubleshooting | 1 | analyze_device_evidence, critic, report, cleanup |
| full_pc_health_check | 4 | analyze_evidence, critic, report, cleanup |
| install_app_now | 4 | fallback_research, report, cleanup |
| laptop_battery_health | 1 | analyze_battery, critic, report, cleanup |
| malware_virus_removal | 6 | analyze_security_baseline, post_scan_analysis, critic, report |
| network_connectivity_repair | 3 | analyze, report, cleanup |
| pc_cleanup_bloatware_adware | 4 | analyze_cleanup_candidates, critic, report, cleanup |
| printer_troubleshooting | 3 | analyze, report, cleanup |
| security_advisory_check | 0 | primary_sources, assess, cleanup |
| startup_performance_triage | 2 | analyze, apply_safe_changes, report, cleanup |
| technician_service_report | 0 | draft_report, redaction_review, cleanup |
| technician_tool_assisted_task | 5 | source_review, verify_analysis, report |
| time_sync_repair | 3 | analyze_time, critic, report, cleanup |
| user_profile_login_repair | 1 | analyze_profile, critic, report, cleanup |
| windows_search_index_repair | 3 | analyze_search, critic, report, cleanup |
| windows_update_repair | 3 | analyze_update_evidence, repair_plan, critic, cleanup |

A technician's own old workflow converts by the same rules. One that cannot be read, has a new
built-in's id or another workflow's id, or fails the check (a `${...}` outside single quotes in a
PowerShell command, any placeholder in a cmd command) is not converted: its file stays in
`data/ai/workflows` and it is listed with the reason in `data/flows/conversion-report.json`.

---

## 3. The chat UI in a Widgets app (option A)

### 3.1 What 1:1 covers

The bundle's components:
- the transcript;
- user cards, assistant rows, reasoning rows and step folds;
- tool rows with IN/OUT blocks and "Show more";
- approval cards in an attention dock, never modal;
- question cards;
- error and notice rows;
- the status word and mark;
- the context meter;
- the composer;
- the palette and model picker;
- the row menu;
- the empty state;
- markdown and code;
- history.

Motion is small and exact:

| # | What | Timing |
|---|---|---|
| A1 | Status mark: 6 circles in a ring, radial oklch gradients, `mix-blend-mode: lighten` | 4.01 s, emphasized easing, infinite alternate |
| A2 | Panel open (modal, palette, popover, mention menu) | opacity 0 -> 1, 180 ms standard; no exit animation |
| A3 | Row-menu pill burst | scale 0 -> 1, 180 ms, 30 ms stagger per pill |
| T1-T3 | Toggle knob, chevron, hover backgrounds | 120 ms standard |
| J1 | Heartbeat trace (canvas) | 7 ms tick, 0.5 px step, 100-tick trail, 72x20 px |
| J2 | Status verb rotation | every 4,000 ms, hard swap |
| R | Reduced motion turns all of these off | -- |

The tokens are fast 120 ms, base 180 ms and slow 240 ms, with standard easing `cubic-bezier(0.2,0,0,1)` and emphasized `cubic-bezier(0.8,0,0.2,1)`.

There is no cursor blink, thinking shimmer, card expand animation or smooth scroll, so 1:1 means not adding any of them. Scrolling is pinned within 24 px of the end and is always instant.

### 3.2 Why A

| | A: bundle in `QWebEngineView` | B: QML | C: Widgets |
|---|---|---|---|
| Fidelity | Exact: same DOM, CSS, motion, markdown, highlighting, IME and ARIA | High for layout; text, markdown and highlighting differ | Lowest |
| Effort (UI only) | about 14 days | 45-60 days | 55-75 days |
| Size | Qt WebEngine and its dependencies (P0 measures it) | +30-45 MB | ~0 |
| Later UI changes | a pinned bundle bump | redone by hand | redone by hand |

### 3.3 Hard requirements P0 must prove

1. **Size.** Measure the real unpacked and zipped size that QtWebEngine and its dependencies add to S.A.K.'s release layout.
2. **Nothing written outside the app folder** (D-C9).
   - Snapshot `%APPDATA%`, `%LOCALAPPDATA%`, `%TEMP%`, `%USERPROFILE%`, `HKCU` and `ProgramData` before and after a chat session, and check crashpad.
   - The profile is an explicit off-the-record `QWebEngineProfile`; `defaultProfile()` is never touched.
   - Any path Chromium insists on goes below the app's data directory.
3. **The sandbox stays on when elevated.** `--no-sandbox` is a no-go. If the sandbox cannot run elevated, P0 works out the safe configuration and reports it before anything else proceeds.
4. **The page is local-only.**
   - A custom `sak-chat://` scheme serves only the compiled-in `.qrc` bundle.
   - A request interceptor refuses every other scheme and host.
   - The CSP is strict: `default-src 'none'`, with nonces.
   - Navigation and `window.open` are refused; links go out through the host.
   - DevTools are off in release.
   - `QWebChannel` exposes only the bridge object.
5. **Accessibility.** `scripts/test_accessibility_audit_runner.ps1` sees the chat, and NVDA does too if it is available.
6. **No GPU or an old GPU.** The software-rendering fallback works.
7. **Startup time and memory cost.** The view is created lazily, on the first open of the AI tab (`scripts/check_startup_budget.ps1`).
8. **Toolchain.** The QtWebEngine module for Qt 6.12 is installed under the lane's own prefix (`W:\lchat-*` or `C:\l\lchat-*`), never into the shared toolchain. The report states what CI's Qt install would need; CI is not edited yet.

Also checked:
- `QtWebEngineProcess.exe` runs inside S.A.K.'s Job.
- The program manifest must extend to `.pak` and `icudtl.dat`, since those are loaded by path.
- Window shortcuts still reach the main window when focus is in the view.
- Whether WebEngine works offscreen, for tests.

### 3.4 Theming, focus and security

- **Theme.** `AiChatTheme` maps the `sak::ui` tokens (`include/sak/color_constants.h`, `usingDarkUiTheme` in `include/sak/style_constants.h`, the app font) to the CSS variables the bundle reads. It re-injects them when the theme changes.
- **Focus.** `QWebEngineView` is a normal QWidget in the tab chain. The composer owns its keys. Unhandled keys reach the main window; any that are swallowed are forwarded through a bridge message.
- **Bridge.** It refuses unknown or oversized messages, and any message that names a key field. Everything sent to the page goes through `redactSecrets`. UI state saved by the page goes to the session folder through `no_follow`, never to Chromium storage.

---

## 4. Target architecture (C++)

```
 +-------------------------- src/gui/ai_chat/ ---------------------------------+
 | AiAssistantPanel (thin) -- AiChatWebView (QWebEngineView, lazy)             |
 |      |                     AiChatSchemeHandler, AiChatRequestGuard          |
 |      |                     AiChatTheme (sak::ui -> CSS variables)           |
 |  AiChatController ---- AiChatBridge (QWebChannel object)                    |
 |   (routes messages, 16 ms delta batcher)  AiWebviewProtocol (encode/decode) |
 |   status row -> main window status bar (L13 mechanism, D-C11)               |
 +------|----------------------------------------------------------------------+
        | AiAgentEvent (GUI thread)            ^ commands (send/steer/stop/decide/answer)
 +------v-------------------- src/ai/agent/ -----------------------------------+
 | AiAgentSession  AiTurnLoop  AiSteeringQueue  AiConversation (items+reducer) |
 | AiCompaction  AiObservationPack  AiToolScheduler  AiRepeatGuard             |
 +---|----------------------|-------------------------|-----------------------+
 +---v--- src/ai/approval/ -+    +--------v--- src/ai/tools/ ----+   +------v---- L4c (src/ai) ------+
 | AiPermissionEngine (pure)|    | AiToolRunner (settles EVERY    |   | ModelClient, ModelTransport   |
 | AiApprovalService (async)|    |  call) -> existing dispatcher, |   | wires, TurnHistoryStore       |
 | UnattendedSession (L4c)  |    |  broker, leases, MCP gateway,  |   | ModelCredentialStore (vault)  |
 | AiRestorePointService    |    |  workflows, subagents, skills  |   | ModelPriceBook, ChatSpendCap  |
 +--------------------------+    +--------------------------------+   +-------------------------------+
```

### 4.1 Layers

| Layer | Classes (each file 1,500 lines or fewer) | Threading |
|---|---|---|
| Conversation model (H1) | `AiAgentEvent` (a `std::variant` of the events), `AiTranscriptItem` (userMessage, agentMessage, reasoning, toolCall, workflow, subagent, notice, error), `AiConversation` (ordered items plus `apply(event)`), with a JSON codec matching the bundle's schema | Plain data |
| Approval (H2) | `AiPermissionEngine`: pure `judge(query, mode) -> {verdict allow/ask/deny, settledBy, choices}` in the fixed order (forbid, mode deny, catastrophic or obfuscated, sensitive package, policy, lease, read-class session rule). `AiApprovalService`: `request() -> id`, emits `approvalRequested`; `decide(id, choice, feedback)` re-judges, then resolves. Pending gates persist through `AiHumanGateStore`. It absorbs L4c's `UnattendedSession` unchanged. `AiRestorePointService` runs the broker on a worker (fixes D2). | GUI thread. No thread ever waits on a user. |
| Turn engine (H4) | `AiAgentSession`, `AiTurnLoop` (Requesting -> AwaitingModel -> Judging -> AwaitingApproval -> RunningTools -> Continuing -> Finalizing; one `finalize`), `AiSteeringQueue`, `AiToolScheduler`, `AiCompaction`, `AiObservationPack` | GUI thread, event-driven, never blocks |
| Tool runner (H3) | `AiToolRunner` (`run()` settles exactly once: output, error, cancelled or interrupted), family handlers | Workers through the existing runners; results by queued signal |
| View (UI1) | `AiChatWebView`, `AiChatSchemeHandler`, `AiChatRequestGuard`, `AiChatBridge`, `AiWebviewProtocol`, `AiChatTheme`, `AiChatController` | GUI thread |

### 4.2 Seams into L4c

- Requests carry a vendor id and no key. Text deltas pass through the 16 ms batcher, and tool calls come only from a complete response (L4c D11).
- `ModelTransport` retries become `turnRetry`. Failures become `turnCompleted{failed, errorKind}`, with errorKind one of auth, quota, rate_limited, server, context_overflow, spend_cap or stalled. **Only `auth` touches the key state.**
- `ChatSpendCap` is checked before each request. A refusal ends the turn with `spend_cap` and offers a "Raise the cap..." action.
- The vault passphrase is asked natively before the first request of a run, never mid-turn.
- The model palette is fed from L4c's picker seams. "Set up a provider" opens L4c's Accounts dialog, which stays native.

---

## 5. Host profile for the chat UI bundle (phase M1, in the reference repo)

The UI is the reference's. What S.A.K. changes is data, delivered by a host profile in the `init` message:

- **Transport.** A `QWebChannel` host bridge beside the bundle's existing host kinds.
- **Modes.** The host declares them: "Chat and Research", "Assisted" and "Unattended". Shift+Tab cycles only Chat and Assisted; Unattended is reached only by choosing it.
- **Brand (D-C12).** "AI Assistant" and the S.A.K. mark **replace** the harness product's brand text, logo, assets, page title and ARIA strings, in every l10n table. For example, "{assistant} wants to ...". Meta Muse model and agent labels stay exactly as they are. No string, asset, file name, comment or source map in the S.A.K. build names the harness product.
- **Hidden surfaces:**
  - git, team, voice, tab completion, image generation, best-of-N, schedules;
  - the file-restore menu items;
  - the code-block Insert and Apply buttons (Copy stays);
  - workspace-file mentions (`@` lists S.A.K. context sources instead);
  - sign-in screens;
  - the composer's own status and cost strip (D-C11).
- **Excluded from the build, not only hidden (D-C19, D-C21).** Team, devices, fleet, remote, runners, accounts, estimator, companion, agents and roles, the agent selector and personas. They are tree-shaken from S.A.K.'s bundle with their strings and assets. M1 records the size before and after, and lists every borderline component with a proposal to cut it.
- **The selection chain (D-C20):** provider, then model, then effort, then thinking. Each control is fed by the host from L4c's capability data, and a control the model lacks is hidden.
- **Item details:** an "elevated" badge on tool rows; the restore-point result as a notice; workflow phases as `workflow` rows plus todos.
- **Theme tokens.** S.A.K.'s light and dark tokens are mapped in.
- **Protocol export.** The protocol is exported as JSON Schema with a protocol version, which H1's codec test validates against.
- **Build output.** An S.A.K. build entry with its own size budget, its own screenshot scenes, and a release asset `sak-chat-ui-<ver>.zip` with no source maps. UI1 vendors it, pinned by SHA-256 with its provenance.

Approvals are inline cards, never modal. Assisted offers Allow once and Reject with feedback. Focus moves to the card, never to a button a stray Enter could press. An approval waiting in the background calls `QApplication::alert(window)` (fixes D13).

Modal by design, and only these: turning on Unattended (one native dialog for the danger confirmation and the restore-point question), the vault unlock, and the Accounts dialog.

---

## 6. Phases

Every phase passes the AGENTS.md commit gate:
- build exit 0 with fresh binaries on a test PC, never this workstation;
- tests run as a standard-user scheduled task;
- break-every-fix drills: the mutant is built, goes red, is restored byte for byte, and goes green;
- the clang-tidy ratchet with zero new findings;
- lizard (CCN 10 or less, 70 lines or less);
- error-message uniqueness;
- the accessibility patterns, the startup budget, the secret scan and ASCII docs.

`SAK_TEST_ALLOW_REAL_HARDWARE` is never set. Every phase invalidates Partition Manager code-digest evidence; recertification before the release tag is noted once here.

| Phase | Content | Size (agent-days) | Timing |
|---|---|---|---|
| P0 | Web view spike on testpc2 or testpc1: section 3.3, go or no-go with numbers | 3 | now |
| M1 | Host profile (section 5), under the reference repo's own gates | 6 | now |
| H1 | `AiAgentEvent`, `AiTranscriptItem`, `AiConversation`, the protocol codec, and a schema check of every encoded message. New files and their own test target. | 4 | now |
| H2 core | `AiPermissionEngine` with a table test across modes, tool classes and flags; `AiApprovalService`; `AiRestorePointService`. New files and their own test target. Panel call sites come after L4 merges. | 6 | engine now |
| H3 | `AiToolRunner`, which settles every call (D1), and the family handlers. Removes `invokeOnGuiThreadBlocking`, the semaphore marshal (D3) and the per-response cap. Ports the tool-dispatch tests. | 9 | after L4 merges |
| H4 | Turn engine, steering queue (D4-D6), single finalize, cancel (D7, D9, D11), errorKind, spend-cap and retry hooks | 8 | after L4 merges |
| UI1 | The chat view (section 4.1 View), the vendored bundle, CMake WebEngineWidgets and WebChannel, the program manifest extended to the exe and resources, licenses (section 7), the branding gate's bundle scan (D-C13), lazy creation, the status row moved to the main bar (D-C11). Replaces `AiTranscriptView`; approvals become cards. UI1 builds on FLOWS2's addPage seam (D-C28). | 9 | after H4 and M1 |
| H5 | Workflows, subagents, question cards, todos (path G gone) | 7 | after UI1 |
| H6 | Item log, fork, rewind, approval resume (D12) | 4 | after UI1 |
| H7 | Manual and automatic compaction (F1), context meter (D16), observation packing and recall. **Auto-compaction evaluation (F1 ruling):** port the reference's paired efficiency evaluation (its task set, capability floors and held-out tasks) and run it on S.A.K.'s port. Each task runs twice with the same model and the same seed of tool results: once with auto-compaction on, once manual-only. It measures task success against the reference's floors, tokens and cost, turns, and recall of facts from before the compaction. The run uses a test PC and the capped live keys, with the cheapest suitable models from at least two vendors. A pass flips the latch in `ai_harness_constants.h`, with the evidence in this plan and RELEASE_READINESS. A fail keeps compaction manual-only and is reported with the numbers. | 8 | after H4 |
| H8 | Guarded `web_fetch` | 3 | after H3 |
| F | Panel down to a thin host, file-size check, docs, VM smoke with a capped real model run. The owner authorizes deleting `ai_transcript_view`. | 3 | last |

**Drills,** each separately:

| Phase | Drill |
|---|---|
| H1 | A required field dropped from an encoded event goes red; an unknown event kind accepted goes red |
| H2 | A per-step prompt re-added in Unattended goes red; an "always" choice for a command in Assisted goes red; the catastrophic refusal removed goes red; the re-judge after the answer skipped goes red |
| H3 | Settling skipped on Stop goes red (D1); a call settled twice goes red |
| H4 | A double finalize goes red; dropped steering goes red; Stop in the continuation gap missed goes red; a 500 changing the key state goes red |
| UI1 | The CSP widened to https goes red; the interceptor allowing a host goes red; a persistent profile goes red; a bridge message with a key field accepted goes red; the harness product's name planted in the bundle goes red in the branding gate; the host-to-webview codec (`AiWebviewProtocol`) emitting, or accepting, a backend other than modelApi goes red (D-C26; moved here from H1, whose agent events carry no backend field) |
| H4 | The harness product's identity planted in an assembled system prompt goes red (D-C18) |
| H6 | A resumed approval not re-judged goes red; a rewind that discards source log entries goes red; a fork that writes into its source goes red; the item log writing through a junction out of the app folder goes red; the cursor record dropped goes red; an old chat not read-only goes red; a turn running at close left running after restore goes red |
| UI1/H4 | Selection chain (D-C20), each drilled: effort shown for a model without effort support goes red; the model kept after a provider change goes red; the selection written outside the app folder's settings goes red; a mid-run change applied to the running turn goes red |
| H7 | Each separately, each run red then green: batch 1, the cooldown ignored; a failure's refusal not kept; the latch read as on; a tail cut inside a turn; a fork cut before the latest compaction accepted; a replay keeping items from before the latest compaction (a later compaction bringing back what an earlier one summarized); the harness product's identity in a compaction prompt (D-C18); a non-text kept_from_turn accepted; the meter's thresholds swapped; packing never packing after two whole sends; the under-half rule dropped; a recalled page outside its untrusted frame; a fixed recall marker. Batch 2: the summary request carrying tools; capabilityFor without the price book's facts; an overflow offering no Compact; a message sent during a compaction not queued; Stop leaving the compaction running; the latch bypassed; the overflow's re-send repeating the user's words; the vendor's chain kept after a compaction; the meter ignoring the output tokens; reasoning replayed to another model. LiveKeyVault: the key-shape check dropped; the vault folder kept. Batch 3: the recall criterion dropped; the floor not enforced; engagement not required |

**Risk:** P0 medium (sandbox when elevated, hidden writes); H2 and H3 high; H4 high; UI1 medium (packaging, manifest, release contract); the rest low to medium.

---

## 7. Licensing (planned here, landed in UI1)

- **No attribution is needed for the reference harness** (D-C15).
- **Third-party packages in the chat UI bundle** keep their notices under their own names. The current list:
  - react and react-dom (MIT);
  - react-markdown and remark-gfm (MIT);
  - the mdast and micromark family (MIT);
  - highlight.js (BSD-3-Clause);
  - zod (MIT);
  - entities (BSD-2-Clause);
  - `@ungap/structured-clone` (ISC).

  The exact list is regenerated from the vendored bundle's own notices file at each bump.
- **QtWebEngine and Chromium.**
  - QtWebEngine is licensed like the rest of Qt (LGPLv3 here).
  - Chromium's third-party notices are generated from Qt's `qtwebengine` source package (its license files), and every package that carries QtWebEngine carries them.
  - Proprietary codecs stay off, as in Qt's prebuilt binaries.
- **Gate work in UI1:**
  - Add `## Qt WebEngine (Chromium)` and `## Chat UI bundle components` to `THIRD_PARTY_LICENSES.md`.
  - Add both names to `$requiredSections` in `scripts/check_third_party_licenses.ps1`.
  - Stage the Chromium notices file in the release layout, and refuse a package with QtWebEngine and without it: `scripts/stage_portable_release.ps1` (`test_stage_chromium_notices`).
  - Nothing is added before the binaries ship: a notice for something not shipped would be a false claim.

---

## 8. How the plan honors the owner's rulings

| Ruling | How |
|---|---|
| Unattended: one danger confirmation and one restore-point question, up front; no per-step prompts; at most one UAC; catastrophic refused | L4c's `UnattendedSession`, absorbed unchanged by `AiApprovalService`. The engine returns allow or deny, never ask, for the rest of the session. A catastrophic step is a tool error plus a notice, and never reaches the broker. Drilled in H2. |
| Assisted asks before every command | The verdict for every command-class call in Assisted is ask; there is no session rule for commands (drilled) |
| Keys only in the vault on the drive | L4c D15 unchanged. Keys never reach the page, the bridge, page state, logs or traces. |
| Temp only inside the app folder | Off-the-record profile; any Chromium path below the data directory; proven by P0's snapshots |
| Panel status in the main status bar | D-C11 |
| S.A.K. branding only | D-C12 to D-C14 and D-C18, the branding gate, and its UI1 drill |
| AGENTS.md | "The GUI has no commands"; "Fail closed, no fallbacks" (unknown bridge messages refuse and say so); "Nothing weird" (lazy WebEngine, no network until the user sends); "Every dependency at latest stable" (WebEngine is Qt's own version) |
