// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_schema.h
/// @brief What a workflow, node, edge and part may contain.
///
/// Strict on purpose: a key that is not listed is an error, so a typo such as "condtion" cannot
/// hide as data and quietly make a gated step unconditional. validate() never throws: it returns
/// findings, and an empty list means the document is valid. The messages are shown to the
/// technician in the editor, so they say "workflow" (the product's word for a flow).

#include "sak/flow/flow_ids.h"

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QVector>

namespace sak::flow {

/// One way a document breaks a rule: the file, the place in it ("nodes/scan/action/args"), and
/// the message.
struct FlowFinding {
    QString file;
    QString path;
    QString message;
};

/// Limits on every field: each is a named bound, so nothing a person imports is unbounded.
struct FlowLimits {
    static constexpr int kName = 60;
    static constexpr int kSummary = 300;
    static constexpr int kOrigin = 4000;
    static constexpr int kTitle = 80;
    static constexpr int kSub = 120;
    static constexpr int kBody = 1200;
    static constexpr int kCheck = 200;
    static constexpr int kChecks = 12;
    static constexpr int kEvidence = 300;
    static constexpr int kLinks = 6;
    static constexpr int kLinkLabel = 80;
    static constexpr int kUrl = 500;
    static constexpr int kSrc = 12;
    static constexpr int kSrcItem = 300;
    static constexpr int kEdgeLabel = 24;
    static constexpr int kNodes = 60;
    static constexpr int kEdges = 150;
    static constexpr int kOrder = 999;
    static constexpr int kCoord = 20'000;
    static constexpr int kGrid = 10;
    static constexpr int kInputs = 12;
    static constexpr int kInputLabel = 120;
    static constexpr int kChoices = 20;
    static constexpr int kChoice = 80;
    static constexpr int kRequires = 12;
    static constexpr int kGuidance = 12;
    static constexpr int kCommand = 8000;
    /// A shell step's timeout, in seconds: exactly the range the command family accepts
    /// (kAiCommandMinTimeoutSeconds to kAiCommandMaxTimeoutSeconds, ai_execution_broker.h), so a
    /// workflow can never hold a timeout its step would be refused for when it runs.
    static constexpr int kTimeoutSecondsMin = 5;
    static constexpr int kTimeoutSecondsMax = 3600;
    static constexpr int kMaxOutputBytesMax = 4 * 1024 * 1024;
    static constexpr int kArgsBytes = 16'000;
    static constexpr int kArgText = 2000;
    static constexpr int kFilename = 200;
    static constexpr int kPinField = 200;
};

/// The schema's tables and checks.
class FlowSchema {
public:
    /// The schema version this build reads and writes.
    static constexpr int kVersion = 1;

    [[nodiscard]] static const QStringList& kinds();
    /// Notes that hang off a step rather than sit on the main path.
    [[nodiscard]] static const QStringList& sideKinds();
    /// Workflow categories, in the order the editor lists them.
    [[nodiscard]] static const QStringList& groups();
    [[nodiscard]] static const QStringList& icons();
    /// Risk classes, lowest first.
    [[nodiscard]] static const QStringList& risks();
    /// Where @p risk sits among the risk classes (several share a rank); -1 when unknown.
    [[nodiscard]] static int riskRank(const QString& risk);
    /// The tools a step may run.
    [[nodiscard]] static const QStringList& tools();
    /// The operations @p tool accepts (empty for an unknown tool).
    [[nodiscard]] static QStringList operationsFor(const QString& tool);
    /// True for the tools whose command is a script for a shell.
    [[nodiscard]] static bool isShellTool(const QString& tool);
    [[nodiscard]] static const QStringList& edgeTypes();
    [[nodiscard]] static const QStringList& inputTypes();
    [[nodiscard]] static const QStringList& requireKinds();
    [[nodiscard]] static const QStringList& requireInstalls();
    /// The keys a node referencing a part takes from it, and so may not carry itself.
    [[nodiscard]] static const QStringList& fromPartKeys();
    /// Every key an object of @p object_kind may have, in the order they are written
    /// ("flow", "node", "edge", "link", "part", "action", "input", "require").
    [[nodiscard]] static QStringList keysOf(const QString& object_kind);
    /// The FlowKeyOrder for canonical writing (see flow_json.h).
    [[nodiscard]] static QStringList keyOrder(const QString& context);

    /// "store/<collection>/<id>.json": how findings name a file.
    [[nodiscard]] static QString fileOf(FlowCollection collection, const QString& id);
    /// Every way @p document breaks the schema. Never throws.
    [[nodiscard]] static QVector<FlowFinding> validate(FlowCollection collection,
                                                       const QString& id,
                                                       const QJsonValue& document,
                                                       const QString& file = {});
    /// True when @p value is a timestamp like 2026-11-09T14:02:00Z naming a real moment.
    [[nodiscard]] static bool realStamp(const QString& value);
    /// True when @p value is a valid `decide` ("technician", "ai" or "result:<node id>").
    [[nodiscard]] static bool validDecide(const QString& value);
    /// The node id a "result:<id>" decide names, or an empty string.
    [[nodiscard]] static QString decideResultNode(const QString& value);

    /// The one stored shape: nothing that says nothing (an empty list or text, a false
    /// "always", an edge id that only repeats from>to, an empty edge label).
    [[nodiscard]] static QJsonObject canonical(FlowCollection collection,
                                               const QJsonObject& document);
    /// The exact bytes a document is stored as.
    [[nodiscard]] static QByteArray canonicalBytes(FlowCollection collection,
                                                   const QJsonObject& document);
    /// A short fingerprint of a document's content.
    [[nodiscard]] static QString revision(FlowCollection collection, const QJsonObject& document);
    /// An older document brought up to the schema without changing what it says: an edge with no
    /// type is a main-path edge, and edge ids are derived, not stored.
    [[nodiscard]] static QJsonObject upgrade(FlowCollection collection,
                                             const QJsonObject& document);

    /// A node as it reads: one that references a part takes the part's fields (fromPartKeys),
    /// and its own links are added to the part's. @p missing_part is set to the part id when the
    /// part does not exist (the node then reads as a step titled "(missing part <id>)").
    [[nodiscard]] static QJsonObject resolveNode(const QJsonObject& node,
                                                 const QHash<QString, QJsonObject>& parts,
                                                 QString* missing_part = nullptr);
    /// A copy of the workflow with every part reference filled in (for reading; never stored).
    [[nodiscard]] static QJsonObject resolveFlow(const QJsonObject& flow,
                                                 const QHash<QString, QJsonObject>& parts);
};

}  // namespace sak::flow
