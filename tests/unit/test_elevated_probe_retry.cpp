// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_elevated_probe_retry.cpp
/// @brief Which elevated raw-probe failures end the storage scan's elevated probes.
///
/// The storage scan asks the elevated helper for a partition's first bytes when it cannot read
/// them itself. A failure that a retry cannot fix (access denied, the task canceled, the helper
/// missing, the elevation failed) turns the elevated probes off for the rest of the scan, so one
/// refusal is not asked again for every partition. The helper's texts became US English in 0.10.0
/// ("Task canceled", "Raw probe canceled"), so the predicate reads both spellings; these cases pin
/// each one, and a timeout, which a retry can fix, must leave the probes on.

#include "sak/elevated_probe_retry.h"

#include <QStringList>
#include <QtTest/QtTest>

using sak::detail::elevatedProbeErrorDisablesRetry;

namespace {

/// The texts in @p texts that do NOT turn the elevated probes off, joined for a failure message.
QString textsThatKeepRetrying(const QStringList& texts) {
    QStringList kept;
    for (const QString& text : texts) {
        if (!elevatedProbeErrorDisablesRetry(text)) {
            kept.append(QStringLiteral("still retried after \"%1\"").arg(text));
        }
    }
    return kept.join(QStringLiteral(" | "));
}

}  // namespace

class ElevatedProbeRetryTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theHelpersCanceledTextsStopTheRetries();
    void aLegacyCancelledTextStopsTheRetries();
    void anElevationFailureStopsTheRetries();
    void aDeniedOrMissingHelperStopsTheRetries();
    void aTimeoutLeavesTheRetriesOn();
};

// The elevated helper's own texts (src/elevated/elevated_helper_main.cpp), exactly as it sends
// them.
void ElevatedProbeRetryTests::theHelpersCanceledTextsStopTheRetries() {
    const QString kept = textsThatKeepRetrying({QStringLiteral("Task canceled"),
                                                QStringLiteral("Raw probe canceled"),
                                                QStringLiteral("Task canceled before it started")});
    QVERIFY2(kept.isEmpty(), qPrintable(kept));
}

// A helper from before 0.10.0, or any other source, may still say "cancelled".
void ElevatedProbeRetryTests::aLegacyCancelledTextStopsTheRetries() {
    const QString kept = textsThatKeepRetrying({QStringLiteral("Raw probe cancelled")});
    QVERIFY2(kept.isEmpty(), qPrintable(kept));
}

// The broker's error codes arrive as "Elevation failed: <text>" (storage_inventory_worker.cpp).
void ElevatedProbeRetryTests::anElevationFailureStopsTheRetries() {
    const QString kept =
        textsThatKeepRetrying({QStringLiteral("Elevation failed: The helper did not answer")});
    QVERIFY2(kept.isEmpty(), qPrintable(kept));
}

void ElevatedProbeRetryTests::aDeniedOrMissingHelperStopsTheRetries() {
    const QString kept = textsThatKeepRetrying(
        {QStringLiteral("Access is denied"), QStringLiteral("Elevated helper not found")});
    QVERIFY2(kept.isEmpty(), qPrintable(kept));
}

// A slow disk or a busy helper can answer next time: the probes stay on.
void ElevatedProbeRetryTests::aTimeoutLeavesTheRetriesOn() {
    QVERIFY(!elevatedProbeErrorDisablesRetry(QStringLiteral("Elevated raw probe timed out")));
    QVERIFY(!elevatedProbeErrorDisablesRetry(QStringLiteral("Elevated raw probe failed")));
    QVERIFY(!elevatedProbeErrorDisablesRetry(QString()));
}

QTEST_APPLESS_MAIN(ElevatedProbeRetryTests)
#include "test_elevated_probe_retry.moc"
