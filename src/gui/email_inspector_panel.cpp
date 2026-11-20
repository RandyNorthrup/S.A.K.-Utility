// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file email_inspector_panel.cpp
/// @brief UI construction and signal/slot handlers for the Email Tools

#include "sak/email_inspector_panel.h"

#include "sak/email_attachment_saver.h"
#include "sak/email_attachments_browser_dialog.h"
#include "sak/email_calendar_dialog.h"
#include "sak/email_constants.h"
#include "sak/email_contacts_dialog.h"
#include "sak/email_file_scanner_dialog.h"
#include "sak/email_folder_selection.h"
#include "sak/email_preview_content.h"
#include "sak/email_preview_pane.h"
#include "sak/email_remote_image_fetch.h"
#include "sak/email_safe_text_browser.h"
#include "sak/email_view_ids.h"
#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/logger.h"
#include "sak/message_box_helpers.h"
#include "sak/panel_chrome.h"
#include "sak/pst_recurrence.h"
#include "sak/ribbon_tool_button.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"
#include "sak/web_host_policy.h"
#include "sak/widget_helpers.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDateEdit>
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QImageReader>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStorageInfo>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <functional>
#include <utility>

namespace sak {

namespace {

// EmailSearchCriteria::folder_scope_id: search the whole store.
constexpr uint64_t kSearchAllFolders = 0;


constexpr int kEmailHeaderCheckRadiusPx = ui::kCssRadiusSmallPx;
constexpr int kEmailHeaderCheckTickPenWidth = ui::kCssBorderWidthAccentPx;
constexpr int kEmailHeaderCheckTickX0 = 3;
constexpr int kEmailHeaderCheckTickY0 = 8;
constexpr int kEmailHeaderCheckTickX1 = 6;
constexpr int kEmailHeaderCheckTickY1 = 11;
constexpr int kEmailHeaderCheckTickX2 = 13;
constexpr int kEmailHeaderCheckTickY2 = 4;
constexpr int kEmailHeaderCheckDashX0 = 4;
constexpr int kEmailHeaderCheckDashY = 8;
constexpr int kEmailHeaderCheckDashX1 = 12;
constexpr int kEmailSelectHeaderColumn = 0;
constexpr double kRibbonPrimaryHoverAlpha = ui::kHoverAlphaSubtle;
constexpr double kRibbonPrimaryHoverBorderAlpha = 0.25;
constexpr double kRibbonPrimaryPressedAlpha = ui::kPressedAlphaSubtle;
constexpr double kRibbonPrimaryPressedBorderAlpha = 0.40;
constexpr int kPropertiesTableColumnCount = 2;
constexpr int kAttachmentTableColumnFilename = 0;
constexpr int kAttachmentTableColumnSize = 1;
constexpr int kAttachmentTableColumnMimeType = 2;
constexpr int kAttachmentTableColumnContentId = 3;
constexpr int kAttachmentTableColumnCount = 4;
constexpr int kPropertiesDetailTabIndex = 2;
constexpr int kFolderSortSentItems = 2;
constexpr int kFolderSortDeletedItems = 3;
constexpr int kFolderSortArchive = 4;
constexpr int kFolderSortJunkEmail = 5;
constexpr int kFolderSortOutbox = 6;
constexpr int kFolderSortUserFolder = 10;
constexpr int kDefaultNoteColorIndex = 3;

class EmailSelectHeaderView : public QHeaderView {
public:
    explicit EmailSelectHeaderView(QWidget* parent = nullptr)
        : QHeaderView(Qt::Horizontal, parent) {
        setSectionsClickable(true);
    }

    void setTriState(Qt::CheckState state) {
        if (m_state == state) {
            return;
        }
        m_state = state;
        viewport()->update();
    }

    void setToggleHandler(std::function<void(bool)> handler) {
        m_toggle_handler = std::move(handler);
    }

protected:
    void paintSection(QPainter* painter, const QRect& rect, int logical_index) const override {
        Q_ASSERT(painter != nullptr);
        QHeaderView::paintSection(painter, rect, logical_index);
        if (logical_index != kEmailSelectHeaderColumn) {
            return;
        }

        constexpr int kSide = ui::kUiIconSmall;
        const int cx = rect.x() + ((rect.width() - kSide) / 2);
        const int cy = rect.y() + ((rect.height() - kSide) / 2);
        const QRect check_rect(cx, cy, kSide, kSide);

        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        if (m_state == Qt::Unchecked) {
            painter->setBrush(ui::themedColor(ui::kColorBgSurface));
            painter->setPen(
                QPen(ui::themedColor(ui::kColorBorderMuted), ui::kCssBorderWidthDefaultPx));
            painter->drawRoundedRect(check_rect,
                                     kEmailHeaderCheckRadiusPx,
                                     kEmailHeaderCheckRadiusPx);
        } else {
            painter->setBrush(QColor(QString::fromLatin1(ui::kColorPrimary)));
            painter->setPen(QPen(QColor(QString::fromLatin1(ui::kColorPrimaryDark)),
                                 ui::kCssBorderWidthDefaultPx));
            painter->drawRoundedRect(check_rect,
                                     kEmailHeaderCheckRadiusPx,
                                     kEmailHeaderCheckRadiusPx);
            painter->setPen(QPen(Qt::white,
                                 kEmailHeaderCheckTickPenWidth,
                                 Qt::SolidLine,
                                 Qt::RoundCap,
                                 Qt::RoundJoin));
            painter->setBrush(Qt::NoBrush);
            if (m_state == Qt::Checked) {
                QPainterPath tick;
                tick.moveTo(cx + kEmailHeaderCheckTickX0, cy + kEmailHeaderCheckTickY0);
                tick.lineTo(cx + kEmailHeaderCheckTickX1, cy + kEmailHeaderCheckTickY1);
                tick.lineTo(cx + kEmailHeaderCheckTickX2, cy + kEmailHeaderCheckTickY2);
                painter->drawPath(tick);
            } else {
                painter->drawLine(cx + kEmailHeaderCheckDashX0,
                                  cy + kEmailHeaderCheckDashY,
                                  cx + kEmailHeaderCheckDashX1,
                                  cy + kEmailHeaderCheckDashY);
            }
        }
        painter->restore();
    }

    void mousePressEvent(QMouseEvent* event) override {
        Q_ASSERT(event != nullptr);
        if (logicalIndexAt(event->pos()) == kEmailSelectHeaderColumn) {
            const bool should_check_all = (m_state != Qt::Checked);
            m_state = should_check_all ? Qt::Checked : Qt::Unchecked;
            viewport()->update();
            if (m_toggle_handler) {
                m_toggle_handler(should_check_all);
            }
            event->accept();
            return;
        }
        QHeaderView::mousePressEvent(event);
    }

private:
    Qt::CheckState m_state{Qt::Unchecked};
    std::function<void(bool)> m_toggle_handler;
};

QTableWidgetItem* makeEmailSelectItem(uint64_t item_id, const QString& tooltip) {
    auto* select_cell = new QTableWidgetItem();
    select_cell->setFlags((select_cell->flags() | Qt::ItemIsUserCheckable | Qt::ItemIsEnabled) &
                          ~Qt::ItemIsEditable);
    select_cell->setCheckState(Qt::Unchecked);
    select_cell->setTextAlignment(Qt::AlignCenter);
    select_cell->setToolTip(tooltip);
    select_cell->setData(Qt::UserRole, QVariant::fromValue(item_id));
    return select_cell;
}

}  // namespace

// ============================================================================
// Construction / Destruction
// ============================================================================

EmailInspectorPanel::EmailInspectorPanel(QWidget* parent)
    : QWidget(parent), m_controller(std::make_unique<EmailInspectorController>(this)) {
    setupRedrawTimer();
    setupUi();
    connectController();
}

void EmailInspectorPanel::setupRedrawTimer() {
    constexpr int kRedrawDebounceMs = 50;
    m_redraw_timer = new QTimer(this);
    m_redraw_timer->setSingleShot(true);
    m_redraw_timer->setInterval(kRedrawDebounceMs);
    connect(m_redraw_timer, &QTimer::timeout, this, [this] {
        if (!m_dialog_active) {
            displayItemDetail(m_current_detail);
        }
    });
}

EmailInspectorPanel::~EmailInspectorPanel() {
    m_controller->cancelOperation();
}

// ============================================================================
// UI Construction
// ============================================================================

void EmailInspectorPanel::setupUi() {
    Q_ASSERT(layout() == nullptr);
    auto* root_layout = new QVBoxLayout(this);
    root_layout->setContentsMargins(
        ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium, ui::kMarginMedium);
    root_layout->setSpacing(ui::kSpacingSmall);

    // No header of its own: Email Tools' header above the sub-tabs names this one.

    // Ribbon toolbar
    root_layout->addWidget(createRibbon());
    root_layout->addWidget(createSearchFilterRow());

    // Main splitter: folder tree | content area
    m_main_splitter = new QSplitter(Qt::Horizontal, this);
    m_main_splitter->setChildrenCollapsible(false);
    m_main_splitter->addWidget(createFolderTreePanel());
    m_main_splitter->addWidget(createContentArea());
    m_main_splitter->setSizes({email::kFolderTreeDefaultWidth, email::kContentPaneDefaultWidth});
    root_layout->addWidget(m_main_splitter, 1);

    // No status row of its own: the status and the item count are the panel's status in the main
    // window's status bar, whose progress bar shows the running operation (progressUpdate).
    addFooterControls();
}

void EmailInspectorPanel::addFooterControls() {
    PanelChrome* chrome = PanelChrome::of(this);

    // Preview options, check boxes in the Email page's Log footer row.
    m_images_check = new QCheckBox(tr("Images"), this);
    m_images_check->setAccessibleName(tr("Images"));
    m_images_check->setToolTip(
        tr("Load images and remote content in the preview (off by default for security)"));
    connect(m_images_check, &QCheckBox::toggled, this, [this](bool on) {
        m_show_images = on;
        if (on && !m_current_detail.body_html.isEmpty()) {
            fetchRemoteImages(m_current_detail.body_html);
        }
        displayItemDetail(m_current_detail);
    });
    m_html_check = new QCheckBox(tr("HTML"), this);
    m_html_check->setAccessibleName(tr("HTML"));
    m_html_check->setToolTip(tr("Render HTML body (off shows plain text)"));
    m_html_check->setChecked(true);
    connect(m_html_check, &QCheckBox::toggled, this, [this](bool on) {
        m_show_html = on;
        displayItemDetail(m_current_detail);
    });
    chrome->addFooterWidget(m_images_check, FooterRole::Option);
    chrome->addFooterWidget(m_html_check, FooterRole::Option);

    m_export_emails_button = new QPushButton(tr("Save Selected Email"), this);
    m_export_emails_button->setEnabled(false);
    m_export_emails_button->setAccessibleName(QStringLiteral("Save Selected Email"));
    m_export_emails_button->setToolTip(tr("Save checked emails as HTML, text, EML, or PDF"));
    m_export_emails_button->setStyleSheet(ui::kPrimaryButtonStyle);
    connect(m_export_emails_button,
            &QPushButton::clicked,
            this,
            &EmailInspectorPanel::onExportClicked,
            Qt::QueuedConnection);
    chrome->addFooterWidget(m_export_emails_button, FooterRole::Primary);

    // Stop control for the in-flight operation. Starts hidden+disabled and is driven purely
    // through setOperationRunning, the single operation-lifecycle chokepoint, so it is never
    // stranded enabled after an op ends.
    m_cancel_operation_button = new QPushButton(tr("Stop"), this);
    m_cancel_operation_button->setEnabled(false);
    m_cancel_operation_button->setVisible(false);
    m_cancel_operation_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_cancel_operation_button->setAccessibleName(tr("Stop Email Operation"));
    m_cancel_operation_button->setToolTip(tr("Stop the running email operation"));
    connect(m_cancel_operation_button,
            &QAbstractButton::clicked,
            m_controller.get(),
            &EmailInspectorController::cancelOperation);
    chrome->addFooterWidget(m_cancel_operation_button, FooterRole::Cancel);
}

// ============================================================================
// Ribbon Toolbar
// ============================================================================

namespace {

/// The ribbon's icons on the icon scale (docs/UI_STANDARD.md section 7: ribbon 24 or 32); 28 was
/// off it (L14b icon-size gate).
constexpr int kRibbonIconSize = 24;
constexpr int kRibbonButtonWidth = 64;
constexpr int kRibbonButtonHeight = 56;

QString ribbonStyle() {
    return QString::fromLatin1(ui::kEmailRibbonStyle)
        .arg(ui::cssColor(ui::kColorBgSurface),
             ui::cssColor(ui::kColorBgPageHover),
             QString::number(ui::kCssBorderWidthDefaultPx),
             ui::cssColor(ui::kColorBorderDefault),
             QString::number(ui::kCssRadiusLargePx));
}

QString ribbonButtonStyle() {
    return QString::fromLatin1(ui::kEmailRibbonButtonStyle)
        .arg(ui::kCssBorderWidthDefaultPx)
        .arg(ui::kCssRadiusMediumPx)
        .arg(ui::kCssPaddingSmallPx)
        .arg(ui::kCssPaddingTinyPx)
        .arg(ui::kFontSizeNote)
        .arg(ui::kFontWeightMedium)
        .arg(ui::cssColor(ui::kColorTextBody),
             ui::colorWithAlpha(ui::kColorPrimary, kRibbonPrimaryHoverAlpha),
             ui::colorWithAlpha(ui::kColorPrimary, kRibbonPrimaryHoverBorderAlpha),
             ui::colorWithAlpha(ui::kColorPrimary, kRibbonPrimaryPressedAlpha),
             ui::colorWithAlpha(ui::kColorPrimary, kRibbonPrimaryPressedBorderAlpha),
             ui::cssColor(ui::kColorTextDisabled));
}

QString ribbonSeparatorStyle() {
    return QString::fromLatin1(ui::kEmailRibbonSeparatorStyle)
        .arg(ui::cssColor(ui::kColorBorderDefault))
        .arg(ui::kSpacingSmall);
}

QToolButton* makeRibbonButton(const QString& text,
                              const QString& icon_path,
                              const QString& tooltip,
                              QWidget* parent) {
    auto* button = new ui::RibbonToolButton(parent, QSize(kRibbonButtonWidth, kRibbonButtonHeight));
    button->setText(text);
    button->setIcon(QIcon(icon_path));
    button->setIconSize(QSize(kRibbonIconSize, kRibbonIconSize));
    button->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
    button->setToolTip(tooltip);
    button->setAccessibleName(text);
    button->setStyleSheet(ribbonButtonStyle());
    return button;
}

QFrame* makeRibbonSeparator(QWidget* parent) {
    auto* sep = new QFrame(parent);
    sep->setFrameShape(QFrame::VLine);
    sep->setFixedWidth(ui::kUiSeparatorWidth);
    sep->setStyleSheet(ribbonSeparatorStyle());
    return sep;
}

}  // anonymous namespace

void EmailInspectorPanel::addRibbonFileGroup(QHBoxLayout* layout, QWidget* ribbon) {
    m_scan_files_button = makeRibbonButton(tr("Scan"),
                                           QStringLiteral(":/icons/icons/icons8-radar.svg"),
                                           tr("Scan common locations for email data files"),
                                           ribbon);
    connect(m_scan_files_button,
            &QToolButton::clicked,
            this,
            &EmailInspectorPanel::onScanForFilesClicked,
            Qt::QueuedConnection);
    layout->addWidget(m_scan_files_button);

    m_open_button = makeRibbonButton(tr("Open"),
                                     QStringLiteral(":/icons/icons/icons8-opened-folder.svg"),
                                     tr("Open a PST, OST, NST, or MBOX file"),
                                     ribbon);
    connect(m_open_button,
            &QToolButton::clicked,
            this,
            &EmailInspectorPanel::onOpenFileClicked,
            Qt::QueuedConnection);
    layout->addWidget(m_open_button);

    m_close_button = makeRibbonButton(tr("Close"),
                                      QStringLiteral(":/icons/icons/icons8-close-window.svg"),
                                      tr("Close the current file"),
                                      ribbon);
    m_close_button->setEnabled(false);
    connect(m_close_button, &QToolButton::clicked, this, &EmailInspectorPanel::onCloseFileClicked);
    layout->addWidget(m_close_button);

    layout->addWidget(makeRibbonSeparator(ribbon));
}

void EmailInspectorPanel::addRibbonSearchGroup(QHBoxLayout* layout, QWidget* ribbon) {
    m_search_edit = new QLineEdit(ribbon);
    m_search_edit->setPlaceholderText(tr("Search emails..."));
    m_search_edit->setMinimumWidth(ui::kUiSearchMinWidth);
    m_search_edit->setMaximumWidth(ui::kUiSearchMaxWidth);
    m_search_edit->setEnabled(false);
    m_search_edit->setStyleSheet(ui::emailInspectorSearchStyle());
    m_search_edit->setAccessibleName(QStringLiteral("Email Search"));
    layout->addWidget(m_search_edit);

    m_search_button = new QPushButton(ribbon);
    m_search_button->setIcon(QIcon(QStringLiteral(":/icons/icons/icons8-search.svg")));
    // A button's icon (docs/UI_STANDARD.md section 7), not the ribbon's: 22 px was off the scale.
    m_search_button->setIconSize(QSize(ui::kUiIconSmall, ui::kUiIconSmall));
    m_search_button->setFixedSize(ui::kUiButtonHeightDialog, ui::kUiButtonHeightDialog);
    m_search_button->setEnabled(false);
    m_search_button->setToolTip(tr("Search"));
    m_search_button->setStyleSheet(ui::transparentHoverButtonStyle(ui::kColorBgInfoPanel));
    m_search_button->setAccessibleName(QStringLiteral("Search Emails"));
    connect(m_search_button, &QPushButton::clicked, this, &EmailInspectorPanel::onSearchClicked);
    connect(m_search_edit, &QLineEdit::returnPressed, this, &EmailInspectorPanel::onSearchClicked);
    layout->addWidget(m_search_button);

    m_filter_button = new QPushButton(tr("Filters"), ribbon);
    m_filter_button->setCheckable(true);
    m_filter_button->setEnabled(false);
    m_filter_button->setToolTip(tr("Narrow a search by date, attachment, or type of item"));
    m_filter_button->setAccessibleName(QStringLiteral("Email Search Filters"));
    m_filter_button->setStyleSheet(ui::kSecondaryButtonStyle);
    layout->addWidget(m_filter_button);

    layout->addWidget(makeRibbonSeparator(ribbon));
}

QWidget* EmailInspectorPanel::createSearchFilterRow() {
    m_filter_row = new QWidget(this);
    auto* layout = new QHBoxLayout(m_filter_row);
    layout->setContentsMargins(
        ui::kMarginSmall, ui::kMarginNone, ui::kMarginSmall, ui::kMarginNone);
    layout->setSpacing(ui::kSpacingSmall);

    const auto add_date = [this,
                           layout](const QString& label, QCheckBox*& check, QDateEdit*& edit) {
        check = new QCheckBox(label, m_filter_row);
        check->setAccessibleName(tr("Search %1 date").arg(label));
        edit = new QDateEdit(QDate::currentDate(), m_filter_row);
        edit->setCalendarPopup(true);
        edit->setEnabled(false);
        edit->setAccessibleName(tr("Search %1 date value").arg(label));
        connect(check, &QCheckBox::toggled, edit, &QDateEdit::setEnabled);
        connect(check, &QCheckBox::toggled, this, [this] { updateFilterButton(); });
        layout->addWidget(check);
        layout->addWidget(edit);
    };
    add_date(tr("From"), m_filter_from_check, m_filter_from_date);
    add_date(tr("To"), m_filter_to_check, m_filter_to_date);

    m_filter_attachment_check = new QCheckBox(tr("Has attachment"), m_filter_row);
    m_filter_attachment_check->setAccessibleName(tr("Has attachment"));
    connect(m_filter_attachment_check, &QCheckBox::toggled, this, [this] { updateFilterButton(); });
    layout->addWidget(m_filter_attachment_check);

    m_filter_type_combo = new QComboBox(m_filter_row);
    m_filter_type_combo->setAccessibleName(tr("Search item type"));
    struct TypeChoice {
        QString label;
        sak::EmailItemType type{};
    };
    const QVector<TypeChoice> types{
        {.label = tr("Any type"), .type = sak::EmailItemType::Unknown},
        {.label = tr("Email"), .type = sak::EmailItemType::Email},
        {.label = tr("Calendar"), .type = sak::EmailItemType::Calendar},
        {.label = tr("Contact"), .type = sak::EmailItemType::Contact},
        {.label = tr("Task"), .type = sak::EmailItemType::Task},
        {.label = tr("Note"), .type = sak::EmailItemType::StickyNote},
        {
            .label = tr("Journal"),
            .type = sak::EmailItemType::JournalEntry,
        },
    };
    for (const TypeChoice& choice : types) {
        m_filter_type_combo->addItem(choice.label, static_cast<int>(choice.type));
    }
    connect(m_filter_type_combo, &QComboBox::currentIndexChanged, this, [this] {
        updateFilterButton();
    });
    layout->addWidget(m_filter_type_combo);

    m_filter_mbox_note = new QLabel(tr("An MBOX holds only email."), m_filter_row);
    m_filter_mbox_note->setStyleSheet(sak::ui::textColorStyle(sak::ui::kColorTextMuted));
    m_filter_mbox_note->setVisible(false);
    layout->addWidget(m_filter_mbox_note);

    m_filter_clear_button = new QPushButton(tr("Clear"), m_filter_row);
    m_filter_clear_button->setAccessibleName(tr("Clear search filters"));
    m_filter_clear_button->setStyleSheet(ui::kSecondaryButtonStyle);
    connect(m_filter_clear_button, &QPushButton::clicked, this, [this] { clearSearchFilters(); });
    layout->addWidget(m_filter_clear_button);
    layout->addStretch();

    m_filter_row->setVisible(false);
    connect(m_filter_button, &QPushButton::toggled, m_filter_row, &QWidget::setVisible);
    return m_filter_row;
}

void EmailInspectorPanel::addRibbonActionsGroup(QHBoxLayout* layout, QWidget* ribbon) {
    m_attachments_button = makeRibbonButton(tr("Attachments"),
                                            QStringLiteral(":/icons/icons/icons8-attachment.svg"),
                                            tr("Browse all attachments in this mailbox"),
                                            ribbon);
    // The detail pane's Attachments tab has that name; a screen reader could not tell them apart.
    m_attachments_button->setAccessibleName(QStringLiteral("Browse Attachments"));
    m_attachments_button->setEnabled(false);
    connect(m_attachments_button,
            &QToolButton::clicked,
            this,
            &EmailInspectorPanel::onExportAttachmentsClicked,
            Qt::QueuedConnection);
    layout->addWidget(m_attachments_button);

    layout->addWidget(makeRibbonSeparator(ribbon));
}

void EmailInspectorPanel::addRibbonPeopleGroup(QHBoxLayout* layout, QWidget* ribbon) {
    m_contacts_button = makeRibbonButton(tr("Contacts"),
                                         QStringLiteral(":/icons/icons/icons8-address-book.svg"),
                                         tr("Open the address book to view and export contacts"),
                                         ribbon);
    m_contacts_button->setEnabled(false);
    connect(m_contacts_button,
            &QToolButton::clicked,
            this,
            &EmailInspectorPanel::onContactsClicked,
            Qt::QueuedConnection);
    layout->addWidget(m_contacts_button);

    m_calendar_button = makeRibbonButton(tr("Calendar"),
                                         QStringLiteral(":/icons/icons/icons8-calendar.svg"),
                                         tr("Open calendar viewer to view and export events"),
                                         ribbon);
    m_calendar_button->setEnabled(false);
    connect(m_calendar_button,
            &QToolButton::clicked,
            this,
            &EmailInspectorPanel::onCalendarClicked,
            Qt::QueuedConnection);
    layout->addWidget(m_calendar_button);
}

QWidget* EmailInspectorPanel::createRibbon() {
    auto* ribbon = new QWidget(this);
    ribbon->setObjectName(QStringLiteral("ribbonBar"));
    ribbon->setStyleSheet(ribbonStyle());
    auto* layout = new QHBoxLayout(ribbon);
    layout->setContentsMargins(
        ui::kMarginSmall, ui::kMarginTight, ui::kMarginSmall, ui::kMarginTight);
    // Dense groups, 6 px apart (L14b): Scan/Open/Close, Search/Filters, Contacts/Calendar.
    layout->setSpacing(ui::kSpacingSmall);

    addRibbonFileGroup(layout, ribbon);
    addRibbonSearchGroup(layout, ribbon);
    addRibbonActionsGroup(layout, ribbon);
    addRibbonPeopleGroup(layout, ribbon);
    layout->addStretch();
    return ribbon;
}

QWidget* EmailInspectorPanel::createFolderTreePanel() {
    auto* group = new QGroupBox(tr("Folders"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        ui::kMarginTight, ui::kMarginMedium, ui::kMarginTight, ui::kMarginTight);
    layout->setSpacing(ui::kSpacingSmall);
    group->setMinimumWidth(email::kFolderTreeMinWidth);

    m_folder_tree = new QTreeWidget(group);
    m_folder_tree->setHeaderHidden(true);
    m_folder_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_folder_tree->setAccessibleName(QStringLiteral("Email Folder Tree"));
    connect(m_folder_tree,
            &QTreeWidget::itemClicked,
            this,
            &EmailInspectorPanel::onFolderTreeItemClicked);
    connect(m_folder_tree,
            &QTreeWidget::customContextMenuRequested,
            this,
            &EmailInspectorPanel::onFolderTreeContextMenu);
    layout->addWidget(m_folder_tree, 1);
    // Designed empty state before any mail store is opened (self-managed, parented to the tree).
    new ui::ViewEmptyState(m_folder_tree, tr("Open a PST/OST/NST/MBOX file to browse folders"));

    return group;
}

QWidget* EmailInspectorPanel::createContentArea() {
    // Horizontal splitter: item list on left, preview on right
    m_content_splitter = new QSplitter(Qt::Horizontal, this);
    m_content_splitter->setChildrenCollapsible(false);
    m_content_splitter->addWidget(createItemListPanel());
    m_content_splitter->addWidget(createDetailPanel());
    m_content_splitter->setSizes({email::kItemListDefaultWidth, email::kPreviewPaneDefaultWidth});
    m_content_splitter->setStretchFactor(0, 0);
    m_content_splitter->setStretchFactor(1, 1);
    return m_content_splitter;
}

QVBoxLayout* EmailInspectorPanel::createItemPagingRow(QWidget* group) {
    // The item count is a status secondary (showItemCount), not a label over the list: its text
    // set the Items pane's narrowest width there (UI review F46).
    m_page_size_combo = new QComboBox(group);
    m_page_size_combo->addItems(
        {tr("50"), tr("100"), tr("250"), tr("500"), tr("1000"), tr("5000")});
    m_page_size_combo->setCurrentIndex(1);  // Default 100
    m_page_size_combo->setToolTip(tr("Items per page"));
    m_page_size_combo->setAccessibleName(tr("Email items per page"));
    m_page_size_combo->setFixedWidth(email::kPageSizeComboWidth);
    connect(m_page_size_combo, &QComboBox::currentIndexChanged, this, [this] { applyPageSize(); });

    m_prev_page_button = new QToolButton(group);
    m_prev_page_button->setIcon(ui::selectorChevronLeftToolButtonIcon());
    m_prev_page_button->setIconSize(QSize(ui::kUiIconSmall, ui::kUiIconSmall));
    m_prev_page_button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_prev_page_button->setToolTip(tr("Previous page"));
    m_prev_page_button->setAccessibleName(tr("Previous email page"));
    m_prev_page_button->setEnabled(false);
    connect(m_prev_page_button, &QToolButton::clicked, this, [this] {
        if (m_current_page > 0) {
            --m_current_page;
            reloadCurrentPage();
        }
    });

    m_page_label = new QLabel(group);
    m_page_label->setObjectName(QStringLiteral("emailPageIndicator"));
    // "Page 2 of 5" beside the arrows is part of the paging control, the one count a panel keeps.
    m_page_label->setProperty(sak::kCountInControlProperty, true);
    m_page_label->setMinimumWidth(email::kPageIndicatorMinWidth);
    m_page_label->setAlignment(Qt::AlignLeft | Qt::AlignVCenter);

    m_next_page_button = new QToolButton(group);
    m_next_page_button->setIcon(ui::selectorChevronRightToolButtonIcon());
    m_next_page_button->setIconSize(QSize(ui::kUiIconSmall, ui::kUiIconSmall));
    m_next_page_button->setToolButtonStyle(Qt::ToolButtonIconOnly);
    m_next_page_button->setToolTip(tr("Next page"));
    m_next_page_button->setAccessibleName(tr("Next email page"));
    m_next_page_button->setEnabled(false);
    connect(m_next_page_button, &QToolButton::clicked, this, [this] {
        const int page_size = currentPageSize();
        const int max_page = (m_current_total > 0) ? (m_current_total - 1) / page_size : 0;
        if (m_current_page < max_page) {
            ++m_current_page;
            reloadCurrentPage();
        }
    });

    // The two arrows side by side, the page after them: with the page between them ">" sat 120 px
    // from "<" in the middle of the pane (review 5, Z20).
    auto* paging_row = new QHBoxLayout();
    paging_row->setSpacing(ui::kSpacingSmall);
    paging_row->addWidget(m_prev_page_button);
    paging_row->addWidget(m_next_page_button);
    paging_row->addWidget(m_page_label);
    paging_row->addStretch(1);
    paging_row->addWidget(new QLabel(tr("Per page:"), group));
    paging_row->addWidget(m_page_size_combo);

    auto* rows = new QVBoxLayout();
    rows->setSpacing(sak::ui::kSpacingTight);
    rows->addLayout(paging_row);
    return rows;
}

namespace {

/// No column sorted: the header's "none" section.
constexpr int kNoSortSection = -1;

}  // namespace

void EmailInspectorPanel::configureItemListTable(QWidget* group) {
    m_item_list = new QTableWidget(group);
    m_item_list->setColumnCount(ColCount);
    m_item_list->setAccessibleName(QStringLiteral("Email Items List"));
    auto* select_header = new EmailSelectHeaderView(m_item_list);
    select_header->setAccessibleName(tr("Select all emails"));
    select_header->setToolTip(tr("Select or deselect all emails for export"));
    select_header->setToggleHandler([this](bool checked) { setAllItemListChecks(checked); });
    m_item_list->setHorizontalHeader(select_header);
    m_item_list->setHorizontalHeaderLabels(
        {QString(), tr("Subject"), tr("From / Name"), tr("Date"), tr("Size"), tr("Type")});
    m_item_list->horizontalHeaderItem(ColSelect)->setToolTip(
        tr("Select or deselect all emails for export"));
    m_item_list->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_item_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_item_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    // In the order the file holds them until a column is clicked: sorting on, the header put its
    // arrow over the check-box column (review 5, Z20).
    m_item_list->horizontalHeader()->setSortIndicator(kNoSortSection, Qt::AscendingOrder);
    m_item_list->setSortingEnabled(true);
    m_item_list->setContextMenuPolicy(Qt::CustomContextMenu);
    // Every column the user's to resize, each as wide as its contents and never under its header
    // ("From / Name" was cut to "From / N", UI review S15), the subject the room left, the last
    // filling the row (docs/UI_STANDARD.md section 8; the check-box column was fixed: L14b gate).
    fitColumnsToContents(m_item_list->horizontalHeader(), ColSubject);
    m_item_list->verticalHeader()->setVisible(false);

    connect(
        m_item_list, &QTableWidget::cellClicked, this, &EmailInspectorPanel::onItemListCellClicked);
    connect(m_item_list,
            &QTableWidget::customContextMenuRequested,
            this,
            &EmailInspectorPanel::onItemListContextMenu);
    connect(m_item_list, &QTableWidget::itemChanged, this, [this](QTableWidgetItem* item) {
        if (item != nullptr && item->column() == ColSelect) {
            updateItemListHeaderCheckState();
        }
    });

    // Built after the widget so the overlay binds to the live model. A loading
    // message is driven over this list while a folder page is being fetched.
    m_item_empty_state = new ui::ViewEmptyState(m_item_list,
                                                tr("Select a folder to list its items"));
}

QWidget* EmailInspectorPanel::createItemListPanel() {
    auto* group = new QGroupBox(tr("Items"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        ui::kMarginTight, ui::kMarginMedium, ui::kMarginTight, ui::kMarginTight);
    layout->setSpacing(ui::kSpacingTight);

    layout->addLayout(createItemPagingRow(group));
    configureItemListTable(group);
    layout->addWidget(m_item_list, 1);
    return group;
}

QWidget* EmailInspectorPanel::createDetailPanel() {
    auto* group = new QGroupBox(tr("Preview"), this);
    auto* layout = new QVBoxLayout(group);
    layout->setContentsMargins(
        ui::kMarginTight, ui::kMarginMedium, ui::kMarginTight, ui::kMarginTight);
    group->setMinimumHeight(email::kDetailPanelMinHeight);
    group->setMinimumWidth(email::kDetailPanelMinWidth);

    m_detail_tabs = new QTabWidget(group);
    m_detail_tabs->setAccessibleName(tr("Email preview detail tabs"));
    m_detail_tabs->addTab(createContentTab(), tr("Content"));
    m_detail_tabs->addTab(createHeadersTab(), tr("Headers"));
    m_detail_tabs->addTab(createPropertiesTab(), tr("Properties"));
    m_detail_tabs->addTab(createAttachmentsTab(), tr("Attachments"));
    layout->addWidget(m_detail_tabs, 1);

    return group;
}

QWidget* EmailInspectorPanel::createContentTab() {
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);
    layout->setSpacing(ui::kSpacingTight);


    // Message markup is shown only in the web host's UNTRUSTED view (JavaScript off, nothing
    // fetched, a strict CSP), made on the first HTML message; everything else is plain text.
    m_preview = new EmailPreviewPane(tr("Select an email to preview its contents"), container);
    connect(m_preview, &EmailPreviewPane::logOutput, this, &EmailInspectorPanel::logMessage);
    layout->addWidget(m_preview, 1);

    return container;
}

QWidget* EmailInspectorPanel::createHeadersTab() {
    m_headers_browser = new QTextBrowser(this);
    m_headers_browser->setReadOnly(true);
    m_headers_browser->setAccessibleName(QStringLiteral("Email Headers"));
    m_headers_browser->setPlaceholderText(tr("Select an email to view its transport headers"));
    const QFont mono_font(QStringLiteral("Consolas"), ui::kFontSizeNote);
    m_headers_browser->setFont(mono_font);
    return m_headers_browser;
}

QWidget* EmailInspectorPanel::createPropertiesTab() {
    m_properties_table = new QTableWidget(this);
    m_properties_table->setColumnCount(kPropertiesTableColumnCount);
    m_properties_table->setAccessibleName(QStringLiteral("MAPI Properties Table"));
    m_properties_table->setHorizontalHeaderLabels({tr("Name"), tr("Value")});
    m_properties_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_properties_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_properties_table->setSortingEnabled(true);
    m_properties_table->horizontalHeader()->setStretchLastSection(true);
    m_properties_table->verticalHeader()->setVisible(false);
    // Empty-only overlay (self-managed, parented to the table): no scan drives this tab.
    new ui::ViewEmptyState(m_properties_table, tr("Select an email to view its MAPI properties"));
    return m_properties_table;
}

QWidget* EmailInspectorPanel::createAttachmentsTab() {
    auto* container = new QWidget(this);
    auto* layout = new QVBoxLayout(container);
    layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    m_attachments_table = new QTableWidget(container);
    m_attachments_table->setColumnCount(kAttachmentTableColumnCount);
    m_attachments_table->setAccessibleName(QStringLiteral("Email Attachments Table"));
    m_attachments_table->setHorizontalHeaderLabels(
        {tr("Filename"), tr("Size"), tr("MIME Type"), tr("Content ID")});
    m_attachments_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_attachments_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    // Each column as wide as its contents, never under its header (Filename, MIME Type and
    // Content ID started at 100 px: L14b gate), the file name the room left.
    fitColumnsToContents(m_attachments_table->horizontalHeader(), 0);
    m_attachments_table->verticalHeader()->setVisible(false);
    // Empty-only overlay (self-managed, parented to the table): attachments arrive with
    // the item detail, not via a separate scan.
    new ui::ViewEmptyState(m_attachments_table, tr("This email has no attachments"));
    layout->addWidget(m_attachments_table, 1);

    auto* button_row = new QHBoxLayout();
    m_save_attachment_button = new QPushButton(tr("Save Selected"), container);
    m_save_attachment_button->setEnabled(false);
    m_save_attachment_button->setStyleSheet(ui::kSecondaryButtonStyle);
    m_save_attachment_button->setAccessibleName(QStringLiteral("Save Selected Attachment"));
    connect(m_save_attachment_button,
            &QPushButton::clicked,
            this,
            &EmailInspectorPanel::onSaveAttachmentClicked,
            Qt::QueuedConnection);
    button_row->addWidget(m_save_attachment_button);

    m_save_all_attachments_button = new QPushButton(tr("Save All"), container);
    m_save_all_attachments_button->setEnabled(false);
    m_save_all_attachments_button->setStyleSheet(ui::kPrimaryButtonStyle);
    m_save_all_attachments_button->setAccessibleName(QStringLiteral("Save All Attachments"));
    connect(m_save_all_attachments_button,
            &QPushButton::clicked,
            this,
            &EmailInspectorPanel::onSaveAllAttachmentsClicked,
            Qt::QueuedConnection);
    button_row->addWidget(m_save_all_attachments_button);
    button_row->addStretch();
    layout->addLayout(button_row);

    return container;
}

// ============================================================================
// Dialog Signal Isolation
// ============================================================================

void EmailInspectorPanel::disconnectDialogSignals() {
    disconnect(m_controller.get(),
               &EmailInspectorController::folderItemsLoaded,
               this,
               &EmailInspectorPanel::onFolderItemsLoaded);
    disconnect(m_controller.get(),
               &EmailInspectorController::itemDetailLoaded,
               this,
               &EmailInspectorPanel::onItemDetailLoaded);
    disconnect(m_controller.get(),
               &EmailInspectorController::itemPropertiesLoaded,
               this,
               &EmailInspectorPanel::onItemPropertiesLoaded);
    disconnect(m_controller.get(),
               &EmailInspectorController::attachmentContentReady,
               this,
               &EmailInspectorPanel::onAttachmentContentReady);
    disconnect(m_controller.get(),
               &EmailInspectorController::attachmentContentFailed,
               this,
               &EmailInspectorPanel::onAttachmentContentFailed);
    disconnect(m_controller.get(),
               &EmailInspectorController::stateChanged,
               this,
               &EmailInspectorPanel::onStateChanged);
    disconnect(m_controller.get(),
               &EmailInspectorController::errorOccurred,
               this,
               &EmailInspectorPanel::onErrorOccurred);
}

void EmailInspectorPanel::reconnectDialogSignals() {
    connect(m_controller.get(),
            &EmailInspectorController::folderItemsLoaded,
            this,
            &EmailInspectorPanel::onFolderItemsLoaded);
    connect(m_controller.get(),
            &EmailInspectorController::itemDetailLoaded,
            this,
            &EmailInspectorPanel::onItemDetailLoaded);
    connect(m_controller.get(),
            &EmailInspectorController::itemPropertiesLoaded,
            this,
            &EmailInspectorPanel::onItemPropertiesLoaded);
    connect(m_controller.get(),
            &EmailInspectorController::attachmentContentReady,
            this,
            &EmailInspectorPanel::onAttachmentContentReady);
    connect(m_controller.get(),
            &EmailInspectorController::attachmentContentFailed,
            this,
            &EmailInspectorPanel::onAttachmentContentFailed);
    connect(m_controller.get(),
            &EmailInspectorController::stateChanged,
            this,
            &EmailInspectorPanel::onStateChanged);
    connect(m_controller.get(),
            &EmailInspectorController::errorOccurred,
            this,
            &EmailInspectorPanel::onErrorOccurred);
}

// ============================================================================
// Controller Connections
// ============================================================================

void EmailInspectorPanel::connectController() {
    Q_ASSERT(m_controller);
    connectControllerFileSignals();
    connectControllerNavigationSignals();
    connectControllerSearchSignals();
    connectControllerExportSignals();
    connectControllerCommonSignals();
    connectControllerMboxSignals();
}

void EmailInspectorPanel::connectControllerFileSignals() {
    connect(m_controller.get(),
            &EmailInspectorController::stateChanged,
            this,
            &EmailInspectorPanel::onStateChanged);

    // File
    connect(m_controller.get(),
            &EmailInspectorController::fileOpened,
            this,
            &EmailInspectorPanel::onFileOpened);
    connect(m_controller.get(),
            &EmailInspectorController::folderTreeLoaded,
            this,
            &EmailInspectorPanel::onFolderTreeLoaded);
    connect(m_controller.get(),
            &EmailInspectorController::fileClosed,
            this,
            &EmailInspectorPanel::onFileClosed);
}

void EmailInspectorPanel::connectControllerNavigationSignals() {
    connect(m_controller.get(),
            &EmailInspectorController::folderItemsLoaded,
            this,
            &EmailInspectorPanel::onFolderItemsLoaded);
    connect(m_controller.get(),
            &EmailInspectorController::itemDetailLoaded,
            this,
            &EmailInspectorPanel::onItemDetailLoaded);
    connect(m_controller.get(),
            &EmailInspectorController::itemPropertiesLoaded,
            this,
            &EmailInspectorPanel::onItemPropertiesLoaded);
    connect(m_controller.get(),
            &EmailInspectorController::attachmentContentReady,
            this,
            &EmailInspectorPanel::onAttachmentContentReady);
    connect(m_controller.get(),
            &EmailInspectorController::attachmentContentFailed,
            this,
            &EmailInspectorPanel::onAttachmentContentFailed);
}

void EmailInspectorPanel::connectControllerSearchSignals() {
    connect(m_controller.get(),
            &EmailInspectorController::searchHit,
            this,
            &EmailInspectorPanel::onSearchHit);
    connect(m_controller.get(),
            &EmailInspectorController::searchComplete,
            this,
            &EmailInspectorPanel::onSearchComplete);
    connect(m_controller.get(),
            &EmailInspectorController::searchCancelled,
            this,
            &EmailInspectorPanel::onSearchCancelled);
}

void EmailInspectorPanel::connectControllerExportSignals() {
    connect(m_controller.get(),
            &EmailInspectorController::exportStarted,
            this,
            &EmailInspectorPanel::onExportStarted);
    connect(m_controller.get(),
            &EmailInspectorController::exportProgress,
            this,
            &EmailInspectorPanel::onExportProgress);
    connect(m_controller.get(),
            &EmailInspectorController::exportComplete,
            this,
            &EmailInspectorPanel::onExportComplete);
}

void EmailInspectorPanel::connectControllerCommonSignals() {
    connect(m_controller.get(),
            &EmailInspectorController::errorOccurred,
            this,
            &EmailInspectorPanel::onErrorOccurred);
    connect(m_controller.get(),
            &EmailInspectorController::logOutput,
            this,
            &EmailInspectorPanel::logOutput);
    connect(m_controller.get(),
            &EmailInspectorController::progressUpdated,
            this,
            [this](int percent, QString status) {
                if (m_dialog_active) {
                    return;
                }
                Q_EMIT progressUpdate(percent, sak::kPercentMax);
                updateStatusBar(status);
            });
}

void EmailInspectorPanel::connectControllerMboxSignals() {
    connect(m_controller.get(),
            &EmailInspectorController::mboxOpened,
            this,
            &EmailInspectorPanel::onMboxOpened);
    connect(m_controller.get(),
            &EmailInspectorController::mboxMessagesLoaded,
            this,
            &EmailInspectorPanel::onMboxMessagesLoaded);
    connect(m_controller.get(),
            &EmailInspectorController::mboxMessageDetailLoaded,
            this,
            &EmailInspectorPanel::onMboxMessageDetailLoaded);
}

// ============================================================================
// File Operation Slots
// ============================================================================

void EmailInspectorPanel::onOpenFileClicked() {
    const QString filter = tr(
        "Email Data Files (*.pst *.ost *.nst *.mbox);;"
        "PST Files (*.pst);;"
        "OST Files (*.ost);;"
        "NST Files (*.nst);;"
        "MBOX Files (*.mbox);;"
        "All Files (*)");
    const QString path =
        QFileDialog::getOpenFileName(this, tr("Open Email Data File"), QString(), filter);
    if (path.isEmpty()) {
        return;
    }
    openMailFile(path);
}

void EmailInspectorPanel::openMailFile(const QString& path) {
    m_controller->openFile(path);
    // The open reads the store on a worker thread: the status says what is being opened from the
    // click, beside the busy bar and Stop (setOperationRunning), until the folders are listed. A
    // refused or unsupported file has said why already.
    if (m_controller->currentState() == EmailInspectorController::State::Opening) {
        updateStatusBar(tr("Opening %1...").arg(QFileInfo(path).fileName()));
    }
}

void EmailInspectorPanel::onCloseFileClicked() {
    m_controller->closeFile();
}

// ============================================================================
// Navigation Slots
// ============================================================================

void EmailInspectorPanel::onFolderTreeItemClicked(QTreeWidgetItem* item, int /*column*/) {
    if (item == nullptr) {
        return;
    }
    bool ok = false;
    const uint64_t folder_id = item->data(0, Qt::UserRole).toULongLong(&ok);
    if (!ok) {
        return;
    }
    m_current_folder_id = folder_id;
    m_current_page = 0;
    m_current_total = 0;
    reloadCurrentPage();
}

void EmailInspectorPanel::onItemListCellClicked(int row, int column) {
    if (column == ColSelect) {
        return;
    }
    if (row < 0 || row >= m_item_list->rowCount()) {
        return;
    }
    const auto* subject_item = m_item_list->item(row, ColSubject);
    if (subject_item == nullptr) {
        return;
    }
    bool ok = false;
    const uint64_t item_id = subject_item->data(Qt::UserRole).toULongLong(&ok);
    if (!ok) {
        return;
    }
    m_controller->loadItemDetail(item_id);
    m_controller->loadItemProperties(item_id);
}

void EmailInspectorPanel::onItemListContextMenu(const QPoint& pos) {
    QMenu menu(this);
    menu.addAction(tr("Open in Detail Panel"), this, [this] {
        // itemIdForRow fails closed: a missing or wrong-typed role yields nullopt,
        // so the action does nothing rather than acting on node id 0 (a VALID MBOX
        // message index) that a defaulted toULongLong would have produced.
        if (const auto nid = itemIdForRow(m_item_list->currentRow())) {
            m_controller->loadItemDetail(*nid);
        }
    });
    menu.addSeparator();
    menu.addAction(tr("Export Checked Emails..."), this, [this] { onExportClicked(); });
    menu.addAction(tr("Browse Attachments..."), this, [this] { onExportAttachmentsClicked(); });
    menu.addSeparator();
    menu.addAction(tr("Copy Subject"), this, [this] {
        const int row = m_item_list->currentRow();
        if (row >= 0) {
            const auto* subject_item = m_item_list->item(row, ColSubject);
            if (subject_item) {
                QApplication::clipboard()->setText(subject_item->text());
            }
        }
    });
    menu.addAction(tr("View MAPI Properties"), this, [this] {
        // Fail closed on a missing or wrong-typed role rather than defaulting to
        // node id 0 (a VALID MBOX message index) as a bare toULongLong would.
        if (const auto nid = itemIdForRow(m_item_list->currentRow())) {
            m_controller->loadItemProperties(*nid);
            m_detail_tabs->setCurrentIndex(kPropertiesDetailTabIndex);
        }
    });
    menu.exec(m_item_list->viewport()->mapToGlobal(pos));
}

void EmailInspectorPanel::addFolderExportActions(QMenu& menu,
                                                 const sak::PstFolder* folder,
                                                 std::optional<uint64_t> folder_id) {
    const QString container_class = (folder != nullptr) ? folder->container_class : QString();
    if (container_class.startsWith(QLatin1String("IPF.Task"))) {
        menu.addAction(tr("Export Tasks as CSV..."), this, [this, folder_id] {
            exportFolderAs(sak::ExportFormat::CsvTasks, folder_id);
        });
        return;
    }
    if (container_class.startsWith(QLatin1String("IPF.StickyNote"))) {
        menu.addAction(tr("Export Notes as Text..."), this, [this, folder_id] {
            exportFolderAs(sak::ExportFormat::PlainTextNotes, folder_id);
        });
        return;
    }
    if (container_class.startsWith(QLatin1String("IPF.Journal"))) {
        menu.addAction(tr("Export Journal as CSV..."), this, [this, folder_id] {
            exportFolderAs(sak::ExportFormat::CsvJournal, folder_id);
        });
        return;
    }
    menu.addAction(tr("Export Folder as EML..."), this, [this, folder_id] {
        exportFolderAs(sak::ExportFormat::Eml, folder_id);
    });
    menu.addAction(tr("Export Folder as CSV..."), this, [this, folder_id] {
        exportFolderAs(sak::ExportFormat::CsvEmails, folder_id);
    });
}

void EmailInspectorPanel::onFolderTreeContextMenu(const QPoint& pos) {
    QTreeWidgetItem* item = m_folder_tree->itemAt(pos);
    if (item == nullptr) {
        return;
    }
    // Resolve the RIGHT-CLICKED folder and export that id. A right-click does not
    // emit itemClicked, so m_current_folder_id still names the last LEFT-clicked
    // folder: exporting through it exported a folder the user never pointed at.
    // Captured by value so the export actions do not have to reach back into the
    // tree once the menu is open. An item with no usable id yields nullopt, and
    // exportFolderAs refuses rather than falling back to the selection.
    const std::optional<uint64_t> folder_id = sak::decodeEmailViewId(item->data(0, Qt::UserRole));

    QMenu menu(this);
    addFolderExportActions(menu,
                           sak::findFolderByNodeId(m_cached_folder_tree, folder_id),
                           folder_id);
    menu.addSeparator();
    // Whole-store export. The OST Converter produces full mailbox files (MBOX); turning an
    // entire store into per-message files belongs here, next to the per-folder exports.
    QMenu* all_menu = menu.addMenu(tr("Export ALL Mail Folders as"));
    struct AllExportChoice {
        QString label;
        sak::ExportFormat format{};
    };
    const QVector<AllExportChoice> all_choices{
        {.label = tr("EML..."), .format = sak::ExportFormat::Eml},
        {.label = tr("HTML..."), .format = sak::ExportFormat::Html},
        {.label = tr("Text..."), .format = sak::ExportFormat::Text},
        {.label = tr("PDF..."), .format = sak::ExportFormat::Pdf},
        {.label = tr("CSV..."), .format = sak::ExportFormat::CsvEmails},
    };
    for (const AllExportChoice& choice : all_choices) {
        all_menu->addAction(choice.label, this, [this, format = choice.format] {
            exportAllMailFoldersAs(format);
        });
    }
    menu.addSeparator();
    menu.addAction(tr("Browse Attachments..."), this, [this] { onExportAttachmentsClicked(); });
    menu.addSeparator();
    menu.addAction(tr("Search in This Folder..."), this, [this, folder_id, name = item->text(0)] {
        searchInFolder(folder_id, name);
    });
    menu.addSeparator();
    menu.addAction(tr("Expand All Subfolders"), this, [item] {
        item->setExpanded(true);
        for (int idx = 0; idx < item->childCount(); ++idx) {
            item->child(idx)->setExpanded(true);
        }
    });
    menu.addAction(tr("Collapse All"), this, [item] { item->setExpanded(false); });
    menu.exec(m_folder_tree->viewport()->mapToGlobal(pos));
}

// ============================================================================
// Search Slots
// ============================================================================

void EmailInspectorPanel::onSearchClicked() {
    const QString query = m_search_edit->text().trimmed();
    // Filters alone say what to list. With neither there is nothing to search for.
    if (query.isEmpty() && !searchFiltersActive()) {
        return;
    }
    startSearch(query, kSearchAllFolders, QString());
}

void EmailInspectorPanel::applySearchFilters(sak::EmailSearchCriteria& criteria) const {
    if (m_filter_from_check->isChecked()) {
        criteria.date_from = m_filter_from_date->date().startOfDay();
    }
    if (m_filter_to_check->isChecked()) {
        criteria.date_to = m_filter_to_date->date().endOfDay();
    }
    criteria.has_attachment_only = m_filter_attachment_check->isChecked();
    criteria.item_type_filter =
        static_cast<sak::EmailItemType>(m_filter_type_combo->currentData().toInt());
}

bool EmailInspectorPanel::searchFiltersActive() const {
    sak::EmailSearchCriteria criteria;
    applySearchFilters(criteria);
    return criteria.hasFilter();
}

void EmailInspectorPanel::updateFilterButton() {
    sak::EmailSearchCriteria criteria;
    applySearchFilters(criteria);
    const int active = (criteria.date_from.isValid() || criteria.date_to.isValid() ? 1 : 0) +
                       (criteria.has_attachment_only ? 1 : 0) +
                       (criteria.item_type_filter != sak::EmailItemType::Unknown ? 1 : 0);
    m_filter_button->setText(active == 0 ? tr("Filters") : tr("Filters (%1)").arg(active));
}

void EmailInspectorPanel::clearSearchFilters() {
    m_filter_from_check->setChecked(false);
    m_filter_to_check->setChecked(false);
    m_filter_attachment_check->setChecked(false);
    m_filter_type_combo->setCurrentIndex(0);
    updateFilterButton();
}

sak::EmailSearchCriteria EmailInspectorPanel::searchCriteria(const QString& query,
                                                             uint64_t folder_scope) {
    sak::EmailSearchCriteria criteria;
    criteria.query_text = query;
    criteria.search_subject = true;
    criteria.search_body = true;
    criteria.search_sender = true;
    criteria.search_recipients = true;
    criteria.search_attachment_names = true;
    criteria.folder_scope_id = folder_scope;
    return criteria;
}

void EmailInspectorPanel::searchInFolder(std::optional<uint64_t> folder_id,
                                         const QString& folder_name) {
    if (!folder_id.has_value()) {
        sak::logWarning("Search in This Folder: the folder row carries no id");
        updateStatusBar(tr("This folder cannot be searched"));
        return;
    }
    bool accepted = false;
    const QString query = QInputDialog::getText(this,
                                                tr("Search in %1").arg(folder_name),
                                                tr("Search for:"),
                                                QLineEdit::Normal,
                                                m_search_edit->text().trimmed(),
                                                &accepted)
                              .trimmed();
    if (!accepted || (query.isEmpty() && !searchFiltersActive())) {
        return;
    }
    startSearch(query, *folder_id, folder_name);
}

void EmailInspectorPanel::startSearch(const QString& query,
                                      uint64_t folder_scope,
                                      const QString& scope_name) {
    sak::EmailSearchCriteria criteria = searchCriteria(query, folder_scope);
    applySearchFilters(criteria);
    if (m_mbox_active && criteria.item_type_filter != sak::EmailItemType::Unknown &&
        criteria.item_type_filter != sak::EmailItemType::Email) {
        // Asking would only ever come back empty, and an empty list reads as "none matched".
        updateStatusBar(tr("An MBOX holds only email, so it has no %1 items to find.")
                            .arg(m_filter_type_combo->currentText().toLower()));
        return;
    }
    m_controller->startSearch(criteria);
    // A refused search has already said why through errorOccurred; the list stays as it was.
    if (m_controller->currentState() != EmailInspectorController::State::Searching) {
        return;
    }
    m_showing_search_results = true;
    m_search_scope_name = scope_name;
    m_current_page = 0;
    m_current_total = 0;
    m_item_list->setSortingEnabled(false);
    m_item_list->setRowCount(0);
    m_item_empty_state->setEmptyText(tr("No matches"));
    m_item_empty_state->setLoading(tr("Searching..."));
    showItemCount(QString());
    updatePageControls();
}

void EmailInspectorPanel::finishSearchResults(int total_hits) {
    m_item_empty_state->clearLoading();
    m_item_list->setSortingEnabled(true);
    const QString results = countOf(total_hits, tr("search result"), tr("search results"));
    QString label =
        m_search_scope_name.isEmpty() ? results : tr("%1 in %2").arg(results, m_search_scope_name);
    if (total_hits >= email::kMaxSearchResults) {
        // The limit counts results, so a filter is the way to reach what it stopped short of.
        label += tr(" (the limit: narrow the search or add a filter to see the rest)");
    } else if (searchFiltersActive()) {
        label += tr(" (filtered)");
    }
    showItemCount(label);
    updateItemListHeaderCheckState();
}

std::optional<uint64_t> EmailInspectorPanel::itemIdForRow(int row) const {
    // Returns nullopt for "this row carries no id", never 0. A PST node id is never 0, but
    // an MBOX message_index legitimately IS 0 for the first message in the file, so using 0
    // as the not-found sentinel silently dropped that message from every checkbox-driven
    // export.
    if (m_item_list == nullptr || row < 0 || row >= m_item_list->rowCount()) {
        return std::nullopt;
    }
    const auto* subject_item = m_item_list->item(row, ColSubject);
    if (subject_item == nullptr) {
        return std::nullopt;
    }
    bool ok = false;
    const uint64_t item_id = subject_item->data(Qt::UserRole).toULongLong(&ok);
    if (!ok) {
        return std::nullopt;
    }
    return item_id;
}

void EmailInspectorPanel::setAllItemListChecks(bool checked) {
    if (m_item_list == nullptr) {
        return;
    }
    const QSignalBlocker blocker(m_item_list);
    const Qt::CheckState state = checked ? Qt::Checked : Qt::Unchecked;
    for (int row = 0; row < m_item_list->rowCount(); ++row) {
        auto* select_item = m_item_list->item(row, ColSelect);
        if (select_item != nullptr) {
            select_item->setCheckState(state);
        }
    }
    updateItemListHeaderCheckState();
}

void EmailInspectorPanel::updateItemListHeaderCheckState() {
    if (m_item_list == nullptr) {
        return;
    }
    auto* select_header = dynamic_cast<EmailSelectHeaderView*>(m_item_list->horizontalHeader());
    if (select_header == nullptr) {
        return;
    }

    int selectable_count = 0;
    int checked_count = 0;
    for (int row = 0; row < m_item_list->rowCount(); ++row) {
        const auto* select_item = m_item_list->item(row, ColSelect);
        if (select_item == nullptr || !select_item->flags().testFlag(Qt::ItemIsUserCheckable)) {
            continue;
        }
        ++selectable_count;
        if (select_item->checkState() == Qt::Checked) {
            ++checked_count;
        }
    }

    Qt::CheckState state = Qt::Unchecked;
    if (selectable_count > 0 && checked_count == selectable_count) {
        state = Qt::Checked;
    } else if (checked_count > 0) {
        state = Qt::PartiallyChecked;
    }
    select_header->setTriState(state);
}

QVector<uint64_t> EmailInspectorPanel::checkedItemIds() const {
    QVector<uint64_t> ids;
    if (m_item_list == nullptr) {
        return ids;
    }
    ids.reserve(m_item_list->rowCount());
    for (int row = 0; row < m_item_list->rowCount(); ++row) {
        const auto* select_item = m_item_list->item(row, ColSelect);
        if (select_item == nullptr || select_item->checkState() != Qt::Checked) {
            continue;
        }
        if (const auto item_id = itemIdForRow(row)) {
            ids.append(*item_id);
        }
    }
    return ids;
}

// ============================================================================
// Export Slots
// ============================================================================

void EmailInspectorPanel::onExportClicked() {
    if (!m_controller->isFileOpen()) {
        return;
    }
    const QVector<uint64_t> checked_ids = checkedItemIds();
    if (checked_ids.isEmpty()) {
        sak::showWarningLogged(this,
                               tr("No Emails Checked"),
                               tr("Check one or more emails before saving selected email."));
        return;
    }
    const QStringList formats = {
        tr("HTML"),
        tr("Text"),
        tr("EML"),
        tr("PDF"),
    };
    bool accepted = false;
    const QString selected_format = QInputDialog::getItem(this,
                                                          tr("Export Email Format"),
                                                          tr("Save selected emails as:"),
                                                          formats,
                                                          0,
                                                          false,
                                                          &accepted);
    if (!accepted || selected_format.isEmpty()) {
        return;
    }

    const QString dir_path = QFileDialog::getExistingDirectory(this, tr("Select Export Directory"));
    if (dir_path.isEmpty()) {
        return;
    }

    sak::EmailExportConfig config;
    if (selected_format == tr("HTML")) {
        config.format = sak::ExportFormat::Html;
    } else if (selected_format == tr("Text")) {
        config.format = sak::ExportFormat::Text;
    } else if (selected_format == tr("PDF")) {
        config.format = sak::ExportFormat::Pdf;
    } else {
        config.format = sak::ExportFormat::Eml;
    }
    config.output_path = dir_path;
    config.item_ids = checked_ids;
    config.save_attachments_with_messages = true;
    m_controller->exportItems(config);
}

void EmailInspectorPanel::exportAllMailFoldersAs(sak::ExportFormat format) {
    if (!m_controller->isFileOpen()) {
        return;
    }
    // The same function populateFolderTree filters with, so "all mail folders" is exactly
    // the set the technician can see in the tree.
    const QVector<uint64_t> folder_ids = sak::mailFolderNodeIds(m_cached_folder_tree);
    if (folder_ids.isEmpty()) {
        // Refuse rather than launch an export that can only produce an empty directory the
        // technician would read as "this store has no mail".
        sak::showWarningLogged(this,
                               tr("No Mail Folders"),
                               tr("This store has no mail folders to export. Contacts, calendar "
                                  "and task folders are exported from their own windows."));
        return;
    }
    const QString dir_path = QFileDialog::getExistingDirectory(this, tr("Select Export Directory"));
    if (dir_path.isEmpty()) {
        return;
    }

    sak::EmailExportConfig config;
    config.format = format;
    config.output_path = dir_path;
    // Every folder is listed explicitly rather than relying on recurse_subfolders, because
    // the list is already filtered: recursing from the roots would pull the non-mail
    // subfolders back in.
    config.folder_ids = folder_ids;
    config.only_real_email = true;
    config.save_attachments_with_messages = true;
    m_controller->exportItems(config);
}

void EmailInspectorPanel::exportFolderAs(sak::ExportFormat format,
                                         std::optional<uint64_t> folder_id) {
    if (!m_controller->isFileOpen()) {
        return;
    }
    if (!folder_id.has_value()) {
        // Fail visibly. Falling back to the selected folder here would export a
        // folder other than the one the user asked for.
        sak::showWarningLogged(this,
                               tr("Folder Not Identified"),
                               tr("This folder carries no identifier, so nothing was exported."));
        return;
    }
    const QString dir_path = QFileDialog::getExistingDirectory(this, tr("Select Export Directory"));
    if (dir_path.isEmpty()) {
        return;
    }

    sak::EmailExportConfig config;
    config.format = format;
    config.output_path = dir_path;
    config.folder_id = *folder_id;
    config.has_folder = true;  // *folder_id may be 0 (MBOX root); mark the folder as set
    config.save_attachments_with_messages = true;
    m_controller->exportItems(config);
}

void EmailInspectorPanel::onExportAttachmentsClicked() {
    if (!m_controller->isFileOpen()) {
        return;
    }
    if (m_batch_save.isActive()) {
        // The dialog takes over the controller's attachment signals for as long as
        // it is open, so a batch running here would never see its remaining
        // arrivals and would never complete. Refuse rather than strand it.
        sak::showWarningLogged(this,
                               tr("Save In Progress"),
                               tr("An attachment save is already running. Wait for it to "
                                  "finish before browsing attachments."));
        return;
    }
    m_dialog_active = true;
    disconnectDialogSignals();
    EmailAttachmentsBrowserDialog dialog(m_controller.get(), m_cached_folder_tree, this);
    const auto result = dialog.exec();
    reconnectDialogSignals();
    m_dialog_active = false;
    if (result == QDialog::Accepted) {
        const uint64_t folder_id = dialog.navigateFolderId();
        const uint64_t message_id = dialog.navigateMessageId();
        // In an MBOX both ids are legitimately 0: the one folder, and the first message.
        if (m_mbox_active || (folder_id != 0 && message_id != 0)) {
            m_current_folder_id = folder_id;
            m_current_page = 0;
            m_current_total = 0;
            reloadCurrentPage();
            m_controller->loadItemDetail(message_id);
            m_controller->loadItemProperties(message_id);
        }
    }
}

// ============================================================================
// Attachment Slots
// ============================================================================

std::optional<uint64_t> EmailInspectorPanel::attachmentSaveSource() {
    if (m_batch_save.isActive()) {
        sak::showWarningLogged(this,
                               tr("Save In Progress"),
                               tr("An attachment save is already running. Wait for it to "
                                  "finish before starting another."));
        return std::nullopt;
    }
    if (!m_current_item_id.has_value()) {
        // Without a committed message identity the request cannot name the message
        // the attachment belongs to, and would otherwise be issued against whatever
        // id happened to be left in place.
        sak::showWarningLogged(this,
                               tr("No Email Open"),
                               tr("Open an email before saving its attachments."));
        return std::nullopt;
    }
    return m_current_item_id;
}

void EmailInspectorPanel::startAttachmentBatch(const QString& dir,
                                               const QVector<sak::AttachmentRef>& refs) {
    if (!m_batch_save.begin(dir, refs)) {
        sak::showWarningLogged(this,
                               tr("Cannot Save Attachments"),
                               tr("The attachment save could not be started. "
                                  "Nothing was written."));
        return;
    }
    // Lock the controls for the duration: arrivals from a second batch begun now
    // would interleave with this one's and land in each other's slots.
    setAttachmentSaveControlsEnabled(false);
    updateStatusBar(
        tr("Saving %1...").arg(countOf(refs.size(), tr("attachment"), tr("attachments"))));
    for (const auto& ref : refs) {
        m_controller->loadAttachmentContent(ref.message_id, ref.index);
    }
}

void EmailInspectorPanel::finishAttachmentBatchIfComplete() {
    if (!m_batch_save.isComplete()) {
        return;
    }
    updateStatusBar(m_batch_save.summaryText());
    m_batch_save.reset();
    setAttachmentSaveControlsEnabled(!m_current_detail.attachments.isEmpty());
}

void EmailInspectorPanel::onSaveAttachmentClicked() {
    const std::optional<uint64_t> source = attachmentSaveSource();
    if (!source.has_value()) {
        return;
    }
    const int row = m_attachments_table->currentRow();
    if (row < 0 || row >= m_current_detail.attachments.size()) {
        return;
    }
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Save Attachment"));
    if (dir.isEmpty()) {
        return;
    }
    const QVector<sak::AttachmentRef> refs{
        sak::AttachmentRef{
            .message_id = *source,
            .index = m_current_detail.attachments.at(row).index,
        },
    };
    startAttachmentBatch(dir, refs);
}

void EmailInspectorPanel::onSaveAllAttachmentsClicked() {
    const std::optional<uint64_t> source = attachmentSaveSource();
    if (!source.has_value()) {
        return;
    }
    if (m_current_detail.attachments.isEmpty()) {
        return;
    }
    const QString dir = QFileDialog::getExistingDirectory(this, tr("Save All Attachments"));
    if (dir.isEmpty()) {
        return;
    }
    QVector<sak::AttachmentRef> refs;
    refs.reserve(m_current_detail.attachments.size());
    for (const auto& attachment : m_current_detail.attachments) {
        refs.append(sak::AttachmentRef{.message_id = *source, .index = attachment.index});
    }
    startAttachmentBatch(dir, refs);
}

// ============================================================================
// Controller Signal Handlers
// ============================================================================

void EmailInspectorPanel::onStateChanged(EmailInspectorController::State state) {
    if (m_dialog_active) {
        return;
    }
    const bool idle = (state == EmailInspectorController::State::Idle);
    setOperationRunning(!idle);
}

void EmailInspectorPanel::onFileOpened(sak::PstFileInfo info) {
    m_store_info = info;
    m_close_button->setEnabled(true);
    m_search_edit->setEnabled(true);
    m_search_button->setEnabled(true);
    m_export_emails_button->setEnabled(true);
    // An MBOX holds only mail; its controller announces itself as MBOX just before this.
    m_contacts_button->setEnabled(!m_mbox_active);
    m_calendar_button->setEnabled(!m_mbox_active);
    m_attachments_button->setEnabled(true);
    m_filter_button->setEnabled(true);
    m_filter_mbox_note->setVisible(m_mbox_active);
    updateFileInfoBar(info);
}

void EmailInspectorPanel::onFolderTreeLoaded(sak::PstFolderTree tree) {
    m_cached_folder_tree = tree;
    populateFolderTree(tree);
}

void EmailInspectorPanel::onFileClosed() {
    m_store_info = {};
    m_folder_tree->clear();
    m_item_list->setRowCount(0);
    m_item_empty_state->clearLoading();
    m_showing_search_results = false;
    m_item_empty_state->setEmptyText(tr("Select a folder to list its items"));
    updateItemListHeaderCheckState();
    m_preview->clear();
    m_headers_browser->clear();
    m_properties_table->setRowCount(0);
    m_attachments_table->setRowCount(0);
    // Nothing open is nothing to report: no "Ready" in the panel's status.
    PanelChrome::of(this)->clearStatus();
    m_current_items.clear();
    m_current_folder_id = 0;
    m_current_item_id.reset();
    m_properties_item_id.reset();
    m_current_detail = {};
    m_current_page = 0;
    m_current_total = 0;
    m_contact_folder_ids.clear();
    m_calendar_folder_ids.clear();
    m_cached_folder_tree.clear();
    m_mbox_active = false;
    m_inline_images.clear();
    m_remote_images.clear();
    cancelRemoteFetches();
    m_batch_save.reset();

    m_close_button->setEnabled(false);
    m_search_edit->setEnabled(false);
    m_search_button->setEnabled(false);
    m_export_emails_button->setEnabled(false);
    m_contacts_button->setEnabled(false);
    m_calendar_button->setEnabled(false);
    m_attachments_button->setEnabled(false);
    m_save_attachment_button->setEnabled(false);
    m_save_all_attachments_button->setEnabled(false);
    clearSearchFilters();
    m_filter_mbox_note->setVisible(false);
    m_filter_button->setChecked(false);
    m_filter_button->setEnabled(false);

    Q_EMIT statusMessage(tr("Ready"), kTimerStatusDefaultMs);
}

void EmailInspectorPanel::onFolderItemsLoaded(uint64_t /*folder_id*/,
                                              QVector<sak::PstItemSummary> items,
                                              int total) {
    // Lift the loading overlay the moment the page arrives, before any early return, so a
    // fetch can never leave the item list stranded under a loading message.
    m_item_empty_state->clearLoading();
    if (m_dialog_active || m_showing_search_results) {
        return;
    }
    m_current_items = items;
    m_current_total = total;
    populateItemList(items);

    const int page_size = currentPageSize();
    const int first = (items.isEmpty()) ? 0 : ((m_current_page * page_size) + 1);
    const int last = (m_current_page * page_size) + static_cast<int>(items.size());
    if (total > items.size()) {
        showItemCount(tr("Showing %1\u2013%2 of %3").arg(first).arg(last).arg(total));
    } else {
        showItemCount(tr("%1 items").arg(total));
    }
    updatePageControls();
}

void EmailInspectorPanel::onItemDetailLoaded(sak::PstItemDetail detail) {
    if (m_dialog_active) {
        return;
    }
    // New item -- the per-message inline-image cache is invalid.
    m_inline_images.clear();
    m_remote_images.clear();
    cancelRemoteFetches();
    m_redraw_timer->stop();

    // Commit the identity the response itself carries, not the most recently
    // clicked row. Under rapid navigation an out-of-order response would otherwise
    // pair message A's content with message B's identity, and every later action
    // that reads the committed id -- attachment saves above all -- would address
    // the wrong message.
    m_current_item_id = detail.node_id;
    m_current_detail = detail;
    displayItemDetail(detail);
    displayAttachments(detail.attachments);

    // The properties tab is filled by a separate response. Until the one for THIS
    // message arrives, whatever is on screen describes the previous message, so
    // clear it rather than leave it captioned by the message now displayed.
    if (m_properties_item_id != m_current_item_id) {
        m_properties_item_id.reset();
        displayProperties({});
    }

    // Request inline image attachments so they can be rendered once data
    // arrives.  Always requested regardless of the HTML toggle: flipping the
    // toggle later must not require a round-trip to the parser.
    if (!detail.body_html.isEmpty()) {
        for (const auto& attachment : detail.attachments) {
            if (!attachment.content_id.isEmpty()) {
                m_controller->loadAttachmentContent(detail.node_id, attachment.index);
            }
        }
        if (m_show_images) {
            fetchRemoteImages(detail.body_html);
        }
    }
}

void EmailInspectorPanel::onItemPropertiesLoaded(uint64_t item_id,
                                                 QVector<sak::MapiProperty> properties) {
    if (m_dialog_active) {
        return;
    }
    // Apply only the response that describes the message the detail view has
    // committed. Responses arrive out of order under rapid navigation, and
    // applying whichever one lands last would caption message A's properties with
    // message B's identity.
    if (m_current_item_id != item_id) {
        return;
    }
    m_properties_item_id = item_id;
    displayProperties(properties);
}

void EmailInspectorPanel::onAttachmentContentReady(uint64_t message_id,
                                                   int index,
                                                   QByteArray attachment_data,
                                                   QString filename) {
    if (m_dialog_active) {
        return;
    }
    const sak::AttachmentRef ref{.message_id = message_id, .index = index};

    // Save operation: record only what this batch actually asked for. A stray
    // arrival -- an inline-image fetch, or a leftover from an earlier batch --
    // would otherwise be written into one of the batch's slots, saving the wrong
    // payload while the batch still reported a full count.
    if (m_batch_save.expects(ref)) {
        const auto result = m_batch_save.recordOne(ref, filename, attachment_data);
        if (!result.success) {
            Q_EMIT logOutput(tr("Attachment save failed: %1").arg(result.error_message));
        }
        finishAttachmentBatchIfComplete();
        return;
    }

    // Not part of a save: inline CID image for the message on screen. A late
    // arrival for a previously opened message must not be cached under this
    // message's Content-Ids.
    if (m_current_item_id != message_id) {
        return;
    }
    for (const auto& att : m_current_detail.attachments) {
        if (att.index == index && !att.content_id.isEmpty()) {
            // Cache by Content-Id so the HTML builder can inline as data URI.
            m_inline_images.insert(att.content_id, attachment_data);
            // Coalesce: multiple inline images commonly arrive in rapid
            // succession -- debounce the full-HTML repaint so we only
            // re-parse once per burst.
            m_redraw_timer->start();
            return;
        }
    }
}

void EmailInspectorPanel::onAttachmentContentFailed(uint64_t message_id,
                                                    int index,
                                                    const QString& error) {
    if (m_dialog_active) {
        return;
    }
    // Symmetric to the save branch of onAttachmentContentReady: count the failure only
    // against the exact attachment this batch requested. recordError refuses any ref the
    // batch is not waiting on, so an unrelated controller error can neither inflate the
    // failed count nor complete the batch early. A non-save failure (e.g. an inline CID
    // image that could not be fetched) simply is not outstanding and is ignored here.
    const sak::AttachmentRef ref{.message_id = message_id, .index = index};
    if (!m_batch_save.recordError(ref)) {
        return;
    }
    Q_EMIT logOutput(tr("Attachment save error (message %1 index %2): %3")
                         .arg(message_id)
                         .arg(index)
                         .arg(error));
    finishAttachmentBatchIfComplete();
}

void EmailInspectorPanel::onSearchHit(sak::EmailSearchHit hit) {
    if (!m_showing_search_results) {
        return;
    }
    const QSignalBlocker blocker(m_item_list);
    const int row = m_item_list->rowCount();
    m_item_list->insertRow(row);
    m_item_list->setItem(row,
                         ColSelect,
                         makeEmailSelectItem(hit.item_node_id, tr("Select email for export")));

    auto* subject_cell = new QTableWidgetItem(hit.subject);
    subject_cell->setData(Qt::UserRole, QVariant::fromValue(hit.item_node_id));
    // The folder path comes from the mail file: the tooltip shows it as written.
    subject_cell->setToolTip(
        plainToolTip(tr("Found in %1 (%2)").arg(hit.folder_path, hit.match_field)));
    m_item_list->setItem(row, ColSubject, subject_cell);

    m_item_list->setItem(row, ColFrom, new QTableWidgetItem(hit.sender));
    m_item_list->setItem(row, ColDate, new QTableWidgetItem(hit.date.toString(Qt::ISODate)));
    m_item_list->setItem(row, ColSize, new QTableWidgetItem());

    auto* type_cell = new QTableWidgetItem(itemTypeLabel(hit.item_type));
    type_cell->setIcon(itemTypeQIcon(hit.item_type));
    m_item_list->setItem(row, ColType, type_cell);
}

void EmailInspectorPanel::onSearchComplete(int total_hits) {
    finishSearchResults(total_hits);
    // "results", as the item list's count says: "3 search results" stood beside "3 hits",
    // and one result read "1 hits" (review 4, Y20).
    updateStatusBar(
        tr("Search complete: %1").arg(countOf(total_hits, tr("result"), tr("results"))));
}

void EmailInspectorPanel::onSearchCancelled(int partial_hits) {
    finishSearchResults(partial_hits);
    // A user-initiated cancel is not a failure, but the results ARE partial -- the words say so,
    // in the caution colour, so it never reads as a clean "Search complete".
    updateStatusBar(tr("Search cancelled: %1")
                        .arg(countOf(partial_hits, tr("partial result"), tr("partial results"))),
                    StatusTone::Warning);
}

void EmailInspectorPanel::onExportStarted(int total) {
    Q_EMIT progressUpdate(0, total);
    updateStatusBar(tr("Exporting %1 items...").arg(total));
}

void EmailInspectorPanel::onExportProgress(int done, int total, qint64 /*bytes*/) {
    Q_EMIT progressUpdate(done, total);
}

void EmailInspectorPanel::onExportComplete(sak::EmailExportResult result) {
    // The bar goes, as it did beside the panel's own status line: the result says how it ended.
    Q_EMIT progressReset();
    if (result.items_failed > 0 || !result.errors.isEmpty()) {
        // A partial or failed export must not read as a clean success. Surface the failed
        // count and every recorded error, in the error colour, instead of "Export complete".
        updateStatusBar(tr("Export INCOMPLETE: %1 exported, %2 failed (to %3)")
                            .arg(result.items_exported)
                            .arg(result.items_failed)
                            .arg(result.export_path),
                        StatusTone::Error);
        Q_EMIT logOutput(tr("Export INCOMPLETE: %1 exported, %2 failed (%3 bytes)")
                             .arg(result.items_exported)
                             .arg(result.items_failed)
                             .arg(formatBytes(result.total_bytes)));
        for (const QString& err : result.errors) {
            Q_EMIT logOutput(tr("  Export error: %1").arg(err));
        }
        return;
    }
    const QString exported = countOf(result.items_exported, tr("item"), tr("items"));
    updateStatusBar(tr("Export complete: %1 to %2").arg(exported, result.export_path));
    Q_EMIT logOutput(tr("Exported %1 (%2)").arg(exported, formatBytes(result.total_bytes)));
    if (!result.notes.isEmpty()) {
        // Everything was written, and not everything came across exactly. Say so where it shows.
        updateStatusBar(tr("Export complete: %1 to %2, with %3 in the log")
                            .arg(exported,
                                 result.export_path,
                                 countOf(result.notes.size(), tr("note"), tr("notes"))),
                        StatusTone::Warning);
        for (const QString& note : result.notes) {
            Q_EMIT logOutput(tr("  Export note: %1").arg(note));
        }
    }
}

void EmailInspectorPanel::onErrorOccurred(QString message) {
    // A folder fetch may have failed: clear any loading overlay so the item list is
    // never left showing a loading message after the operation ended in error.
    m_item_empty_state->clearLoading();
    updateStatusBar(tr("Error: %1").arg(message), StatusTone::Error);
    sak::logError("Email Tools: {}", message.toStdString());
    Q_EMIT logOutput(tr("Error: %1").arg(message));

    // A save batch's per-attachment failures arrive on the identity-carrying
    // attachmentContentFailed signal (onAttachmentContentFailed), not here. This generic
    // error names no attachment, so charging it to the batch would count an unrelated
    // failure as a save failure -- exactly the miscount this replaces. Every issued
    // request still resolves (ready or failed), so the batch never latches.
}

// MBOX-specific handlers
void EmailInspectorPanel::onMboxOpened(int message_count) {
    m_close_button->setEnabled(true);
    m_search_edit->setEnabled(true);
    m_search_button->setEnabled(true);
    m_export_emails_button->setEnabled(true);
    m_contacts_button->setEnabled(false);
    m_calendar_button->setEnabled(false);
    m_attachments_button->setEnabled(true);
    m_filter_button->setEnabled(true);

    // For MBOX, create a single root folder item. Its folder id is 0, which the PST
    // paging path treats as "no folder selected"; m_mbox_active tells reloadCurrentPage
    // that 0 is a real, loadable folder here so clicking the Inbox loads messages.
    m_mbox_active = true;
    // One folder holding everything, so the Attachments Browser and "Export ALL" see the same
    // shape of mailbox whichever kind of file is open.
    sak::PstFolder mailbox;
    mailbox.display_name = tr("Inbox");
    mailbox.content_count = message_count;
    m_cached_folder_tree = {mailbox};
    m_folder_tree->clear();
    auto* root = new QTreeWidgetItem(m_folder_tree);
    root->setText(0, tr("Inbox (%1 messages)").arg(message_count));
    root->setData(0, Qt::UserRole, QVariant::fromValue<uint64_t>(0));
    m_folder_tree->expandAll();

    updateStatusBar(tr("Opened MBOX: %1 messages").arg(message_count));
}

void EmailInspectorPanel::onMboxMessagesLoaded(QVector<sak::MboxMessage> messages, int total) {
    // Terminal handler for the MBOX item-list fetch: lift the loading overlay.
    m_item_empty_state->clearLoading();
    if (m_dialog_active || m_showing_search_results) {
        return;
    }
    m_item_list->setSortingEnabled(false);
    m_item_list->setUpdatesEnabled(false);
    const QSignalBlocker blocker(m_item_list);

    m_current_total = total;

    // Filter only messages with no subject, no sender AND no attachments -- empty MBOX
    // delimiters. A message that carries attachments (or a subject/sender) is real
    // forensic content and stays visible even when the remaining headers are blank.
    QVector<int> visible_indices;
    visible_indices.reserve(messages.size());
    for (int idx = 0; idx < messages.size(); ++idx) {
        const auto& msg = messages.at(idx);
        if (!msg.subject.trimmed().isEmpty() || !msg.from.trimmed().isEmpty() ||
            msg.has_attachments) {
            visible_indices.append(idx);
        }
    }

    const int count = static_cast<int>(visible_indices.size());
    m_item_list->setRowCount(count);
    for (int row = 0; row < count; ++row) {
        const auto& msg = messages.at(visible_indices.at(row));
        // Identify the row by the message's absolute index in the MBOX file, NOT by its
        // position within this page's vector. visible_indices holds offsets into the
        // current page after blank-message filtering, so on any page beyond the first --
        // and on any page where a blank message was filtered out -- that offset addresses
        // a different message than the user selected. Opening, exporting or saving
        // attachments then acted on the wrong email.
        const auto message_id = static_cast<uint64_t>(msg.message_index);
        m_item_list->setItem(row,
                             ColSelect,
                             makeEmailSelectItem(message_id, tr("Select email for export")));

        auto* subject_cell = new QTableWidgetItem(msg.subject);
        subject_cell->setData(Qt::UserRole, QVariant::fromValue<uint64_t>(message_id));
        m_item_list->setItem(row, ColSubject, subject_cell);

        m_item_list->setItem(row, ColFrom, new QTableWidgetItem(msg.from));
        m_item_list->setItem(row, ColDate, new QTableWidgetItem(msg.date.toString(Qt::ISODate)));
        m_item_list->setItem(row, ColSize, new QTableWidgetItem(formatBytes(msg.message_size)));

        auto* type_cell = new QTableWidgetItem(tr("Email"));
        type_cell->setIcon(itemTypeQIcon(sak::EmailItemType::Email));
        if (msg.has_attachments) {
            type_cell->setToolTip(tr("Has attachments"));
        }
        m_item_list->setItem(row, ColType, type_cell);
    }
    m_item_list->setUpdatesEnabled(true);
    m_item_list->setSortingEnabled(true);
    updateItemListHeaderCheckState();
    // Blanks removed from THIS page only. `total` counts the whole store across every
    // page, so total-count would mislabel every other page's messages as "blank filtered".
    const int filtered = static_cast<int>(messages.size()) - count;
    QString label = tr("%1 messages (showing %2)").arg(total).arg(count);
    if (filtered > 0) {
        label += tr("  [%1 blank filtered]").arg(filtered);
    }
    showItemCount(label);
    updatePageControls();
}

void EmailInspectorPanel::onMboxMessageDetailLoaded(sak::MboxMessageDetail detail) {
    if (m_dialog_active) {
        return;
    }
    // New message -- the per-message inline/remote image caches and any pending coalesced
    // redraw belong to the PREVIOUS message. Without clearing them a matching Content-Id or
    // URL would render bytes from the message just closed.
    m_inline_images.clear();
    m_remote_images.clear();
    cancelRemoteFetches();
    m_redraw_timer->stop();

    // Commit the identity the response carries (attachment saves read it) and keep the full
    // body + headers in m_current_detail so the HTML/Images toggles -- which re-render from
    // m_current_detail -- do not lose the body, exactly as the PST path does. Without this
    // the MBOX flow left m_current_detail at stale PST values, so Save Attachment(s) and the
    // toggles acted on a previously-selected PST message.
    m_current_item_id = static_cast<uint64_t>(detail.message_index);
    sak::PstItemDetail normalized;
    normalized.node_id = *m_current_item_id;
    normalized.item_type = sak::EmailItemType::Email;
    normalized.subject = detail.subject;
    normalized.body_plain = detail.body_plain;
    normalized.body_html = detail.body_html;
    normalized.transport_headers = detail.raw_headers;
    normalized.attachments = detail.attachments;
    m_current_detail = normalized;

    displayItemDetail(m_current_detail);
    displayAttachments(detail.attachments);

    // MBOX carries no MAPI properties. Clear the properties tab rather than leave it under a
    // previously opened PST message's identity.
    m_properties_item_id.reset();
    displayProperties({});

    // Request inline CID image attachments (mirrors the PST path) so cid: images render once
    // their bytes arrive; always requested regardless of the HTML toggle so flipping it later
    // needs no re-fetch.
    if (!detail.body_html.isEmpty()) {
        for (const auto& attachment : detail.attachments) {
            if (!attachment.content_id.isEmpty()) {
                m_controller->loadAttachmentContent(*m_current_item_id, attachment.index);
            }
        }
        if (m_show_images) {
            fetchRemoteImages(detail.body_html);
        }
    }
}

// ============================================================================
// Helpers
// ============================================================================

void EmailInspectorPanel::setOperationRunning(bool running) {
    m_open_button->setEnabled(!running);
    // Show+enable the Stop control on the running edge; hide+disable it on EVERY terminal
    // edge (success, error, or the cancel itself all reach here via onStateChanged(Idle)),
    // so the cancel is never stranded enabled after the operation ends.
    m_cancel_operation_button->setVisible(running);
    m_cancel_operation_button->setEnabled(running);
    // The main window's status-bar bar: busy while running, gone at every end, as the panel's
    // own bar was.
    if (running) {
        Q_EMIT progressUpdate(0, 0);
    } else {
        Q_EMIT progressReset();
    }
}

namespace {
// Upper bound on folder-tree items built from an untrusted PST/OST hierarchy. A real
// mailbox has at most a few hundred folders; the cap only trips on a hostile store
// declaring an unbounded breadth/depth, and stops it from exhausting UI-thread memory.
constexpr int kMaxFolderTreeNodes = 50'000;
}  // namespace

// static
// The visible top-level folders in display order: hidden (non-mail) folders dropped, the
// rest sorted by folder priority then case-insensitive name. Returned pointers alias into
// `source`, which must outlive them.
QVector<const sak::PstFolder*> EmailInspectorPanel::sortedVisibleFolders(
    const QVector<sak::PstFolder>& source) {
    QVector<const sak::PstFolder*> sorted;
    sorted.reserve(source.size());
    for (const auto& folder : source) {
        if (showsInTree(folder)) {
            sorted.append(&folder);
        }
    }
    std::ranges::sort(
        sorted,

        [](const sak::PstFolder* lhs, const sak::PstFolder* rhs) {
            const int order_lhs = folderSortOrder(lhs->display_name, lhs->container_class);
            const int order_rhs = folderSortOrder(rhs->display_name, rhs->container_class);
            if (order_lhs != order_rhs) {
                return order_lhs < order_rhs;
            }
            return lhs->display_name.compare(rhs->display_name, Qt::CaseInsensitive) < 0;
        });
    return sorted;
}

void EmailInspectorPanel::populateFolderTree(const sak::PstFolderTree& tree) {
    // A PST/OST folder tree is being built, so an MBOX is not open.
    m_mbox_active = false;
    m_folder_tree_budget = kMaxFolderTreeNodes;
    m_folder_tree->clear();
    m_contact_folder_ids.clear();
    m_calendar_folder_ids.clear();

    // Find IPM_SUBTREE to show user-facing folders at the top level.
    const sak::PstFolder* ipm = findIpmSubtree(tree);

    const auto& source = (ipm != nullptr && !ipm->children.isEmpty()) ? ipm->children : tree;

    // Collect contacts/calendar folder IDs before filtering
    for (const auto& folder : source) {
        collectSpecialFolderIds(folder);
    }

    // Folders to show at the top level, hidden ones dropped and the rest in display order.
    const QVector<const sak::PstFolder*> sorted = sortedVisibleFolders(source);

    for (const auto* folder : sorted) {
        if (m_folder_tree_budget <= 0) {
            break;
        }
        auto* item = new QTreeWidgetItem(m_folder_tree);
        --m_folder_tree_budget;
        item->setIcon(0, folderIcon(folder->display_name));
        setFolderItemText(item, *folder, &m_store_info);
        item->setData(0, Qt::UserRole, QVariant::fromValue(folder->node_id));
        for (const auto& child : folder->children) {
            addFolderToTree(item, child);
        }
    }
    addFoldersOutsideMailTree(tree);
    if (m_folder_tree_budget <= 0) {
        logMessage(tr("Folder tree truncated: too many folders in this store"));
    }
    m_folder_tree->expandToDepth(0);
}

void EmailInspectorPanel::addFoldersOutsideMailTree(const sak::PstFolderTree& tree) {
    const QVector<const sak::PstFolder*> outside = sak::foldersWithMailOutsideMailTree(tree);
    if (outside.isEmpty() || m_folder_tree_budget <= 0) {
        return;
    }
    auto* group = new QTreeWidgetItem(m_folder_tree);
    --m_folder_tree_budget;
    group->setIcon(0, folderIcon(QString()));
    group->setText(0, tr("Other Folders"));
    group->setToolTip(0, tr("Folders outside the mailbox's own folders that hold email"));
    for (const sak::PstFolder* folder : outside) {
        if (m_folder_tree_budget <= 0) {
            return;
        }
        auto* item = new QTreeWidgetItem(group);
        --m_folder_tree_budget;
        item->setIcon(0, folderIcon(folder->display_name));
        setFolderItemText(item, *folder, nullptr);
        item->setData(0, Qt::UserRole, QVariant::fromValue(folder->node_id));
    }
}

void EmailInspectorPanel::addFolderToTree(QTreeWidgetItem* parent, const sak::PstFolder& folder) {
    if (!showsInTree(folder)) {
        return;
    }
    if (m_folder_tree_budget <= 0) {
        return;
    }
    auto* item = new QTreeWidgetItem(parent);
    --m_folder_tree_budget;
    item->setIcon(0, folderIcon(folder.display_name));
    setFolderItemText(item, folder, nullptr);
    item->setData(0, Qt::UserRole, QVariant::fromValue(folder.node_id));
    for (const auto& child : folder.children) {
        addFolderToTree(item, child);
    }
}

// static
const sak::PstFolder* EmailInspectorPanel::findIpmSubtree(const QVector<sak::PstFolder>& folders) {
    return sak::findIpmSubtree(folders);
}

// static
QString EmailInspectorPanel::folderLabel(const sak::PstFolder& folder,
                                         const sak::PstFileInfo* store) {
    if (!folder.display_name.trimmed().isEmpty()) {
        return folder.display_name;
    }
    if (store == nullptr) {
        return tr(email::kNamelessFolderLabel);
    }
    // A nameless top-level folder stands for the store: its display name, else its file name.
    if (!store->display_name.trimmed().isEmpty()) {
        return store->display_name;
    }
    const QString file_name = QFileInfo(store->file_path).fileName();
    return file_name.isEmpty() ? tr(email::kNamelessFolderLabel) : file_name;
}

// static
void EmailInspectorPanel::setFolderItemText(QTreeWidgetItem* item,
                                            const sak::PstFolder& folder,
                                            const sak::PstFileInfo* store) {
    const QString text =
        QStringLiteral("%1 (%2)").arg(folderLabel(folder, store)).arg(folder.content_count);
    item->setText(0, text);
    item->setData(0, Qt::AccessibleTextRole, text);
    // "(no name)" in italics, so it does not read as a folder called that.
    QFont font = item->font(0);
    font.setItalic(store == nullptr && folder.display_name.trimmed().isEmpty());
    item->setFont(0, font);
}

// static
QIcon EmailInspectorPanel::folderIcon(const QString& name) {
    const QString lower = name.toLower();
    if (lower == QLatin1String("inbox")) {
        return themedGlyphIcon(QStringLiteral(":/icons/icons/icons8-inbox.svg"));
    }
    if (lower == QLatin1String("sent items")) {
        return themedGlyphIcon(QStringLiteral(":/icons/icons/icons8-sent.svg"));
    }
    if (lower == QLatin1String("drafts")) {
        return themedGlyphIcon(QStringLiteral(":/icons/icons/icons8-edit-file.svg"));
    }
    if (lower == QLatin1String("deleted items")) {
        return themedGlyphIcon(QStringLiteral(":/icons/icons/icons8-trash.svg"));
    }
    if (lower == QLatin1String("junk email")) {
        return themedGlyphIcon(QStringLiteral(":/icons/icons/icons8-spam.svg"));
    }
    if (lower == QLatin1String("outbox")) {
        return themedGlyphIcon(QStringLiteral(":/icons/icons/icons8-clock.svg"));
    }
    if (lower == QLatin1String("archive")) {
        return themedGlyphIcon(QStringLiteral(":/icons/icons/icons8-folder.svg"));
    }
    return themedGlyphIcon(QStringLiteral(":/icons/icons/icons8-folder.svg"));
}

// static
int EmailInspectorPanel::folderSortOrder(const QString& name, const QString& /*container_class*/) {
    // Priority ordering for common Outlook folders.
    // Lower number = appears higher in the folder tree.
    if (name.compare(QLatin1String("Inbox"), Qt::CaseInsensitive) == 0) {
        return 0;
    }
    if (name.compare(QLatin1String("Drafts"), Qt::CaseInsensitive) == 0) {
        return 1;
    }
    if (name.compare(QLatin1String("Sent Items"), Qt::CaseInsensitive) == 0) {
        return kFolderSortSentItems;
    }
    if (name.compare(QLatin1String("Deleted Items"), Qt::CaseInsensitive) == 0) {
        return kFolderSortDeletedItems;
    }
    if (name.compare(QLatin1String("Archive"), Qt::CaseInsensitive) == 0) {
        return kFolderSortArchive;
    }
    if (name.compare(QLatin1String("Junk Email"), Qt::CaseInsensitive) == 0) {
        return kFolderSortJunkEmail;
    }
    if (name.compare(QLatin1String("Outbox"), Qt::CaseInsensitive) == 0) {
        return kFolderSortOutbox;
    }
    return kFolderSortUserFolder;
}

// static
bool EmailInspectorPanel::isHiddenFolder(const QString& name, const QString& container_class) {
    // Tasks, notes and journal entries are browsed here like mail, with their own preview.
    // Everything else that is not mail stays out: contacts and calendars have their own windows,
    // and the mail definition is shared with the "Export ALL Mail Folders" walk.
    return !sak::isMailFolder(name, container_class) &&
           !sak::isTaskNoteOrJournalFolder(name, container_class);
}

// static
bool EmailInspectorPanel::showsInTree(const sak::PstFolder& folder) {
    return !isHiddenFolder(folder.display_name, folder.container_class) ||
           sak::holdsSystemFolderEmails(folder);
}

void EmailInspectorPanel::collectSpecialFolderIds(const sak::PstFolder& folder) {
    if (folder.container_class.startsWith(QLatin1String("IPF.Contact"))) {
        m_contact_folder_ids.append(folder.node_id);
    }
    if (folder.container_class.startsWith(QLatin1String("IPF.Appointment"))) {
        m_calendar_folder_ids.append(folder.node_id);
    }
    for (const auto& child : folder.children) {
        collectSpecialFolderIds(child);
    }
}

void EmailInspectorPanel::onScanForFilesClicked() {
    EmailFileScannerDialog dialog(this);
    // The scan's count goes to the main window's status bar, as this panel's own status does.
    connect(
        &dialog, &EmailFileScannerDialog::statusMessage, this, &EmailInspectorPanel::statusMessage);
    if (dialog.exec() == QDialog::Accepted) {
        const QString path = dialog.selectedFilePath();
        if (!path.isEmpty()) {
            openMailFile(path);
        }
    }
}

void EmailInspectorPanel::onContactsClicked() {
    if (m_contact_folder_ids.isEmpty()) {
        sak::showInformationLogged(this,
                                   tr("No Contacts"),
                                   tr("No contact folders were found in this file."));
        return;
    }
    m_dialog_active = true;
    disconnectDialogSignals();
    EmailContactsDialog dialog(m_controller.get(), m_contact_folder_ids, this);
    dialog.exec();
    reconnectDialogSignals();
    m_dialog_active = false;
}

void EmailInspectorPanel::onCalendarClicked() {
    if (m_calendar_folder_ids.isEmpty()) {
        sak::showInformationLogged(this,
                                   tr("No Calendar"),
                                   tr("No calendar folders were found in this file."));
        return;
    }
    m_dialog_active = true;
    disconnectDialogSignals();
    EmailCalendarDialog dialog(m_controller.get(), m_calendar_folder_ids, this);
    dialog.exec();
    reconnectDialogSignals();
    m_dialog_active = false;
}

void EmailInspectorPanel::populateItemList(const QVector<sak::PstItemSummary>& items) {
    m_item_list->setSortingEnabled(false);
    m_item_list->setUpdatesEnabled(false);
    const QSignalBlocker blocker(m_item_list);

    const int count = static_cast<int>(items.size());
    m_item_list->setRowCount(count);
    for (int row = 0; row < count; ++row) {
        const auto& item = items.at(row);

        m_item_list->setItem(row,
                             ColSelect,
                             makeEmailSelectItem(item.node_id, tr("Select email for export")));

        auto* subject_cell = new QTableWidgetItem(item.subject);
        subject_cell->setData(Qt::UserRole, QVariant::fromValue(item.node_id));
        m_item_list->setItem(row, ColSubject, subject_cell);

        m_item_list->setItem(row, ColFrom, new QTableWidgetItem(item.sender_name));
        m_item_list->setItem(row, ColDate, new QTableWidgetItem(item.date.toString(Qt::ISODate)));
        m_item_list->setItem(row, ColSize, new QTableWidgetItem(formatBytes(item.size_bytes)));

        auto* type_cell = new QTableWidgetItem(itemTypeLabel(item.item_type));
        type_cell->setIcon(itemTypeQIcon(item.item_type));
        if (item.has_attachments) {
            type_cell->setToolTip(tr("Has attachments"));
        }
        m_item_list->setItem(row, ColType, type_cell);
    }
    m_item_list->setUpdatesEnabled(true);
    m_item_list->setSortingEnabled(true);
    updateItemListHeaderCheckState();
}

void EmailInspectorPanel::displayNoteDetail(const sak::PstItemDetail& detail) {
    static const std::array<const char*, 5> kNoteColors = {
        ui::kColorNoteBlue,
        ui::kColorNoteGreen,
        ui::kColorNotePink,
        ui::kColorNoteYellow,
        ui::kColorNoteGray,
    };
    constexpr int kNoteColorCount = 5;
    const int color_idx = (detail.note_color >= 0 && detail.note_color < kNoteColorCount)
                              ? detail.note_color
                              : kDefaultNoteColorIndex;
    const QString html = QString::fromLatin1(ui::kHtmlNoteDetailTemplate)
                             .arg(ui::kHtmlDetailLargePaddingPx)
                             .arg(ui::htmlColor(QLatin1String(kNoteColors[color_idx])))
                             .arg(ui::kCssRadiusLargePx)
                             .arg(ui::kHtmlNoteMinHeightPx)
                             .arg(QString::fromLatin1(ui::kColorTextHeading))
                             .arg(detail.subject.toHtmlEscaped())
                             .arg(QString::fromLatin1(ui::kColorTextBody))
                             .arg(detail.body_plain.toHtmlEscaped());
    // S.A.K.'s own card around the escaped subject and plain text: no message markup in it.
    m_preview->showHostHtml(html);
    m_headers_browser->setPlainText(tr("No transport headers available"));
}

namespace {

// Requests per message: a message cannot open unbounded fetches.
constexpr int kMaxRemoteImageRequests = 64;

}  // namespace

void EmailInspectorPanel::cancelRemoteFetches() {
    if (m_remote_fetch != nullptr) {
        m_remote_fetch->cancelAll();
    }
}

void EmailInspectorPanel::fetchRemoteImages(const QString& body_html) {
    if (m_remote_fetch == nullptr) {
        // The hardened fetch (email_remote_image_fetch.h): public addresses only, pinned to the
        // checked address, no cookies or credentials, capped while streaming, timed, real images
        // only. Only while the Images switch is on.
        m_remote_fetch = new email_remote::RemoteImageFetcher(this);
        connect(m_remote_fetch,
                &email_remote::RemoteImageFetcher::imageFetched,
                this,
                [this](std::uint64_t message_id, const QString& url, const QByteArray& bytes) {
                    if (m_current_detail.node_id != message_id) {
                        return;
                    }
                    m_remote_images.insert(url, bytes);
                    m_redraw_timer->start();
                });
        connect(m_remote_fetch,
                &email_remote::RemoteImageFetcher::imageRefused,
                this,
                [this](std::uint64_t message_id, const QString& url, const QString& reason) {
                    if (m_current_detail.node_id != message_id) {
                        return;
                    }
                    m_remote_images.remove(url);
                    logMessage(tr("An image in this email was not fetched (%1): %2")
                                   .arg(web_host::quotedUrl(QUrl(url)), reason));
                });
    }
    for (const QString& src : email_preview::remoteImageSources(body_html)) {
        if (m_remote_images.contains(src)) {
            continue;
        }
        if (m_remote_images.size() >= kMaxRemoteImageRequests) {
            break;
        }
        // Reserve the slot so a repeated address is fetched once.
        m_remote_images.insert(src, {});
        m_remote_fetch->fetch(m_current_detail.node_id, src);
    }
}

void EmailInspectorPanel::displayItemDetail(const sak::PstItemDetail& detail) {
    if (detail.item_type == sak::EmailItemType::StickyNote) {
        displayNoteDetail(detail);
        return;
    }
    // Mail, RSS, conversation history, tasks and journal entries. The pane shows message markup
    // only in the web host's UNTRUSTED view, and text otherwise; the HTML switch is authoritative
    // for a message (no cross-format fallback).
    m_preview->showMessage(sak::email_preview::inputFor(
        detail, m_inline_images, m_remote_images, m_show_html, m_show_images));
    if (detail.item_type != sak::EmailItemType::JournalEntry &&
        !detail.transport_headers.isEmpty()) {
        m_headers_browser->setPlainText(detail.transport_headers);
    } else {
        m_headers_browser->setPlainText(tr("No transport headers available"));
    }
}

void EmailInspectorPanel::displayProperties(const QVector<sak::MapiProperty>& props) {
    m_properties_table->setSortingEnabled(false);
    m_properties_table->setUpdatesEnabled(false);
    const QSignalBlocker blocker(m_properties_table);
    const int count = static_cast<int>(props.size());
    m_properties_table->setRowCount(count);
    for (int row = 0; row < count; ++row) {
        const auto& prop = props.at(row);
        m_properties_table->setItem(row, 0, new QTableWidgetItem(prop.property_name));
        const QString display = prop.display_value.isEmpty() ? QStringLiteral("<empty>")
                                                             : prop.display_value;
        m_properties_table->setItem(row, 1, new QTableWidgetItem(display));
    }
    m_properties_table->setUpdatesEnabled(true);
    m_properties_table->setSortingEnabled(true);
}

void EmailInspectorPanel::displayAttachments(const QVector<sak::PstAttachmentInfo>& attachments) {
    m_attachments_table->setSortingEnabled(false);
    m_attachments_table->setUpdatesEnabled(false);
    const QSignalBlocker blocker(m_attachments_table);
    const int count = static_cast<int>(attachments.size());
    m_attachments_table->setRowCount(count);
    for (int row = 0; row < count; ++row) {
        const auto& att = attachments.at(row);
        const QString name = att.long_filename.isEmpty() ? att.filename : att.long_filename;
        m_attachments_table->setItem(row,
                                     kAttachmentTableColumnFilename,
                                     new QTableWidgetItem(name));
        m_attachments_table->setItem(row,
                                     kAttachmentTableColumnSize,
                                     new QTableWidgetItem(formatBytes(att.size_bytes)));
        m_attachments_table->setItem(row,
                                     kAttachmentTableColumnMimeType,
                                     new QTableWidgetItem(att.mime_type));
        m_attachments_table->setItem(row,
                                     kAttachmentTableColumnContentId,
                                     new QTableWidgetItem(att.content_id));
    }
    m_attachments_table->setUpdatesEnabled(true);
    m_attachments_table->setSortingEnabled(true);
    // Never unlock the save controls while a batch is still running: a second
    // batch started now would interleave its arrivals with the first one's.
    setAttachmentSaveControlsEnabled(!attachments.isEmpty() && !m_batch_save.isActive());
}

void EmailInspectorPanel::setAttachmentSaveControlsEnabled(bool enabled) {
    m_save_attachment_button->setEnabled(enabled);
    m_save_all_attachments_button->setEnabled(enabled);
}

void EmailInspectorPanel::updateFileInfoBar(const sak::PstFileInfo& info) {
    if (info.total_items == 0) {
        // A store can be whole and hold nothing, as a group-mail cache often does.
        updateStatusBar(tr("%1: this file opened and holds no messages").arg(info.display_name));
        m_item_empty_state->setEmptyText(tr("This file holds no messages"));
        return;
    }
    updateStatusBar(QStringLiteral("%1 - %2 - %3 items")
                        .arg(info.display_name)
                        .arg(formatBytes(info.file_size_bytes))
                        .arg(info.total_items));
}

void EmailInspectorPanel::updateStatusBar(const QString& message, StatusTone tone) {
    // The panel's status in the main window's status bar while Email Tools shows this sub-tab; a
    // warning or an error keeps its colour there, as it had on the panel's own status line.
    // The text goes to PanelChrome as written: the status strip draws it as text and shows its
    // tooltip through ui::asLiteralRichText, so the store's and folders' names from the mail file
    // are never read as markup (escaping it here as well showed the tooltip's escapes).
    PanelChrome::of(this)->setPrimary(message, {}, tone);
    Q_EMIT statusMessage(message, kTimerStatusDefaultMs);
}

void EmailInspectorPanel::showItemCount(const QString& text) {
    PanelChrome::of(this)->setSecondary(QString::fromLatin1(kItemCountStatusKey), text);
}

void EmailInspectorPanel::logMessage(const QString& message) {
    Q_EMIT logOutput(message);
}

QIcon EmailInspectorPanel::itemTypeQIcon(sak::EmailItemType type) {
    switch (type) {
    case sak::EmailItemType::Email:
        return QIcon(QStringLiteral(":/icons/icons/icons8-sent.svg"));
    case sak::EmailItemType::Contact:
        return QIcon(QStringLiteral(":/icons/icons/icons8-address-book.svg"));
    case sak::EmailItemType::Calendar:
        return QIcon(QStringLiteral(":/icons/icons/icons8-calendar.svg"));
    case sak::EmailItemType::Task:
        return QIcon(QStringLiteral(":/icons/icons/icons8-edit-file.svg"));
    case sak::EmailItemType::StickyNote:
        return QIcon(QStringLiteral(":/icons/icons/icons8-star.svg"));
    case sak::EmailItemType::JournalEntry:
        return QIcon(QStringLiteral(":/icons/icons/icons8-source.svg"));
    case sak::EmailItemType::DistList:
        return QIcon(QStringLiteral(":/icons/icons/icons8-address-book.svg"));
    case sak::EmailItemType::MeetingRequest:
        return QIcon(QStringLiteral(":/icons/icons/icons8-calendar.svg"));
    default:
        return QIcon(QStringLiteral(":/icons/icons/icons8-folder.svg"));
    }
}

QString EmailInspectorPanel::itemTypeLabel(sak::EmailItemType type) {
    switch (type) {
    case sak::EmailItemType::Email:
        return tr("Email");
    case sak::EmailItemType::Contact:
        return tr("Contact");
    case sak::EmailItemType::Calendar:
        return tr("Calendar");
    case sak::EmailItemType::Task:
        return tr("Task");
    case sak::EmailItemType::StickyNote:
        return tr("Note");
    case sak::EmailItemType::JournalEntry:
        return tr("Journal");
    case sak::EmailItemType::DistList:
        return tr("Dist List");
    case sak::EmailItemType::MeetingRequest:
        return tr("Meeting");
    default:
        return tr("Unknown");
    }
}

bool EmailInspectorPanel::isBlankItem(const sak::PstItemSummary& /*item*/) {
    // Retained as a non-filtering hook for API compatibility. Row filtering
    // is no longer needed: the PST parser now enumerates only live rows from
    // the TCROWID BTH (MS-PST section 2.3.4.3.1), so stale/deleted/padding slots
    // never reach the GUI in the first place.
    return false;
}

void EmailInspectorPanel::applyPageSize() {
    // Folder id 0 is "nothing selected" in a PST or OST, but it is an MBOX's one real folder.
    if (m_current_folder_id == 0 && !m_mbox_active) {
        return;
    }
    m_current_page = 0;
    reloadCurrentPage();
}

void EmailInspectorPanel::reloadCurrentPage() {
    // Folder id 0 means "no folder selected" for a PST/OST store, but it is the MBOX
    // root's real id. Only bail on 0 when no MBOX is open, otherwise the MBOX message
    // list can never load.
    if (m_current_folder_id == 0 && !m_mbox_active) {
        return;
    }
    // Leaving the results for a folder, unless the search is still running: the controller then
    // refuses this load, and the hits still on their way belong in the list.
    if (m_controller->currentState() != EmailInspectorController::State::Searching) {
        m_showing_search_results = false;
        m_item_empty_state->setEmptyText(m_controller->fileInfo().total_items == 0
                                             ? tr("This file holds no messages")
                                             : tr("This folder is empty"));
    }
    m_item_empty_state->setLoading(tr("Loading folder contents..."));
    const int page_size = currentPageSize();
    m_controller->loadFolderItems(m_current_folder_id, m_current_page * page_size, page_size);
}

int EmailInspectorPanel::currentPageSize() const {
    const int raw = m_page_size_combo->currentText().toInt();
    return (raw > 0) ? raw : email::kMaxItemsPerLoad;
}

void EmailInspectorPanel::updatePageControls() {
    const int page_size = currentPageSize();
    const int max_page = (m_current_total > 0) ? (m_current_total - 1) / page_size : 0;
    const int total_pages = max_page + 1;
    m_prev_page_button->setEnabled(m_current_page > 0);
    m_next_page_button->setEnabled(m_current_page < max_page);
    if (m_current_total <= page_size) {
        m_page_label->setText(QString());
    } else {
        m_page_label->setText(tr("Page %1 of %2").arg(m_current_page + 1).arg(total_pages));
    }
}

QString EmailInspectorPanel::formatBytes(qint64 bytes) {
    // The application's one byte style. This class carried its own copy; five existed across
    // the tree, differing only in which unit got which precision.
    return sak::formatBytes(bytes);
}

}  // namespace sak
