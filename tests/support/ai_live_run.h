// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file ai_live_run.h
/// @brief The capped live run of the model vendors (plan 6, D9 and D14): budget, scenarios, record.
///
/// test_ai_live_vendors drives the product's own ModelClient against the real vendors with the
/// owner's temporary keys; test_ai_live_run drives the same code against loopback vendors with
/// fake keys. Port of prior research's capped live-run pattern (MIT, same owner: its budget, key
/// and record helpers), written fresh for S.A.K.:
///
///  - Keys: read only from the file an environment variable names (SAK_LIVE_<VENDOR>_KEY_FILE),
///    trimmed and held in memory. A key is never an argument, never printed, never in a record. A
///    vendor whose variable is unset is "not run", never "passed"; a key whose shape the redactor
///    does not recognize is refused before anything is sent (the shape scan below would be blind
///    to it). The key then takes the shipped chat's only stored route (owner ruling D15): it is
///    saved in the product's key vault (ModelCredentialStore) in the run folder (vault/<vendor>),
///    protected by a random passphrase held in memory only (so the file never holds the key in
///    the clear), and loaded back from the file by locking and unlocking the vault, which hands it
///    to ModelCredentialSource as a vault key bound to the endpoint's origin and registered for
///    exact-value redaction. The vault and its folder are deleted when the vendor ends, and the
///    record says whether they are gone.
///  - The chat's cap (plan 4.5, the P3a-2 ruling): every client runs as the shipped chat's does,
///    with a ChatSpendLedger at the default $1.00 cap and a price book the vendor's models list
///    fills (the plan's prices are laid in as the technician's own, the lowest rank, so a vendor
///    whose catalog prices nothing is priced as the plan says). A billed request names no output
///    cap, so ModelClient names kChatCapOutputTokens (16,000) as it does in the chat. The invalid
///    model goes with no cap: the cap refuses an unpriced model before anything is sent. The
///    record gives the ledger's settled and uncertain dollars beside the run's own.
///  - Budget per vendor (prior research): requests, settled dollars (usage the vendor reported, at
///    the model's price) and uncertain dollars (requests that came back with no usage keep their
///    whole reservation). A request starts only if its declared attempts (every retry the vendor's
///    quirks allow) and their worst case (ai_model_cost.h reserveCost, input estimated as the
///    request's own bytes plus an allowance) fit: a scenario's first request when it begins, the
///    tool round trip's second once the first has settled (both at once had refused Meta's in
///    live round 4: 2 x 5 attempts at twice the 16,000-token cap, $1.66 over its $1.00
///    uncertain allowance); the first refusal ends that vendor, and nothing smaller slips in
///    after it. A charge above a request's reservation is unexpected billing and stops the whole
///    run.
///  - Scenarios: the model list (free), an invalid model (the error path), one streamed answer
///    holding a marker word, one tool round trip whose tool output is a fixed word (nothing runs
///    on the PC). Anthropic also records the header its key travels in and captures one
///    thinking-off request for a Sonnet 5.x model (effort "none", which the wire sends as the
///    between_tools form the row names; a 200 with no thinking block passes). A vendor stops at
///    its first failure; a 2xx answer the wire refuses is a contract contradiction, reported as
///    such. SAK_LIVE_<VENDOR>_SCENARIOS (comma-separated names) runs only those scenarios, the
///    free models list always first; the others are "not run", never "passed".
///  - Model choice: of the plan's candidates, those the vendor's live models list holds, the row's
///    facts say call tools, a price is known for and the vendor has not refused (LiveCandidate::
///    refused), the cheapest (input plus output dollars per million; a tie keeps the plan's
///    order). A model the list does not hold is never chosen.
///  - Captures (plan-6 schema, request headers' credential "<redacted>") and the record are scanned
///    before they are written: every string for the exact key values and for any key shape
///    sak::ai::redactSecrets knows; a hit refuses that file. Files are written with no_follow
///    (app_paths::saveFile, never replacing a name).

#pragma once

#include "sak/ai/ai_chat_spend.h"
#include "sak/ai/ai_model_cost.h"
#include "sak/ai/ai_model_credential_source.h"
#include "sak/ai/ai_model_credential_store.h"
#include "sak/ai/ai_model_vendor.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>

namespace sak::test::live {

/// A key file larger than this is not a key.
inline constexpr qsizetype kLiveKeyFileMaxBytes = 4096;
/// The output cap of every billed request: the one ModelClient names under the chat's cap.
inline constexpr int kLiveMaxOutputTokens = ai::kChatCapOutputTokens;
/// Random bytes in the key vault's passphrase (hex, so twice as many characters).
inline constexpr qsizetype kLiveVaultPassphraseBytes = 32;
/// Tokens added to a request's byte count for its input estimate (a vendor's own framing: tool
/// prompts, message wrappers).
inline constexpr qint64 kLiveInputAllowanceTokens = 2048;
/// The output reserved per request, as a multiple of its cap.
inline constexpr qint64 kLiveOutputReserveFactor = 2;
/// The longest one call may take: longer than ModelTransport's 300 s stream idle deadline.
inline constexpr int kLiveCallWaitMs = 420'000;
/// The run folder's subfolder each vendor's temporary key vault is made in (vault/<vendor>),
/// deleted when the vendor ends; the driver deletes any that is left with the key files.
inline constexpr char kLiveVaultFolder[] = "vault";
/// The variable naming the folder the record and captures go to.
inline constexpr char kLiveRunDirVariable[] = "SAK_LIVE_RUN_DIR";
/// The word the streamed answer must hold, and the word the test tool returns.
inline constexpr char kLiveMarker[] = "SAKLIVE";
inline constexpr char kLiveToolAnswer[] = "PEREGRINE";

struct LiveCaps {
    int max_requests{0};
    ai::PicoUsd max_settled{0};
    ai::PicoUsd max_uncertain{0};
};

/// One vendor's allowance (as prior research's budget allows it).
class LiveBudget {
public:
    explicit LiveBudget(LiveCaps caps) : m_caps(caps) {}

    /// Why a scenario that may make @p request_count requests and cost at most @p reservation
    /// cannot start; empty when it can. Once one is refused, every later one gets that refusal.
    [[nodiscard]] QString refusal(int request_count, ai::PicoUsd reservation);
    void spend(int request_count, ai::PicoUsd settled_amount, ai::PicoUsd uncertain_amount);

    [[nodiscard]] const LiveCaps& caps() const noexcept { return m_caps; }
    [[nodiscard]] int requests() const noexcept { return m_requests; }
    [[nodiscard]] ai::PicoUsd settled() const noexcept { return m_settled; }
    [[nodiscard]] ai::PicoUsd uncertain() const noexcept { return m_uncertain; }

private:
    LiveCaps m_caps;
    int m_requests{0};
    ai::PicoUsd m_settled{0};
    ai::PicoUsd m_uncertain{0};
    QString m_ended;
};

enum class LiveVerdict : std::uint8_t {
    NotRun,
    Passed,
    Failed,
    Refused,
};
[[nodiscard]] QString liveVerdictName(LiveVerdict verdict);

/// A model a vendor may be run on; price empty means it is priced from the vendor's own models
/// list (plan's price_from_list) or not at all.
struct LiveCandidate {
    QString model;
    std::optional<ai::ModelPriceCard> price;
    QString price_source;
    /// The reasoning effort its requests ask for; empty asks for none.
    QString effort;
    /// Where the vendor itself refused this model to a key like the run's (its answer in an
    /// earlier live run, cited): such a candidate is never chosen, whatever the list says.
    QString refused;
};

struct LiveVendorPlan {
    QString vendor_id;
    QString key_variable;
    LiveCaps caps;
    QVector<LiveCandidate> candidates;
    /// Price a candidate from the live models list's "pricing" (OpenRouter: dollars per token).
    bool price_from_list{false};
    /// Anthropic: record the key's header and capture the thinking-off form on one of these.
    QVector<LiveCandidate> thinking_probe;
};

struct LiveScenario {
    QString name;
    LiveVerdict verdict{LiveVerdict::NotRun};
    QString note;
    int requests{0};
    int http_status{0};
    qint64 input_tokens{0};
    qint64 cached_tokens{0};
    qint64 output_tokens{0};
    ai::PicoUsd reservation{0};
    ai::PicoUsd settled{0};
    ai::PicoUsd uncertain{0};
};

struct LiveVendorResult {
    QString vendor_id;
    QString key_variable;
    LiveVerdict verdict{LiveVerdict::NotRun};
    QString reason;
    QString model;
    QString price_source;
    /// The header the key traveled in (its name only).
    QString auth_header;
    /// Where the request found the key ("vault"); empty when no key was loaded.
    QString key_place;
    /// The temporary key vault's file and folder were gone once the vendor ended.
    bool vault_deleted{false};
    /// What the chat's ledger (ChatSpendLedger, the default cap) counted.
    ai::PicoUsd chat_settled{0};
    ai::PicoUsd chat_uncertain{0};
    QVector<LiveScenario> scenarios;
    QStringList captures_written;
    QStringList captures_refused;
    int requests{0};
    ai::PicoUsd settled{0};
    ai::PicoUsd uncertain{0};
};

struct LiveRunOptions {
    /// Reads an environment variable; null reads the process environment.
    std::function<QString(const QString&)> environment;
    /// The catalog to route by; null is the built-in one.
    const ai::ModelVendorRegistry* vendors{nullptr};
    /// The run's name in captures and the record.
    QString run_id;
    /// The key reaches the requests through a temporary key vault, as the shipped chat stores
    /// one (the default, and every real run). False only for a contract test that is not about
    /// the vault: the key is then held in the session, as before the vault route, which spares
    /// two 600,000-iteration key derivations per vendor run.
    bool key_through_vault{true};
};

/// The exact key values held and every key shape sak::ai::redactSecrets knows: true when @p text
/// holds one. "<redacted>" is the capture's own placeholder and is not a secret.
[[nodiscard]] bool liveTextHoldsASecret(const QString& text, const QStringList& keys);
/// liveTextHoldsASecret over every string (and key) of a JSON value.
[[nodiscard]] bool liveJsonHoldsASecret(const QJsonValue& value, const QStringList& keys);

class LiveRun {
public:
    explicit LiveRun(LiveRunOptions options);
    ~LiveRun();
    LiveRun(const LiveRun&) = delete;
    LiveRun& operator=(const LiveRun&) = delete;

    /// Runs every plan in order and returns what each did.
    [[nodiscard]] QVector<LiveVendorResult> run(const QVector<LiveVendorPlan>& plans);
    /// Why the whole run stopped (unexpected billing); empty when it did not.
    [[nodiscard]] const QString& stopReason() const noexcept { return m_stop_reason; }
    /// The run folder (SAK_LIVE_RUN_DIR); empty when the variable is not set.
    [[nodiscard]] const QString& runDirectory() const noexcept { return m_run_dir; }
    /// Writes record.md into the run folder after the redaction scan; the reason it was not.
    [[nodiscard]] QString writeRecord(const QVector<LiveVendorResult>& results) const;
    /// The record as Markdown (ASCII), as writeRecord() writes it.
    [[nodiscard]] QString recordText(const QVector<LiveVendorResult>& results) const;

    // Used by the per-vendor session in ai_live_run.cpp.
    [[nodiscard]] QString environment(const QString& name) const;
    [[nodiscard]] const ai::ModelVendorRegistry* vendors() const noexcept { return m_vendors; }
    [[nodiscard]] const QString& runId() const noexcept { return m_run_id; }
    [[nodiscard]] bool keyThroughVault() const noexcept { return m_key_through_vault; }
    [[nodiscard]] bool stopped() const noexcept { return !m_stop_reason.isEmpty(); }
    void stop(const QString& reason);
    /// Holds @p key for the scans; never written anywhere.
    void holdKey(const QString& key);
    [[nodiscard]] const QStringList& keys() const noexcept { return m_keys; }
    /// Writes @p bytes as @p relative inside the run folder unless @p holds_secret; the reason it
    /// was not written, or empty.
    [[nodiscard]] QString writeScanned(const QString& relative,
                                       const QByteArray& bytes,
                                       bool holds_secret) const;

private:
    std::function<QString(const QString&)> m_environment;
    const ai::ModelVendorRegistry* m_vendors{nullptr};
    QString m_run_id;
    bool m_key_through_vault{true};
    QString m_run_dir;
    QString m_stop_reason;
    QStringList m_keys;
    QVector<LiveCaps> m_caps;
};

/// One vendor's key on the shipped chat's only stored route (D15), as the live runs load it: read
/// only from the file the variable names, refused unless the redactor knows its shape, held for
/// the scans, saved in a temporary key vault in the run folder (vault/<vendor>) behind a random
/// passphrase held in memory only, then locked and unlocked so the key comes back from the file.
/// The vault and its folder are deleted when it is retired (and when this goes away).
class LiveKeyVault {
public:
    struct Refusal {
        LiveVerdict verdict{LiveVerdict::Failed};
        QString reason;
    };

    LiveKeyVault(LiveRun& run,
                 QString vendor_id,
                 std::shared_ptr<ai::ModelCredentialSource> credentials);
    ~LiveKeyVault();
    LiveKeyVault(const LiveKeyVault&) = delete;
    LiveKeyVault& operator=(const LiveKeyVault&) = delete;
    LiveKeyVault(LiveKeyVault&&) = delete;
    LiveKeyVault& operator=(LiveKeyVault&&) = delete;

    /// Loads the key the file @p key_variable names into @p credentials through the vault, for
    /// @p vendor; nullopt when it came through, else why not (not run, refused or failed).
    [[nodiscard]] std::optional<Refusal> load(const QString& key_variable,
                                              const ai::ModelVendorPreset& vendor);
    /// Deletes the vault and its folder: whether both are gone; nullopt when none was made.
    std::optional<bool> retire();
    /// A vault was made (load got as far as the vault).
    [[nodiscard]] bool made() const noexcept { return m_made; }

private:
    [[nodiscard]] QString loadThroughVault(const QString& key, const ai::ModelVendorPreset& vendor);

    // cppcheck-suppress uninitMemberVarPrivate ; reference member, bound by the constructor
    LiveRun& m_run;
    QString m_vendor_id;
    std::shared_ptr<ai::ModelCredentialSource> m_credentials;
    QString m_vault_folder;
    std::unique_ptr<ai::ModelCredentialStore> m_store;
    bool m_made{false};
};

}  // namespace sak::test::live
