// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/flows_panel.h"

#include "sak/ai_chat/ai_native_confirm_dialog.h"
#include "sak/flow_import_dialog.h"
#include "sak/flow_outline_view.h"
#include "sak/flow_web_canvas.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/panel_chrome.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"

#include <QColor>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStringView>
#include <QTimer>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QVBoxLayout>

#include <expected>
#include <memory>
#include <utility>

namespace sak {

namespace {

/// The UI standard's one height for a text button and a pane's header row (section 3).
constexpr int kControlHeight = 32;
/// The splitter's first sizes: the library list, and the selected workflow beside it.
// Wide enough at the default window size for the built-in workflows' names beside their category:
// at 380 most were cut in the middle with the other pane half empty, and at 480 the longest still
// was on Windows 11, whose trees indent a level further (screen check, 2027-01-01).
constexpr int kLibraryPaneWidth = 520;
constexpr int kDetailPaneWidth = 620;
constexpr int kDetailPaneStretch = 1;
/// Where a row keeps its workflow's id.
constexpr int kIdRole = Qt::UserRole;
/// The panel's secondary items in the status bar: the selected workflow's check, the count while
/// an error has the primary, and the last action that succeeded.
constexpr QStringView kCheckStatusKey = u"check";
constexpr QStringView kCountStatusKey = u"count";
constexpr QStringView kResultStatusKey = u"result";

QString bundleFilter() {
    return QObject::tr("S.A.K. workflow (*%1)")
        .arg(QLatin1String(flow::FlowLibrary::kBundleSuffix));
}

void setAction(QPushButton* button, bool enabled, const QString& what, const QString& why_not) {
    button->setEnabled(enabled);
    button->setToolTip(enabled ? what : why_not);
}

/// @p tone's color in the current theme, as "#rrggbb".
QString toneName(StatusTone tone) {
    return statusToneColour(tone, QColor()).name(QColor::HexRgb);
}

/// The colors the canvas draws a finding's severity in: the status bar's own error and warning
/// tones (PanelChrome), so a finding on the page reads in the color it has in the status bar.
QJsonObject canvasStatusTones() {
    QJsonObject tones;
    tones.insert(QStringLiteral("error"), toneName(StatusTone::Error));
    tones.insert(QStringLiteral("warning"), toneName(StatusTone::Warning));
    return tones;
}

/// A row whose name cell shows @p text, whole in its tooltip when the cell cuts it.
void setNameCell(QTreeWidgetItem* row, const QString& text) {
    row->setText(FlowsPanel::kNameColumn, text);
    row->setToolTip(FlowsPanel::kNameColumn, text);
}

}  // namespace

// ======================================================================
// Construction and layout
// ======================================================================

FlowsPanel::FlowsPanel(std::unique_ptr<flow::FlowLibrary> library, QWidget* parent)
    : QWidget(parent)
    , m_library(std::move(library))
    , m_canvas_host(std::make_unique<FlowWebCanvasHost>(FlowWebCanvas::defaultHost()))
    , m_run_env(std::make_unique<FlowRunEnvironment>(FlowRunEnvironment::appRunEnvironment())) {
    Q_ASSERT(m_library);
    setupUi();
    connectButtons();
    for (const QString& problem : m_library->loadProblems()) {
        logWarning("Workflows: {}", problem.toStdString());
    }
    clearError();
    populateLibrary({});
}

FlowsPanel::~FlowsPanel() {
    // Whatever reaches the chat runs from outside (the chat's forwarder) lets go first, while they
    // still exist: QObject::destroyed comes only after these members are gone.
    Q_EMIT chatRunsClosing();
    // The canvas goes first: its page reaches S.A.K. through m_bridge, a member destroyed before
    // the QWidget base deletes its children, and a bridge that vanishes under a live page is
    // reported as lost. Its sinks are dropped before its widget goes (IWebHostView).
    m_canvas.reset();
    // The run goes before the dialogs and the session it holds (it closes its open dialogs).
    m_run.reset();
    // The chat's runs stop before the library, the store and the session they use go.
    m_chat_runs.reset();
}

void FlowsPanel::setupUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    root->setSpacing(ui::kSpacingLarge);

    m_error = new QLabel(this);
    m_error->setTextFormat(Qt::PlainText);
    m_error->setWordWrap(true);
    m_error->setStyleSheet(ui::warningPanelStyle());
    m_error->setVisible(false);
    root->addWidget(m_error);

    auto* splitter = new QSplitter(Qt::Horizontal, this);
    splitter->setChildrenCollapsible(false);
    splitter->addWidget(createLibraryPane());
    splitter->addWidget(createDetailPane());
    splitter->setStretchFactor(1, kDetailPaneStretch);
    splitter->setSizes({kLibraryPaneWidth, kDetailPaneWidth});
    padPanesFromDividers(splitter);
    root->addWidget(splitter, 1);

    createFooterActions();
}

QWidget* FlowsPanel::createPane(const QString& title, QHBoxLayout** header_row) {
    auto* pane = new QWidget(this);
    auto* layout = new QVBoxLayout(pane);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingMedium);
    // The header row lives inside the pane, so the splitter's handle runs the pane's full height.
    auto* header = new QWidget(pane);
    header->setFixedHeight(kControlHeight);
    auto* row = new QHBoxLayout(header);
    row->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    row->setSpacing(ui::kSpacingMedium);
    auto* label = new QLabel(title, header);
    label->setStyleSheet(ui::fontSizeWeightColorStyle(
        ui::kFontSizeStatus, ui::kFontWeightSemibold, ui::kColorTextHeading));
    row->addWidget(label);
    row->addStretch();
    layout->addWidget(header);
    *header_row = row;
    return pane;
}

QWidget* FlowsPanel::createLibraryPane() {
    QHBoxLayout* header = nullptr;
    QWidget* pane = createPane(tr("Library"), &header);
    m_tree = new QTreeWidget(pane);
    m_tree->setColumnCount(kLibraryColumnCount);
    m_tree->setHeaderLabels({tr("Name"), tr("Category"), tr("Check")});
    m_tree->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_tree->setUniformRowHeights(true);
    // A name too long for its column keeps its start and its end, and its tooltip has it whole
    // (UI standard, tables and lists).
    m_tree->setTextElideMode(Qt::ElideMiddle);
    // The name column takes the room the others leave and every column stays the technician's
    // to resize; past the view's width it scrolls sideways (sak::ReadableColumns).
    fitColumnsToContents(m_tree->header(), kNameColumn);
    setAccessible(m_tree,
                  tr("Workflow library"),
                  tr("The workflows built into S.A.K. and your own; select one to see it"));
    pane->layout()->addWidget(m_tree);
    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &FlowsPanel::onSelectionChanged);
    return pane;
}

QWidget* FlowsPanel::createDetailPane() {
    QHBoxLayout* header = nullptr;
    QWidget* pane = createPane(tr("Details"), &header);
    m_duplicate_button =
        createButton(tr("Duplicate"), tr("Make an editable copy of the selected workflow"), pane);
    m_delete_button =
        createButton(tr("Delete"), tr("Move the selected workflow to the workflow trash"), pane);
    m_duplicate_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_delete_button->setStyleSheet(ui::kSecondaryButtonStyle);
    header->addWidget(m_duplicate_button);
    header->addWidget(m_delete_button);

    // The view host: the web canvas, or the outline in its place (see showInView).
    m_view_host = new QWidget(pane);
    auto* host_layout = new QVBoxLayout(m_view_host);
    m_view_layout = host_layout;
    host_layout->setContentsMargins(
        ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    host_layout->setSpacing(ui::kSpacingMedium);
    createView(host_layout);
    pane->layout()->addWidget(m_view_host);
    return pane;
}

void FlowsPanel::createView(QVBoxLayout* host_layout) {
    m_bridge = std::make_unique<FlowsBridge>(*m_library, bridgeHooks());
    m_bridge->pushStatusTones(canvasStatusTones());
    connect(m_bridge.get(), &FlowsBridge::libraryChanged, this, [this](const QString& id) {
        populateLibrary(id);
        m_bridge->pushCatalog();
    });
    connect(m_bridge.get(), &FlowsBridge::outcome, this, [this](const QString& text, bool failed) {
        if (failed) {
            showError(text);
        } else {
            reportDone(text);
        }
    });
    // The outline is the view until the canvas replaces it (createCanvas, after the first paint).
    m_outline = new FlowOutlineView(m_view_host);
    host_layout->addWidget(m_outline, 1);
}

void FlowsPanel::createCanvas() {
    // The web host is asked here, never before: FlowWebCanvas asks whether the process was
    // prepared, then webHostAvailability(), and makes a view only when both say yes.
    const quint64 generation = ++m_canvas_generation;
    // Told inside the gone page's own signal, so the canvas is dropped on the next turn of the
    // event loop, never under it.
    auto on_gone = [this, generation](const QString& reason) {
        QTimer::singleShot(0, this, [this, generation, reason] {
            dropGoneCanvas(generation, reason);
        });
    };
    std::expected<std::unique_ptr<FlowWebCanvas>, FlowCanvasAvailability> canvas =
        FlowWebCanvas::create(*m_canvas_host, m_bridge.get(), m_view_host, std::move(on_gone));
    if (!canvas) {
        createCanvasNotice(canvas.error());
        return;
    }
    m_canvas = std::move(*canvas);
    // The page asks for the selection when it starts; the bridge answers with this one.
    m_bridge->pushSelect(selectedId());
    m_outline->setVisible(false);
    m_view_layout->addWidget(m_canvas->widget(), 1);
}

void FlowsPanel::createCanvasNotice(const FlowCanvasAvailability& why) {
    // A build without the web host has nothing to say: the outline is its view.
    if (why.user_reason.isEmpty()) {
        logInfo("Workflows: the outline is shown: {}", why.detail.toStdString());
        return;
    }
    logWarning("Workflows: the canvas is not shown: {}", why.detail.toStdString());
    auto* notice = new QLabel(why.user_reason, m_view_host);
    notice->setTextFormat(Qt::PlainText);
    notice->setWordWrap(true);
    auto* details = new QLabel(why.detail, m_view_host);
    details->setTextFormat(Qt::PlainText);
    details->setWordWrap(true);
    details->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details->setVisible(false);
    auto* toggle = createButton(tr("Details"), tr("Show why the canvas is not shown"), m_view_host);
    toggle->setCheckable(true);
    connect(toggle, &QPushButton::toggled, details, &QWidget::setVisible);
    auto* row = new QHBoxLayout();
    row->setSpacing(ui::kSpacingMedium);
    row->addWidget(notice, 1);
    row->addWidget(toggle);
    // Above the outline, which is already in the host.
    m_view_layout->insertLayout(0, row);
    m_view_layout->insertWidget(1, details);
}

void FlowsPanel::dropGoneCanvas(quint64 generation, const QString& reason) {
    if (m_canvas == nullptr || generation != m_canvas_generation) {
        return;
    }
    logWarning("Workflows: the canvas stopped and the outline is shown: {}", reason.toStdString());
    // A gone page loads nothing more, so the canvas is never reused: its sinks go, then its view
    // (IWebHostView). The bridge stays, with the selection and the run a new page reads.
    m_canvas.reset();
    m_outline->setVisible(true);
    showInView(selectedId());
    createCanvasGoneNotice(reason);
}

void FlowsPanel::createCanvasGoneNotice(const QString& reason) {
    auto* notice = new QWidget(m_view_host);
    auto* layout = new QVBoxLayout(notice);
    layout->setContentsMargins(ui::kMarginNone, ui::kMarginNone, ui::kMarginNone, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingMedium);
    auto* text = new QLabel(
        tr("The workflow canvas stopped, so the workflow is shown as an outline."), notice);
    text->setTextFormat(Qt::PlainText);
    text->setWordWrap(true);
    auto* show_canvas =
        createButton(tr("Show canvas"), tr("Show the workflow canvas again"), notice);
    // Queued: the press returns before the notice that holds the button goes.
    connect(show_canvas,
            &QPushButton::clicked,
            this,
            &FlowsPanel::showCanvasAgain,
            Qt::QueuedConnection);
    auto* row = new QHBoxLayout();
    row->setSpacing(ui::kSpacingMedium);
    row->addWidget(text, 1);
    row->addWidget(show_canvas);
    layout->addLayout(row);
    if (!reason.isEmpty()) {
        auto* details = new QLabel(reason, notice);
        details->setTextFormat(Qt::PlainText);
        details->setWordWrap(true);
        details->setTextInteractionFlags(Qt::TextSelectableByMouse);
        details->setVisible(false);
        auto* toggle = createButton(tr("Details"), tr("Show why the canvas stopped"), notice);
        toggle->setCheckable(true);
        connect(toggle, &QPushButton::toggled, details, &QWidget::setVisible);
        row->addWidget(toggle);
        layout->addWidget(details);
    }
    // Above the outline.
    m_view_layout->insertWidget(0, notice);
    m_canvas_gone_notice = notice;
}

void FlowsPanel::showCanvasAgain() {
    if (m_canvas != nullptr || m_canvas_gone_notice == nullptr) {
        return;
    }
    delete m_canvas_gone_notice;
    m_canvas_gone_notice = nullptr;
    createCanvas();
}

FlowsBridgeHooks FlowsPanel::bridgeHooks() {
    FlowsBridgeHooks hooks;
    hooks.delete_reason = [this](const QString& name) {
        return askDeleteReason(name);
    };
    hooks.save_reason = [this](const QString& name, const QStringList& removed) {
        return askSaveReason(name, removed);
    };
    hooks.import_flow = [this] {
        importWithDialog();
    };
    hooks.export_flow = [this](const QString& id) {
        exportWithDialog(id);
    };
    hooks.run_start = [this](const QString& id, flow::FlowRunMode mode, const QJsonObject& inputs) {
        return startRun(id, mode, inputs);
    };
    hooks.run_answer = [this](const QString& card, const QString& choice, const QString& text) {
        return answerRun(card, choice, text);
    };
    hooks.run_cancel = [this] {
        return cancelRun();
    };
    hooks.run_abandon = [this](const QString& reason) {
        return abandonRun(reason);
    };
    return hooks;
}

void FlowsPanel::createFooterActions() {
    m_new_button = createButton(tr("New workflow"), tr("Make a new workflow of your own"), this);
    m_import_button =
        createButton(tr("Import..."), tr("Review a .sakflow file and add its workflow"), this);
    m_export_button =
        createButton(tr("Export..."), tr("Save the selected workflow as a .sakflow file"), this);
    // One blue button on the page; the rest are the gray of Load and Save on the other pages.
    m_import_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_export_button->setStyleSheet(ui::kSecondaryButtonStyle);
    // In the Log footer row of the page that holds the panel (the AI panel's), through the
    // panel's chrome (owner, 2026-11-19), never put in a row by hand. Three library actions, none
    // the page's one primary step, so each is an Action, in the order added.
    PanelChrome* chrome = PanelChrome::of(this);
    chrome->addFooterWidget(m_new_button, FooterRole::Action);
    chrome->addFooterWidget(m_import_button, FooterRole::Action);
    chrome->addFooterWidget(m_export_button, FooterRole::Action);
}

QPushButton* FlowsPanel::createButton(const QString& text,
                                      const QString& description,
                                      QWidget* parent) {
    auto* button = new QPushButton(text, parent);
    button->setFixedHeight(kControlHeight);
    QString name = text;
    setAccessible(button, name.remove(QStringLiteral("...")), description);
    return button;
}

void FlowsPanel::connectButtons() {
    // Queued: each opens a dialog, and a press must return before one opens, so a screen reader
    // can read the dialog it opened.
    connect(
        m_new_button, &QPushButton::clicked, this, &FlowsPanel::onNewClicked, Qt::QueuedConnection);
    connect(m_import_button,
            &QPushButton::clicked,
            this,
            &FlowsPanel::onImportClicked,
            Qt::QueuedConnection);
    connect(m_export_button,
            &QPushButton::clicked,
            this,
            &FlowsPanel::onExportClicked,
            Qt::QueuedConnection);
    connect(m_duplicate_button,
            &QPushButton::clicked,
            this,
            &FlowsPanel::onDuplicateClicked,
            Qt::QueuedConnection);
    connect(m_delete_button,
            &QPushButton::clicked,
            this,
            &FlowsPanel::onDeleteClicked,
            Qt::QueuedConnection);
}

// ======================================================================
// The library and the selected workflow
// ======================================================================

QTreeWidgetItem* FlowsPanel::addGroup(const QString& title) {
    auto* group = new QTreeWidgetItem(m_tree);
    setNameCell(group, title);
    group->setFlags(Qt::ItemIsEnabled);
    group->setFirstColumnSpanned(true);
    group->setExpanded(true);
    return group;
}

void FlowsPanel::addRow(QTreeWidgetItem* group, const flow::FlowLibraryItem& item) {
    auto* row = new QTreeWidgetItem(group);
    setNameCell(row, item.name);
    row->setText(kCategoryColumn, item.group);
    row->setText(kCheckColumn, item.checkSummary());
    row->setData(kNameColumn, kIdRole, item.id);
    row->setToolTip(kCheckColumn, item.checkSummary());
}

void FlowsPanel::populateLibrary(const QString& select_id) {
    {
        const QSignalBlocker blocker(m_tree);
        m_tree->clear();
        QTreeWidgetItem* built_in = addGroup(tr("Built-in"));
        QTreeWidgetItem* mine = addGroup(tr("My workflows"));
        for (const flow::FlowLibraryItem& item : m_library->items()) {
            addRow(item.built_in ? built_in : mine, item);
        }
        if (mine->childCount() == 0) {
            auto* none = new QTreeWidgetItem(mine);
            setNameCell(none,
                        tr("None yet: duplicate a built-in workflow, or choose New workflow."));
            none->setFlags(Qt::ItemIsEnabled);
            none->setFirstColumnSpanned(true);
        }
    }
    selectWorkflow(select_id);
}

void FlowsPanel::selectWorkflow(const QString& id) {
    m_tree->clearSelection();
    for (int group = 0; !id.isEmpty() && group < m_tree->topLevelItemCount(); ++group) {
        const QTreeWidgetItem* parent = m_tree->topLevelItem(group);
        for (int child = 0; child < parent->childCount(); ++child) {
            if (parent->child(child)->data(kNameColumn, kIdRole).toString() == id) {
                m_tree->setCurrentItem(parent->child(child));
            }
        }
    }
    onSelectionChanged();
}

QString FlowsPanel::selectedId() const {
    const QList<QTreeWidgetItem*> selected = m_tree->selectedItems();
    return selected.isEmpty() ? QString() : selected.first()->data(kNameColumn, kIdRole).toString();
}

std::optional<flow::FlowLibraryItem> FlowsPanel::selectedItem() const {
    const QString id = selectedId();
    return id.isEmpty() ? std::nullopt : m_library->item(id);
}

void FlowsPanel::showInView(const QString& id) {
    if (m_canvas != nullptr) {
        m_bridge->pushSelect(id);
        return;
    }
    m_outline->showOutline(id.isEmpty() ? std::nullopt : m_library->outline(id));
}

void FlowsPanel::onSelectionChanged() {
    showInView(selectedId());
    updateActions();
    publishStatus();
}

void FlowsPanel::updateActions() {
    const std::optional<flow::FlowLibraryItem> item = selectedItem();
    const bool writable = m_library->canWrite();
    const QString no_store = tr("Your workflows cannot be saved: %1").arg(m_library->storeError());
    const QString select = tr("Select a workflow first");
    setAction(m_new_button, writable, tr("Make a new workflow of your own"), no_store);
    setAction(
        m_import_button, writable, tr("Review a .sakflow file and add its workflow"), no_store);
    setAction(m_export_button,
              item.has_value(),
              tr("Save the selected workflow as a .sakflow file"),
              select);
    setAction(m_duplicate_button,
              item.has_value() && writable,
              tr("Make an editable copy of the selected workflow"),
              writable ? select : no_store);
    QString no_delete = writable ? select : no_store;
    if (item && item->built_in) {
        no_delete = tr("A built-in workflow cannot be deleted; duplicate it to make your own copy");
    }
    setAction(m_delete_button,
              item.has_value() && !item->built_in && writable,
              tr("Move the selected workflow to the workflow trash"),
              no_delete);
}

// ======================================================================
// What the buttons do
// ======================================================================

void FlowsPanel::onNewClicked() {
    bool accepted = false;
    const QString name = QInputDialog::getText(
        this, tr("New workflow"), tr("Name"), QLineEdit::Normal, QString(), &accepted);
    if (accepted) {
        createWorkflow(name);
    }
}

void FlowsPanel::onImportClicked() {
    importWithDialog();
}

void FlowsPanel::importWithDialog() {
    const QString path =
        QFileDialog::getOpenFileName(this, tr("Import workflow"), {}, bundleFilter());
    if (path.isEmpty()) {
        return;
    }
    const std::optional<flow::FlowBundleReview> review = reviewImport(path);
    if (!review) {
        return;
    }
    const QString file_name = QFileInfo(path).fileName();
    FlowImportDialog dialog(
        *review,
        file_name,
        [this](const QString& id) { return m_library->importIdProblem(id); },
        m_library->freeId(review->flow_id),
        this);
    if (dialog.exec() == QDialog::Accepted) {
        commitImport(*review, dialog.chosenId(), file_name);
    }
}

void FlowsPanel::onExportClicked() {
    exportWithDialog(selectedId());
}

void FlowsPanel::exportWithDialog(const QString& id) {
    const std::optional<flow::FlowLibraryItem> item = id.isEmpty() ? std::nullopt
                                                                   : m_library->item(id);
    if (!item) {
        showError(tr("Select a workflow to export"));
        return;
    }
    // The dialog opens in the program's own export folder; the technician may still save
    // anywhere. A folder that cannot be made is reported, not swapped for another.
    const std::expected<QString, QString> folder = flow::FlowLibrary::exportFolder();
    if (!folder) {
        showError(tr("\"%1\" was not exported: %2").arg(item->name, folder.error()));
        return;
    }
    const QString suggested =
        QDir(*folder).filePath(item->id + QLatin1String(flow::FlowLibrary::kBundleSuffix));
    const QString path = QFileDialog::getSaveFileName(
        this, tr("Export workflow"), QDir::toNativeSeparators(suggested), bundleFilter());
    if (!path.isEmpty()) {
        exportTo(*item, path);
    }
}

void FlowsPanel::onDuplicateClicked() {
    duplicateSelected();
}

void FlowsPanel::onDeleteClicked() {
    const std::optional<flow::FlowLibraryItem> item = selectedItem();
    if (!item) {
        showError(tr("Select one of your workflows to delete it"));
        return;
    }
    if (const std::optional<QString> reason = askDeleteReason(item->name)) {
        removeSelected(*reason);
    }
}

std::optional<QString> FlowsPanel::askDeleteReason(const QString& name) {
    bool accepted = false;
    QString reason = QInputDialog::getText(
        this,
        tr("Delete workflow"),
        tr("\"%1\" goes to the workflow trash. Why is it being deleted?").arg(name),
        QLineEdit::Normal,
        QString(),
        &accepted);
    if (!accepted) {
        return std::nullopt;
    }
    return reason;
}

std::optional<QString> FlowsPanel::askSaveReason(const QString& name, const QStringList& removed) {
    bool accepted = false;
    QString reason =
        QInputDialog::getText(this,
                              tr("Save workflow"),
                              tr("This save of \"%1\" removes: %2. Why are they being removed?")
                                  .arg(name, removed.join(QStringLiteral(", "))),
                              QLineEdit::Normal,
                              QString(),
                              &accepted);
    if (!accepted) {
        return std::nullopt;
    }
    return reason;
}

bool FlowsPanel::createWorkflow(const QString& name) {
    const std::expected<QString, QString> created = m_library->createBlank(name);
    if (!created) {
        showError(tr("The workflow was not created: %1").arg(created.error()));
        return false;
    }
    populateLibrary(*created);
    reportDone(tr("Created the workflow \"%1\"").arg(name.simplified()));
    return true;
}

bool FlowsPanel::duplicateSelected() {
    const std::optional<flow::FlowLibraryItem> item = selectedItem();
    if (!item) {
        showError(tr("Select a workflow to duplicate"));
        return false;
    }
    const std::expected<QString, QString> copy = m_library->duplicate(item->id);
    if (!copy) {
        showError(tr("\"%1\" was not duplicated: %2").arg(item->name, copy.error()));
        return false;
    }
    populateLibrary(*copy);
    const std::optional<flow::FlowLibraryItem> made = m_library->item(*copy);
    reportDone(tr("Duplicated \"%1\" as %2").arg(item->name, made ? made->name : *copy));
    return true;
}

bool FlowsPanel::removeSelected(const QString& reason) {
    const std::optional<flow::FlowLibraryItem> item = selectedItem();
    if (!item) {
        showError(tr("Select one of your workflows to delete it"));
        return false;
    }
    const std::expected<void, QString> removed = m_library->remove(item->id, reason);
    if (!removed) {
        showError(tr("\"%1\" was not deleted: %2").arg(item->name, removed.error()));
        return false;
    }
    populateLibrary({});
    reportDone(tr("Moved \"%1\" to the workflow trash").arg(item->name));
    return true;
}

std::optional<flow::FlowBundleReview> FlowsPanel::reviewImport(const QString& path) {
    std::expected<flow::FlowBundleReview, QString> review = m_library->previewImportFile(path);
    if (!review) {
        showError(
            tr("%1 cannot be imported: %2").arg(QDir::toNativeSeparators(path), review.error()));
        return std::nullopt;
    }
    return std::move(*review);
}

bool FlowsPanel::commitImport(const flow::FlowBundleReview& review,
                              const QString& new_id,
                              const QString& file_name) {
    const std::expected<void, QString> committed =
        m_library->commitImport(review, new_id, file_name);
    if (!committed) {
        showError(tr("\"%1\" was not imported: %2").arg(review.flow_name, committed.error()));
        populateLibrary(selectedId());
        return false;
    }
    populateLibrary(new_id);
    reportDone(tr("Imported \"%1\" from %2").arg(review.flow_name, file_name));
    return true;
}

bool FlowsPanel::exportSelectedTo(const QString& path) {
    const std::optional<flow::FlowLibraryItem> item = selectedItem();
    if (!item) {
        showError(tr("Select a workflow to export"));
        return false;
    }
    return exportTo(*item, path);
}

bool FlowsPanel::exportTo(const flow::FlowLibraryItem& item, const QString& path) {
    const std::expected<void, QString> exported = m_library->exportToFile(item.id, path);
    if (!exported) {
        showError(tr("\"%1\" was not exported: %2").arg(item.name, exported.error()));
        return false;
    }
    reportDone(tr("Exported \"%1\" to %2").arg(item.name, QDir::toNativeSeparators(path)));
    return true;
}

// ======================================================================
// Reporting
// ======================================================================

QString FlowsPanel::statusSummary() const {
    const qsizetype count = m_library->items().size();
    QString summary = count == 1 ? tr("1 workflow") : tr("%1 workflows").arg(count);
    const qsizetype problems = m_library->loadProblems().size();
    if (problems > 0) {
        summary += problems == 1 ? tr("; 1 file could not be read (see the log)")
                                 : tr("; %1 files could not be read (see the log)").arg(problems);
    }
    return summary;
}

void FlowsPanel::changeEvent(QEvent* event) {
    QWidget::changeEvent(event);
    // ui::warningPanelStyle() resolves its colors for the theme it is called in: set it again
    // when the theme changes the palette, or the dark theme keeps the light theme's pink box.
    if (event->type() == QEvent::PaletteChange && m_error != nullptr) {
        const QString style = ui::warningPanelStyle();
        if (m_error->styleSheet() != style) {
            m_error->setStyleSheet(style);
        }
    }
    // The canvas colors a finding's severity with the status bar's tones, which change with the
    // theme.
    if (event->type() == QEvent::PaletteChange && m_bridge != nullptr) {
        m_bridge->pushStatusTones(canvasStatusTones());
    }
}

void FlowsPanel::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!m_canvas_requested) {
        m_canvas_requested = true;
        // Queued behind the first paint: the outline is on screen before the web host is asked
        // (and its DLL, with Qt WebEngine, loaded).
        QTimer::singleShot(0, this, &FlowsPanel::createCanvas);
    }
    if (!m_problems_logged) {
        m_problems_logged = true;
        for (const QString& problem : m_library->loadProblems()) {
            Q_EMIT logOutput(tr("Not loaded: %1").arg(problem));
        }
        // What the first open did with the old engine's workflows, once, beside the problems.
        for (const QString& note : m_library->legacyConversion().notes()) {
            Q_EMIT logOutput(note);
        }
    }
}

void FlowsPanel::publishStatus() {
    PanelChrome* chrome = PanelChrome::of(this);
    const QStringList problems = m_library->loadProblems();
    const QString count_tip = problems.join(u'\n');
    const StatusTone count_tone = problems.isEmpty() ? StatusTone::Normal : StatusTone::Warning;
    publishCheck();
    // An error has the primary, which a narrow bar shortens last, until an action succeeds; the
    // count then has it back and the success stands beside it.
    if (m_outcome_failed) {
        chrome->setPrimary(m_outcome, QString(), StatusTone::Error);
        chrome->setSecondary(kCountStatusKey.toString(), statusSummary(), count_tip, count_tone);
        chrome->setSecondary(kResultStatusKey.toString(), QString());
        publishRunStatus();
        return;
    }
    chrome->setPrimary(statusSummary(), count_tip, count_tone);
    chrome->setSecondary(kCountStatusKey.toString(), QString());
    chrome->setSecondary(kResultStatusKey.toString(), m_outcome, QString(), StatusTone::Success);
    publishRunStatus();
}

void FlowsPanel::publishCheck() {
    PanelChrome* chrome = PanelChrome::of(this);
    const std::optional<flow::FlowLibraryItem> item = selectedItem();
    if (!item) {
        chrome->setSecondary(kCheckStatusKey.toString(), QString());
        return;
    }
    StatusTone tone = StatusTone::Success;
    if (item->lint_errors > 0) {
        tone = StatusTone::Error;
    } else if (item->lint_warnings > 0) {
        tone = StatusTone::Warning;
    }
    chrome->setSecondary(
        kCheckStatusKey.toString(),
        tr("Check: %1").arg(item->checkSummary()),
        tr("What the check found in \"%1\" and in every part it uses").arg(item->name),
        tone);
}

void FlowsPanel::reportDone(const QString& message) {
    clearError();
    logInfo("Workflows: {}", message.toStdString());
    Q_EMIT logOutput(message);
    m_outcome = message;
    m_outcome_failed = false;
    publishStatus();
}

QString FlowsPanel::standingError() const {
    if (m_library->canWrite()) {
        return {};
    }
    return tr("Your own workflows cannot be shown or saved: %1").arg(m_library->storeError());
}

void FlowsPanel::showError(const QString& message) {
    logWarning("Workflows: {}", message.toStdString());
    Q_EMIT logOutput(message);
    // In the status bar, in the error color (sak::StatusTone), not in a row of the panel's own.
    m_outcome = message;
    m_outcome_failed = true;
    publishStatus();
}

void FlowsPanel::clearError() {
    const QString standing = standingError();
    m_error->setText(standing);
    m_error->setVisible(!standing.isEmpty());
}

// ======================================================================
// The running program's tab
// ======================================================================

std::unique_ptr<FlowsPanel> createAppFlowsPanel(QuickActionController& quick_actions,
                                                QWidget* parent) {
    return std::make_unique<FlowsPanel>(
        flow::FlowLibrary::openInDataFolder(flow::appFlowLintContext(quick_actions)), parent);
}

}  // namespace sak
