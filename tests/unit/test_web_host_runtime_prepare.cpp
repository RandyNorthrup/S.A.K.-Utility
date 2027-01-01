// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_web_host_runtime_prepare.cpp
/// @brief prepareBeforeApplication clears the inherited Qt variables that name a cache file or
///        folder (web_host::clearedQtVariables, W-D3: nothing is written outside the app folder,
///        and an inherited variable does not override that), in the software and the GPU
///        configuration, and names each one for the log without its value.
///
/// prepareBeforeApplication runs once, before any application object, so this is its own
/// executable: main() sets every variable to a path outside any app folder, prepares, and only
/// then makes the QCoreApplication. The policy DLL only; no QtWebEngine.

#include "sak/web_host_policy.h"
#include "sak/web_host_runtime.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QtTest/QtTest>

#include <expected>

using namespace sak;

namespace {

/// The inherited value of each variable: a folder outside any app folder. It never reaches a log.
constexpr auto kOutsideFolder = "C:\\OutsideTheAppFolder\\sak-cache-canary";

std::expected<void, QString>& preparedResult() {
    static std::expected<void, QString> result;
    return result;
}

}  // namespace

class WebHostRuntimePrepareTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void prepare_clearsInheritedCacheVariables();
    void prepare_namesEachClearedVariableWithoutItsValue();
    void gpuConfiguration_keepsThemCleared();
};

void WebHostRuntimePrepareTest::prepare_clearsInheritedCacheVariables() {
    QVERIFY2(preparedResult().has_value(),
             qPrintable(preparedResult().has_value() ? QString() : preparedResult().error()));
    const QStringList names = web_host::clearedQtVariables();
    // Pinned as Qt spells them (Qt Quick's pipeline cache file, Qt Qml's disk cache folder).
    for (const char* expected :
         {"QSG_RHI_PIPELINE_CACHE_SAVE", "QSG_RHI_PIPELINE_CACHE_LOAD", "QML_DISK_CACHE_PATH"}) {
        QVERIFY2(names.contains(QLatin1String(expected)), expected);
    }
    for (const QString& name : names) {
        QVERIFY2(!qEnvironmentVariableIsSet(qPrintable(name)), qPrintable(name));
    }
    QCOMPARE(WebHostRuntime::clearedInheritedVariables(), names);
}

void WebHostRuntimePrepareTest::prepare_namesEachClearedVariableWithoutItsValue() {
    const QStringList cleared = WebHostRuntime::clearedInheritedVariables();
    QVERIFY(!cleared.isEmpty());
    for (const QString& name : cleared) {
        const QString line = web_host::clearedVariableLine(name);
        QVERIFY2(line.contains(name), qPrintable(line));
        QVERIFY2(!line.contains(QLatin1String("OutsideTheAppFolder"), Qt::CaseInsensitive),
                 qPrintable(line));
    }
    QCOMPARE(web_host::clearedVariableLine(QStringLiteral("QSG_RHI_PIPELINE_CACHE_SAVE")),
             QStringLiteral("Web host: cleared the inherited QSG_RHI_PIPELINE_CACHE_SAVE; Qt "
                            "would keep or read a cache file outside S.A.K.'s folder."));
}

void WebHostRuntimePrepareTest::gpuConfiguration_keepsThemCleared() {
    // The user's GPU setting moves the run to Qt's default back end; the variables stay cleared,
    // and nothing the process inherited comes back.
    QVERIFY(WebHostRuntime::applyRenderPreference(true).has_value());
    QVERIFY(WebHostRuntime::renderConfig().mode == web_host::RenderMode::Gpu);
    for (const QString& name : web_host::clearedQtVariables()) {
        QVERIFY2(!qEnvironmentVariableIsSet(qPrintable(name)), qPrintable(name));
    }
    QVERIFY(WebHostRuntime::applyRenderPreference(false).has_value());
    for (const QString& name : web_host::clearedQtVariables()) {
        QVERIFY2(!qEnvironmentVariableIsSet(qPrintable(name)), qPrintable(name));
    }
}

int main(int argc, char** argv) {
    for (const QString& name : web_host::clearedQtVariables()) {
        const QByteArray value = QByteArray(kOutsideFolder) + '\\' + name.toLatin1();
        qputenv(name.toLatin1().constData(), value);
    }
    preparedResult() = WebHostRuntime::prepareBeforeApplication(false);
    QCoreApplication app(argc, argv);
    WebHostRuntimePrepareTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "test_web_host_runtime_prepare.moc"
