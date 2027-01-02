// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flow_outline_view.h"

#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/widget_helpers.h"

#include <QHash>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

namespace sak {

namespace {

/// Where a row keeps its whole text, every line of it, for the view below the outline.
constexpr int kFullTextRole = Qt::UserRole;
/// The outline takes three times the room of the selected row's full text below it.
constexpr int kOutlineStretch = 3;
constexpr int kFullTextStretch = 1;

QLabel* plainLabel(QWidget* parent, const QString& style) {
    auto* label = new QLabel(parent);
    // Workflow text is data: a name or a description that looks like HTML is shown as written.
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    label->setStyleSheet(style);
    return label;
}

QString kindText(const QString& kind) {
    return kind == QLatin1String("goto") ? QStringLiteral("go to") : kind;
}

/// Fill @p row: each cell shows the first line of its text (and says when there are more), and
/// the row keeps every line for the full view below the outline.
void setRow(QTreeWidgetItem* row, const QStringList& cells) {
    QStringList full;
    for (int column = 0; column < cells.size() && column < FlowOutlineView::kColumnCount;
         ++column) {
        row->setText(column, FlowOutlineView::firstLineOf(cells.at(column)));
        row->setToolTip(column, cells.at(column));
        if (!cells.at(column).isEmpty()) {
            full.append(cells.at(column));
        }
    }
    row->setData(FlowOutlineView::kItemColumn, kFullTextRole, full.join(u'\n'));
}

}  // namespace

FlowOutlineView::FlowOutlineView(QWidget* parent) : QWidget(parent) {
    setupUi();
    showOutline(std::nullopt);
}

FlowOutlineView::~FlowOutlineView() = default;

void FlowOutlineView::setupUi() {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingMedium);

    m_title = plainLabel(this, ui::fontSizeStyle(ui::kFontSizeSection) + ui::kFontWeightBoldStyle);
    m_summary = plainLabel(this, ui::panelSubtitleStyle());
    m_meta = plainLabel(this,
                        ui::textColorAndFontSizeStyle(ui::kColorTextMuted, ui::kFontSizeNote));
    layout->addWidget(m_title);
    layout->addWidget(m_summary);
    layout->addWidget(m_meta);

    m_tree = new QTreeWidget(this);
    m_tree->setColumnCount(kColumnCount);
    m_tree->setHeaderLabels({tr("Item"), tr("Kind"), tr("Risk"), tr("Details")});
    m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setUniformRowHeights(true);
    m_tree->setTextElideMode(Qt::ElideMiddle);
    fitColumnsToContents(m_tree->header(), kDetailsColumn);
    setAccessible(m_tree,
                  tr("Workflow outline"),
                  tr("The selected workflow's inputs, its steps in order with their risk, and "
                     "what the check found"));
    m_empty = new ui::ViewEmptyState(m_tree, tr("Select a workflow to see its steps."));
    layout->addWidget(m_tree, kOutlineStretch);

    // A cell shows one line; what a step runs can have many, and none of it may be hidden.
    m_full_text = new QPlainTextEdit(this);
    m_full_text->setReadOnly(true);
    m_full_text->setPlaceholderText(tr("Select a row to read it in full here."));
    setAccessible(m_full_text,
                  tr("Selected row in full"),
                  tr("The selected row of the outline, every line of its command included"));
    layout->addWidget(m_full_text, kFullTextStretch);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem* current) {
        showFullText(current);
    });
}

void FlowOutlineView::showFullText(const QTreeWidgetItem* row) {
    m_full_text->setPlainText(row != nullptr ? row->data(kItemColumn, kFullTextRole).toString()
                                             : QString());
}

QString FlowOutlineView::riskText(const QString& risk) {
    QString text = risk;
    return text.replace(u'_', u' ');
}

QString FlowOutlineView::firstLineOf(const QString& text) {
    const QStringList lines = text.split(u'\n');
    if (lines.size() == 1) {
        return text;
    }
    QString first = lines.first();
    if (first.endsWith(u'\r')) {
        first.chop(1);
    }
    return tr("%1 ... (%n lines; select the row to read them all)",
              nullptr,
              static_cast<int>(lines.size()))
        .arg(first);
}

QString FlowOutlineView::toolText(const QString& tool) {
    static const QHash<QString, QString> kNames{
        {QStringLiteral("sak_app_action"), QStringLiteral("S.A.K. action")},
        {QStringLiteral("run_powershell"), QStringLiteral("PowerShell")},
        {QStringLiteral("run_cmd"), QStringLiteral("Command Prompt")},
        {QStringLiteral("download_file"), QStringLiteral("Download")},
        {QStringLiteral("sak_package_manager"), QStringLiteral("Package manager")},
        {QStringLiteral("sak_offline_downloader"), QStringLiteral("Offline downloader")},
    };
    return kNames.value(tool, tool);
}

void FlowOutlineView::clear() {
    m_tree->clear();
    m_full_text->clear();
    for (QLabel* label : {m_title, m_summary, m_meta}) {
        label->clear();
        label->setVisible(false);
    }
}

void FlowOutlineView::showOutline(const std::optional<flow::FlowOutline>& outline) {
    clear();
    if (!outline) {
        return;
    }
    showHeader(*outline);
    addInputs(*outline);
    addSteps(*outline);
    addFindings(*outline);
}

QString FlowOutlineView::metaLine(const flow::FlowOutline& outline) {
    QStringList parts;
    if (!outline.group.isEmpty()) {
        parts.append(tr("Category: %1.").arg(outline.group));
    }
    parts.append(outline.built_in
                     ? tr("Built into S.A.K. and read-only: duplicate it to make your own copy.")
                     : tr("One of your workflows."));
    if (!outline.copied_from.isEmpty()) {
        parts.append(tr("Copied from %1.").arg(outline.copied_from));
    }
    // A built-in's note says how its file was made ("... risk raised from read_only"); only an
    // imported workflow's says where it came from.
    if (!outline.built_in && !outline.origin.isEmpty()) {
        parts.append(outline.origin);
    }
    return parts.join(u' ');
}

void FlowOutlineView::showHeader(const flow::FlowOutline& outline) {
    m_title->setText(outline.name);
    m_title->setVisible(true);
    m_summary->setText(outline.summary);
    m_summary->setVisible(!outline.summary.isEmpty());
    m_meta->setText(metaLine(outline));
    m_meta->setVisible(true);
}

QTreeWidgetItem* FlowOutlineView::addGroup(const QString& title) {
    auto* group = new QTreeWidgetItem(m_tree);
    group->setText(kItemColumn, title);
    group->setFlags(Qt::ItemIsEnabled);
    group->setFirstColumnSpanned(true);
    group->setExpanded(true);
    return group;
}

void FlowOutlineView::addInputs(const flow::FlowOutline& outline) {
    if (outline.inputs.isEmpty()) {
        return;
    }
    QTreeWidgetItem* group = addGroup(tr("Inputs"));
    for (const flow::FlowInput& input : outline.inputs) {
        QString details = input.required ? tr("Required") : tr("Optional");
        if (!input.choices.isEmpty()) {
            details += tr("; choices: %1").arg(input.choices.join(QStringLiteral(", ")));
        }
        setRow(new QTreeWidgetItem(group), {input.label, input.type, QString(), details});
    }
}

QString FlowOutlineView::stepDetails(const flow::FlowOutlineStep& step) {
    if (!step.goto_flow.isEmpty()) {
        return tr("Opens the workflow %1").arg(step.goto_flow);
    }
    if (step.tool.isEmpty()) {
        return {};
    }
    return QStringLiteral("%1: %2").arg(toolText(step.tool), step.command);
}

void FlowOutlineView::addSteps(const flow::FlowOutline& outline) {
    QTreeWidgetItem* group = addGroup(tr("Steps"));
    int number = 0;
    for (const flow::FlowOutlineStep& step : outline.steps) {
        ++number;
        setRow(new QTreeWidgetItem(group),
               {
                   QStringLiteral("%1. %2").arg(number).arg(step.title),
                   kindText(step.kind),
                   riskText(step.risk),
                   stepDetails(step),
               });
    }
}

void FlowOutlineView::addFindings(const flow::FlowOutline& outline) {
    QTreeWidgetItem* group = addGroup(tr("Check"));
    if (outline.findings.isEmpty()) {
        setRow(new QTreeWidgetItem(group), {tr("No problems found.")});
        return;
    }
    for (const flow::FlowLintFinding& finding : outline.findings) {
        setRow(new QTreeWidgetItem(group),
               {finding.message, finding.level, QString(), findingPlace(outline, finding)});
    }
}

QString FlowOutlineView::findingPlace(const flow::FlowOutline& outline,
                                      const flow::FlowLintFinding& finding) {
    for (const QString& part : outline.parts) {
        if (finding.file == flow::FlowSchema::fileOf(flow::FlowCollection::Parts, part)) {
            return tr("in the part %1: %2").arg(part, finding.path);
        }
    }
    return finding.path;
}

}  // namespace sak
