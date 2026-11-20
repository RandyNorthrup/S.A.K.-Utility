// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_app_action_tool_handler.h"

#include "sak/ai/ai_artifact_store.h"
#include "sak/ai/ai_tool_error.h"
#include "sak/ai/approval/ai_permission_engine.h"
#include "sak/ai/tools/ai_tool_artifacts.h"
#include "sak/app_action_service.h"
#include "sak/format_utils.h"

#include <QDir>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QUuid>

#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kAppActionToolName{"sak_app_action"};
constexpr QLatin1StringView kListOperation{"list"};
constexpr QLatin1StringView kRunOperation{"run"};

// A human can meaningfully review only so many destructive items in one catastrophic-confirm modal.
// A batch action whose 'items' array exceeds this is refused (the model must split it) so every
// item the human confirms is actually shown per-item, never hidden behind a truncated JSON blob.
constexpr int kMaxReviewableCatastrophicItems = 100;
// Large enough that a real filesystem path (<4096) or registry key is never truncated; only absurd
// strings are clipped, and then with an explicit marker so the reviewer knows something was hidden.
constexpr int kConfirmItemFieldMaxChars = 2048;

// Code-point boundaries of characters that cannot be shown literally in a confirm dialog: C0/C1
// controls (invisible) and bidi/format controls that silently reorder surrounding text.
constexpr uint kC0ControlUpperExclusive = 0x20u;  // code < this => C0 control
constexpr uint kC1ControlStart = 0x7fu;           // DEL and the C1 control block start
constexpr uint kC1ControlEnd = 0x9fu;
constexpr uint kZeroWidthFormatStart = 0x200bu;   // ZERO WIDTH SPACE .. RIGHT-TO-LEFT MARK
constexpr uint kZeroWidthFormatEnd = 0x200fu;
constexpr uint kBidiEmbeddingStart = 0x202au;  // LEFT-TO-RIGHT EMBEDDING .. RIGHT-TO-LEFT OVERRIDE
constexpr uint kBidiEmbeddingEnd = 0x202eu;
constexpr uint kBidiIsolateStart = 0x2066u;    // LEFT-TO-RIGHT ISOLATE .. POP DIRECTIONAL ISOLATE
constexpr uint kBidiIsolateEnd = 0x2069u;
constexpr uint kByteOrderMark = 0xfeffu;       // ZERO WIDTH NO-BREAK SPACE / BOM
// Render a code point as a fixed-width four-hex-digit token, <U+XXXX>.
constexpr int kCodePointHexWidth = 4;
constexpr int kCodePointHexBase = 16;

/// The call's operation, trimmed and lower-cased; an omitted one is "list".
QString operationOf(const QJsonObject& arguments) {
    const QString operation =
        arguments.value(QStringLiteral("operation")).toString().trimmed().toLower();
    return operation.isEmpty() ? QString(kListOperation) : operation;
}

QString actionIdOf(const QJsonObject& arguments) {
    return arguments.value(QStringLiteral("action_id")).toString().trimmed();
}

QJsonObject failure(const QString& message, const QString& failure_class) {
    QJsonObject result = toolError(message);
    result.insert(QStringLiteral("failure_class"), failure_class);
    return result;
}

QJsonObject unavailableResult() {
    return toolError(QStringLiteral("App action service is not available"));
}

QJsonObject unknownOperationResult(const QString& operation) {
    return failure(QStringLiteral("Unknown sak_app_action operation: %1").arg(operation),
                   QStringLiteral("invalid_operation"));
}

QString errorMessageOf(const QJsonObject& result) {
    return result.value(QStringLiteral("error_message")).toString();
}

// Parse the sak_app_action 'arguments' payload fail-closed. A JSON object is taken as
// given and a JSON object string is parsed; absent means "no arguments". Anything else
// is REJECTED rather than coerced: QJsonValue::toString() would turn a wrong-typed
// argument payload into the empty string and run a mutating action with NO arguments,
// leaving the handler's own defaults to pick the destructive target.
bool parseAppActionArguments(const QJsonValue& raw, QJsonObject* out, QString* error) {
    if (raw.isUndefined() || raw.isNull()) {
        return true;
    }
    if (raw.isObject()) {
        *out = raw.toObject();
        return true;
    }
    if (raw.isString()) {
        const QString args_text = raw.toString().trimmed();
        if (args_text.isEmpty() || args_text == QLatin1String("{}")) {
            return true;
        }
        QJsonParseError parse_error;
        const QJsonDocument doc = QJsonDocument::fromJson(args_text.toUtf8(), &parse_error);
        if (parse_error.error == QJsonParseError::NoError && doc.isObject()) {
            *out = doc.object();
            return true;
        }
    }
    if (error != nullptr) {
        *error = QStringLiteral(
            "sak_app_action arguments must be a JSON object, or a JSON object string, e.g. \"{}\"");
    }
    return false;
}

// True when a code point cannot be shown literally in a confirm dialog: an invisible C0/C1
// control, or a bidi/format control that silently reorders the surrounding text.
bool requiresVisibleToken(uint code) {
    const bool control = code < kC0ControlUpperExclusive ||
                         (code >= kC1ControlStart && code <= kC1ControlEnd);
    const bool bidi_or_format = (code >= kZeroWidthFormatStart && code <= kZeroWidthFormatEnd) ||
                                (code >= kBidiEmbeddingStart && code <= kBidiEmbeddingEnd) ||
                                (code >= kBidiIsolateStart && code <= kBidiIsolateEnd) ||
                                code == kByteOrderMark;
    return control || bidi_or_format;
}

// Render a model-supplied item batch (e.g. software.clean_leftovers) as a human-reviewable,
// one-line-per-item preview for the catastrophic-confirm dialog, instead of a truncated JSON blob a
// human cannot vet. Each line shows the item's type + path (+ registry value name), clamped per
// field so a hostile long value cannot push the rest off-screen but the whole batch stays visible.
// Make one confirm field human-verifiable: control chars / newlines become VISIBLE tokens (never
// collapse whitespace -- a registry value name's spaces are significant, and two distinct
// destructive targets must not render identically), and truncation is marked explicitly.
// Every character a human cannot see (C0/C1 control) or that silently reorders what
// they see (Unicode bidi/format control) becomes a VISIBLE <U+XXXX> token, so two
// distinct destructive targets can never render identically in the confirm dialog.
QString visibleControlTokens(const QString& raw) {
    QString out;
    out.reserve(raw.size());
    for (const QChar character : raw) {
        const uint code = character.unicode();
        if (requiresVisibleToken(code)) {
            out += QStringLiteral("<U+%1>")
                       .arg(code, kCodePointHexWidth, kCodePointHexBase, QLatin1Char('0'))
                       .toUpper();
        } else {
            out += character;
        }
    }
    return out;
}

QString confirmFieldText(const QString& raw) {
    QString out = raw;
    out.replace(QLatin1Char('\r'), QStringLiteral("<CR>"));
    out.replace(QLatin1Char('\n'), QStringLiteral("<LF>"));
    out.replace(QLatin1Char('\t'), QStringLiteral("<TAB>"));
    // The three above get friendly names; EVERY other control / bidi character still
    // has to be made visible before the clamp, or a target can be spoofed.
    out = visibleControlTokens(out);
    if (out.size() > kConfirmItemFieldMaxChars) {
        out =
            out.left(kConfirmItemFieldMaxChars) +
            QStringLiteral("...[+%1 chars TRUNCATED]").arg(out.size() - kConfirmItemFieldMaxChars);
    }
    return out;
}

// Render a single JSON argument value for the human confirm dialog: strings pass
// through confirmFieldText (visible whitespace + per-field clamp); scalars render
// literally; arrays/objects render as compact JSON, likewise clamped. Never a global
// truncation that could hide a destructive target inside a larger blob.
QString confirmValueText(const QJsonValue& value) {
    if (value.isString()) {
        return confirmFieldText(value.toString());
    }
    if (value.isBool()) {
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    }
    if (value.isDouble()) {
        return QString::number(value.toDouble());
    }
    if (value.isNull() || value.isUndefined()) {
        return QStringLiteral("null");
    }
    const QJsonDocument doc = value.isArray() ? QJsonDocument(value.toArray())
                                              : QJsonDocument(value.toObject());
    return confirmFieldText(QString::fromUtf8(doc.toJson(QJsonDocument::Compact)));
}

// Render a non-batch app action's arguments one field per line, each field FULLY (up
// to the per-field clamp) with visible whitespace -- so a destructive target (path,
// disk, key) is never hidden behind a global truncation of a compact JSON blob.
QString renderArgsConfirmPreview(const QJsonObject& args) {
    const QStringList keys = args.keys();  // sorted; deterministic ordering
    QStringList lines;
    lines.reserve(keys.size());
    for (const QString& key : keys) {
        lines << QStringLiteral("%1 = \"%2\"")
                     .arg(confirmFieldText(key), confirmValueText(args.value(key)));
    }
    return lines.join(QLatin1Char('\n'));
}

QString renderItemsConfirmPreview(const QJsonArray& items) {
    QStringList lines;
    lines.reserve(items.size() + 1);
    lines << QStringLiteral("%1 to delete:")
                 .arg(countOf(items.size(), QStringLiteral("item"), QStringLiteral("items")));
    for (int i = 0; i < items.size(); ++i) {
        const QJsonObject obj = items.at(i).toObject();
        const QString type = obj.value(QStringLiteral("type")).toString();
        // Quote the field so leading/trailing whitespace is visible at the boundaries.
        QString line = QStringLiteral("%1. [%2] \"%3\"")
                           .arg(i + 1)
                           .arg(type,
                                confirmFieldText(obj.value(QStringLiteral("path")).toString()));
        const QString value = obj.value(QStringLiteral("registry_value_name")).toString();
        if (!value.isEmpty()) {
            line += QStringLiteral("  value=\"%1\"").arg(confirmFieldText(value));
        }
        lines << line;
    }
    return lines.join(QLatin1Char('\n'));
}

// Count items whose type has NO Recycle Bin and is therefore always deleted PERMANENTLY, regardless
// of use_recycle_bin (registry keys/values, services, scheduled tasks, firewall rules, shell
// extensions, and registry-backed startup entries).
int countInherentlyPermanentItems(const QJsonArray& items) {
    static const QSet<QString> kPermanentTypes = {
        QStringLiteral("registry_key"),
        QStringLiteral("registry_value"),
        QStringLiteral("service"),
        QStringLiteral("scheduled_task"),
        QStringLiteral("firewall_rule"),
        QStringLiteral("shell_extension"),
    };
    int count = 0;
    for (const auto& value : items) {
        const QJsonObject obj = value.toObject();
        // Match how validateCleanupItem accepts the type: trimmed + case-insensitive, so " Service
        // " or "Registry_Key" still trigger the permanent-delete warning they would execute under.
        const QString type = obj.value(QStringLiteral("type")).toString().trimmed().toLower();
        const bool registry_startup =
            type == QStringLiteral("startup_entry") &&
            !obj.value(QStringLiteral("registry_value_name")).toString().isEmpty();
        if (kPermanentTypes.contains(type) || registry_startup) {
            ++count;
        }
    }
    return count;
}

// Warning lines that must be surfaced to the human ABOVE the item list: a permanent
// (non-recoverable) deletion and any inherently-permanent (no-Recycle-Bin) item types -- both
// otherwise invisible in a per-item path list a confused/injected model could set.
QStringList confirmBatchWarnings(const QJsonObject& action_args, const QJsonArray& items) {
    QStringList warnings;
    if (!action_args.value(QStringLiteral("use_recycle_bin")).toBool(true)) {
        warnings << QStringLiteral(
            "WARNING: PERMANENT deletion - files/folders are NOT sent to the Recycle Bin and "
            "cannot be recovered.");
    }
    const int permanent = countInherentlyPermanentItems(items);
    if (permanent > 0) {
        warnings << (permanent == 1
                         ? QStringLiteral("WARNING: 1 item (registry/service/task/firewall) has no "
                                          "Recycle Bin and is deleted PERMANENTLY even in "
                                          "Recycle-Bin mode.")
                         : QStringLiteral("WARNING: %1 items (registry/service/task/firewall) "
                                          "have no Recycle Bin and are deleted PERMANENTLY even "
                                          "in Recycle-Bin mode.")
                               .arg(permanent));
    }
    return warnings;
}

QString managedActionSubdir(const QString& action_id) {
    QString safe = action_id;
    safe.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]")), QStringLiteral("_"));
    const QString unique = QUuid::createUuid().toString(QUuid::WithoutBraces);
    return QStringLiteral("app_actions/%1_%2").arg(safe, unique);
}

struct ManagedActionOutputRequest {
    const IAiArtifactStore* store;
    QString staging_root;
    QString subdir;
    /// The staged files' published paths, by staged path. Never null.
    const QHash<QString, QString>* published{nullptr};
    QString original;
    QString* error_message{};
};

QString managedActionOutputPath(const ManagedActionOutputRequest& request) {
    if (!request.original.isEmpty() && QFileInfo(request.original).isFile()) {
        return request.published->value(request.original);
    }
    if (!request.original.isEmpty() && QDir(request.original).exists()) {
        const QString relative = QDir(request.staging_root).relativeFilePath(request.original);
        return request.store->artifactSubdir(relative == QLatin1String(".")
                                                 ? request.subdir
                                                 : request.subdir + QLatin1Char('/') + relative,
                                             request.error_message);
    }
    return request.published->isEmpty()
               ? QString()
               : request.store->artifactSubdir(request.subdir, request.error_message);
}

bool publishStagedAppActionArtifacts(const IAiArtifactStore* store,
                                     const QString& staging_root,
                                     const QString& action_id,
                                     AppActionResult* run,
                                     QString* error_message) {
    if (run == nullptr || !run->success) {
        return true;
    }
    const QString subdir = managedActionSubdir(action_id);
    const auto published = importManagedArtifactTree(store, staging_root, subdir, error_message);
    if (!published) {
        return false;
    }
    const QString original =
        QDir::cleanPath(run->data.value(QStringLiteral("output_path")).toString());
    const QString managed_output = managedActionOutputPath({
        .store = store,
        .staging_root = staging_root,
        .subdir = subdir,
        .published = &*published,
        .original = original,
        .error_message = error_message,
    });
    if (!managed_output.isEmpty()) {
        run->data.insert(QStringLiteral("output_path"), managed_output);
    }
    run->data.insert(QStringLiteral("artifact_files"),
                     QJsonArray::fromStringList(published->values()));
    return true;
}

}  // namespace

AiAppActionToolHandler::AiAppActionToolHandler(Services services)
    : m_services(std::move(services)) {}

QStringList AiAppActionToolHandler::toolNames() const {
    return {QString(kAppActionToolName)};
}

bool AiAppActionToolHandler::available() const {
    return m_services.service != nullptr && m_services.registry != nullptr;
}

AiToolCallRequest AiAppActionToolHandler::policyRequest(const QString& tool_name,
                                                        const QJsonObject& arguments) const {
    AiToolCallRequest request;
    request.tool_name = tool_name;
    // An omitted operation is the catalog listing, as run() reads it, so it is judged as one.
    request.operation = operationOf(arguments);
    if (request.operation == kRunOperation && m_services.registry != nullptr) {
        // An administrator action leads to a UAC prompt; the runner turns this into the
        // query's needs_elevation when S.A.K. is not elevated.
        const std::optional<AppActionDescriptor> descriptor =
            m_services.registry->descriptor(actionIdOf(arguments));
        request.requires_admin = descriptor.has_value() && descriptor->requires_admin;
    }
    return request;
}

void AiAppActionToolHandler::prepare(const QString& /*tool_name*/,
                                     const QJsonObject& arguments,
                                     const AiToolCallContext& /*context*/,
                                     AiToolPreparation* preparation) const {
    if (!available()) {
        preparation->refusal = errorMessageOf(unavailableResult());
        return;
    }
    const QString operation = operationOf(arguments);
    if (operation == kListOperation) {
        return;
    }
    if (operation != kRunOperation) {
        preparation->refusal = errorMessageOf(unknownOperationResult(operation));
        return;
    }
    prepareRun(arguments, preparation);
}

void AiAppActionToolHandler::prepareRun(const QJsonObject& arguments,
                                        AiToolPreparation* preparation) const {
    const std::expected<QJsonObject, QJsonObject> action_args = actionArguments(arguments);
    if (!action_args) {
        preparation->refusal = errorMessageOf(action_args.error());
        return;
    }
    const QString action_id = actionIdOf(arguments);
    const std::expected<RunPlan, QJsonObject> plan = planRun(action_id, *action_args);
    if (!plan) {
        preparation->refusal = errorMessageOf(plan.error());
        return;
    }
    const AppActionDescriptor& descriptor = plan->descriptor;
    if (isUngatedReadOnly(descriptor)) {
        preparation->query.tool_class = AiToolClass::Read;
    }
    if (descriptor.catastrophic) {
        // Irreversible and wide (a disk wipe, a partition apply, an image flash): the judge asks
        // for the explicit human confirmation, in every mode.
        preparation->query.policy_decision.catastrophic_change = true;
    }
    preparation->subject.kind = QStringLiteral("app_action");
    preparation->subject.target = action_id;
    preparation->subject.command = runPreview(descriptor, plan->detail);
}

QJsonObject AiAppActionToolHandler::execute(const QString& /*tool_name*/,
                                            const AiToolCallContext& context,
                                            const QJsonObject& arguments,
                                            const AiToolPolicyDecision& /*decision*/) const {
    // Judged and approved before the runner started it: nothing here asks.
    return run(context, arguments, {});
}

QJsonObject AiAppActionToolHandler::run(const AiToolCallContext& context,
                                        const QJsonObject& arguments,
                                        const RunGate& gate) const {
    if (!available()) {
        return unavailableResult();
    }
    const QString operation = operationOf(arguments);
    if (operation == kListOperation) {
        return listResult();
    }
    if (operation != kRunOperation) {
        return unknownOperationResult(operation);
    }
    const std::expected<QJsonObject, QJsonObject> action_args = actionArguments(arguments);
    if (!action_args) {
        return action_args.error();
    }
    return runAction(context, actionIdOf(arguments), *action_args, gate);
}

QJsonObject AiAppActionToolHandler::listResult() const {
    const QJsonArray catalog = m_services.registry->toJsonCatalog();
    QJsonObject result;
    result.insert(QStringLiteral("success"), true);
    result.insert(QStringLiteral("operation"), QStringLiteral("list"));
    result.insert(QStringLiteral("action_count"), catalog.size());
    result.insert(QStringLiteral("actions"), catalog);
    return result;
}

std::expected<QJsonObject, QJsonObject> AiAppActionToolHandler::actionArguments(
    const QJsonObject& arguments) {
    QJsonObject action_args;
    QString args_error;
    if (!parseAppActionArguments(
            arguments.value(QStringLiteral("arguments")), &action_args, &args_error)) {
        return std::unexpected(failure(args_error, QStringLiteral("invalid_request")));
    }
    return action_args;
}

std::expected<AiAppActionToolHandler::RunPlan, QJsonObject> AiAppActionToolHandler::planRun(
    const QString& action_id, const QJsonObject& action_args) const {
    const std::optional<AppActionDescriptor> descriptor =
        m_services.registry->descriptor(action_id);
    if (!descriptor.has_value()) {
        return std::unexpected(failure(QStringLiteral("Unknown app action: %1").arg(action_id),
                                       QStringLiteral("app_action_not_found")));
    }
    // Give the human gate a per-item (or compact) argument summary so a confirm/restore prompt for
    // a mutating (esp. catastrophic) action shows EXACTLY WHAT it will run. A catastrophic batch
    // too large to review item-by-item is refused outright rather than confirmed behind a
    // truncation.
    bool too_large_to_review = false;
    QString detail = confirmDetail(*descriptor, action_args, &too_large_to_review);
    if (too_large_to_review) {
        return std::unexpected(failure(
            QStringLiteral(
                "App action '%1' was given %2 items, more than the %3 a human can review in one "
                "confirmation. Split it into batches of at most %3 items so every item can be "
                "verified before deletion.")
                .arg(descriptor->title)
                .arg(action_args.value(QStringLiteral("items")).toArray().size())
                .arg(kMaxReviewableCatastrophicItems),
            QStringLiteral("batch_too_large_to_review")));
    }
    return RunPlan{.descriptor = *descriptor, .detail = std::move(detail)};
}

QJsonObject AiAppActionToolHandler::runAction(const AiToolCallContext& context,
                                              const QString& action_id,
                                              const QJsonObject& action_args,
                                              const RunGate& gate) const {
    if (m_services.registry == nullptr) {
        return unavailableResult();
    }
    const std::expected<RunPlan, QJsonObject> plan = planRun(action_id, action_args);
    if (!plan) {
        return plan.error();
    }
    if (gate) {
        if (const std::optional<QJsonObject> blocked =
                gate(context, plan->descriptor, plan->detail)) {
            return *blocked;
        }
    }
    return startAction(context, action_id, action_args, *plan);
}

QJsonObject AiAppActionToolHandler::startAction(const AiToolCallContext& context,
                                                const QString& action_id,
                                                const QJsonObject& action_args,
                                                const RunPlan& plan) const {
    context.reportNote(QStringLiteral("Running app action: %1").arg(plan.descriptor.title));
    QString error;
    const AppActionResult run = invokeWithStaging(context, action_id, action_args, &error);
    QJsonObject result;
    result.insert(QStringLiteral("success"), run.success);
    result.insert(QStringLiteral("operation"), QStringLiteral("run"));
    result.insert(QStringLiteral("action_id"), action_id);
    result.insert(QStringLiteral("message"), run.message);
    result.insert(QStringLiteral("data"), run.data);
    if (!run.success && !error.isEmpty()) {
        result.insert(QStringLiteral("error"), error);
    }
    return result;
}

AppActionResult AiAppActionToolHandler::invokeWithStaging(const AiToolCallContext& context,
                                                          const QString& action_id,
                                                          const QJsonObject& action_args,
                                                          QString* error_message) const {
    // A local, never a member: nothing another thread does can replace the folder this call's
    // action is writing into, or the store its files are published to.
    std::optional<QTemporaryDir> staging;
    // A chat's call, or a Workflows-tab run's (its own artifacts, no chat).
    const std::shared_ptr<const IAiArtifactStore> artifacts =
        context.artifacts || !context.session_id.isEmpty() ? aiToolArtifactStore(context) : nullptr;
    if (m_services.service != nullptr && artifacts) {
        staging.emplace();
        if (!staging->isValid()) {
            return {
                .success = false,
                .message = QStringLiteral("Could not create secure app-action staging"),
                .data = {},
            };
        }
        staging->setAutoRemove(false);
    }
    AppActionResult run;
    {
        std::optional<AppActionService::OutputDirectoryScope> output_directory;
        if (staging) {
            output_directory.emplace(*m_services.service, staging->path());
        }
        // Stop reaches the action: a cancellable action (every async one, and the quick actions,
        // whose cancel reaches the elevated helper) polls this and stops part-way.
        run = m_services.registry->invoke(
            action_id, action_args, error_message, context.cancelCheck());
    }
    if (!staging) {
        return run;
    }
    if (!publishStagedAppActionArtifacts(
            artifacts.get(), staging->path(), action_id, &run, error_message)) {
        run.success = false;
        run.message = QStringLiteral("App-action artifact publication failed: %1")
                          .arg(error_message == nullptr ? QString() : *error_message);
    }
    cleanupStaging(staging->path(), &run, error_message);
    return run;
}

void AiAppActionToolHandler::cleanupStaging(const QString& staging_root,
                                            AppActionResult* run,
                                            QString* error_message) {
    QString cleanup_error;
    const bool cleaned = removeStagingTreeWithoutFollowingReparse(staging_root, &cleanup_error);
    if (cleaned || run == nullptr) {
        return;
    }
    run->success = false;
    run->message = QStringLiteral("App-action staging cleanup failed: %1").arg(cleanup_error);
    if (error_message != nullptr) {
        *error_message = std::move(cleanup_error);
    }
}

bool AiAppActionToolHandler::isUngatedReadOnly(const AppActionDescriptor& descriptor) {
    // Requiring read_only==true (not merely the absence of risk flags) is fail-closed: a future
    // action left all-false but NOT marked read_only still hits the gate instead of silently
    // skipping it.
    return descriptor.read_only && !descriptor.mutating && !descriptor.destructive &&
           !descriptor.requires_admin && !descriptor.catastrophic;
}

QString AiAppActionToolHandler::runPreview(const AppActionDescriptor& descriptor,
                                           const QString& detail) {
    const QString admin_suffix =
        descriptor.requires_admin ? QStringLiteral(" (requires administrator)") : QString();
    const QString detail_suffix = detail.isEmpty() ? QString() : QStringLiteral(" - ") + detail;
    return QStringLiteral("Run app action '%1'%2%3")
        .arg(descriptor.title, admin_suffix, detail_suffix);
}

QString AiAppActionToolHandler::confirmDetail(const AppActionDescriptor& descriptor,
                                              const QJsonObject& action_args,
                                              bool* too_large_to_review) {
    Q_ASSERT(too_large_to_review != nullptr);
    *too_large_to_review = false;
    if (action_args.isEmpty()) {
        return {};
    }
    if (action_args.value(QStringLiteral("items")).isArray()) {
        const QJsonArray items = action_args.value(QStringLiteral("items")).toArray();
        if (descriptor.catastrophic && items.size() > kMaxReviewableCatastrophicItems) {
            *too_large_to_review = true;
            return {};
        }
        QStringList blocks = confirmBatchWarnings(action_args, items);
        // Every OTHER argument still reaches the handler and can change what the batch
        // does (output path, recycle-bin flag, override switches). Show them too instead
        // of letting an 'items' array suppress the rest of what is being authorized.
        QJsonObject other_args = action_args;
        other_args.remove(QStringLiteral("items"));
        if (!other_args.isEmpty()) {
            blocks << renderArgsConfirmPreview(other_args);
        }
        blocks << renderItemsConfirmPreview(items);
        return blocks.join(QLatin1Char('\n'));
    }
    // A non-batch action: render EVERY field fully (per-field clamp only), never a
    // global 200-char cut of the compact JSON that could hide the destructive target
    // (path/disk/key) off the end. Mirrors the batch path's per-field rendering.
    return renderArgsConfirmPreview(action_args);
}

}  // namespace sak::ai
