// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai/tools/ai_offline_tool_handler.h"

#include "sak/ai/ai_artifact_store.h"
#include "sak/ai/ai_offline_downloader_tool_runner.h"
#include "sak/ai/ai_tool_error.h"
#include "sak/ai/tools/ai_tool_artifacts.h"
#include "sak/app_paths.h"
#include "sak/hosted_job_thread.h"
#include "sak/layout_constants.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>

#include <optional>
#include <utility>

namespace sak::ai {

namespace {

constexpr QLatin1StringView kOfflineToolName{"sak_offline_downloader"};
/// Index of the slash after a drive root ("C:/"): the walk for a link stops there.
constexpr qsizetype kDriveRootSlashIndex = 2;
/// The longest package-progress message a result carries.
constexpr int kPackageEventMessageMaxChars = 1000;
/// How often the job looks at the call's cancel check.
constexpr int kOfflineWaitSliceMs = 50;
/// After a Stop, how long an offline operation has to end before its job is reported and
/// contained. Its worker checks the cancel flag between packages and between download chunks.
constexpr int kOfflineStopGraceMs = 30'000;
constexpr int kPackageFileResultLimit = 200;
constexpr int kPackageArtifactDisplayLimit = 20;
constexpr int kPackageLogLineResultLimit = 80;

// Bound on the package list one tool call may carry. An unbounded array is an unbounded
// allocation here and, on the direct-download path, unbounded network work, so an
// oversized list is refused instead of dispatched.
constexpr int kMaxToolPackageItems = 128;
constexpr int kMaxPackageVersionChars = 64;

// One entry of a model-supplied package list, sanitized or refused. Returns a non-empty
// message naming the reason; on success writes the vetted id/version pair.
QString packageItemError(const QJsonValue& value, QPair<QString, QString>* package) {
    if (!value.isObject()) {
        return QStringLiteral("Package list contains a non-object item");
    }
    const QJsonObject object = value.toObject();
    const QString raw_id = object.value(QStringLiteral("package_id")).toString().trimmed();
    const QString package_id = AiPackageToolHandler::safePackageToken(raw_id);
    if (package_id.isEmpty()) {
        // Fail closed: distinguish an absent id from one carrying illegal
        // characters (rejected, not repaired) so the caller is not misled.
        return raw_id.isEmpty()
                   ? QStringLiteral("Package item missing package_id")
                   : QStringLiteral("Package item has an invalid package_id: %1").arg(raw_id);
    }
    // A present-but-wrong-typed version must not coerce to empty: downstream an empty
    // version means "latest", so the operation would silently fetch a DIFFERENT
    // version than the malformed argument asked for.
    const QJsonValue version_value = object.value(QStringLiteral("version"));
    if (!version_value.isUndefined() && !version_value.isNull() && !version_value.isString()) {
        return QStringLiteral("Package item '%1' has a non-string version").arg(package_id);
    }
    const QString version = version_value.toString().trimmed();
    if (version.size() > kMaxPackageVersionChars) {
        return QStringLiteral("Package item '%1' has an over-long version").arg(package_id);
    }
    *package = {package_id, version};
    return {};
}

QVector<QPair<QString, QString>> packagesFromJson(const QJsonArray& array, QString* error_message) {
    QVector<QPair<QString, QString>> packages;
    if (array.size() > kMaxToolPackageItems) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("Package list has %1 items (limit %2)")
                                 .arg(array.size())
                                 .arg(kMaxToolPackageItems);
        }
        return {};
    }
    packages.reserve(array.size());
    for (const auto& value : array) {
        QPair<QString, QString> package;
        const QString item_error = packageItemError(value, &package);
        if (!item_error.isEmpty()) {
            if (error_message != nullptr) {
                *error_message = item_error;
            }
            return {};
        }
        packages.append(package);
    }
    return packages;
}

// Strict parse of the install_bundle 'packed_only' air-gap flag. Absent -> false
// (the flag is opt-in). A genuine JSON bool is honored; a canonical string form
// ("true"/"false", case-insensitive) is honored so a caller that stringifies the
// flag still takes effect. Any other present-but-wrong-typed value is REJECTED via
// the returned bool (fail closed) rather than silently coerced to false by
// QJsonValue::toBool(), which would disable the intended air-gap and let the
// install fetch from the network.
bool parsePackedOnlyArg(const QJsonValue& value, bool* out, QString* error) {
    if (value.isUndefined() || value.isNull()) {
        *out = false;
        return true;
    }
    if (value.isBool()) {
        *out = value.toBool();
        return true;
    }
    if (value.isString()) {
        const QString text = value.toString().trimmed().toLower();
        if (text == QLatin1String("true") || text == QLatin1String("false")) {
            *out = (text == QLatin1String("true"));
            return true;
        }
    }
    if (error != nullptr) {
        *error = QStringLiteral(
            "install_bundle 'packed_only' must be a boolean (or the string \"true\"/\"false\")");
    }
    return false;
}

QJsonArray presetToJson(const PackageList& preset) {
    QJsonArray packages;
    for (const auto& entry : preset.entries) {
        QJsonObject item;
        item.insert(QStringLiteral("package_id"), entry.package_id);
        item.insert(QStringLiteral("version"), entry.version);
        item.insert(QStringLiteral("notes"), entry.notes);
        item.insert(QStringLiteral("pinned"), entry.pinned);
        packages.append(item);
    }
    return packages;
}

// True when @p path is @p root or lives under it (Windows path comparison is
// case-insensitive; both sides are cleaned to '/' separators first).
bool pathIsWithinRoot(const QString& path, const QString& root) {
    if (root.trimmed().isEmpty()) {
        return false;
    }
    const QString clean_root = QDir::cleanPath(root);
    if (clean_root.isEmpty()) {
        return false;
    }
    return path.compare(clean_root, Qt::CaseInsensitive) == 0 ||
           path.startsWith(clean_root + QLatin1Char('/'), Qt::CaseInsensitive);
}

// Locations a download from an elevated process must never reach: the Windows and Program
// Files trees, the app's own install directory, and the Start Menu trees -- the last because
// they carry Startup, so a dropped installer there would run on the next logon. Built per
// call because the environment is read live; an unset variable contributes nothing.
QStringList offlineProtectedOutputRoots() {
    const QString app_data = qEnvironmentVariable("APPDATA");
    const QString program_data = qEnvironmentVariable("ProgramData");
    QStringList roots{
        qEnvironmentVariable("SystemRoot"),
        qEnvironmentVariable("ProgramFiles"),
        qEnvironmentVariable("ProgramFiles(x86)"),
        QCoreApplication::applicationDirPath(),
    };
    if (!app_data.isEmpty()) {
        roots << app_data + QStringLiteral("/Microsoft/Windows/Start Menu");
    }
    if (!program_data.isEmpty()) {
        roots << program_data + QStringLiteral("/Microsoft/Windows/Start Menu");
    }
    return roots;
}

// The first existing component of @p cleaned that is a link/junction, or an empty string when
// the whole chain is real. Every ancestor is walked, not just the leaf: a junction anywhere
// along the path redirects the write, so a root-only check would land the download elsewhere
// while every root test above still passed.
QString offlineOutputLinkComponent(const QString& cleaned) {
    for (QString probe = cleaned; !probe.isEmpty();) {
        const QFileInfo info(probe);
        if (info.exists() && info.isSymLink()) {
            return probe;
        }
        const qsizetype slash = probe.lastIndexOf(QLatin1Char('/'));
        if (slash <= kDriveRootSlashIndex) {
            break;
        }
        probe.truncate(slash);
    }
    return {};
}

// Fail-closed validation of a model-supplied offline-downloader output directory. The
// model can name any path and this process runs elevated, so a downloaded installer
// must never land in a system/startup location, and must never be written THROUGH a
// junction or symlink that redirects it somewhere else. Relative paths are refused
// outright rather than being resolved against whatever the current directory happens
// to be.
bool offlineOutputDirectoryIsAllowed(const QString& output_dir, QString* error) {
    const QString cleaned = QDir::cleanPath(output_dir);
    if (cleaned.isEmpty() || !QDir::isAbsolutePath(cleaned)) {
        if (error != nullptr) {
            *error = QStringLiteral("offline downloader 'output_dir' must be an absolute path: %1")
                         .arg(output_dir);
        }
        return false;
    }
    const QStringList protected_roots = offlineProtectedOutputRoots();
    for (const auto& root : protected_roots) {
        if (pathIsWithinRoot(cleaned, root)) {
            if (error != nullptr) {
                *error = QStringLiteral(
                             "offline downloader 'output_dir' is inside a protected system "
                             "location and was refused: %1")
                             .arg(output_dir);
            }
            return false;
        }
    }
    const QString link_component = offlineOutputLinkComponent(cleaned);
    if (!link_component.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral(
                         "offline downloader 'output_dir' resolves through a "
                         "link/junction and was refused: %1")
                         .arg(link_component);
        }
        return false;
    }
    return true;
}

bool offlineCreatesDefaultOutput(const QString& operation) {
    return AiOfflineToolHandler::needsPackages(operation);
}

QString packedOnlyArgumentError(const QString& operation, const QJsonObject& args) {
    if (operation != QLatin1String("install_bundle")) {
        return {};
    }
    bool packed_only = false;
    QString error;
    return parsePackedOnlyArg(args.value(QStringLiteral("packed_only")), &packed_only, &error)
               ? QString()
               : error;
}

QString offlinePackageRequestError(const QString& operation,
                                   const QVector<QPair<QString, QString>>& packages,
                                   const QString& parse_error) {
    if (!AiOfflineToolHandler::needsPackages(operation) || !packages.isEmpty()) {
        return {};
    }
    return parse_error.isEmpty() ? QStringLiteral("%1 requires at least one package").arg(operation)
                                 : parse_error;
}

// Whether the caller-supplied 'output_dir' argument may be used, writing the refusal to
// @p error when it may not. A wrong-typed value is rejected rather than coerced:
// QJsonValue::toString() would turn it into the empty string that means "use the session's
// own artifact directory", quietly writing somewhere other than where the caller asked. On
// success writes the vetted directory, empty meaning the caller named none.
bool offlineRequestedOutputDirIsUsable(const QJsonObject& args,
                                       QString* output_dir,
                                       QString* error) {
    const QJsonValue raw_output = args.value(QStringLiteral("output_dir"));
    if (!raw_output.isUndefined() && !raw_output.isNull() && !raw_output.isString()) {
        *error = QStringLiteral("offline downloader 'output_dir' must be a string");
        return false;
    }
    const QString requested = raw_output.toString().trimmed();
    if (!requested.isEmpty() && !offlineOutputDirectoryIsAllowed(requested, error)) {
        return false;
    }
    *output_dir = requested;
    return true;
}
}  // namespace

AiOfflineToolHandler::AiOfflineToolHandler(Services services) : m_services(std::move(services)) {
    if (!m_services.operation_running) {
        m_services.operation_running = std::make_shared<std::atomic_bool>(false);
    }
}

QStringList AiOfflineToolHandler::toolNames() const {
    return {QString(kOfflineToolName)};
}

AiToolCallRequest AiOfflineToolHandler::policyRequest(const QString& tool_name,
                                                      const QJsonObject& arguments) const {
    AiToolCallRequest request;
    request.tool_name = tool_name;
    request.operation = arguments.value(QStringLiteral("operation")).toString();
    request.command_preview = arguments.value(QStringLiteral("query")).toString();
    return request;
}

void AiOfflineToolHandler::prepare(const QString& /*tool_name*/,
                                   const QJsonObject& arguments,
                                   const AiToolCallContext& /*context*/,
                                   AiToolPreparation* preparation) const {
    const QString operation =
        arguments.value(QStringLiteral("operation")).toString().trimmed().toLower();
    preparation->subject.kind = QStringLiteral("offline");
    preparation->subject.target = operation;
    const QString output_dir = arguments.value(QStringLiteral("output_dir")).toString().trimmed();
    if (!output_dir.isEmpty()) {
        preparation->subject.path = output_dir;
        // A chosen output folder is judged as the write itself judges it (absolute, outside the
        // protected trees, reached through no link); one outside the app's own data folder
        // changes the PC, so the call is mutating whatever its class.
        QString refusal;
        if (!offlineOutputDirectoryIsAllowed(output_dir, &refusal)) {
            preparation->refusal = std::move(refusal);
        } else if (!pathIsWithinRoot(QDir::cleanPath(output_dir), sak::app_paths::dataRoot())) {
            preparation->mutating = true;
        }
    }
    if (operation == QLatin1String("install_bundle")) {
        preparation->subject.path =
            arguments.value(QStringLiteral("manifest_path")).toString().trimmed();
    }
}

QJsonObject AiOfflineToolHandler::execute(const QString& /*tool_name*/,
                                          const AiToolCallContext& context,
                                          const QJsonObject& arguments,
                                          const AiToolPolicyDecision& /*decision*/) const {
    // Judged and approved before the runner started it: nothing here asks.
    return run(context, arguments, {});
}

bool AiOfflineToolHandler::operationRunning() const {
    return m_services.operation_running->load();
}

bool AiOfflineToolHandler::needsPackages(const QString& operation) {
    return operation == QLatin1String("direct_download") ||
           operation == QLatin1String("build_bundle");
}

QJsonObject AiOfflineToolHandler::run(const AiToolCallContext& context,
                                      const QJsonObject& arguments,
                                      const OperationGate& gate) const {
    if (!aiAccessModeAllowsLocalExecution(context.access_mode)) {
        return toolError(QStringLiteral("Local offline downloader is disabled in Chat mode"));
    }
    if (m_services.package_lists == nullptr) {
        return toolError(QStringLiteral("SAK offline downloader is not available"));
    }
    AiOfflineDownloaderToolCallbacks callbacks;
    callbacks.is_running = [this] {
        return operationRunning();
    };
    callbacks.presets_result = [] {
        return presetsResult();
    };
    callbacks.search_result = [this, &context](const QJsonObject& search_args,
                                               const QString& query) {
        return searchResult(context, search_args, query);
    };
    callbacks.run_operation = [this, &context, &gate](const QJsonObject& run_args,
                                                      const QString& operation) {
        return runOperation(context, run_args, operation, gate);
    };
    return AiOfflineDownloaderToolRunner::run(arguments, callbacks);
}

QJsonObject AiOfflineToolHandler::runOperation(const AiToolCallContext& context,
                                               const QJsonObject& arguments,
                                               const QString& operation,
                                               const OperationGate& gate) const {
    QString error;
    const std::optional<OperationPlan> plan = planOperation(context, arguments, operation, &error);
    if (!plan) {
        return toolError(error);
    }
    if (gate && !gate(context, operation, arguments)) {
        return toolError(QStringLiteral("User declined or cancelled offline downloader operation"));
    }
    RunResult run_result =
        executeOperation(context, operation, plan->packages, plan->worker_output_dir, arguments);
    publishManagedArtifacts(
        context, plan->managed_output, plan->worker_output_dir, plan->output_dir, &run_result);
    cleanupManagedStaging(plan->managed_output, plan->worker_output_dir, &run_result);
    QJsonObject result = resultJson(operation, plan->output_dir, run_result);
    reportArtifacts(context, plan->output_dir, run_result.manifest_written, &result);
    return result;
}

std::optional<AiOfflineToolHandler::OperationPlan> AiOfflineToolHandler::planOperation(
    const AiToolCallContext& context,
    const QJsonObject& arguments,
    const QString& operation,
    QString* error) {
    OperationPlan plan;
    QString package_error;
    plan.packages = packagesFromJson(arguments.value(QStringLiteral("packages")).toArray(),
                                     &package_error);
    *error = offlinePackageRequestError(operation, plan.packages, package_error);
    if (!error->isEmpty()) {
        return std::nullopt;
    }
    plan.output_dir = outputDirectory(context, operation, arguments, error);
    if (!error->isEmpty()) {
        return std::nullopt;
    }
    // Before the staging folder is made, so a refused call leaves nothing behind.
    *error = packedOnlyArgumentError(operation, arguments);
    if (!error->isEmpty()) {
        return std::nullopt;
    }
    plan.managed_output =
        arguments.value(QStringLiteral("output_dir")).toString().trimmed().isEmpty() &&
        offlineCreatesDefaultOutput(operation);
    plan.worker_output_dir = plan.output_dir;
    if (plan.managed_output) {
        // Its own staging folder in this run's temp folder, kept until the files are published
        // into the chat, then removed without following a link planted inside it.
        QTemporaryDir staging;
        if (!staging.isValid()) {
            *error = QStringLiteral("Could not create managed offline-output staging");
            return std::nullopt;
        }
        staging.setAutoRemove(false);
        plan.worker_output_dir = staging.path();
    }
    return plan;
}

void AiOfflineToolHandler::publishManagedArtifacts(const AiToolCallContext& context,
                                                   bool managed_output,
                                                   const QString& worker_output_dir,
                                                   const QString& output_dir,
                                                   RunResult* run_result) {
    if (!managed_output || run_result == nullptr || !run_result->completed ||
        !run_result->operation_error.isEmpty()) {
        return;
    }
    QString error;
    const std::shared_ptr<const IAiArtifactStore> artifacts = aiToolArtifactStore(context);
    if (!artifacts) {
        run_result->completed = false;
        run_result->operation_error = QStringLiteral("No active AI session for artifact output");
        return;
    }
    const QString artifact_root = artifacts->artifactRootDirectory(&error);
    const QString managed_subdir =
        QDir::cleanPath(QDir(artifact_root).relativeFilePath(output_dir));
    const auto published =
        importManagedArtifactTree(artifacts.get(), worker_output_dir, managed_subdir, &error);
    if (!published) {
        run_result->completed = false;
        run_result->operation_error = std::move(error);
        return;
    }
    if (!run_result->manifest_written.isEmpty()) {
        run_result->manifest_written =
            published->value(QDir::cleanPath(run_result->manifest_written));
    }
}

void AiOfflineToolHandler::cleanupManagedStaging(bool managed_output,
                                                 const QString& worker_output_dir,
                                                 RunResult* run_result) {
    if (!managed_output || run_result == nullptr) {
        return;
    }
    QString error;
    if (!removeStagingTreeWithoutFollowingReparse(worker_output_dir, &error)) {
        run_result->completed = false;
        run_result->operation_error = std::move(error);
    }
}

void AiOfflineToolHandler::reportArtifacts(const AiToolCallContext& context,
                                           const QString& output_dir,
                                           const QString& manifest_path,
                                           QJsonObject* result) {
    if (!output_dir.isEmpty() && QDir(output_dir).exists()) {
        bool files_truncated = false;
        const QStringList files = filesUnderDirectory(output_dir, &files_truncated);
        if (result != nullptr) {
            result->insert(QStringLiteral("files"),
                           QJsonArray::fromStringList(files.mid(0, kPackageFileResultLimit)));
            result->insert(QStringLiteral("file_count"), files.size());
            if (files_truncated) {
                // Never present a capped walk as a complete inventory.
                result->insert(QStringLiteral("file_count_truncated"), true);
            }
        }
        for (const auto& file : files.mid(0, kPackageArtifactDisplayLimit)) {
            context.reportArtifact(file);
        }
    }
    if (!manifest_path.isEmpty()) {
        context.reportArtifact(manifest_path);
    }
}

QJsonObject AiOfflineToolHandler::presetsResult() {
    QJsonArray presets;
    for (const auto& name : PackageListManager::presetNames()) {
        const PackageList preset = PackageListManager::preset(name);
        QJsonObject item;
        item.insert(QStringLiteral("name"), preset.name);
        item.insert(QStringLiteral("description"), preset.description);
        item.insert(QStringLiteral("packages"), presetToJson(preset));
        presets.append(item);
    }
    QJsonObject result;
    result.insert(QStringLiteral("success"), true);
    result.insert(QStringLiteral("operation"), QStringLiteral("presets"));
    result.insert(QStringLiteral("presets"), presets);
    result.insert(QStringLiteral("preset_count"), presets.size());
    return result;
}

QJsonObject AiOfflineToolHandler::searchResult(const AiToolCallContext& context,
                                               const QJsonObject& arguments,
                                               const QString& query) const {
    if (m_services.packages == nullptr || !m_services.packages->available()) {
        return toolError(QStringLiteral("SAK bundled Chocolatey package manager is not available"));
    }
    return m_services.packages->searchResult(context, arguments, query);
}

QString AiOfflineToolHandler::outputDirectory(const AiToolCallContext& context,
                                              const QString& operation,
                                              const QJsonObject& arguments,
                                              QString* error_message) {
    QString output_dir;
    QString request_error;
    if (!offlineRequestedOutputDirIsUsable(arguments, &output_dir, &request_error)) {
        if (error_message != nullptr) {
            *error_message = std::move(request_error);
        }
        return {};
    }
    if (!output_dir.isEmpty()) {
        return output_dir;
    }
    if (!offlineCreatesDefaultOutput(operation)) {
        return output_dir;
    }
    const std::shared_ptr<const IAiArtifactStore> artifacts = aiToolArtifactStore(context);
    if (!artifacts) {
        if (error_message != nullptr) {
            *error_message = QStringLiteral("No active AI session for artifact output");
        }
        return {};
    }
    const QString stamp =
        QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd_HHmmsszzz"));
    const QString subdir = operation == QLatin1String("direct_download")
                               ? QStringLiteral("downloads/offline_installers_%1").arg(stamp)
                               : QStringLiteral("downloads/offline_bundle_%1").arg(stamp);
    return artifacts->artifactSubdir(subdir, error_message);
}

AiOfflineToolHandler::RunResult AiOfflineToolHandler::executeOperation(
    const AiToolCallContext& context,
    const QString& operation,
    const QVector<QPair<QString, QString>>& packages,
    const QString& output_dir,
    const QJsonObject& arguments) const {
    RunResult run;
    const bool supported = operation == QLatin1String("direct_download") ||
                           operation == QLatin1String("build_bundle") ||
                           operation == QLatin1String("install_bundle");
    if (!supported) {
        run.operation_error =
            QStringLiteral("Unsupported offline downloader operation: %1").arg(operation);
        return run;
    }
    // Live for exactly as long as this operation, so busy checks, the tool_busy check and the
    // shutdown prompt see it. The runner's process-wide claim keeps operations one at a time.
    const std::shared_ptr<std::atomic_bool> running = m_services.operation_running;
    running->store(true);
    const auto clear_running = qScopeGuard([running] { running->store(false); });

    reportStarted(context, operation, output_dir, arguments);
    // What the operation's job writes for this caller, shared with the job.
    const auto shared_run = std::make_shared<RunResult>(run);
    // The job reports the worker's log lines through the call's context; the gate stops that the
    // moment this caller stops waiting.
    const auto gate = std::make_shared<sak::HostedJobGate>();
    const std::function<bool()> should_cancel = context.cancelCheck();
    // No budget: a bundle build or install takes as long as its packages do. A Stop is the
    // bound: the job polls the call's token and cancels the worker, which stops between
    // packages; past kOfflineStopGraceMs after the Stop, the job is reported and contained.
    // The worker lives on the job's thread, so nothing on this thread ever touches it.
    const sak::HostedJobEnd end = sak::runHostedJob(
        [shared_run, gate, should_cancel, operation, packages, output_dir, arguments, context](
            QObject* job_context, const sak::HostedJobDone& done) {
            auto* worker = new OfflineDeploymentWorker(job_context);
            connectWorker(
                worker,
                job_context,
                {.done = done, .run = shared_run.get(), .context = context, .gate = gate});
            auto* cancel_poll = new QTimer(job_context);
            cancel_poll->setInterval(kOfflineWaitSliceMs);
            QObject::connect(cancel_poll, &QTimer::timeout, job_context, [worker, should_cancel] {
                if (should_cancel()) {
                    worker->cancel();
                }
            });
            cancel_poll->start();
            startWorker(worker, operation, packages, output_dir, arguments);
        },
        shared_run,
        {
            .should_cancel = should_cancel,
            .request_stop = nullptr,
            .stop_grace_ms = kOfflineStopGraceMs,
            .what = QStringLiteral("SAK offline %1").arg(operation),
            .gate = gate,
        });
    if (end != sak::HostedJobEnd::Finished) {
        run.operation_error =
            QStringLiteral("The offline operation was stopped but did not end within %1 s")
                .arg(kOfflineStopGraceMs / sak::kMillisecondsPerSecond);
        return run;
    }
    return std::move(*shared_run);
}

void AiOfflineToolHandler::reportStarted(const AiToolCallContext& context,
                                         const QString& operation,
                                         const QString& output_dir,
                                         const QJsonObject& arguments) {
    if (operation == QLatin1String("direct_download")) {
        context.reportNote(QStringLiteral("SAK offline direct download to %1").arg(output_dir));
        return;
    }
    if (operation == QLatin1String("build_bundle")) {
        context.reportNote(QStringLiteral("SAK offline bundle build to %1").arg(output_dir));
        return;
    }
    context.reportNote(
        QStringLiteral("SAK offline bundle install: %1")
            .arg(arguments.value(QStringLiteral("manifest_path")).toString().trimmed()));
}

void AiOfflineToolHandler::connectWorker(const OfflineDeploymentWorker* worker,
                                         const QObject* job_context,
                                         const WorkerHooks& hooks) {
    const sak::HostedJobDone done = hooks.done;
    RunResult* run = hooks.run;
    const AiToolCallContext context = hooks.context;
    const std::shared_ptr<sak::HostedJobGate> gate = hooks.gate;
    QObject::connect(worker,
                     &OfflineDeploymentWorker::operationCompleted,
                     job_context,
                     [done, run](const BatchStats& stats) {
                         run->final_stats = stats;
                         run->completed = true;
                         done();
                     });
    QObject::connect(worker,
                     &OfflineDeploymentWorker::operationError,
                     job_context,
                     [done, run](const QString& error) {
                         run->operation_error = error;
                         done();
                     });
    QObject::connect(worker,
                     &OfflineDeploymentWorker::manifestWritten,
                     job_context,
                     [run](const QString& manifest_path) {
                         run->manifest_written = manifest_path;
                     });
    QObject::connect(worker,
                     &OfflineDeploymentWorker::logMessage,
                     job_context,
                     [run, gate, context](const QString& message) {
                         // Bound retained log storage: a hostile package's install output can
                         // stream without limit, and only the first kPackageLogLineResultLimit
                         // lines are ever reported. Keep streaming every line to the live log, but
                         // stop growing the stored vector past the reported cap.
                         if (run->log_lines.size() < kPackageLogLineResultLimit) {
                             run->log_lines.append(message);
                         }
                         // Through the gate: once the caller stopped waiting, whoever receives
                         // the call's reports may be gone.
                         gate->run([&context, &message] {
                             context.reportOutput(QStringLiteral("[SAK Offline] %1").arg(message));
                         });
                     });
    QObject::connect(worker,
                     &OfflineDeploymentWorker::packageProgress,
                     job_context,
                     [run](const QString& package_id, bool success, const QString& message) {
                         QJsonObject event;
                         event.insert(QStringLiteral("package_id"), package_id);
                         event.insert(QStringLiteral("success"), success);
                         event.insert(QStringLiteral("message"),
                                      message.left(kPackageEventMessageMaxChars));
                         run->package_events.append(event);
                     });
}

void AiOfflineToolHandler::startWorker(OfflineDeploymentWorker* worker,
                                       const QString& operation,
                                       const QVector<QPair<QString, QString>>& packages,
                                       const QString& output_dir,
                                       const QJsonObject& arguments) {
    if (operation == QLatin1String("direct_download")) {
        worker->directDownload(packages, output_dir);
        return;
    }
    if (operation == QLatin1String("build_bundle")) {
        // payload_mode: "thin"/"list" = metadata-only Thin Bundle (target downloads
        // at install); anything else (default) = self-contained Full Bundle.
        const QString mode_arg =
            arguments.value(QStringLiteral("payload_mode")).toString().trimmed().toLower();
        const bool as_list = mode_arg == QLatin1String("thin") || mode_arg == QLatin1String("list");
        worker->buildDeploymentBundle(packages,
                                      output_dir,
                                      QStringLiteral("S.A.K. Utility AI deployment payload"),
                                      as_list ? sak::PayloadMode::List : sak::PayloadMode::Bundle);
        return;
    }
    const QString manifest_path =
        arguments.value(QStringLiteral("manifest_path")).toString().trimmed();
    const QString packages_dir =
        QFileInfo(manifest_path).dir().filePath(QStringLiteral("packages"));
    // packed_only: air-gap install of a self-contained bundle (skip will-fetch).
    // Wrong-typed values are rejected upstream in runOperation; if one somehow
    // reaches here, parsePackedOnlyArg fails and packed_only stays true (air-gap ON),
    // the safe side that blocks a network fetch, rather than silently falling open.
    bool packed_only = true;
    QString packed_error;
    parsePackedOnlyArg(arguments.value(QStringLiteral("packed_only")), &packed_only, &packed_error);
    worker->installFromBundle(manifest_path, packages_dir, packed_only);
}

QJsonObject AiOfflineToolHandler::resultJson(const QString& operation,
                                             const QString& output_dir,
                                             const RunResult& run_result) {
    QJsonObject result;
    // Complete-work semantics: a batch that finished but left packages failed or
    // cancelled is a partial result, not a success -- the stats block below surfaces the
    // counts and success must not contradict them. Skipped packages (require-network in
    // packed_only / air-gap mode) are an expected outcome, so they do not force failure.
    result.insert(QStringLiteral("success"),
                  run_result.completed && run_result.operation_error.isEmpty() &&
                      run_result.final_stats.failed == 0 && run_result.final_stats.cancelled == 0);
    result.insert(QStringLiteral("operation"), operation);
    result.insert(QStringLiteral("error_message"), run_result.operation_error);
    result.insert(QStringLiteral("output_dir"), QDir::toNativeSeparators(output_dir));
    result.insert(QStringLiteral("manifest_path"),
                  QDir::toNativeSeparators(run_result.manifest_written));
    result.insert(QStringLiteral("logs"),
                  QJsonArray::fromStringList(
                      run_result.log_lines.mid(0, kPackageLogLineResultLimit)));
    result.insert(QStringLiteral("package_events"), run_result.package_events);

    QJsonObject stats;
    stats.insert(QStringLiteral("total"), run_result.final_stats.total);
    stats.insert(QStringLiteral("completed"), run_result.final_stats.completed);
    stats.insert(QStringLiteral("failed"), run_result.final_stats.failed);
    stats.insert(QStringLiteral("cancelled"), run_result.final_stats.cancelled);
    stats.insert(QStringLiteral("pending"), run_result.final_stats.pending);
    // Offline-coverage + skip accounting, so the AI never reads a partial install
    // (packages skipped because they require internet) as a full success.
    stats.insert(QStringLiteral("skipped"), run_result.final_stats.skipped);
    stats.insert(QStringLiteral("offline_capable"), run_result.final_stats.offline_capable);
    stats.insert(QStringLiteral("requires_network"), run_result.final_stats.requires_network);
    stats.insert(QStringLiteral("total_bytes"),
                 static_cast<double>(run_result.final_stats.total_bytes));
    result.insert(QStringLiteral("stats"), stats);
    return result;
}

}  // namespace sak::ai
