// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ui_uniformity.cpp
/// @brief The measurable rules of docs/UI_STANDARD.md, read off every tab, sub-tab, dialog and
/// wizard page of the real application in both themes: field, button and row heights; layout
/// margins and spacing from the token scale; font sizes from the type scale; icon sizes; one
/// chevron set; no Unicode triangles in text; no status bar inside a panel; one footer row per
/// panel; full-row selection in multi-column views; same-row center alignment; and one group-box
/// look. The owner sent screenshot after screenshot of one-off inconsistencies (2026-11-19); each
/// rule here stops one family of them from coming back.
///
/// With SAK_THEME_SCREENSHOT_DIR set, every view is also saved there as
/// <theme>-<view>.png. With SAK_UI_AUDIT_REPORT set, every finding of every rule, and the measured
/// values each rule read, are written there as text, whether or not the rule fails.

#include "sak/busy_feedback.h"
#include "sak/button_label_layout.h"
#include "sak/config_manager.h"
#include "sak/detachable_log_window.h"
#include "sak/email_file_scanner_dialog.h"
#include "sak/field_height_policy.h"
#include "sak/field_label_policy.h"
#include "sak/file_explorer_breadcrumb.h"
#include "sak/file_explorer_style.h"
#include "sak/file_explorer_style_constants.h"
#include "sak/image_flasher_settings_dialog.h"
#include "sak/image_release_resolver.h"
#include "sak/item_view_rows.h"
#include "sak/layout_constants.h"
#include "sak/linux_iso_download_dialog.h"
#include "sak/linux_iso_downloader.h"
#include "sak/main_window.h"
#include "sak/path_view_policy.h"
#include "sak/style_constants.h"
#include "sak/user_profile_backup_wizard.h"
#include "sak/user_profile_restore_wizard.h"
#include "sak/windows11_theme.h"
#include "sak/windows_iso_download_dialog.h"
#include "sak/windows_iso_downloader.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QBoxLayout>
#include <QButtonGroup>
#include <QCalendarWidget>
#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListView>
#include <QMap>
#include <QMargins>
#include <QMenu>
#include <QPixmap>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSet>
#include <QSizeF>
#include <QSplitter>
#include <QStackedLayout>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStatusBar>
#include <QStyle>
#include <QStyleOption>
#include <QTabBar>
#include <QTableView>
#include <QTabWidget>
#include <QTextStream>
#include <QToolBar>
#include <QToolButton>
#include <QTreeView>
#include <QTreeWidget>
#include <QtTest/QtTest>
#include <QWizard>
#include <QWizardPage>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <string_view>
#include <vector>

namespace {

// -- The standard's measurable values (docs/UI_STANDARD.md) ---------------------------------

/// Every single-line field and the buttons on its row (UI_STANDARD.md, "Control heights").
constexpr int kStandardFieldHeight = 32;
/// A text button, a field-row button, a dialog button.
constexpr int kStandardButtonHeight = 32;
/// A command-bar button's inset from its edge to its ink, border and padding (lane L13b, batch 6:
/// 1 + 9 = 10), the P of the flyout width rule: P + icon + icon-to-chevron gap + chevron + P, 52 px
/// at 1x (coordinator, 2026-11-20; L13b's explorerCompactButtonWidthPx gives the same).
constexpr int kFlyoutPadding = sak::ui::kExplorerChromeButtonInsetXPx;
/// A compact button: an icon-only or glyph button in a dense row or a table cell.
constexpr int kCompactButtonHeight = 28;
/// The large action button an action card or a hero step carries.
constexpr int kLargeButtonHeight = 48;
/// Same-row center lines may differ by a rounding pixel.
constexpr int kRowCentreTolerancePx = 1;
/// The group-box title's center sits on the top border within a rounding pixel.
constexpr int kLegendCentreTolerancePx = 1;

constexpr int kHexBase = 16;
/// The larger icon sizes: a command-bar or ribbon icon, a list's large icon, a page header's.
constexpr int kIconLarge = 24;
constexpr int kIconCommand = 32;
constexpr int kIconHeader = 48;

/// The spacing scale: every layout margin and spacing is one of these (logical px).
const QSet<int>& spacingScale() {
    static const QSet<int> kScale = {0, 1, 2, 4, 6, 8, 10, 12, 16, 20, 24};
    return kScale;
}

/// The type scale in points: caption, note, body, subheader, section, title.
const QSet<int>& typeScale() {
    static const QSet<int> kScale = {sak::ui::kFontSizeSmall,
                                     sak::ui::kFontSizeNote,
                                     sak::ui::kFontSizeBody,
                                     sak::ui::kFontSizeStatus,
                                     sak::ui::kFontSizeSection,
                                     sak::ui::kFontSizeTitle};
    return kScale;
}

/// Icon sizes (logical px): indicator and chevron, compact, standard, tab and command, large.
const QSet<int>& iconScale() {
    static const QSet<int> kScale = {sak::ui::kUiIconTiny,
                                     sak::ui::kUiIconCompact,
                                     sak::ui::kUiIconSmall,
                                     sak::ui::kUiIconMedium,
                                     kIconLarge,
                                     kIconCommand,
                                     kIconHeader};
    return kScale;
}

/// The one chevron set: the outlined selector chevrons and their themed, on-tone and disabled
/// drawings.
bool isChevronSetImage(const QString& url) {
    static const QRegularExpression kChevron(QStringLiteral(
        R"((icons8-selector-chevron-(up|down|left|right)(-disabled)?(-dark|-on-tone)?)"
        R"(|branch-chevron-(right|down)(-dark)?)\.svg)"));
    return kChevron.match(url).hasMatch();
}

/// Geometric triangles and pointers (U+25B2-U+25C5) and the heavy angle quotes (U+276E/F).
bool isTriangleCodePoint(char32_t code) {
    constexpr char32_t kFirstTriangle = 0x25B2;
    constexpr char32_t kLastTriangle = 0x25C5;
    constexpr char32_t kHeavyLeftAngle = 0x276E;
    constexpr char32_t kHeavyRightAngle = 0x276F;
    return (code >= kFirstTriangle && code <= kLastTriangle) || code == kHeavyLeftAngle ||
           code == kHeavyRightAngle;
}

// -- Rule families ---------------------------------------------------------------------------

enum class Rule {
    FieldHeight,
    FieldText,
    ButtonHeight,
    RowCentre,
    LayoutTokens,
    TypeScale,
    IconSize,
    Chevrons,
    Triangles,
    PanelStatusBar,
    Footer,
    FullRowSelection,
    GroupBoxTitle,
    CentralRules,
    MultiPane,
    PathColumns,
    ColumnSizing,
    CheckableViews,
    CheckableSelectionBand,
    ActionLinks,
    ButtonGaps,
    IconButtonShape,
    IconPixmaps,
    FormLabels,
    Toggles,
    WizardInset,
    NativeFrame,
    ScreenFit,
    FieldLabels,
    /// Not a rule yet: every background a widget's own style sheet or palette sets, and every frame
    /// Qt draws natively (square corners), for the audit's surface-token list (owner, 2026-11-19).
    SurfaceInventory,
    /// Not a rule yet: the empty band between a page's last content and its footer, per view.
    EmptyBandInventory,
    /// Not a rule yet: every label drawn as a heading (bold or larger than body), with how it is
    /// drawn, for the audit's inventory of section headers. Reported, never asserted.
    HeaderInventory,
};

constexpr int kRuleCount = static_cast<int>(Rule::HeaderInventory) + 1;

/// How a rule family's test slot treats its findings.
enum class GateMode {
    /// Any finding fails the family's slot.
    Assert,
    /// The slot prints every finding (qInfo, "REPORT-ONLY") and passes. Needs a written reason.
    ReportOnly,
    /// Not a rule yet: written to the SAK_UI_AUDIT_REPORT file only, and no slot reads it.
    Inventory,
};

struct RuleFamily {
    Rule rule = Rule::FieldHeight;
    std::string_view name;
    GateMode mode = GateMode::Assert;
    /// Why a family is not asserted. Required (non-blank) for every mode except Assert.
    std::string_view reason;
};

/// About 150 labels in files four lanes edit: one pass on integration after the lanes merge.
constexpr std::string_view kColonsPostMerge =
    "form-label colons: one post-merge pass on integration (coordinator, 2026-11-20)";
constexpr std::string_view kNotARuleYet = "not a rule yet: an inventory for the audit report";

/// The one place each rule family's gate mode is decided; every slot reads it through
/// UiUniformityTests::expectNoFindings, and reportOnlyFamiliesSayWhy holds it complete and every
/// non-asserted entry explained. To assert a family, change its line to `GateMode::Assert, {}`.
/// flip to assert when phase C clears
constexpr std::array<RuleFamily, kRuleCount> kRuleFamilies{{
    {Rule::FieldHeight, "field-height", GateMode::Assert, {}},
    {Rule::FieldText, "field-text", GateMode::Assert, {}},
    {Rule::ButtonHeight, "button-height", GateMode::Assert, {}},
    {Rule::RowCentre, "row-centre", GateMode::Assert, {}},
    {Rule::LayoutTokens, "layout-tokens", GateMode::Assert, {}},
    {Rule::TypeScale, "type-scale", GateMode::Assert, {}},
    {Rule::IconSize, "icon-size", GateMode::Assert, {}},
    {Rule::Chevrons, "chevrons", GateMode::Assert, {}},
    {Rule::Triangles, "triangles", GateMode::Assert, {}},
    {Rule::PanelStatusBar, "panel-status-bar", GateMode::Assert, {}},
    {Rule::Footer, "footer", GateMode::Assert, {}},
    {Rule::FullRowSelection, "full-row-selection", GateMode::Assert, {}},
    {Rule::GroupBoxTitle, "group-box-title", GateMode::Assert, {}},
    {Rule::CentralRules, "central-rules", GateMode::Assert, {}},
    {Rule::MultiPane, "multi-pane", GateMode::Assert, {}},
    {Rule::PathColumns, "path-columns", GateMode::Assert, {}},
    {Rule::ColumnSizing, "column-sizing", GateMode::Assert, {}},
    {Rule::CheckableViews, "checkable-views", GateMode::Assert, {}},
    {Rule::CheckableSelectionBand, "checkable-selection-band", GateMode::Assert, {}},
    {Rule::ActionLinks, "action-links", GateMode::Assert, {}},
    {Rule::ButtonGaps, "button-gaps", GateMode::Assert, {}},
    {Rule::IconButtonShape, "icon-button-shape", GateMode::Assert, {}},
    {Rule::IconPixmaps, "icon-pixmaps", GateMode::Assert, {}},
    {Rule::FormLabels, "form-labels", GateMode::ReportOnly, kColonsPostMerge},
    {Rule::Toggles, "toggles", GateMode::Assert, {}},
    {Rule::WizardInset, "wizard-inset", GateMode::Assert, {}},
    {Rule::NativeFrame, "native-frame", GateMode::Assert, {}},
    {Rule::ScreenFit, "screen-fit", GateMode::Assert, {}},
    {Rule::FieldLabels, "field-labels", GateMode::Assert, {}},
    {Rule::SurfaceInventory, "surface-inventory", GateMode::Inventory, kNotARuleYet},
    {Rule::EmptyBandInventory, "empty-band-inventory", GateMode::Inventory, kNotARuleYet},
    {Rule::HeaderInventory, "header-inventory", GateMode::Inventory, kNotARuleYet},
}};

/// One panel's findings in an asserted family that wait for their owner's batch (coordinator,
/// 2026-11-22): printed with the reason, not failed, so the family asserts for every other panel.
/// reportOnlyFamiliesSayWhy holds each entry to an asserted family and a written reason; an entry
/// goes when its owner lands.
struct PendingRows {
    Rule rule = Rule::FieldHeight;
    std::string_view panel;
    std::string_view reason;
};
// None pending: the Email lane's rows cleared with v0100-email (7184ee2a, d9dd9836), and the
// Email File Scanner's count went to the main window's status bar (L14b phase 2). The table and its
// meta-check stay for the next lane that needs one.
constexpr std::array<PendingRows, 0> kPendingRows{};

QString toQString(std::string_view text) {
    return QString::fromLatin1(text.data(), static_cast<qsizetype>(text.size()));
}

/// The table entry for @p rule, or nullptr when kRuleFamilies leaves it out.
const RuleFamily* findFamily(Rule rule) {
    const auto entry = std::ranges::find(kRuleFamilies, rule, &RuleFamily::rule);
    return entry == kRuleFamilies.end() ? nullptr : &*entry;
}

QString ruleName(Rule rule) {
    const RuleFamily* family = findFamily(rule);
    if (family == nullptr) {
        return QStringLiteral("unknown (rule %1)").arg(static_cast<int>(rule));
    }
    QString name = toQString(family->name);
    if (family->mode == GateMode::Inventory) {
        name += QStringLiteral(" (not asserted)");
    }
    return name;
}

// -- Describing widgets ----------------------------------------------------------------------

QString shortText(QString text) {
    constexpr int kMaxText = 40;
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    text.remove(QLatin1Char('&'));
    return text.size() > kMaxText ? text.left(kMaxText) + QStringLiteral("...") : text;
}

QString ownText(const QWidget* widget) {
    if (const auto* label = qobject_cast<const QLabel*>(widget)) {
        return label->text();
    }
    if (const auto* button = qobject_cast<const QAbstractButton*>(widget)) {
        return button->text().isEmpty() ? button->toolTip() : button->text();
    }
    if (const auto* group = qobject_cast<const QGroupBox*>(widget)) {
        return group->title();
    }
    if (const auto* edit = qobject_cast<const QLineEdit*>(widget)) {
        return edit->placeholderText();
    }
    return widget->accessibleName();
}

/// The nearest group box title above @p widget, as a landmark for finding it in the source.
QString landmark(const QWidget* widget) {
    for (const QWidget* up = widget->parentWidget(); up != nullptr; up = up->parentWidget()) {
        if (const auto* group = qobject_cast<const QGroupBox*>(up)) {
            return QStringLiteral(" in \"%1\"").arg(shortText(group->title()));
        }
    }
    return {};
}

QString describe(const QWidget* widget) {
    QString text = QString::fromLatin1(widget->metaObject()->className());
    if (!widget->objectName().isEmpty()) {
        text += QLatin1Char('#') + widget->objectName();
    }
    const QString own = shortText(ownText(widget));
    if (!own.isEmpty()) {
        text += QStringLiteral(" \"%1\"").arg(own);
    }
    return text + landmark(widget);
}

QString describeLayout(const QLayout* layout) {
    QString text = QString::fromLatin1(layout->metaObject()->className());
    if (const QWidget* owner = layout->parentWidget()) {
        text += QStringLiteral(" of ") + describe(owner);
    }
    return text;
}

// -- Classifying widgets ---------------------------------------------------------------------

bool isFieldClass(const QWidget* widget) {
    return qobject_cast<const QLineEdit*>(widget) != nullptr ||
           qobject_cast<const QComboBox*>(widget) != nullptr ||
           qobject_cast<const QAbstractSpinBox*>(widget) != nullptr;
}

/// A combo's or spin box's own line edit, a cell editor, the calendar popup's controls.
bool isSizedByItsContainer(const QWidget* widget) {
    const QWidget* parent = widget->parentWidget();
    if (qobject_cast<const QLineEdit*>(widget) != nullptr &&
        (qobject_cast<const QComboBox*>(parent) != nullptr ||
         qobject_cast<const QAbstractSpinBox*>(parent) != nullptr)) {
        return true;
    }
    for (const QWidget* up = parent; up != nullptr; up = up->parentWidget()) {
        if (qobject_cast<const QAbstractItemView*>(up) != nullptr ||
            qobject_cast<const QCalendarWidget*>(up) != nullptr) {
            return true;
        }
    }
    return false;
}

bool isStandardField(const QWidget* widget) {
    return isFieldClass(widget) && !isSizedByItsContainer(widget);
}

bool insideItemView(const QWidget* widget) {
    for (const QWidget* up = widget->parentWidget(); up != nullptr; up = up->parentWidget()) {
        if (qobject_cast<const QAbstractItemView*>(up) != nullptr) {
            return true;
        }
    }
    return false;
}

bool onActionCard(const QWidget* widget) {
    for (const QWidget* up = widget->parentWidget(); up != nullptr; up = up->parentWidget()) {
        if (up->property("sakCard").toBool()) {
            return true;
        }
    }
    return false;
}

/// Buttons the standard sizes by role elsewhere: the tab bar's scroll buttons, the Log switch
/// (not a QAbstractButton), the (i) buttons, ribbon buttons (text under icon), menu-bar chrome.
bool isChromeButton(const QAbstractButton* button) {
    const auto* tool = qobject_cast<const QToolButton*>(button);
    if (tool != nullptr && tool->toolButtonStyle() == Qt::ToolButtonTextUnderIcon) {
        return true;
    }
    const QString name = QString::fromLatin1(button->metaObject()->className());
    return button->objectName() == QStringLiteral("sakTabScrollButton") ||
           name == QStringLiteral("sak::InfoButton") ||
           qobject_cast<const QTabBar*>(button->parentWidget()) != nullptr;
}

/// A tab bar's tab texts and tips, or a combo's item texts.
void appendItemTexts(const QWidget* widget, QStringList& texts) {
    if (const auto* tabs = qobject_cast<const QTabBar*>(widget)) {
        for (int index = 0; index < tabs->count(); ++index) {
            texts << tabs->tabText(index) << tabs->tabToolTip(index);
        }
    }
    if (const auto* combo = qobject_cast<const QComboBox*>(widget)) {
        for (int index = 0; index < combo->count(); ++index) {
            texts << combo->itemText(index);
        }
    }
}

void appendMenuTexts(const QMenu* menu, QStringList& texts) {
    if (menu == nullptr) {
        return;
    }
    for (const QAction* item : menu->actions()) {
        texts << item->text();
    }
}

/// The widget's actions and their menus, and a push button's menu.
void appendActionTexts(const QWidget* widget, QStringList& texts) {
    for (const QAction* action : widget->actions()) {
        texts << action->text() << action->toolTip();
        appendMenuTexts(action->menu(), texts);
    }
    if (const auto* button = qobject_cast<const QPushButton*>(widget)) {
        appendMenuTexts(button->menu(), texts);
    }
}

/// An item view's first rows, every column, and its header texts.
void appendModelTexts(const QWidget* widget, QStringList& texts) {
    const auto* view = qobject_cast<const QAbstractItemView*>(widget);
    if (view == nullptr || view->model() == nullptr) {
        return;
    }
    constexpr int kRowsRead = 200;
    const QAbstractItemModel* model = view->model();
    for (int row = 0; row < std::min(model->rowCount(), kRowsRead); ++row) {
        for (int column = 0; column < model->columnCount(); ++column) {
            texts << model->index(row, column).data().toString();
        }
    }
    for (int column = 0; column < model->columnCount(); ++column) {
        texts << model->headerData(column, Qt::Horizontal).toString();
    }
}

QString visibleTextOf(const QWidget* widget) {
    QStringList texts{widget->toolTip(), widget->windowTitle(), ownText(widget)};
    appendItemTexts(widget, texts);
    appendActionTexts(widget, texts);
    appendModelTexts(widget, texts);
    return texts.join(QLatin1Char('\n'));
}

/// The layout that holds @p widget directly, searched from @p layout down.
QLayout* layoutHolding(QLayout* layout, const QWidget* widget) {
    if (layout == nullptr) {
        return nullptr;
    }
    for (int i = 0; i < layout->count(); ++i) {
        QLayoutItem* item = layout->itemAt(i);
        if (item->widget() == widget) {
            return layout;
        }
        if (QLayout* found = layoutHolding(item->layout(), widget); found != nullptr) {
            return found;
        }
    }
    return nullptr;
}

bool isHorizontal(const QBoxLayout* box) {
    return box != nullptr && (box->direction() == QBoxLayout::LeftToRight ||
                              box->direction() == QBoxLayout::RightToLeft);
}

/// The horizontal box layout that holds @p widget directly, or nullptr.
const QBoxLayout* rowHolding(const QWidget* widget) {
    QWidget* parent = widget->parentWidget();
    if (parent == nullptr) {
        return nullptr;
    }
    const auto* row = qobject_cast<const QBoxLayout*>(layoutHolding(parent->layout(), widget));
    return isHorizontal(row) ? row : nullptr;
}

/// The visible tab bar sharing @p button's row: the button is a tab-row button (a "+", a
/// tab-actions menu), which the owner ruled matches the tab height (2026-11-20).
const QTabBar* tabBarBeside(const QAbstractButton* button) {
    const QBoxLayout* row = rowHolding(button);
    for (int i = 0; row != nullptr && i < row->count(); ++i) {
        const auto* bar = qobject_cast<const QTabBar*>(row->itemAt(i)->widget());
        if (bar != nullptr && bar->isVisible() && bar->count() > 0) {
            return bar;
        }
    }
    return nullptr;
}

/// The least gap between adjacent buttons in a row, by the row's role (docs/UI_STANDARD.md section
/// 1, "Gaps between buttons"): a tool bar or a command bar keeps the standard 8 between items, any
/// other row of small buttons a dense group's 6.
int minButtonGap(const QWidget* row_owner) {
    for (const QWidget* up = row_owner; up != nullptr; up = up->parentWidget()) {
        if (qobject_cast<const QToolBar*>(up) != nullptr ||
            up->objectName().endsWith(QLatin1String("CommandBar"))) {
            return sak::ui::kSpacingMedium;
        }
    }
    return sak::ui::kSpacingSmall;
}

/// The button has a menu of its own (a tool button's or a push button's).
bool opensAMenu(const QAbstractButton* button) {
    const auto* tool = qobject_cast<const QToolButton*>(button);
    const auto* push = qobject_cast<const QPushButton*>(button);
    return (tool != nullptr && tool->menu() != nullptr) ||
           (push != nullptr && push->menu() != nullptr);
}

/// The least width a command-bar text button's label needs: P + [icon + icon-to-text gap] + the
/// text's advance in the button's own font + [icon-to-chevron gap + chevron] + P.
int leastTextButtonWidth(const QAbstractButton* button) {
    const auto* tool = qobject_cast<const QToolButton*>(button);
    const bool icon = !button->icon().isNull() &&
                      (tool == nullptr || tool->toolButtonStyle() != Qt::ToolButtonTextOnly);
    int least = button->fontMetrics().horizontalAdvance(button->text()) + (2 * kFlyoutPadding);
    least += icon ? button->iconSize().width() + sak::ui::kUiIconTextGap : 0;
    least += opensAMenu(button) ? sak::ui::kUiIconChevronGap + sak::ui::kUiMenuChevronSize : 0;
    return least;
}

/// Two segments of one segmented control (an exclusive QButtonGroup, File Explorer's Details and
/// Preview pill): one control, so they touch (docs/UI_STANDARD.md section 1, gap table).
bool oneSegmentedControl(const QAbstractButton* left, const QAbstractButton* right) {
    return left->group() != nullptr && left->group() == right->group() &&
           left->group()->exclusive();
}

/// A tab row: its buttons keep the tab strip's own gap (every item a tab's gap from the next),
/// which its own test holds, not the gap table.
bool holdsATabBar(const QBoxLayout* row) {
    for (int i = 0; i < row->count(); ++i) {
        if (qobject_cast<const QTabBar*>(row->itemAt(i)->widget()) != nullptr) {
            return true;
        }
    }
    return false;
}

/// A command-bar flyout: an icon-only menu button in a tool bar or a command bar.
bool isCommandBarFlyout(const QAbstractButton* button, bool chevron) {
    return chevron && minButtonGap(button->parentWidget()) == sak::ui::kSpacingMedium;
}

/// The button opens a menu, drawn with a chevron beside its icon.
/// Read from the one label layout that draws it (button_label_layout.h), so a menu button marked
/// to show no chevron is not counted.
bool hasMenuChevron(const QAbstractButton* button) {
    const sak::ui::ButtonLabelKind kind = sak::ui::buttonLabelKind(button);
    return kind == sak::ui::ButtonLabelKind::IconAndChevron ||
           kind == sak::ui::ButtonLabelKind::ChevronOnly;
}

/// A row control: one line tall by nature, so it shares its row's center line.
bool isRowControl(const QWidget* widget) {
    if (const auto* label = qobject_cast<const QLabel*>(widget)) {
        const bool one_line = !label->wordWrap() && !label->text().contains(QLatin1Char('\n')) &&
                              label->pixmap().isNull() &&
                              !label->text().contains(QStringLiteral("<br"), Qt::CaseInsensitive);
        return one_line;
    }
    return isStandardField(widget) || qobject_cast<const QPushButton*>(widget) != nullptr ||
           qobject_cast<const QToolButton*>(widget) != nullptr ||
           qobject_cast<const QCheckBox*>(widget) != nullptr ||
           qobject_cast<const QRadioButton*>(widget) != nullptr ||
           qobject_cast<const sak::LogToggleSwitch*>(widget) != nullptr;
}

QList<sak::LogToggleSwitch*> visibleLogSwitches(const QWidget* page) {
    QList<sak::LogToggleSwitch*> toggles;
    for (sak::LogToggleSwitch* toggle : page->findChildren<sak::LogToggleSwitch*>()) {
        if (toggle->isVisible()) {
            toggles << toggle;
        }
    }
    return toggles;
}

/// A push or tool button the height rule holds: not chrome, not inside an item view.
bool isHeightRuledButton(const QAbstractButton* button) {
    const bool sized_button = button != nullptr &&
                              (qobject_cast<const QPushButton*>(button) != nullptr ||
                               qobject_cast<const QToolButton*>(button) != nullptr);
    return sized_button && !isChromeButton(button) && !insideItemView(button) &&
           !sak::ui::isActionLink(button);
}

/// The button draws text: a push button with text, or a tool button with text beside its icon,
/// text alone, or text because it has no icon. A tool button whose text only names it (icon only)
/// or sits under a tile's icon does not.
bool showsText(const QAbstractButton* button) {
    if (button->text().isEmpty()) {
        return false;
    }
    const auto* tool = qobject_cast<const QToolButton*>(button);
    if (tool == nullptr) {
        return true;
    }
    const Qt::ToolButtonStyle style = tool->toolButtonStyle();
    return style == Qt::ToolButtonTextOnly || style == Qt::ToolButtonTextBesideIcon ||
           (style == Qt::ToolButtonIconOnly && tool->icon().isNull());
}

/// Flat: an auto-raised tool button or a flat push button, so no frame or fill is drawn.
bool isFlatLink(const QAbstractButton* link) {
    const auto* tool = qobject_cast<const QToolButton*>(link);
    const auto* push = qobject_cast<const QPushButton*>(link);
    return (tool != nullptr && tool->autoRaise()) || (push != nullptr && push->isFlat());
}

/// What keeps @p link from an action link's look, apart from its height: framed, text under its
/// icon, an icon larger than a small icon, or not filling its list's width.
QStringList actionLinkLookFaults(const QAbstractButton* link) {
    QStringList wrong;
    if (!isFlatLink(link)) {
        wrong << QStringLiteral("framed (not auto-raised or flat)");
    }
    const auto* tool = qobject_cast<const QToolButton*>(link);
    if (tool != nullptr && tool->toolButtonStyle() == Qt::ToolButtonTextUnderIcon) {
        wrong << QStringLiteral("text under its icon");
    }
    if (link->iconSize().height() > sak::ui::kUiIconSmall) {
        wrong << QStringLiteral("icon %1 px").arg(link->iconSize().height());
    }
    if (link->sizePolicy().horizontalPolicy() != QSizePolicy::Expanding) {
        wrong << QStringLiteral("does not fill its list's width");
    }
    return wrong;
}

/// Standard, or large on an action card; an icon-only or glyph button may also be compact. The
/// owner (2026-11-19): every text button is 32 px, so a compact height is no longer open to text.
bool buttonHeightFits(const QAbstractButton* button, int height) {
    return height == kStandardButtonHeight ||
           (height == kCompactButtonHeight && !showsText(button)) ||
           (height == kLargeButtonHeight && onActionCard(button));
}

/// A step of File Explorer's address path: it stands inside the address field, so it has the room
/// inside the field's border (theAddressPathIsCenteredInItsField holds it there).
bool isAddressPathStep(const QAbstractButton* button) {
    return qobject_cast<const sak::FileExplorerBreadcrumb*>(button->parentWidget()) != nullptr;
}

/// A push button's text box, inside its border and padding as the style sheet draws it: shorter
/// than a line of its font and the text is cut (a fixed 32 px button keeps 8 px padding's 14 px).
int pushButtonTextBoxHeight(const QPushButton* button) {
    QStyleOptionButton option;
    option.initFrom(button);
    option.text = button->text();
    option.icon = button->icon();
    option.iconSize = button->iconSize();
    if (button->isFlat()) {
        option.features |= QStyleOptionButton::Flat;
    }
    return button->style()->subElementRect(QStyle::SE_PushButtonContents, &option, button).height();
}

// -- Reading item views ----------------------------------------------------------------------

/// A table or tree with a model, in which the user can select something.
bool isSelectableGrid(const QAbstractItemView* view) {
    if (view == nullptr || view->model() == nullptr) {
        return false;
    }
    const bool grid = qobject_cast<const QTableView*>(view) != nullptr ||
                      qobject_cast<const QTreeView*>(view) != nullptr;
    return grid && view->selectionMode() != QAbstractItemView::NoSelection;
}

/// A table's or tree's horizontal header; nullptr for any other view.
const QHeaderView* horizontalHeaderOf(const QAbstractItemView* view) {
    if (const auto* table = qobject_cast<const QTableView*>(view)) {
        return table->horizontalHeader();
    }
    if (const auto* tree = qobject_cast<const QTreeView*>(view)) {
        return tree->header();
    }
    return nullptr;
}

/// The model's columns that the view's header does not hide.
int shownColumnCount(const QAbstractItemView* view) {
    const QHeaderView* header = horizontalHeaderOf(view);
    int columns = 0;
    for (int column = 0; column < view->model()->columnCount(); ++column) {
        columns += (header != nullptr && header->isSectionHidden(column)) ? 0 : 1;
    }
    return columns;
}

bool viewWordWraps(const QAbstractItemView* view) {
    if (const auto* table = qobject_cast<const QTableView*>(view)) {
        return table->wordWrap();
    }
    if (const auto* tree = qobject_cast<const QTreeView*>(view)) {
        return tree->wordWrap();
    }
    if (const auto* list = qobject_cast<const QListView*>(view)) {
        return list->wordWrap();
    }
    return false;
}

/// Whether one of the first rows of @p column holds a path, URL, registry key or command line.
bool columnShowsPaths(const QAbstractItemModel* model, int column) {
    static const QRegularExpression kPathLike(
        QStringLiteral(R"(^([A-Za-z]:[\\/]|\\\\|HKEY_|HK(LM|CU)\\|[a-z]+://)|[\\/][^\\/]+[\\/])"));
    constexpr int kRowsSampled = 20;
    for (int row = 0; row < std::min(model->rowCount(), kRowsSampled); ++row) {
        if (kPathLike.match(model->index(row, column).data().toString()).hasMatch()) {
            return true;
        }
    }
    return false;
}

/// Whether @p column of @p view shows paths wrapped or elided anywhere but the middle. A column a
/// PathItemDelegate draws (path_view_policy.h) is one line shortened in the middle, whatever its
/// view's own word wrap and elide mode (File Explorer's Path column).
bool columnCutsPaths(const QAbstractItemView* view, int column) {
    if (sak::isPathItemDelegate(view->itemDelegateForColumn(column))) {
        return false;
    }
    return columnShowsPaths(view->model(), column) &&
           (viewWordWraps(view) || view->textElideMode() != Qt::ElideMiddle);
}


/// The first column's width: the tree's or table's column 0, otherwise the whole view.
int firstColumnWidth(const QAbstractItemView* view) {
    if (const auto* tree = qobject_cast<const QTreeView*>(view)) {
        return tree->columnWidth(0);
    }
    if (const auto* table = qobject_cast<const QTableView*>(view)) {
        return table->columnWidth(0);
    }
    return view->width();
}

/// The indentation a decorated tree puts before its first column's check box.
int branchIndent(const QAbstractItemView* view) {
    const auto* tree = qobject_cast<const QTreeView*>(view);
    return tree != nullptr && tree->rootIsDecorated() ? tree->indentation() : 0;
}

bool isSelectAllOrNoneText(const QString& text) {
    static const QSet<QString> kTexts = {QStringLiteral("select all"),
                                         QStringLiteral("select none"),
                                         QStringLiteral("deselect all"),
                                         QStringLiteral("clear all")};
    return kTexts.contains(text);
}

bool isShownHorizontalHeader(const QHeaderView* header) {
    return header != nullptr && header->orientation() == Qt::Horizontal &&
           header->model() != nullptr && header->isVisible();
}

QList<int> shownSections(const QHeaderView* header) {
    QList<int> shown;
    for (int section = 0; section < header->count(); ++section) {
        if (!header->isSectionHidden(section)) {
            shown << section;
        }
    }
    return shown;
}

/// The top of @p pane's highest visible content box (a view, text box or group), in
/// @p splitter's coordinates; std::numeric_limits<int>::max() when it has none.
int firstBoxTop(const QWidget* pane, const QWidget* splitter) {
    int top = std::numeric_limits<int>::max();
    QList<const QWidget*> boxes{pane};
    for (const QWidget* child : pane->findChildren<QWidget*>()) {
        boxes << child;
    }
    for (const QWidget* box : boxes) {
        const bool is_box = qobject_cast<const QAbstractScrollArea*>(box) != nullptr ||
                            qobject_cast<const QGroupBox*>(box) != nullptr;
        if (is_box && box->isVisible()) {
            top = std::min(top, box->mapTo(splitter, QPoint(0, 0)).y());
        }
    }
    return top;
}

/// A pane's drawn frame: a view, text box, group, tab widget or tab strip.
bool isPaneFrame(const QWidget* widget) {
    return qobject_cast<const QAbstractScrollArea*>(widget) != nullptr ||
           qobject_cast<const QGroupBox*>(widget) != nullptr ||
           qobject_cast<const QTabWidget*>(widget) != nullptr ||
           qobject_cast<const QTabBar*>(widget) != nullptr;
}

/// Whether @p widget is a frame of @p pane's or lies inside one.
bool insidePaneFrame(const QWidget* widget, const QWidget* pane) {
    for (const QWidget* at = widget; at != nullptr; at = at->parentWidget()) {
        if (isPaneFrame(at)) {
            return true;
        }
        if (at == pane) {
            break;
        }
    }
    return false;
}

/// The outer edges of @p pane's visible frames together, in @p splitter's coordinates; an
/// invalid rect when it has none.
/// The part of @p widget its ancestors up to @p pane let show, in @p splitter's coordinates: a
/// child laid out past its parent's edge (a scrolled page, a stacked page sized for another) is
/// drawn only inside the parent. Empty when nothing of it shows.
QRect shownRectIn(const QWidget* widget, const QWidget* pane, const QWidget* splitter) {
    QRect shown(widget->mapTo(splitter, QPoint(0, 0)), widget->size());
    for (const QWidget* at = widget->parentWidget(); at != nullptr && at != splitter;
         at = at->parentWidget()) {
        shown &= QRect(at->mapTo(splitter, QPoint(0, 0)), at->size());
        if (at == pane) {
            break;
        }
    }
    return shown;
}

QRect paneOuterFrame(const QWidget* pane, const QWidget* splitter) {
    QRect outer;
    QList<const QWidget*> widgets{pane};
    for (const QWidget* child : pane->findChildren<QWidget*>()) {
        widgets << child;
    }
    for (const QWidget* widget : widgets) {
        if (isPaneFrame(widget) && widget->isVisible()) {
            outer |= shownRectIn(widget, pane, splitter);
        }
    }
    return outer;
}

/// Whether @p widget paints a surface of its own (a style sheet's background or border, or an
/// auto-filled palette): a pill, a toolbar band, a footer strip whose edge the eye reads.
bool paintsItsOwnSurface(const QWidget* widget) {
    return widget->autoFillBackground() || widget->testAttribute(Qt::WA_StyledBackground);
}

/// Whether anything shown in @p pane outside its frames starts above @p frame_top: a header row
/// (a title, a count, buttons) over the pane's box.
/// @p pane's shown widgets outside its frames that hold nothing shown themselves: a header row's
/// title, count and buttons.
QList<const QWidget*> paneLeavesOutsideFrames(const QWidget* pane) {
    QList<const QWidget*> leaves;
    for (const QWidget* widget : pane->findChildren<QWidget*>()) {
        if (!widget->isVisible() || widget->height() <= 0 || insidePaneFrame(widget, pane)) {
            continue;
        }
        const auto children = widget->findChildren<QWidget*>(Qt::FindDirectChildrenOnly);
        if (std::none_of(children.cbegin(), children.cend(), [](const QWidget* child) {
                return child->isVisible();
            })) {
            leaves << widget;
        }
    }
    return leaves;
}

bool paneHasHeaderRow(const QWidget* pane, const QWidget* splitter, int frame_top) {
    const QList<const QWidget*> leaves = paneLeavesOutsideFrames(pane);
    return std::any_of(leaves.cbegin(), leaves.cend(), [splitter, frame_top](const QWidget* leaf) {
        return leaf->mapTo(splitter, QPoint(0, 0)).y() < frame_top;
    });
}

/// @p pane's outer edges: its frames and whatever stands outside them (a header row), together.
/// @p pane's outer edges as drawn: its frames, whatever stands outside them (a header row), and
/// any surface a descendant paints (a pill's border, a footer strip), each clipped to what its
/// ancestors show. The pane widget's own background is left out: a splitter gives every pane the
/// same height, so it would hide every offset inside.
QRect paneOuterBox(const QWidget* pane, const QWidget* splitter, const QRect& frames) {
    QRect outer = frames;
    for (const QWidget* leaf : paneLeavesOutsideFrames(pane)) {
        outer |= shownRectIn(leaf, pane, splitter);
    }
    for (const QWidget* widget : pane->findChildren<QWidget*>()) {
        if (widget->isVisible() && paintsItsOwnSurface(widget) && !insidePaneFrame(widget, pane)) {
            outer |= shownRectIn(widget, pane, splitter);
        }
    }
    return outer;
}

/// The child of @p ancestor that holds @p widget, or nullptr when @p widget is not inside it.
QWidget* childHolding(const QWidget* ancestor, QWidget* widget) {
    QWidget* child = widget;
    while (child != nullptr && child->parentWidget() != ancestor) {
        child = child->parentWidget();
    }
    return child;
}

/// The lowest bottom edge among @p frame's shown children that lie wholly above @p area (a
/// wizard's header above its page area), or 0 when none does.
int bottomAbove(const QWidget* frame, const QWidget* area) {
    int bottom = 0;
    for (const QWidget* child : frame->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) {
        const int child_bottom = child->y() + child->height();
        if (child != area && child->isVisible() && child_bottom <= area->y()) {
            bottom = std::max(bottom, child_bottom);
        }
    }
    return bottom;
}

/// Where @p page's content stands in its wizard's inner frame (left, and top below the header),
/// from its laid-out items, so a layout not yet run after its margins changed reads where the
/// content is drawn, not where it is to go. Null when it cannot be read.
QPoint drawnContentTopLeft(QWizardPage* page) {
    auto* wizard = qobject_cast<QWizard*>(page->window());
    QWidget* frame = wizard != nullptr ? childHolding(wizard, page) : nullptr;
    const QWidget* area = frame != nullptr ? childHolding(frame, page) : nullptr;
    const QLayout* layout = page->layout();
    if (area == nullptr || layout == nullptr) {
        return {};
    }
    QRect drawn;
    for (int index = 0; index < layout->count(); ++index) {
        const QLayoutItem* item = layout->itemAt(index);
        if (!item->isEmpty()) {
            drawn |= item->geometry();
        }
    }
    const QPoint at = page->mapTo(frame, drawn.topLeft());
    return {at.x(), at.y() - bottomAbove(frame, area)};
}

/// Set on a wizard page by FirstPaintProbe: drawnContentTopLeft at the page's first paint.
constexpr const char* kWizardFirstPaintProperty = "sakGateFirstPaintTopLeft";

/// Records where each watched wizard page's content stood when it was first painted, so the gate
/// can tell a page that was fitted before it was drawn from one that jumped after (coordinator,
/// 2026-11-23: no visible jump).
class FirstPaintProbe final : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override {
        auto* page = qobject_cast<QWizardPage*>(watched);
        if (event->type() == QEvent::Paint && page != nullptr &&
            !page->property(kWizardFirstPaintProperty).isValid()) {
            page->setProperty(kWizardFirstPaintProperty, drawnContentTopLeft(page));
        }
        return QObject::eventFilter(watched, event);
    }
};

/// Watches every page of @p wizard (none when null) for its first paint (FirstPaintProbe).
void watchFirstPaints(QWizard* wizard) {
    if (wizard == nullptr) {
        return;
    }
    auto* probe = new FirstPaintProbe(wizard);
    for (const int page_id : wizard->pageIds()) {
        wizard->page(page_id)->installEventFilter(probe);
    }
}

/// Whether @p window still has work under way: a running QFutureWatcher of its own, or a busy
/// bar (no range) shown in it. A dialog that scans on opening (Email File Scanner) shows its
/// count only when the scan ends, so the gate read a row that came and went with timing (pm8 at
/// 1.5x, pm9 at 1x; coordinator, 2026-11-24).
bool hasWorkUnderWay(const QWidget* window) {
    const auto watchers = window->findChildren<QFutureWatcherBase*>();
    const bool running = std::any_of(watchers.cbegin(), watchers.cend(), [](const auto* watcher) {
        return watcher->isRunning() || (watcher->isStarted() && !watcher->isFinished());
    });
    const auto bars = window->findChildren<QProgressBar*>();
    return running || std::any_of(bars.cbegin(), bars.cend(), [](const QProgressBar* bar) {
               return bar->isVisible() && bar->minimum() == bar->maximum();
           });
}

/// The window's own first work ends before the gate reads it, every time: its count, status and
/// results are what the user sees once it has finished. A named failure after 30 s. Only for a
/// window whose reading depends on that work (@p first_work_shows).
void waitForFirstWork(const QWidget* window, const QString& name, bool first_work_shows) {
    if (!first_work_shows) {
        return;
    }
    constexpr int kFirstWorkTimeoutMs = 30'000;
    if (!QTest::qWaitFor([window] { return !hasWorkUnderWay(window); }, kFirstWorkTimeoutMs)) {
        QFAIL(qPrintable(QStringLiteral("%1: its first work did not end within %2 ms")
                             .arg(name)
                             .arg(kFirstWorkTimeoutMs)));
    }
}

/// Lets @p wizard's current page paint on its own before anything else runs its layouts.
void waitForFirstPaint(const QWizard* wizard, const QString& name) {
    const QWizardPage* shown = wizard != nullptr ? wizard->currentPage() : nullptr;
    if (shown == nullptr) {
        return;
    }
    if (!QTest::qWaitFor(
            [shown] { return shown->property(kWizardFirstPaintProperty).isValid(); })) {
        qInfo().noquote()
            << QStringLiteral("wizard-inset | %1 > %2: no paint seen").arg(name, shown->title());
    }
}

/// Whether @p layout is a wizard page's own layout, whose margins WizardPageInset sets to what is
/// left of 16 after QWizard's inset; the wizard-inset family measures that inset itself.
bool isWizardPageLayout(const QLayout* layout) {
    const auto* page = qobject_cast<const QWizardPage*>(layout->parentWidget());
    return page != nullptr && page->layout() == layout;
}

// -- Reading style sheets and layouts --------------------------------------------------------

/// One style-sheet rule: its selector list (capture 1) and its body (capture 2).
const QRegularExpression& styleRulePattern() {
    static const QRegularExpression kRule(QStringLiteral(R"(([^{}]+)\{([^{}]*)\})"));
    return kRule;
}

bool selectorListNames(const QString& selectors, const QString& wanted) {
    const QStringList list = selectors.split(QLatin1Char(','));
    return std::any_of(list.cbegin(), list.cend(), [&wanted](const QString& selector) {
        return selector.simplified() == wanted;
    });
}

/// Whether a rule of @p sheet names @p wanted among its selectors and has a body @p body_ok
/// accepts.
bool sheetHasRule(const QString& sheet,
                  const QString& wanted,
                  const std::function<bool(const QString&)>& body_ok) {
    auto rules = styleRulePattern().globalMatch(sheet);
    while (rules.hasNext()) {
        const auto rule = rules.next();
        if (selectorListNames(rule.captured(1), wanted) && body_ok(rule.captured(2))) {
            return true;
        }
    }
    return false;
}

bool hasPositiveRadius(const QString& body) {
    static const QRegularExpression kRadius(QStringLiteral(R"(radius\s*:\s*(\d+)px)"));
    const auto radius = kRadius.match(body);
    return radius.hasMatch() && radius.captured(1).toInt() > 0;
}

/// A frame Qt draws natively, with square corners: a shaped frame that is not a line, a scroll
/// area, a label, or a frame its own style sheet rounds.
bool isNativeSquareFrame(const QFrame& frame) {
    const QFrame::Shape shape = frame.frameShape();
    return shape != QFrame::NoFrame && shape != QFrame::HLine && shape != QFrame::VLine &&
           qobject_cast<const QAbstractScrollArea*>(&frame) == nullptr &&
           qobject_cast<const QLabel*>(&frame) == nullptr &&
           !frame.styleSheet().contains(QStringLiteral("radius"));
}

/// A 1920x1080 laptop at 150% shows 1280x720: less Windows 11's taskbar (48) and a title bar.
constexpr int kSmallestScreenRoomPx = 720 - 48 - sak::kDialogWindowFrameAllowance;

/// A frame or line Qt draws itself, near-black on Windows 10: shaped, not a scroll area or a
/// label, and not named by a style sheet of its own or of a widget around it.
bool isDrawnByQt(const QFrame& frame) {
    if (frame.frameShape() == QFrame::NoFrame || frame.property("sakCard").toBool() ||
        qobject_cast<const QAbstractScrollArea*>(&frame) != nullptr ||
        qobject_cast<const QLabel*>(&frame) != nullptr) {
        return false;
    }
    if (frame.objectName().isEmpty()) {
        return true;
    }
    const QString name = QLatin1Char('#') + frame.objectName();
    for (const QWidget* holder = &frame; holder != nullptr; holder = holder->parentWidget()) {
        if (holder->styleSheet().contains(name)) {
            return false;
        }
    }
    return true;
}

/// A layout's spacings: a grid's or form's horizontal and vertical, otherwise its one spacing.
QList<int> layoutSpacings(const QLayout* layout) {
    if (const auto* grid = qobject_cast<const QGridLayout*>(layout)) {
        return {grid->horizontalSpacing(), grid->verticalSpacing()};
    }
    if (const auto* form = qobject_cast<const QFormLayout*>(layout)) {
        return {form->horizontalSpacing(), form->verticalSpacing()};
    }
    return {layout->spacing()};
}

bool marginsOnScale(const QMargins& margins) {
    return spacingScale().contains(margins.left()) && spacingScale().contains(margins.top()) &&
           spacingScale().contains(margins.right()) && spacingScale().contains(margins.bottom());
}

// -- The audit -------------------------------------------------------------------------------

/// The AI Assistant tab is reported but not held to the standard: the new chat replaces it in
/// 0.10.0 (release plan, 2026-11-19), and that chat is built to the standard from the start.
bool isReportOnlyView(const QString& where) {
    return where.startsWith(QStringLiteral("AI Assistant"));
}

struct Finding {
    Rule rule = Rule::FieldHeight;
    QString where;
    QString what;
};

class UniformityAudit {
public:
    void setView(const QString& view) { m_view = view; }

    void check(QWidget* root, const QWidget* main_status_bar_owner) {
        QList<QWidget*> widgets = root->findChildren<QWidget*>();
        widgets.prepend(root);
        for (QWidget* widget : widgets) {
            if (!widget->isVisible() || m_seen.contains(widget)) {
                continue;
            }
            m_seen.insert(widget);
            checkWidget(widget, main_status_bar_owner);
            if (QLayout* layout = widget->layout()) {
                checkLayoutTree(layout);
            }
        }
    }

    void checkStyleSheetImages(const QString& origin, const QString& sheet) {
        // The quote is spelled \x22 (PCRE's hex escape): a literal double quote inside a raw
        // string makes lizard lose its place and swallow the rest of the file unmeasured.
        static const QRegularExpression kImage(QStringLiteral(
            R"((?:^|;)\s*(?:image|border-image)\s*:\s*url\(\s*\x22?([^\x22)]+)\x22?\s*\))"));
        static const QRegularExpression kArrowSelector(QStringLiteral(
            R"(::(menu-indicator|down-arrow|up-arrow|left-arrow|right-arrow|branch|menu-arrow|right-arrow))"));
        auto rules = styleRulePattern().globalMatch(sheet);
        while (rules.hasNext()) {
            const auto rule = rules.next();
            const QString selector = rule.captured(1).simplified();
            if (!kArrowSelector.match(selector).hasMatch()) {
                continue;
            }
            const auto image = kImage.match(rule.captured(2));
            if (image.hasMatch() && !isChevronSetImage(image.captured(1))) {
                add(Rule::Chevrons,
                    QStringLiteral("%1: %2 draws %3, not the chevron set")
                        .arg(origin, selector, image.captured(1)));
            }
        }
    }

    /// Every arrow Qt would otherwise draw natively has a rule naming the chevron set: a sort
    /// indicator Qt drew as a small caret centered at the top of the header section (owner,
    /// 2026-11-19, Email Inspector), a combo's arrow, a tree's branch, a menu button's indicator.
    void checkRequiredArrowRules(const QString& theme, const QString& commented_sheet) {
        static const QRegularExpression kComment(QStringLiteral(R"(/\*.*?\*/)"),
                                                 QRegularExpression::DotMatchesEverythingOption);
        QString sheet = commented_sheet;
        sheet.remove(kComment);
        static const QStringList kRequired = {
            QStringLiteral("QHeaderView::up-arrow"),
            QStringLiteral("QHeaderView::down-arrow"),
            QStringLiteral("QComboBox::down-arrow"),
            QStringLiteral("QTreeView::branch:closed:has-children"),
            QStringLiteral("QTreeView::branch:open:has-children"),
            QStringLiteral("QPushButton::menu-indicator"),
            QStringLiteral("QToolButton::menu-indicator"),
            QStringLiteral("QMenu::right-arrow"),
        };
        // Header rows round their outer ends to the section radius (owner, 2026-11-19).
        static const QStringList kRounded = {
            QStringLiteral("QHeaderView::section:horizontal:first"),
            QStringLiteral("QHeaderView::section:horizontal:last"),
            QStringLiteral("QHeaderView::section:horizontal:only-one"),
        };
        for (const QString& wanted : kRequired) {
            if (!sheetHasRule(sheet, wanted, isChevronSetImage)) {
                add(Rule::Chevrons,
                    QStringLiteral("app style sheet (%1): no %2 rule draws the chevron set, so Qt "
                                   "draws its own arrow")
                        .arg(theme, wanted));
            }
        }
        for (const QString& wanted : kRounded) {
            if (!sheetHasRule(sheet, wanted, hasPositiveRadius)) {
                add(Rule::CentralRules,
                    QStringLiteral("app style sheet (%1): %2 is not rounded").arg(theme, wanted));
            }
        }
    }

    void record(const QString& measure, int value) { ++m_values[measure][value]; }

    /// @p asserted leaves out the views the gate reports but does not hold to the standard.
    [[nodiscard]] QStringList findings(Rule rule, bool asserted = false) const {
        QStringList lines;
        for (const Finding& finding : m_findings) {
            if (finding.rule == rule && !(asserted && isReportOnlyView(finding.where))) {
                lines << QStringLiteral("%1 | %2").arg(finding.where, finding.what);
            }
        }
        lines.removeDuplicates();
        return lines;
    }

    void writeReport(const QString& path) const {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
            return;
        }
        QTextStream out(&file);
        for (int r = 0; r < kRuleCount; ++r) {
            const auto rule = static_cast<Rule>(r);
            const QStringList lines = findings(rule);
            out << "## " << ruleName(rule) << " (" << lines.size() << ")\n";
            for (const QString& line : lines) {
                out << line << '\n';
            }
            out << '\n';
        }
        out << "## measured values\n";
        for (auto measure = m_values.cbegin(); measure != m_values.cend(); ++measure) {
            out << measure.key() << ':';
            for (auto value = measure.value().cbegin(); value != measure.value().cend(); ++value) {
                out << ' ' << value.key() << 'x' << value.value();
            }
            out << '\n';
        }
    }

    void add(Rule rule, const QString& what) { m_findings.push_back({rule, m_view, what}); }

    void forgetSeen() { m_seen.clear(); }

    /// The page's own rect is the one its layout fills, and the page fills the page area's room
    /// across: what a layout not yet run, or run on an old size, does not show.
    static bool wizardPageIsSettled(const QWidget* area, const QWizardPage* page) {
        const QLayout* room = area->layout();
        return page->layout()->geometry() == page->contentsRect() &&
               (room == nullptr || room->contentsRect().width() == page->width());
    }

    void addUnsettledPage(const QWidget* area, const QWizardPage* page) {
        const QLayout* room = area->layout();
        add(Rule::WizardInset,
            QStringLiteral("%1: its geometry is not current after its layouts ran (page %2, its "
                           "layout %3, the page area's room %4)")
                .arg(describe(page),
                     describeRect(page->contentsRect()),
                     describeRect(page->layout()->geometry()),
                     room != nullptr ? describeRect(room->contentsRect())
                                     : QStringLiteral("none")));
    }

    /// Runs each widget's layout now, outermost first.
    static void runLayouts(std::initializer_list<const QWidget*> widgets) {
        for (const QWidget* widget : widgets) {
            if (widget->layout() != nullptr) {
                widget->layout()->activate();
            }
        }
    }

    static QString describeRect(const QRect& rect) {
        return QStringLiteral("%1,%2 %3x%4")
            .arg(rect.x())
            .arg(rect.y())
            .arg(rect.width())
            .arg(rect.height());
    }

    /// No visible jump: where the page's content stood when the page was first painted is where
    /// it stands now (FirstPaintProbe).
    void checkFirstPaint(const QWizardPage* page, const QPoint& settled) {
        qInfo().noquote() << QStringLiteral("wizard-inset | %1: drawn now left %2, top %3")
                                 .arg(m_view)
                                 .arg(settled.x())
                                 .arg(settled.y());
        const QVariant first = page->property(kWizardFirstPaintProperty);
        qInfo().noquote() << QStringLiteral("wizard-inset | %1: first paint left %2, top %3")
                                 .arg(m_view)
                                 .arg(first.isValid() ? first.toPoint().x() : -1)
                                 .arg(first.isValid() ? first.toPoint().y() : -1);
        if (!first.isValid() || first.toPoint() != settled) {
            add(Rule::WizardInset,
                QStringLiteral("%1: first painted with its content at %2, then moved to %3,%4")
                    .arg(describe(page),
                         first.isValid() ? QStringLiteral("%1,%2")
                                               .arg(first.toPoint().x())
                                               .arg(first.toPoint().y())
                                         : QStringLiteral("(no paint seen)"))
                    .arg(settled.x())
                    .arg(settled.y()));
        }
    }

    /// The multi-pane rule alone, for a splitter built by the test (the headerless-pane fixture).
    void checkPanes(const QWidget* splitter) { checkSplitter(splitter); }

    /// The selection-band rule alone, for a check-box list built by the test.
    void checkCheckBoxListBand(const QAbstractItemView* view) { checkSelectionBand(view); }

    /// A wizard page's content sits 16 px (the large margin) inside the wizard's inner frame on
    /// the left and the right, and 16 px below the header's bottom edge (the frame's top when no
    /// header shows): the inset the user sees, in every style and at every scale (coordinator,
    /// 2026-11-23). Measured from the page's content rect to the frame, whatever the page's own
    /// margins say.
    void checkWizardInset(QWizard* wizard) {
        QWizardPage* page = wizard->currentPage();
        if (page == nullptr || page->layout() == nullptr || !page->isVisible()) {
            return;
        }
        QWidget* frame = childHolding(wizard, page);
        QWidget* area = frame != nullptr ? childHolding(frame, page) : nullptr;
        if (area == nullptr) {
            return;
        }
        // Never stale geometry (b13: the restore wizard's Map Users page read 890 px from the
        // right off a layout not yet run): run every layout from the wizard's down, let what they
        // post land, and measure only a page whose geometry is current.
        runLayouts({frame, area, page});
        QCoreApplication::processEvents();
        if (!wizardPageIsSettled(area, page)) {
            addUnsettledPage(area, page);
            return;
        }
        const QRect content = page->layout()->contentsRect();
        const QPoint at = page->mapTo(frame, content.topLeft());
        const int left = at.x();
        const int right = frame->width() - (at.x() + content.width());
        const int top = at.y() - bottomAbove(frame, area);
        qInfo().noquote() << QStringLiteral("wizard-inset | %1: left %2, right %3, top %4")
                                 .arg(m_view)
                                 .arg(left)
                                 .arg(right)
                                 .arg(top);
        checkFirstPaint(page, drawnContentTopLeft(page));
        if (left != sak::ui::kMarginLarge || right != sak::ui::kMarginLarge ||
            top != sak::ui::kMarginLarge) {
            add(Rule::WizardInset,
                QStringLiteral("%1: its content sits %2 px from the frame's left, %3 px from its "
                               "right and %4 px below the header, not %5")
                    .arg(describe(page))
                    .arg(left)
                    .arg(right)
                    .arg(top)
                    .arg(sak::ui::kMarginLarge));
        }
    }

    /// The least height @p dialog can be made fits the smallest screen in common use.
    void checkLeastHeight(const QWidget* dialog) {
        const int least = std::max(dialog->minimumHeight(), dialog->minimumSizeHint().height());
        record(QStringLiteral("dialog least height"), least);
        if (least > kSmallestScreenRoomPx) {
            add(Rule::ScreenFit,
                QStringLiteral("%1 cannot be less than %2 px tall; a small screen has %3: let its "
                               "groups scroll (fitScrollingDialog)")
                    .arg(describe(dialog))
                    .arg(least)
                    .arg(kSmallestScreenRoomPx));
        }
    }

private:
    void checkWidget(QWidget* widget, const QWidget* main_status_bar_owner) {
        checkHeights(widget);
        checkFont(widget);
        checkIcon(widget);
        checkTexts(widget);
        checkStatusBar(widget, main_status_bar_owner);
        checkSelection(widget);
        checkGroupBox(widget);
        checkCentralRules(widget);
        checkSplitter(widget);
        checkPathColumns(widget);
        checkColumnSizing(widget);
        checkCheckableView(widget);
        checkFormLabel(widget);
        checkDisabledFieldLabel(widget);
        checkToggle(widget);
        checkWizardButton(widget);
        checkArrowButton(widget);
        recordRowsAndTabs(widget);
        recordHeaderLabel(widget);
        recordSurface(widget);
        checkFrame(widget);
        if (!widget->styleSheet().isEmpty()) {
            checkStyleSheetImages(describe(widget), widget->styleSheet());
        }
    }

    void checkFrame(const QWidget* widget) {
        const auto* frame = qobject_cast<const QFrame*>(widget);
        if (frame != nullptr && isDrawnByQt(*frame)) {
            add(Rule::NativeFrame,
                QStringLiteral("%1: frame shape %2 is drawn by Qt; use makeSeparatorLine, or give "
                               "it the border color in a style sheet")
                    .arg(describe(widget))
                    .arg(static_cast<int>(frame->frameShape())));
        }
    }

    /// A number box's text starts where a line edit's does (alignSpinBoxText).
    void checkFieldText(const QWidget* widget) {
        const auto* box = qobject_cast<const QAbstractSpinBox*>(widget);
        const auto* date_box = qobject_cast<const QDateTimeEdit*>(widget);
        if (box == nullptr || (date_box != nullptr && date_box->calendarPopup())) {
            return;
        }
        const auto* edit = box->findChild<QLineEdit*>(Qt::FindDirectChildrenOnly);
        QStyleOptionFrame option;
        option.initFrom(edit);
        const int start =
            edit->x() + edit->textMargins().left() +
            edit->style()->subElementRect(QStyle::SE_LineEditContents, &option, edit).left();
        record(QStringLiteral("number box text inset"), start);
        if (start != sak::ui::kUiFieldTextInsetPx) {
            add(Rule::FieldText,
                QStringLiteral("%1: text starts %2 px in, not %3")
                    .arg(describe(widget))
                    .arg(start)
                    .arg(sak::ui::kUiFieldTextInsetPx));
        }
    }

    void checkHeights(const QWidget* widget) {
        if (isStandardField(widget)) {
            checkFieldHeight(widget);
            checkFieldText(widget);
            return;
        }
        checkButtonHeight(qobject_cast<const QAbstractButton*>(widget));
        checkActionLink(qobject_cast<const QAbstractButton*>(widget));
        checkIconPixmap(qobject_cast<const QAbstractButton*>(widget));
    }

    /// An action link (owner ruling 2026-11-20, UI_STANDARD "Action links") is not a button: a
    /// flat, frameless, left-aligned text command, kUiActionLinkHeight tall, its icon no larger
    /// than a small icon, filling its list's width so its text starts at the list's edge.
    void checkActionLink(const QAbstractButton* button) {
        if (button == nullptr || !sak::ui::isActionLink(button) || !button->isVisible()) {
            return;
        }
        record(QStringLiteral("action link height"), button->height());
        QStringList wrong;
        if (button->height() != sak::ui::kUiActionLinkHeight) {
            wrong << QStringLiteral("%1 px tall, not %2")
                         .arg(button->height())
                         .arg(sak::ui::kUiActionLinkHeight);
        }
        wrong += actionLinkLookFaults(button);
        if (!wrong.isEmpty()) {
            add(Rule::ActionLinks,
                QStringLiteral("action link %1: %2")
                    .arg(describe(button), wrong.join(QStringLiteral(", "))));
        }
    }

    void checkFieldHeight(const QWidget* widget) {
        record(QStringLiteral("field height"), widget->height());
        if (widget->height() != kStandardFieldHeight) {
            add(Rule::FieldHeight,
                QStringLiteral("%1 is %2 px, not %3")
                    .arg(describe(widget))
                    .arg(widget->height())
                    .arg(kStandardFieldHeight));
        }
    }

    void checkButtonHeight(const QAbstractButton* button) {
        if (!isHeightRuledButton(button)) {
            return;
        }
        const bool text = showsText(button);
        if (const QTabBar* bar = tabBarBeside(button); bar != nullptr && !text) {
            checkTabRowButton(button, bar);
            return;
        }
        const int height = button->height();
        record(text ? QStringLiteral("text button height")
                    : QStringLiteral("icon-only button height"),
               height);
        if (!text) {
            checkIconButtonWidth(button);
        }
        if (!buttonHeightFits(button, height) && !isAddressPathStep(button)) {
            add(Rule::ButtonHeight,
                QStringLiteral("%1 is %2 px, not %3 (standard)%4")
                    .arg(describe(button))
                    .arg(height)
                    .arg(kStandardButtonHeight)
                    .arg(text ? QString()
                              : QStringLiteral(" or %1 (compact)").arg(kCompactButtonHeight)));
        }
        checkTextFits(button, text);
        if (text) {
            checkCommandBarTextButtonWidth(button);
        }
    }

    /// A command-bar text button (New, View, More) is never narrower than P + [icon + icon-to-text
    /// gap] + its text's advance in its own font + [icon-to-chevron gap + chevron] + P, so its
    /// chevron never runs into its text (coordinator, 2026-11-21; lane L13b's batch 7).
    void checkCommandBarTextButtonWidth(const QAbstractButton* button) {
        if (minButtonGap(button->parentWidget()) != sak::ui::kSpacingMedium) {
            return;
        }
        const auto* tool = qobject_cast<const QToolButton*>(button);
        const int least = leastTextButtonWidth(button);
        const int helper = tool != nullptr ? sak::ui::explorerTextMenuButtonWidthPx(*tool) : least;
        record(QStringLiteral("command-bar text button width over its least"),
               button->width() - least);
        // The oracle, written from UI_STANDARD s3/s15's numbers (leastTextButtonWidth): the shared
        // helper the command bar sizes with must give at least that, or a wrong helper goes unseen.
        if (helper < least) {
            add(Rule::ButtonHeight,
                QStringLiteral("explorerTextMenuButtonWidthPx gives %1 %2, under the standard's %3")
                    .arg(describe(button))
                    .arg(helper)
                    .arg(least));
        }
        if (button->width() < helper) {
            add(Rule::ButtonHeight,
                QStringLiteral("%1 is %2 wide, under the %3 its label needs (inset, %4text%5, "
                               "inset)")
                    .arg(describe(button))
                    .arg(button->width())
                    .arg(helper)
                    .arg(button->icon().isNull() ? QString() : QStringLiteral("icon, gap, "))
                    .arg(opensAMenu(button) ? QStringLiteral(", gap, chevron") : QString()));
        }
    }

    /// A tab-row icon button is square, as tall as the tabs, on the tabs' center line.
    void checkTabRowButton(const QAbstractButton* button, const QTabBar* bar) {
        const QRect tab = bar->tabRect(0);
        record(QStringLiteral("tab-row button height"), button->height());
        const int tab_centre = bar->mapTo(button->window(), tab.center()).y();
        const int centre = button->mapTo(button->window(), button->rect().center()).y();
        // Square without a menu chevron; with one (a tab-actions menu), at least as wide as tall:
        // "square applies only to icon-only buttons without a chevron" (coordinator, 2026-11-20).
        const bool chevron = hasMenuChevron(button);
        const bool width_fits = chevron ? button->width() >= button->height()
                                        : button->width() == button->height();
        if (button->height() != tab.height() || !width_fits || std::abs(centre - tab_centre) > 1) {
            add(Rule::ButtonHeight,
                QStringLiteral("%1 is %2x%3 at center %4, not %5 px tall and %6 on the tabs' "
                               "center line %7")
                    .arg(describe(button))
                    .arg(button->width())
                    .arg(button->height())
                    .arg(centre)
                    .arg(tab.height())
                    .arg(chevron ? QStringLiteral("at least as wide") : QStringLiteral("square"))
                    .arg(tab_centre));
        }
    }

    /// An icon-only button is square; one with a menu chevron is at least as wide as it is tall
    /// (owner, 2026-11-20: a command-bar flyout is 28 tall and as wide as icon and chevron need).
    void checkIconButtonWidth(const QAbstractButton* button) {
        const bool chevron = hasMenuChevron(button);
        if (isCommandBarFlyout(button, chevron)) {
            checkFlyoutWidth(button);
            return;
        }
        // A command bar's icon-only button is exactly compact square (owner, 2026-11-20).
        const bool command_bar = minButtonGap(button->parentWidget()) == sak::ui::kSpacingMedium;
        if (command_bar && !chevron &&
            (button->width() != kCompactButtonHeight || button->height() != kCompactButtonHeight)) {
            add(Rule::ButtonHeight,
                QStringLiteral("%1 is %2x%3: a command bar's icon-only button is %4x%4")
                    .arg(describe(button))
                    .arg(button->width())
                    .arg(button->height())
                    .arg(kCompactButtonHeight));
            return;
        }
        const bool fits = chevron ? button->width() >= button->height()
                                  : button->width() == button->height();
        if (!fits) {
            add(Rule::IconButtonShape,
                QStringLiteral("%1 is %2 wide and %3 tall: %4")
                    .arg(describe(button))
                    .arg(button->width())
                    .arg(button->height())
                    .arg(chevron ? QStringLiteral("a menu button is never narrower than tall")
                                 : QStringLiteral("an icon-only button is square")));
        }
    }

    /// A command-bar flyout is 28 tall and P + icon + gap + chevron + P wide, within 1 px for the
    /// 1.5 scale's rounding (52 px at 1x with the 16 px icon), so its icon and chevron, centered as
    /// one group (button_label_layout.h), end at least kFlyoutPadding inside each edge: the chevron
    /// never on the button's edge or its neighbor's (lane L13b's batch-6 rule, 2026-11-20).
    void checkFlyoutWidth(const QAbstractButton* button) {
        // The icon's own width, as L13b's explorerCompactButtonWidthPx(icon_width, true) takes it.
        const int group = button->iconSize().width() + sak::ui::kUiIconChevronGap +
                          sak::ui::kUiMenuChevronSize;
        const int expected = kFlyoutPadding + group + kFlyoutPadding;
        record(QStringLiteral("command-bar flyout width"), button->width());
        const int inset = (button->width() - group) / 2;
        if (std::abs(button->width() - expected) > 1 || inset < kFlyoutPadding - 1 ||
            button->height() != kCompactButtonHeight) {
            add(Rule::ButtonHeight,
                QStringLiteral("%1 is %2x%3, not %4x%5 (padding, icon, gap, chevron, padding); its "
                               "chevron ends %6 px inside the edge (at least %7)")
                    .arg(describe(button))
                    .arg(button->width())
                    .arg(button->height())
                    .arg(expected)
                    .arg(kCompactButtonHeight)
                    .arg(inset)
                    .arg(kFlyoutPadding));
        }
    }

    /// A button's icon is drawn from device pixels at the screen's ratio: asked for its icon size
    /// at the button's ratio, the icon gives that many device pixels. An engine that applied the
    /// ratio twice gave a 150 % screen a resampled, blurred icon (File Explorer, lane L13b batch
    /// 9).
    void checkIconPixmap(const QAbstractButton* button) {
        if (button == nullptr || !button->isVisible() || button->icon().isNull()) {
            return;
        }
        const qreal ratio = button->devicePixelRatioF();
        const QSize logical = button->iconSize();
        const QPixmap drawn = button->icon().pixmap(logical, ratio);
        const QSize wanted = (QSizeF(logical) * ratio).toSize();
        const bool sharp = drawn.isNull() || (std::abs(drawn.width() - wanted.width()) <= 1 &&
                                              std::abs(drawn.height() - wanted.height()) <= 1);
        if (!sharp) {
            add(Rule::IconPixmaps,
                QStringLiteral("%1's %2x%3 icon is drawn from %4x%5 device pixels at ratio %6, not "
                               "%7x%8")
                    .arg(describe(button))
                    .arg(logical.width())
                    .arg(logical.height())
                    .arg(drawn.width())
                    .arg(drawn.height())
                    .arg(ratio)
                    .arg(wanted.width())
                    .arg(wanted.height()));
        }
    }

    void checkTextFits(const QAbstractButton* button, bool text) {
        const auto* push = qobject_cast<const QPushButton*>(button);
        if (push == nullptr || !text) {
            return;
        }
        const int box = pushButtonTextBoxHeight(push);
        const int line = push->fontMetrics().height();
        if (box < line) {
            add(Rule::ButtonHeight,
                QStringLiteral("%1 text box %2 px, shorter than its %3 px line: the padding cuts "
                               "the text")
                    .arg(describe(button))
                    .arg(box)
                    .arg(line));
        }
    }

    void checkFont(const QWidget* widget) {
        const bool has_text = !ownText(widget).isEmpty() || isFieldClass(widget) ||
                              qobject_cast<const QAbstractItemView*>(widget) != nullptr ||
                              qobject_cast<const QTabBar*>(widget) != nullptr;
        if (!has_text ||
            qobject_cast<const QAbstractItemView*>(widget->parentWidget()) != nullptr) {
            return;
        }
        const QFont font = widget->font();
        const qreal points = font.pointSizeF();
        if (points <= 0) {
            record(QStringLiteral("font pixel size"), font.pixelSize());
            add(Rule::TypeScale,
                QStringLiteral("%1 is set in pixels (%2 px), not a type-scale point size")
                    .arg(describe(widget))
                    .arg(font.pixelSize()));
            return;
        }
        record(QStringLiteral("font point size x10"), qRound(points * 10));
        if (!qFuzzyCompare(points, static_cast<qreal>(qRound(points))) ||
            !typeScale().contains(qRound(points))) {
            add(Rule::TypeScale,
                QStringLiteral("%1 is %2 pt, not on the type scale")
                    .arg(describe(widget))
                    .arg(points));
        }
    }

    void checkIcon(const QWidget* widget) {
        QSize size;
        if (const auto* button = qobject_cast<const QAbstractButton*>(widget);
            button != nullptr && !button->icon().isNull()) {
            size = button->iconSize();
        } else if (const auto* view = qobject_cast<const QAbstractItemView*>(widget);
                   view != nullptr && view->iconSize().isValid()) {
            size = view->iconSize();
        } else if (const auto* tabs = qobject_cast<const QTabBar*>(widget)) {
            size = tabs->iconSize();
        }
        if (!size.isValid() || size.isEmpty()) {
            return;
        }
        record(QStringLiteral("icon size"), size.height());
        if (size.width() != size.height() || !iconScale().contains(size.height())) {
            add(Rule::IconSize,
                QStringLiteral("%1 draws its icon at %2x%3")
                    .arg(describe(widget))
                    .arg(size.width())
                    .arg(size.height()));
        }
    }

    void checkTexts(const QWidget* widget) {
        const QString text = visibleTextOf(widget);
        for (const auto code : text.toUcs4()) {
            if (isTriangleCodePoint(static_cast<char32_t>(code))) {
                add(Rule::Triangles,
                    QStringLiteral("%1 shows U+%2")
                        .arg(describe(widget), QString::number(code, kHexBase).toUpper()));
                return;
            }
        }
    }

    void checkStatusBar(const QWidget* widget, const QWidget* main_status_bar_owner) {
        const auto* bar = qobject_cast<const QStatusBar*>(widget);
        if (bar != nullptr && bar->parentWidget() != main_status_bar_owner) {
            add(Rule::PanelStatusBar,
                QStringLiteral("%1 is a status bar inside a panel").arg(describe(widget)));
        }
        checkPanelProgressBar(widget, main_status_bar_owner);
        checkCountLabel(widget);
    }

    /// A running operation's progress is the main window's status bar's (owner, 2026-11-19),
    /// or a BusyStrip's, where the work's result will appear (sak/busy_feedback.h: lane L15's
    /// one busy look). Any other busy bar shown in a panel is a status of its own. A bar with a
    /// range is a meter (a temperature, a benchmark score: pm7 found six in Benchmark and
    /// Diagnostics) and not a status; nothing runs while the audit looks, so the busy bars are the
    /// ones it can see. Dialogs, with no main status bar, keep theirs. (EMAIL's preview loads in a
    /// BusyStrip; the rule is here so no panel's test needs its own exception, coordinator
    /// 2026-11-24.)
    void checkPanelProgressBar(const QWidget* widget, const QWidget* main_status_bar_owner) {
        const auto* bar = qobject_cast<const QProgressBar*>(widget);
        if (bar == nullptr || main_status_bar_owner == nullptr || !bar->isVisible() ||
            bar->minimum() != bar->maximum() || insideStatusBar(bar) || insideBusyStrip(bar)) {
            return;
        }
        add(Rule::PanelStatusBar,
            QStringLiteral("%1 is a busy bar inside a panel, not the main status bar's or a "
                           "BusyStrip's")
                .arg(describe(widget)));
    }

    static bool insideBusyStrip(const QWidget* widget) {
        for (const QWidget* up = widget->parentWidget(); up != nullptr; up = up->parentWidget()) {
            if (qobject_cast<const sak::BusyStrip*>(up) != nullptr) {
                return true;
            }
        }
        return false;
    }

    /// A count or summary ("12 items", "3 selected", "Found 4 files", "Ready") goes to the main
    /// status bar (owner, 2026-11-19). A page indicator that is part of a paging control ("1 of 5"
    /// between its arrows) stays.
    void checkCountLabel(const QWidget* widget) {
        const auto* label = qobject_cast<const QLabel*>(widget);
        if (label == nullptr || insideStatusBar(label)) {
            return;
        }
        static const QRegularExpression kCount(
            QStringLiteral(
                R"(^\s*((ready|idle)\.?\s*$|\d[\d,.]*\s+(of\s+\d[\d,.]*\s+)?(items?|selected|found|files?|)"
                R"(folders?|results?|match(es)?|entries|rows?|programs?|packages?|networks?|)"
                R"(events?|contacts?|attachments?|findings?|operations?)\b|(found|showing|selected)\s+\d))"),
            QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression kPageIndicator(
            QStringLiteral(R"(^\s*(page\s+)?\d+\s+(of|/)\s+\d+\s*$)"),
            QRegularExpression::CaseInsensitiveOption);
        const QString text = label->text();
        if (kCount.match(text).hasMatch() && !kPageIndicator.match(text).hasMatch()) {
            add(Rule::PanelStatusBar,
                QStringLiteral("%1 is a count or status label inside a panel")
                    .arg(describe(label)));
        }
    }

    static bool insideStatusBar(const QWidget* widget) {
        for (const QWidget* up = widget->parentWidget(); up != nullptr; up = up->parentWidget()) {
            if (qobject_cast<const QStatusBar*>(up) != nullptr) {
                return true;
            }
        }
        return false;
    }

    void checkSelection(const QWidget* widget) {
        const auto* view = qobject_cast<const QAbstractItemView*>(widget);
        if (!isSelectableGrid(view)) {
            return;
        }
        const int columns = shownColumnCount(view);
        if (columns > 1 && view->selectionBehavior() != QAbstractItemView::SelectRows) {
            add(Rule::FullRowSelection,
                QStringLiteral("%1 (%2 columns) selects single cells")
                    .arg(describe(widget))
                    .arg(columns));
        }
        const auto* tree = qobject_cast<const QTreeView*>(view);
        // Qt draws that frame without naming the widget, so the theme's "outline: 0" misses it: a
        // dotted black box around the row on Windows 10 (screen check, 2027-01-01).
        if (tree != nullptr && tree->allColumnsShowFocus()) {
            add(Rule::FullRowSelection,
                QStringLiteral("%1 has Qt's dotted focus frame around its row")
                    .arg(describe(widget)));
        }
    }

    /// Group boxes, header rows and scroll bars take the theme's one rule each; no widget restyles
    /// them in its own style sheet (owner, 2026-11-19: legends, rounded header ends, pill bars).
    void checkCentralRules(const QWidget* widget) {
        const QString sheet = widget->styleSheet();
        for (const char* type : {"QGroupBox", "QHeaderView", "QScrollBar"}) {
            if (sheet.contains(QLatin1String(type))) {
                add(Rule::CentralRules,
                    QStringLiteral("%1 restyles %2 in its own style sheet")
                        .arg(describe(widget), QString::fromLatin1(type)));
            }
        }
    }

    /// Side-by-side panes in a splitter. Panes with a header row: each pane's content box (its
    /// view, text box or group) starts on one line, so their header rows are one height and the
    /// splitter handles do not stand above the boxes (owner, 2026-11-19, Advanced Search). Panes
    /// with no header row get no fake one: their outer frames share one top line and one bottom
    /// line (coordinator, 2026-11-23, File Explorer's sidebar beside its tab strip).
    void checkSplitter(const QWidget* widget) {
        const auto* splitter = qobject_cast<const QSplitter*>(widget);
        if (splitter == nullptr || splitter->orientation() != Qt::Horizontal) {
            return;
        }
        QList<QPair<const QWidget*, QRect>> frames;
        QList<QPair<const QWidget*, QRect>> outer_boxes;
        qsizetype headed = 0;
        for (int index = 0; index < splitter->count(); ++index) {
            const QWidget* pane = splitter->widget(index);
            const QRect outer =
                pane != nullptr && pane->isVisible() ? paneOuterFrame(pane, splitter) : QRect();
            if (outer.isValid()) {
                frames.append({pane, outer});
                outer_boxes.append({pane, paneOuterBox(pane, splitter, outer)});
                headed += paneHasHeaderRow(pane, splitter, outer.top()) ? 1 : 0;
            }
        }
        // Every pane with a header row: their boxes start on one line. Any pane without one: no
        // fake header, and every pane's outer edges, a header row included, share the top and
        // bottom lines (File Explorer: the sidebar, the tab strip and the info pane's pill).
        if (headed == frames.size()) {
            checkPaneBoxTops(splitter, frames);
        } else {
            checkHeaderlessPanes(outer_boxes);
        }
    }

    /// Panes with a header row: each pane's first content box starts on the first pane's line.
    void checkPaneBoxTops(const QSplitter* splitter,
                          const QList<QPair<const QWidget*, QRect>>& frames) {
        QList<QPair<const QWidget*, int>> tops;
        for (const auto& frame : frames) {
            const int top = firstBoxTop(frame.first, splitter);
            if (top != std::numeric_limits<int>::max()) {
                tops.append({frame.first, top});
            }
        }
        for (const auto& [pane, top] : tops) {
            const int gap = top - tops.first().second;
            if (std::abs(gap) > kRowCentreTolerancePx) {
                add(Rule::MultiPane,
                    QStringLiteral("%1: its box starts %2 px below the first pane's (%3)")
                        .arg(describe(pane))
                        .arg(gap)
                        .arg(describe(tops.first().first)));
            }
        }
    }

    /// Panes not all with a header row: each pane's outer box starts on the first pane's top line
    /// and ends on its bottom line.
    void checkHeaderlessPanes(const QList<QPair<const QWidget*, QRect>>& frames) {
        if (frames.isEmpty()) {
            return;
        }
        const auto& [first_pane, first] = frames.first();
        for (const auto& [pane, outer] : frames) {
            const int top_gap = outer.top() - first.top();
            const int bottom_gap = outer.bottom() - first.bottom();
            if (std::abs(top_gap) > kRowCentreTolerancePx ||
                std::abs(bottom_gap) > kRowCentreTolerancePx) {
                add(Rule::MultiPane,
                    QStringLiteral("%1: beside a pane with no header row, its outer box starts "
                                   "%2 px and ends %3 px off the first pane's (%4): y %5 to %6 "
                                   "against %7 to %8")
                        .arg(describe(pane))
                        .arg(top_gap)
                        .arg(bottom_gap)
                        .arg(describe(first_pane))
                        .arg(outer.top())
                        .arg(outer.bottom())
                        .arg(first.top())
                        .arg(first.bottom()));
            }
        }
    }

    /// A view that shows a path, URL, registry key or command line shows it on one line, shortened
    /// in the middle (path_view_policy.h): word wrap broke paths after "C:" and the scanner's
    /// whole column read "C:..." (owner, 2026-11-19). A header shows its labels, not the rows'.
    void checkPathColumns(const QWidget* widget) {
        const auto* view = qobject_cast<const QAbstractItemView*>(widget);
        if (view == nullptr || view->model() == nullptr ||
            qobject_cast<const QHeaderView*>(widget) != nullptr) {
            return;
        }
        const QAbstractItemModel* model = view->model();
        const bool wraps = viewWordWraps(view);
        for (int column = 0; column < model->columnCount(); ++column) {
            if (columnCutsPaths(view, column)) {
                add(Rule::PathColumns,
                    QStringLiteral("%1 column %2 (%3) shows paths with%4 word wrap, elided %5")
                        .arg(describe(widget))
                        .arg(column)
                        .arg(model->headerData(column, Qt::Horizontal).toString(),
                             wraps ? QString() : QStringLiteral("out"),
                             view->textElideMode() == Qt::ElideMiddle
                                 ? QStringLiteral("in the middle")
                                 : QStringLiteral("at an end")));
            }
        }
    }

    /// Every column of a multi-column header is the user's to resize, the last one fills the rest,
    /// and none starts narrower than its own header text (owner, 2026-11-19: the backup wizard's
    /// Application column started as "App" with every name and group label hidden).
    void checkColumnSizing(const QWidget* widget) {
        const auto* header = qobject_cast<const QHeaderView*>(widget);
        if (!isShownHorizontalHeader(header)) {
            return;
        }
        const QList<int> shown = shownSections(header);
        if (shown.size() < 2) {
            return;
        }
        for (const int section : shown) {
            checkSectionSizing(header, section);
        }
        checkHeaderFillsRow(header);
    }

    void checkSectionSizing(const QHeaderView* header, int section) {
        constexpr int kHeaderTextPadding = 16;  // the theme's 8 px section padding each side
        const QString label = header->model()->headerData(section, Qt::Horizontal).toString();
        if (header->sectionResizeMode(section) != QHeaderView::Interactive) {
            add(Rule::ColumnSizing,
                QStringLiteral("%1 column \"%2\" is not user-resizable (mode %3)")
                    .arg(describe(header->parentWidget()), label)
                    .arg(static_cast<int>(header->sectionResizeMode(section))));
        }
        const int needed = header->fontMetrics().horizontalAdvance(label) + kHeaderTextPadding;
        if (!label.isEmpty() && header->sectionSize(section) < needed) {
            add(Rule::ColumnSizing,
                QStringLiteral("%1 column \"%2\" starts at %3 px, under its header's %4")
                    .arg(describe(header->parentWidget()), label)
                    .arg(header->sectionSize(section))
                    .arg(needed));
        }
    }

    /// The view scrolls sideways rather than squeezing its columns, and the last column fills the
    /// rest of the row.
    void checkHeaderFillsRow(const QHeaderView* header) {
        if (const auto* view = qobject_cast<const QAbstractScrollArea*>(header->parentWidget());
            view != nullptr && view->horizontalScrollBarPolicy() == Qt::ScrollBarAlwaysOff) {
            add(Rule::ColumnSizing,
                QStringLiteral("%1 never scrolls sideways, so its columns are squeezed")
                    .arg(describe(header->parentWidget())));
        }
        if (!header->stretchLastSection()) {
            add(Rule::ColumnSizing,
                QStringLiteral("%1: the last column does not fill the row")
                    .arg(describe(header->parentWidget())));
        }
    }

    /// A pick-a-set list chosen by check boxes: the check box is the selection, so nothing else
    /// highlights a row as chosen, and the first column is wide enough for the box, the tree's
    /// indentation and some of the name (owner, 2026-11-19, the backup wizard's application list).
    void checkCheckableView(const QWidget* widget) {
        const auto* view = qobject_cast<const QAbstractItemView*>(widget);
        // A check box is drawn only for an item with a check state (sak::ui::hasCheckableRows);
        // ItemIsUserCheckable alone is every table and tree widget item's default. A header shares
        // its view's model but is not the view.
        if (view == nullptr || view->model() == nullptr ||
            qobject_cast<const QHeaderView*>(view) != nullptr || !sak::ui::hasCheckableRows(view)) {
            return;
        }
        checkSelectionBand(view);
        checkSelectAllButtons(widget);
        constexpr int kSomeOfTheName = 80;
        const int first_width = firstColumnWidth(view);
        const int needed = sak::ui::kUiIconSmall + branchIndent(view) + kSomeOfTheName;
        if (first_width < needed) {
            add(Rule::CheckableViews,
                QStringLiteral("%1: its check-box column is %2 px, under %3")
                    .arg(describe(widget))
                    .arg(first_width)
                    .arg(needed));
        }
    }

    /// Owner (2026-11-20): a check-box list whose code also uses the row selection keeps a band,
    /// but the subtle one (normal text, the hover color one step stronger), never the accent
    /// fill, so a selected row is never taken for a checked one. A list whose check boxes are its
    /// selection draws no selection band; one whose check boxes follow the selection (File
    /// Explorer) keeps the accent. The names are item_view_rows.h's properties (lane L13b).
    void checkSelectionBand(const QAbstractItemView* view) {
        const bool no_selection = view->selectionMode() == QAbstractItemView::NoSelection;
        const bool boxes_are_selection = view->property("sakCheckBoxSelection").toBool();
        const bool boxes_follow = view->property("sakCheckBoxesFollowSelection").toBool();
        const bool subtle = view->property("sakSubtleSelection").toBool();
        if (!no_selection && !boxes_are_selection && !boxes_follow && !subtle) {
            add(Rule::CheckableSelectionBand,
                QStringLiteral("%1 has check boxes and a row selection drawn in the accent: the "
                               "subtle band, or the check boxes as the selection")
                    .arg(describe(view)));
        }
    }

    /// The header's check box is Select All and Select None (owner, 2026-11-19): no buttons for
    /// them beside the list.
    void checkSelectAllButtons(const QWidget* view) {
        for (const QPushButton* button : view->window()->findChildren<QPushButton*>()) {
            const QString text = button->text().remove(QLatin1Char('&')).toLower();
            if (isSelectAllOrNoneText(text) && button->isVisible() &&
                button->parentWidget() == view->parentWidget()) {
                add(Rule::CheckableViews,
                    QStringLiteral("%1 sits beside %2: the header's check box does that")
                        .arg(describe(button), describe(view)));
            }
        }
    }

    /// No colon after a form label (owner, 2026-11-19): a one-line label that ends in ":".
    void checkFormLabel(const QWidget* widget) {
        const auto* label = qobject_cast<const QLabel*>(widget);
        if (label == nullptr || label->wordWrap()) {
            return;
        }
        static const QRegularExpression kTags(QStringLiteral("<[^>]*>"));
        QString text = label->text();
        text.remove(kTags);
        text = text.remove(QLatin1Char('&')).trimmed();
        constexpr int kLongestLabel = 48;
        if (text.endsWith(QLatin1Char(':')) && text.size() <= kLongestLabel &&
            !text.contains(QLatin1Char('\n'))) {
            add(Rule::FormLabels, QStringLiteral("%1 ends in a colon").arg(describe(widget)));
        }
    }

    /// What stands nearest to @p field's left, on its line: its label, or null when that is no
    /// label. Read off the page, not off the layouts the label policy reads.
    static const QLabel* labelLeftOf(const QWidget* field) {
        const QWidget* window = field->window();
        const auto spotOf = [window](const QWidget* widget) {
            return QRect(widget->mapTo(window, QPoint(0, 0)), widget->size());
        };
        const QRect spot = spotOf(field);
        constexpr int kLabelReachPx = 200;
        int nearest = kLabelReachPx;
        const QLabel* label = nullptr;
        for (const QWidget* other : window->findChildren<QWidget*>()) {
            if (!other->isVisible() || other->isAncestorOf(field) || field->isAncestorOf(other)) {
                continue;
            }
            const QRect place = spotOf(other);
            const int gap = spot.left() - place.right();
            const int line = spot.center().y();
            if (gap < 0 || gap > nearest || place.top() > line || place.bottom() < line) {
                continue;
            }
            nearest = gap;
            label = qobject_cast<const QLabel*>(other);
        }
        return label;
    }

    /// A disabled field's label is dimmed with it.
    void checkDisabledFieldLabel(const QWidget* field) {
        if (!sak::ui::isLabeledField(field) || field->isEnabled() || !field->isVisible()) {
            return;
        }
        const QLabel* label = labelLeftOf(field);
        if (label != nullptr && label->isEnabled() &&
            (label->buddy() == field || label->text().trimmed().endsWith(QLatin1Char(':')))) {
            add(Rule::FieldLabels,
                QStringLiteral("%1 looks enabled, and its field %2 is not")
                    .arg(describe(label), describe(field)));
        }
    }

    /// The slider switch is the Log switch only; any other on/off control is a check box (owner,
    /// 2026-11-19: Email Inspector's Images and HTML, Wi-Fi's Location header).
    void checkToggle(const QWidget* widget) {
        const auto* toggle = qobject_cast<const sak::LogToggleSwitch*>(widget);
        // The Log switch is the one labeled Log with the log window's tool tip: a second switch
        // keeps the class's default tool tip, so the label is read too (b11's drill).
        if (toggle != nullptr && (toggle->toolTip() != QStringLiteral("Toggle log window") ||
                                  toggle->accessibleName() != QStringLiteral("Log"))) {
            add(Rule::Toggles,
                QStringLiteral("%1 (\"%2\") is a slider switch that is not the Log switch")
                    .arg(describe(widget), toggle->accessibleName()));
        }
    }

    /// A wizard's buttons say "Back", "Next", "Skip": no "<" or ">" drawn as arrows (owner,
    /// 2026-11-19).
    void checkWizardButton(const QWidget* widget) {
        const auto* button = qobject_cast<const QAbstractButton*>(widget);
        if (button == nullptr || qobject_cast<const QWizard*>(button->window()) == nullptr) {
            return;
        }
        const QString text = button->text();
        if (text.contains(QLatin1Char('<')) || text.contains(QLatin1Char('>'))) {
            add(Rule::Chevrons,
                QStringLiteral("wizard button \"%1\" draws an arrow with \"<\" or \">\"")
                    .arg(text));
        }
    }

    void checkGroupBox(QWidget* widget) {
        auto* group = qobject_cast<QGroupBox*>(widget);
        if (group == nullptr || group->title().isEmpty()) {
            return;
        }
        QStyleOptionGroupBox option;
        option.initFrom(group);
        option.text = group->title();
        option.lineWidth = 1;
        option.midLineWidth = 0;
        option.textAlignment = group->alignment();
        option.subControls = QStyle::SC_GroupBoxFrame | QStyle::SC_GroupBoxLabel;
        if (group->isCheckable()) {
            option.subControls |= QStyle::SC_GroupBoxCheckBox;
        }
        const QRect label = group->style()->subControlRect(
            QStyle::CC_GroupBox, &option, QStyle::SC_GroupBoxLabel, group);
        const QRect frame = group->style()->subControlRect(
            QStyle::CC_GroupBox, &option, QStyle::SC_GroupBoxFrame, group);
        const int centre_gap = std::abs(label.center().y() - frame.top());
        record(QStringLiteral("group title center minus border"), label.center().y() - frame.top());
        record(QStringLiteral("group title left inset"), label.left() - frame.left());
        // Saved Networks' search row stood 11 px lower than the first field of Network Details
        // beside it, and a settings dialog's groups were indented by 9 px more than another's
        // (screen check, 2027-01-01).
        if (group->layout() != nullptr && !group->layout()->contentsMargins().isNull()) {
            const QMargins extra = group->layout()->contentsMargins();
            add(Rule::GroupBoxTitle,
                QStringLiteral("%1: its layout adds %2, %3, %4, %5 px to the theme's padding")
                    .arg(describe(widget))
                    .arg(extra.left())
                    .arg(extra.top())
                    .arg(extra.right())
                    .arg(extra.bottom()));
        }
        if (centre_gap > kLegendCentreTolerancePx) {
            add(Rule::GroupBoxTitle,
                QStringLiteral("%1: title center %2 px from the border line")
                    .arg(describe(widget))
                    .arg(label.center().y() - frame.top()));
        }
    }

    void recordSurface(const QWidget* widget) {
        recordSheetBackgrounds(widget);
        recordPaletteFill(widget);
        const auto* frame = qobject_cast<const QFrame*>(widget);
        if (frame != nullptr && isNativeSquareFrame(*frame)) {
            add(Rule::SurfaceInventory,
                QStringLiteral("%1: native frame shape %2 (square corners)")
                    .arg(describe(widget))
                    .arg(static_cast<int>(frame->frameShape())));
        }
    }

    void recordSheetBackgrounds(const QWidget* widget) {
        static const QRegularExpression kBackground(
            QStringLiteral(R"((?<![-\w])background(?:-color)?\s*:\s*([^;}]+))"));
        auto matches = kBackground.globalMatch(widget->styleSheet());
        QStringList values;
        while (matches.hasNext()) {
            const QString value = matches.next().captured(1).trimmed();
            if (value != QStringLiteral("transparent") &&
                !value.startsWith(QStringLiteral("palette("))) {
                values << value.left(60);
            }
        }
        values.removeDuplicates();
        if (!values.isEmpty()) {
            add(Rule::SurfaceInventory,
                QStringLiteral("%1: style sheet background %2")
                    .arg(describe(widget), values.join(QStringLiteral(" | "))));
        }
    }

    void recordPaletteFill(const QWidget* widget) {
        if (widget->autoFillBackground() &&
            widget->palette().color(widget->backgroundRole()) !=
                QApplication::palette().color(widget->backgroundRole())) {
            add(Rule::SurfaceInventory,
                QStringLiteral("%1: palette fill %2")
                    .arg(describe(widget),
                         widget->palette().color(widget->backgroundRole()).name()));
        }
    }

    void recordHeaderLabel(const QWidget* widget) {
        const auto* label = qobject_cast<const QLabel*>(widget);
        if (label == nullptr || label->text().isEmpty() || !label->pixmap().isNull()) {
            return;
        }
        const QFont font = label->font();
        const bool heading = font.weight() >= QFont::DemiBold ||
                             font.pointSizeF() > sak::ui::kFontSizeBody;
        if (!heading) {
            return;
        }
        const QString sheet = label->styleSheet();
        QStringList look{QStringLiteral("%1 pt").arg(font.pointSizeF()),
                         QStringLiteral("weight %1").arg(static_cast<int>(font.weight()))};
        for (const char* property : {"background", "border", "padding", "margin"}) {
            if (sheet.contains(QLatin1String(property))) {
                look << QString::fromLatin1(property);
            }
        }
        add(Rule::HeaderInventory,
            QStringLiteral("%1: %2").arg(describe(label), look.join(QStringLiteral(", "))));
    }

    /// Measured, not yet ruled: list and table row heights, header heights, tab heights.
    void recordRowsAndTabs(const QWidget* widget) {
        if (const auto* view = qobject_cast<const QAbstractItemView*>(widget);
            view != nullptr && view->model() != nullptr && view->model()->rowCount() > 0) {
            record(QStringLiteral("row height (%1)")
                       .arg(QString::fromLatin1(view->metaObject()->className())),
                   view->sizeHintForRow(0));
        }
        if (const auto* header = qobject_cast<const QHeaderView*>(widget);
            header != nullptr && header->orientation() == Qt::Horizontal) {
            record(QStringLiteral("header height"), header->height());
        }
        if (const auto* bar = qobject_cast<const QTabBar*>(widget);
            bar != nullptr && bar->count()) {
            record(QStringLiteral("tab height"), bar->tabRect(0).height());
        }
    }

    void checkArrowButton(const QWidget* widget) {
        const auto* tool = qobject_cast<const QToolButton*>(widget);
        if (tool != nullptr && tool->arrowType() != Qt::NoArrow) {
            add(Rule::Chevrons,
                QStringLiteral("%1 draws Qt's filled arrow (arrowType)").arg(describe(widget)));
        }
    }

    void checkLayoutTree(QLayout* layout) {
        if (m_seenLayouts.contains(layout)) {
            return;
        }
        m_seenLayouts.insert(layout);
        checkLayoutTokens(layout);
        checkRowCentres(layout);
        checkButtonGaps(layout);
        for (int i = 0; i < layout->count(); ++i) {
            if (QLayout* inner = layout->itemAt(i)->layout()) {
                checkLayoutTree(inner);
            }
        }
    }

    /// Adjacent buttons in a row stand at least their row role's gap apart: never touching, never a
    /// chevron on its neighbor's edge (owner, 2026-11-20, File Explorer's Selection flyout).
    void checkButtonGaps(const QLayout* layout) {
        const auto* row = qobject_cast<const QBoxLayout*>(layout);
        if (!isHorizontal(row) || holdsATabBar(row)) {
            return;
        }
        const QAbstractButton* previous = nullptr;
        for (int i = 0; i < row->count(); ++i) {
            const QWidget* item = row->itemAt(i)->widget();
            if (item == nullptr || !item->isVisible()) {
                continue;
            }
            const auto* button = qobject_cast<const QAbstractButton*>(item);
            if (button != nullptr && previous != nullptr &&
                !oneSegmentedControl(previous, button)) {
                checkGap(previous, button, minButtonGap(row->parentWidget()));
            }
            previous = button;
        }
    }

    void checkGap(const QAbstractButton* left, const QAbstractButton* right, int least) {
        const int gap = right->geometry().left() - left->geometry().right() - 1;
        record(QStringLiteral("gap between adjacent buttons"), gap);
        if (gap < least) {
            add(Rule::ButtonGaps,
                QStringLiteral("%1 and %2 are %3 px apart, under %4")
                    .arg(describe(left), describe(right))
                    .arg(gap)
                    .arg(least));
        }
    }

    /// @p layout's margins when they are off the scale, as one entry; recorded for the report.
    /// A wizard page's own margins are WizardPageInset's and are left out (isWizardPageLayout).
    QStringList offScaleMargins(const QLayout* layout) {
        if (isWizardPageLayout(layout)) {
            return {};
        }
        const QMargins m = layout->contentsMargins();
        for (const int side : {m.left(), m.top(), m.right(), m.bottom()}) {
            record(QStringLiteral("layout margin"), side);
        }
        if (marginsOnScale(m)) {
            return {};
        }
        return {QStringLiteral("margins %1,%2,%3,%4")
                    .arg(m.left())
                    .arg(m.top())
                    .arg(m.right())
                    .arg(m.bottom())};
    }

    void checkLayoutTokens(const QLayout* layout) {
        if (qobject_cast<const QStackedLayout*>(layout) != nullptr) {
            return;  // QStackedLayout::setGeometry gives the page the whole rect: no margins drawn
        }
        QStringList off = offScaleMargins(layout);
        for (const int spacing : layoutSpacings(layout)) {
            if (spacing < 0) {
                continue;
            }
            record(QStringLiteral("layout spacing"), spacing);
            if (!spacingScale().contains(spacing)) {
                off << QStringLiteral("spacing %1").arg(spacing);
            }
        }
        if (!off.isEmpty() && layout->count() > 0) {
            add(Rule::LayoutTokens,
                QStringLiteral("%1: %2 off the spacing scale")
                    .arg(describeLayout(layout), off.join(QStringLiteral(", "))));
        }
    }

    void checkRowCentres(const QLayout* layout) {
        const auto* box = qobject_cast<const QBoxLayout*>(layout);
        if (!isHorizontal(box)) {
            return;
        }
        QList<const QWidget*> controls;
        for (int i = 0; i < box->count(); ++i) {
            const QWidget* item = box->itemAt(i)->widget();
            if (item != nullptr && item->isVisible() && isRowControl(item)) {
                controls << item;
            }
        }
        if (controls.size() < 2) {
            return;
        }
        const int first = controls.first()->geometry().center().y();
        for (const QWidget* control : controls) {
            const int gap = control->geometry().center().y() - first;
            if (std::abs(gap) > kRowCentreTolerancePx) {
                add(Rule::RowCentre,
                    QStringLiteral("%1 sits %2 px off the center of %3 in its row")
                        .arg(describe(control))
                        .arg(gap)
                        .arg(describe(controls.first())));
            }
        }
    }

    QString m_view;
    std::vector<Finding> m_findings;
    QSet<const QWidget*> m_seen;
    QSet<const QLayout*> m_seenLayouts;
    QMap<QString, QMap<int, int>> m_values;
};

// -- Views -----------------------------------------------------------------------------------

QString fileSafe(QString name) {
    name.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9-]+")), QStringLiteral("_"));
    return name;
}

/// Makes @p tabs reachable on screen: every tab widget around it shows the page it sits on.
void revealTabWidget(QTabWidget* tabs) {
    for (QWidget* child = tabs; child != nullptr; child = child->parentWidget()) {
        QTabWidget* outer = nullptr;
        for (QWidget* up = child->parentWidget(); outer == nullptr && up != nullptr;
             up = up->parentWidget()) {
            outer = qobject_cast<QTabWidget*>(up);
        }
        if (outer == nullptr) {
            return;
        }
        for (int index = 0; index < outer->count(); ++index) {
            if (outer->widget(index)->isAncestorOf(tabs)) {
                outer->setCurrentIndex(index);
            }
        }
        child = outer;
    }
}

/// Shows every tab and inner tab of the real main window once, so every lazy panel is built.
void showEveryTab(QWidget& window) {
    bool more = true;
    while (more) {
        more = false;
        for (QTabWidget* tabs : window.findChildren<QTabWidget*>()) {
            if (tabs->property("sakUniformityVisited").toBool()) {
                continue;
            }
            tabs->setProperty("sakUniformityVisited", true);
            more = true;
            for (int index = 0; index < tabs->count(); ++index) {
                tabs->setCurrentIndex(index);
                QCoreApplication::processEvents();
            }
            tabs->setCurrentIndex(0);
        }
    }
}

/// The tab widget that owns @p bar's page tree: the one whose page is @p page's ancestor.
QString tabPath(QTabWidget* tabs, int index) {
    QStringList parts{tabs->tabText(index)};
    for (QWidget* up = tabs->parentWidget(); up != nullptr; up = up->parentWidget()) {
        if (auto* outer = qobject_cast<QTabWidget*>(up)) {
            for (int i = 0; i < outer->count(); ++i) {
                if (outer->widget(i)->isAncestorOf(tabs)) {
                    parts.prepend(outer->tabText(i));
                }
            }
        }
    }
    return parts.join(QStringLiteral(" > ")).remove(QLatin1Char('&'));
}

struct DialogView {
    QString name;
    std::function<std::unique_ptr<QWidget>()> make;
    /// For a wizard: the page ids to show in turn. Empty for a dialog.
    bool wizard = false;
    /// Whether what the gate reads appears only once the window's opening work ends (the Email
    /// File Scanner's count): the gate waits for that work first, every time. Not the wizards,
    /// whose opening scans size whole profiles (over 30 s on testpc2) and change nothing the gate
    /// reads.
    bool firstWorkShows = false;
    /// Whether showing the window looks up every vendor's current release (the Linux ISO
    /// dialog's showEvent): the gate then checks that each look-up reached the suite's stand-in.
    bool looksUpVendors = false;
};

/// How long a shown dialog may take to start its first vendor look-up. The stand-in answers at
/// once on a pool thread, so this is only a ceiling for a loaded runner.
constexpr int kVendorLookupWaitMs = 10'000;

/// The download library's web for this suite. Showing the Linux ISO dialog looks up every
/// vendor's current release, and before this stand-in that sent the suite to 33 vendors' servers on
/// every run (CI's network gate, run 46884381461). Every look-up is counted and refused, as an
/// offline PC would refuse it.
sak::image_catalog::Fetcher offlineVendorWeb(const std::shared_ptr<std::atomic<int>>& asked) {
    return [asked](const QUrl& /*url*/) {
        ++*asked;
        sak::image_catalog::FetchResult refused;
        refused.error = QStringLiteral("This suite reaches no network");
        return refused;
    };
}

}  // namespace

class UiUniformityTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void theAddressPathIsCenteredInItsField();
    void cleanupTestCase();
    void fieldsAreOneHeight();
    void numberBoxTextStartsWhereALineEditsDoes();
    void noFrameIsDrawnByQt();
    void everyDialogFitsASmallScreen();
    void aDisabledFieldsLabelIsDimmed();
    void buttonsAreStandardOrCompact();
    void sameRowControlsShareACentreLine();
    void layoutsUseTheSpacingScale();
    void textUsesTheTypeScale();
    void iconsUseTheIconSizes();
    void arrowsComeFromTheOneChevronSet();
    void noUnicodeTrianglesInText();
    void noPanelHasItsOwnStatusBar();
    void everyToolPageHasOneFooterRow();
    void multiColumnViewsSelectWholeRows();
    void groupBoxTitlesSitOnTheirBorder();
    void groupsHeadersAndScrollBarsTakeTheirCentralRule();
    void sideBySidePanesStartOnOneLine();
    void pathColumnsShowWholePaths();
    void columnsAreResizableAndReadable();
    void checkBoxListsAreChosenByTheirCheckBoxes();
    void checkBoxListSelectionsAreSubtle();
    void actionLinksAreCompactFlatAndLeftAligned();
    void adjacentButtonsKeepTheirGap();
    void iconOnlyButtonsAreSquare();
    void buttonIconsAreDrawnAtTheScreensRatio();
    void formLabelsHaveNoColon();
    void theLogSwitchIsTheOnlySliderSwitch();
    void paneBoxesAreMeasuredAsDrawn();
    void aPanelsProgressBarIsABusyStrips();
    void treeBranchChevronsAreSolidAndReadable();
    void wizardPagesSitSixteenPixelsIn();
    void reportOnlyFamiliesSayWhy();

private:
    void auditTheme(sak::ui::ThemePreference preference, const QString& theme);
    void auditMainWindow(const QString& theme);
    void auditDialogs(const QString& theme);
    std::vector<DialogView> dialogViews();
    void expectVendorLookups(const DialogView& entry,
                             const QString& theme,
                             int lookups_before) const;
    void auditFooters();
    void auditHeaderlessPaneFixture();
    void auditCheckBoxListFixture();
    void auditFooter(QWidget* page, const QString& top);
    int checkFooterRowOrder(const QBoxLayout& row, const QWidget* toggle);
    void recordEmptyBand(QWidget* page, QWidget* toggle, const QString& view);
    void saveShot(QWidget* widget, const QString& theme, const QString& view) const;
    QStringList findings(Rule rule) const { return m_audit.findings(rule, true); }
    void expectNoFindings(Rule rule);

    std::unique_ptr<sak::MainWindow> m_window;
    UniformityAudit m_audit;
    std::unique_ptr<WindowsISODownloader> m_windows_downloader;
    std::unique_ptr<LinuxISODownloader> m_linux_downloader;
    /// Vendor look-ups the stand-in answered (pool threads count them).
    std::shared_ptr<std::atomic<int>> m_vendor_lookups = std::make_shared<std::atomic<int>>(0);
};

// Each segment of File Explorer's path took a text button's 32 px inside the 32 px field and its
// margins, so the path stood 2 px lower than the search box's text (screen check, 2027-01-01).
void UiUniformityTests::theAddressPathIsCenteredInItsField() {
    sak::FileExplorerBreadcrumb crumb;
    crumb.setFixedHeight(sak::ui::kUiFieldHeight);
    crumb.setPath(QStringLiteral("C:/a/b/c/d/e/f/g"));
    crumb.show();
    QVERIFY(QTest::qWaitForWindowExposed(&crumb));
    const auto buttons = crumb.findChildren<QPushButton*>(Qt::FindDirectChildrenOnly);
    QVERIFY(buttons.size() > 1);
    for (const QPushButton* button : buttons) {
        const int off = button->geometry().center().y() - crumb.rect().center().y();
        QVERIFY2(std::abs(off) <= 1,
                 qPrintable(QStringLiteral("\"%1\" is %2 px off the field's middle")
                                .arg(button->text())
                                .arg(off)));
        QVERIFY2(crumb.rect().adjusted(1, 1, -1, -1).contains(button->geometry()),
                 qPrintable(button->text()));
    }
}

void UiUniformityTests::initTestCase() {
    // Installed first and kept for the whole run, never put back: a look-up still running on a
    // pool thread at teardown must be answered here too, not by the network.
    LinuxISODownloader::setStandInsForTesting(LinuxISODownloader::StandIns{
        .fetcher = offlineVendorWeb(m_vendor_lookups), .transfer = {}});
    sak::ConfigManager::instance().setThemePreference(QStringLiteral("light"));
    sak::ui::initializeAppTheme(*qApp);
    m_window = std::make_unique<sak::MainWindow>();
    constexpr int kReviewWidth = 1280;
    constexpr int kReviewHeight = 860;
    m_window->resize(kReviewWidth, kReviewHeight);
    m_window->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_window.get()));
    showEveryTab(*m_window);
    m_windows_downloader = std::make_unique<WindowsISODownloader>();
    m_linux_downloader = std::make_unique<LinuxISODownloader>();

    auditTheme(sak::ui::ThemePreference::Light, QStringLiteral("light"));
    auditTheme(sak::ui::ThemePreference::Dark, QStringLiteral("dark"));
    sak::ui::setThemePreference(*qApp, sak::ui::ThemePreference::Light);
    auditFooters();
    auditHeaderlessPaneFixture();
    auditCheckBoxListFixture();

    const QString report = qEnvironmentVariable("SAK_UI_AUDIT_REPORT");
    if (!report.isEmpty()) {
        m_audit.writeReport(report);
    }
}

void UiUniformityTests::cleanupTestCase() {
    m_window.reset();
    sak::ui::setThemePreference(*qApp, sak::ui::ThemePreference::System);
}

void UiUniformityTests::auditTheme(sak::ui::ThemePreference preference, const QString& theme) {
    sak::ui::setThemePreference(*qApp, preference);
    QCoreApplication::processEvents();
    m_audit.setView(QStringLiteral("app style sheet"));
    m_audit.checkStyleSheetImages(QStringLiteral("app style sheet (%1)").arg(theme),
                                  qApp->styleSheet());
    m_audit.checkRequiredArrowRules(theme, qApp->styleSheet());
    m_audit.forgetSeen();
    auditMainWindow(theme);
    auditDialogs(theme);
}

void UiUniformityTests::saveShot(QWidget* widget, const QString& theme, const QString& view) const {
    const QString dir = qEnvironmentVariable("SAK_THEME_SCREENSHOT_DIR");
    if (dir.isEmpty()) {
        return;
    }
    QDir().mkpath(dir);
    widget->grab().save(QDir(dir).filePath(QStringLiteral("%1-%2.png").arg(theme, fileSafe(view))));
}

void UiUniformityTests::auditMainWindow(const QString& theme) {
    auto* main_tabs = qobject_cast<QTabWidget*>(m_window->centralWidget());
    QVERIFY(main_tabs != nullptr);
    for (int index = 0; index < main_tabs->count(); ++index) {
        main_tabs->setCurrentIndex(index);
        QCoreApplication::processEvents();
        QWidget* page = main_tabs->widget(index);
        const QString top = main_tabs->tabText(index).remove(QLatin1Char('&'));
        const auto subs = page->findChildren<QTabWidget*>();
        // The page itself, then each sub-tab page in turn; each widget is checked where it is
        // first seen.
        m_audit.setView(top);
        saveShot(m_window.get(), theme, top);
        m_audit.check(m_window->statusBar(), m_window.get());
        m_audit.check(page, m_window.get());
        for (QTabWidget* sub : subs) {
            for (int sub_index = 0; sub_index < sub->count(); ++sub_index) {
                revealTabWidget(sub);
                sub->setCurrentIndex(sub_index);
                QCoreApplication::processEvents();
                if (!sub->isVisible()) {
                    continue;
                }
                const QString view = tabPath(sub, sub_index);
                m_audit.setView(view);
                saveShot(m_window.get(), theme, view);
                m_audit.check(sub->widget(sub_index), m_window.get());
            }
            sub->setCurrentIndex(0);
        }
    }
    main_tabs->setCurrentIndex(0);
    QCoreApplication::processEvents();
}

/// Every dialog and wizard the gate opens, in order.
std::vector<DialogView> UiUniformityTests::dialogViews() {
    std::vector<DialogView> dialogs;
    dialogs.push_back({QStringLiteral("Image Flasher Settings"),
                       [] { return std::make_unique<ImageFlasherSettingsDialog>(); }});
    dialogs.push_back({QStringLiteral("Windows ISO Download"), [this] {
                           return std::make_unique<WindowsISODownloadDialog>(
                               m_windows_downloader.get());
                       }});
    dialogs.push_back(
        {QStringLiteral("Linux ISO Download"),
         [this] { return std::make_unique<LinuxISODownloadDialog>(m_linux_downloader.get()); },
         false,
         false,
         true});
    dialogs.push_back({QStringLiteral("Email File Scanner"),
                       [] { return std::make_unique<sak::EmailFileScannerDialog>(); },
                       false,
                       true});
    dialogs.push_back({QStringLiteral("Backup Wizard"),
                       [] { return std::make_unique<sak::UserProfileBackupWizard>(); },
                       true});
    dialogs.push_back({QStringLiteral("Restore Wizard"),
                       [] { return std::make_unique<sak::UserProfileRestoreWizard>(); },
                       true});
    return dialogs;
}

/// For a window whose show looks up every vendor's release: the look-ups that show started went
/// to the suite's stand-in, not to the vendors. A miss is reported per theme, and the audit goes
/// on with the next window.
void UiUniformityTests::expectVendorLookups(const DialogView& entry,
                                            const QString& theme,
                                            int lookups_before) const {
    if (!entry.looksUpVendors) {
        return;
    }
    QTRY_VERIFY2_WITH_TIMEOUT(m_vendor_lookups->load() > lookups_before,
                              qPrintable(
                                  QStringLiteral("%1 (%2): no vendor look-up reached the "
                                                 "suite's stand-in, so it went to the network")
                                      .arg(entry.name, theme)),
                              kVendorLookupWaitMs);
}

void UiUniformityTests::auditDialogs(const QString& theme) {
    for (const DialogView& entry : dialogViews()) {
        std::unique_ptr<QWidget> window = entry.make();
        auto* wizard = qobject_cast<QWizard*>(window.get());
        const QList<int> pages = wizard != nullptr ? wizard->pageIds() : QList<int>{-1};
        watchFirstPaints(wizard);
        for (const int page_id : pages) {
            if (wizard != nullptr) {
                wizard->setStartId(page_id);
                wizard->restart();
            }
            const int lookups_before = m_vendor_lookups->load();
            window->show();
            if (!QTest::qWaitForWindowExposed(window.get())) {
                continue;
            }
            expectVendorLookups(entry, theme, lookups_before);
            waitForFirstPaint(wizard, entry.name);
            waitForFirstWork(window.get(), entry.name, entry.firstWorkShows);
            QCoreApplication::processEvents();
            QString view = entry.name;
            if (wizard != nullptr && wizard->currentPage() != nullptr) {
                const QString title = wizard->currentPage()->title();
                view += QStringLiteral(" > %1").arg(title.isEmpty() ? QString::number(page_id)
                                                                    : title);
            }
            m_audit.setView(view);
            saveShot(window.get(), theme, view);
            m_audit.check(window.get(), nullptr);
            m_audit.checkLeastHeight(window.get());
            if (wizard != nullptr) {
                // The page's margins follow its geometry (WizardPageInset): one more pass lets the
                // last layout request land before the inset is measured.
                QCoreApplication::processEvents();
                m_audit.checkWizardInset(wizard);
            }
        }
        window->close();
    }
}

// Two panes with no header row, a sidebar list beside a tab strip, shaped like File Explorer's,
// run through the same multi-pane rule as every real splitter. File Explorer itself is a pending
// row while lane L6c holds its panel, so the headerless case is drilled here (coordinator,
// 2026-11-23); Wi-Fi Manager's two group boxes are the real headerless panes that stay green.
void UiUniformityTests::auditHeaderlessPaneFixture() {
    constexpr int kFixtureWidth = 640;
    constexpr int kFixtureHeight = 400;
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* splitter = new QSplitter(Qt::Horizontal, &window);
    layout->addWidget(splitter);
    auto* sidebar = new QWidget(splitter);
    auto* sidebar_layout = new QVBoxLayout(sidebar);
    sidebar_layout->setContentsMargins(QMargins());
    sidebar_layout->addWidget(new QListView(sidebar));
    auto* tabs = new QTabWidget(splitter);
    tabs->addTab(new QTreeView(tabs), QStringLiteral("Folder"));
    splitter->addWidget(sidebar);
    splitter->addWidget(tabs);
    window.resize(kFixtureWidth, kFixtureHeight);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();
    m_audit.setView(QStringLiteral("Fixture > headerless panes"));
    m_audit.checkPanes(splitter);
}

// A check-box list that keeps its row selection, with rows in it. The app's check-box lists are
// empty until a scan fills them, so no list the audit reaches has rows that ask for the subtle
// band (b12: the subtle-band drill did not go red); this one does, and item_view_rows sets its
// band as it does for every view the theme reaches.
void UiUniformityTests::auditCheckBoxListFixture() {
    constexpr int kFixtureWidth = 480;
    constexpr int kFixtureHeight = 240;
    constexpr int kFixtureRows = 3;
    QStandardItemModel model;
    model.setHorizontalHeaderLabels({QStringLiteral("Name"), QStringLiteral("Size")});
    for (int row = 0; row < kFixtureRows; ++row) {
        auto* name = new QStandardItem(QStringLiteral("Item %1").arg(row));
        name->setCheckable(true);
        name->setCheckState(Qt::Unchecked);
        model.appendRow({name, new QStandardItem(QStringLiteral("1 KB"))});
    }
    QTreeView view;
    view.setModel(&model);
    view.setSelectionMode(QAbstractItemView::ExtendedSelection);
    view.resize(kFixtureWidth, kFixtureHeight);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.viewport()->repaint();
    QCoreApplication::processEvents();
    m_audit.setView(QStringLiteral("Fixture > check-box list with a selection"));
    m_audit.checkCheckBoxListBand(&view);
}

// The Log switch's row: the switch at the left, anything else in the row after a stretch, at
// the row's right end (UI_STANDARD.md, "Footer"). One such row per tool page.
void UiUniformityTests::auditFooters() {
    auto* main_tabs = qobject_cast<QTabWidget*>(m_window->centralWidget());
    for (int index = 0; index < main_tabs->count(); ++index) {
        main_tabs->setCurrentIndex(index);
        QCoreApplication::processEvents();
        QWidget* page = main_tabs->widget(index);
        const QString top = main_tabs->tabText(index).remove(QLatin1Char('&'));
        m_audit.setView(top);
        auditFooter(page, top);
    }
    main_tabs->setCurrentIndex(0);
}

void UiUniformityTests::auditFooter(QWidget* page, const QString& top) {
    const QList<sak::LogToggleSwitch*> toggles = visibleLogSwitches(page);
    const bool utility = top == QStringLiteral("Help and Support") ||
                         top == QStringLiteral("About");
    if (toggles.size() != (utility ? 0 : 1)) {
        m_audit.add(Rule::Footer,
                    QStringLiteral("%1 Log switches on the page").arg(toggles.size()));
        return;
    }
    if (utility) {
        return;
    }
    sak::LogToggleSwitch* toggle = toggles.first();
    const auto* row =
        qobject_cast<QBoxLayout*>(layoutHolding(toggle->parentWidget()->layout(), toggle));
    if (row == nullptr || !isHorizontal(row)) {
        m_audit.add(Rule::Footer, QStringLiteral("the Log switch is not in a row"));
        return;
    }
    const int right_end = checkFooterRowOrder(*row, toggle);
    recordEmptyBand(page, toggle, top);
    // The rule: a footer's actions sit the same visible distance from the window's right edge on
    // every panel (the page inset). The row's own margins carry that inset where the page layout
    // has none (addLogFooter makes up the difference), so the actions must end at the row's
    // contents' right edge: Image Flasher's page layout has no margin and its row 12 px, and
    // measured against the whole row its actions read as "12 px short" though they stood where
    // every other panel's do (coordinator, 2026-11-23).
    const QRect row_rect = row->contentsRect();
    if (right_end != toggle->geometry().right() && right_end < row_rect.right() - 1) {
        m_audit.add(Rule::Footer,
                    QStringLiteral("the footer's actions end %1 px short of the right edge")
                        .arg(row_rect.right() - right_end));
    }
}

// Everything else in the Log switch's row comes after a stretch. Returns the right edge of the
// row's last visible widget.
int UiUniformityTests::checkFooterRowOrder(const QBoxLayout& row, const QWidget* toggle) {
    bool stretched = false;
    int right_end = toggle->geometry().right();
    for (int i = 0; i < row.count(); ++i) {
        QLayoutItem* item = row.itemAt(i);
        if (item->spacerItem() != nullptr && item->expandingDirections().testFlag(Qt::Horizontal)) {
            stretched = true;
        }
        const QWidget* widget = item->widget();
        if (widget == nullptr || widget == toggle || !widget->isVisible()) {
            continue;
        }
        if (!stretched) {
            m_audit.add(Rule::Footer,
                        QStringLiteral("%1 sits beside the Log switch, not at the right")
                            .arg(describe(widget)));
        }
        right_end = std::max(right_end, widget->geometry().right());
    }
    return right_end;
}

// The tallest run of rows on @p page above its footer with no visible content in it: a detail
// area that is empty until something is selected (owner, 2026-11-19, Network Adapters).
void UiUniformityTests::recordEmptyBand(QWidget* page, QWidget* toggle, const QString& view) {
    const int footer_top = toggle->mapTo(page, QPoint(0, 0)).y();
    int content_bottom = 0;
    for (QWidget* widget : page->findChildren<QWidget*>()) {
        const bool leaf = widget->findChildren<QWidget*>(Qt::FindDirectChildrenOnly).isEmpty() ||
                          qobject_cast<QAbstractScrollArea*>(widget) != nullptr ||
                          qobject_cast<QGroupBox*>(widget) != nullptr;
        if (!widget->isVisible() || !leaf || widget == toggle || toggle->isAncestorOf(widget)) {
            continue;
        }
        const int bottom = widget->mapTo(page, QPoint(0, widget->height())).y();
        if (bottom <= footer_top) {
            content_bottom = std::max(content_bottom, bottom);
        }
    }
    const int band = footer_top - content_bottom;
    m_audit.record(QStringLiteral("empty band above the footer"), band);
    m_audit.add(Rule::EmptyBandInventory, QStringLiteral("%1: %2 px").arg(view).arg(band));
}

// The one place a slot's findings meet kRuleFamilies: an asserted family fails on any finding; a
// report-only family prints each finding on its own line and passes. AI Assistant views are left
// out of both (isReportOnlyView), as before.
/// @p found without the findings of a panel kPendingRows names for @p rule, each printed as PENDING
/// with its owner's reason.
QStringList withoutPendingRows(Rule rule, const QStringList& found) {
    QStringList kept;
    for (const QString& line : found) {
        const auto pending = std::ranges::find_if(kPendingRows, [&](const PendingRows& entry) {
            return entry.rule == rule &&
                   line.startsWith(QString::fromLatin1(entry.panel.data(),
                                                       static_cast<qsizetype>(entry.panel.size())));
        });
        if (pending == kPendingRows.end()) {
            kept << line;
            continue;
        }
        qInfo().noquote() << QStringLiteral("%1 PENDING | %2 (%3)")
                                 .arg(ruleName(rule),
                                      line,
                                      QString::fromLatin1(pending->reason.data(),
                                                          static_cast<qsizetype>(
                                                              pending->reason.size())));
    }
    return kept;
}

void UiUniformityTests::expectNoFindings(Rule rule) {
    const RuleFamily* family = findFamily(rule);
    QVERIFY2(family != nullptr,
             qPrintable(
                 QStringLiteral("rule %1 is not in kRuleFamilies").arg(static_cast<int>(rule))));
    QVERIFY2(family->mode != GateMode::Inventory,
             qPrintable(ruleName(rule) + QStringLiteral(" is an inventory, not a gated family")));
    QStringList found = findings(rule);
    if (family->mode == GateMode::Assert) {
        found = withoutPendingRows(rule, found);
    }
    if (family->mode == GateMode::ReportOnly) {
        const QString name = toQString(family->name);
        qInfo().noquote() << QStringLiteral("%1 REPORT-ONLY: %2 finding(s), not asserted (%3)")
                                 .arg(name)
                                 .arg(found.size())
                                 .arg(toQString(family->reason));
        for (const QString& line : found) {
            qInfo().noquote() << QStringLiteral("%1 REPORT-ONLY | %2").arg(name, line);
        }
        return;
    }
    QVERIFY2(found.isEmpty(), qPrintable(found.join(QLatin1Char('\n'))));
}

// Ratchet on kRuleFamilies: every rule listed exactly once, and every family that is not
// asserted says why in writing, so a family cannot drop back from Assert without a reason.
void UiUniformityTests::reportOnlyFamiliesSayWhy() {
    QStringList problems;
    for (int r = 0; r < kRuleCount; ++r) {
        const auto listed =
            std::ranges::count(kRuleFamilies, static_cast<Rule>(r), &RuleFamily::rule);
        if (listed != 1) {
            problems << QStringLiteral("rule %1 is listed %2 times in kRuleFamilies, not once")
                            .arg(r)
                            .arg(static_cast<int>(listed));
        }
    }
    for (const PendingRows& pending : kPendingRows) {
        const RuleFamily* family = findFamily(pending.rule);
        if (family == nullptr || family->mode != GateMode::Assert ||
            toQString(pending.reason).trimmed().isEmpty()) {
            problems << QStringLiteral(
                            "pending rows of %1 in %2: the family must be asserted and "
                            "the entry must give its reason")
                            .arg(ruleName(pending.rule), toQString(pending.panel));
        }
    }
    for (const RuleFamily& family : kRuleFamilies) {
        const bool unexplained = family.mode != GateMode::Assert &&
                                 toQString(family.reason).trimmed().isEmpty();
        if (unexplained) {
            problems << QStringLiteral("%1 is not asserted and gives no reason")
                            .arg(toQString(family.name));
        }
    }
    QVERIFY2(problems.isEmpty(), qPrintable(problems.join(QLatin1Char('\n'))));
}

void UiUniformityTests::fieldsAreOneHeight() {
    expectNoFindings(Rule::FieldHeight);
}

void UiUniformityTests::numberBoxTextStartsWhereALineEditsDoes() {
    expectNoFindings(Rule::FieldText);
}

// Qt draws an unstyled frame or line near-black on Windows 10: Partition Manager's ribbon and
// actions pane, and the separators there and in Email Tools (screen check, 2027-01-01).
void UiUniformityTests::noFrameIsDrawnByQt() {
    expectNoFindings(Rule::NativeFrame);
}

void UiUniformityTests::everyDialogFitsASmallScreen() {
    expectNoFindings(Rule::ScreenFit);
}

// "Start offset:", "Donor partition:" and "Key" stood bright beside gray fields (screen check,
// 2027-01-01).
void UiUniformityTests::aDisabledFieldsLabelIsDimmed() {
    expectNoFindings(Rule::FieldLabels);
}

void UiUniformityTests::buttonsAreStandardOrCompact() {
    expectNoFindings(Rule::ButtonHeight);
}

void UiUniformityTests::sameRowControlsShareACentreLine() {
    expectNoFindings(Rule::RowCentre);
}

void UiUniformityTests::layoutsUseTheSpacingScale() {
    expectNoFindings(Rule::LayoutTokens);
}

void UiUniformityTests::textUsesTheTypeScale() {
    expectNoFindings(Rule::TypeScale);
}

void UiUniformityTests::iconsUseTheIconSizes() {
    expectNoFindings(Rule::IconSize);
}

void UiUniformityTests::arrowsComeFromTheOneChevronSet() {
    expectNoFindings(Rule::Chevrons);
}

void UiUniformityTests::noUnicodeTrianglesInText() {
    expectNoFindings(Rule::Triangles);
}

void UiUniformityTests::noPanelHasItsOwnStatusBar() {
    expectNoFindings(Rule::PanelStatusBar);
}

void UiUniformityTests::everyToolPageHasOneFooterRow() {
    expectNoFindings(Rule::Footer);
}

void UiUniformityTests::multiColumnViewsSelectWholeRows() {
    expectNoFindings(Rule::FullRowSelection);
}

void UiUniformityTests::groupBoxTitlesSitOnTheirBorder() {
    expectNoFindings(Rule::GroupBoxTitle);
}

void UiUniformityTests::groupsHeadersAndScrollBarsTakeTheirCentralRule() {
    expectNoFindings(Rule::CentralRules);
}

void UiUniformityTests::formLabelsHaveNoColon() {
    expectNoFindings(Rule::FormLabels);
}

void UiUniformityTests::theLogSwitchIsTheOnlySliderSwitch() {
    expectNoFindings(Rule::Toggles);
}

// The multi-pane rule's own measure (coordinator, 2026-11-23: File Explorer's info pane read
// 455 px off though its edges lined up in the shot). Beside a plain list, a pane of a pill that
// paints its own border 12 px above the button inside it, a list, and a footer strip holding a
// label laid out far past the strip's edge, is measured as drawn: from the pill's top to the
// bottom the strip lets show, the list's own lines. (pm5: with no frame of its own the pane
// was not measured at all, and both mutants passed.)
void UiUniformityTests::paneBoxesAreMeasuredAsDrawn() {
    constexpr int kFixtureWidth = 640;
    constexpr int kFixtureHeight = 400;
    constexpr int kPillInset = 12;
    constexpr int kOverflow = 1000;
    constexpr int kFooterHeight = 20;
    QWidget window;
    auto* layout = new QVBoxLayout(&window);
    auto* splitter = new QSplitter(Qt::Horizontal, &window);
    layout->addWidget(splitter);
    splitter->addWidget(new QListView(splitter));
    auto* pane = new QWidget(splitter);
    auto* column = new QVBoxLayout(pane);
    column->setContentsMargins(QMargins());
    column->setSpacing(0);
    auto* pill = new QWidget(pane);
    pill->setAutoFillBackground(true);
    auto* pill_row = new QHBoxLayout(pill);
    pill_row->setContentsMargins(kPillInset, kPillInset, kPillInset, kPillInset);
    pill_row->addWidget(new QPushButton(QStringLiteral("Details"), pill));
    column->addWidget(pill);
    column->addWidget(new QListView(pane), 1);
    auto* footer = new QWidget(pane);
    footer->setFixedHeight(kFooterHeight);
    column->addWidget(footer);
    splitter->addWidget(pane);
    window.resize(kFixtureWidth, kFixtureHeight);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCoreApplication::processEvents();
    // A label sized for something else: it reaches far below the pane, but only its strip shows.
    auto* tall = new QLabel(QStringLiteral("long page"), footer);
    tall->setGeometry(0, 0, footer->width(), footer->height() + kOverflow);
    tall->show();
    QCoreApplication::processEvents();
    UniformityAudit audit;
    audit.setView(QStringLiteral("Fixture > drawn pane boxes"));
    audit.checkPanes(splitter);
    const QStringList found = audit.findings(Rule::MultiPane);
    QVERIFY2(found.isEmpty(), qPrintable(found.join(QLatin1Char('\n'))));
}

// The panel-status-bar rule's progress bars (coordinator, 2026-11-24): in a panel, a busy bar
// inside a BusyStrip is the strip's, a bar with a range is a meter, and any other busy bar is a
// status of the panel's own.
void UiUniformityTests::aPanelsProgressBarIsABusyStrips() {
    QWidget main_window;
    QWidget panel;
    auto* layout = new QVBoxLayout(&panel);
    auto* strip = new sak::BusyStrip(&panel);
    layout->addWidget(strip);
    auto* bare = new QProgressBar(&panel);
    bare->setObjectName(QStringLiteral("bareProgress"));
    bare->setRange(0, 0);
    layout->addWidget(bare);
    constexpr int kMeterMaximum = 100;
    auto* meter = new QProgressBar(&panel);
    meter->setObjectName(QStringLiteral("temperatureMeter"));
    meter->setRange(0, kMeterMaximum);
    layout->addWidget(meter);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    strip->start(QStringLiteral("Loading"));
    QCoreApplication::processEvents();
    QVERIFY2(!strip->findChildren<QProgressBar*>().isEmpty(), "a BusyStrip with no busy bar");
    UniformityAudit audit;
    audit.setView(QStringLiteral("Fixture > progress bars"));
    audit.check(&panel, &main_window);
    const QStringList found = audit.findings(Rule::PanelStatusBar);
    QVERIFY2(found.size() == 1 && found.first().contains(QStringLiteral("bareProgress")),
             qPrintable(found.join(QLatin1Char('\n'))));
}

namespace {

/// WCAG 2's relative luminance of @p color.
double relativeLuminance(const QColor& color) {
    constexpr double kLinearThreshold = 0.03928;
    constexpr double kLinearDivisor = 12.92;
    constexpr double kOffset = 0.055;
    constexpr double kScale = 1.055;
    constexpr double kGamma = 2.4;
    constexpr double kRed = 0.2126;
    constexpr double kGreen = 0.7152;
    constexpr double kBlue = 0.0722;
    const auto channel = [&](double value) {
        return value <= kLinearThreshold ? value / kLinearDivisor
                                         : std::pow((value + kOffset) / kScale, kGamma);
    };
    return (kRed * channel(color.redF())) + (kGreen * channel(color.greenF())) +
           (kBlue * channel(color.blueF()));
}

double contrastRatio(const QColor& first, const QColor& second) {
    constexpr double kFlare = 0.05;
    const double a = relativeLuminance(first);
    const double b = relativeLuminance(second);
    return (std::max(a, b) + kFlare) / (std::min(a, b) + kFlare);
}

/// The strongest contrast any device pixel of @p tree's branch area for @p item has against the
/// row's background (the pixel at the viewport's left edge on the row's center line).
double branchContrast(QTreeWidget& tree, const QTreeWidgetItem* item, const QString& shot) {
    QCoreApplication::processEvents();
    const QImage image = tree.viewport()->grab().toImage();
    // Evidence: the native run (SAK_THEME_SCREENSHOT_DIR) keeps each state's drawing.
    if (const QString dir = qEnvironmentVariable("SAK_THEME_SCREENSHOT_DIR"); !dir.isEmpty()) {
        QDir().mkpath(dir);
        image.save(QDir(dir).filePath(QStringLiteral("branch-chevron-%1.png").arg(shot)));
    }
    const double ratio = image.devicePixelRatio();
    const QRect row = tree.visualItemRect(item);
    const int top = static_cast<int>(row.top() * ratio);
    const int bottom = static_cast<int>(row.bottom() * ratio);
    const int right = static_cast<int>(row.left() * ratio);
    const QColor background = image.pixelColor(0, (top + bottom) / 2);
    double strongest = 1.0;
    for (int y = top; y <= bottom; ++y) {
        for (int x = 0; x < right; ++x) {
            strongest = std::max(strongest, contrastRatio(image.pixelColor(x, y), background));
        }
    }
    return strongest;
}

}  // namespace

// The tree branch chevrons, closed and open, are one solid stroke that reads (coordinator,
// 2026-11-24): the outlined set's chevron, scaled to 12 px, came out a faint ghost (4.17:1 in
// light at 1x). At least 4.5:1 in light and 7:1 in dark, measured on the drawn pixels at this
// run's scale (1x here, 1.5x in the scaled run).
void UiUniformityTests::treeBranchChevronsAreSolidAndReadable() {
    constexpr double kLightLeast = 4.5;
    constexpr double kDarkLeast = 7.0;
    constexpr int kTreeWidth = 300;
    constexpr int kTreeHeight = 160;
    const auto restore =
        qScopeGuard([] { sak::ui::setThemePreference(*qApp, sak::ui::ThemePreference::Light); });
    for (const bool dark : {false, true}) {
        sak::ui::setThemePreference(
            *qApp, dark ? sak::ui::ThemePreference::Dark : sak::ui::ThemePreference::Light);
        QTreeWidget tree;
        tree.setHeaderHidden(true);
        auto* folder = new QTreeWidgetItem(&tree, {QStringLiteral("Folder")});
        new QTreeWidgetItem(folder, {QStringLiteral("Inbox")});
        tree.resize(kTreeWidth, kTreeHeight);
        tree.show();
        QVERIFY(QTest::qWaitForWindowExposed(&tree));
        const double least = dark ? kDarkLeast : kLightLeast;
        const QString theme = dark ? QStringLiteral("dark") : QStringLiteral("light");
        tree.collapseItem(folder);
        const double closed = branchContrast(tree, folder, theme + QStringLiteral("-closed"));
        QVERIFY2(closed >= least,
                 qPrintable(QStringLiteral("%1: the closed branch chevron reads %2:1, under %3:1")
                                .arg(theme)
                                .arg(closed, 0, 'f', 2)
                                .arg(least)));
        tree.expandItem(folder);
        const double open = branchContrast(tree, folder, theme + QStringLiteral("-open"));
        QVERIFY2(open >= least,
                 qPrintable(QStringLiteral("%1: the open branch chevron reads %2:1, under %3:1")
                                .arg(theme)
                                .arg(open, 0, 'f', 2)
                                .arg(least)));
    }
}

void UiUniformityTests::wizardPagesSitSixteenPixelsIn() {
    expectNoFindings(Rule::WizardInset);
}

void UiUniformityTests::checkBoxListsAreChosenByTheirCheckBoxes() {
    expectNoFindings(Rule::CheckableViews);
}

void UiUniformityTests::checkBoxListSelectionsAreSubtle() {
    expectNoFindings(Rule::CheckableSelectionBand);
}

void UiUniformityTests::actionLinksAreCompactFlatAndLeftAligned() {
    expectNoFindings(Rule::ActionLinks);
}

void UiUniformityTests::adjacentButtonsKeepTheirGap() {
    expectNoFindings(Rule::ButtonGaps);
}

void UiUniformityTests::iconOnlyButtonsAreSquare() {
    expectNoFindings(Rule::IconButtonShape);
}

void UiUniformityTests::buttonIconsAreDrawnAtTheScreensRatio() {
    expectNoFindings(Rule::IconPixmaps);
}

void UiUniformityTests::columnsAreResizableAndReadable() {
    expectNoFindings(Rule::ColumnSizing);
}

void UiUniformityTests::pathColumnsShowWholePaths() {
    expectNoFindings(Rule::PathColumns);
}

void UiUniformityTests::sideBySidePanesStartOnOneLine() {
    expectNoFindings(Rule::MultiPane);
}

QTEST_MAIN(UiUniformityTests)
#include "test_ui_uniformity.moc"
