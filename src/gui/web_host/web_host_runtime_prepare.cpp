// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file web_host_runtime_prepare.cpp
/// @brief Process-wide set-up, once, before the QApplication (sak_web_host_policy.dll): the
///        environment a run refuses, Chromium's switches (by elevation, W-D12), the render
///        configuration (software unless the user chose the GPU), and the refusal a view repeats.

#include "sak/web_host_runtime.h"

#include <QCoreApplication>
#include <QHash>

#include <cstdint>
#include <optional>

namespace sak {

namespace {

enum class RuntimeState : std::uint8_t {
    NotPrepared,
    Prepared,
    Refused,
};

/// The process's web host state. Written by main() before any other thread exists (prepare) and
/// on the GUI thread before the first view (the render preference); read on the GUI thread.
struct RuntimeStore {
    RuntimeState state{RuntimeState::NotPrepared};
    bool is_elevated{false};
    bool engine_started{false};
    QString refusal;
    web_host::RenderConfig render;
    /// The variables the policy judges, as this process inherited them.
    QHash<QString, QString> inherited;
    /// What the render variables held before prepare set them; nullopt when unset.
    QHash<QString, std::optional<QByteArray>> inherited_render;
};

RuntimeStore& store() {
    static RuntimeStore runtime;
    return runtime;
}

QHash<QString, QString> inheritedEnvironment() {
    QHash<QString, QString> environment;
    for (const char* name : {
             web_host::kDisableSandboxVariable,
             web_host::kRemoteDebuggingVariable,
             web_host::kChromiumFlagsVariable,
         }) {
        if (qEnvironmentVariableIsSet(name)) {
            environment.insert(QLatin1String(name), qEnvironmentVariable(name));
        }
    }
    return environment;
}

/// What each variable a render configuration of this run can set or clear held before prepare:
/// the names come from the configurations themselves, so applyRender reaches every one a
/// configuration names.
QHash<QString, std::optional<QByteArray>> inheritedRenderEnvironment(bool is_elevated) {
    QHash<QString, std::optional<QByteArray>> values;
    for (const bool prefers_gpu : {false, true}) {
        const web_host::RenderConfig config = web_host::renderConfigFor(is_elevated, prefers_gpu);
        for (const QString& each : config.environment.keys() + config.cleared) {
            const QByteArray name = each.toLatin1();
            values.insert(each,
                          qEnvironmentVariableIsSet(name.constData())
                              ? std::optional(qgetenv(name.constData()))
                              : std::nullopt);
        }
    }
    return values;
}

/// Sets QTWEBENGINE_CHROMIUM_FLAGS and the render variables for @p render, and unsets the ones it
/// clears. A variable the configuration does not name gets back what the process inherited.
std::expected<void, QString> applyRender(const web_host::RenderConfig& render) {
    RuntimeStore& runtime = store();
    const auto flags = web_host::chromiumFlagsFor(runtime.inherited, runtime.is_elevated, render);
    if (!flags) {
        return std::unexpected(flags.error());
    }
    qputenv(web_host::kChromiumFlagsVariable, flags->toUtf8());
    for (auto it = runtime.inherited_render.cbegin(); it != runtime.inherited_render.cend(); ++it) {
        const QByteArray name = it.key().toLatin1();
        if (render.environment.contains(it.key())) {
            qputenv(name.constData(), render.environment.value(it.key()).toUtf8());
        } else if (!render.cleared.contains(it.key()) && it.value().has_value()) {
            qputenv(name.constData(), *it.value());
        } else {
            // Cleared by the configuration, or not inherited.
            qunsetenv(name.constData());
        }
    }
    runtime.render = render;
    return {};
}

}  // namespace

std::expected<void, QString> WebHostRuntime::prepareBeforeApplication(bool is_elevated) {
    if (QCoreApplication::instance() != nullptr) {
        return std::unexpected(QStringLiteral(
            "The web host was prepared after the application started; it must be prepared "
            "first, in main()."));
    }
    RuntimeStore& runtime = store();
    if (runtime.state != RuntimeState::NotPrepared) {
        return std::unexpected(
            QStringLiteral("The web host is prepared once per run; this was a second call."));
    }
    runtime.is_elevated = is_elevated;
    runtime.inherited = inheritedEnvironment();
    runtime.inherited_render = inheritedRenderEnvironment(is_elevated);
    if (const auto applied = applyRender(web_host::renderConfigFor(is_elevated, false)); !applied) {
        runtime.state = RuntimeState::Refused;
        runtime.refusal = applied.error();
        return std::unexpected(applied.error());
    }
    runtime.state = RuntimeState::Prepared;
    return {};
}

std::expected<void, QString> WebHostRuntime::applyRenderPreference(bool user_prefers_gpu) {
    const RuntimeStore& runtime = store();
    if (runtime.state != RuntimeState::Prepared) {
        return std::unexpected(QStringLiteral(
            "The web host's rendering was chosen before the web host was prepared."));
    }
    if (runtime.engine_started) {
        return std::unexpected(QStringLiteral(
            "The web host's rendering was chosen after a page had started; it stays as it was "
            "for this run."));
    }
    return applyRender(web_host::renderConfigFor(runtime.is_elevated, user_prefers_gpu));
}

bool WebHostRuntime::isPrepared() {
    return store().state == RuntimeState::Prepared;
}

QString WebHostRuntime::refusalReason() {
    return store().refusal;
}

web_host::RenderConfig WebHostRuntime::renderConfig() {
    return store().render;
}

QStringList WebHostRuntime::clearedInheritedVariables() {
    const RuntimeStore& runtime = store();
    QStringList cleared;
    for (const QString& name : runtime.render.cleared) {
        if (runtime.inherited_render.value(name).has_value()) {
            cleared.append(name);
        }
    }
    return cleared;
}

void WebHostRuntime::noteEngineStarting() {
    store().engine_started = true;
}

}  // namespace sak
