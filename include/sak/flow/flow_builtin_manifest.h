// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file flow_builtin_manifest.h
/// @brief The SHA-256 pin of every built-in workflow and part, and of every command their steps
/// run (resources/flows/builtin-manifest.json, written by scripts/builtin_flow_manifest.py and
/// compiled in beside the built-ins).
///
/// The assistant's policy engine trusts a built-in step's command only when this manifest pins
/// it and the manifest is the one the build pinned (SAK_BUILTIN_FLOW_MANIFEST). This class reads
/// the manifest, hashes the way the generator does, and lists every way the built-ins compiled
/// in differ from it. The rules (the generator's docstring says the same):
///   - a document's hash is of its file's bytes with each CRLF read as LF;
///   - a command's hash is of the UTF-8 bytes of the step's "command" argument as the document
///     holds it, before any ${input} is filled in;
///   - the manifest's own hash is of its bytes exactly as compiled in (what CMake pins).

#include "sak/flow/flow_ids.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <expected>
#include <functional>
#include <optional>

namespace sak::flow {

/// One pinned step: a step whose action carries a string "command" argument.
struct FlowPinnedStep {
    QString node;            ///< a workflow's node id; empty for a part (a part is itself one step)
    QString tool;
    QString command_sha256;  ///< lower-case hex
    bool fills_inputs{false};  ///< the command holds a ${...} reference
};

/// What a built-in step's call may carry to the policy engine as its provenance: the manifest
/// the build pinned and the pinned command, which the engine checks against its own pin.
struct FlowCommandProvenance {
    QString manifest_sha256;
    QString command_sha256;
};

/// The provenance one step of a run may carry: given the step's node id and the exact command it
/// runs, the manifest's answer (FlowBuiltinManifest::provenanceFor), or nothing. Empty: no step
/// of the run carries provenance. Only a run of a compiled-in built-in has one (flowRunProvenance).
using FlowStepProvenance = std::function<std::optional<FlowCommandProvenance>(
    const QString& node, const QString& command)>;

/// One pinned built-in document.
struct FlowPinnedDocument {
    FlowCollection collection{FlowCollection::Flows};
    QString id;
    QString sha256;  ///< lower-case hex of the file's bytes, CRLF read as LF
    QVector<FlowPinnedStep> steps;
};

class FlowBuiltinManifest {
public:
    /// Where the manifest is compiled in.
    static constexpr const char* kResourcePath = ":/flows/builtin-manifest.json";
    static constexpr int kFormat = 1;
    /// Largest manifest read, in bytes.
    static constexpr qint64 kMaxBytes = qint64{1024} * 1024;

    /// The manifest at @p path (the compiled-in one by default), or why it cannot be read.
    [[nodiscard]] static std::expected<FlowBuiltinManifest, QString> load(
        const QString& path = QString::fromLatin1(kResourcePath));
    /// The manifest in @p bytes, or why it is not one.
    [[nodiscard]] static std::expected<FlowBuiltinManifest, QString> parse(const QByteArray& bytes);
    /// The manifest compiled into this build (kResourcePath), read once; null when it cannot be
    /// read, and then no step carries provenance.
    [[nodiscard]] static const FlowBuiltinManifest* shipped();

    /// A document file's hash: its bytes with each CRLF read as LF.
    [[nodiscard]] static QString documentSha256(const QByteArray& file_bytes);
    /// A command's hash: the UTF-8 bytes of @p command.
    [[nodiscard]] static QString commandSha256(const QString& command);
    /// The steps of @p document (of @p collection) the manifest pins, in document order.
    [[nodiscard]] static QVector<FlowPinnedStep> commandSteps(FlowCollection collection,
                                                              const QJsonObject& document);

    /// The manifest's own hash: its bytes exactly as read.
    [[nodiscard]] QString sha256() const;
    [[nodiscard]] const QVector<FlowPinnedDocument>& documents() const { return m_documents; }
    /// The pinned step @p node of built-in @p id, or null.
    [[nodiscard]] const FlowPinnedStep* findStep(FlowCollection collection,
                                                 const QString& id,
                                                 const QString& node) const;

    /// The provenance step @p node of built-in @p id may carry when it runs @p command_text, or
    /// nothing. Only a pinned step that fills no ${input} gets one, and only when @p command_text
    /// is byte for byte the pinned command: input spliced into a command is exactly what the
    /// engine's obfuscation and indirection check is for, and a pin of the template cannot vouch
    /// for it.
    [[nodiscard]] std::optional<FlowCommandProvenance> provenanceFor(
        FlowCollection collection,
        const QString& id,
        const QString& node,
        const QString& command_text) const;

    /// Every way the built-ins under @p built_in_root (<root>/flows, <root>/parts) differ from
    /// the manifest: a document it does not pin, one it pins that is not there, a document or a
    /// step whose hash differs. Empty when they agree.
    [[nodiscard]] QStringList verify(const QString& built_in_root) const;

private:
    QByteArray m_bytes;
    QVector<FlowPinnedDocument> m_documents;
};

}  // namespace sak::flow
