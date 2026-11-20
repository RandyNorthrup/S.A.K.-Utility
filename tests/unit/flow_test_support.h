// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

// Builders for the workflow tests: a small valid workflow, and the pieces to vary it.

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace sak::flow::test {

inline constexpr int kGridStep = 100;

inline QJsonObject node(const QString& id, const QString& kind, const QString& title, int row) {
    return QJsonObject{{QStringLiteral("id"), id},
                       {QStringLiteral("kind"), kind},
                       {QStringLiteral("title"), title},
                       {QStringLiteral("x"), 0},
                       {QStringLiteral("y"), row * kGridStep}};
}

inline QJsonObject shellAction(const QString& command,
                               const QString& tool = QStringLiteral("run_powershell")) {
    return QJsonObject{{QStringLiteral("tool"), tool},
                       {QStringLiteral("operation"), QStringLiteral("diagnose")},
                       {QStringLiteral("args"),
                        QJsonObject{{QStringLiteral("command"), command},
                                    {QStringLiteral("timeout_seconds"), 60}}}};
}

inline QJsonObject actionStep(const QString& id,
                              const QString& command,
                              const QString& risk,
                              int row) {
    QJsonObject step = node(id, QStringLiteral("step"), QStringLiteral("Run ") + id, row);
    step.insert(QStringLiteral("action"), shellAction(command));
    step.insert(QStringLiteral("risk"), risk);
    return step;
}

inline QJsonObject edge(const QString& from,
                        const QString& to,
                        const QString& type = QStringLiteral("flow"),
                        const QString& label = {}) {
    QJsonObject out{{QStringLiteral("from"), from},
                    {QStringLiteral("to"), to},
                    {QStringLiteral("type"), type}};
    if (!label.isEmpty()) {
        out.insert(QStringLiteral("label"), label);
    }
    return out;
}

inline QJsonObject flowWith(const QJsonArray& nodes,
                            const QJsonArray& edges,
                            const QString& name = QStringLiteral("Check the disk")) {
    return QJsonObject{{QStringLiteral("schema"), 1},
                       {QStringLiteral("name"), name},
                       {QStringLiteral("group"), QStringLiteral("Diagnostics")},
                       {QStringLiteral("icon"), QStringLiteral("disk")},
                       {QStringLiteral("summary"), QStringLiteral("Reads the disk's health.")},
                       {QStringLiteral("order"), 10},
                       {QStringLiteral("nodes"), nodes},
                       {QStringLiteral("edges"), edges}};
}

/// start -> scan (a read-only command) -> report.
inline QJsonObject minimalFlow(const QString& name = QStringLiteral("Check the disk")) {
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            actionStep(QStringLiteral("scan"),
                       QStringLiteral("Get-Volume"),
                       QStringLiteral("read_only"),
                       1),
            node(QStringLiteral("report"),
                 QStringLiteral("output"),
                 QStringLiteral("Write the report"),
                 2)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                   edge(QStringLiteral("scan"), QStringLiteral("report"))},
        name);
}

inline QJsonObject minimalPart() {
    return QJsonObject{{QStringLiteral("kind"), QStringLiteral("step")},
                       {QStringLiteral("title"), QStringLiteral("Make a restore point")},
                       {QStringLiteral("body"), QStringLiteral("Before any change.")}};
}

// -- A workflow that brings three parts, for the import review -----------------------------
// The target of an import already has kSamePartId as it is and kDifferingPartId with other
// wording (ourDifferingPart), and lacks kCommandPartId, the part that runs a command.

inline constexpr const char* kSamePartId = "part-customer-words";
inline constexpr const char* kDifferingPartId = "part-restore-point";
inline constexpr const char* kCommandPartId = "part-clear-temp";
/// What kCommandPartId runs, and the class S.A.K. gives it.
inline constexpr const char* kPartCommand = "Remove-Item C:\\Temp\\x";
inline constexpr const char* kPartCommandClass = "system_change";

/// A step that uses @p part.
inline QJsonObject partRef(const QString& id, const QString& part, int row) {
    return QJsonObject{{QStringLiteral("id"), id},
                       {QStringLiteral("part"), part},
                       {QStringLiteral("x"), 0},
                       {QStringLiteral("y"), row * kGridStep}};
}

inline QJsonObject sameWordsPart() {
    return QJsonObject{{QStringLiteral("kind"), QStringLiteral("step")},
                       {QStringLiteral("title"), QStringLiteral("Note the customer's words")},
                       {QStringLiteral("body"), QStringLiteral("Write down what they say.")}};
}

/// kDifferingPartId as the import's target has it: minimalPart() in other words.
inline QJsonObject ourDifferingPart() {
    QJsonObject part = minimalPart();
    part.insert(QStringLiteral("body"), QStringLiteral("Our shop's own wording."));
    return part;
}

inline QJsonObject commandPart() {
    QJsonObject part{{QStringLiteral("kind"), QStringLiteral("step")},
                     {QStringLiteral("title"), QStringLiteral("Clear the temp folder")}};
    part.insert(QStringLiteral("action"), shellAction(QString::fromLatin1(kPartCommand)));
    part.insert(QStringLiteral("risk"), QString::fromLatin1(kPartCommandClass));
    return part;
}

/// start -> notes (kSamePartId) -> restore (kDifferingPartId) -> clear (kCommandPartId) ->
/// report.
inline QJsonObject flowUsingThreeParts() {
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            partRef(QStringLiteral("notes"), QString::fromLatin1(kSamePartId), 1),
            partRef(QStringLiteral("restore"), QString::fromLatin1(kDifferingPartId), 2),
            partRef(QStringLiteral("clear"), QString::fromLatin1(kCommandPartId), 3),
            node(QStringLiteral("report"),
                 QStringLiteral("output"),
                 QStringLiteral("Write the report"),
                 4)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("notes")),
                   edge(QStringLiteral("notes"), QStringLiteral("restore")),
                   edge(QStringLiteral("restore"), QStringLiteral("clear")),
                   edge(QStringLiteral("clear"), QStringLiteral("report"))},
        QStringLiteral("Uses three parts"));
}

}  // namespace sak::flow::test
