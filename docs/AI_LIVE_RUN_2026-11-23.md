# AI live run 20261124-041346

Run 20261124-041346 by test_ai_live_vendors (tests/support/ai_live_run.cpp): the product's ModelClient and ModelTransport, no other HTTP stack. Each key came from the file its SAK_LIVE_<VENDOR>_KEY_FILE variable names and appears nowhere in this record or in a capture; both were scanned for every key value and key shape before they were written. Each key reached its requests through the product's key vault, and every billed request went under the chat's default cap, as in the shipped chat.

Whole run stopped: no

| Vendor | Verdict | Model | Requests | Settled USD | Uncertain USD |
|---|---|---|---:|---:|---:|
| openai | passed | gpt-5-nano | 5 | $0.000312 | $0.000000 |
| anthropic | passed | claude-haiku-5-5 | 6 | $0.000958 | $0.000000 |
| zai | passed | glm-5.3-flash | 5 | $0.000994 | $0.000000 |
| openrouter | passed | openai/gpt-5-nano | 5 | $0.000286 | $0.000000 |
| gemini | passed | gemini-3.1-flash-lite | 5 | $0.002137 | $0.000000 |
| meta | refused | muse-spark-1.3 | 3 | $0.000762 | $0.000000 |
| all |  |  | 29 | $0.005447 | $0.000000 |

## openai

- Verdict: passed
- Key file named by SAK_LIVE_OPENAI_KEY_FILE
- Model gpt-5-nano, priced from the models.dev catalogue (https://models.dev/api.json) as prior research's vendored snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17
- The key travelled in the Authorization header
- The request took the key from the key vault (place "vault": saved in a temporary passphrase-protected vault in the run folder's vault/openai and loaded back from its file); the vault and its folder were deleted after: yes
- The chat's cap ($1.000000, output cap 16000 tokens named by ModelClient): its ledger counted $0.000312 settled, $0.000000 uncertain
- Allowance: 30 requests, $10.000000 settled, $2.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 99 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | invalid_request_error: The model `sak-live-no-such-model` does not exist or you do not have access to it. |
| streamed-answer | passed | 1 | 200 | 42 | 0 | 74 | $0.038748 | $0.000032 | $0.000000 | marker streamed in 3 deltas |
| tool-round-trip | passed | 2 | 200 | 4823 | 0 | 97 | $0.084016 | $0.000280 | $0.000000 | sak_session_search called, its word came back |

## anthropic

- Verdict: passed
- Key file named by SAK_LIVE_ANTHROPIC_KEY_FILE
- Model claude-haiku-5-5, priced from the models.dev catalogue (https://models.dev/api.json) as prior research's vendored snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17
- The key travelled in the x-api-key header
- The request took the key from the key vault (place "vault": saved in a temporary passphrase-protected vault in the run folder's vault/anthropic and loaded back from its file); the vault and its folder were deleted after: yes
- The chat's cap ($1.000000, output cap 16000 tokens named by ModelClient): its ledger counted $0.000958 settled, $0.000000 uncertain
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 6; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 15 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | not_found_error: model: sak-live-no-such-model |
| streamed-answer | passed | 1 | 200 | 57 | 0 | 9 | $0.048938 | $0.000011 | $0.000000 | marker streamed in 1 deltas |
| tool-round-trip | passed | 2 | 200 | 10505 | 5205 | 82 | $0.113910 | $0.000756 | $0.000000 | sak_session_search called, its word came back |
| thinking-off-probe | passed | 1 | 200 | 51 | 0 | 9 | $0.022245 | $0.000192 | $0.000000 | claude-sonnet-5-5 took thinking {type: between_tools}: HTTP 200, no thinking block, 9 output tokens |

## zai

- Verdict: passed
- Key file named by SAK_LIVE_ZAI_KEY_FILE
- Model glm-5.3-flash, priced from the models.dev catalogue (https://models.dev/api.json) as prior research's vendored snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17
- The key travelled in the Authorization header
- The request took the key from the key vault (place "vault": saved in a temporary passphrase-protected vault in the run folder's vault/zai and loaded back from its file); the vault and its folder were deleted after: yes
- The chat's cap ($1.000000, output cap 16000 tokens named by ModelClient): its ledger counted $0.000994 settled, $0.000000 uncertain
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 13 models listed |
| invalid-model | passed | 1 | 400 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | Unknown Model, please check the model code. |
| streamed-answer | passed | 1 | 200 | 46 | 0 | 5 | $0.049078 | $0.000010 | $0.000000 | marker streamed in 1 deltas |
| tool-round-trip | passed | 2 | 200 | 6469 | 0 | 27 | $0.117714 | $0.000984 | $0.000000 | sak_session_search called, its word came back |

## openrouter

- Verdict: passed
- Key file named by SAK_LIVE_OPENROUTER_KEY_FILE
- Model openai/gpt-5-nano, priced from OpenRouter's own models list (its pricing field, the row's price source "list"), read live in this run
- The key travelled in the Authorization header
- The request took the key from the key vault (place "vault": saved in a temporary passphrase-protected vault in the run folder's vault/openrouter and loaded back from its file); the vault and its folder were deleted after: yes
- The chat's cap ($1.000000, output cap 16000 tokens named by ModelClient): its ledger counted $0.000297 settled, $0.000000 uncertain
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 442 models listed |
| invalid-model | passed | 1 | 400 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | sak-live-no-such-model is not a valid model ID |
| streamed-answer | passed | 1 | 200 | 42 | 0 | 164 | $0.038760 | $0.000068 | $0.000000 | marker streamed in 3 deltas |
| tool-round-trip | passed | 2 | 200 | 4763 | 2304 | 208 | $0.084042 | $0.000218 | $0.000000 | sak_session_search called, its word came back |

## gemini

- Verdict: passed
- Key file named by SAK_LIVE_GEMINI_KEY_FILE
- Model gemini-3.1-flash-lite, priced from the models.dev catalogue (https://models.dev/api.json) as prior research's vendored snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17
- The key travelled in the x-goog-api-key header
- The request took the key from the key vault (place "vault": saved in a temporary passphrase-protected vault in the run folder's vault/gemini and loaded back from its file); the vault and its folder were deleted after: yes
- The chat's cap ($1.000000, output cap 16000 tokens named by ModelClient): its ledger counted $0.002137 settled, $0.000000 uncertain
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 49 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | models/sak-live-no-such-model is not found for API version v1beta, or is not supported for generateContent. Call ModelService.ListModels to see the list of available models and their supported methods. |
| streamed-answer | passed | 1 | 200 | 33 | 0 | 149 | $0.242975 | $0.000232 | $0.000000 | marker streamed in 1 deltas |
| tool-round-trip | passed | 2 | 200 | 6606 | 0 | 169 | $0.538363 | $0.001905 | $0.000000 | sak_session_search called, its word came back |

## meta

- Verdict: refused (tool-round-trip was not started: $0.000000 is booked for requests that came back with no usage; this scenario could add $1.661325 and the vendor stops at $1.000000 of it)
- Key file named by SAK_LIVE_META_KEY_FILE
- Model muse-spark-1.3, priced from the Meta row's prices_per_million_usd (https://dev.meta.ai/docs/pricing-rate-limits, read 2026-11-16)
- The key travelled in the Authorization header
- The request took the key from the key vault (place "vault": saved in a temporary passphrase-protected vault in the run folder's vault/meta and loaded back from its file); the vault and its folder were deleted after: yes
- The chat's cap ($1.000000, output cap 16000 tokens named by ModelClient): its ledger counted $0.000762 settled, $0.000000 uncertain
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 3; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 10 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | invalid_request_error: The requested model was not found. It may not exist, or this API key may not have access to it. Check the model name; GET /v1/models lists the models this API key can use. |
| streamed-answer | passed | 1 | 200 | 45 | 0 | 166 | $0.694832 | $0.000762 | $0.000000 | marker streamed in 2 deltas |
| tool-round-trip | refused | 0 | 0 | 0 | 0 | 0 | $1.661325 | $0.000000 | $0.000000 | $0.000000 is booked for requests that came back with no usage; this scenario could add $1.661325 and the vendor stops at $1.000000 of it |

---

## Round 4 notes (L4c, 2026-11-23)

The record above is the program's own `record.md`, unchanged. This round re-proves the live routes on
the code that ships for 0.10.0: commit 120d0a0b (built on testpc2 from WIP bfb331b7, the same tree, in
round LR-C), owner approval 2026-11-22 for the same six temporary keys (D14). What is new since the
three runs of 2026-11-19 (`docs/AI_LIVE_RUN_2026-11-19.md`):

- Each key reached its requests through the product's key vault (D15): saved in a temporary
  passphrase-protected vault in the run folder (`vault/<vendor>`), locked, unlocked and read back from
  its file, then deleted with its folder when the vendor ended. The driver's `finally` deleted the six
  key files at 20:14:50 ("key files left: 0", "vault folder absent"); the lane's outer wrapper found
  the secret folder empty and no vault left under `W:\l4\live`.
- Every billed request went under the chat's default $1.00 cap (ChatSpendLedger, with a price book
  the models list fills), so ModelClient named the 16,000-token output cap, as in the shipped chat;
  the invalid model went with no cap. The ledger's counts are in each vendor's section; OpenRouter's
  ledger ($0.000297) settles on OpenRouter's own reported cost, the run ($0.000286) on the list price.
- The openai row is API-key only (the plan route is its own row, openai-plan).
- Run folder on testpc2: `W:\l4\live\run-20261123-201345` (record, driver and ctest logs, 29
  captures), kept as evidence. Before anything was copied off the test PC, every file was scanned
  there for the redactor's key shapes in UTF-8 and UTF-16: 32 files, 0 hits. No capture replaces a
  fixture: the decode tests' fixtures from 2026-11-19 still describe these vendors' answers.

Meta was refused, before its tool round trip was sent, by the live program's own uncertain
allowance, not by the product. The program admitted the round trip's two requests at once, each with
every retry the row allows (Meta's `max_retries` is 4: 5 attempts), and reserved each attempt at
`reserveCost` with the input as the body's bytes plus 8,192 continuation and 2,048 allowance tokens
(about 24,100 tokens at $1.25 per million: $0.0301) and the output as twice the request's cap
(32,000 tokens at $4.25 per million: $0.1360): $0.1661 x 10 = $1.661325, over the $1.00 allowance.
On 2026-11-19 the cap was 1,024 tokens (2,048 reserved: $0.0087 an attempt), so the same round trip
reserved $0.388 and ran. The shipped chat is not affected: its ledger reserves once per request
(13,900 bytes at $1.25 per million plus 16,000 tokens at $4.25 per million: $0.085, against the
$1.00 cap) and settles on usage before the next. Fix in the live program (the round trip admits
its second request after the first has settled, each under the same worst case: $0.83 for Meta),
proven in T2; Meta's live-tested row stays at 2026-11-19 until a run on the fixed program.

Spend this round: 29 requests, $0.005447 settled, $0.000000 uncertain (OpenAI cap $10, $2 each other;
no vendor near its cap).

---

## Addendum: Meta's re-run (L4c, 2026-11-24)

Run 20261124-112600 (testpc2 `W:\l4\live\run-20261124-032559`, 03:25:59 - 03:26:51 local) on 73c12e7e
(built from WIP e8fc2180, the same tree, in round LR-F), with only Meta's key streamed: the live program
now admits the tool round trip's answer on its own, after the call has settled (1dbba55e), so each of the
two requests was admitted against the $1.00 uncertain allowance alone ($0.830663 each, the scenario's
$1.661325 in the table below). The other five vendors had no key file and were not run. Whole run
stopped: no. The program's record, Meta's section, unchanged:

- Verdict: passed
- Key file named by SAK_LIVE_META_KEY_FILE
- Model muse-spark-1.3, priced from the Meta row's prices_per_million_usd (https://dev.meta.ai/docs/pricing-rate-limits, read 2026-11-16)
- The key travelled in the Authorization header
- The request took the key from the key vault (place "vault": saved in a temporary passphrase-protected vault in the run folder's vault/meta and loaded back from its file); the vault and its folder were deleted after: yes
- The chat's cap ($1.000000, output cap 16000 tokens named by ModelClient): its ledger counted $0.016340 settled, $0.000000 uncertain
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 10 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | invalid_request_error: The requested model was not found. It may not exist, or this API key may not have access to it. Check the model name; GET /v1/models lists the models this API key can use. |
| streamed-answer | passed | 1 | 200 | 45 | 0 | 2184 | $0.694832 | $0.009339 | $0.000000 | marker streamed in 1 deltas |
| tool-round-trip | passed | 2 | 200 | 7514 | 3569 | 361 | $1.661325 | $0.007001 | $0.000000 | sak_session_search called, its word came back |

Meta: 5 requests, $0.016340 settled, $0.000000 uncertain. The streamed answer's 2,184 output tokens
(the model's own reasoning, under the chat cap's 16,000; 167 on 2026-11-19) cost $0.009339 of that. The key file was streamed at 03:24:40 (48 characters, ACL Technician only)
and deleted by the driver's finally at 03:26:51 ("key files left: 0", "vault folder absent"); the outer
wrapper found the secret folder empty and no vault under `W:\l4\live`. The run folder's 8 files were
scanned on testpc2 for the redactor's key shapes in UTF-8 and UTF-16 before the copy (0 hits) and again
here (0 hits). No capture replaces a fixture.

Round 4 in all (2026-11-23 and this re-run): all six vendors passed on the code that ships; 34 requests,
$0.021787 settled, $0.000000 uncertain.
