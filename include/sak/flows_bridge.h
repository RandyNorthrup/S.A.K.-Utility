// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file flows_bridge.h
/// @brief The Workflows canvas page's one way into S.A.K.: a WebHostBridge that checks every
/// message the page sends before anything acts on it, and answers each with one reply.
///
/// The page (qrc:/web/flows/) sends {"v":1,"type":...,"req":...} messages over the web host's
/// document events; the base refuses an oversized or malformed one, and validate() here refuses
/// a type that is not in the table, a key the type does not take, a field of the wrong shape or
/// size, an id the id rule refuses (FlowIds) and a request id that is not one. A refused message
/// gets a refused reply (code "refused") when its request id can be read, and is logged by the
/// view. Documents arrive as JSON text and are read strictly (FlowJson: no duplicate key) and
/// checked against the schema (FlowSchema) before a save reaches the library.
///
/// Everything goes through flow::FlowLibrary, the seam the Widgets panel uses too: the bridge
/// holds no rule of its own about what may be saved. A workflow is data: no message changes the
/// mode, a gate or an approval, and none runs anything. What needs the technician's decision is
/// asked in a NATIVE dialog through the hooks (the panel's): the reason for a delete, the reason
/// when a save removes steps, the import review and the export's file. The page draws no status:
/// what a change did is said through outcome(), which the panel puts in the status bar.
///
/// A workflow run is the panel's (flow::FlowHarnessHost) through the run hooks: run_start (the
/// workflow, Assisted or Unattended, its inputs), run_answer (a card's id, the choice, the text),
/// run_cancel and run_abandon (a reason). They pick nothing the policy decides: Unattended starts
/// only after its native questions, every approval is the approval service's and is judged
/// again, and a high-stakes one is answered only in the native dialog. What the run does comes
/// back as a run_event push (pushRunEvent): its checklist, notices, cards and finish.

#pragma once

#include "sak/flow/flow_library.h"
#include "sak/flow/flow_run_host.h"
#include "sak/web_host_bridge.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <expected>
#include <functional>
#include <optional>

namespace sak {

/// What the bridge asks the panel to do natively. A hook that is not set refuses its message
/// (fail closed): nothing that needs a decision is ever taken without one.
struct FlowsBridgeHooks {
    /// The reason for moving workflow @p name to the trash; nothing when the technician cancels.
    std::function<std::optional<QString>(const QString& name)> delete_reason;
    /// The reason for a save of @p name that removes @p removed (steps and connections); nothing
    /// when the technician cancels.
    std::function<std::optional<QString>(const QString& name, const QStringList& removed)>
        save_reason;
    /// The native import: the file dialog and the review (FlowImportDialog).
    std::function<void()> import_flow;
    /// The native export of workflow @p id: the save dialog, then FlowLibrary::exportToFile.
    std::function<void(const QString& id)> export_flow;
    /// Start a run of workflow @p id in @p mode with @p inputs (input id -> text). Unattended asks
    /// its up-front questions natively first.
    std::function<std::expected<void, QString>(
        const QString& id, flow::FlowRunMode mode, const QJsonObject& inputs)>
        run_start;
    /// The page's answer to card @p card of the open run.
    std::function<std::expected<void, QString>(
        const QString& card, const QString& choice, const QString& text)>
        run_answer;
    /// Stop the open run (its always-run steps still run).
    std::function<std::expected<void, QString>()> run_cancel;
    /// Close the open run on purpose, for @p reason.
    std::function<std::expected<void, QString>(const QString& reason)> run_abandon;
};

class FlowsBridge final : public WebHostBridge {
    Q_OBJECT

public:
    /// The message format the page and the bridge speak.
    static constexpr int kProtocolVersion = 1;
    /// Longest request id: [a-z0-9-]{1,32}.
    static constexpr qsizetype kMaxRequestIdLength = 32;
    /// Longest base revision a save or restore names (a 16-digit revision, or the store's "raw-"
    /// form for a file it could not read).
    static constexpr qsizetype kMaxRevisionLength = 40;
    /// Largest document text, in bytes of UTF-8: half the web host's message cap, so the reply
    /// that carries a document back always fits.
    static constexpr qsizetype kMaxDocumentBytes = WebHostBridge::kMaxMessageBytes / 2;
    /// Longest card id a run_answer names: a runner's question id or an approval's id.
    static constexpr qsizetype kMaxCardIdLength = 80;
    /// Largest answer choice (a decision's way out, an approval's choice id), in bytes of UTF-8.
    static constexpr qsizetype kMaxChoiceBytes = 200;
    /// Largest run text (an input's value, evidence, a reason), in bytes of UTF-8.
    static constexpr qsizetype kMaxRunTextBytes = 4096;

    /// @p library must outlive the bridge.
    FlowsBridge(flow::FlowLibrary& library, FlowsBridgeHooks hooks, QObject* parent = nullptr);
    ~FlowsBridge() override;
    FlowsBridge(const FlowsBridge&) = delete;
    FlowsBridge& operator=(const FlowsBridge&) = delete;
    FlowsBridge(FlowsBridge&&) = delete;
    FlowsBridge& operator=(FlowsBridge&&) = delete;

    /// Why @p message is not a message the page may send (the type table, every key known, each
    /// field's shape, size and id rule), or nothing. The base's checks come first (receive).
    [[nodiscard]] static std::expected<void, QString> checkMessage(const QJsonObject& message);

    /// Tells the page which workflow the panel selected (empty: none). The page's "ready"
    /// reply carries the last one too, so a page that loads later still opens it.
    void pushSelect(const QString& id);
    /// Tells the page the library changed: it lists again.
    void pushCatalog();
    /// Gives the page the colours it draws a finding's severity in, {"error": "#rrggbb",
    /// "warning": "#rrggbb"} (the panel's status bar tones in the current theme), as a "theme"
    /// push now and in every later "ready" reply, so a page that loads later has them too. The
    /// page says a severity in words and by border weight; the colour only matches S.A.K.'s.
    void pushStatusTones(const QJsonObject& tones);
    /// Tells the page what the open run looks like now (FlowHarnessHost::viewJson), as a
    /// "run_event" push; the "ready" reply carries the last one too.
    void pushRunEvent(const QJsonObject& run);

Q_SIGNALS:
    /// A change was saved (a save, restore, new workflow, copy or delete): the panel lists again
    /// and selects @p select_id (empty: none).
    void libraryChanged(const QString& select_id);
    /// What a change did, and whether it failed: the panel logs it and shows it in the status
    /// bar (the bridge logs nothing itself).
    void outcome(const QString& message, bool failed);

protected:
    [[nodiscard]] std::expected<void, QString> validate(const QJsonObject& message) const override;

private:
    using Handler = QJsonObject (FlowsBridge::*)(const QJsonObject&);
    [[nodiscard]] static Handler handlerFor(const QString& type);

    void onMessage(const QJsonObject& message);
    void answerRefusal(const QString& reason);

    QJsonObject onReady(const QJsonObject& message);
    QJsonObject onList(const QJsonObject& message);
    QJsonObject onSchema(const QJsonObject& message);
    QJsonObject onParts(const QJsonObject& message);
    QJsonObject onPart(const QJsonObject& message);
    QJsonObject onOpen(const QJsonObject& message);
    QJsonObject onCheck(const QJsonObject& message);
    QJsonObject onSave(const QJsonObject& message);
    QJsonObject onDuplicate(const QJsonObject& message);
    QJsonObject onRemove(const QJsonObject& message);
    QJsonObject onHistory(const QJsonObject& message);
    QJsonObject onRestore(const QJsonObject& message);
    QJsonObject onNew(const QJsonObject& message);
    QJsonObject onImport(const QJsonObject& message);
    QJsonObject onExport(const QJsonObject& message);
    QJsonObject onRunStart(const QJsonObject& message);
    QJsonObject onRunAnswer(const QJsonObject& message);
    QJsonObject onRunCancel(const QJsonObject& message);
    QJsonObject onRunAbandon(const QJsonObject& message);

    /// Saves @p document over @p base_rev, asking the native reason dialog when the store says
    /// the save removes steps.
    [[nodiscard]] QJsonObject saveDocument(const QString& id,
                                           const QJsonObject& document,
                                           const QString& base_rev);
    /// The documents of the parts @p document uses, by id.
    [[nodiscard]] QJsonObject partsUsedBy(const QJsonObject& document) const;
    /// The display name of workflow @p id, or the id.
    [[nodiscard]] QString nameOf(const QString& id) const;
    /// Says @p message through outcome() and returns @p reply.
    QJsonObject reported(const QJsonObject& reply, const QString& message, bool failed);
    /// Runs @p dialog with the dialog guard held; refused when a dialog is already open.
    [[nodiscard]] bool runDialog(const std::function<void()>& dialog);

    flow::FlowLibrary& m_library;
    FlowsBridgeHooks m_hooks;
    QString m_selected;
    /// The last status tones pushed (pushStatusTones), for the "ready" reply.
    QJsonObject m_status_tones;
    /// The last run_event pushed, for the "ready" reply.
    QJsonObject m_run_view;
    /// The request id of the message validate() just refused, for its refused reply.
    mutable QString m_refused_req;
    /// A native dialog is open: a second message that needs one is refused, not nested.
    bool m_in_dialog{false};
};

}  // namespace sak
