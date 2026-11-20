// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file flow_import_dialog.h
/// @brief The review a technician reads before a workflow file is imported: every command the
/// workflow would run with its risk and S.A.K.'s class for it, what happens to each part it
/// brings, and the id it is saved under. Import stays refused while that id is taken or not
/// valid: an import never replaces a workflow already here. The selected command is shown in
/// full below the table, so a command of several lines is never cut to its first.
///
/// The dialog saves nothing. It shows FlowLibrary::previewImport's review and returns the id;
/// the caller commits with FlowLibrary::commitImport, which checks the id again.

#pragma once

#include "sak/flow/flow_bundle.h"

#include <QDialog>
#include <QString>

#include <functional>

class FlowsPanelTests;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;
class QVBoxLayout;

namespace sak {

class FlowImportDialog final : public QDialog {
    Q_OBJECT
    friend class ::FlowsPanelTests;

public:
    /// Why an id cannot take the import, or an empty string (FlowLibrary::importIdProblem).
    using IdCheck = std::function<QString(const QString& id)>;

    /// The command table's columns.
    static constexpr int kStepColumn = 0;
    static constexpr int kRunsColumn = 1;
    static constexpr int kRiskColumn = 2;
    static constexpr int kClassColumn = 3;
    static constexpr int kCommandColumnCount = 4;
    /// The part table's columns.
    static constexpr int kPartIdColumn = 0;
    static constexpr int kOutcomeColumn = 1;
    static constexpr int kPartColumnCount = 2;

    /// @p suggested_id is offered when the bundle's own id cannot be used (FlowLibrary::freeId).
    FlowImportDialog(const flow::FlowBundleReview& review,
                     const QString& file_name,
                     IdCheck id_problem,
                     QString suggested_id,
                     QWidget* parent = nullptr);
    ~FlowImportDialog() override;

    FlowImportDialog(const FlowImportDialog&) = delete;
    FlowImportDialog& operator=(const FlowImportDialog&) = delete;
    FlowImportDialog(FlowImportDialog&&) = delete;
    FlowImportDialog& operator=(FlowImportDialog&&) = delete;

    /// The id the workflow is to be saved under.
    [[nodiscard]] QString chosenId() const;
    /// True when chosenId() can take the import.
    [[nodiscard]] bool canImport() const;

private Q_SLOTS:
    void onIdEdited();

public Q_SLOTS:
    /// Closes with Accepted only when the id can take the import.
    void accept() override;

private:
    void setupUi(const flow::FlowBundleReview& review, const QString& file_name);
    [[nodiscard]] QTableWidget* createCommandTable(const flow::FlowBundleReview& review);
    void createCommandText(QVBoxLayout* layout);
    /// Show the command in row @p row of the command table in full (nothing for no row).
    void showCommand(int row);
    [[nodiscard]] QTableWidget* createPartTable(const flow::FlowBundleReview& review);
    void createIdRow(QVBoxLayout* layout, const QString& flow_id);
    void createButtons(QVBoxLayout* layout);

    IdCheck m_id_problem;
    QString m_suggested_id;
    QTableWidget* m_commands{nullptr};
    QPlainTextEdit* m_command_text{nullptr};
    QTableWidget* m_parts{nullptr};
    QLineEdit* m_id_edit{nullptr};
    QLabel* m_id_problem_label{nullptr};
    QPushButton* m_import_button{nullptr};
};

}  // namespace sak
