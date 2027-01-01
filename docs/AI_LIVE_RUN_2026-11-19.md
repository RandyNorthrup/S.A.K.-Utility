# AI live run 20261119-154734

Run 20261119-154734 by test_ai_live_vendors (tests/support/ai_live_run.cpp): the product's ModelClient and ModelTransport, no other HTTP stack. Each key came from the file its SAK_LIVE_<VENDOR>_KEY_FILE variable names and appears nowhere in this record or in a capture; both were scanned for every key value and key shape before they were written.

Whole run stopped: no

| Vendor | Verdict | Model | Requests | Settled USD | Uncertain USD |
|---|---|---|---:|---:|---:|
| openai | passed | gpt-5-nano | 5 | $0.000215 | $0.000000 |
| anthropic | passed | claude-haiku-5-5 | 6 | $0.000766 | $0.011168 |
| zai | passed | glm-5.3-flash | 5 | $0.001007 | $0.000000 |
| openrouter | passed | openai/gpt-5-nano | 5 | $0.000435 | $0.000000 |
| gemini | not run | - | 0 | $0.000000 | $0.000000 |
| meta | passed | muse-spark-1.3 | 5 | $0.011171 | $0.000000 |
| all |  |  | 26 | $0.013592 | $0.011168 |

## openai

- Verdict: passed
- Key file named by SAK_LIVE_OPENAI_KEY_FILE
- Model gpt-5-nano, priced from the models.dev catalogue (https://models.dev/api.json) as prior research's vendored snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17
- The key travelled in the Authorization header
- Allowance: 30 requests, $10.000000 settled, $2.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 98 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | invalid_request_error: The model `sak-live-no-such-model` does not exist or you do not have access to it. |
| streamed-answer | passed | 1 | 200 | 42 | 0 | 98 | $0.002806 | $0.000042 | $0.000000 | marker streamed in 3 deltas |
| tool-round-trip | passed | 2 | 200 | 4818 | 2304 | 89 | $0.012131 | $0.000173 | $0.000000 | sak_session_search called, its word came back |

## anthropic

- Verdict: passed
- Key file named by SAK_LIVE_ANTHROPIC_KEY_FILE
- Model claude-haiku-5-5, priced from the models.dev catalogue (https://models.dev/api.json) as prior research's vendored snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17
- The key travelled in the x-api-key header
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 6; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 15 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | not_found_error: model: sak-live-no-such-model |
| streamed-answer | passed | 1 | 200 | 57 | 0 | 9 | $0.004010 | $0.000011 | $0.000000 | marker streamed in 1 deltas |
| tool-round-trip | passed | 2 | 200 | 10505 | 5205 | 82 | $0.024053 | $0.000756 | $0.000000 | sak_session_search called, its word came back |
| thinking-off-probe | passed | 1 | 400 | 0 | 0 | 0 | $0.033503 | $0.000000 | $0.011168 | claude-sonnet-5-5 with thinking {type: disabled}: HTTP 400: invalid_request_error: To turn thinking off on this model, send "thinking": {"type": "between_tools"} instead of {"type": "disabled"}. The model does not think before responding. The short updates it writes between tool calls come back as t |

## zai

- Verdict: passed
- Key file named by SAK_LIVE_ZAI_KEY_FILE
- Model glm-5.3-flash, priced from the models.dev catalogue (https://models.dev/api.json) as prior research's vendored snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17
- The key travelled in the Authorization header
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 12 models listed |
| invalid-model | passed | 1 | 400 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | Unknown Model, please check the model code. |
| streamed-answer | passed | 1 | 200 | 46 | 0 | 32 | $0.004149 | $0.000023 | $0.000000 | marker streamed in 1 deltas |
| tool-round-trip | passed | 2 | 200 | 6469 | 0 | 27 | $0.027857 | $0.000984 | $0.000000 | sak_session_search called, its word came back |

## openrouter

- Verdict: passed
- Key file named by SAK_LIVE_OPENROUTER_KEY_FILE
- Model openai/gpt-5-nano, priced from OpenRouter's own models list (its pricing field, the row's price source "list"), read live in this run
- The key travelled in the Authorization header
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 447 models listed |
| invalid-model | passed | 1 | 400 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | sak-live-no-such-model is not a valid model ID |
| streamed-answer | passed | 1 | 200 | 42 | 0 | 218 | $0.002817 | $0.000090 | $0.000000 | marker streamed in 3 deltas |
| tool-round-trip | passed | 2 | 200 | 4763 | 2304 | 527 | $0.012157 | $0.000346 | $0.000000 | sak_session_search called, its word came back |

## gemini

- Verdict: not run (SAK_LIVE_GEMINI_KEY_FILE is not set)
- Key file named by SAK_LIVE_GEMINI_KEY_FILE
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_GEMINI_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_GEMINI_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_GEMINI_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_GEMINI_KEY_FILE is not set |

## meta

- Verdict: passed
- Key file named by SAK_LIVE_META_KEY_FILE
- Model muse-spark-1.3, priced from the Meta row's prices_per_million_usd (https://dev.meta.ai/docs/pricing-rate-limits, read 2026-11-16)
- The key travelled in the Authorization header
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 10 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | invalid_request_error: The requested model was not found. It may not exist, or this API key may not have access to it. Check the model name; GET /v1/models lists the models this API key can use. |
| streamed-answer | passed | 1 | 200 | 45 | 0 | 167 | $0.058345 | $0.000766 | $0.000000 | marker streamed in 1 deltas |
| tool-round-trip | passed | 2 | 200 | 7983 | 3569 | 1024 | $0.388353 | $0.010405 | $0.000000 | sak_session_search called, its word came back |

---

# Addendum: the second live run, 20261119-181426

The same day's second run (testpc2 run folder W:\l4\live\run-20261119-101426, local time):
Gemini with every scenario, Anthropic with only its thinking-off probe (the driver's
-Only "anthropic=thinking-off-probe"). Its record.md follows as written, each heading one level
down; nothing else is changed. Its captures are tests/fixtures/ai_vendors/gemini/live-01..03 and
anthropic/live-07-thinking-off-between-tools.

## AI live run 20261119-181426

Run 20261119-181426 by test_ai_live_vendors (tests/support/ai_live_run.cpp): the product's ModelClient and ModelTransport, no other HTTP stack. Each key came from the file its SAK_LIVE_<VENDOR>_KEY_FILE variable names and appears nowhere in this record or in a capture; both were scanned for every key value and key shape before they were written.

Whole run stopped: no

| Vendor | Verdict | Model | Requests | Settled USD | Uncertain USD |
|---|---|---|---:|---:|---:|
| openai | not run | - | 0 | $0.000000 | $0.000000 |
| anthropic | passed | - | 2 | $0.000192 | $0.000000 |
| zai | not run | - | 0 | $0.000000 | $0.000000 |
| openrouter | not run | - | 0 | $0.000000 | $0.000000 |
| gemini | failed | gemini-2.5-flash-lite | 3 | $0.000000 | $0.001053 |
| meta | not run | - | 0 | $0.000000 | $0.000000 |
| all |  |  | 5 | $0.000192 | $0.001053 |

### openai

- Verdict: not run (SAK_LIVE_OPENAI_KEY_FILE is not set)
- Key file named by SAK_LIVE_OPENAI_KEY_FILE
- Allowance: 30 requests, $10.000000 settled, $2.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENAI_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENAI_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENAI_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENAI_KEY_FILE is not set |

### anthropic

- Verdict: passed
- Key file named by SAK_LIVE_ANTHROPIC_KEY_FILE
- The key travelled in the x-api-key header
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 2; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 15 models listed |
| thinking-off-probe | passed | 1 | 200 | 51 | 0 | 9 | $0.022245 | $0.000192 | $0.000000 | claude-sonnet-5-5 took thinking {type: between_tools}: HTTP 200, no thinking block, 9 output tokens |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | not asked for in SAK_LIVE_ANTHROPIC_SCENARIOS |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | not asked for in SAK_LIVE_ANTHROPIC_SCENARIOS |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | not asked for in SAK_LIVE_ANTHROPIC_SCENARIOS |

### zai

- Verdict: not run (SAK_LIVE_ZAI_KEY_FILE is not set)
- Key file named by SAK_LIVE_ZAI_KEY_FILE
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ZAI_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ZAI_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ZAI_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ZAI_KEY_FILE is not set |

### openrouter

- Verdict: not run (SAK_LIVE_OPENROUTER_KEY_FILE is not set)
- Key file named by SAK_LIVE_OPENROUTER_KEY_FILE
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENROUTER_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENROUTER_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENROUTER_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENROUTER_KEY_FILE is not set |

### gemini

- Verdict: failed (streamed-answer: This model models/gemini-2.5-flash-lite is no longer available to new users. Please update your code to use models/gemini-3.5-flash-lite for the latest features and improvements. We recommend you to use the Interactions API (https://aistudio.google.com/docs/get-started).)
- Key file named by SAK_LIVE_GEMINI_KEY_FILE
- Model gemini-2.5-flash-lite, priced from the models.dev catalogue (https://models.dev/api.json) as prior research's vendored snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17
- The key travelled in the x-goog-api-key header
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 3; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 50 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | models/sak-live-no-such-model is not found for API version v1beta, or is not supported for generateContent. Call ModelService.ListModels to see the list of available models and their supported methods. |
| streamed-answer | failed | 1 | 404 | 0 | 0 | 0 | $0.005265 | $0.000000 | $0.001053 | This model models/gemini-2.5-flash-lite is no longer available to new users. Please update your code to use models/gemini-3.5-flash-lite for the latest features and improvements. We recommend you to use the Interactions API (https://aistudio.google.com/docs/get-started). |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | streamed-answer: This model models/gemini-2.5-flash-lite is no longer available to new users. Please update your code to use models/gemini-3.5-flash-lite for the latest features and improvements. We recommend you to use the Interactions API (https://aistudio.google.com/docs/get-started). |

### meta

- Verdict: not run (SAK_LIVE_META_KEY_FILE is not set)
- Key file named by SAK_LIVE_META_KEY_FILE
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_META_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_META_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_META_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_META_KEY_FILE is not set |

---

# Addendum: the third live run, 20261119-192155

The same day's third run (testpc2 run folder W:\l4\live\run-20261119-112154, local time):
Gemini only, every scenario, on gemini-3.1-flash-lite (the live run's model choice after run 2:
the cheapest listed, tool-calling, priced model Google had not refused). Its record.md follows as
written, each heading one level down; nothing else is changed. Its captures are
tests/fixtures/ai_vendors/gemini/live3-03..05 (its models list and invalid model repeat run 2's
live-01 and live-02 and are not kept).

## AI live run 20261119-192155

Run 20261119-192155 by test_ai_live_vendors (tests/support/ai_live_run.cpp): the product's ModelClient and ModelTransport, no other HTTP stack. Each key came from the file its SAK_LIVE_<VENDOR>_KEY_FILE variable names and appears nowhere in this record or in a capture; both were scanned for every key value and key shape before they were written.

Whole run stopped: no

| Vendor | Verdict | Model | Requests | Settled USD | Uncertain USD |
|---|---|---|---:|---:|---:|
| openai | not run | - | 0 | $0.000000 | $0.000000 |
| anthropic | not run | - | 0 | $0.000000 | $0.000000 |
| zai | not run | - | 0 | $0.000000 | $0.000000 |
| openrouter | not run | - | 0 | $0.000000 | $0.000000 |
| gemini | passed | gemini-3.1-flash-lite | 5 | $0.002088 | $0.000000 |
| meta | not run | - | 0 | $0.000000 | $0.000000 |
| all |  |  | 5 | $0.002088 | $0.000000 |

### openai

- Verdict: not run (SAK_LIVE_OPENAI_KEY_FILE is not set)
- Key file named by SAK_LIVE_OPENAI_KEY_FILE
- Allowance: 30 requests, $10.000000 settled, $2.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENAI_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENAI_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENAI_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENAI_KEY_FILE is not set |

### anthropic

- Verdict: not run (SAK_LIVE_ANTHROPIC_KEY_FILE is not set)
- Key file named by SAK_LIVE_ANTHROPIC_KEY_FILE
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ANTHROPIC_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ANTHROPIC_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ANTHROPIC_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ANTHROPIC_KEY_FILE is not set |
| thinking-off-probe | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ANTHROPIC_KEY_FILE is not set |

### zai

- Verdict: not run (SAK_LIVE_ZAI_KEY_FILE is not set)
- Key file named by SAK_LIVE_ZAI_KEY_FILE
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ZAI_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ZAI_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ZAI_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_ZAI_KEY_FILE is not set |

### openrouter

- Verdict: not run (SAK_LIVE_OPENROUTER_KEY_FILE is not set)
- Key file named by SAK_LIVE_OPENROUTER_KEY_FILE
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENROUTER_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENROUTER_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENROUTER_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_OPENROUTER_KEY_FILE is not set |

### gemini

- Verdict: passed
- Key file named by SAK_LIVE_GEMINI_KEY_FILE
- Model gemini-3.1-flash-lite, priced from the models.dev catalogue (https://models.dev/api.json) as prior research's vendored snapshot (MIT, same owner, f3941b85) carries it, sha256 f6239a24...d9cad7, fetched 2026-10-17
- The key travelled in the x-goog-api-key header
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 5; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | passed | 1 | 200 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | 50 models listed |
| invalid-model | passed | 1 | 404 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | models/sak-live-no-such-model is not found for API version v1beta, or is not supported for generateContent. Call ModelService.ListModels to see the list of available models and their supported methods. |
| streamed-answer | passed | 1 | 200 | 33 | 0 | 128 | $0.018334 | $0.000201 | $0.000000 | marker streamed in 1 deltas |
| tool-round-trip | passed | 2 | 200 | 6597 | 0 | 159 | $0.089080 | $0.001888 | $0.000000 | sak_session_search called, its word came back |

### meta

- Verdict: not run (SAK_LIVE_META_KEY_FILE is not set)
- Key file named by SAK_LIVE_META_KEY_FILE
- Allowance: 30 requests, $2.000000 settled, $1.000000 uncertain
- Captures written: 0; refused: none

| Scenario | Verdict | Requests | HTTP | Input tokens | Cached tokens | Output tokens | Reserved USD | Settled USD | Uncertain USD | Note |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| models-list | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_META_KEY_FILE is not set |
| invalid-model | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_META_KEY_FILE is not set |
| streamed-answer | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_META_KEY_FILE is not set |
| tool-round-trip | not run | 0 | 0 | 0 | 0 | 0 | $0.000000 | $0.000000 | $0.000000 | SAK_LIVE_META_KEY_FILE is not set |
