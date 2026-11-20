// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file flow_outline_view.h
/// @brief The Workflows tab's read-only view of one workflow: its title, description, inputs,
/// steps in the order a run meets them with their risk, and what the check found. Below the
/// outline, the selected row is shown in full, so a command of several lines is never cut to
/// its first.
///
/// This is the widget the web canvas replaces. FlowsPanel reaches it through one call,
/// showOutline(), from one place (FlowsPanel::showInView), so the canvas takes over by providing
/// that call.

#pragma once

#include "sak/flow/flow_library.h"

#include <QWidget>

#include <optional>

class FlowsPanelTests;
class QLabel;
class QPlainTextEdit;
class QTreeWidget;
class QTreeWidgetItem;

namespace sak::ui {
class ViewEmptyState;
}

namespace sak {

class FlowOutlineView final : public QWidget {
    Q_OBJECT
    friend class ::FlowsPanelTests;

public:
    /// The outline tree's columns.
    static constexpr int kItemColumn = 0;
    static constexpr int kKindColumn = 1;
    static constexpr int kRiskColumn = 2;
    static constexpr int kDetailsColumn = 3;
    static constexpr int kColumnCount = 4;

    explicit FlowOutlineView(QWidget* parent = nullptr);
    ~FlowOutlineView() override;

    FlowOutlineView(const FlowOutlineView&) = delete;
    FlowOutlineView& operator=(const FlowOutlineView&) = delete;
    FlowOutlineView(FlowOutlineView&&) = delete;
    FlowOutlineView& operator=(FlowOutlineView&&) = delete;

    /// Show @p outline, or the empty state when there is none.
    void showOutline(const std::optional<flow::FlowOutline>& outline);

    /// A risk class as the technician reads it: "system_change" -> "system change".
    [[nodiscard]] static QString riskText(const QString& risk);
    /// What runs a step, as the technician reads it: "run_powershell" -> "PowerShell".
    [[nodiscard]] static QString toolText(const QString& tool);
    /// @p text for a one-line cell: as it is when it has one line, otherwise its first line and
    /// how many lines it has, so the cell never passes for the whole of it.
    [[nodiscard]] static QString firstLineOf(const QString& text);

private:
    void setupUi();
    void clear();
    void showHeader(const flow::FlowOutline& outline);
    [[nodiscard]] QTreeWidgetItem* addGroup(const QString& title);
    void addInputs(const flow::FlowOutline& outline);
    void addSteps(const flow::FlowOutline& outline);
    void addFindings(const flow::FlowOutline& outline);
    /// Show @p row (or nothing) in full below the outline.
    void showFullText(const QTreeWidgetItem* row);
    [[nodiscard]] static QString metaLine(const flow::FlowOutline& outline);
    [[nodiscard]] static QString stepDetails(const flow::FlowOutlineStep& step);
    /// Where a finding is: its path, or the part it is in when it is in a part's file.
    [[nodiscard]] static QString findingPlace(const flow::FlowOutline& outline,
                                              const flow::FlowLintFinding& finding);

    QLabel* m_title{nullptr};
    QLabel* m_summary{nullptr};
    QLabel* m_meta{nullptr};
    QTreeWidget* m_tree{nullptr};
    QPlainTextEdit* m_full_text{nullptr};
    ui::ViewEmptyState* m_empty{nullptr};
};

}  // namespace sak
