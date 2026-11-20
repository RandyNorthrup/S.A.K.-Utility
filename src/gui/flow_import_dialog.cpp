// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow_import_dialog.h"

#include "sak/flow_outline_view.h"
#include "sak/logger.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <utility>

namespace sak {

namespace {

/// The UI standard's one height for a single-line field and a text button (section 3).
constexpr int kControlHeight = 32;
constexpr int kDialogWidth = 820;
constexpr int kDialogHeight = 700;
/// The command table and the selected command in full each take twice the room of the part
/// table.
constexpr int kCommandTableStretch = 2;
constexpr int kCommandTextStretch = 2;
constexpr int kPartTableStretch = 1;
/// Where a command row keeps its whole text, every line of it.
constexpr int kFullTextRole = Qt::UserRole;
/// How FlowBundleReview::parts_renamed writes a rename.
QString kRenameArrow() {
    return QStringLiteral(" -> ");
}

QLabel* plainLabel(const QString& text, QWidget* parent) {
    auto* label = new QLabel(text, parent);
    // The file's own words are data: a name that looks like HTML is shown as written.
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

QTableWidget* recordTable(int rows, const QStringList& headers, QWidget* parent) {
    auto* table = new QTableWidget(rows, static_cast<int>(headers.size()), parent);
    table->setHorizontalHeaderLabels(headers);
    configureStandardTable(table, QAbstractItemView::SingleSelection);
    table->setWordWrap(false);
    table->setTextElideMode(Qt::ElideMiddle);
    return table;
}

/// A cell showing the first line of @p text (and saying when there are more); the tooltip and
/// the cell's full-text data keep every line.
void setCell(QTableWidget* table, int row, int column, const QString& text) {
    auto* item = new QTableWidgetItem(FlowOutlineView::firstLineOf(text));
    item->setToolTip(text);
    item->setData(kFullTextRole, text);
    item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    table->setItem(row, column, item);
}

}  // namespace

FlowImportDialog::FlowImportDialog(const flow::FlowBundleReview& review,
                                   const QString& file_name,
                                   IdCheck id_problem,
                                   QString suggested_id,
                                   QWidget* parent)
    : QDialog(parent)
    , m_id_problem(std::move(id_problem))
    , m_suggested_id(std::move(suggested_id)) {
    Q_ASSERT(m_id_problem);
    setWindowTitle(tr("Import workflow"));
    setupUi(review, file_name);
    resize(kDialogWidth, kDialogHeight);
    onIdEdited();
}

FlowImportDialog::~FlowImportDialog() = default;

void FlowImportDialog::setupUi(const flow::FlowBundleReview& review, const QString& file_name) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(
        ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge, ui::kMarginLarge);
    layout->setSpacing(ui::kSpacingLarge);

    auto* heading = plainLabel(tr("\"%1\" from %2").arg(review.flow_name, file_name), this);
    heading->setStyleSheet(ui::fontSizeWeightColorStyle(
        ui::kFontSizeStatus, ui::kFontWeightSemibold, ui::kColorTextHeading));
    layout->addWidget(heading);
    layout->addWidget(plainLabel(tr("Nothing runs now. Below is every command this workflow "
                                    "would run, with its risk, and every part it brings."),
                                 this));

    m_commands = createCommandTable(review);
    layout->addWidget(m_commands, kCommandTableStretch);
    createCommandText(layout);
    m_parts = createPartTable(review);
    layout->addWidget(m_parts, kPartTableStretch);
    createIdRow(layout, review.flow_id);
    createButtons(layout);
}

QTableWidget* FlowImportDialog::createCommandTable(const flow::FlowBundleReview& review) {
    QTableWidget* table = recordTable(static_cast<int>(review.commands.size()),
                                      {tr("Step"), tr("Runs"), tr("Its risk"), tr("S.A.K. class")},
                                      this);
    int row = 0;
    for (const flow::FlowBundleCommand& command : review.commands) {
        setCell(table, row, kStepColumn, command.title);
        setCell(table,
                row,
                kRunsColumn,
                QStringLiteral("%1: %2").arg(FlowOutlineView::toolText(command.tool),
                                             command.command));
        setCell(table, row, kRiskColumn, FlowOutlineView::riskText(command.risk));
        setCell(table, row, kClassColumn, FlowOutlineView::riskText(command.policy_class));
        ++row;
    }
    fitColumnsToContents(table->horizontalHeader(), kRunsColumn);
    setAccessible(table,
                  tr("Commands the workflow would run"),
                  tr("Every command in the imported workflow, with the risk its author gave it "
                     "and the class S.A.K. gives it"));
    new ui::ViewEmptyState(table, tr("This workflow runs no commands."));
    return table;
}

void FlowImportDialog::createCommandText(QVBoxLayout* layout) {
    // A cell shows one line; a command can have many, and the technician reads all of them
    // before anything is saved.
    m_command_text = new QPlainTextEdit(this);
    m_command_text->setReadOnly(true);
    m_command_text->setPlaceholderText(tr("Select a command to read it in full here."));
    setAccessible(m_command_text,
                  tr("Selected command in full"),
                  tr("Every line of the command selected in the table above"));
    layout->addWidget(m_command_text, kCommandTextStretch);
    connect(m_commands, &QTableWidget::currentCellChanged, this, [this](int row) {
        showCommand(row);
    });
    if (m_commands->rowCount() > 0) {
        m_commands->setCurrentCell(0, kRunsColumn);
    }
}

void FlowImportDialog::showCommand(int row) {
    const QTableWidgetItem* step = m_commands->item(row, kStepColumn);
    const QTableWidgetItem* runs = m_commands->item(row, kRunsColumn);
    if (step == nullptr || runs == nullptr) {
        m_command_text->clear();
        return;
    }
    m_command_text->setPlainText(step->data(kFullTextRole).toString() + u'\n' +
                                 runs->data(kFullTextRole).toString());
}

QTableWidget* FlowImportDialog::createPartTable(const flow::FlowBundleReview& review) {
    const qsizetype rows = review.parts_added.size() + review.parts_renamed.size() +
                           review.parts_reused.size();
    QTableWidget* table =
        recordTable(static_cast<int>(rows), {tr("Part"), tr("What happens")}, this);
    int row = 0;
    for (const QString& part : review.parts_added) {
        setCell(table, row, kPartIdColumn, part);
        setCell(table, row++, kOutcomeColumn, tr("Added"));
    }
    for (const QString& rename : review.parts_renamed) {
        const QStringList names = rename.split(kRenameArrow());
        setCell(table, row, kPartIdColumn, names.value(0));
        setCell(table,
                row++,
                kOutcomeColumn,
                tr("Comes in as %1: the part already here differs, and it is kept as it is")
                    .arg(names.value(1)));
    }
    for (const QString& part : review.parts_reused) {
        setCell(table, row, kPartIdColumn, part);
        setCell(table, row++, kOutcomeColumn, tr("Already here, the same: the one here is used"));
    }
    fitColumnsToContents(table->horizontalHeader(), kOutcomeColumn);
    setAccessible(table, tr("Parts the workflow brings"), tr("What happens to each part"));
    new ui::ViewEmptyState(table, tr("This workflow uses no parts."));
    return table;
}

void FlowImportDialog::createIdRow(QVBoxLayout* layout, const QString& flow_id) {
    auto* form = new QFormLayout();
    form->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    form->setHorizontalSpacing(ui::kSpacingLarge);
    form->setVerticalSpacing(ui::kSpacingMedium);
    m_id_edit = new QLineEdit(flow_id, this);
    m_id_edit->setFixedHeight(kControlHeight);
    m_id_edit->setMaxLength(flow::FlowIds::kMaxLength);
    setAccessible(m_id_edit,
                  tr("Save as id"),
                  tr("The id the imported workflow is saved under; one already here is never "
                     "replaced"));
    form->addRow(tr("Save as"), m_id_edit);
    layout->addLayout(form);
    m_id_problem_label = plainLabel(QString(), this);
    m_id_problem_label->setStyleSheet(ui::warningPanelStyle());
    layout->addWidget(m_id_problem_label);
    connect(m_id_edit, &QLineEdit::textChanged, this, &FlowImportDialog::onIdEdited);
}

void FlowImportDialog::createButtons(QVBoxLayout* layout) {
    auto* buttons = new QDialogButtonBox(this);
    m_import_button = buttons->addButton(tr("Import"), QDialogButtonBox::AcceptRole);
    m_import_button->setFixedHeight(kControlHeight);
    buttons->addButton(QDialogButtonBox::Cancel)->setFixedHeight(kControlHeight);
    setAccessible(m_import_button, tr("Import"), tr("Save the workflow under the id above"));
    connect(buttons, &QDialogButtonBox::accepted, this, &FlowImportDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &FlowImportDialog::reject);
    layout->addWidget(buttons);
}

QString FlowImportDialog::chosenId() const {
    return m_id_edit->text().trimmed();
}

bool FlowImportDialog::canImport() const {
    return m_id_problem(chosenId()).isEmpty();
}

void FlowImportDialog::onIdEdited() {
    QString problem = m_id_problem(chosenId());
    if (!problem.isEmpty()) {
        problem.front() = problem.front().toUpper();
        const bool offer = !m_suggested_id.isEmpty() && m_suggested_id != chosenId();
        problem += offer ? tr(". A free id is %1.").arg(m_suggested_id) : QStringLiteral(".");
    }
    m_id_problem_label->setText(problem);
    m_id_problem_label->setVisible(!problem.isEmpty());
    m_import_button->setEnabled(problem.isEmpty());
    m_import_button->setToolTip(problem.isEmpty() ? tr("Save the workflow") : problem);
}

void FlowImportDialog::accept() {
    if (const QString problem = m_id_problem(chosenId()); !problem.isEmpty()) {
        // The button is disabled then; Enter in the field is refused the same way.
        logWarning("Workflows: import refused: {}", problem.toStdString());
        onIdEdited();
        return;
    }
    QDialog::accept();
}

}  // namespace sak
