// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

/// @file ai_chat_workflow_chip.h
/// @brief A workflow attached to the chat's next message (D-C24), host-native for now: a picker
/// and a removable chip in the chat view's one footer row (its PanelChrome), beside the report
/// actions (AiChatReportBar). The chat page bundle has no workflow picker of its own; an in-page
/// chip would replace only this widget, and the host's wiring (AiChatSessionHost's attached
/// workflow, the controller's pre-round call) stays.
///
/// The picker lists exactly the workflows the catalog source gives (the Workflows tab's chat
/// runs, IFlowChatRuns::catalog()), read again each time it opens. Its top entry, "+ Add
/// workflow...", only asks for the Workflows tab's import and create (addWorkflowRequested): it
/// never attaches anything, not even a workflow imported after it. Picking a workflow asks for it
/// to be attached at once (attachRequested); the chip then shows it until it is removed (the chip's
/// Remove button, or Delete on the chip) or sent.
///
/// The bar holds no state of its own beyond what it shows: the host decides what is attached, per
/// chat, and tells the bar (showAttached).

#include "sak/ai_chat/ai_chat_session_host.h"

#include <QObject>
#include <QString>

#include <optional>

class QComboBox;
class QEvent;
class QPushButton;
class QWidget;

namespace sak::ai {

class AiChatWorkflowChip : public QObject {
    Q_OBJECT

public:
    /// Adds the picker, the chip and its Remove button to @p view's footer row
    /// (PanelChrome::of(view)); the chip shows nothing until showAttached. A child of @p view.
    AiChatWorkflowChip(QWidget* view, AiChatWorkflowCatalogSource catalog);

    /// Shows @p entry as the attached workflow, or no chip when none.
    void showAttached(const std::optional<AiChatWorkflowEntry>& entry);
    /// Lists the catalog source's workflows again under the "+ Add workflow..." entry.
    void refreshCatalog();

    [[nodiscard]] QComboBox* picker() const { return m_picker; }
    [[nodiscard]] QPushButton* chipButton() const { return m_chip; }
    [[nodiscard]] QPushButton* removeButton() const { return m_remove; }
    /// The workflow the chip shows; empty when none.
    [[nodiscard]] QString shownFlowId() const { return m_shown_flow_id; }

    /// Delete on the chip removes it.
    bool eventFilter(QObject* watched, QEvent* event) override;

Q_SIGNALS:
    /// The user picked @p flow_id in the picker: the host attaches it to the next message.
    void attachRequested(const QString& flow_id);
    /// The user removed the chip.
    void removeRequested();
    /// The user picked "+ Add workflow...": the Workflows tab's import and create open.
    void addWorkflowRequested();

private:
    void onPicked(int index);

    AiChatWorkflowCatalogSource m_catalog;
    QComboBox* m_picker{nullptr};
    QPushButton* m_chip{nullptr};
    QPushButton* m_remove{nullptr};
    QString m_shown_flow_id;
};

}  // namespace sak::ai
