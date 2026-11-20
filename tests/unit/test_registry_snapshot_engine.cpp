// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_registry_snapshot_engine.cpp
/// @brief Unit tests for RegistrySnapshotEngine -- snapshot capture + reliability flag

#include "sak/registry_snapshot_engine.h"

#include <QHash>
#include <QSet>
#include <QtTest/QtTest>

#include <algorithm>
#include <type_traits>

using sak::RegistrySnapshotEngine;
using sak::RegistrySnapshotGaps;
using sak::RegistryWalkKey;

namespace {

/// A registry of the test's own: each key's read result by full path; what was read is kept.
class FakeWalkSource final : public sak::RegistryWalkSource {
public:
    QHash<QString, RegistryWalkKey> keys;
    mutable QStringList reads;

    RegistryWalkKey read(const QString& hiveName, const QString& subkey) const override {
        const QString path = hiveName + QLatin1Char('\\') + subkey;
        reads.append(path);
        return keys.value(path, RegistryWalkKey{});  // not there: Missing
    }
    void opened(const QString& path, const QStringList& children, const QString& childGap = {}) {
        RegistryWalkKey key;
        key.state = RegistryWalkKey::State::Opened;
        key.children = children;
        key.child_gap = childGap;
        keys.insert(path, key);
    }
    void link(const QString& path) {
        RegistryWalkKey key;
        key.state = RegistryWalkKey::State::Link;
        keys.insert(path, key);
    }
    void denied(const QString& path) {
        RegistryWalkKey key;
        key.state = RegistryWalkKey::State::Unreadable;
        key.error = ERROR_ACCESS_DENIED;
        keys.insert(path, key);
    }
};

/// What a clean Windows 11 25H2 showed the walk (2026-11-17, L10's VM): WOW6432Node's shared-key
/// links, HKCU\Software\Classes (a link), and a Services key at the last level no administrator
/// may open.
void cleanWindows(FakeWalkSource& tree) {
    tree.opened(QStringLiteral("HKLM\\SOFTWARE"),
                {QStringLiteral("Acme"), QStringLiteral("Classes"), QStringLiteral("WOW6432Node")});
    tree.opened(QStringLiteral("HKLM\\SOFTWARE\\Acme"), {QStringLiteral("Tool")});
    tree.opened(QStringLiteral("HKLM\\SOFTWARE\\Acme\\Tool"), {});
    tree.opened(QStringLiteral("HKLM\\SOFTWARE\\WOW6432Node"), {QStringLiteral("Clients")});
    tree.link(QStringLiteral("HKLM\\SOFTWARE\\WOW6432Node\\Clients"));
    tree.opened(QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Services"),
                {QStringLiteral("ADOVMPPackage")});
    tree.opened(QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Services\\ADOVMPPackage"),
                {QStringLiteral("Final")});
    tree.denied(QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Services\\ADOVMPPackage\\Final"));
    tree.opened(QStringLiteral("HKCU\\Software"),
                {QStringLiteral("Classes"), QStringLiteral("Vendor")});
    tree.link(QStringLiteral("HKCU\\Software\\Classes"));
    tree.opened(QStringLiteral("HKCU\\Software\\Vendor"), {});
}

}  // namespace

class RegistrySnapshotEngineTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // -- Compile-Time Invariants --
    void staticAsserts_notCopyable();
    void staticAsserts_moveConstructible();

    // -- captureSnapshot --
    void captureSnapshot_returnsNonEmpty();
    void captureSnapshot_idempotent();
    void captureSnapshot_reliableFlagSet();
    void captureSnapshot_nullReliableParam_ok();
    void captureSnapshot_windowsOwnLinksAreNoGap();

    // -- the walk's rules, on a tree of the test's own --
    void cleanWindowsIsComplete();
    void linksAreNeitherFollowedNorRecorded();
    void anUnreadableKeyWithinReachIsNamed();
    void aChildListThatChangedIsNamed();
};

// -- Compile-Time Invariants -------------------------------------------------

void RegistrySnapshotEngineTests::staticAsserts_notCopyable() {
    QVERIFY(!std::is_copy_constructible_v<RegistrySnapshotEngine>);
    QVERIFY(!std::is_copy_assignable_v<RegistrySnapshotEngine>);
}

void RegistrySnapshotEngineTests::staticAsserts_moveConstructible() {
    QVERIFY(std::is_move_constructible_v<RegistrySnapshotEngine>);
    QVERIFY(std::is_default_constructible_v<RegistrySnapshotEngine>);
}

// -- captureSnapshot ---------------------------------------------------------

void RegistrySnapshotEngineTests::captureSnapshot_returnsNonEmpty() {
    // On a Windows system, the snapshot should contain entries
    auto snapshot = RegistrySnapshotEngine::captureSnapshot();
    // The three universal, world-readable roots are inserted on every Windows box, so pin them
    // rather than a bare non-empty check (which a single stray key would satisfy).
    QVERIFY(snapshot.contains(QStringLiteral("HKLM\\SOFTWARE")));
    QVERIFY(snapshot.contains(QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Services")));
    QVERIFY(snapshot.contains(QStringLiteral("HKCU\\Software")));
}

void RegistrySnapshotEngineTests::captureSnapshot_idempotent() {
    // Two consecutive captures should return largely the same set.
    auto snapshot1 = RegistrySnapshotEngine::captureSnapshot();
    auto snapshot2 = RegistrySnapshotEngine::captureSnapshot();

    const auto common = std::ranges::count_if(snapshot1, [&snapshot2](const QString& key) {
        return snapshot2.contains(key);
    });

    // At least 95% overlap expected
    double overlap = static_cast<double>(common) / snapshot1.size();
    QVERIFY2(overlap > 0.95,
             qPrintable(QString("Snapshot overlap: %1%").arg(overlap * 100, 0, 'f', 1)));
}

void RegistrySnapshotEngineTests::captureSnapshot_reliableFlagSet() {
    // The out-param must be written. A reliable capture is by definition complete, so
    // it must be non-partial (more than the root key). An unreliable capture is
    // allowed -- a deep ACL-restricted subkey legitimately clears the flag, which is
    // exactly the fail-closed signal this test guards.
    bool reliable = false;
    auto snapshot = RegistrySnapshotEngine::captureSnapshot(&reliable);
    QVERIFY(!snapshot.isEmpty());
    if (reliable) {
        // A reliable capture opened every root, so the three universal roots are present.
        QVERIFY(snapshot.contains(QStringLiteral("HKLM\\SOFTWARE")));
        QVERIFY(snapshot.contains(QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Services")));
        QVERIFY(snapshot.contains(QStringLiteral("HKCU\\Software")));
    }
}

void RegistrySnapshotEngineTests::captureSnapshot_nullReliableParam_ok() {
    // Passing nullptr (the default) must not crash and must still capture.
    auto snapshot = RegistrySnapshotEngine::captureSnapshot(nullptr);
    // nullptr only skips the *reliable write-back; the same three roots are still captured.
    QVERIFY(snapshot.contains(QStringLiteral("HKLM\\SOFTWARE")));
    QVERIFY(snapshot.contains(QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Services")));
    QVERIFY(snapshot.contains(QStringLiteral("HKCU\\Software")));
}

void RegistrySnapshotEngineTests::captureSnapshot_windowsOwnLinksAreNoGap() {
    // Every Windows has HKCU\Software\Classes as a registry link, and 64-bit Windows the links of
    // WOW6432Node's shared keys. They are refused, and are not what makes a snapshot partial.
    RegistrySnapshotGaps gaps;
    (void)RegistrySnapshotEngine::captureSnapshot(nullptr, &gaps);
    for (const QString& gap : gaps.named) {
        QVERIFY2(!gap.startsWith(QStringLiteral("HKCU\\Software\\Classes"), Qt::CaseInsensitive),
                 qPrintable(gap));
        QVERIFY2(!gap.contains(QStringLiteral("WOW6432Node\\Classes"), Qt::CaseInsensitive),
                 qPrintable(gap));
    }
}

void RegistrySnapshotEngineTests::cleanWindowsIsComplete() {
    // The first live runs (2026-11-17): every uninstall on a clean Windows 11 said "leftover scan
    // incomplete: registry snapshot", from Windows' own links and one locked last-level key.
    FakeWalkSource tree;
    cleanWindows(tree);
    bool reliable = false;
    RegistrySnapshotGaps gaps;
    const QSet<QString> keys = RegistrySnapshotEngine::captureSnapshotFrom(tree, &reliable, &gaps);
    QVERIFY2(reliable, qPrintable(gaps.named.join(QStringLiteral("; "))));
    QCOMPARE(gaps.count, 0);
    QVERIFY(keys.contains(QStringLiteral("HKLM\\SOFTWARE\\Acme\\Tool")));
    // The locked last-level key is recorded by the name its parent listed.
    QVERIFY(keys.contains(
        QStringLiteral("HKLM\\SYSTEM\\CurrentControlSet\\Services\\ADOVMPPackage\\Final")));
    QVERIFY(keys.contains(QStringLiteral("HKCU\\Software\\Vendor")));
    QVERIFY(!tree.reads.contains(QStringLiteral("HKLM\\SOFTWARE\\Classes")));
}

void RegistrySnapshotEngineTests::linksAreNeitherFollowedNorRecorded() {
    // Never recorded, so a cleanup can never be pointed at one; behind a link is outside the walk.
    FakeWalkSource tree;
    cleanWindows(tree);
    const QSet<QString> keys = RegistrySnapshotEngine::captureSnapshotFrom(tree, nullptr, nullptr);
    QVERIFY(!keys.contains(QStringLiteral("HKCU\\Software\\Classes")));
    QVERIFY(!keys.contains(QStringLiteral("HKLM\\SOFTWARE\\WOW6432Node\\Clients")));
    for (const QString& read : tree.reads) {
        QVERIFY2(!read.startsWith(QStringLiteral("HKCU\\Software\\Classes\\")), qPrintable(read));
    }
}

void RegistrySnapshotEngineTests::anUnreadableKeyWithinReachIsNamed() {
    // A key whose children the walk would read, and cannot: the snapshot is partial, and says
    // where and why rather than "incomplete".
    FakeWalkSource tree;
    cleanWindows(tree);
    tree.opened(QStringLiteral("HKLM\\SOFTWARE"), {QStringLiteral("Locked")});
    tree.denied(QStringLiteral("HKLM\\SOFTWARE\\Locked"));
    bool reliable = true;
    RegistrySnapshotGaps gaps;
    (void)RegistrySnapshotEngine::captureSnapshotFrom(tree, &reliable, &gaps);
    QVERIFY(!reliable);
    QCOMPARE(gaps.count, 1);
    QCOMPARE(gaps.named.first(), QStringLiteral("HKLM\\SOFTWARE\\Locked: access denied"));
    QCOMPARE(gaps.summary(), QStringLiteral("HKLM\\SOFTWARE\\Locked: access denied"));
}

void RegistrySnapshotEngineTests::aChildListThatChangedIsNamed() {
    FakeWalkSource tree;
    cleanWindows(tree);
    tree.opened(QStringLiteral("HKCU\\Software\\Vendor"),
                {},
                QStringLiteral("its subkeys changed while they were read"));
    tree.opened(QStringLiteral("HKLM\\SOFTWARE\\Acme"),
                {QStringLiteral("Tool")},
                QStringLiteral("its subkeys could not be counted"));
    bool reliable = true;
    RegistrySnapshotGaps gaps;
    (void)RegistrySnapshotEngine::captureSnapshotFrom(tree, &reliable, &gaps);
    QVERIFY(!reliable);
    QCOMPARE(gaps.count, 2);
    QVERIFY(gaps.named.contains(
        QStringLiteral("HKCU\\Software\\Vendor: its subkeys changed while they were read")));
    QCOMPARE(gaps.summary(), gaps.named.first() + QStringLiteral(", and 1 more"));
}

QTEST_GUILESS_MAIN(RegistrySnapshotEngineTests)

#include "test_registry_snapshot_engine.moc"
