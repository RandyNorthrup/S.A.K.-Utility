# AI providers and sign-in: design (v0.9.4, lane L4)

Status: APPROVED DESIGN, in build (phases P0-P6, section 8). Written 2026-11-16 on branch
`v094-l4-ai` from main f2c45ff9. Owner request (2026-11-16): "we need the expanded support for all
of the different providers and the ability to login with the browser or cli or whatever its
called". The owner's answers to the design questions are section 0; they win where the body text
below still reads as a proposal.

## 0. Owner decisions (2026-11-16)

| # | Decision | Where it lands |
|---|---|---|
| D1 | Each vendor's live model list, filtered to models that support tool calls. The GPT-5.6-only rule (2026-07-30) is retired. | 4.5 |
| D2 | Bedrock and Vertex: yes, through CLI tokens (and Bedrock's own key / IAM Identity Center). No Google OAuth. **The CLI-token part is replaced by D16.** | 3, 3.2, P5 |
| D3 | Sign in with ChatGPT: build it. The coordinator read OpenAI's Sign in with ChatGPT Terms (effective 2026-11-04) in the owner's browser: S.A.K. qualifies, no flag. The terms' conditions are requirements R-SIWC-1..8 (4.7). | 4.4, 4.7 |
| D4 | Azure device-code sign-in: yes. The coordinator registers the Entra app at P5; S.A.K. reads the client id from configuration (`data/config`, key `ai/azure_entra_client_id`) and the route is hidden while it is empty. The settings to register are in 4.8. | 4.8, P5 |
| D5 | az, aws and gcloud refreshing their own caches in the user profile is acceptable. **Replaced by D16.** | 3.2 |
| D6 | No Claude or Gemini subscription sign-in, and no external-agent handoff. | 3.1, 3.2 |
| D7 | A portable passphrase vault in the app folder that travels on the drive; "Remember on this PC" (DPAPI) is an option per credential. **Replaced by D15.** | 4.3 |
| D8 | Per-chat dollar cap, default $1.00, adjustable. | 4.5 |
| D9 | Capped live run: OpenAI key only, copied to the test PC for the run and deleted after; cap $10. | 6 |
| D10 | Plain `http://` to a LAN Ollama or LM Studio: opt-in per endpoint, with a warning. Loopback HTTP and HTTPS need no opt-in. | 4.6a |
| D11 | Streaming on: the reply shows as it arrives; tool calls still run only from a complete response. | 4.2 |
| D12 | The rail title becomes "AI Assistant". | 5 |
| D13 | Meta (Muse models on the Meta Model API) is a full vendor (owner, 2026-11-16). Meta's separate Llama API is gone: `llama.developer.meta.com/docs/` now redirects (302) to `dev.meta.ai/docs/`, and a third-party provider doc records the Llama API preview (`api.llama.com`) retired on 2026-07-06. | 3, 3.3 |
| D14 | Live runs extend to six vendors (owner via the coordinator, 2026-11-18): the owner gave temporary (30-day) API keys for OpenAI, Anthropic, Z.ai GLM, OpenRouter, Gemini and Meta in the untracked `temp\creds.md`. Cap about $2 per vendor, $10 for OpenAI; cheapest suitable model, fewest calls; stop on any unexpected charge. Z.ai joins as a Chat-family vendor (P2c; its Anthropic-compatible endpoint is not used). The live round (P6a) runs right after P2, before P3. Each live-tested vendor is recorded in RELEASE_READINESS as "live-tested <date>". | 3, 6, 8 |

| D15 | Credential storage (owner, 2026-11-19; replaces D7). The app folder's vault, `data/credentials/model_vault.sakvault`, is the ONLY place S.A.K. stores a model credential (API keys, OAuth and refresh tokens, sign-in results): never DPAPI records, the Credential Manager, the registry, %APPDATA% or %LOCALAPPDATA%. By default it has no passphrase: the keys are stored in it plainly, so they work on any PC with nothing to type, and the settings say plainly that anyone with the drive can read them; the file keeps the current user's DACL where the volume stores ACLs. An optional passphrase (PBKDF2-HMAC-SHA256 at 600,000 iterations, AES-256-CBC + HMAC-SHA256, versioned header) is unlocked once per run the first time AI is used; turning it on re-encrypts the keys, turning it off asks for the passphrase and stores them plainly again; Reset vault always, no recovery. "This session only" stays memory-only. v0.9.3's `openai_api_key.dpapi.json` moves into the vault automatically with a one-line notice (written, read back, then deleted through `sak::no_follow`); on a PC where it does not decrypt it is kept unchanged for its own PC (one notice a run), and a new OpenAI key saved in the vault retires it once the write is read back. A key is in memory only while it is needed for the run. **Its notice is amended by D18.** | 4.3, 4.7, 5 |
| D16 | The CLI routes, "drive-only" (owner, 2026-11-19; replaces D5 and D2's CLI part). The az, aws and gcloud token routes are dropped entirely, with no "use this PC's sign-in" option. Azure is an API key or Entra device code; AWS Bedrock is its API key or IAM Identity Center device code; Vertex is the express-mode API key only, and only once a live run verifies it, otherwise it is out of v0.9.4 (P5 decides). | 3.1, 3.2, 4.1, 8 |
| D17 | Unattended Full Access, once per session (owner bug U1, 2026-11-19, as amended the same day; the CHAT lane's findings added the last two refusals). In Unattended only: one danger confirmation and one restore-point question when the technician turns it on (the restore point made then, before any change; a failed one asks to continue once), at most one UAC prompt (the elevated helper held for the session by a no-op keepalive inside its idle window, `kHelperTimeoutMs` unchanged for every other caller, retired when the session ends), and no per-step approval (the sensitive-package prompt included); hard policy denials still deny and workflow input questions stay. REFUSED with no prompt, a tool error (verbatim the CHAT lane's: "refused in Unattended; switch to Assisted to run this" for a catastrophic step, "refused in Unattended: its content cannot be inspected; switch to Assisted to run this", "refused in Unattended: it drives another app or the clipboard; switch to Assisted to run this") and a one-line chat notice, the run going on: every catastrophic_change step (disk erase/format/wipe, partition changes, boot settings, deleting backups or shadow copies), every command the policy cannot inspect (encoded, a script file, downloaded and run, unclassified), and every Win32 desktop-input and clipboard tool; none reaches the broker, a runner or the MCP pool. The session ends on leaving Unattended, a new chat or closing S.A.K.; nothing about it is stored, so re-entering or a resume after a restart asks again. Assisted is unchanged (a confirm per command, catastrophic ones with their own). Built as one headless class, `sak::ai::UnattendedSession`, which the 0.10.0 chat calls; the old panel is not wired (it is replaced). | 9a |
| D18 | Saying the v0.9.3 key move plainly (owner, 2026-12-08; amends D15's notice). The move stays automatic. When S.A.K. moves the key as it starts, into a vault with no passphrase (the default), the notice says that anyone with the drive can read the moved key and that a passphrase can be set in AI Accounts; it is shown once on the chat page and kept in the AI log. When the move happens as the vault is unlocked in AI Accounts, the notice there says the vault's passphrase protects the key. Asking before the move (a prompt) is a v0.10.1 item. | 4.3 |

Primary source, per the owner: prior research (MIT, same owner, TypeScript), which already
settled provider wire formats, quirks, prices, sign-in and terms. Every decision below names the
part of that research it comes from; the wire captures it recorded are kept, redacted, under
`tests/fixtures/ai_vendors/`. Vendor documentation was re-read on 2026-11-16 only to confirm terms
and to cover what that research does not (Vertex, Bedrock, the CLI token routes); section 9 lists
where prior research and the vendors' current pages disagree.

Words used here. A **model vendor** is a company or server that runs models (OpenAI, Anthropic,
Ollama, ...). This is NOT the existing "provider" of `resources/ai/providers/providers.json`, which
is an MCP tool source served by `AiProviderGateway`. New code uses "model vendor" / `ModelVendor*`
names so the two never share a word in the code.

---

## 1. Today's model path (main f2c45ff9)

One vendor, one wire, one credential.

| Concern | Where | What it does today |
|---|---|---|
| HTTP client | `src/ai/openai_responses_client.cpp` | Fixed origin `https://api.openai.com` (:27); 120 s transfer timeout (:28); key must be 20+ chars (:33, :1140-1142); response body capped at 64 MiB (:39, :1207-1253) |
| Wire | same, `createResponse` :904-932, `buildResponsePayload` :1171-1183 | Responses API, `POST /v1/responses`, **non-streaming**: one JSON body back, no SSE anywhere in the tree |
| Request fields | same :814-888 | `instructions`, `input` (string or item array :814-833), `reasoning.effort` (:835-843), `previous_response_id`, `safety_identifier`, `truncation`, `prompt_cache_key` (:858-879), `tools` + `parallel_tool_calls:false` (:881-888) |
| Tools offered | same :414-431 (`strict:true`, `additionalProperties:false`), :782-812 (13 local tools), :845-856 (hosted `web_search_preview` when enabled) | |
| Response parse | same :974-1018, :117-277 | `function_call` items (a call missing call_id or name poisons the whole response, :203-216), message text, URL citations, usage; any status other than `completed` fails closed (:143-201) |
| Auth header | same :1144-1161 | `Authorization: Bearer <key>`, TLS 1.2+, same-origin redirects only (:892-898) |
| Model list | same :934-955, :1066-1088 | `GET /v1/models`; ids only, sorted |
| Model allowlist | `include/sak/ai/ai_model_catalog.h:15-28` | Owner ruling 2026-07-30: GPT-5.6 sol/terra/luna only; `onModelsReady` filters the live list to these (`src/gui/ai_assistant_panel.cpp:13734-13760`) |
| Context window | `src/gui/ai_assistant_panel.cpp:429-484` (constants near :313) | Hard-coded table by model-name prefix |
| Request types | `include/sak/ai/openai_response_types.h` | `OpenAIResponseRequest` (carries `api_key`), `OpenAIResponseResult`, `OpenAIFunctionCall`, `OpenAIFunctionOutput` |
| Chat turn | `ai_assistant_panel.cpp` `buildChatRequest` :13268, `applyContextWindowPolicy` :13288 (truncation disabled, per-session `prompt_cache_key`), `startChatRequest` :13312 | |
| Tool loop | `onResponseReady` :13583, `handleResponseToolCalls` :13604, `continueAfterToolCalls` :9122, `buildToolContinuationRequest` :9135 | Continuation sends only `function_call_output` items plus `previous_response_id`: the conversation lives **on OpenAI's server** |
| Session reload | `loadSessionTranscript` :9500-9520 | Restores `previous_response_id` from the transcript (`AiConversationStore::latestAssistantResponseId`) |
| Tool-call routing | `src/ai/ai_tool_call_router.cpp:51-118`, `src/ai/ai_tool_turn.cpp` | Consume `OpenAIFunctionCall`, produce `OpenAIFunctionOutput` |
| Subagents | `include/sak/ai/ai_subagent_runner.h:118-162` (`IAiModelClient`), `src/ai/ai_openai_model_client.cpp` (worker-thread adapter, 300 s timeout :20, continuation by `previous_response_id` :237-252), factories at `ai_assistant_panel.cpp:10573-10585` and :11513 | |
| Tokens | `src/ai/ai_token_usage_tracker.cpp:70-105` | Reads Responses `usage` (input, cached, output, reasoning, total); shown in the status line (`statusDetails` :3921) |
| Cost | none | No prices anywhere; no dollar figure is shown |
| Key storage | `src/ai/ai_credential_store.cpp` | DPAPI current-user with fixed entropy `SAK Utility/OpenAI API Key/v1` (:48, :238-275); file `data/credentials/openai_api_key.dpapi.json` (:410, `src/ai/ai_paths.cpp:12-14`); DACL restricted to the user on NTFS (:281-356); saved automatically once `/v1/models` accepts the key (`onModelsReady` :13748) |
| Key UI | `onLoadApiKeyClicked` :13022-13089, `loadRememberedApiKey` :4869 | One password box; load / clear |
| Redaction | `src/ai/ai_secret_redaction.cpp:24-73`, `CredentialStore::redactSecrets` | `sk-...`, Google `AIza`, AWS key ids, Bearer tokens, secret-named keys |

Findings while mapping (to fix in phase P0, section 8):

- **F-L4-1.** `ai_credential_store.cpp` writes with `QSaveFile` (:318) and deletes with
  `QFile::remove` (:347, :551) inside the data folder. The 2026-11-11 ruling (AGENTS.md, "Elevated
  code never follows a link") requires `sak::no_follow` for every write and delete there. The
  conversation store does the same (`ai_conversation_store.cpp:467, :580, :1125, :1813, :1859`).
- **F-L4-2.** Redaction knows no `xai-`, `gsk_`, `fw_` or JWT shapes, and cannot redact a key with
  no prefix (Mistral, Azure: random 32-char strings) except by the name of the field holding it.

---

## 2. What prior research already settled (and what S.A.K. takes from it)

| Decision | Where prior research settled it | S.A.K. adopts |
|---|---|---|
| One canonical request (Responses-shaped), adapters only at the wire | its plan, decision D74; its wire codecs | Yes. S.A.K.'s canonical shape is the existing `OpenAIResponseRequest`/`Result`, so the tool-call router, tool turn, human gate and redaction see the same structs as today |
| Five wire families: responses, chat, anthropic, gemini, ollama | its providers list of wire families | Yes, plus a sixth, `bedrock-converse` (prior research has no Bedrock) |
| Vendors as data rows; quirks as data | its provider presets: the format-quirks shape, the per-family quirks table and the preset rows | Yes, as `resources/ai/model_vendors.json` |
| A vendor is listed only once its wire is captured (rule 13) | its presets' wire-capture flag and its capture certification notes | Yes: no fixture, no picker entry |
| Credentials bound to their exact origin; HTTPS only, HTTP only to loopback | its credential record; D74 | Yes |
| Capability facts are tri-state with a source; a price never proves a feature; a model without confirmed tool calling is listed but refused for tool turns | its capability record and provider registry; its provider-truth certification notes | Yes |
| Prices: vendor list where it prices, else a vendored hash-pinned models.dev snapshot, else user-entered; never fetched from a third party at run time; integer micro-USD | its price card; its vendored, hash-pinned models.dev snapshot; its USD helpers | Yes |
| Retry tables per wire; quota errors never retried; Retry-After honored; definite-refusal statuses | its retry policy; its provider-refusal rules and their certification notes | Yes |
| Bounded calls 30 s; streams use a 300 s idle deadline renewed only by a decoded event | its stream-timeout certification notes; its deadline constants | Yes |
| Tool-call ids rewritten per wire (Anthropic charset, chat 64 chars, Mistral 9 alnum), deterministically | its shared codec helpers (the call-id rewrite) | Yes |
| Reasoning replayed only to the same model on the same vendor | its Anthropic codec; its presets' reasoning-replay rule | Yes |
| Subscription sign-in only through vendor-sanctioned flows; never read another app's client or tokens | D74; its ChatGPT and Codex research notes; its account policy | Yes |
| ChatGPT plan through OpenAI's Sign in with ChatGPT (SIWC) | its ChatGPT subscription sign-in and subscription registry; the same notes (2026-10-17) | Yes, with the four corrections to it in section 9 |
| Claude Pro/Max and Google consumer sign-in: not offered | its account policy (the anthropic `claude-plan` and google `consumer` rows) | Yes |
| Live runs capped in requests, settled dollars and "uncertain" dollars; keys on stdin only | its capped live-run budget and key helpers and their notes | Yes |
| Recorded, redacted per-vendor wire captures replayed with no network | its per-vendor capture folders; its codec and loopback-fetch unit tests | Yes |

Not taken: prior research's password vault and web logins (unrelated), its rate-limit pacing
buckets (S.A.K. runs one turn at a time), auto-compaction (S.A.K.'s owner rule is explicit
compaction and no silent truncation, `ai_assistant_panel.cpp:13288-13310`), and exact token-count
calls (its presets' exact-count flag; the owner removed live token-count POSTs on 2026-10-24,
RELEASE_READINESS "AI package").

---

## 3. Vendors: API, models, prices, sign-in

Checked 2026-11-16 unless a date from prior research is given. "Fixture" = a capture folder from
prior research that can seed S.A.K.'s decoder tests.

| Vendor | Wire (S.A.K. family) | Tools | Models list (window / price fields) | Price source | Sign-in S.A.K. offers |
|---|---|---|---|---|---|
| Meta (Meta Model API) | Responses `https://api.meta.ai/v1/responses` (responses); `tool_choice` accepts only `auto` (capture `tests/fixtures/ai_vendors/meta/0-first-call-with-tools.json`) | function (prior research sends `strict:false`) | `/v1/models` (none / none; prior research lists `muse-spark-*` only) | Meta's price page, carried as preset data (as prior research carried it, read 2026-09-22; re-read 2026-11-16, 3.3) | API key (`Authorization: Bearer`) |
| OpenAI (API) | Responses `/v1/responses` (responses) | function, strict | `/v1/models` (none / none) | models.dev snapshot | API key (today) |
| OpenAI (ChatGPT plan) | Responses, `stream:true`, `store:false`, no `previous_response_id`, no `max_output_tokens`, no hosted tools | function | `/v1/models` with the plan token, returns a `models` array | none: plan usage | **Browser: Sign in with ChatGPT** (OAuth PKCE, loopback) |
| Anthropic | Messages `/v1/messages` (anthropic) | `tool_use`/`tool_result`, strict supported, `disable_parallel_tool_use` | `/v1/models` (`max_input_tokens`, `max_tokens`, capabilities / none) | snapshot | API key only |
| Google Gemini API (AI Studio) | `generateContent` / `streamGenerateContent?alt=sse` (gemini) | functionDeclarations, parallel calls cannot be disabled | `/v1beta/models` (`inputTokenLimit`, `outputTokenLimit` / none) | snapshot | API key |
| Google Vertex AI | same family, regional `aiplatform.googleapis.com` path | same | publisher models (not captured) | snapshot (`google-vertex`) | **Out of 0.10.0** (L4c, 2026-11-22): D16 allows only the express-mode API key and only once a live run verifies it; no such key exists, so nothing is built beyond the origin-kind seam (`ModelOriginKind::GcpProject`) and the row stays `fixture` false |
| Azure OpenAI / Foundry | v1 `https://<res>.openai.azure.com/openai/v1/responses` (responses); `model` = deployment name | function, strict | deployments via ARM (not captured) | snapshot (`azure`); Azure retail price API exists but meter names do not map cleanly | API key (`api-key` header); **device code** (our own Entra app registration, D4, 4.8); no CLI route (D16) |
| AWS Bedrock | Converse / ConverseStream, SigV4, AWS event-stream binary (bedrock-converse) | toolSpec, strict flag | ListFoundationModels (none / none) | snapshot (add `amazon-bedrock`); AWS bulk price list is 18 MB, not fetched | Bedrock API key (Bearer); **device code: IAM Identity Center** (sso-oidc's own public-client registration, no app registration of S.A.K.'s); no CLI route (D16). Built in P5 part 2 (L4c, landed 2026-11-22) from AWS's documented shapes; `fixture` false until S.A.K. records a capture |
| OpenRouter | Chat Completions (chat); Responses is beta | function, strict via json_schema | `/api/v1/models` (`context_length` / `pricing`) | vendor list | API key; **browser: OAuth PKCE** returning a user key |
| Mistral | Chat (chat) | function, `parallel_tool_calls` | `/v1/models` (`max_context_length` / none) | snapshot | API key |
| xAI | Responses (responses); chat deprecated on one page; Anthropic-compat deprecated | function | `/v1/models` (`context_length`), `/v1/language-models` (prices in cents per 100M tokens) | vendor list | API key |
| DeepSeek | Chat (chat); Anthropic-compatible also | function; strict only on the beta base | `/models` (`context_window`) | snapshot | API key |
| Groq | Chat `/openai/v1` (chat) | function; strict on select models | `/openai/v1/models` (`context_window`) | vendor list per prior research; Groq's page showed no table on 2026-11-16 | API key |
| Ollama | native `/api/chat` (ollama) or `/v1` | supported; `tool_choice` omitted | `/api/tags` (none) | local, no charge | none (loopback); Ollama cloud uses `OLLAMA_API_KEY` |
| LM Studio | `/v1` chat or responses (chat) | supported | `/api/v1/models` (`max_context_length`, `trained_for_tool_use`) | local | none, optional Bearer |
| Any OpenAI-compatible (llama.cpp, vLLM, custom) | chat | per server | `/v1/models` | local or user price | optional key |

The rows come from prior research's presets (OpenAI, Azure, xAI, Anthropic, Gemini, then
OpenRouter, Groq, DeepSeek, Mistral and the local presets) and its per-vendor research notes
(2026-10-17). Its fixtures exist for openai, anthropic, gemini, openrouter, groq, deepseek,
mistral, xai, lmstudio, llamacpp, ollama (the ones S.A.K. uses are under
`tests/fixtures/ai_vendors/`). None exist for Azure (no wire capture), Vertex or Bedrock: S.A.K.
must capture those itself.

### 3.1 Sign-in methods: what is allowed

| Route | Allowed for S.A.K.? | Settling text |
|---|---|---|
| API key, every vendor | Yes | Standard |
| OpenRouter OAuth PKCE | Yes | openrouter.ai/docs/guides/overview/auth/oauth: "Localhost callbacks are supported on any port." Code expires after 10 min |
| OpenAI Sign in with ChatGPT | **Yes** (D3). The coordinator read the Sign in with ChatGPT Terms (effective 2026-11-04) in the owner's browser on 2026-11-16: they do not restrict SIWC to open-source apps, and S.A.K. qualifies under the conditions written as R-SIWC-1..8 in 4.7 | https://openai.com/policies/sign-in-with-chatgpt-terms/ (403 to automated fetch; read by a person); developers.openai.com/siwc |
| Meta Model API key | Yes | dev.meta.ai/legal/terms-of-service (last updated 2026-10-09) 3.1: "You may not share, sell, or transfer your Meta Model API key with any third party without our prior written permission." The technician's own key in the technician's own copy of S.A.K. is not a transfer; S.A.K. never ships or pools a key |
| Meta "Coding Harness Subscription" (Muse Code) credential in S.A.K. | **No** | Same terms 3.2: the credential "is for use only with the coding harness under your Coding Harness Subscription" and "may not be used to access the Services outside the coding harness" |
| Meta Contributor models (`muse-spark-*-contributor`) | **No** for S.A.K. | Same terms 6.2: "You must not submit sensitive, confidential, or personal information to the Contributor Services." S.A.K. sends a customer PC's logs, paths and screenshots, so Contributor models are filtered out of the list (a hard rule in the Meta preset, not a capability guess); 5.1 says Standard content is not used "to train Meta Models" |
| Reusing the Codex CLI login (`~/.codex/auth.json`) or `codex app-server` auth | **No** | learn.chatgpt.com/docs/app-server: "App-server authentication has never been permitted for commercial or hosted services"; the same page recommends Sign in with ChatGPT. OpenAI Terms of Use: "You may not share your account credentials or make your account available to anyone else." |
| Claude.ai (Free/Pro/Max/Ultra) sign-in in S.A.K. | **No** | code.claude.com/docs/en/legal-and-compliance: "Anthropic does not permit third-party developers to offer Claude.ai login into their own applications, or to route requests through Free, Pro, Max, or Ultra plan credentials on behalf of their users. Moreover, developers may not collect, store, or intermediate Claude.ai credentials or session tokens -- sign-in to a Claude account must complete through Anthropic's own flow." (dash normalized to ASCII). Agent SDK overview: "Unless previously approved, Anthropic does not allow third party developers to offer claude.ai login or rate limits for their products" |
| Driving `claude -p` (Claude Code on the user's subscription) as S.A.K.'s model | **No** (design decision, see 3.2) | Same page allows "an end user from signing in to the unmodified Claude Code binary with their own Claude subscription", which covers the person using Claude Code, not S.A.K. using it as its engine ("rate limits for their products") |
| Google consumer sign-in (Gemini app, Google AI Pro) or reusing Gemini CLI OAuth | **No** | github.com/google-gemini/gemini-cli docs/resources/tos-privacy.md: "Directly accessing the services powering Gemini CLI (for example, the Gemini Code Assist service) using third-party software, tools, or services ... is a violation of applicable terms and policies. Such actions may be grounds for suspension or termination of your account." Gemini CLI was replaced by Antigravity CLI for consumer plans on 2026-06-18 |
| Google OAuth for the Gemini API with our own client | Possible, not proposed | Needs our own Google OAuth client and Google's scope verification before public release (aistudio.google.com/docs/oauth); a dashboard and review process; not built (D2) |
| Azure CLI token (`az account get-access-token`) | **No** (D16, drive-only) | The owner ruled on 2026-11-19 that S.A.K. uses nothing signed in on the PC it runs on; Azure is an API key or Entra device code |
| Entra ID device code with the Azure CLI's client id | **No** (not sanctioned) | No page permits reusing another app's client id; register our own multi-tenant public client (D4, 4.8) |
| AWS CLI credentials (`export-credentials --format process`): **No** (D16); IAM Identity Center device flow: Yes | AWS: the `credential_process` schema "enables any library or tool that supports credential_process to use the AWS CLI's credential resolution process"; sso-oidc RegisterClient "supports only public as a client type" |
| gcloud token for Vertex | **No** (D16) | Vertex is its express-mode API key only, and only once a live run verifies it; otherwise it is out of v0.9.4 (P5 decides) |
| Reading any other tool's token cache files | **No** | Anthropic forbids collecting credentials; Codex says treat auth.json "like a password"; the Azure cache is encrypted. Always ask the CLI, never read its files |
| Several accounts per vendor to stretch limits | **No** | prior research's account-policy rows quote OpenAI, Google, xAI, Groq, OpenRouter "circumvent ... rate limits" clauses; S.A.K. holds one credential per vendor |

### 3.2 The "CLI" route, decided

Two different things are both called "use the CLI":

1. **CLI as a token source** (az, aws, gcloud). S.A.K. would run the vendor's own CLI, which the
   technician signed in to on that PC, and ask it for a short-lived token. **Dropped (owner ruling
   D16, 2026-11-19, "drive-only"):** S.A.K. uses nothing signed in on the PC it runs on. Azure is
   an API key or Entra device code, Bedrock its API key or IAM Identity Center device code, Vertex
   its express-mode API key once a live run verifies it. There is no CLI token source.
2. **CLI as the model** (`codex exec`, `claude -p`, `gemini -p`). The CLI runs its own agent loop
   with its own tools on the PC. Rejected for v0.9.4 for two reasons. Terms: Claude and Gemini
   consumer plans may not back a third-party product (3.1); for Codex the sanctioned path is SIWC,
   which S.A.K. implements directly. Product: the CLI's tools would act on the customer's PC
   outside S.A.K.'s access modes, command guard, human gate and leases, which is exactly what those
   gates exist to stop. Prior research reached the same place: its ACP external-agent table is
   still unwired (milestone M96). If the owner wants it
   later, it would be a separate feature; the owner declined it (D6).

The CLI-token rules this section once carried (a headless token source, no PATH fallback, the
CLIs' own caches, D5) went with the route (D16). Every credential is in the app folder's vault or
in memory for the session (D15).

### 3.3 Meta (Muse models), in detail

Prior research was built on this API, so every fact here comes from it, re-checked on 2026-11-16.

- **Wire.** Responses at `https://api.meta.ai/v1` (prior research's base URL), the same family as
  OpenAI: S.A.K.'s `ResponsesWire` with a Meta quirks row.
  Quirks from the recorded captures: `tool_choice` only `"auto"` (400 otherwise:
  `tests/fixtures/ai_vendors/meta/0-first-call-with-tools.json`); prior research sends
  `store:false` and has no `previous_response_id` (its Meta coverage audit, 2026-10-05: "None of
  them adds ... previous_response_id"), so Meta replays local history like the stateless wires;
  hosted `web_search` is priced separately at $2.50 per 1,000 (same audit, row 15); prompt caching
  is by prefix with `prompt_cache_key` routing (prior research's prompt-cache rule, "a key per
  session lowers the hit rate", so for Meta S.A.K. uses a digest of model + instructions + tools,
  as that research does); retry bounds 4 retries on 429 and 5xx with Retry-After (its record of
  Meta's documented retry limits); an exact input count exists (`/responses/input_tokens`, not used:
  owner ruling 2026-10-24).
- **Models and prices** (dev.meta.ai/docs/pricing-rate-limits, read 2026-11-16, USD per 1 M tokens
  input / cached input / output): `muse-wonder-1.0` 4.00 / 0.20 / 20.00; `muse-spark-1.3`, `-1.2`,
  `-1.1` 1.25 / 0.15 / 4.25; `muse-ember-1.0` 0.10 / 0.004 / 0.50 up to 200 K input tokens and
  0.30 / 0.012 / 1.50 above (the whole request at the higher rate). Context window 1,048,576 for
  the Spark line (prior research); Wonder and Ember windows come from `/v1/models`
  or the models page at capture time. Contributor models are refused (3.1).
- **Disagreement with prior research.** It lists only the `muse-spark-` prefix and its price
  table has only Spark; Meta now also sells `muse-wonder-1.0` and `muse-ember-1.0` (with a long-context
  tier). S.A.K. takes the live list (D1) and the price page.
- **Sign-in.** API key only. Prior research's device-code flow signs the user in to Meta's own
  Muse Code CLI, which is the harness subscription the terms keep inside
  that harness; not used.
- **Fixtures.** Seed from prior research: its Meta tool-round captures (request, status,
  response, including the 400 refusals; now `tests/fixtures/ai_vendors/meta/0-*.json` to
  `3-*.json`) and its Meta request goldens.
- **Terms row** (prior research's account-policy Meta rows): no pooling ("circumvent, violate,
  hack, disable, or evade rate limits", terms 10.1(xii)).

---

## 4. Architecture

### 4.1 Components (new names in `include/sak/ai/`, `src/ai/`)

| Component | Role | Replaces / touches |
|---|---|---|
| `ModelVendorRegistry` + `resources/ai/model_vendors.json` | Vendor rows: id, label, family, origin kind (fixed / azure-resource / aws-region / gcp-project / loopback / custom), auth methods, auth header, key page, models-list spec, quirks overrides, fixture flag, terms row (quote, url, checked date) | New. Port of prior research's presets and account-policy rows |
| `ModelWireQuirks` | Port of prior research's format quirks: output-cap param, tool_choice, parallel flag, reasoning field and replay rule, usage opt-in, cached-usage fields, never-send-empty-tools, strict support, thinking-off form, reasoning format | New |
| `IModelWire` with `ResponsesWire`, `ChatWire`, `AnthropicWire`, `GeminiWire`, `OllamaWire`, `BedrockConverseWire` | Pure encode (canonical request -> bytes + headers) and decode (SSE frames or body -> canonical result, usage, error); no network, no clock | `ResponsesWire` is the existing code moved out of `openai_responses_client.cpp` |
| `ModelTransport` | QNetworkAccessManager; same-origin redirects only, TLS 1.2+, bounded body (64 MiB as today), bounded SSE (frame, total and frame-count limits from prior research's SSE parser), 30 s bounded calls, 300 s stream idle deadline, retry tables, Retry-After, definite-refusal set | Generalizes `OpenAIResponsesClient`'s transport |
| `ModelClient` (QObject) | Same signals as `OpenAIResponsesClient` (`requestStarted`, `requestFinished`, `responseReady(OpenAIResponseResult)`, `modelsReady`, `requestFailed`) plus `responseTextDelta(QString)` | Replaces `m_client` (`ai_assistant_panel.h:1145`); the panel's handlers at :4777-4795 keep their bodies |
| `MultiVendorModelClient : IAiModelClient` | Subagent adapter | Replaces `OpenAIResponsesModelClient` in both factories |
| `ModelCredentialStore` | The app folder's key vault, plain or passphrase-protected (4.3, D15), session-only keys, the one-time move of 0.9.3's key file, single-flight refresh (P4) | Uses `CredentialStore`'s writer; keeps `redactSecrets` as the one redaction entry point |
| `ModelSignIn` | Loopback PKCE (OpenAI SIWC, OpenRouter), device code (Entra, AWS IAM Identity Center) | New. Port of prior research's PKCE, OAuth loopback and ChatGPT subscription sign-in |

| `AwsSigV4Signer`, `AwsEventStreamDecoder` | Bedrock only | New, no prior-research source |
| `ModelCapabilityRecord` | Per model: context window, max output, tool calling, strict tools, effort levels, image/PDF input, hosted web search, price card; each fact yes/no/unknown with a source (catalog < preset < models-list < fixture < user) | Replaces the prefix table at `ai_assistant_panel.cpp:429-484` |
| `ModelPriceCard` + `vendor/models-dev/` snapshot | Prices and cost (4.5) | New |
| `TurnHistoryStore` | Canonical item history per session (4.2) | New file in the session folder |

### 4.2 Request flow, and what stays unchanged

```
panel buildChatRequest (route = vendor id + model id, no api_key)
  -> ModelClient: capability check (tools? attachments? window?) -> fail closed, plain message
  -> ModelCredentialStore: credential for the vendor (refresh now if expired; never on a timer)
  -> IModelWire encode -> ModelTransport (stream where the wire streams) -> IModelWire decode
  -> OpenAIResponseResult (text, function_calls, citations, usage, id)
  -> onResponseReady / handleResponseToolCalls / AiToolTurn / AiToolCallRouter   (unchanged)
  -> outputs -> continueAfterToolCalls -> ModelClient
```

Unchanged by design: `AiToolCallRouter`, `AiToolTurn`, the human gate, access modes, command guard,
leases, `localToolDefinitions()` (one tool list, translated per wire), the fail-closed rules of
`parseResponseObject` (a malformed call poisons the whole batch; a non-complete terminal state fails
closed; each decoder must keep both rules and has drill tests for them), `redactSecrets` call sites,
the tool-loop cap, `truncation:"disabled"` semantics (a full window is refused locally).

What must change, and why:

- **Conversation state.** Today the chain lives on OpenAI's server (`previous_response_id`). No
  other wire has that, and the ChatGPT-plan route forbids it. `TurnHistoryStore` keeps the
  canonical items (user messages, attachments by reference, assistant text, function calls,
  function outputs, opaque reasoning items tagged with vendor+model) in
  `ai_sessions/<id>/turns.jsonl`. Stateless wires replay it. The OpenAI API-key route keeps
  `previous_response_id` (cheaper, today's bytes) and also writes the history, so a chat can move
  to another vendor; reasoning items are dropped when the vendor or model changes (prior research's rule).
  Written through `sak::no_follow`. Same privacy class as `transcript.jsonl` today.
- **Streaming.** SIWC requires `stream:true`, and long Anthropic turns need it (prior
  research's stream-timeout notes). The client assembles the full result before `responseReady`, so
  tool calls are dispatched only from a complete, validated response, as today. Text deltas may
  be shown live in the reply bubble (D11: on).
- **Parallel calls.** S.A.K. sends `parallel_tool_calls:false` (OpenAI, chat) and
  `disable_parallel_tool_use:true` (Anthropic). Gemini cannot disable it; `AiToolTurn` already
  runs a batch in order, one call at a time, so several calls are handled the same way.
- **Hosted web search.** Today always on through OpenAI's hosted tool. Per vendor it becomes a
  capability: OpenAI API key yes; ChatGPT plan no (hosted tools unsupported); Anthropic web
  search tool, Gemini Google Search grounding, xAI search: yes once captured; the rest no. Without
  it, research uses S.A.K.'s own docs tools, and the panel says "Web search: not available with
  this provider".
- **Credential plumbing.** `api_key` leaves `OpenAIResponseRequest`, `IAiModelClient::Request` and
  `AiSubagentTask`; requests carry a route and the client fetches the secret at send time. Fewer
  copies of the secret in memory and in task structs.

### 4.3 Credential storage

Owner ruling D15 (2026-11-19) replaced D7: the app folder's key vault is the only place a model
credential is stored. Nothing goes to DPAPI records, the Credential Manager, the registry,
%APPDATA% or %LOCALAPPDATA%. `ai_model_credential_store.{h,cpp}` holds it.

- **The vault**, `data/credentials/model_vault.sakvault`: one file for every vendor, one JSON
  document of the record kinds below, rewritten whole through `sak::no_follow` on every save
  (`CredentialStore::writeCredentialFile`: held folder, CREATE_NEW, the current user's DACL where
  the volume stores ACLs, publish by rename).
  - **No passphrase (the default).** The records are stored in the file as they are, so the keys
    work on any PC the drive is plugged into with nothing to type. Nothing pretends to hide them:
    the settings say "Without a passphrase, anyone with the drive can read the saved keys."
    (`kModelVaultPlainWarning`).
  - **Optional passphrase**, turned on in settings: `sak::encryptData` / `decryptData`
    (PBKDF2-HMAC-SHA256 at the vault's own 600,000 iterations, AES-256-CBC, HMAC-SHA256
    encrypt-then-MAC) under a versioned header (format, version, protection, kdf, iterations,
    cipher, an index of record names, the ciphertext). Unlocked once per run the first time AI is
    used. Turning it on re-encrypts the existing keys; turning it off asks for the passphrase,
    then stores them plainly again. A wrong passphrase gets a plain refusal with no hint. Reset
    vault is always available; there is no recovery. The passphrase is never stored, logged or
    sent (registered for exact-value redaction while open).
  - Records and passphrase are in memory only while the vault is open, in buffers wiped on lock,
    Reset and exit; the keys it loaded leave the `ModelCredentialSource` then too.
- **This session only**: held in memory by `ModelCredentialSource`, nothing written.
- **v0.9.3's `openai_api_key.dpapi.json`** moves into the vault automatically, with a one-line
  notice: where it decrypts, the key is written to the vault (plain or protected per the
  setting), the write is read back, and the file is deleted through `sak::no_follow`. Where it
  does not decrypt (another PC or Windows user) it is kept unchanged for the PC it came from, with
  one notice a run; a new OpenAI key saved in the vault retires it once that write is read back.
  A vault that cannot take the key (locked, a failed write) keeps the file and shows the error.
- Kinds: `api_key` {key, origin}; `oauth` {access_token, refresh_token, expires_at, scope,
  issued client id, origin, account hash, never the raw account id} (prior research's ChatGPT
  record shape); `registration` {issued `oaiapp_...` client id, account hash, no token},
  kept across sign-out so a later sign-in reuses it (SIWC asks for this; prior research missed it,
  section 9); `host_id` {SIWC `ext_agent_host_id`, stable per S.A.K. folder}. Non-secret settings (Azure
  resource name and deployment, AWS region and SSO start URL, GCP project and region, local
  endpoint URL) go in `data/config`, not in the vault.
- Every record is bound to its exact origin; a key is never sent to another origin.

- Refresh: only when a request needs a token and it is within 60 s of expiry; one refresh at a
  time per vendor (single flight, as in prior research); a rotated refresh token is
  written before the access token is used; `invalid_grant`-class answers clear the token and ask
  the technician to sign in again (as in prior research). No timers.
- Sign-out revokes where the vendor has a revocation endpoint (OpenAI's is in the SIWC discovery
  document) and deletes the token record.


### 4.4 Browser and device-code sign-in

- **Loopback PKCE** (SIWC, OpenRouter): `QTcpServer` on `127.0.0.1` only, random port, exists only
  while the sign-in dialog is open; S256 challenge and a random `state`; accepts one request,
  request line and headers capped at 8 KiB, exact path (`/auth/callback` for SIWC), `state` must
  match, 10-minute deadline, closed on every path. Loopback needs no firewall rule (RELEASE_READINESS
  "Security round sec2"). The success page is static text, no script.
- **Opening the browser.** The app manifest is `asInvoker`, but a technician may start S.A.K. as
  administrator. A browser must not inherit an elevated token: when elevated, the URL is opened
  through the desktop shell (the shell's own `ShellExecute`, which runs at the desktop user's
  level). The dialog always shows the URL with a Copy button. If the launch fails, the dialog says
  so and the URL stays there; nothing is guessed.
- **Device code** (Entra, AWS IAM Identity Center): show the code and the verification URL,
  poll the token endpoint at the server's interval while the dialog is open, Cancel stops it.
- **SIWC specifics** (developers.openai.com/siwc, prior research's ChatGPT sign-in): issuer
  `https://auth.openai.com`; first sign-in uses `client_id=dynamic_agent_client` and saves the
  issued `oaiapp_...` id; scopes `openid profile email offline_access resource.invoke
  chatgpt.tokens.use.direct`; resource `https://api.openai.com/v1`; redirect
  `http://127.0.0.1:<port>/auth/callback` (literal 127.0.0.1); ID token verified against the JWKS;
  missing plan scope refused. Requests: `stream:true`, `store:false`, no `previous_response_id`,
  no `max_output_tokens`, no `temperature`, no hosted tools; function tools allowed. Plan errors
  `subscription_sharing_usage_limit_exceeded` (429, not retried) and
  `subscription_sharing_usage_unavailable` / `_user_unavailable` (503, bounded backoff) are
  classified both at HTTP level and mid-stream (prior research missed the HTTP case, section 9).

### 4.5 Models, capabilities and cost

- Model lists: fetched when a credential is saved or signed in, and when the technician presses
  Refresh. No timers, no fetch while typing (owner ruling 2026-10-24). The last list is cached in
  `data/config/ai_models_<vendor>.json` and labeled with its date.
- Which models appear (D1): per vendor, the live list joined with the capability record, filtered
  to models that support tool calls. A model whose tool calling is unknown is left out of the list
  (it cannot run S.A.K.'s tool turns), and the Refresh result says how many were left out and why.
  `include/sak/ai/ai_model_catalog.h` and its GPT-5.6 filter are removed with their test. Meta
  Contributor models are always left out (3.1).
- Price card (as in prior research): input, cached input, cache write (5 m / 1 h), output,
  per-request fee, long-context tier; USD per token held as integer micro-USD. Source order:
  vendor list (OpenRouter `pricing`, xAI `/v1/language-models`), vendored models.dev snapshot
  (`vendor/models-dev/snapshot.json`, MIT, sha256 pinned, refreshed with the "latest stable"
  dependency rule and recorded in the third-party license list; add `amazon-bedrock` and
  `google-vertex`, which prior research's snapshot lacks), user-entered price, else "price unknown".
  ChatGPT plan shows "plan usage", local shows "no charge".
- Cost per turn = fresh input x input + cache read x cached + cache writes x their rates + output x
  output (reasoning tokens billed as output), or the vendor-reported cost where given (OpenRouter
  `usage.cost`, xAI cost ticks). Missing usage leaves the cost "unknown", never zero
  (as in prior research). `TokenUsage` gains `cache_write_tokens` and `cost_micro_usd`;
  `usage.json` per session records both.
- Per-chat dollar cap (D8), default $1.00, adjustable in the accounts dialog (stored in
  `data/config`): before each request reserve the worst case (all input at the full rate plus the
  full output cap, as prior research reserves it); refuse locally when it does not fit
  ("This chat has spent $0.97 of its $1.00 cap; this request could cost up to $0.12. Raise the
  cap or start a new chat."); settle on the reported usage; a request with no usage keeps its
  reservation as "uncertain" spend. An unpriced model is refused while a cap is set (prior research's rule);
  plan usage and local models are not counted.
  **The worst case's output cap (L4c ruling, 2026-11-19).** Every wire but Anthropic's sends no
  output cap of its own, so the vendor's default is the model's own limit, and reserving that
  would refuse the default model at the default cap before any input (GPT-5.6 sol: 128,000 output
  tokens at $20 per million is $2.56). So while a cap is set every metered request names an
  explicit output cap of 16,000 tokens (`kChatCapOutputTokens`, Anthropic's default and its
  existing ruling) unless it names one itself, and that is what is reserved, with the input bound:
  the request body's bytes (a token is at least a byte) plus, where the vendor keeps the
  conversation, the last turn's reported tokens. With no cap set the request bytes are unchanged
  (the Responses payload goldens keep their bytes; `plain_input_capped` is the capped twin). The
  setting is `data/config/ai_chat_spend.json` (`chat_cap_usd`, "1.00" by default, null for no
  cap); one `ChatSpendLedger` per chat is shared by the chat's client and its subagents
  (`ai_chat_spend.{h,cpp}`).
  **The input estimate (coordinator ruling, 2026-11-23, "cap note 1").** The byte bound overstates
  JSON input about 2.6 to 10 times (S.A.K.'s own captures), so a long, legitimate chat reached its cap
  on reservations, not spend. Once a conversation has a reported input count, a request reserves that
  count plus the bytes added since at 2 bytes a token (`kChatInputBytesPerToken`) plus 256 framing
  tokens (`kChatInputFramingTokens`); a chained request (previous_response_id) the last request's
  input and output plus its body at that rate; never more than the byte bound
  (`chatInputTokensBound`). The rate is from the bytes per reported input token across the live
  captures of all six vendors (rounds of 2026-11-19 and 2026-11-23): whole bodies 2.62 (Anthropic with
  S.A.K.'s tools) to 10.0, bytes added between a tool call and its result 3.25 (Anthropic) to 10.0; 2
  stays below both with headroom. The byte bound stays where no count exists: a chat's first turn (and
  the first after a new or reopened chat, `ChatSpendLedger::chatGeneration`), a provider that reports
  no usage, the turn after one whose usage did not come back (that turn keeps its reservation as
  uncertain, as before), another vendor or model, or a request shorter than the last. Each
  conversation has its own count (`ChatInputBaseline`): the chat's `ModelClient`, and a subagent's
  `MultiVendorModelClient`, which hands it to the client of each of its requests. Cap note 2 stays:
  the transport's retries are not reserved (an unbilled 429/5xx).

### 4.6 Harness settings per wire (from prior research, kept in `ModelWireQuirks`)

| Setting | Responses (OpenAI, Azure, xAI) | Chat (OpenRouter, Mistral, DeepSeek, Groq, local) | Anthropic | Gemini | Bedrock |
|---|---|---|---|---|---|
| Output cap | `max_output_tokens` (omitted on the ChatGPT plan) | `max_completion_tokens` (Together/older: `max_tokens`) | `max_tokens` (required) | `maxOutputTokens` | `inferenceConfig.maxTokens` |
| Reasoning effort | `reasoning.effort` | `reasoning_effort`; DeepSeek thinking switch for off; Groq `reasoning_format:"parsed"` | `output_config.effort` / thinking; replay signed thinking byte-exact | `thinkingConfig.thinkingLevel` (3.x) or `thinkingBudget` | per model |
| Prompt caching | `prompt_cache_key` (S.A.K. keeps its per-session key, :13307) | automatic where offered; usage `prompt_tokens_details.cached_tokens` | explicit `cache_control` breakpoints: system block and last cacheable block, TTL 5 m (prior research's Anthropic codec; `tests/fixtures/ai_vendors/anthropic/08-cache-call-1.json`) | implicit; `cachedContentTokenCount` | cachePoint (to capture) |
| Usage in stream | final event | `stream_options.include_usage` required | `message_delta` | last chunk | `metadata` event |
| Empty tool list | never sent (all wires) | | | | |
| Retries | 429, 5xx | +408, 409 | +529 `overloaded_error`, max 2 | 408, 429, 5xx, max 4, 1-60 s | per AWS SDK |
| Never retried | quota kinds (`insufficient_quota`, `credit_balance_exhausted`, ...), 400/401/402/403/404/413/422 | | | | |

Meta uses the Responses column with `tool_choice:"auto"` only, `store:false`, local history
replay, and a prompt-cache key that digests model + instructions + tools (3.3).

### 4.6a Endpoints and plain HTTP (D10)

HTTPS everywhere. Plain `http://` is accepted without asking only for a loopback address
(127.0.0.0/8, ::1). For a LAN Ollama or LM Studio the technician ticks "Allow unencrypted HTTP
for this endpoint" on that endpoint, after a warning that says the prompts, the customer data in
them and any key go over the network unencrypted. The opt-in is stored with that endpoint's exact
origin; changing host or port clears it. A key is never sent over plain HTTP to a non-loopback
address unless that endpoint has the opt-in. Redirects stay same-origin.

### 4.7 Sign in with ChatGPT: requirements from OpenAI's terms (D3)

From the Sign in with ChatGPT Terms (effective 2026-11-04), as read by the coordinator on
2026-11-16. Each is a requirement with its test.

| Id | Requirement | How S.A.K. meets it | Test |
|---|---|---|---|
| R-SIWC-1 Identity | S.A.K.'s own app name in sign-in and activation; tokens only through OpenAI's supported flow; never ask for a ChatGPT password or cookies | Registration sends `agent_name_hint` "S.A.K. Utility"; the only token source is the PKCE code exchange; no field anywhere takes a ChatGPT password or cookie | The registration request carries the app name; a static check over the sign-in sources finds no password field and no cookie API |
| R-SIWC-2 Token storage | Local and under the user's control, never remote or managed | Only in the app folder's vault, plain or passphrase-protected per the setting (4.3, D15); no sync, no upload, no telemetry | Credential store tests: tokens are written only under `data/credentials`; the transport capture shows the refresh token sent only to the token endpoint |
| R-SIWC-3 Purpose | The plan powers S.A.K.'s own assistant only: never through S.A.K.'s MCP server, the browser bridge, or any API another tool could call; requests come from the signed-in user's own activity | Only `ModelClient`, for chat and subagent turns started from the panel, may read the plan credential; `ModelCredentialStore` refuses a plan-credential read for any other caller kind; the MCP server and browser bridge have no route into `ModelClient` | A plan-credential read with a non-assistant caller kind is refused; a static test finds no include of the model client or credential headers under the MCP server and browser-bridge sources |
| R-SIWC-4 Background use | Unattended or automation modes need express, one-time, revocable consent before using the plan | First use of the plan in an unattended or workflow-automation access mode shows a one-time prompt ("Allow S.A.K.'s unattended runs to use your ChatGPT plan?"); the answer is stored with the plan credential; Revoke in the accounts dialog clears it; without consent such a run refuses before sending | Unattended run without consent refuses with no request sent; with consent it proceeds; after Revoke it refuses again |
| R-SIWC-5 No charge, one user | S.A.K. is free; no multiple accounts, rotation, pooling, or one user's plan serving another | One plan credential per S.A.K. folder; no account switching inside a chat; nothing shares a session with another person | A second sign-in replaces the first (never two records) |
| R-SIWC-6 Branding | OpenAI names, logos and buttons only as OpenAI's brand guidelines allow; no implied endorsement | Plain text button "Sign in with ChatGPT" (OpenAI's own name for the flow), no OpenAI logo bundled, no wording implying endorsement | A UI text test pins the button text; no OpenAI image resource in the tree |
| R-SIWC-7 Privacy | A plain disclosure before sign-in saying what is sent and stored, and a revoke / sign-out control that deletes the tokens | The sign-in page shows the disclosure first (sent to OpenAI: prompts, attachments, tool results; stored by S.A.K.: tokens in the vault or on this PC, an account hash, the issued client id) with Continue / Cancel; Sign out revokes at OpenAI and deletes the token record | Sign-in cannot start before the disclosure is accepted; Sign out deletes the record and calls revoke |
| R-SIWC-8 Security | Tell OpenAI promptly when a vulnerability affects SIWC users | Recorded in `docs/SECURITY_THREAT_MODEL.md` (SIWC section) with the duty and the route | Review only |

### 4.8 Entra app registration for Azure device code (D4)

Settings for the coordinator at P5 (re-confirmed against Microsoft's pages then):

- Supported account types: accounts in any organizational directory (multitenant); no personal
  Microsoft accounts (Azure OpenAI is reached with work or school identities).
- Platform "Mobile and desktop applications", redirect URI `http://localhost` (for a later
  loopback flow; device code itself needs none).
- "Allow public client flows" = Yes. No client secret, no certificate.
- Delegated API permission: Azure Cognitive Services `user_impersonation`, requested as scope
  `https://cognitiveservices.azure.com/.default` (or `https://ai.azure.com/.default`, whichever
  the capture accepts, section 9 item 8), plus `offline_access`.
- Users still need the role "Cognitive Services OpenAI User" on the resource.
- S.A.K. reads the client id from `data/config` key `ai/azure_entra_client_id`; empty hides the
  device-code button.

Sources: prior research's presets, retry policy and wire codecs, and its Anthropic research
notes (section 4.7).

---

## 5. UI changes (AI Assistant tab)

- Rail title "GPT Assistant" becomes "AI Assistant" (D12).
- **Provider** list above Model: vendors that have a fixture and are set up first, then the rest
  marked "not set up". Selecting one that is not set up opens its sign-in page of the dialog.
- **Model** list: from the vendor's list (4.5), each entry with its context window and price per
  1 M input/output tokens in the tooltip; grayed entries name why; a Refresh button.
- **Accounts dialog** ("AI providers..."), one page per vendor:
  - status: "Not set up", "API key saved (vault)", "API key saved (session)", "Signed in to
    ChatGPT (plan usage)", "Local server at http://127.0.0.1:11434";
  - buttons as the vendor allows: Paste API key (kept in the vault, or for this session only),
    Sign in with browser (OpenAI ChatGPT plan, OpenRouter), Sign in with a code (Azure if
    registered, AWS IAM Identity Center), Get a key (vendor page), Sign out / Forget. No
    "Remember on this PC" and no CLI sign-in (D15, D16);
  - the dialog says the keys are kept in the app folder's key vault, which travels with the drive
    and is protected only by its passphrase when one is set (`kModelVaultTravelsNote`); the
    settings' vault page turns the passphrase on and off, offers Reset vault, and says plainly
    what no passphrase means (`kModelVaultPlainWarning`);
  - settings fields (Azure resource and deployment, AWS region, GCP project, local URL);
  - a one-line terms note where a route is refused ("Claude.ai sign-in is not offered: Anthropic
    does not permit it in other apps. Use an API key.").
- **Status line**: "Key: Loaded" becomes "Provider: Anthropic (API key)"; tokens as today; a cost
  field "Cost: $0.0123 turn / $0.4500 chat", or "plan usage", "no charge (local)", "price unknown".
- Every new control gets accessible names (`setAccessible`), theme tokens, no raw margins (the
  style gates), and its screens go on the L9 shot list.

---

## 6. Proving it without spending money

Tests (T2 unless noted), each guard drilled red separately per AGENTS.md:

- **Encode goldens**: one canonical request per wire to exact request bytes and headers. The OpenAI
  golden is today's `buildResponsePayloadForTesting` output, so moving the code changes no byte.
- **Decode replays**: recorded fixtures in `tests/fixtures/ai_vendors/<vendor>/<step>.json` using
  prior research's capture schema `{provider, step, capturedAt, billed, request{headers (secrets
  "<redacted>"), body}, response{status, headers, events[] | body}}`. Seeded from the
  prior-research captures (provenance recorded, same owner, MIT), then replaced by S.A.K.'s own captures
  from the live run. Cases: text, one tool call, tool result continuation, usage incl. cache,
  invalid model, auth failure, quota error, incomplete/failed terminal states, a call missing its
  id (must poison the batch).
- **Transport** against `tests/support/loopback_http_server.h`: retry table per wire, Retry-After,
  quota never retried, idle deadline, body and SSE caps, cross-origin redirect drops the auth
  header, key never sent to another origin.
- **Sign-in** against a loopback fake issuer: S256, wrong `state`, wrong path, second request,
  deadline, refresh rotation written before use, `invalid_grant` clears, single-flight refresh,
  issued client id reused, elevated browser launch goes through the shell (fake).
- **Credential store** (D15): both vault modes round-trip and switch both ways; a wrong
  passphrase refused; the plain file loads with every user-bound API failing; the protected file
  unreadable without its passphrase; the junction canary test (`tests/support/junction_fixture.h`);
  the 0.9.3 key file's move (decrypts and moves; foreign and kept; retired by a new key; kept when
  the vault write fails); nothing written to %APPDATA%, %LOCALAPPDATA%, the Credential Manager or
  HKCU\Software.
- **Capability and cost**: tool turn refused on an unconfirmed model; attachment refused on a
  model without image input; micro-USD arithmetic; unknown usage stays unknown.
- **Redaction**: new key shapes and JWTs; exact-value redaction of every loaded secret.
- **Fuzz**: `test_fuzz_ai_response` extended to the SSE and event-stream decoders (T4).

**Capped live run** (prior research's capped live-run pattern; never in T2; run on a test PC, not this
workstation):

- A test program `test_ai_live_vendors` (label `live-ai`, excluded from T2 and the nightly) and a
  driver script. Keys are read from files named by environment variables
  (`SAK_LIVE_<VENDOR>_KEY_FILE`), held in memory, never printed or passed in arguments; the
  record is scanned for key shapes before it is written.
- D9 as extended by D14: OpenAI, Anthropic, Z.ai, OpenRouter, Gemini and Meta, keys from the
  untracked `temp\creds.md` (read only the needed lines; it also holds other passwords). No key file
  is ever written on the workstation: each key is streamed over ssh stdin straight into its file in
  the lane's folder on the test PC (`W:\l4\secret\`; the file is created and its ACL set to the
  Technician only BEFORE the key is written), one ssh connection per key, immediately before the run.
  The driver's `finally` deletes every key file, pass or fail; the deletion is then checked, and each
  copy and deletion is recorded by time and path (never the value).
- Allowance per run: max requests, max settled USD, max "uncertain" USD (requests sent that came
  back without usage); a scenario starts only if its declared request count and worst-case
  reservation fit; the first refusal or any unexpected charge stops the run (as
  prior research's budget does). Caps: $10 OpenAI, about $2 each other vendor (D14).
- Also verified live (coordinator, 2026-11-18): one Anthropic Messages call authenticated with
  `x-api-key`, and the thinking-off form for Sonnet 5.x adaptive thinking; the wire is adjusted if
  the live answer differs from the capture-based contract.
- Scenarios per vendor: model list (free), invalid model (free), one plain answer containing a
  marker word, one round trip through a harmless test-only tool, one cached second turn. Cheapest
  model per vendor. Free routes first: Ollama and LM Studio on the test PC, and free tiers where a
  vendor has one.
- Output: a usage record (requests, tokens, settled and uncertain dollars per scenario, pass/fail
  per check) committed under `docs/` with the run; the fixtures it captured go to
  `tests/fixtures/ai_vendors/` redacted.

---

## 7. Prior research to S.A.K. component map

Kind: **logic** = port the algorithm to C++; **data** = carry the data (JSON); **pattern** = same
idea, written fresh.

| Prior-research part | S.A.K. component | Kind |
|---|---|---|
| Provider presets (the preset shape and its rows) | `resources/ai/model_vendors.json` + `ModelVendorRegistry` | data + logic |
| The presets' format quirks, the per-family quirks table and its lookup | `ModelWireQuirks` | logic + data |
| The providers list's wire families | `ModelWireFamily` enum | logic |
| Responses codec | `ResponsesWire` (mostly today's code) | logic |
| Chat codec | `ChatWire` | logic |
| Anthropic codec | `AnthropicWire` | logic |
| Gemini codec | `GeminiWire` | logic |
| Ollama codec | `OllamaWire` | logic |
| Shared codec helpers (the call-id rewrite, text clean-up) | `ModelWireShared` | logic |
| SSE parser | `SseDecoder` (bounded) | logic |
| Model API transport (its error type), provider-refusal rules | `ModelTransport`, `ModelApiError` | logic |
| Retry policy | `ModelRetryPolicy` | logic + data |
| Stream-timeout certification notes | transport deadlines | pattern |
| Capability record, model metadata, captured capabilities | `ModelCapabilityRecord` | logic |
| Price card, USD helpers | `ModelPriceCard`, micro-USD | logic |
| Vendored models.dev snapshot | `vendor/models-dev/` (refreshed, plus bedrock and vertex) | data |
| Session budget (reserve/settle) | per-chat cap (D8) | logic |
| Credential record | `ModelCredentialStore` record shapes | pattern |
| PKCE, OAuth loopback | `ModelSignIn` loopback PKCE | logic |
| OpenRouter sign-in | OpenRouter sign-in | logic |
| ChatGPT subscription sign-in, its host id, the subscription registry | SIWC sign-in, plan route | logic, with section 9 fixes |
| Account policy | terms rows in `model_vendors.json` (quote, url, checked date; re-check each release) | data |
| Recorded per-vendor captures | `tests/fixtures/ai_vendors/` seed | data |
| Codec and loopback-fetch unit tests | QtTest decode replays, loopback transport tests | pattern |
| Live-run budget, key and record helpers | `test_ai_live_vendors` + driver | logic |
| Meta constants (base URL, price table, context window, documented retry limits) | Meta row in `model_vendors.json` (prices re-read 2026-11-16, 3.3) | data |
| Meta tool-round captures, Meta request goldens, ChatGPT Responses-codec fixtures | `tests/fixtures/ai_vendors/meta/`, `.../openai-plan/` seed | data |
| Prompt-cache rule | Meta only: cache key = digest of model + instructions + tools; OpenAI keeps its per-session key | logic |
| Auto-compaction, pacing, the ACP external-agent worker | not ported (2, 3.2) | -- |

No prior-research source exists for Vertex, Bedrock (SigV4, event-stream, IAM Identity Center), Entra device
code; those are new work here (the az/aws/gcloud token routes were dropped, D16).

**Earlier S.A.K. work: `archive/ai-providers-2026-09` (4194ad8e, 2026-09-26, about 8.6k lines).**
Read for reuse in P2 and credited in the commits that take from it:

| Archive file | Use |
|---|---|
| `src/ai/ai_anthropic_api_backend.cpp`, `src/ai/ai_gemini_api_backend.cpp`, `src/ai/ai_openai_api_backend.cpp`, `src/ai/ai_api_support.cpp` (commit 02ee6d54) | Starting point for `AnthropicWire` and `GeminiWire` request/response mapping, re-shaped to `IModelWire` and checked against the prior-research captures |
| `src/ai/ai_model_provider.cpp`, `src/ai/ai_model_router.cpp`, `tests/unit/test_ai_model_providers.cpp` (02ee6d54) | Compared with `ModelVendorRegistry`; test cases that still apply move into the vendor and wire tests |
| `src/gui/ai_assistant_panel_providers.cpp` (30e4ddc7) | Reference for the provider picker and accounts dialog (P3), minus its sign-in selector for agent runtimes |
| `ai_agent_backend`, `ai_agent_runtime`, `ai_claude_code_backend`, `ai_codex_backend`, `ai_gemini_cli_backend`, `ai_muse_code_backend`, `ai_stdio_json_process`, `ai_tool_bridge_server`, `sak_ai_tool_bridge`, `scripts/bundle_ai_agents.ps1`, `test_ai_agent_backends.cpp` (6b7a7f86, 4194ad8e) | **Not revived**: subscription sign-in through bundled agent runtimes is the route the vendors' terms forbid (3.1) and the owner declined (D6) |

---

## 8. Phases and effort

Effort in agent-days, each phase ending with T1, a build and the reachable tests on testpc2, and
drills. Phases are in order; P2 and P3 can overlap.

| Phase | Content | Effort |
|---|---|---|
| P0 | F-L4-1 (credential and conversation stores onto `sak::no_follow`), F-L4-2 (redaction shapes, exact-value redaction) | 1 |
| P0b | Lane items: the MCP Job active-process cap and the MCPS-9 runtime run | 1 |
| P1 | Vendor registry and quirks, `ModelTransport` with SSE, retries and deadlines, `ResponsesWire` moved behind `IModelWire` with byte-identical goldens, `TurnHistoryStore`, `ModelClient` and `MultiVendorModelClient` swapped in, `api_key` removed from request structs, capability record replacing the context table | 4 |
| P2 | API-key vendors: Chat family (OpenRouter, Mistral, DeepSeek, Groq, Ollama, LM Studio, custom, LAN HTTP opt-in), Meta, xAI and Azure on Responses, Anthropic, Gemini; fixtures and decode tests per vendor | 5.5 |
| P3 | Prices and cost (snapshot vendoring, price cards, status line, `usage.json`, $1 per-chat cap), provider picker, model list UI, accounts dialog, portable vault (D7), rail title | 4 |
| P4 | Browser sign-in: loopback PKCE core, OpenRouter, OpenAI ChatGPT plan (D3, R-SIWC-1..8), unelevated browser launch | 3 |
| P5 | Enterprise routes (D16, device code plus API key): Azure by API key and Entra device code (D4); Bedrock by its API key and IAM Identity Center device code (SigV4, Converse, event-stream); Vertex by its express-mode API key, only once a live run verifies it (out of 0.10.0: no key exists to verify it with) | 5 (Bedrock alone ~3) |
| P2c | Z.ai GLM on the Chat wire (D14), fixtures from prior research's captures | 0.5 |
| P6a | Capped live run of the six API-key vendors (D14), moved before P3: own fixture capture, usage record, RELEASE_READINESS "live-tested" | 2 plus test-PC time |
| P6 | Live checks of the sign-in routes after P4/P5 where a credential exists | as needed |
| | **Total** | **about 25.5** |

P0b's items are specified elsewhere: the MCPS-9 runtime run in
`docs/review_briefs/TRIAGE_2026-10-31.md:370` and RELEASE_READINESS :93.

---

## 9. Where prior research and the vendors' current pages disagree (checked 2026-11-16)

1. **Gemini API family.** Google now calls `generateContent` "legacy" (still "fully supported") and
   recommends the Interactions API (`/v1beta/interactions`, aistudio.google.com/docs/interactions);
   prior research uses `generateContent` (its Gemini codec). S.A.K. starts on `generateContent` (captured,
   supported) and records the move as a follow-up. Follow-up evidence (live run 2, 2026-11-19):
   Google's own answer recommends it too. Refusing gemini-2.5-flash-lite to a new key, its 404 ends
   "We recommend you to use the Interactions API (https://aistudio.google.com/docs/get-started)"
   (`tests/fixtures/ai_vendors/gemini/live-03-streamed-answer.json`).
2. **Anthropic terms text** is stronger than prior research's 2026-10-05 quote: it now names the Ultra plan
   and adds "developers may not collect, store, or intermediate Claude.ai credentials or session
   tokens". Same conclusion.
3. **Anthropic API version header.** Prior research sends `anthropic-version: 2023-06-01`
   (its Anthropic codec); the current docs list `2026-10-21`. Both are accepted; S.A.K. pins
   whichever its capture uses and records it.
4. **SIWC registration.** Prior research re-registers with `dynamic_agent_client` on every sign-in
   (its own finding, in its ChatGPT and Codex notes, section 2 item 4); OpenAI asks apps to
   save and reuse the issued `oaiapp_...` id. S.A.K. saves it from the start.
5. **SIWC limits.** Prior research gives plan models a fixed context and output cap and sends effort
   `none` (the same notes, items 1-2); OpenAI says omit `max_output_tokens` and documents no window.
   S.A.K. omits the cap and takes effort levels from the model record.
6. **SIWC errors.** Prior research classifies plan errors only mid-stream (its Responses codec);
   OpenAI documents them at HTTP level too, with bounded retry for the 503s. S.A.K. handles both.
7. **Which ChatGPT plans qualify** is unsettled between sources: one 2026-11-16 reading says Go,
   Plus, Pro and Business for commercial apps, another says Plus and Pro, and the SIWC terms page
   could not be read (403) by automation; the coordinator read it in the owner's browser on 2026-11-16 (D3, 4.7).
8. **Azure Entra scope.** Prior research (its Azure OpenAI notes) and the current v1 docs say
   `https://ai.azure.com/.default`; older Microsoft pages say
   `https://cognitiveservices.azure.com/.default`. The capture decides.
9. **OpenRouter models endpoint auth** is contradictory in OpenRouter's own docs (reference says
   Bearer required, guide shows none). S.A.K. always sends the key.
10. **Meta's model line.** Prior research prices and lists only `muse-spark-1.1`-`1.3` and their
    Contributor twins (read 2026-09-22); Meta's
    page on 2026-11-16 also sells `muse-wonder-1.0` and `muse-ember-1.0` (with a long-context
    tier). S.A.K. follows the page and the live list.
11. **Coverage prior research lacks**: Vertex (its Gemini notes: "not supported at all"),
    Bedrock, Azure (no wire capture) and the local servers (its local-server notes mark none as
    wire-captured).
    S.A.K. must capture these itself before listing them.

---

## 9a. Lane status (handoff to L4c, 2026-11-18; update in place; git log is the truth for what landed)

**Where L4 stands.** Branch `v094-l4-ai`, worktree `SAK-l4-ai` beside the main checkout, local commits only (never
push; the coordinator merges). On main f2c45ff9: bbfac66f and 1e82246c (this plan), 044941ba (P0: F-L4-1, F-L4-2),
077342f5..1c62270c (F-L4-3 in ten areas), 2b1b7465 (P0b: the MCP Job cap), a0e27caa (docs), 7e25a72f (two test
fixes), 6f3130ba (F-L4-4, L11's drive-root fix, the test hardware guard's root parse), 2d162e93 (F-L4-5 and
RELEASE_READINESS item 14), then the docs commit that holds this section. RELEASE_READINESS items 10-14 are FIXED.
Each commit message carries its proof (build, T2, drills, VM runs); read them rather than a summary here.

**Done, with where the proof is:**
- P0 and P0b are complete. The MCP Job cap's live check ran with clean binaries in a throwaway Windows 11 VM with
  real-hardware tests allowed: S.A.K.'s own server under a cap of 1, the built-in session, a toy server stopped
  over its limit, the pool, all PASS (2b1b7465's message, 6f3130ba's for the run). The MCPS-9 runtime run named in
  section 8 (`docs/review_briefs/TRIAGE_2026-10-31.md:370`, RELEASE_READINESS :93) is only PARTLY done: MCPS-9 wants
  the WHOLE of both programs (native rows incl. flood, deadline and cleanup) from a clean package on a Windows 11
  VM plus one assistant E2E win32_mcp health_check through the gateway; L4b ran only the cap and built-in
  functions (a release-folder kit, not a staged package). Ask the coordinator whether it is still L4's before P1.
- F-L4-3, F-L4-4, F-L4-5 and item 14: every site writes, creates, deletes and renames through `sak::no_follow` /
  `app_paths::holdFolder` / `stageFile` / `saveFile`, each with its own junction test and drill. Drills that stayed
  green honestly are explained in the messages (Qt 6's `QFile::exists` on Windows does not follow a link;
  `QFileInfo::canonicalFilePath` does not resolve a junction: a mutant built on either is void).
- Known testpc2 results that are the PC, not the code: `test_stress_test_worker`'s below-normal timing case fails
  under other lanes' load and passes alone; `test_partition_manager_rig_pc_target` needs about 255 s of its 300 s
  alone and times out in a loaded T2. Both green alone on 02ec8c36 (2026-11-17).

**Not L4's, handed on:** the canonicalFilePath audit below goes to the SEC2 lane (coordinator), which is adding
`no_follow::resolvedPath`, `pathIsSameOrBelow` and `pathWithinRoot` in `v094-sec2-junction`. Do not add helpers of
that purpose in L4; if P1-P6 code needs containment, ask the coordinator to sequence the merge. The list: Qt 6 does
not resolve a junction in `canonicalFilePath`, so containment checks built on it let one through. NEEDS a
handle-based resolve: `ai_provider_registry.cpp:79-80` (a junction inside the app folder lets an outside stdio
command pass); `file_recovery_engine.cpp:293` (a destination junction onto the source volume passes) and `:304`
(same-folder refusal bypassed, low impact); `offline_deployment_worker.cpp:1254-1255` (a junction under the tools
root runs an outside choco.exe elevated); `user_profile_backup_worker.cpp:207` (a profile folder swapped for a
junction mid-walk makes the elevated backup read outside the profile; writes are no_follow);
`uup_iso_builder.cpp:109-110` and `windows_usb_creator_extract.cpp:59-60` (a junction under the tools root points
an executable outside the app tree); `partition_export_containment.h:42` (APFS, ext and HFS+ exports can write
outside the chosen root through a junction in the tree). SAFE (a link check runs first, or it is not a containment
check, or a miss fails closed): `ai_conversation_store.cpp:1457`, `ai_mcp_session_pool.cpp:119`,
`app_mutating_actions.cpp:708` and `:4213`, `leftover_scanner.cpp:352` (its comment overclaims),
`mbox_writer.cpp:572`, the three partition readers' root lines, `uninstall_worker.cpp:112`,
`user_profile_backup_worker.cpp:570`, `user_profile_restore_worker.cpp:154` and `:553`,
`advanced_uninstall_panel.cpp:1397`, the APFS and HFS writer CLIs (file-id identity), `leftover_cleanup_guard.h:627`.

**Next: P1 to P6, in order (section 8 has the effort; the design is sections 0-7).**
- **P1, vendor core: done (L4c, 2026-11-18).** Each commit's message carries its proof (build,
  tests, drills). Core: 376fb505 groundwork (`ModelVendorRegistry`, `resources/ai/model_vendors.json`,
  `SseDecoder`, `nativeCallId`, exact cost and `ChatSpendCap`); 0e9cea12 Responses payload goldens;
  de0773f3 `IModelWire` / `ResponsesWire`; 22b55030 `ModelTransport`; 4e10ba85 `ModelCapabilityRecord`.
  Panel swap (L4c, 2026-11-18): 2f64a0a8 (S4, the APFS writer CLI test's junction removed in a
  finally), 08515a07 `TurnHistoryStore`, 962b77d5 `ModelClient` swap, 9db90f91 D1 model list,
  e1ec3cb1 the list fetched once at start when none is kept. In order: `TurnHistoryStore`
  (`ai_turn_history.{h,cpp}`: `TurnItem`, `append`/`load`
  through `ConversationStore::appendTurnRecords`/`loadTurnRecords` into `ai_sessions/<id>/turns.jsonl`,
  `replay(items, vendor, model)` to `OpenAIResponseRequest::history`, which `ResponsesWire` sends before
  the turn and refuses together with `previous_response_id`); `ModelClient` (`ai_model_client.{h,cpp}`,
  streams, `responseTextDelta`, capability check, `modelWireFor(family)`), `ModelCredentialSource`
  (`ai_model_credential_source.{h,cpp}`, in-memory key per vendor, fetched at send time, registered for
  exact-value redaction) and `MultiVendorModelClient` (`ai_multi_vendor_model_client.{h,cpp}`, the
  subagents' client: `previous_response_id` where `server_side_state`, else replays its own turn);
  `api_key` replaced by `vendor_id` in `OpenAIResponseRequest`, `IAiModelClient::Request`,
  `AiSubagentTask` and `AiOrchestrationOptions`; `OpenAIResponsesClient` and
  `OpenAIResponsesModelClient` retired (their tests moved to `test_openai_responses_client` and
  `test_ai_multi_vendor_model_client`); D1 (`ai_model_list.{h,cpp}`: `selectToolCallingModels`, the
  list cached in `data/config/ai_models_<vendor>.json`), with OpenAI's tool-calling facts from the
  models.dev snapshot as the row's `catalogue_facts` (source Catalogue, provenance in
  `catalogue_facts_source`) and a `default_model`; `ai_model_catalog.h` removed.
  **For P2:** the panel routes everything to `AiAssistantPanel::modelVendorId()` (`kDefaultModelVendorId`,
  "openai") and writes the turn history on every route, but it replays the history only where P2 adds a
  vendor without `server_side_state` (today it always sends `previous_response_id`); `modelWireFor`
  knows only `Responses`; `ModelCredentialSource::credentialFor` refuses a vendor with no fixed or
  loopback origin and SigV4; the panel does not show `responseTextDelta` yet (P3 UI). A model list is
  fetched when a key is loaded into the box and, at start, only when a remembered key loads and no
  list is kept (L4c's ruling: that is "a credential is set"); otherwise the kept list is offered.
  Never on a timer or while typing. P3 adds Refresh and the model list UI.
- **P2, API-key vendors** (sections 3, 3.3 Meta, 4.6, 4.6a): Chat family, Meta, xAI and Azure on Responses,
  Anthropic, Gemini; a fixture and decode tests per vendor (6), seeded from muse captures (provenance in the commit).
  **P2a done (L4c, 2026-11-18)**, each commit's message has its proof: 77a40038 A1 the panel replays
  turns.jsonl to a vendor without `server_side_state` (`modelVendorKeepsConversation`, `applyReplayedHistory`;
  OpenAI's bytes unchanged); 0513bfd9 A4 `ai_model_endpoint.{h,cpp}` (`ModelEndpointSettings` in
  `data/config/ai_model_endpoints.json`, `resolveModelEndpoint`, the D10 opt-in per exact origin,
  `ModelTransportRequest::plain_http_origin`, keyless local servers, `modelResponseTransportRequest`); 16a8654b A2
  Meta (`sends_store_false`, `prompt_cache_key` "prefix-digest", `ResponsesWire::promptCacheDigestKey`), xAI, Azure
  (deployment as model, `fixture` false: no capture); 74f24180 A3 `ChatWire` (`ai_model_wire_chat.{h,cpp}`) with
  OpenRouter, Mistral, DeepSeek, Groq, LM Studio, a new `llamacpp` row (all `fixture` true), `custom` and a new
  `ollama-openai` row (both `fixture` false), and `OpenAIResponseRequest::max_output_tokens`. Fixtures under
  `tests/fixtures/ai_vendors/<vendor>/`; `tests/support/ai_vendor_fixture.h` replays them through any wire.
  **P2b done (L4c, 2026-11-18)**, each commit's message has its proof: 7e6fe95c B1 `AnthropicWire`
  (`ai_model_wire_anthropic.{h,cpp}`; anthropic-version 2023-06-01 pinned in the row, x-api-key, max_tokens 16,000
  unless the request names one, two ephemeral breakpoints, disable_parallel_tool_use, adaptive thinking + effort only
  for known efforts, signed thinking replayed exactly while thinking; 529 retried twice) with the shared
  `ai_model_wire_shared.{h,cpp}`, `IModelWire::encodeModelsList`, `ModelAuthHeader::XApiKey`,
  `TokenUsage::cache_write_tokens` (summed, traced, in usage.json and subagent results) and the models-list facts in
  `ModelCapabilityRecord::fromModelsListEntry`; 8ca0d324 B2 `GeminiWire` (generateContent, the OpenAPI schema subset,
  thought signatures per call, several calls kept in order, Vertex refused until its row names a path); 5f6fc0d2 B3
  `OllamaWire` (native `/api/chat`, `ModelStreamFormat::JsonLines` through the new `JsonLinesDecoder`, num_ctx from
  the context window, refused when unknown); 405f665d B4 `ChatWire`'s bounds tested and the A4 refusal drilled.
  anthropic, gemini and ollama rows are `fixture` true with their terms rows (Anthropic and Google sign-in refused,
  quoted); fixtures under `tests/fixtures/ai_vendors/{anthropic,gemini,ollama}`.
  **Follow-ups (not done, recorded):** Gemini's Interactions API (plan 9 item 1; S.A.K. is on generateContent;
  Google's own refusal in live run 2 recommends it);
  Anthropic's thinking off switch and Haiku's manual budget (uncaptured: "none" sends nothing, so Sonnet 5.x keeps
  its adaptive default); Ollama's think (needs a capability fact); Gemini text-part thought signatures are not
  replayed (Google validates only function-call ones). **For P3:** the model-list UI must show a vendor's refusal of a model plainly, as the
  vendor wrote it: Gemini's live list holds gemini-2.5-flash-lite and the catalog says it calls
  tools, yet Google refuses it to a new key ("no longer available to new users", live run 2), and
  neither the list nor the facts can tell, so D1 will offer it; no rule is invented for it. The
  panel still routes to "openai" and sends `enable_web_search` true, which every vendor without
  hosted search refuses: the provider picker must clear it per the record; the opt-in dialog calls
  `needsPlainHttpOptIn` / `plainHttpWarningText` / `allowPlainHttp` + `saveModelEndpointSettings` +
  `ModelCredentialSource::setEndpointSettings`; local models' tool calling needs a User-source fact; OpenRouter's
  `supported_parameters` and LM Studio's `trained_for_tool_use` are not read yet. From P2b: `decodeModelsList` still
  returns ids only, so the list-entry facts `fromModelsListEntry` now reads (Anthropic's window, output limit, image,
  PDF and efforts; Gemini's limits; Ollama's "tools") reach the picker only once P3 passes the entries; Ollama's
  num_ctx IS the record's context window (preset 32768 for the two captured qwen3 models, muse's smallest choice), so
  the context picker (32k/64k/128k, muse) is a User-source context_window, and any other local model needs it and a
  tool-calling fact; Anthropic sends max_tokens 16,000 when the request names none, which the $1 cap's worst-case
  reservation must use (or pass `max_output_tokens`); the models.dev snapshot carries Anthropic's and Gemini's
  cost incl. cache_read and cache_write for the price cards; cache writes are `TokenUsage::cache_write_tokens`
  (map it to `ModelUsage`).
- **P3, prices and accounts** (4.5, 4.3, 5): price cards and the models.dev snapshot (hash-pinned, license list),
  the $1.00 per-chat cap (D8), provider picker, accounts dialog, the portable vault (D7), rail title (D12).
  **P3a (the headless core) landed (L4c helper, 2026-11-19), each commit's message has its proof:** ce4ff73f P3a-1
  price cards (`vendor/models-dev/` = models.dev of 2026-11-19, pinned in VENDOR.json, refreshed by
  `scripts/sync_models_dev_snapshot.py`; the rows name their provider as `"catalogue"` and the built-in registry
  lays `catalogue_facts`/`catalogue_prices` into them, replacing the copied facts; `ai_model_price.{h,cpp}`
  quotes and `turnCost`; `ModelPriceBook`; `TokenUsage::reported_cost_pico_usd`/`cost_pico_usd`/`unpriced_turns`
  in usage.json; `ai_model_user_facts.{h,cpp}`); 5274e124 P3a-3 the vault and the credential places
  (`ai_model_credential_store.{h,cpp}`: `ModelCredentialVault`, `ModelCredentialStore`; keys bound to their origin
  in `ModelCredentialSource`); 0c3f056c P3a-4 the picker's seams (`ai_model_picker.{h,cpp}`: `modelVendorChoices`,
  `modelChoices`, `vendorHasHostedWebSearch`, `confirmLocalModelToolCalling`, `setLocalModelContextWindow`; a
  404 recorded as the vendor's refusal; list entries and refusals in the model-list cache; the openai row's
  `fixture` true). Then, on the owner's and L4c's rulings of 2026-11-19: c6c8e7b9 D15, the app folder's key vault
  the only store (plain by default, the optional passphrase, the 0.9.3 key file moved or kept for its own PC; the
  "this PC" DPAPI records of 5274e124 removed; nothing outside the app folder, proved by a sandboxed child run
  whose TEMP, TMP, LOCALAPPDATA, APPDATA and USERPROFILE stay empty; the picker's group order an enum);
  9c16adaf P3a-2, the per-chat cap (`ai_chat_spend.{h,cpp}`, a 16,000-token output cap while capped, 4.5);
  b2ca6f3d D16, no CLI token route in the vendor rows. **P3a is done.** **Open (P3a):** xAI's list prices need
  its models path on `/v1/language-models`, which needs S.A.K.'s own capture first; a reopened chat's cap starts
  at nothing (the panel does not read the session's usage.json back; P3b, which loads it for the status line,
  should `ChatSpendLedger::startChat(settled)` from it); keys handed to `ModelCredentialSource` are QStrings as
  before (cleared on lock and exit, not wiped); a protected vault that is locked at start keeps the 0.9.3 file
  until it is unlocked, so P3b calls `migrateLegacyOpenAiKey` again after `unlockVault`. **For P3b** (the widgets):
  picker `modelVendorChoices`; model list `modelChoices`, `ModelChoice::tooltip`, `ModelPriceQuote::label`;
  accounts dialog `ModelCredentialStore::saveApiKey` (Vault or Session) / `forgetApiKey` / `apiKeyPlace`,
  `kModelVaultTravelsNote`; vault settings `openVault`, `unlockVault`, `lockVault`, `resetVault`,
  `setVaultPassphrase`, `removeVaultPassphrase`, `vault().isProtected()/hasPassphrase()`,
  `kModelVaultPlainWarning`, `migrateLegacyOpenAiKey`; cap dialog `loadChatSpendSettings` /
  `saveChatSpendSettings` (`chatSpendSettingsPath`) and the panel's `m_chatSpend->setCap`; status line
  `TokenUsage::cost_pico_usd`, `unpriced_turns`, `formatUsd`, `ChatSpendLedger::settled/uncertain`; local facts
  `confirmLocalModelToolCalling`, `setLocalModelContextWindow`; `ModelClient::modelEntriesReady`,
  `modelRefused`, `priceQuote`; the panel's `m_modelPrices`, `m_modelCredentialStore`, `m_chatSpend`; the
  plain-HTTP calls listed under P2.
- **U1 and P3b-headless: LANDED 2026-11-21 (L4c AB helper coded them, the TD helper tidied, split and landed
  them; release plan: everything here ships as 0.10.0 with the new chat, which replaces today's panel, so nothing
  below is wired into the old panel).** Commits, each message with its proof (one combined round, TD round D on
  testpc2: full build exit 0, every AI test 74/74, T2 361/361): 210dc179 U1, 2d5b48eb P3b-headless, 89ed48ed
  error-message uniqueness, b3ac6ca6 branding gate and rewording, 031731af the panel suite (its own session store,
  the leftover-scan stand-in, test seams under SAK_CORE_TEST_HOOKS), 9d0ddd6a clang-tidy, then this docs commit. U1 (D17): `ai_unattended_session.{h,cpp}`, `sak::ai::UnattendedSession`, the seam the chat's approval
  service calls: `begin(chat_id)` (the danger prompt `dangerPrompt()`, the restore-point question and, if creating
  it fails, the continue question, the helper held), `decide(UnattendedStep)` (Run / Ask / Refuse with
  `tool_error` and `chat_notice`, as data; with no session on it is Ask, i.e. Assisted), `pollElevation()` (a
  QTimer every `kUnattendedHelperRefreshMs` unless a test drives it), `end(reason)`; the prompts, the restore point
  and the helper are seams (`UnattendedSessionSeams`, `brokerElevationHold`). `ElevationBroker::refreshConnectedHelper`
  sends the helper's new no-op task `KeepHelperAlive` and never starts a helper; `kHelperTimeoutMs` is unchanged.
  `AiToolPolicyDecision::uninspectable` (`commandLooksUninspectable`). `authorizeWin32McpCall` refuses the
  gateway's input, clipboard and unclassified tools in Unattended (`unattendedWin32Refusal`) -- this one hunk DOES
  change today's panel (it asked per tool before), so a CHANGELOG line is owed at integration under the existing
  unreleased heading (this tree has none). **OWED:** the live VM prompt-count check, once the chat calls the class
  (RELEASE_READINESS, AI package, says what it must show). P3b-headless: `ai_model_selection.{h,cpp}`
  (`ModelSelection`: `providers()` with the "Accounts..." entry last, `models()`, `steps()` with Hidden/Shown,
  `setProvider/setModel/setEffort/setThinking`, `pending()`, `active()`, `takeForTurn()`, saved in
  `data/config/ai_model_selection.json`; no capability fact gives a thinking budget, so none is shown);
  `ai_accounts_dialog.{h,cpp}` (`sak::AiAccountsDialog(AiAccountsDialogServices, AiAccountsDialogPaths)`, opened by
  the chat's Accounts entry; no old-panel hook); `chatSpendFromUsage` / `resumeChatSpend` in `ai_chat_spend.h` (a
  reopened chat's cap starts at its usage.json's settled cost). Workflow import: dropped (Flows replaces it).
  Hygiene: the error-message uniqueness gate passes (pwsh 7 and Windows PowerShell 5.1); `scripts/check_branding.ps1`
  (T1 changed files, T2 whole tree and the built programs; self-test `test_check_branding`); the citations of the
  owner's harness repository reworded (the source mapping is kept outside the repo; `scripts/branding_binary_allowlist.json`
  is committed now, `.gitignore` had hidden it). `scripts/clang_tidy_ratchet.py` is L6c's and not in this tree: the
  branding gate must be re-run once both merge.
  clang-tidy (9d0ddd6a): 0 lane findings by the coordinator's bar over the 44 src units L4 changed since 18d2d91a
  (created files whole, counted `--no-renames`, so ai_multi_vendor_model_client.cpp is L4's; changed files on their
  changed lines), from 377 in round E; the 1,637 others are L6c's (listed in the commit). A planted trailing comma came
  back through the same pipeline. Session store (031731af, coordinator ruling): every case of the panel suite opens
  an empty temporary store (`ConversationStore::setDefaultRootDirectoryForTesting`, SAK_AI_TEST_HOOKS) and
  `cleanupTestCase` fails if the program's own `data\ai_sessions` listing changed (drilled RED); the suite took
  47.7 s alone (76.8 s before) with no timeout raised.
  **OPEN (0.10.0 / integration):** (1) the U1 live VM prompt-count check, OWED until the chat calls the class
  (RELEASE_READINESS, AI package); (2) the CHANGELOG line, added AT INTEGRATION under the existing "v0.9.4
  (unreleased)" heading: "Unattended now refuses catastrophic steps, commands it cannot inspect and Win32
  desktop-input and clipboard tools, with no prompt" (the gateway hunk changes today's Unattended); (3) the other
  slow cases of `test_ai_assistant_panel_tool_dispatch` (setAdapterStaticIpUnknownAdapterFails about 5.9 s, three
  adapter / UWP cases about 2.8 s each) stay unbounded; (4) first-party headers: this tree's `HeaderFilterRegex`
  (`include/sak/.*\.h$`) never matches clang's Windows paths, so the bar's run analyzed no header; a pass with L6's
  fixed regex lists 68 findings in headers L4 created or changed (29 portability-avoid-pragma-once, off on the
  integration line; 10 performance-enum-size, held by the owner; 8 identifier-naming on `ai_assistant_panel.h`'s
  members; 21 others: avoid-c-arrays, trailing-comma, implicit-widening, special-member-functions, Padding,
  multiple-inheritance), for the integration-line run (TD round D's `hdr.json`); (5) tests that build the main
  window (test_app_theme, test_accessibility_audit, test_main_window_help, test_running_work_exit_guard,
  test_single_instance_guard; other lanes' files) build the AI panel, which lists the default session store; they
  write no session, so the panel suite's guard holds, but they read it: an isolation for them needs the hooked
  store in their targets.
- **P4, browser sign-in** (4.4, 4.7): loopback PKCE, OpenRouter, Sign in with ChatGPT under R-SIWC-1..8, the
  unelevated browser launch. **Done (L4c P45, landed 2026-11-22)**, each commit's message has its proof (one combined
  round on testpc2): cfea5f71 the header clang-tidy findings (21 real ones and the panel's 8 member names; pragma-once
  and enum-size left to the integration line); 0b36761f `ai_oauth_loopback.{h,cpp}` (`createPkcePair`,
  `pkceChallenge`, `OAuthLoopbackServer`: 127.0.0.1 only, one request, 8 KiB, exact path, state, 10-minute deadline,
  a fixed page with no script, closed on every path) and `ai_browser_launch.{h,cpp}` (`openSignInPage`,
  `BrowserLaunchSeams`, `systemBrowserLaunchSeams`: elevated opens through the desktop shell or not at all);
  7b15ece6 `ai_openrouter_sign_in.{h,cpp}` (`OpenRouterSignIn`: the key saved in the vault bound to
  https://openrouter.ai) and the Accounts dialog's browser sign-in group (address with Copy, Cancel);
  9ef72698 Sign in with ChatGPT: `ai_chatgpt_sign_in.{h,cpp}` (`ChatGptPlanAccount`: discovery, registration as
  "S.A.K. Utility" with the issued `oaiapp_...` id saved and reused, the ID token verified by `ai_id_token.{h,cpp}`
  (RS256 via CNG), the plan scope required, another account refused and its grant revoked, the `oauth`,
  `registration` and `host_id` records under vendor `openai-plan`, single-flight refresh writing the rotated token
  first, invalid_grant clearing it, sign-out revoking and deleting it, the unattended consent kept in the token
  record), a new vendor row `openai-plan` (the plan's rules as quirk `chatgpt_plan`, price source `plan`, the openai
  row now API key only), `ModelCredentialCaller` + `IModelTokenRefresher` + sign-in tokens in
  `ModelCredentialSource` (R-SIWC-3: only `AssistantTurn`/`UnattendedTurn` read the plan; R-SIWC-4: an unattended
  turn needs the consent), `ModelClient::setCredentialCaller`/`setTokenRefresher` (a token inside its 60 s window is
  refreshed once before the turn), `UnattendedSession::modelCredentialCaller()`, the Responses wire's plan rules and
  plan errors (`chatGptPlanErrorText`, HTTP body and mid-stream), the plan's `models` list, the Accounts dialog's
  disclosure / Continue, status line and consent box, `docs/SECURITY_THREAT_MODEL.md`'s duty (R-SIWC-8), and the
  seed fixture `tests/fixtures/ai_vendors/openai-plan/seed-01-usage-limit-stream.json`.
  **Seams the 0.10.0 chat calls:** make one `ChatGptPlanAccount(store, source, systemBrowserLaunchSeams())`, call
  `loadSavedSignIn()` after `openVault()` / `unlockVault()`, hand it to every `ModelClient` (and subagent client)
  with `setTokenRefresher`, call `setCredentialCaller(session.modelCredentialCaller())` whenever the
  `UnattendedSession` begins or ends, and pass it (and an `AzureEntraAccount` when `azureEntraOffered`) to
  `AiAccountsDialogServices`. **OWED (live, a person at a browser):** the checks in RELEASE_READINESS
  ("Browser sign-in ... OWED live checks"). **Open:** prior research's plan capture sent tools inside a `namespace`
  tool; S.A.K. sends plain function tools, which OpenAI's SIWC pages allow: the live check settles it; the plan's
  models list (`models` array, `visibility` "list") is from the docs as prior research read them, not captured.
- **P5, enterprise routes** (3.2, 4.8, D16): device code plus API key only (no az / aws / gcloud route): Azure
  by key and Entra device code, Bedrock by its key and IAM Identity Center (SigV4, event-stream), Vertex by its
  express-mode key only once a live run verifies it (else out of v0.9.4). **Part 1 done (L4c P45, landed 2026-11-22,
  contract tests only: no Azure, AWS or Vertex credential exists):** 2506c227 `ai_device_code_sign_in.{h,cpp}`
  (`DeviceCodeSignIn`, RFC 8628: slow_down grows the interval for good, declined / expired end it, Cancel silent) and
  `ai_azure_entra_sign_in.{h,cpp}` (`AzureEntraAccount`; the client id from the settings key
  `ai/azure_entra_client_id`, the route hidden while it is empty (`azureEntraOffered`); the azure row's `entra`
  object: authority `https://login.microsoftonline.com/organizations`, scope `https://ai.azure.com/.default` sent and
  `https://cognitiveservices.azure.com/.default` kept as `scope_alternative` until a capture decides (9 item 8); the
  token in the vault bound to the resource, sent as Bearer only while no Azure API key is loaded; refresh as 4.3) and
  the Accounts dialog's "Sign in with a code". **Vertex: out of 0.10.0** (no express-mode key to verify it with).
  **Part 2 done: Bedrock (L4c P45, landed 2026-11-22, contract tests only):** b3ef75b7 `ai_aws_sigv4.{h,cpp}`
  (`signAwsSigV4`, proven against AWS's own SigV4 test suite, awslabs/aws-c-auth's aws-signing-test-suite v4: six
  vectors byte for byte; every path segment encoded again, so a model id's ':' is `%253A` in the canonical URI),
  `ai_aws_event_stream.{h,cpp}` (`AwsEventStreamDecoder`: prelude and message CRC32, the length checked from the
  prelude before the message is buffered, headers bounded, SseDecoder's limits; proven on the AWS SDK for Go v2's
  published encoded messages; `awsEventStreamSseEvent` turns event, exception and error messages into the events the
  wire reads; a fuzz entry in `test_fuzz_ai_response`), `ai_model_wire_bedrock.{h,cpp}` (`BedrockConverseWire`:
  Converse / ConverseStream, toolSpec with toolChoice auto, Bedrock-safe tool ids, maxTokens only when asked, the
  fail-closed rules; `ModelStreamFormat::AwsEventStream` in `ModelTransport`), `ai_aws_sso_sign_in.{h,cpp}`
  (`AwsSsoAccount`: sso-oidc RegisterClient as "S.A.K. Utility" kept and reused as the bedrock `registration` record,
  StartDeviceAuthorization + CreateToken through `DeviceCodeSignIn`'s `AwsSsoOidc` dialect, the token as the bedrock
  `oauth` record, GetRoleCredentials into memory only, refresh as 4.3, sign-out calling the portal's Logout and keeping
  the registration), `ModelCredentialSource` (the Bedrock API key as Bearer; role credentials bound to the region's
  runtime origin, never written; `ModelCredential::aws_credentials`, signed by `ModelClient` as it sends, the
  signature's x-amz-date and x-amz-security-token as `ModelTransportRequest::credential_extra_headers` under the
  credential's origin rule), and `ModelEndpointSettings::setAwsRegion` / `setAwsSso` (region, start URL, Identity
  Center region, account id, role name in `data/config/ai_model_endpoints.json`). Fixtures
  `tests/fixtures/ai_vendors/bedrock/doc-0[1-3]-*.json` are written from AWS's documented shapes, NOT captures (each
  says so). The model list is on Bedrock's control plane (ListFoundationModels), not the runtime origin: the row names
  no models path, so none is asked for; account and role are typed settings (ListAccounts / ListAccountRoles are not
  called). No Accounts dialog control yet: the row is not offered (`fixture` false), so the chat adds it with the
  capture. **Seams the 0.10.0 chat calls:** `ModelEndpointSettings::setAwsRegion` + `setAwsSso` (saved, handed to
  `ModelCredentialSource::setEndpointSettings`); a Bedrock API key through `ModelCredentialStore::saveApiKey("bedrock",
  ...)`; one `AwsSsoAccount(store, source, bedrockRow)`, `startSignIn()` (`promptReady` with the code and address,
  `finished`), `cancel()`, `startSignOut()` (`signedOut`), `resumeSavedSignIn()` after `openVault()` /
  `unlockVault()`, and the account handed to every `ModelClient` with `setTokenRefresher`.
  **OWNER STEP (Azure):** the Entra app registration, with the settings of 4.8, re-checked against Microsoft
  Learn on 2026-11-22 (entra/identity-platform/v2-oauth2-device-code, updated 2026-06-15;
  scenario-desktop-app-configuration, updated 2026-06-15; azure/foundry-classic/openai/how-to/managed-identity,
  2026-08-04, and role-based-access-control, updated 2026-11-17): accounts in any organizational directory
  (multitenant; S.A.K. uses the `organizations` authority), no personal Microsoft accounts; platform "Mobile and
  desktop applications" with redirect URI `http://localhost` (device code itself needs none); Authentication >
  Advanced settings > "Allow public client flows" = Yes; no client secret and no certificate; delegated API
  permission Azure Cognitive Services `user_impersonation` (plan 4.8's choice; the pages above do not name it);
  users need "Cognitive Services OpenAI User" (or Contributor) on the resource (up to five minutes to take
  effect), and the resource needs a custom subdomain for Entra sign-in. Then its client id goes in
  `ai/azure_entra_client_id`.
  **OWED (live):** an Azure resource and an Entra account (a code sign-in, one turn, which scope Azure accepts) and
  an AWS account (a Bedrock API key turn and an IAM Identity Center sign-in turn, each captured so the row can be
  offered): RELEASE_READINESS, "Device-code sign-in and Bedrock ... OWED live checks".
  **Proof (P4 and P5):** testpc2 rounds I, J and K (2026-11-22; each commit's message has the numbers): full build,
  drills in batched groups, clang-tidy at 0 against the bar with the fixed header filter (planted findings in
  one L4 header and one source came back), every AI test and T2. **Integration note:** the four clang-cl
  designated-initializer sites routed to L4c (`ai_mcp_http_client.cpp:362`, `ai_assistant_panel.cpp`
  2199 / 7539 / 8763, integration-line numbers) are `runHostedJob` `HostedJobBounds` lists from the
  hosted-job work that exists only on the integration line; this branch has none of those statements, so
  they are spelled out at integration (every field, `T()` / `decltype(...)()`, no `= {}`). The Entra app registration is an OWNER DASHBOARD step: send the
  coordinator the settings in 4.8 and wait for the client id; do not register it yourself.
- **Order since 2026-11-18 (D14): P2c, then P6a, then P3, P4, P5.** P2 (P2a, P2b, P2c) and P6a are done
  (L4c, 2026-11-19): all six vendors the owner gave keys for are live-tested (RELEASE_READINESS, the record in
  `docs/AI_LIVE_RUN_2026-11-19.md`). **Next: P3.** Its recorded items are the **For P3:** list under P2 above (the
  vendor's refusal of a model shown plainly in the model-list UI; the provider picker clearing
  `enable_web_search`; the plain-HTTP opt-in calls; local models' tool-calling and context facts; the list entries
  reaching the picker; Anthropic's max_tokens default in the $1 cap's reservation; the snapshot's cache prices;
  `cache_write_tokens` into `ModelUsage`) and the P3 bullet's scope.
- **P2c, Z.ai GLM: done (L4c, 2026-11-18)**, the commit message has its proof: 386b3eb0, row `zai`
  (https://api.z.ai/api/paas/v4, the OpenAI-compatible endpoint only; fixture true; quirks `reasoning_field`
  reasoning_content, `thinking_preserved` (clear_thinking false), `tool_stream`, `quota_error_codes` 1113 and
  1308-1321 never retried by ModelTransport; GLM-5.2's effort names and thinking-off switch by exact id through a new
  `equals` match in `model_facts`; the new capability fact `thinking_off`), fixtures `tests/fixtures/ai_vendors/zai`
  (m95 01-04, toolrounds 0-2), test `test_ai_model_wire_zai`, and the redactor's Z.ai and Meta key shapes. ChatWire
  keeps a chat model's reasoning_content as a "chat" reasoning item (sent back only where the row names
  `reasoning_field`) and refuses effort "none" on a thinking-switch row for a model whose record does not affirm
  `thinking_off` (DeepSeek's four models affirm it from the snapshot's toggle, so their bytes are unchanged).
  **Open (P2c):** Z.ai's preserved-thinking field is from its docs as muse carries it. The first live run did not
  prove it either: GLM-5.3-Flash's live tool call carried no reasoning_content, so the replay is still proven only on
  muse's seeds 02/03 (kept for that). GLM-5.3-Flash's thinking switch is unknown, so "none" is refused for it.
- **P6a, capped live run** (6, D9 + D14): OpenAI ($10), Anthropic, Z.ai, OpenRouter, Gemini, Meta (about $2 each),
  keys from `temp\creds.md`, streamed over ssh stdin into ACL'd files on the test PC (never a file on the
  workstation, never printed), deleted in the driver's `finally` and the deletion checked; captures replace the muse
  seeds; RELEASE_READINESS records each vendor "live-tested <date>". Also verify Anthropic's `x-api-key` and the
  Sonnet 5.x thinking-off form live.
  **Program and driver done (L4c, 2026-11-18), contract-tested with no key; the run itself is next.** 055d47b7:
  `tests/support/ai_live_run.{h,cpp}` (keys only from the files `SAK_LIVE_<VENDOR>_KEY_FILE` name, refused unless the
  redactor knows their shape; the product's ModelClient; per-vendor budget of requests, settled and uncertain dollars,
  $10 OpenAI and $2 the others; any charge above a reservation stops the whole run; scenarios models list, invalid
  model, streamed marker, tool round trip, plus Anthropic's key header and one Sonnet 5.x request with thinking
  {type: disabled}; plan-6 captures and `record.md` scanned for key values and shapes before writing),
  `test_ai_live_vendors` (label `live-ai`, which no tier runs; the six plans and their cited prices),
  `test_ai_live_run` (T2: the guards against a loopback vendor) and `scripts/run_ai_live_vendors.ps1` (standard-user
  only; deletes the six key files in its `finally`). The scripted loopback server now answers the connection that
  sends a request (a spare client connection had shifted its replies). On testpc2, `W:\l4\secret` exists, empty,
  owner Technician, one ACE (Technician full control), inheritance off. The run: `ssh testpc2 powershell -NoProfile
  -ExecutionPolicy Bypass -File C:\SakWork\l4\detach.ps1 l4c-live C:\SakWork\l4\live_outer.ps1` (output
  `W:\l4\logs\l4c-live.out`): `live_outer.ps1` starts `live_job.ps1` through `session_run.ps1 ... limited`, which runs
  the driver into `W:\l4\live\run-<time>`, and deletes any key file still there in its own `finally`. After it: copy
  `record.md` to `docs/AI_LIVE_RUN_<date>.md`, scan and decode-test the captures before they replace the muse seeds
  (the decode tests move to them), and add RELEASE_READINESS "live-tested <date>" rows.
  **Live run 1 done (2026-11-19, run 20261119-154734, testpc2 `W:\l4\live\run-20261119-074733`):** openai,
  anthropic, zai, openrouter and meta passed, 26 requests, $0.013592 settled and $0.011168 uncertain (the Sonnet
  probe's reservation); gemini did not run (its key's `AQ.` form was not a shape the redactor knew). The record is
  `docs/AI_LIVE_RUN_2026-11-19.md`. Anthropic's `x-api-key` works; the probe's {type: disabled} to
  claude-sonnet-5-5 was refused with HTTP 400 naming {type: between_tools}. Landed after it (each message has its
  proof): d9fa15eb the redactor knows Google's `AQ.` + 40 or more URL-safe base64 keys; 428f6b25 Sonnet 5.x thinking off is
  `between_tools`, as the anthropic row's `model_facts` `thinking_off_form` (the coordinator's ruling), the probe now
  goes through ModelClient with effort none and expects 200 with no thinking blocks, and a run can be limited per
  vendor (`SAK_LIVE_<VENDOR>_SCENARIOS`, the driver's `-Only "vendor=a,b;vendor=c"`); a56f46b7 the captures as
  `tests/fixtures/ai_vendors/<vendor>/live-0[1-6]*` in place of the muse seeds they twin (OpenRouter's models list
  trimmed to 16 of 447, its account id redacted; the seeds kept are listed in the message), the decode tests on them,
  and the record; 41590883 the transport test's fake bearer secret built from parts (a scan finding); a0f034e7 RELEASE_READINESS's
  per-vendor table (five live-tested, gemini and the rest contract-tested only).
  **Live run 2 done (2026-11-19, run 20261119-181426, testpc2 `W:\l4\live\run-20261119-101426`)**, started with
  `detach.ps1 l4c-live2 C:\SakWork\l4\live_outer2.ps1` (gemini every scenario, anthropic `-Only
  "anthropic=thinking-off-probe"`): anthropic passed, Sonnet 5.5 took {type: between_tools} (HTTP 200, no thinking
  block, 9 output tokens, $0.000192); gemini failed at the streamed answer: Google refused gemini-2.5-flash-lite, which
  its list held, to the new key (HTTP 404, "no longer available to new users", $0.001053 uncertain). Landed after it:
  cb0b100a the captures (`gemini/live-01..03`, `anthropic/live-07-thinking-off-between-tools`), the decode tests on them,
  the record's addendum and RELEASE_READINESS (anthropic's thinking off verified live; gemini contract-tested only,
  with the reason); 91af48b0 the live run's choice: the cheapest candidate the live list holds, the row says calls tools,
  is priced and the vendor has not refused (`LiveCandidate::refused`, citing the vendor's answer), so against run 2's
  list Gemini now runs gemini-3.1-flash-lite.
  **Live run 3 done (2026-11-19, run 20261119-192155, testpc2 `W:\l4\live\run-20261119-112154`), P6a done:**
  gemini passed on gemini-3.1-flash-lite, 5 requests, $0.002088 settled, the key in x-goog-api-key. c4b5f103: its
  captures as `gemini/live3-03..05` (apart from run 2's `live-03` refusal; its list and invalid model repeat run 2's
  and are not kept) in place of muse's 02/03 tool-call and tool-result seeds (muse's 04/05 cache calls stay: no live
  cache hit), the Gemini decode and replay tests on them, the record's third addendum, and RELEASE_READINESS's gemini
  row "live-tested 2026-11-19". The three runs' folders stay on testpc2 under `W:\l4\live`
  (`run-20261119-074733`, `run-20261119-101426`, `run-20261119-112154`: record.md, driver.log, ctest.log and the
  raw captures, the evidence behind the fixtures).
  **Live round 4 (on the shipping head; owner approval 2026-11-22, the same six keys), prepared (L4c LR,
  2026-11-23):** e12421e6 the live program at the head: each key goes through the key vault (a temporary
  passphrase-protected vault, saved, locked, unlocked and read back; the coordinator's condition, 2026-11-23, met by
  120d0a0b: in the run's own folder, `vault/<vendor>`, deleted with the keys by the program, the driver's `finally`
  and `live_outer4.ps1`'s check) and every billed request under the chat's default $1.00 cap (ModelClient names the
  16,000-token output cap; the invalid model goes with no cap); 34d05def W-D9 for this branch's aria2c launch. Lane
  wrappers `C:\SakWork\l4\live_outer4.ps1` and `live_job4.ps1` (a standard-user console job; the outer `finally`
  deletes every key file and any vault left in `W:\l4\live\run-*` and lists both); `W:\l4\secret` empty, owner
  Technician, one rule Technician:FullControl, inheritance off (the owner was Administrators after W: was remade:
  fixed). After the run: `W:\l4\xfer\lr-post.ps1` scans the run folder ON testpc2 (`scan_live4.py`: the redactor's
  shapes in UTF-8 and UTF-16) and copies only clean files to `W:\l4\xfer\live4-clean`. Proof rounds on testpc2:
  LR-A, LR-B (full builds, drills, AI tests, T2) and LR-C (the vault fix: its targets, drills, the outer sweep on a
  planted vault, AI tests); logs `W:\l4\logs\l4c-lr-r[abc]*`; `W:\l4\repo` detached at `refs/l4/l4c-lr-c` (the tree
  of 120d0a0b). The run itself is next (keys streamed by the L4c agent), then the record, the captures a decode test
  needs and the RELEASE_READINESS rows. Next batch after it: d445eda2's QVERIFY2 port and the plan route's bearer
  built at run time (coded, WIP `l4c-lr-partb`). Open (L4, integration): `ai_browser_launch.cpp`:144
  (RELEASE_READINESS, the W-D9 integration item).
  **Live round 4 done (2026-11-23, run 20261124-041346, testpc2 `W:\l4\live\run-20261123-201345`, at 120d0a0b):**
  openai, anthropic (the Sonnet 5.5 between_tools probe included), zai, openrouter and gemini passed, 29 requests,
  $0.005447 settled, $0 uncertain; every key through the run-folder vault, deleted after; the run folder scanned on
  testpc2 before the copy (32 files, 0 hits). Record `docs/AI_LIVE_RUN_2026-11-23.md`; RELEASE_READINESS rows
  "live-tested 2026-11-23 at 120d0a0b"; no capture replaces a fixture. Meta was refused before its tool round trip
  by the live program's own uncertain allowance (both requests admitted at once, 2 x 5 attempts at twice the
  16,000-token cap: $1.661325 over $1.00), not by the shipped cap ($0.085 for the same request): the program's fix
  (the second request admitted on its own) goes in the next batch, then a Meta-only re-run. **Next batch
  (coordinator, 2026-11-23):** the d445eda2 QVERIFY2 port, the plan route's bearer built at run time, that admission
  fix, and the chat cap's input estimate (cap note 1: the last reported input tokens plus the bytes added since at a
  measured bytes-per-token rate, the byte bound only where no count exists; plan 4.5). Cap note 2 (the transport's
  retries are not reserved: unbilled 429/5xx) stays as it is.
  **That batch landed (L4c LR, 2026-11-24; rounds LR-D, LR-E and LR-F on testpc2, LR-F on the final tree 3bd2d81d:
  full build, drills, tidy 0 against the bar, AI tests 86/86, T2 372/372):** 3c9842f8 the QVERIFY2 port (26 sites,
  then 0) and the plan route's bearer built at run time (scan_secrets clean); 1dbba55e the live run admits the tool
  round trip's answer on its own; 73c12e7e cap note 1 (plan 4.5). `W:\l4\repo` is detached at `refs/l4/l4c-lr-f`
  (that tree), built. **Next:** Meta's re-run on it: only `W:\l4\secret\meta.key` streamed, the same
  `live_outer4.ps1` (the other five have no key file, so they are "not run"), then its record as an addendum to
  `docs/AI_LIVE_RUN_2026-11-23.md` and Meta's RELEASE_READINESS row.
  **Meta re-run done (2026-11-24, run 20261124-112600, testpc2 `W:\l4\live\run-20261124-032559`, at 73c12e7e):**
  passed, muse-spark-1.3, 5 requests, $0.016340 settled, $0 uncertain; only Meta's key streamed, deleted by the
  driver; the run folder scanned on testpc2 before the copy (8 files, 0 hits). With round 4 all six vendors are
  live-tested on the code that ships (34 requests, $0.021787 settled). Record: the addendum to
  `docs/AI_LIVE_RUN_2026-11-23.md`; RELEASE_READINESS: Meta "live-tested 2026-11-24 at 73c12e7e".
- **P6, live checks after P4/P5** where a credential exists (SIWC and OpenRouter OAuth need a person at a browser).
- Every phase: T1 hooks, a build and its tests on a test PC (never this workstation), each guard drilled
  separately (planted, built, red, restored, rebuilt, green), one commit per area, this section updated.

**testpc2 (`ssh testpc2`, the lane's build worker).** `W:\l4\repo` is checked out detached at
`refs/l4/l4c-td-c` (WIP 4e1f0493, the tree of 9d0ddd6a), built in full after its drill, tree clean (TD round D,
`W:\l4\logs\l4c-td-rd.out`; its tidy results in `W:\l4\xfer\td-out`; the default store
`build\release-qt612\Release\data\ai_sessions` holds 500 old sessions, left as they were). Bundles removed from
`W:\l4\xfer` by exact path; L4's claim lines extended to 2026-11-21T12:00. Before: `refs/l4/l4c-p3a-k`
(WIP 2a0a23d0, the tree of b2ca6f3d), built in full after its drills, tree clean. W: was
erased in the patch lane's window on 2026-11-20 and the tree restored from a park copy; P3a's earlier round
logs are copied back to the L4c scratchpad (`l4c/w-evidence`). Before P3a: `refs/l4/l4c-p6e-a`
(WIP 716de140, the code of c4b5f103), built after its drills, tree clean. The P2c and P6 rounds'
logs stay in `W:\l4\logs` (`l4c-p2c-ra*`, `l4c-p6a-r[b-e]*`, `l4c-p6b-ra*`, `l4c-p6d-ra*`, `l4c-p6e-ra*`) and
their refs in the repo (`refs/l4/l4c-p2c-a`, `l4c-p6a-[b-e]`, `l4c-p6b-a`, `l4c-p6d-a`, `l4c-p6e-a`); the live run
folders under `W:\l4\live` (above); `W:\l4\secret` empty, Technician-only. Removed by exact path after the last
round (L4c, 2026-11-19): their bundles, drills files and round scripts in `W:\l4\xfer`, the live and contract job
scripts there and in `C:\SakWork\l4`, and the driver contracts' folders `W:\l4\live-contract` and
`W:\l4\live-contract2`. Earlier: built at
`refs/l4/l4c-p2b-b` (P2b's WIP head d09b776c, the tree of the final B4 commit), built in full after its drills,
tree clean; venv `W:\l4\venv`; logs `W:\l4\logs` (P2b: `l4c-p2b-r[ab].out`, `l4c-p2b-ra-tests.log`,
`l4c-p2b-rb-*.log`, `l4c-p2b-rb-drills{1,2}.txt`; P2a: `l4c-p2a-r[ab].out`, `l4c-p2a-rb-*`; the P1 swap:
`l4c-p1s-r[a-e].out`, `l4c-r[a-e]-*.log`). The round scripts (`p2b-r[ab].ps1`, `p2a-r[ab].ps1`) and
`drills_p2b_{1,2}.json`, `drills_p2a.json` are in `W:\l4\xfer` with `l4c-p2b-{a,b}.bundle` and
`l4c-p2a-{a,b}.bundle` (refs `refs/l4/l4c-p2b-a`, `-b` in the repo). No L4 job
runs and L4 holds no slot or queue line. Claim file `C:\TESTLAB_CLAIMS\sak-utility-l4.txt` (cpu, files
W:\l4 and C:\SakWork\l4, task SAKJobL4) runs to 2026-11-21T00:00. `W:\l4\xfer` holds `l4c-p1.bundle` and
`l4c-p1s-{a,b,c,d,e}.bundle` (the swap's rounds; refs `refs/l4/l4c-p1s-a..e` in the repo) besides the old
`l4.bundle` and `p0.bundle`. Bundles to it take base `^18d2d91a`. Local branches in this worktree, none to
merge: `l4c-p2b-wip` holds P2b's proven WIP chain (9b677f7a..d09b776c, landed with final messages and the same
trees), `l4c-p2b-wip-a` round A's chain (3fd7169f, superseded by the Ollama decode fix); `l4c-p1` and `p1c-wip2`
hold the P1 core's unproven WIP chains (afc90f7b, 3369b4ce; landed with new
messages as 376fb505..4e10ba85), `l4c-p1s` the swap's WIP chain (its trees are
2f64a0a8..e1ec3cb1). The swap's scripts (`p1s-r[a-e].ps1`, `drills_p1s_*.json`) are copied in
`C:\SakWork\l4`. Lane tooling in `C:\SakWork\l4` (copies of
the latest in the coordinator's scratchpad `l4\tp2b`, which is not durable):
- `build.ps1 <all|configure|build|target t...>`: /m:2, no MultiToolTask, `sak_script_types` alone first, this
  tree's vcpkg roots, manifest install OFF. It takes a slot by the FIFO rule (`C:\TESTLAB_CLAIMS\slot-queue.txt`:
  claim only when no other lane's queue line is above ours, else append `queue l4 <time>`; every read-change-write
  of the queue holds the file open exclusively, retrying for 30 s; the slot line's end is reckoned at the claim).
  `SAK_L4_SLOT_HELD=1` skips all of that for a caller that holds the slot.
- `test.ps1 <one|t2|r re|elev re|x re|xelev re|l re|failed>`: runs in Technician's console session through task
  SAKJobL4 (`session_run.ps1`, `ctest_job.ps1`), standard-user token or, for `elev`/`xelev`, elevated; holds the
  mutex `Global\SakL4Suite`; `x`/`xelev` write their own logs; the job puts `W:\l4\venv\Scripts` on PATH (lizard).
- `drills3.ps1 [ids]`: reads `drills.json`; one slot per batch of up to 2 h; each drill planted, built, tested red,
  restored, rebuilt, tested green, with exit codes and binary times logged to `W:\l4\logs\drills3.txt`; a drill with
  `copy_to` is built only and its planted program copied out for a rig. `mutate.ps1` plants and restores.
- `f4run.ps1` / `deltarun.ps1` / `delta2run.ps1` are the run pattern (checkout a bundle, build in one slot, a
  freshness list, T2, the file-link programs elevated with each PASS line read, drills); `kit_vm.ps1` packs a VM
  kit; `detach.ps1 <name> <script> [args]` runs a job outside the ssh session (output `W:\l4\logs\<name>.out`).
- From this workstation: `l4\runtp2.sh <script> [host]` sends a script on ssh's stdin (keep it under 16 KB; one of
  16.5 KB hung and had to be stopped by PID); send files with `scp`. One ssh connection at a time, at most one a
  minute, polls 2 minutes or more apart.

**testpc1 (`ssh testpc1`).** No L4 tree there. It has ONE build slot and its own FIFO `slot-queue.txt`; the lane's
testpc1 build scripts do not speak it yet (port `Wait-ForSlot` from `build.ps1` first). C: must stay above 35 GB
during a build. The throwaway VM `sak-l10-win11` (L10's) served the FAT drill and the MCP checks: ask the coordinator
for a window, take your own checkpoint, work in guest `C:\L4` under 1.5 GB, set `SAK_TEST_ALLOW_REAL_HARDWARE` in
your session only, revert and delete your checkpoint, leave the VM off, never touch L10's checkpoints;
`l4\p6.ps1` in the coordinator's scratchpad is the script that did it.

**Traps met by L4 (2026-11-16/17).**
- Drills: a mutant must compile and change behavior. `QFileInfo::canonicalFilePath` (no junction resolve) and
  `QFile::exists` (no link follow on Windows) make void mutants; resolve through a handle
  (`no_follow::finalPathOfHandle`) or use `std::filesystem::exists` (follows) instead. A drill restore does not
  rebuild: binaries between drills may hold the last mutation, so run nothing else in the tree meanwhile. A
  restore's green can fail for an unrelated test of the same program: read the failed function names.
- A green or skipped run proves nothing until checked: `ctest_job.ps1` once refused every elevated job and the
  caller read the previous run's log; a QSKIP prints PASS-free output with exit 0, so read each PASS line; a CLI
  test failing on its own argument error (`--size-bytes`) also "fails" the junction case.
- The test hardware guard read `x:\` as the volume until 6f3130ba; a drive root opened `\\?\X:\` is a directory.
- testpc2 shell: inside `Where-Object`, `$args` is the block's own; a multi-line `if` sent through `-Command -`
  never runs (hence `runtp2.sh`); a helper that emits lines and returns a string returns an array; a Hyper-V or
  WinNAT reserved port block refuses `listen` with "Permission denied" (`netsh int ipv4 show excludedportrange`).
- This workstation's bash collapses `\\` in heredocs into `\` (a Python `"\t"` then became a TAB in a path):
  write scripts and messages with the Write tool, and check generated files for control characters.
- Keep CRLF in the worktree (autocrlf); clang-format every changed C++ file before the hooks run; docs 7-bit ASCII.
- Cleanup by exact path only; never wildcard in shared folders (`C:\l\xfer`, `C:\l\logs`, `W:\` roots,
  `C:\TESTLAB_CLAIMS`); a lane pattern ends in a delimiter (`l4-*`, never `l4*`).

## 10. Questions for the owner

All twelve were answered on 2026-11-16 (section 0). Open items that are not questions:

- At P5, send the coordinator the Entra settings of 4.8 for registration and receive the client id.
- The Meta Contributor exclusion (3.1) is a terms-driven rule, recorded here for the owner's
  awareness; Contributor prices are much lower, but its terms forbid the confidential data S.A.K.
  sends.

## Sources

Prior research (MIT, same owner; read 2026-11-16, at f3941b85): its plan (decision D74); its
provider modules; its model-API codecs, SSE parser, transport, provider-refusal rules, prompt-cache
rule, auto-compaction, pacing and session budget; its retry policy; its vendored models.dev
manifest; its per-vendor research notes and account-terms notes (2026-10-05); its certification
notes (the recorded captures, the provider notes, MCP and OAuth); its live-run helpers. Its
recorded captures that S.A.K. replays are under `tests/fixtures/ai_vendors/`.

Vendor pages (checked 2026-11-16): dev.meta.ai/legal/terms-of-service (last updated 2026-10-09);
dev.meta.ai/docs/pricing-rate-limits; llama.developer.meta.com/docs/ (302 to dev.meta.ai/docs/);
promptfoo.dev/docs/providers/llamaApi/ (third-party note of the Llama API retirement);
openai.com/policies/sign-in-with-chatgpt-terms/ (read by the coordinator, effective 2026-11-04);
code.claude.com/docs/en/legal-and-compliance;
code.claude.com/docs/en/agent-sdk/overview; anthropic.com/legal/consumer-terms;
platform.claude.com/docs/en/api/models/list; platform.claude.com/docs/en/manage-claude/authentication;
developers.openai.com/siwc (and /quickstart, /request-client-id, /token-sharing-open-source/sign-in,
/preview-limitations, /models-and-inference); learn.chatgpt.com/docs/auth;
learn.chatgpt.com/docs/app-server; learn.chatgpt.com/docs/non-interactive-mode;
openai.com/policies/row-terms-of-use; github.com/google-gemini/gemini-cli docs/resources/tos-privacy.md;
developers.googleblog.com (Gemini CLI to Antigravity CLI); aistudio.google.com/docs/{oauth,openai,interactions,function-calling};
learn.microsoft.com Azure OpenAI v1 API lifecycle, Entra device code, `az account get-access-token`,
AzureCliCredential; prices.azure.com/api/retail/prices; docs.aws.amazon.com Bedrock API keys,
chat completions, ConverseStream, ToolSpecification, FoundationModelSummary, sso-oidc
RegisterClient and StartDeviceAuthorization, `configure export-credentials`, process credentials;
openrouter.ai/docs (oauth, models, app-attribution, responses) and openrouter.ai/terms;
docs.mistral.ai; docs.x.ai; api-docs.deepseek.com; console.groq.com/docs; docs.ollama.com;
lmstudio.ai/docs/developer; llama.cpp server README; docs.vllm.ai; docs.cloud.google.com Vertex
OpenAI compatibility and `gcloud auth print-access-token`.
