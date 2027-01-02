// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_file_management_explorer_panel.cpp
/// @brief GUI tests for the File Management Explorer shell.

#include "sak/accessibility_audit.h"
#include "sak/advanced_search_panel.h"
#include "sak/button_label_layout.h"
#include "sak/file_explorer_archive_service.h"
#include "sak/file_explorer_breadcrumb.h"
#include "sak/file_explorer_command_bar.h"
#include "sak/file_explorer_command_registry.h"
#include "sak/file_explorer_details_pane.h"
#include "sak/file_explorer_details_view.h"
#include "sak/file_explorer_icon_registry.h"
#include "sak/file_explorer_item_model.h"
#include "sak/file_explorer_name_delegate.h"
#include "sak/file_explorer_omnibar.h"
#include "sak/file_explorer_pane.h"
#include "sak/file_explorer_properties_dialog.h"
#include "sak/file_explorer_sidebar.h"
#include "sak/file_explorer_sort_filter_model.h"
#include "sak/file_explorer_status_center_widget.h"
#include "sak/file_explorer_style.h"
#include "sak/file_explorer_style_constants.h"
#include "sak/file_explorer_tag_store.h"
#include "sak/file_explorer_transfer_worker.h"
#include "sak/file_management_explorer_panel.h"
#include "sak/format_utils.h"
#include "sak/item_view_rows.h"
#include "sak/layout_constants.h"
#include "sak/multi_select_menu.h"
#include "sak/organizer_panel.h"
#include "sak/panel_chrome.h"
#include "sak/path_view_policy.h"
#include "sak/portable_settings.h"
#include "sak/rich_text_safety.h"
#include "sak/section_separator.h"
#include "sak/style_constants.h"
#include "sak/whole_tabs_tab_bar.h"
#include "sak/windows11_theme.h"

#include <QAbstractItemView>
#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFontMetricsF>
#include <QFormLayout>
#include <QFrame>
#include <QGuiApplication>
#include <QHash>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHoverEvent>
#include <QIcon>
#include <QImage>
#include <QInputDialog>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPointer>
#include <QProgressBar>
#include <QProxyStyle>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSizeF>
#include <QSlider>
#include <QSplitter>
#include <QStackedWidget>
#include <QStyle>
#include <QStyleOption>
#include <QTabBar>
#include <QTableView>
#include <QtConcurrent>
#include <QTemporaryDir>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextEdit>
#include <QTextLayout>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest/QtTest>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <memory>
#include <tuple>
#include <utility>

#include <private/qzipwriter_p.h>

namespace sak {
// Defined in file_explorer_properties_dialog.cpp: wraps a directory lister so a
// set cancel flag makes each directory report as unlistable, so the properties
// size walk unwinds instead of freezing the closing dialog's waitForFinished().
DirectoryLister makeCancelableLister(DirectoryLister base,
                                     std::shared_ptr<const std::atomic_bool> cancel);
}  // namespace sak

namespace {

// A drag event's position as its constructor takes it: Qt 6.12 adds QDragEnterEvent(QPointF, ...)
// and deprecates the QPoint one (an error under /WX); Qt 6.11.3, the release Qt, has only the
// QPoint one.
#if QT_VERSION >= QT_VERSION_CHECK(6, 12, 0)
QPointF dragEventPos(const QPointF& pos) {
    return pos;
}
#else
QPoint dragEventPos(const QPointF& pos) {
    return pos.toPoint();
}
#endif

// The tab row's glyphs (the close X, the "+") read at 4.5:1 on their tab or button. WCAG's floor
// for a graphic is 3:1, but the fixed mid-gray X (#808080) the owner could barely see is about
// 3.7:1 on a dark tab, so 3:1 would not tell it from the fix.
constexpr double kTabGlyphContrastFloor = 4.5;

template <typename Widget>
Widget* child(QWidget* parent, const char* name) {
    return parent->findChild<Widget*>(QString::fromLatin1(name));
}

QStringList collectContextMenuTextsAt(QWidget* target, const QPoint& point) {
    QStringList texts;
    QTimer::singleShot(0, [&texts]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) {
            return;
        }
        const auto actions = menu->actions();
        for (const auto* action : actions) {
            if (!action->isSeparator()) {
                texts.append(action->text());
            }
        }
        menu->close();
    });

    QContextMenuEvent event(QContextMenuEvent::Mouse, point, target->mapToGlobal(point));
    QApplication::sendEvent(target, &event);
    QApplication::processEvents();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return texts;
}

QStringList collectContextMenuTexts(QWidget* target) {
    return collectContextMenuTextsAt(target, target->rect().center());
}

// Unticks @p title in a details view header's column menu, as the technician does. False when the
// menu did not offer it ticked.
bool untickHeaderMenuEntry(QHeaderView* header, const QString& title) {
    bool unticked = false;
    QTimer::singleShot(0, [&unticked, &title]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        for (QAction* action : menu->actions()) {
            if (action->text() == title && action->isChecked()) {
                action->setChecked(false);
                unticked = true;
            }
        }
        menu->close();
    });
    QWidget* target = header->viewport();
    const QPoint point = target->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, target->mapToGlobal(point));
    QApplication::sendEvent(target, &event);
    QApplication::processEvents();
    return unticked;
}

bool containsTextStartingWith(const QStringList& texts, const QString& prefix) {
    return std::any_of(texts.cbegin(), texts.cend(), [&](const QString& text) {
        return text.startsWith(prefix);
    });
}

bool hasVisiblePixel(const QPixmap& pixmap) {
    if (pixmap.isNull()) {
        return false;
    }
    const QImage image = pixmap.toImage().convertToFormat(QImage::Format_ARGB32);
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (qAlpha(image.pixel(x, y)) > 0) {
                return true;
            }
        }
    }
    return false;
}

/// A view whose item check boxes mirror its selection, so it keeps the accent selection band
/// (sak/item_view_rows.h).
bool followsSelection(const QAbstractItemView* view) {
    return view->property(sak::ui::kCheckBoxesFollowSelectionProperty).toBool();
}

QAction* actionStartingWith(QMenu* menu, const QString& prefix) {
    if (!menu) {
        return nullptr;
    }
    for (auto* action : menu->actions()) {
        if (!action->isSeparator() && action->text().startsWith(prefix)) {
            return action;
        }
    }
    return nullptr;
}

// Opens the context menu and triggers the top-level action starting with
// @p prefix.
bool triggerContextMenuActionStartingWith(QWidget* target, const QString& prefix) {
    bool triggered = false;
    QTimer::singleShot(0, [&triggered, &prefix]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) {
            return;
        }
        if (QAction* action = actionStartingWith(menu, prefix); action && action->isEnabled()) {
            action->trigger();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            triggered = true;
        }
        menu->close();
    });
    const QPoint point = target->rect().center();
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, target->mapToGlobal(point));
    QApplication::sendEvent(target, &event);
    QApplication::processEvents();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return triggered;
}

// Opens the item context menu and triggers the action starting with @p prefix
// inside the named submenu (submenus are populated without being shown).
bool triggerContextSubmenuAction(QWidget* target,
                                 const QString& submenu_object_name,
                                 const QString& prefix,
                                 const QPoint& at = QPoint()) {
    bool triggered = false;
    QTimer::singleShot(0, [&triggered, &submenu_object_name, &prefix]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (!menu) {
            return;
        }
        auto* submenu = menu->findChild<QMenu*>(submenu_object_name);
        if (QAction* action = actionStartingWith(submenu, prefix); action && action->isEnabled()) {
            action->trigger();
            QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            triggered = true;
        }
        menu->close();
    });
    const QPoint point = at.isNull() ? target->rect().center() : at;
    QContextMenuEvent event(QContextMenuEvent::Mouse, point, target->mapToGlobal(point));
    QApplication::sendEvent(target, &event);
    QApplication::processEvents();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return triggered;
}

void resetExplorerPanelSettings() {
    sak::PortableSettings settings;
    settings.beginGroup(QStringLiteral("FileManagementExplorer"));
    settings.remove(QString());
    settings.endGroup();
}

sak::FileManagementEntry testEntry(const QString& name, const bool directory) {
    sak::FileManagementEntry entry;
    entry.name = name;
    entry.path = QStringLiteral("/%1").arg(name);
    entry.type = directory ? QStringLiteral("directory") : QStringLiteral("file");
    entry.directory = directory;
    entry.regular_file = !directory;
    return entry;
}

void captureBaselineImage(const QImage& image, const QString& name) {
    if (qEnvironmentVariableIsEmpty("SAK_CAPTURE_FILE_EXPLORER_BASELINE")) {
        return;
    }

    QDir dir(QDir::currentPath());
    QVERIFY(dir.mkpath(QStringLiteral("artifacts/file-management-explorer-baseline")));
    const QString path = dir.filePath(
        QStringLiteral("artifacts/file-management-explorer-baseline/%1.png").arg(name));
    QVERIFY2(image.save(path), qPrintable(path));
}

void captureBaseline(QWidget* widget, const QString& name) {
    if (qEnvironmentVariableIsEmpty("SAK_CAPTURE_FILE_EXPLORER_BASELINE")) {
        return;
    }
    captureBaselineImage(widget->grab().toImage(), name);
}

/// WCAG 2.x contrast of two opaque colors.
double contrastBetween(const QColor& a, const QColor& b) {
    const auto luminance = [](const QColor& color) {
        const auto linear = [](double c) {
            return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
        };
        return (0.2126 * linear(color.redF())) + (0.7152 * linear(color.greenF())) +
               (0.0722 * linear(color.blueF()));
    };
    const double la = luminance(a);
    const double lb = luminance(b);
    return (std::max(la, lb) + 0.05) / (std::min(la, lb) + 0.05);
}

// A channel sum this far from a tab's own background is text or glyph ink.
constexpr int kTabInkThreshold = 90;
// A pixel this close to the tab outline's color is the outline.
constexpr int kTabEdgeColourTolerance = 30;
// Half the height of the band a tab's text and X are looked for in: the X's ink is 8 px tall.
constexpr int kTabTextBandHalfPx = 4;

/// @p widget as it shows in its window: a transparent tab or a faint fill over the page behind it.
QImage grabInWindow(QWidget& widget) {
    QWidget* window = widget.window();
    const QRect area(widget.mapTo(window, QPoint(0, 0)), widget.size());
    return window->grab(area).toImage().convertToFormat(QImage::Format_ARGB32);
}

QString themeName(sak::ui::AppThemeMode mode) {
    return mode == sak::ui::AppThemeMode::Dark ? QStringLiteral("dark") : QStringLiteral("light");
}

/// One tab's ink: where its text starts and its close X ends, each as a distance from the tab's
/// visible edge (the end edge is before the tab's own gap), and the X's strongest contrast.
struct TabInk {
    QColor background;
    int text_first = -1;
    int x_last = -1;
    double start_gap = 0.0;
    double end_gap = 0.0;
    double x_contrast = 0.0;
};

TabInk measureTabInk(const QImage& bar, const QTabBar& tabs, int index, const QWidget& close) {
    const qreal dpr = tabs.devicePixelRatio();
    const QRect tab = tabs.tabRect(index);
    TabInk ink;
    // The tab's own background, just inside its start edge, on the text's row.
    ink.background = bar.pixelColor(qRound((tab.left() + 3) * dpr), qRound(tab.center().y() * dpr));
    // The text's band only: above it a selected tab's rounded corners curve into the first and last
    // columns, which are not content.
    const int band = qRound(kTabTextBandHalfPx * dpr);
    const int top = qRound(tab.center().y() * dpr) - band;
    const int bottom = qRound(tab.center().y() * dpr) + band;
    const int close_left = qRound(close.geometry().left() * dpr);
    for (int x = qRound((tab.left() + 2) * dpr); x < qRound((tab.right() + 1) * dpr); ++x) {
        for (int y = top; y < bottom; ++y) {
            const QColor pixel = bar.pixelColor(x, y);
            const int away = std::abs(pixel.red() - ink.background.red()) +
                             std::abs(pixel.green() - ink.background.green()) +
                             std::abs(pixel.blue() - ink.background.blue());
            // A selected tab's own outline (palette(mid)) is the tab's edge, not its content.
            const QColor edge = tabs.palette().color(QPalette::Mid);
            const int from_edge = std::abs(pixel.red() - edge.red()) +
                                  std::abs(pixel.green() - edge.green()) +
                                  std::abs(pixel.blue() - edge.blue());
            if (away <= kTabInkThreshold || from_edge <= kTabEdgeColourTolerance) {
                continue;
            }
            if (x < close_left) {
                ink.text_first = ink.text_first < 0 ? x : ink.text_first;
            } else {
                ink.x_last = std::max(ink.x_last, x);
                ink.x_contrast = std::max(ink.x_contrast, contrastBetween(pixel, ink.background));
            }
        }
    }
    ink.start_gap = (ink.text_first / dpr) - tab.left();
    ink.end_gap = (tab.right() + 1 - sak::ui::kExplorerTabGapPx) - ((ink.x_last + 1) / dpr);
    return ink;
}

/// Both buttons a tab's height on the tabs' center line, the "+" square, and each the tabs' own
/// gap from them.
QStringList tabRowGeometryProblems(const QTabBar& tabs, const QWidget& plus, const QWidget& menu) {
    QStringList wrong;
    const QRect bar = tabs.geometry();
    const int tab_height = tabs.tabRect(0).height();
    const int tab_center = bar.top() + tabs.tabRect(0).center().y();
    if (plus.height() != tab_height || plus.width() != tab_height || menu.height() != tab_height) {
        wrong << QStringLiteral("+ %1x%2, tab actions height %3, tab height %4")
                     .arg(plus.width())
                     .arg(plus.height())
                     .arg(menu.height())
                     .arg(tab_height);
    }
    if (std::abs(plus.geometry().center().y() - tab_center) > 1 ||
        std::abs(menu.geometry().center().y() - tab_center) > 1) {
        wrong << QStringLiteral("a button off the tabs' center line");
    }
    const int last_edge = bar.left() + tabs.tabRect(tabs.count() - 1).right() -
                          sak::ui::kExplorerTabGapPx;
    const int inter_tab = tabs.count() > 1
                              ? tabs.tabRect(1).left() -
                                    (tabs.tabRect(0).right() - sak::ui::kExplorerTabGapPx) - 1
                              : sak::ui::kExplorerTabGapPx;
    const int plus_gap = plus.geometry().left() - last_edge - 1;
    const int menu_gap = bar.left() + tabs.tabRect(0).left() - menu.geometry().right() - 1;
    if (plus_gap != inter_tab || menu_gap != inter_tab) {
        wrong << QStringLiteral("gaps: + %1, tab actions %2, between tabs %3")
                     .arg(plus_gap)
                     .arg(menu_gap)
                     .arg(inter_tab);
    }
    return wrong;
}

/// The "+": its ink is centered and reads at kTabGlyphContrastFloor on the button's background.
QStringList plusGlyphProblems(QWidget& plus) {
    const qreal dpr = plus.devicePixelRatio();
    const QImage image = grabInWindow(plus);
    const QColor background = image.pixelColor(image.width() / 2, qRound(4 * dpr));
    const int inset = qRound(6 * dpr);
    double contrast = 0.0;
    int ink_left = -1;
    int ink_right = -1;
    for (int y = inset; y < image.height() - inset; ++y) {
        for (int x = inset; x < image.width() - inset; ++x) {
            const double here = contrastBetween(image.pixelColor(x, y), background);
            contrast = std::max(contrast, here);
            if (here >= 2.0) {
                ink_left = ink_left < 0 ? x : std::min(ink_left, x);
                ink_right = std::max(ink_right, x);
            }
        }
    }
    QStringList wrong;
    if (contrast < kTabGlyphContrastFloor) {
        wrong << QStringLiteral("+ contrast %1:1").arg(contrast, 0, 'f', 2);
    }
    if (std::abs(ink_left - (image.width() - 1 - ink_right)) > std::ceil(dpr) + 1) {
        wrong << QStringLiteral("+ not centered: ink %1 px from the left, %2 from the right of %3")
                     .arg(ink_left)
                     .arg(image.width() - 1 - ink_right)
                     .arg(image.width());
    }
    return wrong;
}

/// The tab-actions button shows its icon (left half) and its chevron (right half), not a bare
/// chevron in a corner.
QStringList tabActionsGlyphProblems(QWidget& menu) {
    const qreal dpr = menu.devicePixelRatio();
    const QImage image = grabInWindow(menu);
    const QColor background = image.pixelColor(image.width() / 2, qRound(3 * dpr));
    int left_half = 0;
    int right_half = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = qRound(3 * dpr); x < image.width() - qRound(3 * dpr); ++x) {
            if (contrastBetween(image.pixelColor(x, y), background) >= 3.0) {
                (x < image.width() / 2 ? left_half : right_half) += 1;
            }
        }
    }
    QStringList wrong;
    if (left_half == 0) {
        wrong << QStringLiteral("no tab-actions icon drawn");
    }
    if (right_half == 0) {
        wrong << QStringLiteral("no tab-actions chevron drawn");
    }
    return wrong;
}

// Mean perceived luminance (0..255) of the pixels an icon actually inks, ignoring
// transparent ones. -1 when the pixmap is empty. The bundled SVGs carry a fixed
// dark fill and are recolored at paint time by PaletteTintedIconEngine, so this is
// how a test sees WHICH color the engine chose rather than merely that it drew.
double iconInkLuminance(const QPixmap& pixmap) {
    const QImage image = pixmap.toImage().convertToFormat(QImage::Format_ARGB32);
    double total = 0.0;
    qint64 inked = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor color = image.pixelColor(x, y);
            if (color.alpha() == 0) {
                continue;
            }
            // Weight by alpha so a faint antialiased edge cannot outvote solid ink.
            const double weight = color.alpha() / 255.0;
            total += weight * (0.299 * color.red() + 0.587 * color.green() + 0.114 * color.blue());
            inked += 1;
        }
    }
    return inked == 0 ? -1.0 : total / static_cast<double>(inked);
}

// Restores the application palette however the body exits, so a theme test can
// never leak its palette into the rest of the suite.
struct ApplicationPaletteGuard {
    QPalette original = QApplication::palette();
    ~ApplicationPaletteGuard() { QApplication::setPalette(original); }
};

// Dark application palette matching the shell's dark theme well enough for the
// palette-driven style sheet and the icon tinting engine to resolve against it.
QPalette darkTestPalette() {
    QPalette palette;
    const QColor ground(0x1F, 0x1F, 0x1F);
    const QColor ink(0xF0, 0xF0, 0xF0);
    palette.setColor(QPalette::Window, ground);
    palette.setColor(QPalette::Base, QColor(0x2B, 0x2B, 0x2B));
    palette.setColor(QPalette::AlternateBase, QColor(0x33, 0x33, 0x33));
    palette.setColor(QPalette::Button, ground);
    palette.setColor(QPalette::WindowText, ink);
    palette.setColor(QPalette::Text, ink);
    palette.setColor(QPalette::ButtonText, ink);
    palette.setColor(QPalette::ToolTipBase, ground);
    palette.setColor(QPalette::ToolTipText, ink);
    palette.setColor(QPalette::Highlight, QColor(0x2D, 0x5E, 0xA8));
    palette.setColor(QPalette::HighlightedText, ink);
    return palette;
}

// Geometry of the icon comparison sheet, shared by the frame pass and the two
// per-palette icon passes.
struct IconSheetLayout {
    static constexpr int kRowHeight = 44;
    static constexpr int kLabelWidth = 460;
    static constexpr int kCellWidth = 44;
    static constexpr int kHeaderHeight = 34;
    static constexpr int kGroundGap = 12;

    QVector<int> sizes{16, 20, 24, 32};
    int rows{0};

    [[nodiscard]] int groundWidth() const { return sizes.size() * kCellWidth; }
    [[nodiscard]] static int lightX() { return kLabelWidth; }
    [[nodiscard]] int darkX() const { return kLabelWidth + groundWidth() + kGroundGap; }
    [[nodiscard]] int width() const { return kLabelWidth + (2 * groundWidth()) + (2 * kGroundGap); }
    [[nodiscard]] int height() const { return kHeaderHeight + (rows * kRowHeight) + kGroundGap; }
    [[nodiscard]] static int rowY(int row) { return kHeaderHeight + (row * kRowHeight); }
};

// Labels, rules, and the dark band. Palette-independent, so it is painted once.
QImage renderIconSheetFrame(const QVector<sak::FileExplorerIconDescriptor>& descriptors,
                            const IconSheetLayout& layout) {
    QImage sheet(layout.width(), layout.height(), QImage::Format_ARGB32);
    sheet.fill(QColor(0xFA, 0xFA, 0xFA));
    QPainter painter(&sheet);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(QColor(0x20, 0x20, 0x20));
    painter.drawText(
        QRect(8, 6, IconSheetLayout::kLabelWidth - 16, IconSheetLayout::kHeaderHeight - 10),
        Qt::AlignVCenter | Qt::AlignLeft,
        QStringLiteral("icon key  <-  Files upstream key"));
    painter.drawText(
        QRect(layout.lightX(), 6, layout.groundWidth(), IconSheetLayout::kHeaderHeight - 10),
        Qt::AlignCenter,
        QStringLiteral("light palette"));
    painter.drawText(
        QRect(layout.darkX(), 6, layout.groundWidth(), IconSheetLayout::kHeaderHeight - 10),
        Qt::AlignCenter,
        QStringLiteral("dark palette"));
    for (int row = 0; row < descriptors.size(); ++row) {
        const auto& descriptor = descriptors.at(row);
        const int y = layout.rowY(row);
        painter.fillRect(
            QRect(layout.darkX(), y, layout.groundWidth(), IconSheetLayout::kRowHeight),
            QColor(0x1F, 0x1F, 0x1F));
        painter.setPen(QColor(0x20, 0x20, 0x20));
        const QString upstream = descriptor.upstream_key.isEmpty()
                                     ? QStringLiteral("(S.A.K. original glyph)")
                                     : descriptor.upstream_key;
        painter.drawText(
            QRect(8, y, IconSheetLayout::kLabelWidth - 16, IconSheetLayout::kRowHeight),
            Qt::AlignVCenter | Qt::AlignLeft,
            QStringLiteral("%1  <-  %2").arg(descriptor.key, upstream));
        painter.setPen(QColor(0xDD, 0xDD, 0xDD));
        painter.drawLine(0,
                         y + IconSheetLayout::kRowHeight - 1,
                         layout.width(),
                         y + IconSheetLayout::kRowHeight - 1);
    }
    return sheet;
}

// Paints one column of icons at @p column_x. The caller has already installed the
// palette this column is meant to show, because PaletteTintedIconEngine resolves
// its tint from the application palette at paint time -- rendering both columns
// under one palette would print the same ink twice and prove nothing.
void paintIconSheetColumn(QImage* sheet,
                          const QVector<sak::FileExplorerIconDescriptor>& descriptors,
                          const IconSheetLayout& layout,
                          int column_x) {
    QPainter painter(sheet);
    for (int row = 0; row < descriptors.size(); ++row) {
        const int y = layout.rowY(row);
        const QIcon icon = sak::FileExplorerIconRegistry::iconForKey(descriptors.at(row).key);
        for (int column = 0; column < layout.sizes.size(); ++column) {
            const int size = layout.sizes.at(column);
            const int offset = (column * IconSheetLayout::kCellWidth) +
                               ((IconSheetLayout::kCellWidth - size) / 2);
            painter.drawPixmap(column_x + offset,
                               y + ((IconSheetLayout::kRowHeight - size) / 2),
                               icon.pixmap(size, size));
        }
    }
}

sak::FileManagementTarget localTarget(const QString& root_path, const QString& label) {
    sak::FileManagementTarget target = sak::FileManagementFileSystemBridge::localTarget(root_path);
    target.label = label;
    return target;
}

QVector<sak::FileManagementTarget> localTargets(const QString& root_path) {
    return {localTarget(root_path, QStringLiteral("Test local target"))};
}

QTemporaryDir& deterministicLocalRoot() {
    static QTemporaryDir root(QStringLiteral("sak-file-explorer-panel-XXXXXX"));
    return root;
}

QTemporaryDir& deterministicSecondLocalRoot() {
    static QTemporaryDir root(QStringLiteral("sak-file-explorer-panel-second-XXXXXX"));
    return root;
}

class DeterministicExplorerPanel final : public sak::FileManagementExplorerPanel {
public:
    DeterministicExplorerPanel()
        : sak::FileManagementExplorerPanel(localTargets(deterministicLocalRoot().path())) {}

    explicit DeterministicExplorerPanel(QVector<sak::FileManagementTarget> targets)
        : sak::FileManagementExplorerPanel(std::move(targets)) {}
};

QString comparablePath(const QString& path) {
    return QDir::cleanPath(QDir::fromNativeSeparators(path));
}

// Select the injected local target by its exact temporary root. A drive-prefix match
// could accidentally select an unrelated host volume on the same drive and recreate
// the environmental dependency this seam removes.
int selectLocalTargetRow(QListWidget* targetList,
                         QLineEdit* pathEdit,
                         const QString& expected_root) {
    const QString clean_root = comparablePath(expected_root);
    for (int row = 0; row < targetList->count(); ++row) {
        const auto* item = targetList->item(row);
        if (!item || !item->flags().testFlag(Qt::ItemIsSelectable)) {
            continue;
        }
        targetList->setCurrentRow(row);
        std::ignore =
            QTest::qWaitFor([pathEdit]() { return !pathEdit->text().trimmed().isEmpty(); }, 2000);
        if (comparablePath(pathEdit->text()) == clean_root) {
            return row;
        }
    }
    return -1;
}

// Wait until @p file can be opened AND is @p expected_size bytes.
//
// exists() is NOT the postcondition for an asynchronous copy: the entry appears the moment
// the copier creates it, while that handle is still open -- Windows can refuse a second
// reader outright -- and before every byte has landed. Waiting on existence alone made the
// paste round-trip fail intermittently in full-suite runs, on the open() that followed.
bool waitForCompleteFile(QFile& file, qint64 expected_size, int timeout_ms = 5000) {
    return QTest::qWaitFor(
        [&file, expected_size]() {
            if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
                return false;
            }
            const qint64 size = file.size();
            file.close();
            return size == expected_size;
        },
        timeout_ms);
}

// Navigate the omnibar to @p directory and wait for a listed row whose name contains
// @p name_fragment (listing is asynchronous); returns the row or -1 on timeout.
int navigateAndFindRow(QLineEdit* pathEdit,
                       QTableView* table,
                       const QString& directory,
                       const QString& name_fragment) {
    pathEdit->setText(directory);
    QTest::keyClick(pathEdit, Qt::Key_Return);
    int file_row = -1;
    const auto findRow = [table, &file_row, &name_fragment]() {
        for (int row = 0; row < table->model()->rowCount(); ++row) {
            if (table->model()->index(row, 0).data().toString().contains(name_fragment)) {
                file_row = row;
                return true;
            }
        }
        return false;
    };
    std::ignore = QTest::qWaitFor(findRow, 5000);
    return file_row;
}

// Select the row whose name contains the fragment and wait until the
// selection survives an event-loop pass (async listing reloads reset the
// model and wipe selections).
bool selectRowStable(QTableView* table, const QString& name_fragment) {
    return QTest::qWaitFor(
        [table, &name_fragment]() {
            int found = -1;
            for (int row = 0; row < table->model()->rowCount(); ++row) {
                if (table->model()->index(row, 0).data().toString().contains(name_fragment)) {
                    found = row;
                    break;
                }
            }
            if (found < 0) {
                return false;
            }
            // Explicit ClearAndSelect: QTableView::selectRow consults the
            // GLOBAL keyboard-modifier state, and QTest::keyClick with a
            // modifier leaves that state sticky, turning selectRow into a
            // toggle.
            const QModelIndex index = table->model()->index(found, 0);
            table->selectionModel()->setCurrentIndex(index, QItemSelectionModel::NoUpdate);
            table->selectionModel()->select(
                index, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
            QApplication::processEvents();
            const QModelIndexList rows = table->selectionModel()->selectedRows();
            return rows.size() == 1 && rows.first().data().toString().contains(name_fragment);
        },
        5000);
}

// The explorer's section of the main window's status bar (sak::PanelChrome): its primary.
QString chromePrimary(const QWidget& panel) {
    const sak::PanelChrome* chrome = sak::PanelChrome::find(&panel);
    return chrome == nullptr ? QString() : chrome->primary();
}

// The text of the explorer's status-bar secondary @p key, or empty when it has none.
QString chromeSecondary(const QWidget& panel, const QString& key) {
    const sak::PanelChrome* chrome = sak::PanelChrome::find(&panel);
    if (chrome == nullptr) {
        return {};
    }
    for (const sak::StatusSecondaryItem& item : chrome->secondaries()) {
        if (item.key == key) {
            return item.text;
        }
    }
    return {};
}

// Let the panel's async listings settle: a late model reset would clear
// selections and race whatever the test does next.
bool waitForListingQuiescence(QTableView* table) {
    return QTest::qWaitFor(
        [table]() {
            const int before = table->model() ? table->model()->rowCount() : 0;
            QTest::qWait(200);
            const int after = table->model() ? table->model()->rowCount() : 0;
            return before == after;
        },
        5000);
}

// One Safety-pane expectation: the manual image target to add, and the verdict the
// pane must then show for it.
struct SafetyPaneCase {
    QString image;
    QString file_system;
    bool write_enabled{false};
    bool readable{true};  // browse + read; false only for the metadata-only pair
    QString note_fragment;
};

// A sparse image file of exactly @p size bytes. QVERIFY expands to a bare return,
// so this writes through an out-parameter rather than returning the path.
void makeSizedImage(const QDir& root, const QString& name, qint64 size, QString* out) {
    QFile file(root.filePath(name));
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.resize(size));
    file.close();
    *out = root.filePath(name);
}

// The six raw families the Safety pane must speak for. A manual image target takes
// its size from the file on disk, and that size is what decides the APFS range
// gate -- so the 64 MiB image is the write-enabled APFS case and the 1 KiB image
// the out-of-range one.
void buildSafetyPaneCases(const QDir& root, QVector<SafetyPaneCase>* cases) {
    constexpr qint64 kCertifiedApfsBytes = 64LL * 1024LL * 1024LL;
    constexpr qint64 kTokenImageBytes = 4096;
    struct Seed {
        const char* file_name{};
        qint64 size{};
        const char* file_system{};
        bool write_enabled{};
        bool readable{};
        const char* note_fragment{};
    };
    const std::array<Seed, 6> seeds{{
        {"lane-ext4.img",
         kTokenImageBytes,
         "ext4",
         false,
         true,
         "ext2/ext3/ext4 targets are read-only browse/read/copy-out"},
        {"lane-hfs.img",
         kTokenImageBytes,
         "HFS+",
         true,
         true,
         "HFS+/HFSX writes commit through a catalog/extents/"},
        {"lane-apfs-ok.img",
         kCertifiedApfsBytes,
         "APFS",
         true,
         true,
         "APFS writes commit through an in-place copy-on-write engine"},
        {"lane-apfs-small.img", 1024, "APFS", false, true, "its size is unknown or out of range"},
        {"lane-xfs.img",
         kTokenImageBytes,
         "XFS",
         false,
         false,
         "XFS/Btrfs targets are metadata-only in this build"},
        {"lane-btrfs.img",
         kTokenImageBytes,
         "Btrfs",
         false,
         false,
         "XFS/Btrfs targets are metadata-only in this build"},
    }};
    for (const Seed& seed : seeds) {
        QString image;
        makeSizedImage(root, QString::fromLatin1(seed.file_name), seed.size, &image);
        QVERIFY(!image.isEmpty());
        cases->append(SafetyPaneCase{.image = image,
                                     .file_system = QString::fromLatin1(seed.file_system),
                                     .write_enabled = seed.write_enabled,
                                     .readable = seed.readable,
                                     .note_fragment = QString::fromLatin1(seed.note_fragment)});
    }
}

// A sidebar place (TARGET) row: selectable, and SidebarEntryKind::Target (1) in
// kSidebarKindRole (Qt::UserRole + 1). Home and Tag rows are other kinds, and headers and
// stale-favorite rows are Qt::NoItemFlags. Place rows were once told apart by their
// "Label  [Writable]" badge, which only the exceptions carry now, in a role of their own.
bool isSidebarTargetRow(const QListWidgetItem* item) {
    return item != nullptr && item->flags().testFlag(Qt::ItemIsSelectable) &&
           item->data(Qt::UserRole + 1).toInt() == 1;
}

// A place row's index in the panel's targets (kTargetIndexRole = Qt::UserRole + 2).
int sidebarTargetIndex(const QListWidgetItem* item) {
    return item->data(Qt::UserRole + 2).toInt();
}

// The first selectable TARGET row.
int firstTargetRow(QListWidget* list) {
    if (!list) {
        return -1;
    }
    for (int row = 0; row < list->count(); ++row) {
        if (isSidebarTargetRow(list->item(row))) {
            return row;
        }
    }
    return -1;
}

// The sidebar's sections in order: each header's title and the rows under it.
struct SidebarSection {
    QString title;
    QList<QListWidgetItem*> rows;
};

QList<SidebarSection> sidebarSections(QListWidget* list) {
    QList<SidebarSection> sections;
    for (int row = 0; row < list->count(); ++row) {
        QListWidgetItem* item = list->item(row);
        if (sak::ui::isSectionHeader(item)) {
            sections.append(SidebarSection{.title = item->text(), .rows = {}});
        } else if (!sections.isEmpty()) {
            sections.last().rows.append(item);
        }
    }
    return sections;
}

QStringList sidebarSectionTitles(QListWidget* list) {
    QStringList titles;
    for (const SidebarSection& section : sidebarSections(list)) {
        titles.append(section.title);
    }
    return titles;
}

QList<QListWidgetItem*> sidebarHeaders(QListWidget* list) {
    QList<QListWidgetItem*> headers;
    for (int row = 0; row < list->count(); ++row) {
        if (sak::ui::isSectionHeader(list->item(row))) {
            headers.append(list->item(row));
        }
    }
    return headers;
}

// The places the sidebar tests offer, by index. The drive is offered twice, as the mounted
// volume and as the partition a drive scan found, with one root in another spelling. A second
// drive is read-only; a native partition with no drive letter, a raw image and a writable APFS
// image fill the other sections. Only the first drive is ever opened.
enum SidebarFixtureIndex {
    kFixtureDrive = 0,
    kFixtureScannedDrive,
    kFixtureReadOnlyDrive,
    kFixturePartition,
    kFixtureImage,
    kFixtureMacImage,
};

QVector<sak::FileManagementTarget> sidebarFixtureTargets() {
    const QString drive_root = deterministicLocalRoot().path();
    sak::FileManagementTarget drive = localTarget(drive_root, QStringLiteral("Local Disk (T:)"));
    drive.id = QStringLiteral("volume:%1").arg(drive_root);
    sak::FileManagementTarget scanned = localTarget(drive_root,
                                                    QStringLiteral("Disk 0 Partition 3 - NTFS"));
    scanned.id = QStringLiteral("disk:0:partition:3");
    scanned.root_path = QDir::toNativeSeparators(drive.root_path).toUpper();
    sak::FileManagementTarget read_only = localTarget(deterministicSecondLocalRoot().path(),
                                                      QStringLiteral("Backup (U:)"));
    read_only.id = QStringLiteral("volume:backup");
    read_only.read_only = true;
    read_only.can_write_files = false;
    sak::FileManagementTarget partition;
    partition.id = QStringLiteral("disk:7:partition:2");
    partition.label = QStringLiteral("Disk 7 Partition 2 - NTFS");
    partition.root_path = QStringLiteral("disk7-partition2");
    partition.file_system = QStringLiteral("NTFS");
    partition.kind = sak::FileManagementTargetKind::Partition;
    partition.local_file_system = true;  // NTFS: a native file system makes it browsable
    sak::FileManagementTarget image;
    image.id = QStringLiteral("manual:ext4:disk.img");
    image.label = QStringLiteral("ext4 target - disk.img");
    image.root_path = QStringLiteral("C:/sak-sidebar-fixture/disk.img");
    image.file_system = QStringLiteral("ext4");
    image.kind = sak::FileManagementTargetKind::ImageFile;
    image.local_file_system = false;
    image.read_only = true;
    sak::FileManagementTarget mac_image = image;
    mac_image.id = QStringLiteral("manual:apfs:mac.img");
    mac_image.label = QStringLiteral("APFS target - mac.img");
    mac_image.root_path = QStringLiteral("C:/sak-sidebar-fixture/mac.img");
    mac_image.file_system = QStringLiteral("APFS");
    mac_image.can_write_files = true;
    return {drive, scanned, read_only, partition, image, mac_image};
}

// The sidebar's viewport as drawn, over white so that every pixel is opaque.
QImage sidebarShot(QListWidget* list) {
    const QImage drawn = list->viewport()->grab().toImage();
    QImage shot(drawn.size(), QImage::Format_RGB32);
    shot.fill(Qt::white);
    QPainter painter(&shot);
    painter.drawImage(0, 0, drawn);
    painter.end();
    return shot;
}

int colourDistance(const QColor& first, const QColor& second) {
    return std::abs(first.red() - second.red()) + std::abs(first.green() - second.green()) +
           std::abs(first.blue() - second.blue());
}

// What is drawn in a rect: its leftmost pixel unlike the background (the rect's top-right
// corner), and the pixel least like it -- for text, a stroke the pen covers whole.
struct SidebarInk {
    int left{-1};
    QColor strongest;
};

SidebarInk sidebarInkIn(const QImage& shot, const QRect& area) {
    constexpr int kInkThreshold = 48;
    const QRect rect = area & shot.rect();
    SidebarInk ink;
    if (rect.isEmpty()) {
        return ink;
    }
    const QColor background = shot.pixelColor(rect.right() - 1, rect.top());
    int strongest = 0;
    for (int y = rect.top(); y <= rect.bottom(); ++y) {
        for (int x = rect.left(); x <= rect.right(); ++x) {
            const QColor colour = shot.pixelColor(x, y);
            const int distance = colourDistance(colour, background);
            if (distance > kInkThreshold && (ink.left < 0 || x < ink.left)) {
                ink.left = x;
            }
            if (distance > strongest) {
                strongest = distance;
                ink.strongest = colour;
            }
        }
    }
    return ink;
}

// A header row less the space and separator line above its title.
QRect sidebarHeaderTitleArea(const QRect& row) {
    return row.adjusted(
        0, sak::ui::kSectionSeparatorSpaceAbove + sak::ui::kUiSeparatorWidth + 1, 0, 0);
}

// A channel sum this far from a command button's own background is its icon's or chevron's ink.
constexpr int kCommandBarInkThreshold = 48;

/// The buttons of the command bar's row, left to right, without its separators and stretch.
QList<QAbstractButton*> commandRowButtons(const QWidget& bar) {
    QList<QAbstractButton*> buttons;
    const QLayout* row = bar.layout();
    for (int index = 0; row != nullptr && index < row->count(); ++index) {
        auto* button = qobject_cast<QAbstractButton*>(row->itemAt(index)->widget());
        if (button != nullptr && button->isVisible()) {
            buttons << button;
        }
    }
    return buttons;
}

// A pixel of an icon's own drawing at least this opaque is its ink, not its anti-aliased edge.
constexpr int kIconDrawingInkAlpha = 128;

/// The box of @p image's pixels unlike @p background; null for none.
QRect inkBounds(const QImage& image, const QColor& background) {
    QRect bounds;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (colourDistance(image.pixelColor(x, y), background) > kCommandBarInkThreshold) {
                bounds |= QRect(x, y, 1, 1);
            }
        }
    }
    return bounds;
}

/// The box of @p drawing's (an icon's own pixmap) ink pixels; null for none.
QRect iconDrawingInkBounds(const QImage& drawing) {
    QRect bounds;
    for (int y = 0; y < drawing.height(); ++y) {
        for (int x = 0; x < drawing.width(); ++x) {
            if (qAlpha(drawing.pixel(x, y)) >= kIconDrawingInkAlpha) {
                bounds |= QRect(x, y, 1, 1);
            }
        }
    }
    return bounds;
}

QString rectText(const QRect& rect) {
    return QStringLiteral("(%1, %2) %3 x %4")
        .arg(rect.x())
        .arg(rect.y())
        .arg(rect.width())
        .arg(rect.height());
}

/// The commands of the command bar's row, left to right, in the row or not, without More.
QList<QAbstractButton*> commandBarCommands(const sak::FileExplorerCommandBar& bar) {
    QList<QAbstractButton*> buttons;
    const QLayout* row = bar.layout();
    for (int index = 0; row != nullptr && index < row->count(); ++index) {
        auto* button = qobject_cast<QAbstractButton*>(row->itemAt(index)->widget());
        if (button != nullptr && button != bar.moreButton()) {
            buttons << button;
        }
    }
    return buttons;
}

/// The More menu's entry for the command named @p object_name, as it was last built; null for none.
QAction* moreMenuEntry(const sak::FileExplorerCommandBar& bar, const QString& object_name) {
    for (QAction* action : bar.moreMenu()->actions()) {
        if (!action->isSeparator() && action->data().toString() == object_name) {
            return action;
        }
    }
    return nullptr;
}

/// Makes the command bar @p width px wide and lets its overflow and layout settle; false if the
/// bar never got that wide.
bool setCommandBarWidth(sak::FileExplorerCommandBar& bar, const int width) {
    bar.setFixedWidth(width);
    if (!QTest::qWaitFor([&bar, width]() { return bar.width() == width; })) {
        return false;
    }
    // Hiding and showing commands posts layout requests: run them so the row is laid out anew.
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    bar.layout()->activate();
    return true;
}

/// What is wrong with the command bar's row at its current width: a button narrower than its size
/// hint, past the bar's edge, or closer than the row's spacing to the one before it.
QStringList commandRowGeometryProblems(const sak::FileExplorerCommandBar& bar, const QString& at) {
    QStringList problems;
    const QList<QAbstractButton*> row = commandRowButtons(bar);
    for (qsizetype index = 0; index < row.size(); ++index) {
        const QAbstractButton* button = row.at(index);
        const QRect box = button->geometry();
        const int hinted = std::min(button->sizeHint().width(), button->maximumWidth());
        if (box.width() < hinted) {
            problems << at + QStringLiteral("%1 is %2 px, its size hint %3")
                                 .arg(button->objectName())
                                 .arg(box.width())
                                 .arg(hinted);
        }
        if (box.left() < 0 || box.right() >= bar.width()) {
            problems << at + QStringLiteral("%1 at %2 is outside the bar")
                                 .arg(button->objectName(), rectText(box));
        }
        const QAbstractButton* before = index > 0 ? row.at(index - 1) : nullptr;
        const int gap = before != nullptr ? box.left() - before->geometry().right() - 1 : 0;
        if (before != nullptr && gap < sak::ui::kSpacingMedium) {
            problems << at + QStringLiteral("%1 and %2 %3 px apart")
                                 .arg(before->objectName(), button->objectName())
                                 .arg(gap);
        }
    }
    return problems;
}

/// The object names of the commands the bar has hidden from its row, in row order.
QStringList hiddenCommandNames(const sak::FileExplorerCommandBar& bar) {
    QStringList hidden;
    for (const QAbstractButton* button : commandBarCommands(bar)) {
        if (button->isHidden()) {
            hidden << button->objectName();
        }
    }
    return hidden;
}

/// A separator at either end of the More menu, or beside another.
QStringList moreMenuSeparatorProblems(const sak::FileExplorerCommandBar& bar, const QString& at) {
    QStringList problems;
    const QList<QAction*> actions = bar.moreMenu()->actions();
    for (qsizetype index = 0; index < actions.size(); ++index) {
        const bool at_an_end = index == 0 || index == actions.size() - 1;
        if (actions.at(index)->isSeparator() &&
            (at_an_end || actions.at(index - 1)->isSeparator())) {
            problems << at + QStringLiteral("a separator dangles in the More menu");
        }
    }
    return problems;
}

/// The command each item-command button runs, for the shortcut its More entry shows.
constexpr std::array<std::pair<const char*, sak::FileExplorerCommandId>, 7> kItemCommandButtons{{
    {"fileExplorerCutButton", sak::FileExplorerCommandId::CutItems},
    {"fileExplorerCopyButton", sak::FileExplorerCommandId::CopyItems},
    {"fileExplorerPasteButton", sak::FileExplorerCommandId::Paste},
    {"fileExplorerRenameButton", sak::FileExplorerCommandId::Rename},
    {"fileExplorerDeleteButton", sak::FileExplorerCommandId::Delete},
    {"fileExplorerPropertiesButton", sak::FileExplorerCommandId::Properties},
    {"fileExplorerDetailsToggleButton", sak::FileExplorerCommandId::TogglePreviewPane},
}};

/// The registry's shortcut for the item command @p object_name runs; empty for a flyout.
QKeySequence itemCommandShortcut(const QString& object_name) {
    for (const auto& [name, id] : kItemCommandButtons) {
        if (object_name == QLatin1String(name)) {
            return QKeySequence(sak::FileExplorerCommandRegistry::command(id).shortcut);
        }
    }
    return {};
}

/// The object names of the commands in the More menu, built as it opens, in its order.
QStringList moreMenuEntryNames(const sak::FileExplorerCommandBar& bar) {
    Q_EMIT bar.moreMenu()->aboutToShow();
    QStringList entries;
    for (const QAction* action : bar.moreMenu()->actions()) {
        if (!action->isSeparator()) {
            entries << action->data().toString();
        }
    }
    return entries;
}

/// A More entry with no text or icon, or not enabled, checked or with the shortcut its command
/// has.
QStringList moreEntryProblems(const sak::FileExplorerCommandBar& bar,
                              const QAction& action,
                              const QString& at) {
    QStringList problems;
    const QString name = action.data().toString();
    const auto* button = bar.findChild<QAbstractButton*>(name);
    if (action.text().trimmed().isEmpty() || action.icon().isNull()) {
        problems << at + QStringLiteral("%1's More entry has no text or no icon").arg(name);
    }
    if (button == nullptr || action.isEnabled() != button->isEnabled() ||
        action.isChecked() != button->isChecked()) {
        problems << at +
                        QStringLiteral("%1's More entry is not enabled or checked as its button is")
                            .arg(name);
    }
    if (action.shortcut() != itemCommandShortcut(name)) {
        problems << at + QStringLiteral("%1's More entry shows the shortcut \"%2\", not \"%3\"")
                             .arg(name,
                                  action.shortcut().toString(),
                                  itemCommandShortcut(name).toString());
    }
    return problems;
}

/// The More menu, built as it opens, not holding exactly @p hidden in row order, a wrong entry,
/// or a dangling separator.
QStringList moreMenuEntryProblems(const sak::FileExplorerCommandBar& bar,
                                  const QStringList& hidden,
                                  const QString& at) {
    QStringList problems;
    const QStringList entries = moreMenuEntryNames(bar);
    for (const QAction* action : bar.moreMenu()->actions()) {
        if (!action->isSeparator()) {
            problems << moreEntryProblems(bar, *action, at);
        }
    }
    if (entries != hidden) {
        problems << at + QStringLiteral("More holds [%1], the row hides [%2]")
                             .arg(entries.join(QStringLiteral(", ")),
                                  hidden.join(QStringLiteral(", ")));
    }
    return problems << moreMenuSeparatorProblems(bar, at);
}

/// Every command reachable and in its order: the row's shown commands followed by the More menu's
/// entries are all the bar's commands, in row order.
QStringList commandOrderProblems(const sak::FileExplorerCommandBar& bar, const QString& at) {
    QStringList reachable;
    for (const QAbstractButton* button : commandRowButtons(bar)) {
        if (button != bar.moreButton()) {
            reachable << button->objectName();
        }
    }
    reachable << moreMenuEntryNames(bar);
    QStringList all;
    for (const QAbstractButton* button : commandBarCommands(bar)) {
        all << button->objectName();
    }
    if (reachable == all) {
        return {};
    }
    return {at + QStringLiteral("the row then More list [%1], the commands are [%2]")
                     .arg(reachable.join(QStringLiteral(", ")), all.join(QStringLiteral(", ")))};
}

/// UI standard s15's More button, while shown: a text "More" with the menu chevron and no icon, as
/// tall as the row's other text button (New). Its width is textMenuButtonWidthProblems'.
QStringList moreButtonProblems(const sak::FileExplorerCommandBar& bar, const QString& at) {
    const QToolButton* more = bar.moreButton();
    if (more->isHidden()) {
        return {};
    }
    QStringList problems;
    if (more->text() != QStringLiteral("More") || !more->icon().isNull() ||
        sak::ui::buttonLabelKind(more) != sak::ui::ButtonLabelKind::TextAndChevron) {
        problems << at + QStringLiteral("More is not a text \"More\" with a chevron: \"%1\"")
                             .arg(more->text());
    }
    const auto* text_button =
        bar.findChild<const QToolButton*>(QStringLiteral("fileExplorerNewButton"));
    const int text_height = text_button != nullptr ? text_button->height() : -1;
    if (more->height() != text_height) {
        problems << at + QStringLiteral("More is %1 px tall, not %2 (New's)")
                             .arg(more->height())
                             .arg(text_height);
    }
    return problems;
}

/// A text menu button (New, View, and More while shown) narrower than its label as the button
/// label layout draws it -- the icon and kUiIconTextGap, the text, kUiIconChevronGap and the menu
/// chevron -- with the chrome inset at each end: squeezed, its chevron ran into its text. Worked
/// out here from the tokens and the font, not from the bar's own sizing.
QStringList textMenuButtonWidthProblems(const sak::FileExplorerCommandBar& bar, const QString& at) {
    QStringList problems;
    for (const QToolButton* button : {bar.newButton(), bar.viewButton(), bar.moreButton()}) {
        if (button->isHidden()) {
            continue;
        }
        const int icon =
            button->icon().isNull() ? 0 : button->iconSize().width() + sak::ui::kUiIconTextGap;
        const int label = icon + button->fontMetrics().horizontalAdvance(button->text()) +
                          sak::ui::kUiIconChevronGap + sak::ui::kUiMenuChevronSize;
        const int needed = (2 * sak::ui::kExplorerChromeButtonInsetXPx) + label;
        if (button->width() < needed) {
            problems << at + QStringLiteral("%1 is %2 px, its label and chevron need %3")
                                 .arg(button->objectName())
                                 .arg(button->width())
                                 .arg(needed);
        }
    }
    return problems;
}

/// The row's separator shown with no item command beside it, or hidden with one.
QStringList commandSeparatorProblems(const sak::FileExplorerCommandBar& bar, const QString& at) {
    bool item_command_shown = false;
    for (const QAbstractButton* button : {bar.cutButton(),
                                          bar.copyButton(),
                                          bar.pasteButton(),
                                          bar.renameButton(),
                                          bar.deleteButton(),
                                          bar.propertiesButton()}) {
        item_command_shown = item_command_shown || !button->isHidden();
    }
    const auto* separator = bar.findChild<QFrame*>(QStringLiteral("fileExplorerCommandSeparator"));
    if (separator != nullptr && separator->isHidden() != item_command_shown) {
        return {};
    }
    return {at + QStringLiteral("the row's separator is %1 with%2 an item command shown")
                     .arg(separator != nullptr && separator->isHidden() ? QStringLiteral("hidden")
                                                                        : QStringLiteral("shown"),
                          item_command_shown ? QString() : QStringLiteral("out"))};
}

/// What is wrong with the command bar's row and More menu at its current width: the row's
/// geometry, New gone, More shown with nothing hidden or hidden with something hidden, its
/// entries, the text menu buttons' room for their chevrons, and the row's separator.
QStringList commandBarOverflowProblems(const sak::FileExplorerCommandBar& bar) {
    const QString at = QStringLiteral("at %1 px, ").arg(bar.width());
    QStringList problems = commandRowGeometryProblems(bar, at);
    const QStringList hidden = hiddenCommandNames(bar);
    if (bar.newButton()->isHidden()) {
        problems << at + QStringLiteral("New left the row");
    }
    if (bar.moreButton()->isHidden() != hidden.isEmpty()) {
        problems << at + QStringLiteral("More is %1 with [%2] hidden")
                             .arg(bar.moreButton()->isHidden() ? QStringLiteral("hidden")
                                                               : QStringLiteral("shown"),
                                  hidden.join(QStringLiteral(", ")));
    }
    return problems << moreMenuEntryProblems(bar, hidden, at) << commandOrderProblems(bar, at)
                    << moreButtonProblems(bar, at) << textMenuButtonWidthProblems(bar, at)
                    << commandSeparatorProblems(bar, at);
}

// The owner's shot: the main window at 1x, 1028 px wide, with the File Explorer's details pane
// open.
constexpr int kShotMainWindowWidthPx = 1028;
// A main window wide enough for the whole command bar beside the sidebar and the details pane.
constexpr int kWideMainWindowWidthPx = 1600;

// The narrow-width sweep's step: fine enough that every number of hidden commands is visited
// (each command and the gap after it is wider than this).
constexpr int kCommandBarSweepStepPx = 6;

// A side pane's default width is its minimum to within a pixel (the splitter rounds).
constexpr int kShellSizeTolerancePx = 1;
// How far the simulated user drags the sidebar's handle: well inside the sidebar's range.
constexpr int kUserSidebarDragPx = 40;

/// Shows the explorer as it sits in the app (MainWindow::setupUi's document-mode tab widget, File
/// Management, its File Explorer sub-tab) in @p window, @p width px wide; nullptr if it never
/// showed.
sak::FileManagementExplorerPanel* showExplorerInMainWindow(sak::WholeTabsTabWidget& window,
                                                           const int width) {
    window.setDocumentMode(true);
    auto* organizer = new sak::OrganizerPanel;
    window.addTab(organizer, QStringLiteral("File Management"));
    window.resize(width, sak::kMainWindowInitH);
    window.show();
    auto* explorer = organizer->findChild<sak::FileManagementExplorerPanel*>();
    if (!QTest::qWaitForWindowExposed(&window) || explorer == nullptr) {
        return nullptr;
    }
    for (QTabWidget* tabs : organizer->findChildren<QTabWidget*>()) {
        if (tabs->indexOf(explorer) >= 0) {
            tabs->setCurrentWidget(explorer);
        }
    }
    return QTest::qWaitFor([explorer]() { return explorer->isVisible(); }) ? explorer : nullptr;
}

/// Resizes the main window to @p width and runs the layout requests that follow; false if it
/// never got that wide.
bool resizeMainWindow(QWidget& window, const int width) {
    window.resize(width, sak::kMainWindowInitH);
    if (!QTest::qWaitFor([&window, width]() { return window.width() == width; })) {
        return false;
    }
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
    return true;
}

/// The explorer's shell: the splitter, its side panes, and the center that holds the command bar
/// and the file list.
struct ExplorerShell {
    QSplitter* splitter{nullptr};
    sak::FileExplorerSidebar* sidebar{nullptr};
    QWidget* centre{nullptr};
    sak::FileExplorerDetailsPane* details{nullptr};
    sak::FileExplorerCommandBar* bar{nullptr};

    [[nodiscard]] bool complete() const {
        return splitter != nullptr && sidebar != nullptr && centre != nullptr &&
               details != nullptr && bar != nullptr && sidebar->parentWidget() == splitter &&
               centre->parentWidget() == splitter;
    }
};

ExplorerShell explorerShell(const sak::FileManagementExplorerPanel& explorer) {
    ExplorerShell shell;
    shell.sidebar = explorer.findChild<sak::FileExplorerSidebar*>();
    shell.details = explorer.findChild<sak::FileExplorerDetailsPane*>();
    shell.bar = explorer.findChild<sak::FileExplorerCommandBar*>();
    shell.splitter = shell.details != nullptr
                         ? qobject_cast<QSplitter*>(shell.details->parentWidget())
                         : nullptr;
    shell.centre = shell.bar != nullptr ? shell.bar->parentWidget() : nullptr;
    return shell;
}

/// The shell's widths as text, for failure messages.
QString shellSizesText(const QSplitter& splitter) {
    QStringList widths;
    for (const int width : splitter.sizes()) {
        widths << QString::number(width);
    }
    return QStringLiteral("the shell is %1 px, its panes [%2]")
        .arg(splitter.width())
        .arg(widths.join(QStringLiteral(", ")));
}

/// What the center has when it takes the shell's whole width but the side panes and the handles.
int centreRestPx(const ExplorerShell& shell) {
    const QSplitter& splitter = *shell.splitter;
    return splitter.contentsRect().width() - shell.sidebar->width() - shell.details->width() -
           splitter.handle(splitter.indexOf(shell.centre))->width() -
           splitter.handle(splitter.indexOf(shell.details))->width();
}

/// After the user drags the sidebar's handle, growing the window and shrinking it back keeps the
/// user's side-pane sizes: the default sizes are not put back over them.
void verifyShellKeepsTheUsersSizes(QWidget& window,
                                   const ExplorerShell& shell,
                                   const QString& which) {
    QSplitter& splitter = *shell.splitter;
    const int sidebar_index = splitter.indexOf(shell.sidebar);
    const int centre_index = splitter.indexOf(shell.centre);
    QList<int> sizes = splitter.sizes();
    sizes[sidebar_index] += kUserSidebarDragPx;
    sizes[centre_index] -= kUserSidebarDragPx;
    splitter.setSizes(sizes);
    // A handle drag (the protected QSplitter::moveSplitter) ends with this signal.
    Q_EMIT splitter.splitterMoved(shell.centre->x(), centre_index);
    const int user_sidebar = shell.sidebar->width();
    const int user_details = shell.details->width();
    QVERIFY2(std::abs(user_sidebar - sak::kFileExplorerSidebarMinW - kUserSidebarDragPx) <=
                 kShellSizeTolerancePx,
             qPrintable(which + QStringLiteral("the drag did not take: ") +
                        shellSizesText(splitter)));
    for (const int width : {kWideMainWindowWidthPx, kShotMainWindowWidthPx}) {
        const int centre_before = shell.centre->width();
        QVERIFY(resizeMainWindow(window, width));
        const QString at = which + QStringLiteral("window %1 px: ").arg(width);
        QTRY_VERIFY2(shell.centre->width() != centre_before,
                     qPrintable(at + QStringLiteral("the center did not follow; ") +
                                shellSizesText(splitter)));
        QVERIFY2(std::abs(shell.sidebar->width() - user_sidebar) <= kShellSizeTolerancePx &&
                     std::abs(shell.details->width() - user_details) <= kShellSizeTolerancePx,
                 qPrintable(at +
                            QStringLiteral("the user's sidebar %1 and details pane %2 px, ")
                                .arg(user_sidebar)
                                .arg(user_details) +
                            shellSizesText(splitter)));
    }
}

/// Wide: every command is in the row, More is hidden and named, and a button with text has its
/// size hint as its minimum, so no layout squeezes it.
void verifyCommandBarWholeRow(const sak::FileExplorerCommandBar& bar, const QString& which) {
    QVERIFY2(bar.width() >= bar.sizeHint().width(),
             qPrintable(which + QStringLiteral("the bar is %1 px, its commands need %2")
                                    .arg(bar.width())
                                    .arg(bar.sizeHint().width())));
    QVERIFY2(bar.moreButton()->isHidden(), qPrintable(which + QStringLiteral("More")));
    for (const QAbstractButton* button : commandBarCommands(bar)) {
        QVERIFY2(button->isVisible(), qPrintable(which + button->objectName()));
    }
    QVERIFY2(!bar.moreButton()->accessibleName().trimmed().isEmpty(), qPrintable(which));
    for (const QToolButton* button : {bar.newButton(), bar.viewButton()}) {
        QVERIFY2(button->minimumWidth() >= button->sizeHint().width(),
                 qPrintable(which + QStringLiteral("%1 may shrink to %2 px of %3")
                                        .arg(button->objectName())
                                        .arg(button->minimumWidth())
                                        .arg(button->sizeHint().width())));
    }
}

/// From the bar's narrowest to its whole row: at each width the row and More are right, no command
/// that was in the row leaves it, and at the end every command is in the row and More is hidden.
void verifyCommandsReturnAsTheBarGrows(sak::FileExplorerCommandBar& bar, const QString& which) {
    const int full = bar.sizeHint().width();
    QStringList wrong;
    qsizetype hidden_before = commandBarCommands(bar).size();
    for (int width = bar.minimumSizeHint().width(); width < full; width += kCommandBarSweepStepPx) {
        QVERIFY2(setCommandBarWidth(bar, width), qPrintable(which + QString::number(width)));
        wrong << commandBarOverflowProblems(bar);
        const qsizetype hidden = hiddenCommandNames(bar).size();
        if (hidden > hidden_before) {
            wrong << QStringLiteral("at %1 px, %2 commands hidden, %3 a step narrower")
                         .arg(width)
                         .arg(hidden)
                         .arg(hidden_before);
        }
        hidden_before = hidden;
    }
    QVERIFY(setCommandBarWidth(bar, full));
    wrong << commandBarOverflowProblems(bar);
    QVERIFY2(wrong.isEmpty(), qPrintable(which + wrong.join(QStringLiteral("; "))));
    QVERIFY2(bar.moreButton()->isHidden() && hiddenCommandNames(bar).isEmpty(),
             qPrintable(which + QStringLiteral("at the whole row's width, hidden: ") +
                        hiddenCommandNames(bar).join(QStringLiteral(", "))));
}

/// With every command in the More menu, its entries act as the buttons do: the details-pane
/// toggle's entry clicks it, and View's entry is the View flyout's own menu, whose List switches
/// the layout.
void verifyMoreEntriesActAsTheirButtons(sak::FileManagementExplorerPanel& panel,
                                        const sak::FileExplorerCommandBar& bar,
                                        const QString& which) {
    QVERIFY2(bar.detailsToggleButton()->isHidden(), qPrintable(which));
    Q_EMIT bar.moreMenu()->aboutToShow();
    auto* details = panel.findChild<sak::FileExplorerDetailsPane*>();
    QVERIFY(details);
    const bool details_shown = details->isVisible();
    QAction* toggle = moreMenuEntry(bar, QStringLiteral("fileExplorerDetailsToggleButton"));
    QVERIFY2(toggle != nullptr && toggle->isEnabled(), qPrintable(which));
    toggle->trigger();
    QTRY_COMPARE(details->isVisible(), !details_shown);

    QAction* view_entry = moreMenuEntry(bar, QStringLiteral("fileExplorerViewButton"));
    QVERIFY2(view_entry != nullptr && view_entry->menu() != nullptr &&
                 view_entry->menu() == bar.viewButton()->menu(),
             qPrintable(which + QStringLiteral("View's entry is not its menu")));
    auto* pane = panel.findChild<sak::FileExplorerPane*>();
    QVERIFY(pane);
    QVERIFY(pane->viewMode() != sak::FileExplorerViewMode::List);
    QAction* list = actionStartingWith(view_entry->menu(), QStringLiteral("List"));
    QVERIFY2(list != nullptr && list->isEnabled(), qPrintable(which));
    list->trigger();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QTRY_COMPARE(pane->viewMode(), sak::FileExplorerViewMode::List);
}

/// The reference for a button's icon is its drawing at the device size the button draws it: one
/// handed back larger (at 150 %, a 24 px request came back 36 px) is shrunk to fit, and its ink no
/// longer measures the button's. Empty when @p drawing is that size.
QString iconDrawingSizeProblem(const QAbstractButton& button, const QImage& drawing, qreal dpr) {
    const QSize device_icon = (QSizeF(button.iconSize()) * dpr).toSize();
    if (drawing.size() == device_icon) {
        return {};
    }
    return QStringLiteral("%1: its icon's drawing is %2 x %3 device px, not %4 x %5")
        .arg(button.objectName())
        .arg(drawing.width())
        .arg(drawing.height())
        .arg(device_icon.width())
        .arg(device_icon.height());
}

/// A command button with only an icon: exactly the compact kUiButtonSizeInline square (or @p side
/// square: an address-row button is kUiFieldHeight), the style's contents box exactly its icon's
/// box in the middle (so Qt draws the icon whole there), and its icon's ink where that box puts
/// it: centered within 1 px both ways, measured against where the icon's own drawing has ink, so a
/// glyph that leaves more room on one side of its box still passes.
QStringList iconOnlyButtonProblems(QAbstractButton& button,
                                   const int side = sak::ui::kUiButtonSizeInline) {
    QStringList wrong;
    const QSize icon = button.iconSize();
    if (button.size() != QSize(side, side)) {
        wrong << QStringLiteral("%1 is %2 x %3 px, not %4 square")
                     .arg(button.objectName())
                     .arg(button.width())
                     .arg(button.height())
                     .arg(side);
    }
    QStyleOptionButton option;
    option.initFrom(&button);
    option.icon = button.icon();
    option.iconSize = icon;
    const QRect contents =
        button.style()->subElementRect(QStyle::SE_PushButtonContents, &option, &button);
    const QRect centred(
        QPoint((button.width() - icon.width()) / 2, (button.height() - icon.height()) / 2), icon);
    if (contents != centred) {
        wrong << QStringLiteral("%1 lays its icon out in %2, not %3")
                     .arg(button.objectName(), rectText(contents), rectText(centred));
    }
    // A focus frame is not the icon's ink.
    button.clearFocus();
    const qreal dpr = button.devicePixelRatio();
    const QImage image = grabInWindow(button);
    const QRect drawn = inkBounds(image, image.pixelColor(image.width() / 2, qRound(dpr)));
    const QImage drawing =
        button.icon().pixmap(icon, dpr).toImage().convertToFormat(QImage::Format_ARGB32);
    const QString drawing_size = iconDrawingSizeProblem(button, drawing, dpr);
    if (!drawing_size.isEmpty()) {
        return wrong << drawing_size;
    }
    const QRect glyph = iconDrawingInkBounds(drawing);
    if (drawn.isNull() || glyph.isNull()) {
        wrong << QStringLiteral("%1 draws no icon").arg(button.objectName());
        return wrong;
    }
    const auto centre = [](int first, int last) {
        return (first + last + 1) / 2.0;
    };
    const double off_x =
        centre(drawn.left(), drawn.right()) -
        (((image.width() - drawing.width()) / 2.0) + centre(glyph.left(), glyph.right()));
    const double off_y =
        centre(drawn.top(), drawn.bottom()) -
        (((image.height() - drawing.height()) / 2.0) + centre(glyph.top(), glyph.bottom()));
    if (std::abs(off_x) > dpr || std::abs(off_y) > dpr) {
        wrong << QStringLiteral("%1: icon %2, %3 px off center")
                     .arg(button.objectName())
                     .arg(off_x / dpr)
                     .arg(off_y / dpr);
    }
    // Drawn whole: the ink is no smaller than the drawing's, give or take its faint edge.
    const int edge = static_cast<int>(std::ceil(dpr));
    if (drawn.width() < glyph.width() - edge || drawn.height() < glyph.height() - edge) {
        wrong << QStringLiteral("%1: icon ink %2 x %3, its drawing's %4 x %5: clipped")
                     .arg(button.objectName())
                     .arg(drawn.width())
                     .arg(drawn.height())
                     .arg(glyph.width())
                     .arg(glyph.height());
    }
    return wrong;
}

/// A command button with no text. One with only an icon is the compact square
/// (iconOnlyButtonProblems). A flyout is as wide as its icon, the gap and the menu chevron with
/// the chrome style's side inset at each end, and its ink keeps that inset inside both edges: its
/// icon's from the left, its chevron's from the right.
QStringList commandButtonPaddingProblems(QAbstractButton& button) {
    const bool flyout = sak::ui::buttonLabelKind(&button) ==
                        sak::ui::ButtonLabelKind::IconAndChevron;
    if (!flyout) {
        return iconOnlyButtonProblems(button);
    }
    const int label = button.iconSize().width() + sak::ui::kUiIconChevronGap +
                      sak::ui::kUiMenuChevronSize;
    const int expected = sak::ui::kExplorerChromeButtonInsetXPx + label +
                         sak::ui::kExplorerChromeButtonInsetXPx;
    QStringList wrong;
    if (button.width() != expected) {
        wrong << QStringLiteral("%1 is %2 px wide, not %3")
                     .arg(button.objectName())
                     .arg(button.width())
                     .arg(expected);
    }
    // Where the icon and chevron land inside this width is the button label layout's, which this
    // binary does not install (installing it app-wide here changes other tests' pixels):
    // test_button_label_layout paddedMenuButtonKeepsIconAndChevronInsideItsPadding checks the same
    // style and width keep both inside the padding.
    return wrong;
}

/// What is wrong with one sidebar footer button's label: one with @p full_name (Scan Disks, Add
/// Raw/Image) is icon-only, with that name in its accessible name and its tooltip -- each has an
/// icon of its own, so the owner's rule (2026-11-21) makes them icon-only, not stacked text; any
/// other shows its whole label (at least its size hint wide) or is icon-only with an accessible
/// name and a tooltip; and an icon-only one is exactly the compact square with its icon whole in
/// the middle (iconOnlyButtonProblems).
QStringList footerButtonLabelProblems(QAbstractButton& button, const QString& full_name) {
    const QString name = button.objectName();
    if (!button.text().isEmpty()) {
        if (!full_name.isEmpty()) {
            return {QStringLiteral("%1 shows \"%2\"; it is icon-only").arg(name, button.text())};
        }
        if (button.width() < button.sizeHint().width()) {
            return {QStringLiteral("%1 shows \"%2\" in %3 px, its whole label needs %4")
                        .arg(name, button.text())
                        .arg(button.width())
                        .arg(button.sizeHint().width())};
        }
        return {};
    }
    QStringList wrong;
    const bool named = !button.accessibleName().trimmed().isEmpty() &&
                       !button.toolTip().trimmed().isEmpty();
    const bool full = full_name.isEmpty() || (button.accessibleName() == full_name &&
                                              button.toolTip().contains(full_name));
    if (!named || !full) {
        wrong << QStringLiteral(
                     "%1 is icon-only but its accessible name \"%2\" and tooltip "
                     "\"%3\" do not both name it \"%4\"")
                     .arg(name, button.accessibleName(), button.toolTip(), full_name);
    }
    return wrong << iconOnlyButtonProblems(button);
}

/// What is wrong with the sidebar footer's buttons as they show: each lies inside the footer and
/// the footer's inside the sidebar (nothing clipped), and its label is whole or it is icon-only
/// and named in full (footerButtonLabelProblems). Scan Disks and Add Raw/Image must both be shown.
QStringList sidebarFooterProblems(sak::FileExplorerSidebar& sidebar) {
    auto* footer = sidebar.findChild<QWidget*>(QStringLiteral("fileExplorerSidebarFooter"));
    if (footer == nullptr) {
        return {QStringLiteral("the sidebar has no footer")};
    }
    // The label each button showed as text, which it now names in full.
    const QHash<QString, QString> full_names{
        {QStringLiteral("fileExplorerScanDisksButton"), QStringLiteral("Scan Disks")},
        {QStringLiteral("fileExplorerAddRawImageButton"), QStringLiteral("Add Raw/Image")},
    };
    QStringList wrong;
    QStringList shown;
    for (QAbstractButton* button :
         footer->findChildren<QAbstractButton*>(QString(), Qt::FindDirectChildrenOnly)) {
        if (!button->isVisible()) {
            continue;
        }
        shown << button->objectName();
        const QRect in_sidebar(button->mapTo(&sidebar, QPoint(0, 0)), button->size());
        if (!footer->rect().contains(button->geometry()) || !sidebar.rect().contains(in_sidebar)) {
            wrong << QStringLiteral("%1 at %2 is not inside the %3 px sidebar")
                         .arg(button->objectName(), rectText(in_sidebar))
                         .arg(sidebar.width());
        }
        wrong << footerButtonLabelProblems(*button, full_names.value(button->objectName()));
    }
    for (auto it = full_names.cbegin(); it != full_names.cend(); ++it) {
        if (!shown.contains(it.key())) {
            wrong << QStringLiteral("%1 is not shown").arg(it.key());
        }
    }
    return wrong;
}

/// The sidebar footer's buttons in order: Scan Disks, Add Raw/Image, the settings button.
QList<QPushButton*> sidebarFooterButtons(const sak::FileExplorerSidebar& sidebar) {
    return {sidebar.scanDisksButton(), sidebar.addManualButton(), sidebar.settingsButton()};
}

/// What is wrong with the sidebar footer in the compact rail: each button is shown, exactly the
/// compact kUiButtonSizeInline square, inside the rail and centered across it (within a pixel), and
/// below the one before it (one per row).
QStringList compactRailFooterProblems(sak::FileExplorerSidebar& sidebar) {
    QStringList wrong;
    int previous_bottom = -1;
    for (QPushButton* button : sidebarFooterButtons(sidebar)) {
        const QRect in_rail(button->mapTo(&sidebar, QPoint(0, 0)), button->size());
        const QString at = QStringLiteral("%1 at %2").arg(button->objectName(), rectText(in_rail));
        if (!button->isVisible() || !sidebar.rect().contains(in_rail)) {
            wrong << at +
                         QStringLiteral(" is not shown inside the %1 px rail").arg(sidebar.width());
        }
        if (button->size() != QSize(sak::ui::kUiButtonSizeInline, sak::ui::kUiButtonSizeInline)) {
            wrong << at + QStringLiteral(" is not %1 px square").arg(sak::ui::kUiButtonSizeInline);
        }
        const int room_right = sidebar.width() - (in_rail.right() + 1);
        if (std::abs(in_rail.left() - room_right) > 1) {
            wrong << at + QStringLiteral(" is not centered in the %1 px rail").arg(sidebar.width());
        }
        if (in_rail.top() <= previous_bottom) {
            wrong << at + QStringLiteral(" is not below the button before it");
        }
        previous_bottom = in_rail.bottom();
    }
    return wrong;
}

/// What is wrong with the gaps in a dense row (Qt::Horizontal) or column (Qt::Vertical) of
/// compact buttons, in order: each is shown, and every two neighbors are exactly kSpacingSmall
/// apart (UI standard s1).
QStringList denseButtonGapProblems(const QList<const QWidget*>& buttons,
                                   const Qt::Orientation orientation) {
    QStringList wrong;
    for (qsizetype index = 0; index < buttons.size(); ++index) {
        const QWidget* button = buttons.at(index);
        if (button == nullptr || !button->isVisible()) {
            wrong << QStringLiteral("button %1 is not shown").arg(index);
            return wrong;
        }
        if (index == 0) {
            continue;
        }
        const QWidget* before = buttons.at(index - 1);
        const QRect here(button->mapTo(button->window(), QPoint(0, 0)), button->size());
        const QRect there(before->mapTo(before->window(), QPoint(0, 0)), before->size());
        const int gap = orientation == Qt::Horizontal ? here.left() - there.right() - 1
                                                      : here.top() - there.bottom() - 1;
        if (gap != sak::ui::kSpacingSmall) {
            wrong << QStringLiteral("%1 and %2 %3 px apart, not %4")
                         .arg(before->objectName(), button->objectName())
                         .arg(gap)
                         .arg(sak::ui::kSpacingSmall);
        }
    }
    return wrong;
}

/// What is wrong with the sidebar footer out of the rail: its buttons one row, left to right, on
/// one top line.
QStringList footerRowProblems(const sak::FileExplorerSidebar& sidebar) {
    QStringList wrong;
    const QPushButton* before = nullptr;
    for (const QPushButton* button : sidebarFooterButtons(sidebar)) {
        if (before != nullptr && (button->geometry().top() != before->geometry().top() ||
                                  button->geometry().left() <= before->geometry().right())) {
            wrong << QStringLiteral("%1 at %2 is not in a row after %3 at %4")
                         .arg(button->objectName(),
                              rectText(button->geometry()),
                              before->objectName(),
                              rectText(before->geometry()));
        }
        before = button;
    }
    return wrong;
}

void verifyShellCoreWidgetsExist(sak::FileManagementExplorerPanel& panel) {
    QVERIFY(child<QListWidget>(&panel, "fileExplorerTargetList"));
    QVERIFY(child<QLineEdit>(&panel, "fileExplorerPathEdit"));
    QVERIFY(child<QLineEdit>(&panel, "fileExplorerSearchBox"));
    QVERIFY(child<QStackedWidget>(&panel, "fileExplorerAddressStack"));
    QVERIFY(child<sak::FileExplorerBreadcrumb>(&panel, "fileExplorerBreadcrumb"));
    QVERIFY(child<QWidget>(&panel, "fileExplorerTabRow"));
    QVERIFY(child<QWidget>(&panel, "fileExplorerSidebarFooter"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerScanDisksButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerAddRawImageButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerNewTabButton"));
    QVERIFY(child<QTableView>(&panel, "fileExplorerTable"));
    QVERIFY(child<QListView>(&panel, "fileExplorerListView"));
    QVERIFY(child<QListView>(&panel, "fileExplorerGridView"));
    QVERIFY(child<QListView>(&panel, "fileExplorerCardsView"));
    QVERIFY(child<QListView>(&panel, "fileExplorerColumnsView"));
    QVERIFY(child<QListView>(&panel, "fileExplorerColumnsPreviewView"));
    QVERIFY(child<sak::FileExplorerDetailsPane>(&panel, "fileExplorerInfoPane"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerSidebarToggleButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerDetailsToggleButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerSearchButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerCommandButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerRefreshButton"));
    QVERIFY(child<QToolButton>(&panel, "fileExplorerNewButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerCopyButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerPasteButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerPropertiesButton"));
    QVERIFY(child<QToolButton>(&panel, "fileExplorerSelectionButton"));
    QVERIFY(child<QToolButton>(&panel, "fileExplorerSortButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerRenameButton"));
    QVERIFY(child<QPushButton>(&panel, "fileExplorerDeleteButton"));
    QVERIFY(child<QToolButton>(&panel, "fileExplorerViewButton"));
}

void verifyShellDetailsAndPreviewPanes(sak::FileManagementExplorerPanel& panel) {
    auto* info = child<sak::FileExplorerDetailsPane>(&panel, "fileExplorerInfoPane");
    auto* table = child<QTableView>(&panel, "fileExplorerTable");
    QVERIFY(info);
    QCOMPARE(table->selectionMode(), QAbstractItemView::ExtendedSelection);

    // Files InfoPane: a Details|Preview segmented pill where Details is the
    // default tab and shows the stacked details scroller below the preview.
    auto* detailsTab = child<QPushButton>(&panel, "fileExplorerInfoPaneDetailsTab");
    auto* previewTab = child<QPushButton>(&panel, "fileExplorerInfoPanePreviewTab");
    auto* scroller = child<QScrollArea>(&panel, "fileExplorerInfoPaneDetailsScroll");
    QVERIFY(detailsTab);
    QVERIFY(previewTab);
    QVERIFY(scroller);
    QVERIFY(detailsTab->isChecked());
    QVERIFY(!previewTab->isChecked());
    QVERIFY(scroller->isVisibleTo(info));

    auto* preview = child<QPlainTextEdit>(&panel, "fileExplorerPreviewText");
    QVERIFY(preview);
    // The persistent preview pane is always populated by the auto-preview wiring (a hint when
    // no single readable file is selected), never left blank for the user to wonder about.
    QVERIFY2(!preview->toPlainText().trimmed().isEmpty(), qPrintable(preview->toPlainText()));
    // Review 2 (F24): the preview shows on the Details tab too, so its hint is not about
    // previewing.
    if (child<QTableView>(&panel, "fileExplorerTable")
            ->selectionModel()
            ->selectedRows()
            .isEmpty()) {
        QCOMPARE(preview->toPlainText(),
                 QStringLiteral("No file selected. Select one to see it here."));
    }
    // Review 2 (F23): Properties, Safety and Evidence were five-line text boxes, each scrolling
    // on its own inside the details scroller and cutting its text. They are as tall as their text,
    // with no scroll bar of their own, and the one scroller scrolls them together.
    for (const char* name :
         {"fileExplorerPropertiesText", "fileExplorerSafetyText", "fileExplorerEvidenceText"}) {
        auto* section = child<sak::FileExplorerDetailsText>(&panel, name);
        QVERIFY2(section != nullptr, name);
        QVERIFY(section->isReadOnly());
        QVERIFY(!section->acceptRichText());
        QCOMPARE(section->verticalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        QCOMPARE(section->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
        QVERIFY(section->textInteractionFlags().testFlag(Qt::TextSelectableByMouse));
        QVERIFY(scroller->widget()->isAncestorOf(section));
        // A text box needs a name for a screen reader, said beside its text (T2's audit).
        const sak::AccessibilityFindings findings = sak::auditWidgetTree(*section);
        QVERIFY2(findings.missing.isEmpty(), qPrintable(findings.missing.join(u'\n')));
        QVERIFY(!section->accessibleName().isEmpty());
    }

    // The preview region stays visible on both tabs; only the details
    // scroller toggles (InfoPane.xaml SelectedTab visual states).
    previewTab->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(previewTab->isChecked());
    QVERIFY(!scroller->isVisibleTo(info));
    QVERIFY(preview->isVisibleTo(info));
    detailsTab->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(scroller->isVisibleTo(info));
}

struct ViewModeWidgets {
    QTableView* table;
    QListView* list;
    QListView* grid;
    QListView* cards;
    QListView* columns;
    QListView* columnsPreview;
};

void switchThroughViewModesAndVerifyVisibility(const sak::FileExplorerPane* pane,
                                               QToolButton* view,
                                               QAction* listAction,
                                               const ViewModeWidgets& widgets) {
    listAction->trigger();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QApplication::processEvents();
    QTRY_VERIFY(widgets.list->isVisible());
    QVERIFY(!widgets.table->isVisible());
    if (pane->sharedSelectionModel()->model() &&
        pane->sharedSelectionModel()->model()->rowCount() > 0) {
        QCOMPARE(pane->sharedSelectionModel()->selectedRows().size(), 1);
    }

    actionStartingWith(view->menu(), QStringLiteral("Grid"))->trigger();
    QApplication::processEvents();
    QTRY_VERIFY(widgets.grid->isVisible());

    actionStartingWith(view->menu(), QStringLiteral("Cards"))->trigger();
    QApplication::processEvents();
    QTRY_VERIFY(widgets.cards->isVisible());

    actionStartingWith(view->menu(), QStringLiteral("Columns"))->trigger();
    QApplication::processEvents();
    QTRY_VERIFY(widgets.columns->isVisible());
    QVERIFY(widgets.columnsPreview->isVisible());

    actionStartingWith(view->menu(), QStringLiteral("Adaptive"))->trigger();
    QApplication::processEvents();
    QTRY_VERIFY(widgets.grid->isVisible());
    QCOMPARE(pane->viewMode(), sak::FileExplorerViewMode::Adaptive);
}

void verifyPersistedAdaptiveViewMode() {
    sak::PortableSettings savedModeSettings;
    savedModeSettings.beginGroup(QStringLiteral("FileManagementExplorer"));
    savedModeSettings.beginGroup(QStringLiteral("View"));
    const QStringList locationGroups = savedModeSettings.childGroups();
    QCOMPARE(locationGroups.size(), 1);
    savedModeSettings.beginGroup(locationGroups.first());
    QCOMPARE(savedModeSettings.value(QStringLiteral("ViewMode")).toString(),
             QStringLiteral("adaptive"));
    savedModeSettings.endGroup();
    savedModeSettings.endGroup();
    savedModeSettings.endGroup();
}

void verifyRestoredPaneMatchesPersistedSettings() {
    DeterministicExplorerPanel restored;
    restored.resize(900, 600);
    restored.show();
    QVERIFY(QTest::qWaitForWindowExposed(&restored));
    auto* restoredPane = restored.findChild<sak::FileExplorerPane*>();
    QVERIFY(restoredPane);
    QCOMPARE(restoredPane->viewMode(), sak::FileExplorerViewMode::Adaptive);
    QCOMPARE(restoredPane->layoutSizes().grid, 12);
    QCOMPARE(restoredPane->showFileExtensions(), false);
}

QVector<sak::FileExplorerCommandId> bundledIconMappedCommands() {
    return QVector<sak::FileExplorerCommandId>{
        sak::FileExplorerCommandId::Open,
        sak::FileExplorerCommandId::OpenInNewTab,
        sak::FileExplorerCommandId::CopyItemPath,
        sak::FileExplorerCommandId::Refresh,
        sak::FileExplorerCommandId::NewFolder,
        sak::FileExplorerCommandId::WriteFile,
        sak::FileExplorerCommandId::Rename,
        sak::FileExplorerCommandId::Delete,
        sak::FileExplorerCommandId::ViewDetails,
        sak::FileExplorerCommandId::ViewList,
        sak::FileExplorerCommandId::ViewGrid,
        sak::FileExplorerCommandId::ViewCards,
        sak::FileExplorerCommandId::ViewColumns,
        sak::FileExplorerCommandId::ViewAdaptive,
        sak::FileExplorerCommandId::TogglePreviewPane,
        sak::FileExplorerCommandId::ToggleDualPane,
    };
}

void verifyBundledIconForCommand(sak::FileExplorerCommandId command) {
    const QString key = sak::FileExplorerIconRegistry::iconKeyForCommand(command);
    QVERIFY2(!key.isEmpty(), qPrintable(sak::FileExplorerCommandRegistry::commandIdName(command)));

    const auto descriptor = sak::FileExplorerIconRegistry::descriptorForKey(key);
    QVERIFY2(!descriptor.resource_path.isEmpty(), qPrintable(key));
    QVERIFY2(descriptor.resource_path.startsWith(QStringLiteral(":/icons/icons/files/")),
             qPrintable(descriptor.resource_path));
    QVERIFY2(descriptor.upstream_source.startsWith(
                 QStringLiteral("src/Files.App.Controls/ThemedIcon/Styles/")),
             qPrintable(descriptor.upstream_source));
    QCOMPARE(descriptor.license, QStringLiteral("MIT"));
    QVERIFY2(!sak::FileExplorerIconRegistry::iconForCommand(command).isNull(), qPrintable(key));
}

void verifyNamedIconDescriptors() {
    const auto refreshDescriptor =
        sak::FileExplorerIconRegistry::descriptorForKey(QStringLiteral("refresh"));
    QCOMPARE(refreshDescriptor.upstream_key, QStringLiteral("App.ThemedIcons.Refresh"));
    QCOMPARE(refreshDescriptor.upstream_source,
             QStringLiteral("src/Files.App.Controls/ThemedIcon/Styles/Icons.Common.xaml"));
    QVERIFY(!sak::FileExplorerIconRegistry::iconForKey(QStringLiteral("panel-left")).isNull());
    QVERIFY(!sak::FileExplorerIconRegistry::iconForKey(QStringLiteral("more")).isNull());
    for (const QString& key : {QStringLiteral("view-details-28"),
                               QStringLiteral("view-list-28"),
                               QStringLiteral("view-grid-28"),
                               QStringLiteral("view-cards-28"),
                               QStringLiteral("view-columns-28"),
                               QStringLiteral("favorite"),
                               QStringLiteral("status-warning"),
                               QStringLiteral("properties-general"),
                               QStringLiteral("properties-security")}) {
        const auto descriptor = sak::FileExplorerIconRegistry::descriptorForKey(key);
        QVERIFY2(!descriptor.resource_path.isEmpty(), qPrintable(key));
        QVERIFY2(!sak::FileExplorerIconRegistry::iconForKey(key).isNull(), qPrintable(key));
    }
}

void verifyAllDescriptorIconsRenderVisiblePixels() {
    const auto descriptors = sak::FileExplorerIconRegistry::descriptors();
    for (const auto& descriptor : descriptors) {
        const QIcon icon = sak::FileExplorerIconRegistry::iconForKey(descriptor.key);
        QVERIFY2(!icon.isNull(), qPrintable(descriptor.key));
        for (const int size : {16, 20, 24, 32}) {
            QVERIFY2(hasVisiblePixel(icon.pixmap(size, size, QIcon::Normal)),
                     qPrintable(descriptor.key));
            QVERIFY2(hasVisiblePixel(icon.pixmap(size, size, QIcon::Disabled)),
                     qPrintable(descriptor.key));
            QVERIFY2(hasVisiblePixel(icon.pixmap(size, size, QIcon::Active)),
                     qPrintable(descriptor.key));
            QVERIFY2(hasVisiblePixel(icon.pixmap(size, size, QIcon::Selected)),
                     qPrintable(descriptor.key));
        }
    }
}

void verifyShellAccessibilityAndIcons(sak::FileManagementExplorerPanel& panel) {
    auto* sidebarToggle = child<QPushButton>(&panel, "fileExplorerSidebarToggleButton");
    auto* detailsToggle = child<QPushButton>(&panel, "fileExplorerDetailsToggleButton");
    auto* search = child<QPushButton>(&panel, "fileExplorerSearchButton");
    auto* command = child<QPushButton>(&panel, "fileExplorerCommandButton");
    auto* refresh = child<QPushButton>(&panel, "fileExplorerRefreshButton");
    auto* newButton = child<QToolButton>(&panel, "fileExplorerNewButton");
    auto* copy = child<QPushButton>(&panel, "fileExplorerCopyButton");
    auto* paste = child<QPushButton>(&panel, "fileExplorerPasteButton");
    auto* properties = child<QPushButton>(&panel, "fileExplorerPropertiesButton");
    auto* rename = child<QPushButton>(&panel, "fileExplorerRenameButton");
    auto* deleteButton = child<QPushButton>(&panel, "fileExplorerDeleteButton");
    auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
    QVERIFY(!sidebarToggle->accessibleName().isEmpty());
    QVERIFY(!detailsToggle->toolTip().isEmpty());
    QVERIFY(!search->toolTip().isEmpty());
    QVERIFY(!command->toolTip().isEmpty());
    QVERIFY(!view->toolTip().isEmpty());
    QVERIFY(!sidebarToggle->icon().isNull());
    QVERIFY(!detailsToggle->icon().isNull());
    QVERIFY(!command->icon().isNull());
    QVERIFY(!refresh->icon().isNull());
    QVERIFY(!newButton->icon().isNull());
    QVERIFY(!newButton->accessibleName().isEmpty());
    QVERIFY(!copy->icon().isNull());
    QVERIFY(!paste->icon().isNull());
    QVERIFY(!properties->icon().isNull());
    QVERIFY(!rename->icon().isNull());
    QVERIFY(!deleteButton->icon().isNull());
    QVERIFY(!view->icon().isNull());
}

struct HeaderPassProbe {
    sak::FileExplorerDetailsView* view{nullptr};
    QList<bool> at_pass_start;
    bool armed{false};
    int zeroed_in_pass{0};
    QStringList changed_inside_pass;

    [[nodiscard]] QList<bool> hiddenColumns() const {
        // isColumnHidden only: a width or length query would run Qt's pending pass itself.
        QList<bool> hidden;
        for (int column = 0; column < view->model()->columnCount(); ++column) {
            hidden.append(view->isColumnHidden(column));
        }
        return hidden;
    }
    void arm() {
        at_pass_start = hiddenColumns();
        armed = true;
    }
    // Connected after the view's own handlers, so it sees what they left. Only the layout
    // pass emits a new size of 0 for a column that was already hidden when it started.
    void onSectionResized(int section, int new_size) {
        if (!armed || new_size != 0 || !at_pass_start.value(section)) {
            return;
        }
        ++zeroed_in_pass;
        if (hiddenColumns() != at_pass_start) {
            changed_inside_pass.append(QString::number(section));
        }
    }
};

void clearDetailsViewSettings() {
    sak::PortableSettings settings;
    settings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
    settings.remove(QString());
    settings.endGroup();
}

void verifyNoColumnChangedInsideThePass(const HeaderPassProbe& probe) {
    QVERIFY2(probe.zeroed_in_pass > 0,
             "the header's layout pass never zeroed a hidden column: the sequence that "
             "crashed was not reproduced");
    QVERIFY2(probe.changed_inside_pass.isEmpty(),
             qPrintable(QStringLiteral("columns shown or hidden inside the header's layout "
                                       "pass, from sectionResized of section(s) %1")
                            .arg(probe.changed_inside_pass.join(QStringLiteral(", ")))));
}

/// Keeps the style option each item-view cell was drawn with, by column: what the delegate made of
/// the view's own word wrap and elide mode.
class ItemOptionRecorder final : public QProxyStyle {
public:
    void drawControl(ControlElement element,
                     const QStyleOption* option,
                     QPainter* painter,
                     const QWidget* widget) const override {
        if (element == CE_ItemViewItem) {
            if (const auto* item = qstyleoption_cast<const QStyleOptionViewItem*>(option)) {
                m_drawn.insert(item->index.column(), *item);
            }
        }
        QProxyStyle::drawControl(element, option, painter, widget);
    }

    [[nodiscard]] bool drew(int column) const { return m_drawn.contains(column); }
    [[nodiscard]] QStyleOptionViewItem drawnIn(int column) const { return m_drawn.value(column); }

private:
    mutable QHash<int, QStyleOptionViewItem> m_drawn;
};

}  // namespace

class FileManagementExplorerPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    // Item 7: closing Properties never waits for its size or hash calculation.
    void propertiesCloseDoesNotWaitForItsCalculation();
    void aLargeFileIsHashedWhole();
    void theSidebarsSettingsButtonHasItsOwnGlyph();

    void initTestCase() {
        QCoreApplication::setOrganizationName(QStringLiteral("SAKUtilityTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FileExplorerPanelTests"));
        QVERIFY(deterministicLocalRoot().isValid());
        QVERIFY(deterministicSecondLocalRoot().isValid());
        // The info pane persists its selected tab; a stale Preview choice from
        // an earlier run would hide the details scroller mid-suite.
        sak::PortableSettings settings;
        settings.remove(QStringLiteral("FileManagementExplorer/InfoPane"));
    }

    void init() { resetExplorerPanelSettings(); }

    void injectedTemporaryTargetReplacesHostDiscovery() {
        DeterministicExplorerPanel panel;
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* target_list = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* path_edit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(target_list);
        QVERIFY(path_edit);

        int selectable_targets = 0;
        const QString expected_root = comparablePath(deterministicLocalRoot().path());
        for (int row = 0; row < target_list->count(); ++row) {
            const auto* item = target_list->item(row);
            if (isSidebarTargetRow(item)) {
                target_list->setCurrentRow(row);
                QVERIFY(QTest::qWaitFor([path_edit, &expected_root]() {
                    return comparablePath(path_edit->text()) == expected_root;
                }));
                selectable_targets += 1;
            }
        }
        // The sole injected target is one row, under Mounted Volumes ("This PC" listed it again).
        QCOMPARE(selectable_targets, 1);
        QVERIFY2(selectLocalTargetRow(target_list, path_edit, deterministicLocalRoot().path()) >= 0,
                 "Explicit temporary target was replaced by mounted host discovery.");
    }

    // Review 5 (Z10): the preview's caption sat 4 px under the Details/Preview switch and 6 px
    // above its card; with no caption the card was 24 px down. One gap, caption or not.
    void thePreviewSitsOneGapBelowTheSwitch() {
        sak::FileExplorerDetailsPane pane;
        pane.resize(320, 600);
        pane.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pane));
        QWidget* pill = pane.findChild<QWidget*>(QStringLiteral("fileExplorerInfoPanePill"));
        QWidget* stack = pane.findChild<QWidget*>(QStringLiteral("fileExplorerPreviewStack"));
        QVERIFY(pill != nullptr && stack != nullptr);
        const auto top = [&pane](const QWidget* widget) {
            return widget->mapTo(&pane, QPoint(0, 0)).y();
        };
        const auto bottom = [&pane](const QWidget* widget) {
            return widget->mapTo(&pane, QPoint(0, widget->height())).y();
        };
        QCoreApplication::processEvents();
        const int gap = top(stack) - bottom(pill);
        QVERIFY(gap > 0);
        pane.setPreviewCaption(QStringLiteral("sample-notes.txt - 242 B - text"));
        QCoreApplication::processEvents();
        const QLabel* caption = pane.previewCaption();
        QVERIFY(caption->isVisible());
        QCOMPARE(top(caption) - bottom(pill), gap);
        QCOMPARE(top(stack) - bottom(caption), gap);
        pane.setPreviewCaption(QString());
        QCoreApplication::processEvents();
        QVERIFY(!caption->isVisible());
        QCOMPARE(top(stack) - bottom(pill), gap);
    }

    void detailsPanePreviewSwitchesBetweenTextAndImage() {
        sak::FileExplorerDetailsPane pane;
        QVERIFY(pane.previewText());
        QVERIFY(pane.previewImage());
        QVERIFY(pane.previewCaption());
        // Contract: the Preview region shows the text/hex view OR the image view and
        // swaps between them on showImagePreview(). Assert the caller-observable result --
        // which view the user actually sees -- rather than the internal QStackedWidget
        // handle and its page index. This stays green if the pages are reordered or the
        // stack is swapped for another show/hide mechanism, yet it goes red if
        // showImagePreview() ever surfaces the WRONG view: a page-order swap that still
        // setCurrentIndex(1) would satisfy an index check while showing the text view.
        // isVisibleTo(&pane) reads the explicit hide flags QStackedWidget sets on its
        // non-current page, so it is correct without show()-ing the top-level pane -- the
        // same idiom this suite uses for the details scroller (verifyShellDetailsAndPreviewPanes).
        pane.showImagePreview(true);
        QVERIFY(pane.previewImage()->isVisibleTo(&pane));
        QVERIFY(!pane.previewText()->isVisibleTo(&pane));
        pane.showImagePreview(false);
        QVERIFY(pane.previewText()->isVisibleTo(&pane));
        QVERIFY(!pane.previewImage()->isVisibleTo(&pane));
    }

    void explorerTabsOpenAndSwitch() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* tabs = child<QTabBar>(&panel, "fileExplorerTabBar");
        auto* newTab = child<QPushButton>(&panel, "fileExplorerNewTabButton");
        QVERIFY(tabs);
        QVERIFY(newTab);
        QCOMPARE(tabs->count(), 1);

        // The new-tab button opens a second tab and makes it active.
        newTab->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentIndex(), 1);

        // Switching back to the first tab restores it without error.
        tabs->setCurrentIndex(0);
        QApplication::processEvents();
        QCOMPARE(tabs->currentIndex(), 0);
    }

    void shellCreatesFilesLikeRegions() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        verifyShellCoreWidgetsExist(panel);
        verifyShellDetailsAndPreviewPanes(panel);
        verifyShellAccessibilityAndIcons(panel);
        // Let the first listing land before grabbing. The status labels size
        // themselves from their text, and the initial listing arrives after the
        // first layout pass -- a grab taken before it caught the summary label at
        // its pre-listing width, so the committed baseline showed "local fil".
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(table);
        QVERIFY(waitForListingQuiescence(table));
        QApplication::processEvents();
        captureBaseline(&panel, QStringLiteral("desktop"));
    }

    void breadcrumbMirrorsPathAndEmitsAncestorNavigation() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* breadcrumb = child<sak::FileExplorerBreadcrumb>(&panel, "fileExplorerBreadcrumb");
        QVERIFY(pathEdit);
        QVERIFY(breadcrumb);

        // The breadcrumb mirrors the path line and renders one button per segment.
        pathEdit->setText(QStringLiteral("C:/Users/Username"));
        QApplication::processEvents();
        QCOMPARE(breadcrumb->path(), QStringLiteral("C:/Users/Username"));
        const auto segments =
            breadcrumb->findChildren<QPushButton*>(QStringLiteral("fileExplorerBreadcrumbSegment"));
        QCOMPARE(segments.size(), 3);
        QCOMPARE(segments.at(0)->text(), QStringLiteral("C:"));
        QCOMPARE(segments.at(2)->text(), QStringLiteral("Username"));

        // Clicking an ancestor segment emits that ancestor's path.
        QSignalSpy activated(breadcrumb, &sak::FileExplorerBreadcrumb::segmentActivated);
        segments.at(1)->click();
        QCOMPARE(activated.count(), 1);
        QCOMPARE(activated.first().first().toString(), QStringLiteral("C:/Users"));

        // Deep paths collapse the leading segments into an overflow menu.
        pathEdit->setText(QStringLiteral("C:/a/b/c/d/e/f/g"));
        QApplication::processEvents();
        QVERIFY(
            breadcrumb->findChild<QPushButton*>(QStringLiteral("fileExplorerBreadcrumbOverflow")));
    }

    void breadcrumbEditModeSwapsToPathEditAndBack() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* stack = child<QStackedWidget>(&panel, "fileExplorerAddressStack");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* breadcrumb = child<sak::FileExplorerBreadcrumb>(&panel, "fileExplorerBreadcrumb");
        QVERIFY(stack);
        QVERIFY(pathEdit);
        QVERIFY(breadcrumb);

        // Default: breadcrumb showing. Clicking its empty area enters edit mode.
        QCOMPARE(stack->currentWidget(), breadcrumb);
        QTest::mouseClick(breadcrumb, Qt::LeftButton, {}, breadcrumb->rect().center());
        QApplication::processEvents();
        QCOMPARE(stack->currentWidget(), pathEdit);

        // Clicking elsewhere (focus loss) leaves edit mode without navigating.
        // Simulated as a direct FocusOut: synthesized Escape key events are
        // consumed by the application shortcut map before widget filters in
        // test runs, so the Escape path cannot be driven reliably headless.
        QFocusEvent focus_out(QEvent::FocusOut, Qt::MouseFocusReason);
        QApplication::sendEvent(pathEdit, &focus_out);
        QApplication::processEvents();
        QCOMPARE(stack->currentWidget(), breadcrumb);
    }

    void detailsViewFirstRunShowsFilesStyleColumnSet() {
        // No saved header state: the details view hides the power columns and
        // keeps the Files-style default set visible.
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
        settings.remove(QString());
        settings.endGroup();
        settings.sync();

        sak::FileExplorerItemModel model;
        model.setEntries({testEntry(QStringLiteral("docs"), true)});
        sak::FileExplorerDetailsView view;
        view.setModel(&model);
        // Wide enough for the set: a narrow view drops columns for room (review 5, Z9).
        view.resize(1000, 400);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));

        using Model = sak::FileExplorerItemModel;
        QVERIFY(!view.isColumnHidden(Model::NameColumn));
        QVERIFY(!view.isColumnHidden(Model::TypeColumn));
        QVERIFY(!view.isColumnHidden(Model::SizeColumn));
        QVERIFY(!view.isColumnHidden(Model::ModifiedColumn));
        QVERIFY(!view.isColumnHidden(Model::TagsColumn));
        QVERIFY(view.isColumnHidden(Model::CreatedColumn));
        QVERIFY(view.isColumnHidden(Model::IdentifierColumn));
        QVERIFY(view.isColumnHidden(Model::AttributesColumn));
        QVERIFY(view.isColumnHidden(Model::PathColumn));
    }

    void detailsViewLastColumnFillsAfterAnOldSavedState() {
        // A header state saved when the last column did not stretch and Path stretched (an older
        // build) must not take the stretch or Path's resizing away again when the view is shown and
        // restores it: the gate's "last column does not fill the row" and "Path is not
        // user-resizable (mode 1)" came and went with the shared settings file (EMAIL's chain8,
        // INTDRY round 3).
        using Model = sak::FileExplorerItemModel;
        Model model;
        model.setEntries({testEntry(QStringLiteral("docs"), true)});
        const auto forget_columns = qScopeGuard([] {
            sak::PortableSettings saved;
            saved.beginGroup(QStringLiteral("FileExplorerDetailsView"));
            saved.remove(QString());
            saved.endGroup();
            saved.sync();
        });
        {
            QTableView old_view;
            old_view.setModel(&model);
            old_view.horizontalHeader()->setStretchLastSection(false);
            old_view.horizontalHeader()->setSectionResizeMode(Model::PathColumn,
                                                              QHeaderView::Stretch);
            sak::PortableSettings settings;
            settings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
            settings.remove(QString());
            settings.setValue(QStringLiteral("HeaderState"),
                              old_view.horizontalHeader()->saveState());
            settings.endGroup();
            settings.sync();
        }
        sak::FileExplorerDetailsView view;
        view.setModel(&model);
        view.resize(1000, 400);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCoreApplication::processEvents();
        QVERIFY2(view.horizontalHeader()->stretchLastSection(),
                 "the restore on show took the last column's stretch away");
        for (int column = 0; column < model.columnCount(); ++column) {
            QVERIFY2(view.horizontalHeader()->sectionResizeMode(column) == QHeaderView::Interactive,
                     qPrintable(
                         QStringLiteral("column %1 is not the user's to resize").arg(column)));
        }
    }

    void detailsViewPathColumnShowsWholePathsAndKeepsCopy() {
        // UI standard, path columns: one line, shortened in the middle so the drive and the file
        // name both stay, the whole path as the tooltip. A PathItemDelegate on Path alone: Name
        // keeps the view's own eliding, and Ctrl+C stays the explorer's copy of the files.
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
        settings.remove(QString());
        settings.endGroup();
        settings.sync();

        using Model = sak::FileExplorerItemModel;
        ItemOptionRecorder recorder;
        sak::FileManagementEntry entry = testEntry(QStringLiteral("Northwind invoice.pdf"), false);
        entry.path = QStringLiteral(
            "D:\\Archive 2019\\Customer mail\\Quarterly reports\\"
            "Northwind invoice.pdf");
        Model model;
        model.setEntries({entry});
        const auto forget_columns = qScopeGuard([] {
            sak::PortableSettings saved;
            saved.beginGroup(QStringLiteral("FileExplorerDetailsView"));
            saved.remove(QString());
            saved.endGroup();
            saved.sync();
        });
        sak::FileExplorerDetailsView view;
        view.setStyle(&recorder);
        view.setModel(&model);
        view.resize(1000, 400);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        view.setColumnHidden(Model::PathColumn, false);
        QVERIFY(!view.isColumnHidden(Model::PathColumn));
        // Shown, Path keeps room of its own: Name takes what the others leave, and Path stretched
        // into nothing, every path a lone "...".
        QTRY_VERIFY2(
            view.columnWidth(Model::PathColumn) >= sak::ui::kExplorerPathColumnMinWidthPx,
            qPrintable(
                QStringLiteral("Path is %1 px wide").arg(view.columnWidth(Model::PathColumn))));
        static_cast<void>(view.grab());

        QVERIFY2(recorder.drew(Model::PathColumn), "the Path column was not drawn");
        const QStyleOptionViewItem path = recorder.drawnIn(Model::PathColumn);
        QCOMPARE(path.text, entry.path);
        QCOMPARE(path.textElideMode, Qt::ElideMiddle);
        QVERIFY2(view.wordWrap() && !path.features.testFlag(QStyleOptionViewItem::WrapText),
                 "a path wraps after its drive in a word-wrapping view");
        QCOMPARE(model.index(0, Model::PathColumn).data(Qt::ToolTipRole).toString(), entry.path);
        QVERIFY2(recorder.drew(Model::NameColumn), "the Name column was not drawn");
        QCOMPARE(recorder.drawnIn(Model::NameColumn).textElideMode, view.textElideMode());
        for (const QShortcut* shortcut : view.findChildren<QShortcut*>()) {
            QVERIFY2(shortcut->key() != QKeySequence(QKeySequence::Copy),
                     "a path Ctrl+C on the details view takes the explorer's copy of the files");
        }
    }

    void itemModelIconProviderDecoratesNameColumnOnly() {
        sak::FileExplorerItemModel model;
        model.setEntries(
            {testEntry(QStringLiteral("docs"), true), testEntry(QStringLiteral("a.txt"), false)});

        // Without a provider, no decoration is exposed.
        QVERIFY(
            model.data(model.index(0, sak::FileExplorerItemModel::NameColumn), Qt::DecorationRole)
                .isNull());

        model.setIconProvider([](const sak::FileManagementEntry& entry) -> QVariant {
            return entry.directory ? QStringLiteral("folder-icon") : QStringLiteral("file-icon");
        });
        QCOMPARE(
            model.data(model.index(0, sak::FileExplorerItemModel::NameColumn), Qt::DecorationRole)
                .toString(),
            QStringLiteral("folder-icon"));
        QCOMPARE(
            model.data(model.index(1, sak::FileExplorerItemModel::NameColumn), Qt::DecorationRole)
                .toString(),
            QStringLiteral("file-icon"));
        QVERIFY(
            model.data(model.index(0, sak::FileExplorerItemModel::TypeColumn), Qt::DecorationRole)
                .isNull());
    }

    void searchBoxEnterSubmitsSearchIntoListing() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            QFile file(QDir(dir.path()).filePath(QStringLiteral("sak-inline-probe.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("inline search payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* searchBox = child<QLineEdit>(&panel, "fileExplorerSearchBox");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY(searchBox);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("sak-inline")) >= 0);

        // Enter in the quick-search box submits the full search; the results
        // render in the normal listing (Files SubmitSearch), and the query
        // lands in the persisted history.
        searchBox->setText(QStringLiteral("sak-inline-probe"));
        QTest::keyClick(searchBox, Qt::Key_Return);
        QTRY_VERIFY2(
            [table]() {
                for (int row = 0; row < table->model()->rowCount(); ++row) {
                    if (table->model()->index(row, 0).data().toString().contains(
                            QStringLiteral("sak-inline-probe"))) {
                        return true;
                    }
                }
                return false;
            }(),
            "search results did not land in the listing");
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        QVERIFY(settings.value(QStringLiteral("SearchHistory"))
                    .toStringList()
                    .contains(QStringLiteral("sak-inline-probe")));
        settings.endGroup();
    }

    void filesCommunityIconRegistryMapsBundledAssets() {
        const QVector<sak::FileExplorerCommandId> mappedCommands = bundledIconMappedCommands();

        for (const auto command : mappedCommands) {
            verifyBundledIconForCommand(command);
        }

        verifyNamedIconDescriptors();
        verifyAllDescriptorIconsRenderVisiblePixels();
        // The bundled icon registry is a fixed compile-time set: 8 file-action + 5 view-layout +
        // 5 view-layout-28 + 8 panel/status + 22 fluent glyphs = 48 descriptors. The old
        // `>= mappedCommands.size()` compared it to the unrelated 16-entry command map, so dropping
        // a whole descriptor group (e.g. the 22 fluent glyphs, leaving 26) stayed green. Pin the
        // exact count so any added/removed descriptor group is caught.
        QCOMPARE(sak::FileExplorerIconRegistry::descriptors().size(), static_cast<qsizetype>(48));
    }

    void explorerIconsAndShellFollowTheApplicationPalette() {
        // M11/M12 lane: the shell is styled through palette() references and the
        // bundled SVGs carry a FIXED dark fill that PaletteTintedIconEngine recolors
        // at paint time. verifyAllDescriptorIconsRenderVisiblePixels only ever ran
        // under the ambient light palette and only asked whether SOME pixel was
        // opaque -- so an engine that ignored the palette entirely, leaving dark ink
        // invisible on the dark theme, passed it. Compare the ink the engine actually
        // chose under each palette.
        ApplicationPaletteGuard guard;
        const auto descriptors = sak::FileExplorerIconRegistry::descriptors();
        QVERIFY(!descriptors.isEmpty());
        IconSheetLayout layout;
        layout.rows = static_cast<int>(descriptors.size());
        QImage sheet = renderIconSheetFrame(descriptors, layout);

        QHash<QString, double> light_ink;
        QApplication::setPalette(guard.original);
        for (const auto& descriptor : descriptors) {
            const QIcon icon = sak::FileExplorerIconRegistry::iconForKey(descriptor.key);
            const double ink = iconInkLuminance(icon.pixmap(24, 24));
            QVERIFY2(ink >= 0.0, qPrintable(descriptor.key));
            light_ink.insert(descriptor.key, ink);
        }
        paintIconSheetColumn(&sheet, descriptors, layout, layout.lightX());

        QApplication::setPalette(darkTestPalette());
        for (const auto& descriptor : descriptors) {
            const QIcon icon = sak::FileExplorerIconRegistry::iconForKey(descriptor.key);
            const double ink = iconInkLuminance(icon.pixmap(24, 24));
            QVERIFY2(ink >= 0.0, qPrintable(descriptor.key));
            // The dark theme's foreground is light, so the ink must get LIGHTER. A
            // generous margin: the claim is "the tint tracked the palette", not a
            // particular shade. Equal values mean the engine ignored the palette.
            QVERIFY2(ink > light_ink.value(descriptor.key) + 32.0,
                     qPrintable(QStringLiteral("%1: light ink %2, dark ink %3")
                                    .arg(descriptor.key)
                                    .arg(light_ink.value(descriptor.key))
                                    .arg(ink)));
        }
        paintIconSheetColumn(&sheet, descriptors, layout, layout.darkX());
        captureBaselineImage(sheet, QStringLiteral("icon-comparison"));

        // The shell resolves through the same palette. Compare what the widgets
        // actually PAINT, not the QPalette they carry: Qt propagates the palette to
        // every child on its own, so reading table->palette() would stay green
        // against a style sheet that hardcoded its colors and rendered the light
        // theme's dark-on-light in dark mode.
        const double dark_ground = renderShellGroundLuminance(QStringLiteral("desktop-dark"));
        QApplication::setPalette(guard.original);
        const double light_ground = renderShellGroundLuminance(QStringLiteral("desktop-light"));
        QVERIFY2(light_ground - dark_ground > 64.0,
                 qPrintable(QStringLiteral("shell ground: light %1, dark %2")
                                .arg(light_ground)
                                .arg(dark_ground)));
    }

    // Build the explorer under the CURRENT application palette, capture it under
    // @p capture_name, and return the mean luminance of its item-view region.
    double renderShellGroundLuminance(const QString& capture_name) {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        if (!QTest::qWaitForWindowExposed(&panel)) {
            return -1.0;
        }
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        if (table == nullptr) {
            return -1.0;
        }
        captureBaseline(&panel, capture_name);
        const QImage rendered =
            table->viewport()->grab().toImage().convertToFormat(QImage::Format_ARGB32);
        if (rendered.isNull() || rendered.width() == 0 || rendered.height() == 0) {
            return -1.0;
        }
        double total = 0.0;
        for (int y = 0; y < rendered.height(); ++y) {
            for (int x = 0; x < rendered.width(); ++x) {
                const QColor color = rendered.pixelColor(x, y);
                total += (0.299 * color.red()) + (0.587 * color.green()) + (0.114 * color.blue());
            }
        }
        return total / static_cast<double>(rendered.width() * rendered.height());
    }

    // The owner (2026-11-19): the explorer draws no status row, pane status line, count or "Ready"
    // label of its own; they are in the main window's status bar (sak::PanelChrome).
    void explorerDrawsNoStatusRowOfItsOwn() {
        DeterministicExplorerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(table);
        const int row = firstTargetRow(targetList);
        QVERIFY2(row >= 0, "Injected temporary local target row is missing.");
        targetList->setCurrentRow(row);
        QVERIFY(waitForListingQuiescence(table));

        for (const QString& name : {QStringLiteral("fileExplorerStatusRow"),
                                    QStringLiteral("fileExplorerStatusLabel"),
                                    QStringLiteral("fileExplorerItemsCountLabel"),
                                    QStringLiteral("fileExplorerSelectionCountLabel"),
                                    QStringLiteral("fileExplorerSummaryLabel")}) {
            QVERIFY2(panel.findChild<QWidget*>(name) == nullptr, qPrintable(name));
        }
        static const QRegularExpression kCountOrIdle(
            QStringLiteral(R"(^(\d[\d,]*\s+(items?|selected)\b|(Ready|Idle)\.?$))"),
            QRegularExpression::CaseInsensitiveOption);
        for (const QLabel* label : panel.findChildren<QLabel*>()) {
            QVERIFY2(!label->isVisibleTo(&panel) || !kCountOrIdle.match(label->text()).hasMatch(),
                     qPrintable(label->objectName() + QStringLiteral(": ") + label->text()));
        }
        // In their place the pane's status is the status bar's primary, never "Ready".
        QTRY_VERIFY(!chromePrimary(panel).isEmpty());
        QVERIFY2(!chromePrimary(panel).contains(QStringLiteral("Ready")),
                 qPrintable(chromePrimary(panel)));
    }

    // A folder holding "sub/inner.txt" and "top.txt", listed in the explorer's only pane.
    static bool openStatusFixture(DeterministicExplorerPanel& panel, const QDir& root) {
        if (!root.mkpath(QStringLiteral("sub"))) {
            return false;
        }
        for (const QString& relative :
             {QStringLiteral("top.txt"), QStringLiteral("sub/inner.txt")}) {
            QFile file(root.filePath(relative));
            if (!file.open(QIODevice::WriteOnly) || file.write("status fixture") <= 0) {
                return false;
            }
        }
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        if (targetList == nullptr || pathEdit == nullptr || table == nullptr) {
            return false;
        }
        return selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0 &&
               navigateAndFindRow(pathEdit, table, root.path(), QStringLiteral("top.txt")) >= 0 &&
               waitForListingQuiescence(table);
    }

    // The status bar's primary is the pane's target, provider and access, and its "items"
    // secondary is the folder's count, following each navigation.
    void statusBarItemsCountFollowsNavigation() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        DeterministicExplorerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QVERIFY(openStatusFixture(panel, root));

        QTRY_COMPARE(chromeSecondary(panel, QStringLiteral("items")), QStringLiteral("2 items"));
        QTRY_VERIFY2(chromePrimary(panel).startsWith(QStringLiteral("Test local target | ")),
                     qPrintable(chromePrimary(panel)));
        QVERIFY2(chromePrimary(panel).endsWith(QStringLiteral("read and write")),
                 qPrintable(chromePrimary(panel)));

        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(navigateAndFindRow(pathEdit,
                                   table,
                                   root.filePath(QStringLiteral("sub")),
                                   QStringLiteral("inner.txt")) >= 0);
        QTRY_COMPARE(chromeSecondary(panel, QStringLiteral("items")), QStringLiteral("1 item"));
    }

    // The "selected" secondary carries the selection's count and size, and goes when nothing is
    // selected (Files hides its selection readout).
    void statusBarSelectionItemFollowsSelection() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        DeterministicExplorerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QVERIFY(openStatusFixture(panel, root));
        QTRY_VERIFY(chromeSecondary(panel, QStringLiteral("selected")).isEmpty());

        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(selectRowStable(table, QStringLiteral("top.txt")));
        const QString size = sak::FileExplorerItemModel::sizeText(
            static_cast<uint64_t>(QFileInfo(root.filePath(QStringLiteral("top.txt"))).size()));
        QTRY_VERIFY2(chromeSecondary(panel, QStringLiteral("selected"))
                         .startsWith(QStringLiteral("1 item selected")),
                     qPrintable(chromeSecondary(panel, QStringLiteral("selected"))));
        QVERIFY2(chromeSecondary(panel, QStringLiteral("selected")).contains(size),
                 qPrintable(chromeSecondary(panel, QStringLiteral("selected")) +
                            QStringLiteral(" / ") + size));

        table->selectionModel()->clearSelection();
        QTRY_VERIFY2(chromeSecondary(panel, QStringLiteral("selected")).isEmpty(),
                     qPrintable(chromeSecondary(panel, QStringLiteral("selected"))));
        QCOMPARE(chromeSecondary(panel, QStringLiteral("items")), QStringLiteral("2 items"));
    }

    void commandBarIconsAndLabelsAreConsistent() {
        // M11 polish lane: the command bar follows Files ToolbarSections -- labeled
        // flyout groups (New, View) and icon-only item commands. "Consistent" is
        // testable: every control carries a registry icon, a tooltip and an
        // accessible name; the icon-only ones carry NO text; and every icon-only
        // glyph in the row renders at the SAME size, which is what stops the row
        // from looking ragged.
        sak::FileManagementExplorerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        const QStringList icon_only{QStringLiteral("fileExplorerCutButton"),
                                    QStringLiteral("fileExplorerCopyButton"),
                                    QStringLiteral("fileExplorerPasteButton"),
                                    QStringLiteral("fileExplorerRenameButton"),
                                    QStringLiteral("fileExplorerDeleteButton"),
                                    QStringLiteral("fileExplorerPropertiesButton"),
                                    QStringLiteral("fileExplorerDetailsToggleButton"),
                                    QStringLiteral("fileExplorerSelectionButton"),
                                    QStringLiteral("fileExplorerSortButton")};
        const QStringList labelled{QStringLiteral("fileExplorerNewButton"),
                                   QStringLiteral("fileExplorerViewButton")};

        QSize shared_icon_size;
        for (const QString& name : icon_only) {
            auto* button = panel.findChild<QAbstractButton*>(name);
            QVERIFY2(button != nullptr, qPrintable(name));
            QVERIFY2(!button->icon().isNull(), qPrintable(name));
            QVERIFY2(button->text().isEmpty(),
                     qPrintable(name + QStringLiteral(": ") + button->text()));
            QVERIFY2(!button->toolTip().trimmed().isEmpty(), qPrintable(name));
            QVERIFY2(!button->accessibleName().trimmed().isEmpty(), qPrintable(name));
            // A control with no text must not fall back to a stock/blank glyph.
            QVERIFY2(hasVisiblePixel(button->icon().pixmap(button->iconSize())), qPrintable(name));
            if (!shared_icon_size.isValid()) {
                shared_icon_size = button->iconSize();
            }
            QVERIFY2(button->iconSize() == shared_icon_size,
                     qPrintable(QStringLiteral("%1 renders %2x%3, the rest %4x%5")
                                    .arg(name)
                                    .arg(button->iconSize().width())
                                    .arg(button->iconSize().height())
                                    .arg(shared_icon_size.width())
                                    .arg(shared_icon_size.height())));
        }
        for (const QString& name : labelled) {
            auto* button = panel.findChild<QToolButton*>(name);
            QVERIFY2(button != nullptr, qPrintable(name));
            QVERIFY2(!button->icon().isNull(), qPrintable(name));
            QVERIFY2(!button->text().trimmed().isEmpty(), qPrintable(name));
            QCOMPARE(button->toolButtonStyle(), Qt::ToolButtonTextBesideIcon);
            QVERIFY2(!button->toolTip().trimmed().isEmpty(), qPrintable(name));
            QVERIFY2(!button->accessibleName().trimmed().isEmpty(), qPrintable(name));
            QVERIFY2(button->iconSize() == shared_icon_size,
                     qPrintable(QStringLiteral("%1 renders %2x%3, the icon-only row %4x%5")
                                    .arg(name)
                                    .arg(button->iconSize().width())
                                    .arg(button->iconSize().height())
                                    .arg(shared_icon_size.width())
                                    .arg(shared_icon_size.height())));
        }
    }

    // The selection flyout was 31 px tall beside 28 px item commands: the style-sheet style adds
    // 3 px to a tool button's contents. Every button in the command bar with no text (an icon, or
    // an icon and a menu chevron) is the UI standard's compact button, kUiButtonSizeInline tall
    // and at least as wide, under the real theme in both themes.
    void commandBarIconOnlyButtonsAreCompact() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            sak::FileManagementExplorerPanel panel;
            panel.resize(1920, 800);  // wide enough that no command overflows into More
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* bar = child<QWidget>(&panel, "fileExplorerCommandBar");
            QVERIFY(bar);
            QStringList checked;
            QStringList wrong;
            for (QAbstractButton* button : bar->findChildren<QAbstractButton*>()) {
                if (!button->isVisible() || !button->text().isEmpty()) {
                    continue;
                }
                checked << button->objectName();
                if (button->height() != sak::ui::kUiButtonSizeInline ||
                    button->width() < sak::ui::kUiButtonSizeInline) {
                    wrong << QStringLiteral("%1 is %2x%3")
                                 .arg(button->objectName())
                                 .arg(button->width())
                                 .arg(button->height());
                }
            }
            const QString which = themeName(mode);
            QVERIFY2(checked.contains(QStringLiteral("fileExplorerSelectionButton")) &&
                         checked.contains(QStringLiteral("fileExplorerSortButton")) &&
                         checked.contains(QStringLiteral("fileExplorerCutButton")),
                     qPrintable(which + QStringLiteral(": checked ") +
                                checked.join(QStringLiteral(", "))));
            QVERIFY2(
                wrong.isEmpty(),
                qPrintable(
                    which +
                    QStringLiteral(" theme, not %1 px tall: ").arg(sak::ui::kUiButtonSizeInline) +
                    wrong.join(QStringLiteral(", "))));
        }
    }

    // The selection flyout's chevron met the sort icon: Qt's size hint counts no chevron for an
    // instant-popup menu, so the flyout's icon and chevron ran into its edges. Under the real
    // theme in both themes, every two buttons of the command row are at least the row's spacing
    // apart; a flyout is its label with the chrome inset at each end, its ink inside that inset;
    // and a button with only an icon is the compact square with its icon whole in the middle.
    // UI standard s15 (lane L14b's ruling, 2026-11-20): the command bar's buttons of every height
    // (text buttons, 28 px flyouts and icon-only squares) sit on one vertical center line, both
    // themes, at full width and with the row overflowing into More.
    void commandBarButtonsShareOneCentreLine() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            sak::FileManagementExplorerPanel panel;
            for (const int width : {1280, 760}) {
                panel.resize(width, 760);
                panel.show();
                QVERIFY(QTest::qWaitForWindowExposed(&panel));
                QApplication::processEvents();
                auto* bar = child<QWidget>(&panel, "fileExplorerCommandBar");
                QVERIFY(bar);
                QStringList off;
                int reference = -1;
                QString reference_name;
                for (const QAbstractButton* button :
                     bar->findChildren<QAbstractButton*>(QString(), Qt::FindDirectChildrenOnly)) {
                    if (!button->isVisible()) {
                        continue;
                    }
                    // Twice the center, so an odd height's half pixel is not rounded away.
                    const int centre2 = (2 * button->geometry().top()) + button->height();
                    if (reference < 0) {
                        reference = centre2;
                        reference_name = button->objectName();
                    } else if (std::abs(centre2 - reference) > 2) {
                        off << QStringLiteral("%1 (center %2) vs %3 (center %4)")
                                   .arg(button->objectName())
                                   .arg(centre2 / 2.0)
                                   .arg(reference_name)
                                   .arg(reference / 2.0);
                    }
                }
                QVERIFY2(off.isEmpty(),
                         qPrintable(
                             QStringLiteral("%1 theme, %2 px: ").arg(themeName(mode)).arg(width) +
                             off.join(QStringLiteral("; "))));
            }
        }
    }

    void commandBarButtonsKeepTheirPaddingAndSpacing() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            sak::FileManagementExplorerPanel panel;
            panel.resize(1920, 800);  // wide enough that no command overflows into More
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* bar = child<QWidget>(&panel, "fileExplorerCommandBar");
            QVERIFY(bar);
            const QString which = themeName(mode);
            const QList<QAbstractButton*> row = commandRowButtons(*bar);
            QStringList wrong;
            QStringList flyouts;
            for (qsizetype index = 0; index < row.size(); ++index) {
                QAbstractButton* button = row.at(index);
                if (index > 0) {
                    const QAbstractButton* before = row.at(index - 1);
                    const int gap = button->geometry().left() - before->geometry().right() - 1;
                    if (gap < sak::ui::kSpacingMedium) {
                        wrong << QStringLiteral("%1 and %2 %3 px apart")
                                     .arg(before->objectName(), button->objectName())
                                     .arg(gap);
                    }
                }
                if (!button->text().isEmpty()) {
                    continue;
                }
                if (sak::ui::buttonLabelKind(button) == sak::ui::ButtonLabelKind::IconAndChevron) {
                    flyouts << button->objectName();
                }
                wrong << commandButtonPaddingProblems(*button);
            }
            QVERIFY2(flyouts.contains(QStringLiteral("fileExplorerSelectionButton")) &&
                         flyouts.contains(QStringLiteral("fileExplorerSortButton")),
                     qPrintable(which + QStringLiteral(": flyouts ") +
                                flyouts.join(QStringLiteral(", "))));
            QVERIFY2(wrong.isEmpty(),
                     qPrintable(which + QStringLiteral(" theme: ") +
                                wrong.join(QStringLiteral("; "))));
        }
    }

    // The command bar was wider than its pane in a 1028 px window with the details pane open, so
    // Qt squeezed "+ New" past its left edge and ran the New and View chevrons into their text.
    // UI standard s15: commands that do not fit leave the row from its end for a "More" menu
    // button, and no button is narrower than its size hint. Under the real theme in both themes:
    // wide, every command is in the row and More is hidden; at every width down to the bar's
    // minimum, the row's buttons keep their size hints and gaps inside the bar and More holds
    // exactly the hidden commands; and a command chosen in More does what its button does.
    void commandBarOverflowsIntoMoreWhenNarrow() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            resetExplorerPanelSettings();
            DeterministicExplorerPanel panel;
            panel.resize(1600, 900);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* bar = panel.findChild<sak::FileExplorerCommandBar*>();
            QVERIFY(bar);
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            verifyCommandBarWholeRow(*bar, which);
            if (QTest::currentTestFailed()) {
                return;
            }

            const int full = bar->sizeHint().width();
            const int narrowest = bar->minimumSizeHint().width();
            QVERIFY2(narrowest < full, qPrintable(which + QString::number(narrowest)));
            QStringList wrong;
            for (int width = full; width > narrowest; width -= kCommandBarSweepStepPx) {
                QVERIFY2(setCommandBarWidth(*bar, width),
                         qPrintable(which + QString::number(width)));
                wrong << commandBarOverflowProblems(*bar);
            }
            QVERIFY(setCommandBarWidth(*bar, narrowest));
            wrong << commandBarOverflowProblems(*bar);
            QVERIFY2(wrong.isEmpty(), qPrintable(which + wrong.join(QStringLiteral("; "))));

            // A pixel short of the whole row, the overflow engages, from the row's end.
            QVERIFY(setCommandBarWidth(*bar, full - 1));
            QVERIFY2(bar->detailsToggleButton()->isHidden() && !bar->moreButton()->isHidden(),
                     qPrintable(which + QStringLiteral("no overflow a pixel short")));

            // Growing again, commands come back from More to the row, never leave it, until
            // everything fits and More hides.
            verifyCommandsReturnAsTheBarGrows(*bar, which);
            if (QTest::currentTestFailed()) {
                return;
            }

            // At the narrowest only New and More are left.
            QVERIFY(setCommandBarWidth(*bar, narrowest));
            verifyMoreEntriesActAsTheirButtons(panel, *bar, which);
            if (QTest::currentTestFailed()) {
                return;
            }
        }
    }

    // The owner's shot: in the 1x main window, 1028 px wide, with the details pane open, the
    // command bar was wider than its pane and squeezed "+ New" and the View chevron. The explorer
    // sits as it does in the app (the main window's document-mode tab widget, File Management,
    // its File Explorer sub-tab). Under the real theme in both themes, there and in the narrowest
    // main window: no button squeezed, gaps kept, every command in the row or in More and in its
    // order; then widening the window brings every command back to the row and hides More.
    void commandBarFitsTheExplorerInTheShotMainWindow() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            resetExplorerPanelSettings();
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            sak::WholeTabsTabWidget window;  // MainWindow::setupUi's central widget
            auto* explorer = showExplorerInMainWindow(window, kShotMainWindowWidthPx);
            QVERIFY(explorer);
            auto* bar = explorer->findChild<sak::FileExplorerCommandBar*>();
            auto* details = explorer->findChild<sak::FileExplorerDetailsPane*>();
            QVERIFY(bar);
            QVERIFY(details);

            QStringList wrong;
            for (const int width : {kShotMainWindowWidthPx, sak::kMainWindowMinW}) {
                QVERIFY(resizeMainWindow(window, width));
                if (width == kShotMainWindowWidthPx) {
                    QVERIFY2(details->isVisible(),
                             qPrintable(which + QStringLiteral("the details pane is closed at ") +
                                        QString::number(explorer->width())));
                }
                const QString at = QStringLiteral("window %1 px: ").arg(width);
                for (const QString& problem : commandBarOverflowProblems(*bar)) {
                    wrong << at + problem;
                }
            }
            QVERIFY2(wrong.isEmpty(), qPrintable(which + wrong.join(QStringLiteral("; "))));

            window.resize(kWideMainWindowWidthPx, sak::kMainWindowInitH);
            QTRY_VERIFY2(bar->moreButton()->isHidden(),
                         qPrintable(which + QStringLiteral("More still shown, hiding ") +
                                    hiddenCommandNames(*bar).join(QStringLiteral(", "))));
            QVERIFY2(hiddenCommandNames(*bar).isEmpty(), qPrintable(which));
            QVERIFY2(commandBarOverflowProblems(*bar).isEmpty(),
                     qPrintable(which +
                                commandBarOverflowProblems(*bar).join(QStringLiteral("; "))));
        }
    }

    // Once the command bar could overflow into More, the owner's shot (the 1x main window,
    // 1028 px wide, details pane open) had the file list at about 160 px: QSplitter gave the
    // sidebar its size hint and the details pane its maximum. The file list is the main area.
    // Under the real theme in both themes: each side pane starts at its minimum and the center
    // takes the rest; and once the user has dragged a handle, resizing the window keeps their
    // sizes.
    void shellStartsTheSidePanesAtTheirMinimumsInTheShotMainWindow() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            resetExplorerPanelSettings();
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            sak::WholeTabsTabWidget window;  // MainWindow::setupUi's central widget
            auto* explorer = showExplorerInMainWindow(window, kShotMainWindowWidthPx);
            QVERIFY2(explorer, qPrintable(which));
            const ExplorerShell shell = explorerShell(*explorer);
            QVERIFY2(shell.complete(), qPrintable(which));
            QVERIFY(resizeMainWindow(window, kShotMainWindowWidthPx));
            QTRY_VERIFY2(shell.sidebar->isVisible() && shell.details->isVisible(),
                         qPrintable(which + QStringLiteral("a side pane is closed at %1 px")
                                                .arg(explorer->width())));
            QTRY_VERIFY2(std::abs(shell.sidebar->width() - sak::kFileExplorerSidebarMinW) <=
                                 kShellSizeTolerancePx &&
                             std::abs(shell.details->width() - sak::kFileExplorerDetailsPaneMinW) <=
                                 kShellSizeTolerancePx,
                         qPrintable(which + shellSizesText(*shell.splitter)));
            QVERIFY2(std::abs(shell.centre->width() - centreRestPx(shell)) <= kShellSizeTolerancePx,
                     qPrintable(which +
                                QStringLiteral("the center is not the rest (%1 px): ")
                                    .arg(centreRestPx(shell)) +
                                shellSizesText(*shell.splitter)));

            verifyShellKeepsTheUsersSizes(window, shell, which);
            if (QTest::currentTestFailed()) {
                return;
            }
        }
    }

    // Owner (2026-11-21, lane L14b's role table): the navigation buttons (sidebar toggle, back,
    // forward, up, refresh) are a dense row of compact buttons, UI standard s1's kSpacingSmall
    // apart; they were 4 px apart. Under the real theme in both themes, every two neighbors are
    // exactly that far apart.
    // The icon-only padding (kExplorerIconOnlyButtonPaddingPx) is worked out for a kUiIconSmall
    // icon, so the shared sizing gives every button it sizes that icon size: a larger one would
    // be clipped inside the 28 px square.
    void explorerIconOnlySizingUsesTheSmallIcon() {
        QWidget container;
        auto* button = new QToolButton(&container);
        button->setIcon(sak::FileExplorerIconRegistry::iconForKey(QStringLiteral("plus")));
        button->setIconSize(QSize(sak::ui::kUiIconSmall * 2, sak::ui::kUiIconSmall * 2));
        sak::ui::sizeExplorerIconOnlyButtons(&container);
        QCOMPARE(button->iconSize(), QSize(sak::ui::kUiIconSmall, sak::ui::kUiIconSmall));
        QCOMPARE(button->size(), QSize(sak::ui::kUiButtonSizeInline, sak::ui::kUiButtonSizeInline));
    }

    void omnibarNavigationButtonsAreSmallSpacingApart() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            DeterministicExplorerPanel panel;
            panel.resize(1600, 800);  // wide enough that the omnibar is not in its narrow mode
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            auto* omnibar = panel.findChild<sak::FileExplorerOmnibar*>();
            QVERIFY2(omnibar, qPrintable(which));
            const QList<const QPushButton*> row{omnibar->sidebarToggleButton(),
                                                omnibar->backButton(),
                                                omnibar->forwardButton(),
                                                omnibar->upButton(),
                                                omnibar->refreshButton()};
            QStringList wrong;
            for (qsizetype index = 0; index < row.size(); ++index) {
                const QPushButton* button = row.at(index);
                QVERIFY2(button != nullptr && button->isVisible(),
                         qPrintable(
                             which +
                             QStringLiteral("navigation button %1 is not shown").arg(index)));
                if (index == 0) {
                    continue;
                }
                const QPushButton* before = row.at(index - 1);
                const int gap = button->geometry().left() - before->geometry().right() - 1;
                if (gap != sak::ui::kSpacingSmall) {
                    wrong << QStringLiteral("%1 and %2 %3 px apart")
                                 .arg(before->objectName(), button->objectName())
                                 .arg(gap);
                }
            }
            QVERIFY2(wrong.isEmpty(),
                     qPrintable(which + QStringLiteral("not %1 px: ").arg(sak::ui::kSpacingSmall) +
                                wrong.join(QStringLiteral("; "))));
        }
    }

    // Owner (2026-11-22, lane L14b's gate): the search, command palette and status-center
    // buttons at the address row's end are a dense row of compact buttons too, kSpacingSmall
    // apart; they were the address bar's 4 px apart. Under the real theme in both themes, every
    // two neighbors are exactly that far apart.
    void omnibarSearchClusterButtonsAreSmallSpacingApart() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            DeterministicExplorerPanel panel;
            panel.resize(1600, 800);  // wide enough that the omnibar is not in its narrow mode
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            auto* omnibar = panel.findChild<sak::FileExplorerOmnibar*>();
            QVERIFY2(omnibar, qPrintable(which));
            const QStringList wrong = denseButtonGapProblems(
                {omnibar->searchButton(), omnibar->commandButton(), omnibar->statusCenterButton()},
                Qt::Horizontal);
            QVERIFY2(wrong.isEmpty(),
                     qPrintable(which + QStringLiteral("address row cluster: ") +
                                wrong.join(QStringLiteral("; "))));
        }
    }

    // Owner (2026-11-22, lane L14b's gate): the sidebar footer's buttons are a dense row of
    // compact buttons, and in the compact rail a column of them, kSpacingSmall apart; they were
    // kSpacingTight. Under the real theme in both themes: out of the rail Scan Disks and Add
    // Raw/Image are exactly that far apart (the settings button sits at the row's far end), and
    // in the rail every two neighbors down the column are.
    void sidebarFooterButtonsAreSmallSpacingApart() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            resetExplorerPanelSettings();
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            DeterministicExplorerPanel panel;
            panel.resize(1280, 760);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            auto* sidebar = panel.findChild<sak::FileExplorerSidebar*>();
            QVERIFY2(sidebar != nullptr && sidebar->isVisible(), qPrintable(which));

            const QList<const QWidget*> row{sidebar->scanDisksButton(), sidebar->addManualButton()};
            QTRY_VERIFY2(
                denseButtonGapProblems(row, Qt::Horizontal).isEmpty(),
                qPrintable(which + QStringLiteral("footer row: ") +
                           denseButtonGapProblems(row, Qt::Horizontal).join(QStringLiteral("; "))));

            sidebar->setCompact(true);
            const QList<const QWidget*> column{sidebar->scanDisksButton(),
                                               sidebar->addManualButton(),
                                               sidebar->settingsButton()};
            // The footer's new height reaches the sidebar's layout through posted layout requests.
            QTRY_VERIFY2(
                compactRailFooterProblems(*sidebar).isEmpty() &&
                    denseButtonGapProblems(column, Qt::Vertical).isEmpty(),
                qPrintable(
                    which + QStringLiteral("compact rail column: ") +
                    denseButtonGapProblems(column, Qt::Vertical).join(QStringLiteral("; "))));
            sidebar->setCompact(false);
        }
    }

    // Owner (2026-11-21): truncation is a finding app-wide, and the sidebar footer's "Scan Disks"
    // and "Add Raw/Image" were cut short at the sidebar's minimum width. Under the real theme in
    // both themes, with the sidebar at kFileExplorerSidebarMinW in the shot main window (and again
    // at scale 1.5 as test_file_management_explorer_panel_footer_scaled): each footer button shows
    // its whole label or is icon-only with its full name in its tooltip and accessible name, none
    // is clipped, and an icon-only one is exactly kUiButtonSizeInline square with its icon whole
    // in the middle (sidebarFooterProblems).
    void sidebarFooterButtonsAreWholeAtTheSidebarMinimum() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            resetExplorerPanelSettings();
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            sak::WholeTabsTabWidget window;  // MainWindow::setupUi's central widget
            auto* explorer = showExplorerInMainWindow(window, kShotMainWindowWidthPx);
            QVERIFY2(explorer, qPrintable(which));
            const ExplorerShell shell = explorerShell(*explorer);
            QVERIFY2(shell.complete(), qPrintable(which));
            QVERIFY(resizeMainWindow(window, kShotMainWindowWidthPx));
            QTRY_VERIFY2(shell.sidebar->isVisible() &&
                             std::abs(shell.sidebar->width() - sak::kFileExplorerSidebarMinW) <=
                                 kShellSizeTolerancePx,
                         qPrintable(which + shellSizesText(*shell.splitter)));
            const QStringList wrong = sidebarFooterProblems(*shell.sidebar);
            QVERIFY2(wrong.isEmpty(),
                     qPrintable(which +
                                QStringLiteral("sidebar %1 px: ").arg(shell.sidebar->width()) +
                                wrong.join(QStringLiteral("; "))));
        }
    }

    // The 56 px compact rail clipped the sidebar footer's three 28 px buttons, side by side in a
    // row wider than the rail (owner: truncation is a finding app-wide). Under the real theme in
    // both themes: in the rail each footer button is 28 x 28, inside the rail, centered and one per
    // row; out of the rail they are one row again.
    void sidebarFooterStacksInTheCompactRail() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            resetExplorerPanelSettings();
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            DeterministicExplorerPanel panel;
            panel.resize(1280, 760);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* sidebar = panel.findChild<sak::FileExplorerSidebar*>();
            QVERIFY2(sidebar != nullptr && sidebar->isVisible(), qPrintable(which));

            sidebar->setCompact(true);
            QTRY_VERIFY2(sidebar->width() == sidebar->maximumWidth(),
                         qPrintable(which + QStringLiteral("the rail is %1 px, not %2")
                                                .arg(sidebar->width())
                                                .arg(sidebar->maximumWidth())));
            // The footer's new height reaches the sidebar's layout through posted layout requests.
            QTRY_VERIFY2(compactRailFooterProblems(*sidebar).isEmpty(),
                         qPrintable(
                             which + QStringLiteral("compact rail: ") +
                             compactRailFooterProblems(*sidebar).join(QStringLiteral("; "))));

            sidebar->setCompact(false);
            QTRY_VERIFY2(sidebar->width() >= sidebar->minimumWidth() &&
                             footerRowProblems(*sidebar).isEmpty(),
                         qPrintable(which + QStringLiteral("expanded: ") +
                                    footerRowProblems(*sidebar).join(QStringLiteral("; "))));
        }
    }

    // Owner (2026-11-21, lane L14b's icon-button report): an icon-only button is the compact
    // kUiButtonSizeInline square, or the kUiFieldHeight square on a single-line field's row, with
    // a tooltip and an accessible name. The address row's buttons, beside the path and search
    // fields, were Files' 36 x 32; the settings button, in the sidebar footer (no field on its
    // row), was 40 x 28. Under the real theme in both themes (and again at scale 1.5 as
    // test_file_management_explorer_panel_footer_scaled): each address-row button, the narrow
    // mode's "..." among them, is exactly kUiFieldHeight square, the settings button exactly
    // kUiButtonSizeInline square, each named and with its icon whole and centered within 1 px
    // (iconOnlyButtonProblems). The "..." still opens its menu, now without a chevron.
    void explorerIconButtonsAreSquareForTheirRow() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            resetExplorerPanelSettings();
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            DeterministicExplorerPanel panel;
            panel.resize(1600, 800);  // wide enough that the omnibar is not in its narrow mode
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            auto* omnibar = panel.findChild<sak::FileExplorerOmnibar*>();
            auto* sidebar = panel.findChild<sak::FileExplorerSidebar*>();
            QVERIFY2(omnibar != nullptr && sidebar != nullptr, qPrintable(which));
            const auto check = [&which](QAbstractButton* button, const int side) {
                QStringList wrong;
                if (button == nullptr || !button->isVisible()) {
                    return QStringList{which + QStringLiteral("a button is not shown")};
                }
                if (button->toolTip().trimmed().isEmpty() ||
                    button->accessibleName().trimmed().isEmpty()) {
                    wrong << QStringLiteral("%1 has no tooltip or accessible name")
                                 .arg(button->objectName());
                }
                return wrong << iconOnlyButtonProblems(*button, side);
            };
            QStringList wrong;
            const QList<QAbstractButton*> address_row{
                omnibar->sidebarToggleButton(),
                omnibar->backButton(),
                omnibar->forwardButton(),
                omnibar->upButton(),
                omnibar->refreshButton(),
                omnibar->searchButton(),
                omnibar->commandButton(),
                child<QPushButton>(&panel, "fileExplorerStatusCenterButton")};
            for (QAbstractButton* button : address_row) {
                wrong << check(button, sak::ui::kUiFieldHeight);
            }
            wrong << check(sidebar->settingsButton(), sak::ui::kUiButtonSizeInline);

            omnibar->setNarrowMode(true);
            QCoreApplication::sendPostedEvents(nullptr, QEvent::LayoutRequest);
            auto* overflow = child<QPushButton>(&panel, "fileExplorerNavOverflowButton");
            QVERIFY2(overflow != nullptr, qPrintable(which));
            QTRY_VERIFY2(overflow->isVisible(), qPrintable(which));
            wrong << check(overflow, sak::ui::kUiFieldHeight);
            QVERIFY2(wrong.isEmpty(), qPrintable(which + wrong.join(QStringLiteral("; "))));

            auto* overflow_menu = overflow->findChild<QMenu*>();
            QVERIFY2(overflow_menu != nullptr, qPrintable(which));
            overflow->click();
            QTRY_VERIFY2(overflow_menu->isVisible(),
                         qPrintable(which + QStringLiteral("the \"...\" opened no menu")));
            overflow_menu->hide();
            omnibar->setNarrowMode(false);
        }
    }

    // Below the sidebar's collapse breakpoint the side panes close, and a center still narrower
    // than the command bar's row overflows into More as in a narrow pane (the default sizing must
    // not stop it). The main window is made as wide as the row plus what sits around the
    // explorer, so the explorer is the row's width and its center, inside its margins, narrower.
    void commandBarOverflowsBelowTheSidebarBreakpointInTheMainWindow() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            resetExplorerPanelSettings();
            const QString which = themeName(mode) + QStringLiteral(" theme: ");
            sak::WholeTabsTabWidget window;  // MainWindow::setupUi's central widget
            auto* explorer = showExplorerInMainWindow(window, kShotMainWindowWidthPx);
            QVERIFY2(explorer, qPrintable(which));
            const ExplorerShell shell = explorerShell(*explorer);
            QVERIFY2(shell.complete(), qPrintable(which));
            QVERIFY(resizeMainWindow(window, kShotMainWindowWidthPx));
            const int row = shell.bar->sizeHint().width();
            const int around_explorer = window.width() - explorer->width();
            QVERIFY(resizeMainWindow(window, row + around_explorer));
            QTRY_VERIFY2(
                !shell.sidebar->isVisible() && !shell.details->isVisible(),
                qPrintable(which +
                           QStringLiteral("a side pane is open at %1 px").arg(explorer->width())));
            QTRY_VERIFY2(shell.centre->width() < row,
                         qPrintable(which + QStringLiteral("the center is %1 px, the row %2")
                                                .arg(shell.centre->width())
                                                .arg(row)));
            QTRY_VERIFY2(
                !shell.bar->moreButton()->isHidden(),
                qPrintable(
                    which +
                    QStringLiteral("no overflow at %1 px of %2").arg(shell.bar->width()).arg(row)));
            QVERIFY2(commandBarOverflowProblems(*shell.bar).isEmpty(),
                     qPrintable(which +
                                commandBarOverflowProblems(*shell.bar).join(QStringLiteral("; "))));
        }
    }

    void layoutPickerExposesFunctionalViewModesWithoutMilestoneText() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(view);
        QVERIFY(view->menu());

        QStringList actionTexts;
        const auto actions = view->menu()->actions();
        for (const auto* action : actions) {
            if (!action->isSeparator()) {
                actionTexts.append(action->text());
            }
        }

        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("Details")));
        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("List")));
        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("Grid")));
        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("Cards")));
        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("Columns")));
        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("Adaptive")));
        for (int index = 0; index < 6; ++index) {
            QVERIFY(actions.at(index)->isCheckable());
            QVERIFY(!actions.at(index)->icon().isNull());
        }
        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("Hidden Items")));
        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("File Extensions")));
        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("Dual Pane")));
        QVERIFY(containsTextStartingWith(actionTexts, QStringLiteral("Open in New Tab")));
        for (const QString& text : actionTexts) {
            QVERIFY(!text.contains(QStringLiteral("tracked"), Qt::CaseInsensitive));
            QVERIFY(!text.contains(QStringLiteral("M6"), Qt::CaseInsensitive));
            QVERIFY(!text.contains(QStringLiteral("M8"), Qt::CaseInsensitive));
        }

        const auto* listAction = actions.at(1);
        QVERIFY(listAction->isEnabled());
        QVERIFY(listAction->isCheckable());
        QVERIFY(view->menu()->findChild<QSlider*>(QStringLiteral("fileExplorerItemSizeSlider")));
    }

    void layoutPickerRemainsUsableAtNarrowWidth() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(680, 640);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(view);
        QVERIFY(view->menu());
        // UI standard s15: at this width View may have moved into the command bar's More menu;
        // the layout picker stays usable as long as its menu is reachable there.
        if (!view->isVisible()) {
            auto* bar = panel.findChild<sak::FileExplorerCommandBar*>();
            QVERIFY(bar != nullptr && bar->moreButton()->isVisible());
            bar->moreButton()->menu()->aboutToShow();
            bool reachable = false;
            for (const QAction* entry : bar->moreButton()->menu()->actions()) {
                reachable = reachable || entry->menu() == view->menu();
            }
            QVERIFY2(reachable, "the View menu is neither on the row nor in More");
        }
        QVERIFY(actionStartingWith(view->menu(), QStringLiteral("Details")));
        QVERIFY(actionStartingWith(view->menu(), QStringLiteral("List")));
        QVERIFY(actionStartingWith(view->menu(), QStringLiteral("Grid")));
        QVERIFY(actionStartingWith(view->menu(), QStringLiteral("Cards")));
        QVERIFY(actionStartingWith(view->menu(), QStringLiteral("Columns")));
        QVERIFY(actionStartingWith(view->menu(), QStringLiteral("Adaptive")));
        auto* slider =
            view->menu()->findChild<QSlider*>(QStringLiteral("fileExplorerItemSizeSlider"));
        QVERIFY(slider);
        QVERIFY(slider->minimum() < slider->maximum());
    }

    void viewModesSwitchAndPersistExplorerSettings() {
        DeterministicExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* pane = panel.findChild<sak::FileExplorerPane*>();
        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* list = child<QListView>(&panel, "fileExplorerListView");
        auto* grid = child<QListView>(&panel, "fileExplorerGridView");
        auto* cards = child<QListView>(&panel, "fileExplorerCardsView");
        auto* columns = child<QListView>(&panel, "fileExplorerColumnsView");
        auto* columnsPreview = child<QListView>(&panel, "fileExplorerColumnsPreviewView");
        QVERIFY(pane);
        QVERIFY(view);
        QVERIFY(view->menu());
        QVERIFY(table);
        QVERIFY(list);
        QVERIFY(grid);
        QVERIFY(cards);
        QVERIFY(columns);
        QVERIFY(columnsPreview);
        // Their item check boxes mirror the selection: a selected row keeps the accent band.
        QVERIFY(followsSelection(table) && followsSelection(list) && followsSelection(columns));

        auto* listAction = actionStartingWith(view->menu(), QStringLiteral("List"));
        QVERIFY2(listAction && listAction->isEnabled(),
                 "Injected temporary local target did not enable List view.");

        QVERIFY(waitForListingQuiescence(table));

        if (table->model() && table->model()->rowCount() > 0) {
            table->selectRow(0);
            QCOMPARE(pane->sharedSelectionModel()->selectedRows().size(), 1);
            listAction = actionStartingWith(view->menu(), QStringLiteral("List"));
            QVERIFY(listAction);
            QVERIFY(listAction->isEnabled());
        }

        switchThroughViewModesAndVerifyVisibility(
            pane,
            view,
            listAction,
            ViewModeWidgets{table, list, grid, cards, columns, columnsPreview});
        verifyPersistedAdaptiveViewMode();

        // The pane is in Adaptive mode here, which shares the Grid size kind,
        // so the slider spans the Files GridViewSizeKind range 1..12.
        auto* slider =
            view->menu()->findChild<QSlider*>(QStringLiteral("fileExplorerItemSizeSlider"));
        QVERIFY(slider);
        QCOMPARE(slider->minimum(), 1);
        QCOMPARE(slider->maximum(), 12);
        slider->setValue(12);
        QApplication::processEvents();
        QCOMPARE(pane->layoutSizes().grid, 12);

        auto* extensions = actionStartingWith(view->menu(), QStringLiteral("File Extensions"));
        QVERIFY(extensions);
        QVERIFY(extensions->isChecked());
        extensions->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(pane->showFileExtensions(), false);

        verifyRestoredPaneMatchesPersistedSettings();
    }

    // Review 3 (F23): "Path: D:\SAK-Samples\Keys\BitLocker_Keys_20261106_18" was cut at the pane's
    // edge behind a horizontal scroll bar. A label wraps only at a space, and a path has none. The
    // sections wrap anywhere a line must break, and the text a technician copies is the path as
    // it is, with nothing inserted.
    // Review 4 (Y20): Compare Panes said "Size differs (0):" with nothing after it.
    void comparePanesListsOnlyWhatDiffers() {
        const QString some = sak::FileManagementExplorerPanel::comparePanesSummary(
            {QStringLiteral("a.txt")}, {}, {QStringLiteral("b.txt"), QStringLiteral("c.txt")});
        QCOMPARE(some,
                 QStringLiteral("Only in this pane (1): a.txt\nSize differs (2): b.txt, c.txt"));
        const QString none = sak::FileManagementExplorerPanel::comparePanesSummary({}, {}, {});
        QVERIFY2(!none.contains(QStringLiteral("(0)")), qPrintable(none));
        QCOMPARE(none, QStringLiteral("Both panes hold the same names, with the same sizes."));
    }

    void detailsLinesWrapAnywhereAndCopyUnchanged() {
        sak::FileExplorerDetailsPane pane;
        pane.setStyleSheet(sak::ui::fileExplorerShellStyleSheetText());
        constexpr int kPaneWidth = 280;
        constexpr int kPaneHeight = 900;
        pane.resize(kPaneWidth, kPaneHeight);
        pane.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pane));
        const QString path = QStringLiteral(
            "Path: D:\\SAK-Samples\\Keys\\BitLocker_Keys_20261106_181849_539_0\\"
            "BitLocker_Recovery_Keys_For_Every_Volume_On_This_Machine.txt");
        const QString text = QStringLiteral("Target: DATA (D:)\nFile system: NTFS\n") + path +
                             QStringLiteral("\nAccess: read and write");
        sak::FileExplorerDetailsText* section = pane.propertiesText();
        QVERIFY(section != nullptr);
        section->setDetailsText(text);
        auto* scroller = child<QScrollArea>(&pane, "fileExplorerInfoPaneDetailsScroll");
        QVERIFY(scroller != nullptr);
        QTRY_VERIFY(section->viewport()->width() > 0);
        QApplication::processEvents();

        // Nothing reaches past the pane: no horizontal scrolling, and every line fits the section.
        QCOMPARE(scroller->horizontalScrollBar()->maximum(), 0);
        QVERIFY2(section->width() <= scroller->viewport()->width(),
                 qPrintable(QStringLiteral("%1 > %2")
                                .arg(section->width())
                                .arg(scroller->viewport()->width())));
        QVERIFY2(section->document()->idealWidth() <= section->viewport()->width(),
                 qPrintable(QStringLiteral("%1 > %2")
                                .arg(section->document()->idealWidth())
                                .arg(section->viewport()->width())));
        // The path, which has no space after "Path:", broke into several lines.
        const QTextBlock path_block = section->document()->findBlockByNumber(2);
        // Shown with break chances after each backslash (review 4, Y28); the text is the path.
        QCOMPARE(sak::withoutPathBreaks(path_block.text()), path);
        QVERIFY2(path_block.layout()->lineCount() > 2,
                 qPrintable(QString::number(path_block.layout()->lineCount())));
        // The section is as tall as its text: it never scrolls inside itself.
        QCOMPARE(section->verticalScrollBar()->maximum(), 0);
        // Review 4 (Y28): "C:\SAK-" and "Samples\Docs" read as two names. A line of the path
        // ends after a backslash or inside a long name, never at a hyphen.
        for (int line = 0; line + 1 < path_block.layout()->lineCount(); ++line) {
            const QTextLine shown = path_block.layout()->lineAt(line);
            const QString piece =
                sak::withoutPathBreaks(path_block.text().mid(shown.textStart(), shown.textLength()))
                    .trimmed();
            QVERIFY2(!piece.endsWith(QLatin1Char('-')), qPrintable(piece));
        }
        // What is copied, and what the section says it holds, is what was given.
        QCOMPARE(section->detailsText(), text);
        section->selectAll();
        section->copy();
        QCOMPARE(QGuiApplication::clipboard()->text(), text);
    }

    // Review 5 (Z5): a selected row's file icon was drawn in the white HighlightedText on the light
    // theme's pale selection (#d4e4fd), 1.18:1, gone. Selected, a file, folder or image icon keeps
    // the text color, as its row's text does, in both themes.
    void aSelectedRowsIconKeepsTheTextColour() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            const QColor text = QApplication::palette().color(QPalette::WindowText);
            for (const char* key : {"file", "folder", "image-file"}) {
                const QImage selected =
                    sak::FileExplorerIconRegistry::iconForKey(QString::fromLatin1(key))
                        .pixmap(QSize(16, 16), QIcon::Selected)
                        .toImage()
                        .convertToFormat(QImage::Format_ARGB32);
                int inked = 0;
                for (int y = 0; y < selected.height(); ++y) {
                    for (int x = 0; x < selected.width(); ++x) {
                        const QRgb pixel = selected.pixel(x, y);
                        if (qAlpha(pixel) < 200) {
                            continue;  // An edge's color is rounded through its alpha.
                        }
                        ++inked;
                        const int off = std::abs(qRed(pixel) - text.red()) +
                                        std::abs(qGreen(pixel) - text.green()) +
                                        std::abs(qBlue(pixel) - text.blue());
                        QVERIFY2(off <= 6,
                                 qPrintable(QStringLiteral("%1 selected drawn %2, text is %3")
                                                .arg(QLatin1String(key),
                                                     QColor(pixel).name(),
                                                     text.name())));
                    }
                }
                QVERIFY2(inked > 0, key);
            }
        }
    }

    // Review 4 (Y5): the Details lines started 7 px in from the pane's edge, their headings 11 px
    // and the preview's text 19 px. Every line of text in the pane starts at one inset.
    void theInfoPaneTextSharesOneInset() {
        sak::FileExplorerDetailsPane pane;
        pane.setStyleSheet(sak::ui::fileExplorerShellStyleSheetText());
        pane.resize(280, 900);
        pane.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pane));
        pane.propertiesText()->setDetailsText(QStringLiteral("Target: DATA (D:)"));
        pane.previewText()->setPlainText(QStringLiteral("No file selected."));
        QCoreApplication::processEvents();
        const QImage shot = pane.grab().toImage();
        // The first column of ink in @p widget's rectangle, read on the pane.
        const auto first_ink = [&pane, &shot](const QWidget* widget) {
            const QRect area(widget->mapTo(&pane, QPoint(0, 0)), widget->size());
            const QColor ground = shot.pixelColor(area.right() - 2, area.top() + 2);
            for (int x = area.left(); x < area.right() - 4; ++x) {
                for (int y = area.top(); y < area.bottom(); ++y) {
                    if (std::abs(shot.pixelColor(x, y).lightness() - ground.lightness()) > 60) {
                        return x;
                    }
                }
            }
            return -1;
        };
        QLabel* heading = nullptr;
        for (auto* label : pane.findChildren<QLabel*>()) {
            if (label->property("infoPaneSectionHeader").toBool() && heading == nullptr) {
                heading = label;
            }
        }
        QVERIFY(heading != nullptr);
        const int heading_x = first_ink(heading);
        const int line_x = first_ink(pane.propertiesText()->viewport());
        const int preview_x = first_ink(pane.previewText()->viewport());
        QVERIFY(heading_x >= 0 && line_x >= 0 && preview_x >= 0);
        const int spread = std::max({heading_x, line_x, preview_x}) -
                           std::min({heading_x, line_x, preview_x});
        QVERIFY2(spread <= 2,
                 qPrintable(QStringLiteral("heading at x=%1, Details line at x=%2, preview at x=%3")
                                .arg(heading_x)
                                .arg(line_x)
                                .arg(preview_x)));
    }

    // Round 6's heap corruption (0xc0000374, about 1 loaded run in 30): the List action was
    // destroyed inside its own QAction::trigger(). A selection change rebuilt the View menu
    // synchronously, and the rebuild cleared the menu, deleting every action and the size slider.
    // Here the selection changes while the List action's triggered() is still being delivered, as
    // a late listing or the other pane did in those runs.
    void viewMenuActionsSurviveARefreshDuringTheirOwnTrigger() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        for (const QString& name : {QStringLiteral("a.txt"), QStringLiteral("b.txt")}) {
            QFile file(QDir(dir.path()).filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("x") == 1);
        }
        DeterministicExplorerPanel panel(localTargets(dir.path()));
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(view && view->menu() && table);
        QTRY_COMPARE(table->model()->rowCount(), 2);
        table->selectRow(0);

        QPointer<QAction> list = actionStartingWith(view->menu(), QStringLiteral("List"));
        QPointer<QSlider> slider =
            view->menu()->findChild<QSlider*>(QStringLiteral("fileExplorerItemSizeSlider"));
        QVERIFY(list && slider);
        bool refreshed_mid_trigger = false;
        connect(list, &QAction::triggered, table, [table, &refreshed_mid_trigger]() {
            table->selectRow(1);  // the panel's selection handler refreshes the View menu here
            refreshed_mid_trigger = true;
        });
        list->trigger();
        QVERIFY(refreshed_mid_trigger);
        QVERIFY2(!list.isNull(), "the List action was deleted during its own trigger");
        QVERIFY2(!slider.isNull(), "the item size slider was deleted by a View menu refresh");
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QVERIFY(!list.isNull());
        QVERIFY(list->isChecked());

        // Every refresh used to leave an empty QActionGroup behind in the menu.
        for (int row : {0, 1, 0, 1}) {
            table->selectRow(row);
        }
        QCOMPARE(view->menu()->findChildren<QActionGroup*>().size(), static_cast<qsizetype>(1));
        QCOMPARE(view->menu()->findChildren<QSlider*>().size(), static_cast<qsizetype>(1));
    }

    // Each opening of the Sort flyout rebuilt it and kept the previous "Group by" submenu alive
    // (clear() does not delete a submenu), so the flyout's children grew with every opening.
    void sortFlyoutKeepsOneGroupBySubmenu() {
        DeterministicExplorerPanel panel;
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* sortButton = child<QToolButton>(&panel, "fileExplorerSortButton");
        QVERIFY(sortButton && sortButton->menu());
        for (int opening = 0; opening < 3; ++opening) {
            sortButton->menu()->popup(QPoint(10, 10));
            QApplication::processEvents();
            sortButton->menu()->hide();
            QApplication::processEvents();
        }
        QCOMPARE(sortButton->menu()
                     ->findChildren<QMenu*>(QStringLiteral("fileExplorerGroupBySubmenu"))
                     .size(),
                 static_cast<qsizetype>(1));
    }

    // Review 3 (S7/DN8): the file list selected in its own shade, #b2cffb light and #214278 dark,
    // where every other view uses the theme's selection color. Review 5 (Z4) made the dark
    // theme's selection blue, apart from the table header's shade.
    void theFileListSelectsInTheThemesColour() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            const QString sheet = sak::ui::fileExplorerShellStyleSheetText();
            const QString rule = QStringLiteral("QListView::item:selected { background: %1;")
                                     .arg(sak::ui::itemSelectionColor());
            QVERIFY2(sheet.contains(rule), qPrintable(rule));
        }
        sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Dark);
        QCOMPARE(sak::ui::itemSelectionColor(), QString::fromLatin1(sak::ui::kColorDarkSelection));
    }

    // Review 3 (X16): Advanced Search's metadata showed raw ISO dates ("2026-11-06T18:02:11").
    void searchMetadataDatesReadAsTheListsDo() {
        const QDateTime time(QDate(2026, 11, 6), QTime(18, 2, 11));
        QCOMPARE(sak::AdvancedSearchPanel::metadataTimeText(time),
                 time.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")));
        QVERIFY(!sak::AdvancedSearchPanel::metadataTimeText(time).contains(QLatin1Char('T')));
        QVERIFY(sak::AdvancedSearchPanel::metadataTimeText(QDateTime()).isEmpty());
    }

    // Review 3 (X6): the preview caption said "242 bytes" where the list says "242 B".
    void previewCaptionCountsBytesAsTheListDoes() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            QFile file(QDir(dir.path()).filePath(QStringLiteral("notes.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(QByteArray(242, 'a')), 242);
        }
        DeterministicExplorerPanel panel(localTargets(dir.path()));
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(table != nullptr);
        QTRY_COMPARE(table->model()->rowCount(), 1);
        QVERIFY(waitForListingQuiescence(table));
        QVERIFY(selectRowStable(table, QStringLiteral("notes")));
        auto* caption = panel.findChild<QLabel*>(QStringLiteral("fileExplorerPreviewCaption"));
        QVERIFY(caption != nullptr);
        QTRY_VERIFY_WITH_TIMEOUT(caption->text().contains(QStringLiteral("notes")), 5000);
        QVERIFY2(caption->text().contains(QStringLiteral("242 B")) &&
                     !caption->text().contains(QStringLiteral("bytes")),
                 qPrintable(caption->text()));
        QVERIFY(caption->contentsMargins().left() > 0);
    }

    void zoomStepsSizeKindsAndCyclesLayoutRing() {
        DeterministicExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* pane = panel.findChild<sak::FileExplorerPane*>();
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(pane);
        QVERIFY(table);
        QVERIFY(targetList);
        QVERIFY2(firstTargetRow(targetList) >= 0,
                 "Injected temporary local target row is missing.");
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();

        // Files LayoutSizeKindHelper: Details Small (kind 2) is a 36px row.
        QTest::keyClick(table, Qt::Key_1, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_COMPARE(pane->viewMode(), sak::FileExplorerViewMode::Details);
        QCOMPARE(pane->layoutSizes().details, 2);
        QCOMPARE(table->verticalHeader()->defaultSectionSize(), 36);
        const int gridKindBefore = pane->layoutSizes().grid;

        // In-bounds zoom-out steps the kind: Small -> Compact (28px row).
        QTest::keyClick(table, Qt::Key_Minus, Qt::ControlModifier);
        QTRY_COMPARE(pane->layoutSizes().details, 1);
        QCOMPARE(table->verticalHeader()->defaultSectionSize(), 28);

        // Files LayoutCycler: zoom-out below Details Compact wraps backward
        // to Columns at its maximum kind.
        QTest::keyClick(table, Qt::Key_Minus, Qt::ControlModifier);
        QTRY_COMPARE(pane->viewMode(), sak::FileExplorerViewMode::Columns);
        QCOMPARE(pane->layoutSizes().columns, 5);

        // Zoom-in past Columns ExtraLarge wraps forward to Details at its
        // minimum kind; the Details kind set above is overwritten.
        QTest::keyClick(table, Qt::Key_Equal, Qt::ControlModifier);
        QTRY_COMPARE(pane->viewMode(), sak::FileExplorerViewMode::Details);
        QCOMPARE(pane->layoutSizes().details, 1);

        // Ctrl+mouse-wheel up zooms in one kind (BaseLayoutViewModel wheel).
        QWheelEvent wheelUp(QPointF(10, 10),
                            table->viewport()->mapToGlobal(QPoint(10, 10)),
                            QPoint(),
                            QPoint(0, 120),
                            Qt::NoButton,
                            Qt::ControlModifier,
                            Qt::NoScrollPhase,
                            false);
        QApplication::sendEvent(table->viewport(), &wheelUp);
        QTRY_COMPARE(pane->layoutSizes().details, 2);

        // Each layout keeps an independent kind: the Grid kind is untouched
        // by Details/Columns zooming.
        QCOMPARE(pane->layoutSizes().grid, gridKindBefore);
    }

    void groupByMenuGroupsRowsWithHeadersAndPersists() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto writeBytes = [](const QString& path, const int size) {
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly)) {
                return false;
            }
            return file.write(QByteArray(size, 'x')) == size;
        };
        QVERIFY(writeBytes(dir.filePath(QStringLiteral("alpha.txt")), 10));
        QVERIFY(writeBytes(dir.filePath(QStringLiteral("beta.bin")), 42));
        QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("stuff")));

        DeterministicExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* pane = panel.findChild<sak::FileExplorerPane*>();
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(pane);
        QVERIFY(table);
        QVERIFY(pathEdit);
        QVERIFY(targetList);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("alpha")) >= 0);

        // Group by Size from the sort flyout (the Files toolbar grouping
        // surface): sections become Folders and Tiny with header rows.
        triggerGroupActionInSortFlyout(panel, QStringLiteral("Size"));

        // 3 items plus 2 injected section headers.
        QTRY_COMPARE(table->model()->rowCount(), 5);
        QCOMPARE(pane->groupProxyModel()->headerRows(), (QVector<int>{0, 2}));
        QCOMPARE(table->model()->index(0, 0).data().toString(), QStringLiteral("Folders"));
        QVERIFY(table->model()->index(2, 0).data().toString().startsWith(QStringLiteral("Tiny")));
        // Details header rows span the full column set (Files full-width
        // group headers).
        QCOMPARE(table->columnSpan(0, 0), table->model()->columnCount());
        QVERIFY(!pane->hasViewEntry(0));
        QVERIFY(pane->hasViewEntry(1));
        QCOMPARE(pane->entryAtViewRow(1).name, QStringLiteral("stuff"));

        verifyGroupedSelectionPersistenceAndReset(panel, pane, table);
    }

    void triggerGroupActionInSortFlyout(sak::FileManagementExplorerPanel& panel,
                                        const QString& prefix) {
        auto* sortButton = child<QToolButton>(&panel, "fileExplorerSortButton");
        QVERIFY(sortButton);
        QVERIFY(sortButton->menu());
        sortButton->menu()->popup(QPoint(10, 10));
        QApplication::processEvents();
        auto* groupMenu =
            sortButton->menu()->findChild<QMenu*>(QStringLiteral("fileExplorerGroupBySubmenu"));
        QVERIFY(groupMenu);
        QAction* action = actionStartingWith(groupMenu, prefix);
        QVERIFY(action);
        action->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        sortButton->menu()->hide();
        QApplication::processEvents();
    }

    void verifyGroupedSelectionPersistenceAndReset(sak::FileManagementExplorerPanel& panel,
                                                   const sak::FileExplorerPane* pane,
                                                   QTableView* table) {
        // Select-all collects only real items, never the header rows.
        table->selectAll();
        QApplication::processEvents();
        int real_rows = 0;
        const QModelIndexList selected = pane->sharedSelectionModel()->selectedRows();
        for (const QModelIndex& index : selected) {
            if (pane->hasViewEntry(index.row())) {
                ++real_rows;
            }
        }
        QCOMPARE(real_rows, 3);

        // The grouping preference persists per-location under the Files
        // setting name.
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.beginGroup(QStringLiteral("View"));
        bool found = false;
        const QStringList groups = settings.childGroups();
        for (const QString& group : groups) {
            settings.beginGroup(group);
            if (settings.value(QStringLiteral("GroupOption")).toString() ==
                QStringLiteral("size")) {
                found = true;
            }
            settings.endGroup();
        }
        QVERIFY(found);

        // None restores the flat listing.
        triggerGroupActionInSortFlyout(panel, QStringLiteral("None"));
        QTRY_COMPARE(table->model()->rowCount(), 3);
        QVERIFY(pane->groupProxyModel()->headerRows().isEmpty());
    }

    void undoRedoRevertsRenameAndSameTargetMove() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        {
            QFile file(root.filePath(QStringLiteral("undo_src.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("undo payload") > 0);
        }
        QVERIFY(root.mkdir(QStringLiteral("pocket")));

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("undo_src")) >= 0);

        // Rename through the inline editor, then Ctrl+Z / Ctrl+Y walk the
        // journal (Files UndoAction/RedoAction over the Rename inverse).
        QVERIFY(selectRowStable(table, QStringLiteral("undo_src")));
        QTest::keyClick(&panel, Qt::Key_F2);
        auto* editor = table->findChild<QLineEdit*>(QStringLiteral("fileExplorerRenameEditor"));
        QVERIFY(editor);
        QTRY_COMPARE(editor->selectedText(), QStringLiteral("undo_src"));
        QTest::keyClicks(editor, QStringLiteral("renamed"));
        QTest::keyClick(editor, Qt::Key_Return);
        QTRY_VERIFY(QFile::exists(root.filePath(QStringLiteral("renamed.txt"))));
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("undo_src.txt"))));

        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QTest::keyClick(table, Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(root.filePath(QStringLiteral("undo_src.txt"))));
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("renamed.txt"))));
        QTest::keyClick(table, Qt::Key_Y, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(root.filePath(QStringLiteral("renamed.txt"))));

        verifyUndoRedoOfSameTargetMove(panel, table, root);
    }

    void verifyUndoRedoOfSameTargetMove(sak::FileManagementExplorerPanel& panel,
                                        QTableView* table,
                                        const QDir& root) {
        // Cut + paste-into-selection moves into the subfolder; Ctrl+Z moves
        // it back through the same-target rename inverse, Ctrl+Y replays it.
        QTRY_VERIFY(selectRowStable(table, QStringLiteral("renamed")));
        QTest::keyClick(table, Qt::Key_X, Qt::ControlModifier);
        QVERIFY(selectRowStable(table, QStringLiteral("pocket")));
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        const QString moved = root.filePath(QStringLiteral("pocket/renamed.txt"));
        QTRY_VERIFY(QFile::exists(moved));
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("renamed.txt"))));
        // The move ran on the transfer worker; its completion records the
        // undo history, so wait for the worker to settle before Ctrl+Z.
        QTRY_COMPARE(panel.statusCenterModel()->inProgressCount(), 0);

        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QTest::keyClick(table, Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(root.filePath(QStringLiteral("renamed.txt"))));
        QVERIFY(!QFile::exists(moved));
        QTest::keyClick(table, Qt::Key_Y, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(moved));
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("renamed.txt"))));
    }

    void undoDeletesCopiesAndCreatedFoldersWithConfirmation() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        {
            QFile file(root.filePath(QStringLiteral("seed.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("copy payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("seed")) >= 0);
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();

        // Same-folder copy-paste duplicates; undoing the copy deletes the
        // duplicate after the Files forced-confirmation dialog, and redo
        // copies it again from the original source.
        QVERIFY(selectRowStable(table, QStringLiteral("seed")));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier);
        const QString copy_path = root.filePath(QStringLiteral("seed (2).txt"));
        QTRY_VERIFY(QFile::exists(copy_path));
        // The copy ran on the transfer worker; wait for its completion (which
        // records the undo history) before Ctrl+Z.
        QTRY_COMPARE(panel.statusCenterModel()->inProgressCount(), 0);

        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QString question_text;
        armAutoAcceptQuestion(&question_text);
        QTest::keyClick(table, Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(!QFile::exists(copy_path));
        // Both undo headers contain "delete", so the create wording -- a different count
        // noun and a second scope note -- passed the fragment unchanged.
        verifyUndoConfirmation(question_text,
                               QStringLiteral("Undoing this copy will delete 1 copied item:"),
                               QStringLiteral("These will be moved to the Recycle Bin."));
        // The dismissed confirmation cleared focus; the focus-scoped Ctrl+Y
        // shortcut needs it back.
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QTest::keyClick(table, Qt::Key_Y, Qt::ControlModifier);
        QTRY_VERIFY(QFile::exists(copy_path));

        verifyUndoRedoOfNewFolder(panel, table, root);
    }

    void verifyUndoRedoOfNewFolder(sak::FileManagementExplorerPanel& panel,
                                   QTableView* table,
                                   const QDir& root) {
        // Ctrl+Shift+N creates "New Folder" (the input dialog auto-accepts
        // its default text); Ctrl+Z deletes the created folder after the
        // confirmation, Ctrl+Y recreates it through the bridge.
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QString input_label;
        armAutoAcceptInputDialog(&input_label);
        QTest::keyClick(table, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        const QString folder_path = root.filePath(QStringLiteral("New Folder"));
        QTRY_VERIFY(QFileInfo(folder_path).isDir());

        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QString question_text;
        armAutoAcceptQuestion(&question_text);
        QTest::keyClick(table, Qt::Key_Z, Qt::ControlModifier);
        QTRY_VERIFY(!QFileInfo::exists(folder_path));
        // Ctrl+Shift+N journals a directory, so the scope must carry the second note; the
        // fragment could not see it go missing.
        verifyUndoConfirmation(
            question_text,
            QStringLiteral("Undoing this create will delete 1 item:"),
            QStringLiteral("These will be moved to the Recycle Bin.<br/>Any folder is removed "
                           "together with its entire contents."));
        // Re-focus after the dismissed confirmation before the redo shortcut.
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QTest::keyClick(table, Qt::Key_Y, Qt::ControlModifier);
        QTRY_VERIFY(QFileInfo(folder_path).isDir());
    }

    void checkboxSettingTogglesSelectionAndFlattenMovesDescendants() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkpath(QStringLiteral("flatten_me/sub/deep")));
        const auto writeText = [](const QString& path) {
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly)) {
                return false;
            }
            return file.write("flatten payload") > 0;
        };
        QVERIFY(writeText(root.filePath(QStringLiteral("flatten_me/top.txt"))));
        QVERIFY(writeText(root.filePath(QStringLiteral("flatten_me/sub/inner.txt"))));
        QVERIFY(writeText(root.filePath(QStringLiteral("flatten_me/sub/deep/leaf.txt"))));
        {
            // Files ShowFlattenOptions (experimental, default off): opt in.
            sak::PortableSettings settings;
            settings.beginGroup(QStringLiteral("FileManagementExplorer"));
            settings.setValue(QStringLiteral("ShowFlattenOptions"), true);
            settings.endGroup();
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* pane = panel.findChild<sak::FileExplorerPane*>();
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(pane);
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("flatten_me")) >= 0);

        // Checkboxes default ON (Files ShowCheckboxesWhenSelectingItems):
        // checking a row selects it, unchecking clears it.
        QAbstractItemModel* view_model = table->model();
        QVERIFY(view_model->flags(view_model->index(0, 0)).testFlag(Qt::ItemIsUserCheckable));
        QVERIFY(view_model->setData(view_model->index(0, 0), Qt::Checked, Qt::CheckStateRole));
        QTRY_VERIFY(pane->sharedSelectionModel()->isRowSelected(0, QModelIndex()));
        QCOMPARE(view_model->index(0, 0).data(Qt::CheckStateRole).value<Qt::CheckState>(),
                 Qt::Checked);
        QVERIFY(view_model->setData(view_model->index(0, 0), Qt::Unchecked, Qt::CheckStateRole));
        QTRY_VERIFY(!pane->sharedSelectionModel()->isRowSelected(0, QModelIndex()));

        // The View-menu toggle turns the boxes off.
        auto* view_button = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(view_button);
        QVERIFY(view_button->menu());
        QAction* checkboxes = actionStartingWith(view_button->menu(),
                                                 QStringLiteral("Item Check Boxes"));
        QVERIFY(checkboxes);
        QVERIFY(checkboxes->isChecked());
        checkboxes->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QVERIFY(!view_model->flags(view_model->index(0, 0)).testFlag(Qt::ItemIsUserCheckable));

        verifyFlattenFolderMovesDescendants(panel, table, root);
    }

    void verifyFlattenFolderMovesDescendants(sak::FileManagementExplorerPanel& panel,
                                             QTableView* table,
                                             const QDir& root) {
        // Flatten folder (Files FlattenFolderAction): descendants move up
        // into the selected folder, emptied subfolders are removed.
        QVERIFY(selectRowStable(table, QStringLiteral("flatten_me")));
        QString question_text;
        armAutoAcceptQuestion(&question_text);
        QVERIFY(QMetaObject::invokeMethod(&panel, "flattenSelectedFolder", Qt::DirectConnection));
        QTRY_VERIFY(QFile::exists(root.filePath(QStringLiteral("flatten_me/inner.txt"))));
        QVERIFY(QFile::exists(root.filePath(QStringLiteral("flatten_me/leaf.txt"))));
        QVERIFY(QFile::exists(root.filePath(QStringLiteral("flatten_me/top.txt"))));
        QTRY_VERIFY(!QFileInfo::exists(root.filePath(QStringLiteral("flatten_me/sub"))));
        QVERIFY2(question_text.contains(QStringLiteral("Flatten"), Qt::CaseInsensitive),
                 qPrintable(question_text));
    }

    void cardsAndColumnsDelegatesRenderFilesCells() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("folder_row")));
        {
            QFile file(QDir(dir.path()).filePath(QStringLiteral("card_row.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("card payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* cards = child<QListView>(&panel, "fileExplorerCardsView");
        auto* columns = child<QListView>(&panel, "fileExplorerColumnsView");
        auto* preview = child<QListView>(&panel, "fileExplorerColumnsPreviewView");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY(cards);
        QVERIFY(columns);
        QVERIFY(preview);

        // Files CardsBrowserTemplate delegate on Cards; the columns blades
        // carry the folder-chevron variant (preview blade included).
        QVERIFY(qobject_cast<sak::FileExplorerCardDelegate*>(cards->itemDelegate()));
        auto* columns_delegate =
            qobject_cast<sak::FileExplorerNameDelegate*>(columns->itemDelegate());
        QVERIFY(columns_delegate);
        QVERIFY(columns_delegate->folderChevronEnabled());
        auto* preview_delegate =
            qobject_cast<sak::FileExplorerNameDelegate*>(preview->itemDelegate());
        QVERIFY(preview_delegate);
        QVERIFY(preview_delegate->folderChevronEnabled());
        // Grid/List keep the plain rename delegate (no chevron, no card).
        auto* grid = child<QListView>(&panel, "fileExplorerGridView");
        QVERIFY(grid);
        auto* grid_delegate = qobject_cast<sak::FileExplorerNameDelegate*>(grid->itemDelegate());
        QVERIFY(grid_delegate);
        QVERIFY(!grid_delegate->folderChevronEnabled());
        QVERIFY(!qobject_cast<sak::FileExplorerCardDelegate*>(grid->itemDelegate()));

        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("card_row")) >= 0);

        // Paint smoke offscreen: both custom paints execute over real rows.
        auto* view_button = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(view_button);
        QVERIFY(view_button->menu());
        QAction* cards_action = actionStartingWith(view_button->menu(), QStringLiteral("Cards"));
        QVERIFY(cards_action);
        cards_action->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QTRY_VERIFY(cards->isVisible());
        QVERIFY(!cards->grab().isNull());
        QAction* columns_action = actionStartingWith(view_button->menu(),
                                                     QStringLiteral("Columns"));
        QVERIFY(columns_action);
        columns_action->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QTRY_VERIFY(columns->isVisible());
        QVERIFY(!columns->grab().isNull());
    }

    void settingsDialogPersistsAndAppliesExplorerToggles() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* pane = panel.findChild<sak::FileExplorerPane*>();
        auto* gear = child<QPushButton>(&panel, "fileExplorerSettingsButton");
        auto* filterHeader = child<QWidget>(&panel, "fileExplorerFilterHeader");
        QVERIFY(pane);
        QVERIFY(gear);
        QVERIFY(filterHeader);
        QVERIFY(pane->itemModel()->checkboxesVisible());  // Files default ON
        QVERIFY(!filterHeader->isVisible());              // Files default OFF

        // Drive the dialog: uncheck the selection checkboxes, enable the
        // filter header and the flatten opt-in, then accept.
        // Not a zero timer: the press queues what it does, and a zero timer would run first.
        bool dialog_seen = false;
        QString dialog_title;
        QTimer::singleShot(1, [&dialog_seen, &dialog_title]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog || dialog->objectName() != QStringLiteral("fileExplorerSettingsDialog")) {
                return;
            }
            dialog_seen = true;
            dialog_title = dialog->windowTitle();
            dialog->findChild<QCheckBox*>(QStringLiteral("fileExplorerSettingsCheckboxes"))
                ->setChecked(false);
            dialog->findChild<QCheckBox*>(QStringLiteral("fileExplorerSettingsFilterHeader"))
                ->setChecked(true);
            dialog->findChild<QCheckBox*>(QStringLiteral("fileExplorerSettingsFlatten"))
                ->setChecked(true);
            dialog->accept();
        });
        gear->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QVERIFY(dialog_seen);
        QCOMPARE(dialog_title, QStringLiteral("File Explorer Settings"));

        // Applied live and persisted under the Files setting names.
        QTRY_VERIFY(!pane->itemModel()->checkboxesVisible());
        QTRY_VERIFY(filterHeader->isVisible());
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        QVERIFY(!settings.value(QStringLiteral("ShowCheckboxesWhenSelectingItems"), true).toBool());
        QVERIFY(settings.value(QStringLiteral("ShowFilterHeader"), false).toBool());
        QVERIFY(settings.value(QStringLiteral("ShowFlattenOptions"), false).toBool());
        QVERIFY(settings.value(QStringLiteral("DoubleClickToGoUp"), true).toBool());
        settings.endGroup();
    }

    void aPathInAnotherTargetSelectsThatTarget() {
        const QVector<sak::FileManagementTarget> mounted{
            localTarget(deterministicLocalRoot().path(), QStringLiteral("Primary test target")),
            localTarget(deterministicSecondLocalRoot().path(),
                        QStringLiteral("Secondary test target"))};
        QVERIFY(QDir(deterministicSecondLocalRoot().path()).mkpath(QStringLiteral("inside")));
        DeterministicExplorerPanel panel(mounted);
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(targetList && pathEdit);
        QVERIFY(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0);
        QVERIFY(
            !targetList->currentItem()->text().contains(QStringLiteral("Secondary test target")));

        // Typed into the address bar: a folder under the other target's root.
        pathEdit->setText(
            QDir(deterministicSecondLocalRoot().path()).filePath(QStringLiteral("inside")));
        QTest::keyClick(pathEdit, Qt::Key_Return);
        QTRY_VERIFY_WITH_TIMEOUT(targetList->currentItem() != nullptr &&
                                     targetList->currentItem()->text().contains(
                                         QStringLiteral("Secondary test target")),
                                 5000);
        QVERIFY(comparablePath(pathEdit->text()).endsWith(QStringLiteral("/inside")));
    }

    // Review 2 (N6): a search that ended with no matches sent (0, 0), the busy indicator, so the
    // status bar's bar kept running beside the search's message. Every end says "done".
    void aFinishedSearchLeavesNoBusyBar() {
        sak::AdvancedSearchPanel panel;
        QSignalSpy progress(&panel, &sak::AdvancedSearchPanel::progressUpdate);
        for (const bool complete : {true, false}) {
            QVERIFY(QMetaObject::invokeMethod(&panel,
                                              "onSearchFinished",
                                              Qt::DirectConnection,
                                              Q_ARG(int, 0),
                                              Q_ARG(int, 0),
                                              Q_ARG(bool, complete)));
            QVERIFY(!progress.isEmpty());
            const int current = progress.last().at(0).toInt();
            const int maximum = progress.last().at(1).toInt();
            QVERIFY2(maximum > 0 && current >= maximum,
                     qPrintable(QStringLiteral("%1 / %2").arg(current).arg(maximum)));
        }
    }

    // Fix batch 5 (F): a search that failed or was canceled sent nothing, and the busy bar its
    // start sent ran on beside its message. Each resets the bar, as when idle.
    void aFailedOrCancelledSearchLeavesNoBusyBar() {
        sak::AdvancedSearchPanel panel;
        QSignalSpy reset(&panel, &sak::AdvancedSearchPanel::progressReset);
        QVERIFY(QMetaObject::invokeMethod(&panel,
                                          "onSearchFailed",
                                          Qt::DirectConnection,
                                          Q_ARG(QString, QStringLiteral("Access denied"))));
        QVERIFY(QMetaObject::invokeMethod(&panel, "onSearchCancelled", Qt::DirectConnection));
        QCOMPARE(reset.count(), 2);
    }

    // L13: the "(N matches, M files)" label beside "Search Results:" and the row under the
    // results that held only Settings are gone. The totals are the panel's status in the main
    // window's status bar, Settings is a footer action, and the match navigator's "2/7" stays.
    void advancedSearchStatusAndSettingsGoToThePageChrome() {
        sak::AdvancedSearchPanel panel;
        QVERIFY(QMetaObject::invokeMethod(&panel,
                                          "onSearchFinished",
                                          Qt::DirectConnection,
                                          Q_ARG(int, 12),
                                          Q_ARG(int, 3),
                                          Q_ARG(bool, true)));
        const auto* chrome = sak::PanelChrome::find(&panel);
        QVERIFY(chrome != nullptr);
        QCOMPARE(chrome->primary(), QStringLiteral("12 matches, 3 files"));
        // No label repeats the count ("No matches found" is the empty state, not a count).
        static const QRegularExpression count_text(QStringLiteral("\\d+ match"));
        for (const auto* label : panel.findChildren<QLabel*>()) {
            QVERIFY2(!label->text().contains(count_text), qPrintable(label->text()));
        }

        QVERIFY(chrome->footerActions() != nullptr);
        auto* settings = chrome->footerActions()->findChild<QPushButton*>(
            QStringLiteral("advancedSearchSettingsButton"));
        QVERIFY(settings != nullptr);
        QCOMPARE(settings->property(sak::kFooterRoleProperty).toInt(),
                 static_cast<int>(sak::FooterRole::Action));

        auto* counter = panel.findChild<QLabel*>(QStringLiteral("advancedSearchMatchCounter"));
        QVERIFY(counter != nullptr);
        QVERIFY(counter->property(sak::kCountInControlProperty).toBool());
    }

    // Review 2 (S21): results read "C:/SAK-Samples/Docs/...".
    void searchResultsShowWindowsPaths() {
        sak::AdvancedSearchPanel panel;
        sak::SearchMatch match;
        match.file_path = QStringLiteral("C:/SAK-Samples/Docs/notes.txt");
        match.line_number = 3;
        match.line_content = QStringLiteral("harbor");
        QVERIFY(QMetaObject::invokeMethod(&panel,
                                          "onResultsReceived",
                                          Qt::DirectConnection,
                                          Q_ARG(QVector<sak::SearchMatch>, {match})));
        QTreeWidget* results = nullptr;
        for (auto* tree : panel.findChildren<QTreeWidget*>()) {
            if (tree->toolTip().startsWith(QStringLiteral("Click a result to preview"))) {
                results = tree;
            }
        }
        QVERIFY(results != nullptr);
        QCOMPARE(results->topLevelItemCount(), 1);
        QCOMPARE(results->topLevelItem(0)->text(0),
                 QStringLiteral("C:\\SAK-Samples\\Docs\\notes.txt  (1)"));
        // It still opens the file it was found under.
        QCOMPARE(results->topLevelItem(0)->data(0, Qt::UserRole).toString(), match.file_path);
    }

    // Review 5 (Z21): a wrapped preview line went on at the left margin, under ">>>" and the line
    // number. It goes on under its own text.
    void aWrappedPreviewLineGoesOnUnderItsText() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath(QStringLiteral("notes.txt"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
        file.write("short line\n");
        file.write(QByteArray("harbor ").repeated(60) + "\n");
        file.close();
        sak::AdvancedSearchPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        sak::SearchMatch match;
        match.file_path = path;
        match.line_number = 2;
        match.line_content = QStringLiteral("harbor");
        match.match_start = 0;
        match.match_end = 6;
        QVERIFY(QMetaObject::invokeMethod(&panel,
                                          "onResultsReceived",
                                          Qt::DirectConnection,
                                          Q_ARG(QVector<sak::SearchMatch>, {match})));
        QTreeWidget* results = nullptr;
        for (auto* tree : panel.findChildren<QTreeWidget*>()) {
            if (tree->toolTip().startsWith(QStringLiteral("Click a result to preview"))) {
                results = tree;
            }
        }
        QVERIFY(results != nullptr && results->topLevelItemCount() == 1);
        Q_EMIT results->itemClicked(results->topLevelItem(0), 0);
        QApplication::processEvents();
        QTextEdit* preview = nullptr;
        for (auto* edit : panel.findChildren<QTextEdit*>()) {
            if (edit->toolTip() == QStringLiteral("File preview with highlighted matches")) {
                preview = edit;
            }
        }
        QVERIFY(preview != nullptr);
        QTRY_VERIFY(preview->toPlainText().contains(QStringLiteral(">>> ")));
        QTextBlock block = preview->document()->begin();
        while (block.isValid() && !block.text().startsWith(QStringLiteral(">>> "))) {
            block = block.next();
        }
        QVERIFY(block.isValid());
        const QTextLayout* layout = block.layout();
        QVERIFY2(layout != nullptr && layout->lineCount() > 1, "the long line did not wrap");
        const qreal gutter = QFontMetricsF(preview->font())
                                 .horizontalAdvance(block.text().left(
                                     block.text().indexOf(QStringLiteral("| ")) + 2));
        const qreal first = layout->lineAt(0).x();
        const qreal second = layout->lineAt(1).x();
        QVERIFY2(qAbs((second - first) - gutter) < 1.0,
                 qPrintable(QStringLiteral("first line at %1, second at %2, gutter %3")
                                .arg(first)
                                .arg(second)
                                .arg(gutter)));
    }

    // Advanced Search's tree opened expanded at Home, with the drives out of sight below it.
    void advancedSearchTreeStartsCollapsed() {
        sak::AdvancedSearchPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QTreeWidget* tree = nullptr;
        for (auto* candidate : panel.findChildren<QTreeWidget*>()) {
            if (candidate->accessibleName() == QStringLiteral("File explorer tree")) {
                tree = candidate;
            }
        }
        QVERIFY(tree != nullptr);
        QTRY_VERIFY(tree->topLevelItemCount() > 0);
        QVERIFY(!tree->topLevelItem(0)->isExpanded());
    }

    void sidebarAcceptsTagDropAndFavoriteReorder() {
        // Seed a known tag and two favorites BEFORE the panel builds its
        // sidebar, so the Tags section and Favorites section render rows.
        const QVector<sak::FileManagementTarget> mounted{
            localTarget(deterministicLocalRoot().path(), QStringLiteral("Primary test target")),
            localTarget(deterministicSecondLocalRoot().path(),
                        QStringLiteral("Secondary test target"))};
        const QDir dir(deterministicLocalRoot().path());
        {
            QFile file(QDir(dir.path()).filePath(QStringLiteral("tagme.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("tag payload") > 0);
        }
        {
            sak::PortableSettings settings;
            settings.beginGroup(QStringLiteral("FileManagementExplorer"));
            settings.setValue(QStringLiteral("FavoriteTargetIds"),
                              QStringList{mounted.at(0).id, mounted.at(1).id});
            settings.endGroup();
            sak::FileExplorerTagStore::setTags(settings,
                                               QStringLiteral("FileManagementExplorer/Tags"),
                                               mounted.at(0).id,
                                               QStringLiteral("/tag-seed"),
                                               {QStringLiteral("crimson")});
        }

        DeterministicExplorerPanel panel(mounted);
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("tagme")) >= 0);

        verifySidebarTagDrop(panel, targetList, table, dir.path());
        verifySidebarFavoriteReorder(targetList, mounted.at(0).id, mounted.at(1).id);
    }

    void verifySidebarTagDrop(sak::FileManagementExplorerPanel& panel,
                              QListWidget* targetList,
                              QTableView* table,
                              const QString& dir_path) {
        QVERIFY(panel.isAncestorOf(targetList));
        QVERIFY(panel.isAncestorOf(table));
        // Copy the file to build the internal drag payload, then drop it on
        // the "crimson" tag row (Files HandleTagItemDroppedAsync).
        QVERIFY(selectRowStable(table, QStringLiteral("tagme")));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        const QMimeData* clip = QApplication::clipboard()->mimeData();
        QVERIFY(clip);
        QVERIFY(clip->hasFormat(QStringLiteral("application/x-sak-file-explorer-items")));
        QMimeData drag_mime;
        drag_mime.setData(QStringLiteral("application/x-sak-file-explorer-items"),
                          clip->data(QStringLiteral("application/x-sak-file-explorer-items")));
        const QString payload_target =
            QJsonDocument::fromJson(clip->data(QStringLiteral("application/"
                                                              "x-sak-file-explorer-items")))
                .object()
                .value(QStringLiteral("target"))
                .toString();
        QVERIFY(!payload_target.isEmpty());

        QListWidgetItem* tag_row = nullptr;
        for (int row = 0; row < targetList->count(); ++row) {
            auto* item = targetList->item(row);
            // SidebarEntryKind::Tag == 3 (kSidebarKindRole = UserRole + 1).
            if (item->data(Qt::UserRole + 1).toInt() == 3 &&
                item->data(Qt::UserRole + 7).toString() == QStringLiteral("crimson")) {
                tag_row = item;
                break;
            }
        }
        QVERIFY2(tag_row, "tag row did not render in the sidebar");
        const QPointF drop_pos = targetList->visualItemRect(tag_row).center();
        QDragEnterEvent enter(dragEventPos(drop_pos),
                              Qt::CopyAction | Qt::MoveAction | Qt::LinkAction,
                              &drag_mime,
                              Qt::NoButton,
                              Qt::NoModifier);
        QVERIFY(QApplication::sendEvent(targetList->viewport(), &enter));
        QVERIFY(enter.isAccepted());
        QDropEvent drop(drop_pos,
                        Qt::CopyAction | Qt::MoveAction | Qt::LinkAction,
                        &drag_mime,
                        Qt::NoButton,
                        Qt::NoModifier);
        QVERIFY(QApplication::sendEvent(targetList->viewport(), &drop));

        sak::PortableSettings settings;
        const QString tagged_path =
            QDir::fromNativeSeparators(QDir(dir_path).filePath(QStringLiteral("tagme.txt")));
        // The entry is new for this run and carried no prior tags, so the drop leaves exactly
        // one. A case-insensitive membership probe also passes on a case-mangled "CRIMSON" or
        // on crimson plus unrelated tags harvested out of the drag payload.
        QTRY_COMPARE(sak::FileExplorerTagStore::tagsFor(settings,
                                                        QStringLiteral("FileManagementExplorer/"
                                                                       "Tags"),
                                                        payload_target,
                                                        tagged_path),
                     (QStringList{QStringLiteral("crimson")}));
    }

    void verifySidebarFavoriteReorder(QListWidget* targetList,
                                      const QString& first_id,
                                      const QString& second_id) {
        // Drag favorite 0 onto favorite 1 (kSidebarFavoritePosRole =
        // UserRole + 8): the pin order flips and persists.
        QListWidgetItem* second_favorite = nullptr;
        for (int row = 0; row < targetList->count(); ++row) {
            auto* item = targetList->item(row);
            const QVariant position = item->data(Qt::UserRole + 8);
            if (!position.isNull() && position.toInt() == 1) {
                second_favorite = item;
                break;
            }
        }
        QVERIFY2(second_favorite, "second favorite row did not render");
        QMimeData favorite_mime;
        favorite_mime.setData(QStringLiteral("application/x-sak-explorer-favorite"),
                              QByteArrayLiteral("0"));
        const QPointF drop_pos = targetList->visualItemRect(second_favorite).center();
        QDragEnterEvent enter(
            dragEventPos(drop_pos), Qt::MoveAction, &favorite_mime, Qt::NoButton, Qt::NoModifier);
        QVERIFY(QApplication::sendEvent(targetList->viewport(), &enter));
        QVERIFY(enter.isAccepted());
        QDropEvent drop(drop_pos, Qt::MoveAction, &favorite_mime, Qt::NoButton, Qt::NoModifier);
        QVERIFY(QApplication::sendEvent(targetList->viewport(), &drop));

        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        const QStringList order =
            settings.value(QStringLiteral("FavoriteTargetIds")).toStringList();
        settings.endGroup();
        QCOMPARE(order, (QStringList{second_id, first_id}));
    }

    // The parameter keeps this helper out of QtTest's parameterless-slot
    // test discovery (same pattern as armAutoAcceptQuestion).
    void armAutoAcceptInputDialog(QString* captured_label) {
        auto* accept = new QTimer(this);
        accept->setInterval(50);
        connect(accept, &QTimer::timeout, this, [accept, captured_label]() {
            if (auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget())) {
                *captured_label = dialog->labelText();
                accept->stop();
                accept->deleteLater();
                dialog->accept();
            }
        });
        accept->start();
    }

    void sidebarGroupsExposeFilesLikeTargets() {
        // An empty section is left out, so every section is given a place: a pin and a recent
        // visit for Favorites and Recent, and the fixture's partition, images and APFS image.
        const QVector<sak::FileManagementTarget> targets = sidebarFixtureTargets();
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.setValue(QStringLiteral("FavoriteTargetIds"),
                          QStringList{targets.at(kFixtureReadOnlyDrive).id});
        settings.setValue(QStringLiteral("RecentTargetIds"),
                          QStringList{targets.at(kFixtureReadOnlyDrive).id});
        settings.endGroup();
        settings.sync();
        DeterministicExplorerPanel panel(targets);
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(targetList);

        const QStringList titles = sidebarSectionTitles(targetList);
        QCOMPARE(titles,
                 (QStringList{QStringLiteral("Home"),
                              QStringLiteral("Favorites"),
                              QStringLiteral("Mounted Volumes"),
                              QStringLiteral("Disks and Partitions"),
                              QStringLiteral("Raw Images"),
                              QStringLiteral("Recent"),
                              QStringLiteral("Writable Mac Disks")}));
    }

    // L13b: "This PC" listed every local place a second time, under Mounted Volumes too.
    void sidebarHasNoThisPcSection() {
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        const QStringList titles = sidebarSectionTitles(list);
        QVERIFY2(!titles.contains(QStringLiteral("This PC")),
                 qPrintable(titles.join(QStringLiteral(", "))));
        QVERIFY2(titles.contains(QStringLiteral("Mounted Volumes")),
                 qPrintable(titles.join(QStringLiteral(", "))));
    }

    // L13b: a drive two sources offer (the mounted volume, and the partition a drive scan found,
    // with one root) is listed once, under the first source's name; no place repeats outside the
    // sections that repeat places on purpose (Favorites, Recent, Writable Mac Disks).
    void mountedVolumesListEachDriveOnce() {
        const QVector<sak::FileManagementTarget> targets = sidebarFixtureTargets();
        DeterministicExplorerPanel panel(targets);
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        const QStringList shortcuts{QStringLiteral("Favorites"),
                                    QStringLiteral("Recent"),
                                    QStringLiteral("Writable Mac Disks")};
        QHash<QString, int> rows_per_place;
        QList<int> mounted;
        for (const SidebarSection& section : sidebarSections(list)) {
            if (shortcuts.contains(section.title)) {
                continue;
            }
            for (const QListWidgetItem* item : section.rows) {
                if (!isSidebarTargetRow(item)) {
                    continue;
                }
                const int index = sidebarTargetIndex(item);
                QVERIFY(index >= 0 && index < targets.size());
                rows_per_place[comparablePath(targets.at(index).root_path).toCaseFolded()] += 1;
                if (section.title == QStringLiteral("Mounted Volumes")) {
                    mounted.append(index);
                }
            }
        }
        for (auto place = rows_per_place.cbegin(); place != rows_per_place.cend(); ++place) {
            QVERIFY2(
                place.value() == 1,
                qPrintable(
                    QStringLiteral("%1 is listed %2 times").arg(place.key()).arg(place.value())));
        }
        QCOMPARE(mounted, (QList<int>{kFixtureDrive, kFixtureReadOnlyDrive}));
    }

    // L13b: a partition with no drive letter is not a mounted volume, even when a native file
    // system makes it browsable; it is listed under Disks and Partitions only.
    void aDriveLetterlessPartitionIsListedOnlyUnderDisksAndPartitions() {
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        QStringList holding;
        for (const SidebarSection& section : sidebarSections(list)) {
            for (const QListWidgetItem* item : section.rows) {
                if (isSidebarTargetRow(item) && sidebarTargetIndex(item) == kFixturePartition) {
                    holding.append(section.title);
                }
            }
        }
        QCOMPARE(holding, QStringList{QStringLiteral("Disks and Partitions")});
    }

    // L13b: a section header is a title, not a place: neither selectable nor enabled, so
    // keyboard navigation and the row painter pass over it.
    void sidebarSectionHeadersCannotBeSelected() {
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        const QList<QListWidgetItem*> headers = sidebarHeaders(list);
        QVERIFY(headers.size() > 1);
        for (const QListWidgetItem* header : headers) {
            QVERIFY2(header->flags() == Qt::ItemFlags(Qt::NoItemFlags), qPrintable(header->text()));
        }
    }

    // L13b: a header's title is smaller than the places under it, and semibold.
    void sidebarSectionHeadersAreSmallerAndSemibold() {
        sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        // A place row carries no font of its own: it is drawn in the list's, the theme's body text.
        const int place = firstTargetRow(list);
        QVERIFY(place >= 0);
        QVERIFY(list->item(place)->data(Qt::FontRole).isNull());
        const QFont header = sak::ui::sectionHeaderFont(list->font());
        QVERIFY2(header.pointSizeF() < list->font().pointSizeF(),
                 qPrintable(QStringLiteral("header %1 pt, places %2 pt")
                                .arg(header.pointSizeF())
                                .arg(list->font().pointSizeF())));
        QCOMPARE(header.weight(), QFont::DemiBold);
    }

    // L13b: a header's title is muted, so the places under it read first.
    void sidebarSectionHeadersAreMuted() {
        sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        const QImage shot = sidebarShot(list);
        const QList<QListWidgetItem*> headers = sidebarHeaders(list);
        QVERIFY(!headers.isEmpty());
        const SidebarInk ink =
            sidebarInkIn(shot, sidebarHeaderTitleArea(list->visualItemRect(headers.first())));
        QVERIFY2(ink.left >= 0, "the first header's title was not drawn");
        constexpr int kSameColour = 40;
        const QColor muted = sak::ui::themedColor(sak::ui::kColorTextMuted);
        QVERIFY2(colourDistance(ink.strongest, muted) <= kSameColour,
                 qPrintable(ink.strongest.name() + QStringLiteral(" against ") + muted.name()));
    }

    // L13b: a section title starts left of the icons of the places under it.
    void sidebarSectionTitlesStartLeftOfTheirPlaces() {
        sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        const QImage shot = sidebarShot(list);
        const SidebarInk title = sidebarInkIn(
            shot, sidebarHeaderTitleArea(list->visualItemRect(sidebarHeaders(list).first())));
        // The read-only drive's row: not the current one, so no selection is drawn under it.
        const QListWidgetItem* place = nullptr;
        for (int row = 0; row < list->count() && place == nullptr; ++row) {
            if (isSidebarTargetRow(list->item(row)) &&
                sidebarTargetIndex(list->item(row)) == kFixtureReadOnlyDrive) {
                place = list->item(row);
            }
        }
        QVERIFY(place != nullptr);
        const SidebarInk icon = sidebarInkIn(shot, list->visualItemRect(place));
        QVERIFY(title.left >= 0 && icon.left >= 0);
        QVERIFY2(title.left < icon.left,
                 qPrintable(QStringLiteral("title at x %1, place icon at x %2")
                                .arg(title.left)
                                .arg(icon.left)));
    }

    // L13b: every place row is one height and every header row another, whatever the row holds
    // (an icon, a badge, an offline pin).
    void sidebarRowsAreOneHeightPerKind() {
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.setValue(QStringLiteral("FavoriteTargetIds"),
                          QStringList{QStringLiteral("disk:99:partition:9")});
        settings.endGroup();
        settings.sync();
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        const int header_height = sak::ui::SectionedListDelegate::headerRowHeight(list->font());
        QVERIFY(header_height > sak::ui::kExplorerSidebarItemHeightPx);
        int headers = 0;
        int items = 0;
        for (int row = 0; row < list->count(); ++row) {
            const QListWidgetItem* item = list->item(row);
            const int height = list->visualItemRect(item).height();
            if (sak::ui::isSectionHeader(item)) {
                QCOMPARE(height, header_height);
                ++headers;
            } else {
                QCOMPARE(height, sak::ui::kExplorerSidebarItemHeightPx);
                ++items;
            }
        }
        QVERIFY(headers > 1 && items > 1);
    }

    // L13b: a separator line sits over every section header after the first, none over the first.
    void sidebarSeparatorLinesSitBetweenSectionsOnly() {
        sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        const QList<QListWidgetItem*> headers = sidebarHeaders(list);
        QVERIFY(headers.size() > 1);
        QVERIFY(!headers.first()->data(sak::ui::kSectionRowSeparatorAboveRole).toBool());
        for (qsizetype index = 1; index < headers.size(); ++index) {
            QVERIFY2(headers.at(index)->data(sak::ui::kSectionRowSeparatorAboveRole).toBool(),
                     qPrintable(headers.at(index)->text()));
        }
        const QImage shot = sidebarShot(list);
        const QRect first = list->visualItemRect(headers.first());
        QVERIFY(
            shot.pixelColor(first.center().x(), first.top() + sak::ui::kSectionSeparatorSpaceAbove)
                .rgb() != sak::ui::themedColor(sak::ui::kColorBorderDefault).rgb());
    }

    // L13b: the separator line is 1 px in the border color, across the whole sidebar.
    void sidebarSeparatorLinesSpanTheSidebar() {
        sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        const QList<QListWidgetItem*> headers = sidebarHeaders(list);
        QVERIFY(headers.size() > 1);
        const QImage shot = sidebarShot(list);
        const QRgb border = sak::ui::themedColor(sak::ui::kColorBorderDefault).rgb();
        const int line_y = list->visualItemRect(headers.at(1)).top() +
                           sak::ui::kSectionSeparatorSpaceAbove;
        for (const int x : {0, shot.width() / 2, shot.width() - 1}) {
            QVERIFY2(
                shot.pixel(x, line_y) == border,
                qPrintable(
                    QStringLiteral("x %1: %2").arg(x).arg(QColor(shot.pixel(x, line_y)).name())));
        }
        QVERIFY(shot.pixel(shot.width() / 2, line_y - 1) != border);
        QVERIFY(shot.pixel(shot.width() / 2, line_y + 1) != border);
    }

    // L13b: one rule for an empty section: it is left out. The footer's Scan Disks and Add
    // Raw/Image, which add places, always show, and an offline pin keeps Favorites.
    void emptySidebarSectionsAreHidden() {
        {
            DeterministicExplorerPanel panel;
            panel.resize(1280, 760);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
            QVERIFY(list);
            const QStringList titles = sidebarSectionTitles(list);
            for (const QString& empty : {QStringLiteral("Favorites"),
                                         QStringLiteral("Disks and Partitions"),
                                         QStringLiteral("Raw Images"),
                                         QStringLiteral("Writable Mac Disks"),
                                         QStringLiteral("Tags")}) {
                QVERIFY2(!titles.contains(empty), qPrintable(titles.join(QStringLiteral(", "))));
            }
            QVERIFY(titles.contains(QStringLiteral("Mounted Volumes")));
            auto* scan = child<QPushButton>(&panel, "fileExplorerScanDisksButton");
            auto* add = child<QPushButton>(&panel, "fileExplorerAddRawImageButton");
            QVERIFY(scan && add);
            QVERIFY(scan->isVisible() && add->isVisible());
        }
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.setValue(QStringLiteral("FavoriteTargetIds"),
                          QStringList{QStringLiteral("disk:99:partition:9")});
        settings.endGroup();
        settings.sync();
        DeterministicExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        QVERIFY(sidebarSectionTitles(list).contains(QStringLiteral("Favorites")));
    }

    // L13b: only the exception is badged. A writable place shows its name alone, a read-only one
    // a "Read-only" badge; every row's tooltip and accessible description keep the state.
    void sidebarBadgesOnlyReadOnlyPlaces() {
        const QVector<sak::FileManagementTarget> targets = sidebarFixtureTargets();
        DeterministicExplorerPanel panel(targets);
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        bool saw_writable = false;
        bool saw_read_only = false;
        for (int row = 0; row < list->count(); ++row) {
            const QListWidgetItem* item = list->item(row);
            if (!isSidebarTargetRow(item)) {
                continue;
            }
            const int index = sidebarTargetIndex(item);
            QCOMPARE(item->text(), targets.at(index).label);
            const QString badge = item->data(sak::ui::kSectionRowBadgeRole).toString();
            const QString state = item->data(Qt::AccessibleDescriptionRole).toString();
            QVERIFY2(item->toolTip().contains(state), qPrintable(item->toolTip()));
            if (index == kFixtureDrive || index == kFixtureMacImage) {
                QVERIFY2(badge.isEmpty(), qPrintable(item->text() + QStringLiteral(": ") + badge));
                QVERIFY(state.startsWith(QStringLiteral("Writable")));
                saw_writable = true;
            } else if (index == kFixtureReadOnlyDrive) {
                QCOMPARE(badge, QStringLiteral("Read-only"));
                QCOMPARE(state, QStringLiteral("Read-only"));
                saw_read_only = true;
            }
        }
        QVERIFY(saw_writable && saw_read_only);
    }

    // L13b: "This PC" is gone from the Show sections menu, and a "thispc" value an older build
    // saved loads without error and brings no such section back.
    void anOldThisPcSectionSettingLoadsWithoutError() {
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer/SidebarSections"));
        settings.setValue(QStringLiteral("thispc"), true);
        settings.endGroup();
        settings.sync();
        DeterministicExplorerPanel panel(sidebarFixtureTargets());
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(list);
        const QStringList titles = sidebarSectionTitles(list);
        QVERIFY2(!titles.contains(QStringLiteral("This PC")),
                 qPrintable(titles.join(QStringLiteral(", "))));
        QVERIFY(titles.contains(QStringLiteral("Mounted Volumes")));

        const int row = firstTargetRow(list);
        QVERIFY(row >= 0);
        QStringList section_toggles;
        QTimer::singleShot(0, [&section_toggles]() {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) {
                return;
            }
            if (const auto* sections =
                    menu->findChild<QMenu*>(QStringLiteral("fileExplorerSidebarSectionsMenu"))) {
                for (const QAction* action : sections->actions()) {
                    section_toggles.append(action->text());
                }
            }
            menu->close();
        });
        const QRect rect = list->visualItemRect(list->item(row));
        QContextMenuEvent event(QContextMenuEvent::Mouse,
                                rect.center(),
                                list->viewport()->mapToGlobal(rect.center()));
        QApplication::sendEvent(list->viewport(), &event);
        QApplication::processEvents();
        QVERIFY2(!section_toggles.isEmpty(), "the Show sections menu did not open");
        QVERIFY2(!section_toggles.contains(QStringLiteral("This PC")),
                 qPrintable(section_toggles.join(QStringLiteral(", "))));
        QVERIFY(section_toggles.contains(QStringLiteral("Mounted Volumes")));
    }

    // L13b: when the place last open was the drive scan's entry for a drive the sidebar lists
    // once under its mounted name, the explorer reopens that drive, not the first place.
    void aHiddenDuplicateDriveReopensAsItsListedRow() {
        const QVector<sak::FileManagementTarget> fixture = sidebarFixtureTargets();
        sak::FileManagementTarget other = localTarget(deterministicSecondLocalRoot().path(),
                                                      QStringLiteral("Other (V:)"));
        other.id = QStringLiteral("volume:other");
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.setValue(
            QStringLiteral("LastTargetId"),
            sak::FileExplorerTargetId::fromTarget(fixture.at(kFixtureScannedDrive)).value);
        settings.endGroup();
        settings.sync();
        DeterministicExplorerPanel panel(QVector<sak::FileManagementTarget>{
            other, fixture.at(kFixtureDrive), fixture.at(kFixtureScannedDrive)});
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* path_edit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(path_edit);
        QTRY_COMPARE_WITH_TIMEOUT(comparablePath(path_edit->text()).toCaseFolded(),
                                  comparablePath(deterministicLocalRoot().path()).toCaseFolded(),
                                  5000);
    }

    // L13b: the layouts' separator line is 1 px in the border color, across its layout.
    void separatorLineFillsItsLayoutInTheBorderColour() {
        sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
        QWidget host;
        auto* layout = new QVBoxLayout(&host);
        layout->setContentsMargins(0, 0, 0, 0);
        QWidget* line = sak::ui::addSeparatorLine(layout);
        layout->addStretch(1);
        host.resize(240, 60);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        QCOMPARE(line->height(), sak::ui::kUiSeparatorWidth);
        QCOMPARE(line->width(), host.width());
        const QImage drawn = line->grab().toImage();
        const QRgb border = sak::ui::themedColor(sak::ui::kColorBorderDefault).rgb();
        QCOMPARE(drawn.pixel(0, 0), border);
        QCOMPARE(drawn.pixel(drawn.width() - 1, 0), border);
    }

    // Between a tool bar's groups the line is upright, as tall as its row and never the reason the
    // row grows.
    void uprightSeparatorLineIsAsTallAsItsRow() {
        sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light);
        QWidget host;
        auto* column = new QVBoxLayout(&host);
        column->setContentsMargins(0, 0, 0, 0);
        auto* bar = new QWidget(&host);
        auto* row = new QHBoxLayout(bar);
        row->setContentsMargins(0, 0, 0, 0);
        auto* button = new QPushButton(QStringLiteral("Scan"), bar);
        row->addWidget(button);
        QWidget* line = sak::ui::makeSeparatorLine(bar, Qt::Vertical);
        row->addWidget(line);
        column->addWidget(bar);
        column->addWidget(new QWidget(&host));
        host.resize(240, 200);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        QCOMPARE(line->width(), sak::ui::kUiSeparatorWidth);
        QCOMPARE(line->height(), bar->height());
        QVERIFY2(!(row->expandingDirections() & Qt::Vertical),
                 "the line makes the bar ask for the page's spare height");
        const QImage drawn = line->grab().toImage();
        const QRgb border = sak::ui::themedColor(sak::ui::kColorBorderDefault).rgb();
        QCOMPARE(drawn.pixel(0, 0), border);
        QCOMPARE(drawn.pixel(0, drawn.height() - 1), border);
    }

    void sidebarTargetRowsAreSingleLineWithTheDetailInTheTooltip() {
        // M11 density lane, measured against Files SidebarStyles.xaml: the sidebar
        // item template is ONE line (TextWrapping="NoWrap", CharacterEllipsis). A
        // second line in the display string is not merely off-spec -- Qt's item view
        // never renders it, so it silently became an ellipsis and made every row read
        // as a truncated badge. The detail belongs in the tooltip, where it is
        // actually reachable.
        DeterministicExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(targetList);
        const int row = firstTargetRow(targetList);
        QVERIFY2(row >= 0, "Injected temporary local target row is missing.");

        int checked = 0;
        for (int index = 0; index < targetList->count(); ++index) {
            const auto* item = targetList->item(index);
            QVERIFY2(!item->text().contains(QLatin1Char('\n')),
                     qPrintable(QStringLiteral("sidebar row %1 is multi-line: \"%2\"")
                                    .arg(index)
                                    .arg(item->text())));
            if (isSidebarTargetRow(item)) {
                // The row still says WHICH target (and badges a read-only one); the rest --
                // identity path, capability summary, and the mounted/raw subtitle --
                // is in the tooltip.
                QVERIFY2(!item->toolTip().trimmed().isEmpty(), qPrintable(item->text()));
                QVERIFY2(item->toolTip().contains(QStringLiteral("mounted")) ||
                             item->toolTip().contains(QStringLiteral("raw/image")),
                         qPrintable(item->toolTip()));
                ++checked;
            }
        }
        QVERIFY2(checked > 0, "no sidebar target row was examined");
    }

    void commandButtonsExposeBlockersWithoutSelection() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(table);
        table->clearSelection();
        QApplication::processEvents();

        auto* copy = child<QPushButton>(&panel, "fileExplorerCopyButton");
        auto* rename = child<QPushButton>(&panel, "fileExplorerRenameButton");
        auto* deleteButton = child<QPushButton>(&panel, "fileExplorerDeleteButton");
        QVERIFY(copy);
        QVERIFY(rename);
        QVERIFY(deleteButton);
        QVERIFY(!copy->isEnabled());
        QVERIFY(!rename->isEnabled());
        QVERIFY(!deleteButton->isEnabled());
        // All three are selection_required commands, so they resolve at the same registry
        // gate and must carry the same blocker: either "no target" (nothing mounted on this
        // host) or "no selection". A non-empty check cannot tell those from the fail-closed
        // "Unknown File Explorer command." sentinel, which means the id is not wired at all.
        const QString no_selection =
            sak::ui::asLiteralRichText(QStringLiteral("Select an item "
                                                      "first."));
        const QString no_target =
            sak::ui::asLiteralRichText(QStringLiteral("No File Explorer target selected."));
        QVERIFY2(copy->toolTip() == no_selection || copy->toolTip() == no_target,
                 qPrintable(copy->toolTip()));
        QCOMPARE(rename->toolTip(), copy->toolTip());
        QCOMPARE(deleteButton->toolTip(), copy->toolTip());
    }

    void targetSelectionFeedsOmnibarAndSafetyPane() {
        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* safety = child<sak::FileExplorerDetailsText>(&panel, "fileExplorerSafetyText");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(safety);
        const int targetRow = firstTargetRow(targetList);
        QVERIFY2(targetRow >= 0, "Injected temporary local target row is missing.");

        targetList->setCurrentRow(targetRow);
        QApplication::processEvents();
        QVERIFY(!pathEdit->text().trimmed().isEmpty());
        // Review 2 (S21): "Root: C:/" and "Path: C:/SAK-Samples/Docs" on a Windows volume.
        const QString properties = child<sak::FileExplorerDetailsText>(&panel,
                                                                       "fileExplorerPropertiesText")
                                       ->detailsText();
        for (const QString& line : properties.split(QLatin1Char('\n'))) {
            if (line.startsWith(QStringLiteral("Root: ")) ||
                line.startsWith(QStringLiteral("Path: "))) {
                QVERIFY2(!line.contains(QLatin1Char('/')), qPrintable(line));
            }
        }
        QVERIFY2(properties.contains(QStringLiteral("Root: ")), qPrintable(properties));
        // buildDetailsSafety emits four fixed lines in a fixed order; the target's name and file
        // system are the Properties section's, and are not said twice. The host-dependent root
        // path is deliberately left unpinned; the capability words are a closed vocabulary.
        QVERIFY2(properties.contains(QStringLiteral("Target: ")) &&
                     properties.contains(QStringLiteral("File system: ")) &&
                     properties.contains(QStringLiteral("Access: read and write")),
                 qPrintable(properties));
        const QStringList safety_lines = safety->detailsText().split(QLatin1Char('\n'));
        QVERIFY2(safety_lines.size() >= 4, qPrintable(safety->detailsText()));
        QVERIFY2(safety_lines.at(0).startsWith(QStringLiteral("Identity: ")),
                 qPrintable(safety_lines.at(0)));
        QVERIFY2(!safety->detailsText().contains(QStringLiteral("File system: ")),
                 qPrintable(safety->detailsText()));
        // The Safety pane names the same root as Properties: "Identity: C:/Users/Username" (T2's
        // accessibility audit printed it) was S21 again.
        QVERIFY2(!safety_lines.at(0).contains(QLatin1Char('/')), qPrintable(safety_lines.at(0)));
        const QStringList capabilities{QStringLiteral("Write state: "),
                                       QStringLiteral("Read state: "),
                                       QStringLiteral("Browse state: ")};
        for (int i = 0; i < capabilities.size(); ++i) {
            const QString line = safety_lines.at(1 + i);
            QVERIFY2(line == capabilities.at(i) + QStringLiteral("enabled") ||
                         line == capabilities.at(i) + QStringLiteral("blocked"),
                     qPrintable(line));
        }
    }

    void previewPaneShowsLocalTextFileContents() {
        // M7 lane: selecting a readable local text file must put the FILE'S OWN
        // TEXT in the persistent preview pane. detailsPanePreviewSwitchesBetweenTextAndImage
        // only proves the text/image views swap; it never reads a file, so a preview
        // that rendered a hint (or the previous selection's bytes) would satisfy it.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QByteArray payload =
            QByteArrayLiteral("preview-lane-marker: the quick brown fox\nsecond line\n");
        {
            QFile file(QDir(dir.path()).filePath(QStringLiteral("preview.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(payload), payload.size());
        }
        DeterministicExplorerPanel panel;
        panel.resize(1200, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* preview = child<QPlainTextEdit>(&panel, "fileExplorerPreviewText");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY(preview);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("preview")) >= 0);
        QVERIFY(waitForListingQuiescence(table));
        QVERIFY(selectRowStable(table, QStringLiteral("preview")));

        // The read is asynchronous (QFutureWatcher), so wait for the decoded text.
        // Pin BOTH lines: a decoder that stopped at the first newline, or one that
        // rendered a hex dump of a plainly decodable file, would pass a single-line check.
        QTRY_VERIFY2(preview->toPlainText().contains(QStringLiteral("preview-lane-marker")),
                     qPrintable(preview->toPlainText()));
        QVERIFY2(preview->toPlainText().contains(QStringLiteral("second line")),
                 qPrintable(preview->toPlainText()));

        // Capture the info pane while it is actually populated -- Preview, Properties,
        // Safety, and Evidence all filled from a real selection.
        auto* info = child<sak::FileExplorerDetailsPane>(&panel, "fileExplorerInfoPane");
        QVERIFY(info);
        captureBaseline(info, QStringLiteral("details-pane"));
    }

    // Drive the "Add Raw/Image" dialog once: fill its path field, pick @p file_system
    // in its combo, and accept. The dialog runs its own exec() loop, so this arms a
    // timer the way the QInputDialog helpers above do.
    void armAutoAcceptManualTargetDialog(const QString& path, const QString& file_system) {
        auto* accept = new QTimer(this);
        accept->setInterval(50);
        connect(accept, &QTimer::timeout, this, [accept, path, file_system]() {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (dialog == nullptr) {
                return;
            }
            auto* edit = dialog->findChild<QLineEdit*>();
            auto* combo = dialog->findChild<QComboBox*>();
            if (edit == nullptr || combo == nullptr) {
                return;
            }
            const int fs_index = combo->findText(file_system);
            if (fs_index < 0) {
                return;
            }
            edit->setText(path);
            combo->setCurrentIndex(fs_index);
            accept->stop();
            accept->deleteLater();
            dialog->accept();
        });
        accept->start();
    }

    // Add a manual raw/image target through the real Add Raw/Image button and select
    // its sidebar row. Returns the row, or -1 when it never appeared.
    int addManualTargetAndSelect(sak::FileManagementExplorerPanel& panel,
                                 QListWidget* targetList,
                                 const QString& image_path,
                                 const QString& file_system) {
        auto* add = child<QPushButton>(&panel, "fileExplorerAddRawImageButton");
        if (add == nullptr) {
            return -1;
        }
        armAutoAcceptManualTargetDialog(image_path, file_system);
        add->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        const QString needle = QFileInfo(image_path).fileName();
        int row = -1;
        std::ignore = QTest::qWaitFor(
            [targetList, &needle, &row]() {
                for (int i = 0; i < targetList->count(); ++i) {
                    const auto* item = targetList->item(i);
                    if (item != nullptr && item->flags().testFlag(Qt::ItemIsSelectable) &&
                        item->text().contains(needle)) {
                        row = i;
                        return true;
                    }
                }
                return false;
            },
            5000);
        if (row < 0) {
            return -1;
        }
        targetList->setCurrentRow(row);
        QApplication::processEvents();
        return row;
    }

    void safetyPaneNamesBlockerForEachRawFileSystem() {
        // M7 lane: the Safety pane must state the write/read/browse verdict AND the
        // file-system-specific reason for every raw family S.A.K. can be pointed at.
        // targetSelectionFeedsOmnibarAndSafetyPane only ever sees this host's own
        // mounted volume, so no per-file-system blocker text was pinned in the GUI.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVector<SafetyPaneCase> cases;
        buildSafetyPaneCases(QDir(dir.path()), &cases);
        QCOMPARE(cases.size(), 6);

        sak::FileManagementExplorerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* safety = child<sak::FileExplorerDetailsText>(&panel, "fileExplorerSafetyText");
        QVERIFY(targetList);
        QVERIFY(safety);

        for (const SafetyPaneCase& item : cases) {
            const QString label = QStringLiteral("%1 (%2)").arg(item.file_system, item.image);
            QVERIFY2(addManualTargetAndSelect(panel, targetList, item.image, item.file_system) >= 0,
                     qPrintable(label));
            verifySafetyPaneCase(safety, item);
            const QString properties =
                child<sak::FileExplorerDetailsText>(&panel, "fileExplorerPropertiesText")
                    ->detailsText();
            QVERIFY2(properties.contains(QStringLiteral("File system: %1").arg(item.file_system)),
                     qPrintable(properties));
        }
    }

    // One Safety-pane verdict: identity, capability words, and the file-system note.
    void verifySafetyPaneCase(const sak::FileExplorerDetailsText* safety,
                              const SafetyPaneCase& expected) {
        const QString& file_system = expected.file_system;
        const QString& image_path = expected.image;
        const bool write_enabled = expected.write_enabled;
        const bool readable = expected.readable;
        const QString& note_fragment = expected.note_fragment;
        // The pane repaints from the selection change; wait for THIS target's identity
        // line so a stale previous verdict can never be read as this one's.
        const QString identity = QStringLiteral("Identity: %1").arg(image_path);
        QTRY_VERIFY2(safety->detailsText().contains(identity), qPrintable(safety->detailsText()));
        const QString text = safety->detailsText();
        const QStringList lines = text.split(QLatin1Char('\n'));
        const auto verdict = [](bool enabled) {
            return enabled ? QStringLiteral("enabled") : QStringLiteral("blocked");
        };
        // Whole-line compares: "Write state: blocked" must not be satisfied by a
        // substring of some other line, and the capability vocabulary is closed.
        QVERIFY2(lines.contains(QStringLiteral("Write state: %1").arg(verdict(write_enabled))),
                 qPrintable(text));
        QVERIFY2(lines.contains(QStringLiteral("Read state: %1").arg(verdict(readable))),
                 qPrintable(text));
        QVERIFY2(lines.contains(QStringLiteral("Browse state: %1").arg(verdict(readable))),
                 qPrintable(text));
        QVERIFY2(text.contains(note_fragment), qPrintable(text));
        // Every raw target carries the non-native confirmation rule, whatever its
        // file system: this is what keeps a write-enabled raw slice from reading
        // like a mounted volume.
        QVERIFY2(text.contains(QStringLiteral("Raw/non-native target:")), qPrintable(text));
        // A target with no reader must SAY it has none, in the blocker list -- the
        // metadata-only note alone does not name what is missing.
        if (!readable) {
            QVERIFY2(
                text.contains(
                    QStringLiteral("No directory browser is registered for %1").arg(file_system)),
                qPrintable(text));
        }
    }

    void contextMenusExposeRegistryActionsAndTargetActions() {
        QTemporaryDir empty_dir;
        QVERIFY(empty_dir.isValid());
        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(table);
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        // An empty folder guarantees the click hits background, not a row.
        pathEdit->setText(empty_dir.path());
        QTest::keyClick(pathEdit, Qt::Key_Return);
        QVERIFY(waitForListingQuiescence(table));
        QTRY_COMPARE(table->model()->rowCount(), 0);

        // No selection -> the Files background menu: Layout / Sort by / Refresh,
        // the New group, Paste, selection helpers, then terminal.
        const QStringList tableActions = collectContextMenuTexts(table->viewport());
        // buildBackgroundContextMenu adds all nine top-level entries unconditionally and in
        // this compile-time order. The `>= 8` floor was blind to the Group by submenu --
        // deleting it leaves size() == 8 with every other probe green -- and the scattered
        // membership checks were blind to duplicates and to order. A disabled command renders
        // as "<text> - <blocker>", so each row is anchored by prefix.
        const QStringList expected_rows{QStringLiteral("Layout"),
                                        QStringLiteral("Sort by"),
                                        QStringLiteral("Group by"),
                                        QStringLiteral("Refresh"),
                                        QStringLiteral("New"),
                                        QStringLiteral("Paste"),
                                        QStringLiteral("Select All"),
                                        QStringLiteral("Invert Selection"),
                                        QStringLiteral("Open in Terminal")};
        QCOMPARE(tableActions.size(), expected_rows.size());
        for (int i = 0; i < expected_rows.size(); ++i) {
            QVERIFY2(tableActions.at(i).startsWith(expected_rows.at(i)),
                     qPrintable(tableActions.join(QStringLiteral(" | "))));
        }
        QVERIFY(!containsTextStartingWith(tableActions, QStringLiteral("Rename")));
        QVERIFY(!containsTextStartingWith(tableActions, QStringLiteral("Delete")));

        const QStringList targetActions = collectContextMenuTexts(targetList->viewport());
        QVERIFY(targetActions.contains(QStringLiteral("Open Target")));
        QVERIFY(targetActions.contains(QStringLiteral("Copy Target Root")));
        QVERIFY(containsTextStartingWith(targetActions, QStringLiteral("Pin Favorite")) ||
                containsTextStartingWith(targetActions, QStringLiteral("Unpin Favorite")));
        QVERIFY(targetActions.contains(QStringLiteral("Target Properties")));
        QVERIFY(targetActions.contains(QStringLiteral("Refresh Mounted Targets")));
        QVERIFY(targetActions.contains(QStringLiteral("Scan Disks")));
        QVERIFY(targetActions.contains(QStringLiteral("Add Raw/Image")));
    }

    void propertiesWindowShowsGeneralComputesHashesAndRenames() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QByteArray payload = QByteArrayLiteral("properties payload");
        {
            QFile file(QDir(dir.path()).filePath(QStringLiteral("props.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(payload), payload.size());
        }
        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("props")) >= 0);
        QVERIFY(waitForListingQuiescence(table));
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();

        // Alt+Enter (Files OpenPropertiesAction) opens the Properties window.
        QVERIFY(selectRowStable(table, QStringLiteral("props")));
        QTest::keyClick(table, Qt::Key_Return, Qt::AltModifier);
        sak::FileExplorerPropertiesDialog* dialog = nullptr;
        QTRY_VERIFY((dialog = panel.findChild<sak::FileExplorerPropertiesDialog*>(
                         QStringLiteral("fileExplorerPropertiesDialog"))) != nullptr);
        auto* name = dialog->findChild<QLineEdit*>(QStringLiteral("fileExplorerPropertiesName"));
        auto* size = dialog->findChild<QLabel*>(QStringLiteral("fileExplorerPropertiesSize"));
        auto* tabs = dialog->findChild<QTabWidget*>(QStringLiteral("fileExplorerPropertiesTabs"));
        QVERIFY(name);
        QVERIFY(size);
        QVERIFY(tabs);
        QCOMPARE(name->text(), QStringLiteral("props.txt"));
        QTRY_VERIFY(size->text() != QStringLiteral("Calculating..."));

        // The Hashes tab computes lazily on first open; SHA-256 must match.
        QCOMPARE(tabs->count(), 2);
        tabs->setCurrentIndex(1);
        auto* sha =
            dialog->findChild<QLabel*>(QStringLiteral("fileExplorerPropertiesHash-SHA-256"));
        QVERIFY(sha);
        const QString expected = QString::fromLatin1(
            QCryptographicHash::hash(payload, QCryptographicHash::Sha256).toHex());
        QTRY_COMPARE_WITH_TIMEOUT(sha->text(), expected, 5000);
        // Review 2 (N15): "SHA-256" ended 5 px before its digest.
        const auto* sha_form = qobject_cast<QFormLayout*>(sha->parentWidget()->layout());
        QVERIFY(sha_form != nullptr);
        QVERIFY2(sha_form->horizontalSpacing() >= sak::ui::kSpacingLarge,
                 qPrintable(QString::number(sha_form->horizontalSpacing())));

        // Editing the name and accepting commits a rename through the bridge.
        name->setText(QStringLiteral("props2.txt"));
        dialog->accept();
        QVERIFY2(QTest::qWaitFor(
                     [&dir]() {
                         return QFile::exists(
                             QDir(dir.path()).filePath(QStringLiteral("props2.txt")));
                     },
                     5000),
                 "properties rename did not land");
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("props.txt"))));
    }

    void archiveServiceRoundTripsAndDetectsSingleRoot() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkpath(QStringLiteral("bundle/deep")));
        const auto writeFile = [](const QString& path, const QByteArray& data) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(data), data.size());
        };
        writeFile(root.filePath(QStringLiteral("bundle/inner.txt")),
                  QByteArrayLiteral("zip inner payload"));
        writeFile(root.filePath(QStringLiteral("bundle/deep/leaf.bin")),
                  QByteArrayLiteral("zip leaf \x00\x01 payload"));
        writeFile(root.filePath(QStringLiteral("loose.txt")), QByteArrayLiteral("loose payload"));

        // Files naming: one item -> its own name; several -> the parent folder.
        QCOMPARE(sak::FileExplorerArchiveService::archiveBaseName({QStringLiteral("bundle")},
                                                                  QStringLiteral("parent")),
                 QStringLiteral("bundle"));
        QCOMPARE(sak::FileExplorerArchiveService::archiveBaseName(
                     {QStringLiteral("a"), QStringLiteral("b")}, QStringLiteral("parent")),
                 QStringLiteral("parent"));

        // Round trip: folder + loose file -> zip -> extract -> byte compare.
        const QString zip = root.filePath(QStringLiteral("out.zip"));
        const auto compressed = sak::FileExplorerArchiveService::compressToZip(
            zip,
            {root.filePath(QStringLiteral("bundle")), root.filePath(QStringLiteral("loose.txt"))});
        QVERIFY2(compressed.ok, qPrintable(compressed.blockers.join(QStringLiteral("; "))));
        // Directories now count toward the entry total (B8-21), so this is the
        // wrapper "bundle" + inner.txt + the "deep" subdir + deep/leaf.bin +
        // loose.txt = 5 (was 3 when only files were counted).
        QCOMPARE(compressed.entries, 5);
        // Two top-level roots ("bundle", "loose.txt") -> not a single root.
        QVERIFY(!sak::FileExplorerArchiveService::hasSingleTopLevelRoot(zip, nullptr));

        const QString out = root.filePath(QStringLiteral("out"));
        const auto extracted = sak::FileExplorerArchiveService::extractZip(zip, out);
        QVERIFY2(extracted.ok, qPrintable(extracted.blockers.join(QStringLiteral("; "))));
        QFile leaf(QDir(out).filePath(QStringLiteral("bundle/deep/leaf.bin")));
        QVERIFY(leaf.open(QIODevice::ReadOnly));
        QCOMPARE(leaf.readAll(), QByteArrayLiteral("zip leaf \x00\x01 payload"));
        QFile loose(QDir(out).filePath(QStringLiteral("loose.txt")));
        QVERIFY(loose.open(QIODevice::ReadOnly));
        QCOMPARE(loose.readAll(), QByteArrayLiteral("loose payload"));

        // A zip holding only the folder IS single-rooted (smart extract flattens).
        const QString single = root.filePath(QStringLiteral("single.zip"));
        QVERIFY(sak::FileExplorerArchiveService::compressToZip(
                    single, {root.filePath(QStringLiteral("bundle"))})
                    .ok);
        QString detected_root;
        QVERIFY(sak::FileExplorerArchiveService::hasSingleTopLevelRoot(single, &detected_root));
        QCOMPARE(detected_root, QStringLiteral("bundle"));
    }

    void incompleteMoveMarksTransferEngineIncomplete() {
        // A tree deeper than the import bound cannot be copied whole: the copy now fails
        // (lane CAPFIX: never a copy with entries quietly dropped), and the engine still
        // reports it incomplete, so the move worker never deletes the intact source
        // (lastTransferComplete gates the delete).
        QTemporaryDir source;
        QTemporaryDir destination;
        QVERIFY(source.isValid());
        QVERIFY(destination.isValid());
        QString deep = QStringLiteral("root");
        for (int level = 0; level < 40; ++level) {
            deep += QStringLiteral("/d");
        }
        QVERIFY(QDir(source.path()).mkpath(deep));
        {
            QFile bottom(QDir(source.path()).filePath(deep + QStringLiteral("/leaf.txt")));
            QVERIFY(bottom.open(QIODevice::WriteOnly));
            QVERIFY(bottom.write("deep leaf") > 0);
        }

        const auto srcTarget = sak::FileManagementFileSystemBridge::localTarget(source.path());
        const auto dstTarget = sak::FileManagementFileSystemBridge::localTarget(destination.path());
        sak::FileExplorerTransferEngine engine(srcTarget, dstTarget, 0);
        sak::FileExplorerTransferItem item;
        item.source_path = QDir(source.path()).filePath(QStringLiteral("root"));
        item.destination_path = QDir(destination.path()).filePath(QStringLiteral("moved-root"));
        item.directory = true;
        QVERIFY(!engine.transferEntry(item));
        QVERIFY(!engine.lastTransferComplete());
        QVERIFY(QFileInfo(QDir(source.path()).filePath(QStringLiteral("root"))).isDir());

        // A complete copy (shallow tree) leaves the engine reporting complete.
        QTemporaryDir shallowSource;
        QVERIFY(shallowSource.isValid());
        {
            QFile flat(QDir(shallowSource.path()).filePath(QStringLiteral("flat.txt")));
            QVERIFY(flat.open(QIODevice::WriteOnly));
            QVERIFY(flat.write("flat") > 0);
        }
        sak::FileExplorerTransferEngine engine2(
            sak::FileManagementFileSystemBridge::localTarget(shallowSource.path()), dstTarget, 0);
        sak::FileExplorerTransferItem flatItem;
        flatItem.source_path = QDir(shallowSource.path()).filePath(QStringLiteral("flat.txt"));
        flatItem.destination_path = QDir(destination.path()).filePath(QStringLiteral("flat.txt"));
        QVERIFY(engine2.transferEntry(flatItem));
        QVERIFY(engine2.lastTransferComplete());
    }

    void replaceDeferredToTransferRemovesOccupantAtCopyTime() {
        // Replace no longer deletes destinations at collision-resolve time: the
        // engine removes the occupant right before the item's own copy and
        // resolves its kind authoritatively then (here a directory tree occupies
        // the path a file is landing on).
        QTemporaryDir source;
        QTemporaryDir destination;
        QVERIFY(source.isValid());
        QVERIFY(destination.isValid());
        {
            QFile payload(QDir(source.path()).filePath(QStringLiteral("a.txt")));
            QVERIFY(payload.open(QIODevice::WriteOnly));
            QVERIFY(payload.write("replacement payload") > 0);
        }
        const QString occupied = QDir(destination.path()).filePath(QStringLiteral("a.txt"));
        QVERIFY(QDir(destination.path()).mkpath(QStringLiteral("a.txt/nested")));
        {
            QFile child(occupied + QStringLiteral("/nested/child.bin"));
            QVERIFY(child.open(QIODevice::WriteOnly));
            QVERIFY(child.write("old") > 0);
        }

        sak::FileExplorerTransferEngine engine(
            sak::FileManagementFileSystemBridge::localTarget(source.path()),
            sak::FileManagementFileSystemBridge::localTarget(destination.path()),
            0);
        sak::FileExplorerTransferItem item;
        item.source_path = QDir(source.path()).filePath(QStringLiteral("a.txt"));
        item.destination_path = occupied;
        item.replace_destination = true;
        QVERIFY(engine.transferEntry(item));
        QVERIFY(QFileInfo(occupied).isFile());
        QFile out(occupied);
        QVERIFY(out.open(QIODevice::ReadOnly));
        QCOMPARE(out.readAll(), QByteArrayLiteral("replacement payload"));

        // An occupant that vanished between resolve and copy is not an error.
        sak::FileExplorerTransferItem vacant;
        vacant.source_path = item.source_path;
        vacant.destination_path = QDir(destination.path()).filePath(QStringLiteral("b.txt"));
        vacant.replace_destination = true;
        QVERIFY(engine.transferEntry(vacant));
        QVERIFY(QFileInfo(vacant.destination_path).isFile());
    }

    void replaceWarnsWhenItsStagedCopyCannotBeRemoved() {
        // A replace that fails after staging removes the staged copy. When that removal fails
        // too, the partial copy stays behind at an internal name: the user is told where, as
        // for a set-aside original, and the transfer's own failure stands unchanged.
        QTemporaryDir source;
        QTemporaryDir destination;
        QVERIFY(source.isValid());
        QVERIFY(destination.isValid());
        const QString source_dir = QDir(source.path()).filePath(QStringLiteral("tree"));
        QVERIFY(QDir().mkpath(source_dir));
        for (const char* name : {"a.txt", "b.txt"}) {
            QFile file(QDir(source_dir).filePath(QString::fromLatin1(name)));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("replacement payload") > 0);
        }
        const QString occupied = QDir(destination.path()).filePath(QStringLiteral("tree"));
        QVERIFY(QDir().mkpath(occupied));

        // Once the first file has landed in the staged copy, hold it open (Qt shares read and
        // write, not delete): the staged tree can then be neither moved into place nor removed.
        QFile held;
        QString staged_name;
        sak::FileManagementTransferObserver observer;
        observer.on_bytes = [&](qint64 /*delta*/) {
            const QStringList staged = QDir(destination.path())
                                           .entryList(QStringList{QStringLiteral(".sak-stage-*")},
                                                      QDir::Dirs | QDir::Hidden);
            if (held.isOpen() || staged.size() != 1) {
                return;
            }
            const QDir staged_dir(QDir(destination.path()).filePath(staged.first()));
            for (const QString& name : {QStringLiteral("a.txt"), QStringLiteral("b.txt")}) {
                if (QFileInfo::exists(staged_dir.filePath(name))) {  // committed, not a temp
                    held.setFileName(staged_dir.filePath(name));
                    staged_name = staged.first();
                    QVERIFY(held.open(QIODevice::ReadOnly));
                    return;
                }
            }
        };
        sak::FileExplorerTransferEngine engine(
            sak::FileManagementFileSystemBridge::localTarget(source.path()),
            sak::FileManagementFileSystemBridge::localTarget(destination.path()),
            0);
        sak::FileExplorerTransferItem item;
        item.source_path = source_dir;
        item.destination_path = occupied;
        item.directory = true;
        item.replace_destination = true;
        const bool transferred = engine.transferEntry(item, observer);
        QVERIFY(held.isOpen());

        QVERIFY(!transferred);
        QCOMPARE(engine.blockers(),
                 (QStringList{QStringLiteral("Could not move the replacement into place for tree; "
                                             "the original was left intact.")}));
        QCOMPARE(engine.warnings().size(), 1);
        const QString& warning = engine.warnings().first();
        QVERIFY2(warning.startsWith(
                     QStringLiteral("The partial copy staged for tree could not be removed")),
                 qPrintable(warning));
        QVERIFY2(warning.contains(staged_name), qPrintable(warning));
        QVERIFY(QFileInfo(occupied).isDir());         // the original, empty, is back in place
        QVERIFY(QDir(occupied).isEmpty());
        QVERIFY(QFileInfo::exists(held.fileName()));  // the warning tells the truth
        held.close();
    }

    void replaceCopyFailurePreservesOriginalDestination() {
        // B8-06: a Replace stages the copy and swaps it in only after it lands whole,
        // so a copy that fails (here: a missing source) must leave the ORIGINAL
        // destination byte-for-byte intact instead of destroying it up front.
        QTemporaryDir source;
        QTemporaryDir destination;
        QVERIFY(source.isValid());
        QVERIFY(destination.isValid());

        const QString occupied = QDir(destination.path()).filePath(QStringLiteral("keep.txt"));
        {
            QFile original(occupied);
            QVERIFY(original.open(QIODevice::WriteOnly));
            QVERIFY(original.write("precious original contents") > 0);
        }

        sak::FileExplorerTransferEngine engine(
            sak::FileManagementFileSystemBridge::localTarget(source.path()),
            sak::FileManagementFileSystemBridge::localTarget(destination.path()),
            0);
        sak::FileExplorerTransferItem item;
        // A source path that does not exist forces the copy leg to fail.
        item.source_path = QDir(source.path()).filePath(QStringLiteral("missing.txt"));
        item.destination_path = occupied;
        item.replace_destination = true;
        QVERIFY(!engine.transferEntry(item));  // the copy failed
        // Named exactly: a regression later in the replace chain (staging, backup, restore)
        // records one of five other blockers and passes the non-empty probe unchanged.
        QCOMPARE(engine.blockers(),
                 (QStringList{
                     QStringLiteral("Source is not a readable file: %1").arg(item.source_path)}));

        // The original destination survived untouched, and no staging/backup cruft
        // was left behind in the destination folder. (Read via a scoped handle so it
        // is closed before the next rename -- Windows will not move an open file.)
        QVERIFY(QFileInfo(occupied).isFile());
        {
            QFile survivor(occupied);
            QVERIFY(survivor.open(QIODevice::ReadOnly));
            QCOMPARE(survivor.readAll(), QByteArrayLiteral("precious original contents"));
        }
        const auto leftovers = QDir(destination.path())
                                   .entryList(QStringList{QStringLiteral(".sak-*")},
                                              QDir::Files | QDir::Dirs | QDir::Hidden);
        QVERIFY2(leftovers.isEmpty(), qPrintable(leftovers.join(QStringLiteral(", "))));

        // A same-kind Replace that succeeds still overwrites the destination whole.
        {
            QFile src(QDir(source.path()).filePath(QStringLiteral("new.txt")));
            QVERIFY(src.open(QIODevice::WriteOnly));
            QVERIFY(src.write("brand new contents") > 0);
        }
        sak::FileExplorerTransferItem good;
        good.source_path = QDir(source.path()).filePath(QStringLiteral("new.txt"));
        good.destination_path = occupied;
        good.replace_destination = true;
        QVERIFY2(engine.transferEntry(good),
                 qPrintable(engine.blockers().join(QStringLiteral(" | "))));
        {
            QFile replaced(occupied);
            QVERIFY(replaced.open(QIODevice::ReadOnly));
            QCOMPARE(replaced.readAll(), QByteArrayLiteral("brand new contents"));
        }
        const auto after = QDir(destination.path())
                               .entryList(QStringList{QStringLiteral(".sak-*")},
                                          QDir::Files | QDir::Dirs | QDir::Hidden);
        QVERIFY2(after.isEmpty(), qPrintable(after.join(QStringLiteral(", "))));
    }

    void replaceSiblingNamesAreUnguessableAndNeverClobberPlantedContent() {
        // R5 p9_filemgmt-5: the staging/backup siblings used to be named with a bare
        // per-engine counter (".sak-stage-<name>.0", ".sak-old-<name>.1"), so content
        // already sitting at those predictable paths was overwritten (a file), merged
        // into (a directory), or deleted by the cleanup. The names now carry system
        // entropy AND the staging name is claimed by an exclusive create, so anything
        // planted at the old predictable paths must survive a Replace untouched.
        QTemporaryDir source;
        QTemporaryDir destination;
        QVERIFY(source.isValid());
        QVERIFY(destination.isValid());
        const QDir dest_dir(destination.path());
        const auto write = [](const QString& path, const QByteArray& data) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(data), data.size());
        };
        write(QDir(source.path()).filePath(QStringLiteral("keep.txt")), "replacement payload");
        const QString occupied = dest_dir.filePath(QStringLiteral("keep.txt"));
        write(occupied, "original payload");

        // Plant at the exact paths the old sequence-only naming would have produced:
        // the staging sibling (seq 0) as a file and the set-aside sibling (seq 1) as a
        // directory holding a file, so both the overwrite and the merge/delete vector
        // are covered.
        const QString planted_stage = dest_dir.filePath(QStringLiteral(".sak-stage-keep.txt.0"));
        const QString planted_backup = dest_dir.filePath(QStringLiteral(".sak-old-keep.txt.1"));
        write(planted_stage, "victim stage payload");
        QVERIFY(dest_dir.mkpath(QStringLiteral(".sak-old-keep.txt.1/nested")));
        write(planted_backup + QStringLiteral("/nested/victim.bin"), "victim backup payload");

        sak::FileExplorerTransferEngine engine(
            sak::FileManagementFileSystemBridge::localTarget(source.path()),
            sak::FileManagementFileSystemBridge::localTarget(destination.path()),
            0);
        sak::FileExplorerTransferItem item;
        item.source_path = QDir(source.path()).filePath(QStringLiteral("keep.txt"));
        item.destination_path = occupied;
        item.replace_destination = true;
        QVERIFY2(engine.transferEntry(item),
                 qPrintable(engine.blockers().join(QStringLiteral(" | "))));

        // The Replace landed...
        {
            QFile replaced(occupied);
            QVERIFY(replaced.open(QIODevice::ReadOnly));
            QCOMPARE(replaced.readAll(), QByteArrayLiteral("replacement payload"));
        }
        // ...and neither planted entry was touched.
        {
            QFile survivor(planted_stage);
            QVERIFY2(survivor.open(QIODevice::ReadOnly), "planted staging file was destroyed");
            QCOMPARE(survivor.readAll(), QByteArrayLiteral("victim stage payload"));
        }
        {
            QFile survivor(planted_backup + QStringLiteral("/nested/victim.bin"));
            QVERIFY2(survivor.open(QIODevice::ReadOnly), "planted backup tree was destroyed");
            QCOMPARE(survivor.readAll(), QByteArrayLiteral("victim backup payload"));
        }
        // The engine's own siblings were cleaned up: only the planted pair remains.
        auto leftovers = dest_dir.entryList(QStringList{QStringLiteral(".sak-*")},
                                            QDir::Files | QDir::Dirs | QDir::Hidden);
        leftovers.sort();
        QCOMPARE(leftovers,
                 (QStringList{QStringLiteral(".sak-old-keep.txt.1"),
                              QStringLiteral(".sak-stage-keep.txt.0")}));
    }

    void compressRefusesToClobberExistingArchive() {
        // B8-07 (already remediated by B6-19/20 exclusive-create): compressToZip must
        // never truncate a file that already occupies the archive path, and its
        // remove-on-failure must never delete that pre-existing file. Certifies the
        // NewOnly guard so a re-Compress onto an existing name cannot destroy it.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        {
            QFile payload(root.filePath(QStringLiteral("payload.txt")));
            QVERIFY(payload.open(QIODevice::WriteOnly));
            QVERIFY(payload.write("to be archived") > 0);
        }

        // A precious file already sits where the archive would be written.
        const QString zip = root.filePath(QStringLiteral("out.zip"));
        const QByteArray precious = QByteArrayLiteral("PRECIOUS pre-existing archive bytes");
        {
            QFile existing(zip);
            QVERIFY(existing.open(QIODevice::WriteOnly));
            QCOMPARE(existing.write(precious), static_cast<qint64>(precious.size()));
        }

        const auto blocked = sak::FileExplorerArchiveService::compressToZip(
            zip, {root.filePath(QStringLiteral("payload.txt"))});
        QVERIFY(!blocked.ok);  // refused: the path is occupied
        // The NewOnly exclusive-create refusal specifically, not one of the three sibling
        // compress failures (inside-source-folder, writer status, add failure).
        QCOMPARE(blocked.blockers,
                 (QStringList{QStringLiteral("Could not create archive %1 (it already exists or "
                                             "is not writable).")
                                  .arg(zip)}));

        // The pre-existing file is byte-for-byte intact -- neither truncated by the
        // writer nor deleted by the failure cleanup.
        QVERIFY(QFileInfo(zip).isFile());
        QFile survivor(zip);
        QVERIFY(survivor.open(QIODevice::ReadOnly));
        QCOMPARE(survivor.readAll(), precious);
    }

    void extractRollsBackPartialTreeOnFailure() {
        // B8-08: when an entry aborts extraction, files written for earlier entries
        // must be rolled back so no half-extracted tree is left behind.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());

        // A zip whose first entry is valid and whose second aborts the extraction after the
        // first file has already landed.
        const QString zip = root.filePath(QStringLiteral("partial.zip"));
        {
            QZipWriter writer(zip);
            writer.addFile(QStringLiteral("good.txt"),
                           QByteArrayLiteral("landed then rolled back"));
            writer.addFile(QStringLiteral("../escape.txt"), QByteArrayLiteral("evil"));
            writer.close();
            QCOMPARE(writer.status(), QZipWriter::NoError);
        }

        const QString out = root.filePath(QStringLiteral("out"));
        const auto result = sak::FileExplorerArchiveService::extractZip(zip, out);
        QVERIFY(!result.ok);
        // What ACTUALLY aborts this extraction, pinned: QZipReader reports the second entry as
        // "escape.txt" -- the leading "../" is normalized away before any of our guards see it
        // -- so entryEscapesDestination never fires, and fileData() then misses the entry
        // stored under the raw name. The rollback this test exists for runs either way. The
        // absolute-path arm in extractRejectsZipSlipAndPerFileSizeBomb is the fixture that does
        // reach the traversal guard.
        QCOMPARE(result.blockers,
                 (QStringList{QStringLiteral(
                     "Extraction of entry escape.txt failed (corrupt or unsupported).")}));

        // good.txt was written first, then rolled back; nothing we created survives.
        QVERIFY(!QFileInfo(QDir(out).filePath(QStringLiteral("good.txt"))).exists());
        QVERIFY(!QFileInfo(root.filePath(QStringLiteral("escape.txt"))).exists());
        const auto leftover =
            QDir(out).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden);
        QVERIFY2(leftover.isEmpty(), qPrintable(leftover.join(QStringLiteral(", "))));
    }

    void extractRejectsOversizeCentralDirectoryBeforeMaterializing() {
        // B8-09: extractZip must bound the central directory before fileInfoList()
        // materializes it (~2-3x), so a zip whose EOCD claims a multi-GB central
        // directory is refused up front rather than allocated. Build a real zip and
        // tamper the EOCD "size of central directory" field to a huge value.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        const QString zip = root.filePath(QStringLiteral("huge_cd.zip"));
        {
            QZipWriter writer(zip);
            writer.addFile(QStringLiteral("a.txt"), QByteArrayLiteral("payload"));
            writer.close();
            QCOMPARE(writer.status(), QZipWriter::NoError);
        }

        QByteArray bytes;
        {
            QFile f(zip);
            QVERIFY(f.open(QIODevice::ReadOnly));
            bytes = f.readAll();
        }
        const int eocd = bytes.lastIndexOf(QByteArrayLiteral("PK\x05\x06"));
        QVERIFY(eocd >= 0);
        QVERIFY(eocd + 16 <= bytes.size());
        // Size of central directory is a LE uint32 at EOCD+12. Claim ~2 GiB.
        const quint32 huge = 0x7F'FF'FF'FFu;
        for (int i = 0; i < 4; ++i) {
            bytes[eocd + 12 + i] = static_cast<char>((huge >> (8 * i)) & 0xFF);
        }
        {
            QFile f(zip);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(f.write(bytes), static_cast<qint64>(bytes.size()));
        }

        const QString out = root.filePath(QStringLiteral("out"));
        const auto result = sak::FileExplorerArchiveService::extractZip(zip, out);
        QVERIFY(!result.ok);  // refused before materializing the central directory
        // The bound, with both numbers. If zipCentralDirectorySize regressed to -1 the code
        // reports "is not a readable zip archive." instead and the central-directory bound
        // this test exists for is never exercised.
        QCOMPARE(result.blockers,
                 (QStringList{QStringLiteral("%1 has a central directory too large to read (%2 "
                                             "bytes > %3 limit).")
                                  .arg(zip)
                                  .arg(2'147'483'647LL)
                                  .arg(64LL * 1024 * 1024)}));
        // Nothing was extracted.
        QVERIFY(!QFileInfo(QDir(out).filePath(QStringLiteral("a.txt"))).exists());
    }

    void extractRejectsEntryDeclaringOversizeUncompressed() {
        // B8-10: an entry whose DECLARED uncompressed size exceeds the per-file cap
        // must be refused before it is decompressed into RAM (QZipReader decodes each
        // entry whole into one QByteArray). Patch the central-directory record's
        // uncompressed-size field to ~2 GiB -- which the old 4 GiB cap would have let
        // through to a 2 GiB allocation.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        const QString zip = root.filePath(QStringLiteral("bigdecl.zip"));
        {
            QZipWriter writer(zip);
            writer.addFile(QStringLiteral("a.txt"), QByteArrayLiteral("small real payload"));
            writer.close();
            QCOMPARE(writer.status(), QZipWriter::NoError);
        }

        QByteArray bytes;
        {
            QFile f(zip);
            QVERIFY(f.open(QIODevice::ReadOnly));
            bytes = f.readAll();
        }
        // Central-directory file header: PK\x01\x02; uncompressed size is a LE uint32
        // at offset +24.
        const int cd = bytes.indexOf(QByteArrayLiteral("PK\x01\x02"));
        QVERIFY(cd >= 0);
        QVERIFY(cd + 28 <= bytes.size());
        const quint32 declared = 0x7F'00'00'00u;  // ~2.1 GiB, over the 512 MiB cap
        for (int i = 0; i < 4; ++i) {
            bytes[cd + 24 + i] = static_cast<char>((declared >> (8 * i)) & 0xFF);
        }
        {
            QFile f(zip);
            QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
            QCOMPARE(f.write(bytes), static_cast<qint64>(bytes.size()));
        }

        const QString out = root.filePath(QStringLiteral("out"));
        const auto result = sak::FileExplorerArchiveService::extractZip(zip, out);
        QVERIFY(!result.ok);  // refused before decoding into RAM
        // The size cap, naming the entry. The depth and symlink notices go to warnings, not
        // blockers, so this is the whole list.
        QCOMPARE(result.blockers,
                 (QStringList{QStringLiteral("Entry a.txt exceeds the extraction size limit.")}));
        QVERIFY(!QFileInfo(QDir(out).filePath(QStringLiteral("a.txt"))).exists());
    }

    // The fixture that actually reaches entryEscapesDestination. An ABSOLUTE entry name
    // survives QZipReader intact (unlike a leading "../", which it normalizes away), so this
    // is the only zip-slip shape the guard ever sees. The target sits inside the temp tree
    // beside the destination, so a regression writes somewhere harmless and still fails here.
    static void verifyAbsoluteEntryNameIsRefused(const QDir& root) {
        const QString abs_zip = root.filePath(QStringLiteral("abs_slip.zip"));
        const QString abs_target = root.filePath(QStringLiteral("escaped_abs.txt"));
        {
            QZipWriter writer(abs_zip);
            writer.addFile(abs_target, QByteArrayLiteral("owned"));
            writer.close();
            QCOMPARE(writer.status(), QZipWriter::NoError);
        }
        const auto refused = sak::FileExplorerArchiveService::extractZip(
            abs_zip, root.filePath(QStringLiteral("abs_out")));
        QVERIFY(!refused.ok);
        QCOMPARE(refused.blockers,
                 (QStringList{QStringLiteral("Refused entry %1 (path escapes the destination).")
                                  .arg(abs_target)}));
        QVERIFY(!QFile::exists(abs_target));
    }

    void extractRejectsZipSlipAndPerFileSizeBomb() {
        // The bounded extractor must fail closed on a path-traversal (zip-slip)
        // entry and on an entry declaring an oversize expansion, and must not
        // leave the destination populated when it rejects.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());

        // Hand-build a zip whose single entry name escapes the destination.
        const QString slip_zip = root.filePath(QStringLiteral("slip.zip"));
        {
            QZipWriter writer(slip_zip);
            writer.addFile(QStringLiteral("../escapee.txt"), QByteArrayLiteral("owned"));
            writer.close();
            QCOMPARE(writer.status(), QZipWriter::NoError);
        }
        const QString slip_out = root.filePath(QStringLiteral("slip_out"));
        const auto slip = sak::FileExplorerArchiveService::extractZip(slip_zip, slip_out);
        QVERIFY(!slip.ok);
        // Pinned to what a relative "../" fixture actually exercises. QZipReader normalizes the
        // name to "escapee.txt" before extractZipEntry sees it, so entryEscapesDestination is
        // NOT what refuses this archive -- fileData() misses the entry stored under the raw
        // name. The old non-empty probe read as proof of a traversal guard it never reached.
        QCOMPARE(slip.blockers,
                 (QStringList{QStringLiteral(
                     "Extraction of entry escapee.txt failed (corrupt or unsupported).")}));
        verifyAbsoluteEntryNameIsRefused(root);
        if (QTest::currentTestFailed()) {
            return;
        }
        // The traversal target next to the destination must never be written.
        QVERIFY(!QFile::exists(QDir(root.filePath(QStringLiteral("slip_out")))
                                   .filePath(QStringLiteral("../escapee.txt"))));
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("escapee.txt"))));

        // A well-formed archive still round-trips through the bounded path.
        const QString ok_zip = root.filePath(QStringLiteral("ok.zip"));
        {
            QFile probe(root.filePath(QStringLiteral("probe.txt")));
            QVERIFY(probe.open(QIODevice::WriteOnly));
            QVERIFY(probe.write("bounded round trip") > 0);
        }
        QVERIFY(sak::FileExplorerArchiveService::compressToZip(
                    ok_zip, {root.filePath(QStringLiteral("probe.txt"))})
                    .ok);
        const QString ok_out = root.filePath(QStringLiteral("ok_out"));
        const auto ok = sak::FileExplorerArchiveService::extractZip(ok_zip, ok_out);
        QVERIFY2(ok.ok, qPrintable(ok.blockers.join(QStringLiteral("; "))));
        QFile extracted(QDir(ok_out).filePath(QStringLiteral("probe.txt")));
        QVERIFY(extracted.open(QIODevice::ReadOnly));
        QCOMPARE(extracted.readAll(), QByteArrayLiteral("bounded round trip"));
    }

    void smartExtractHotkeyFlattensSingleRootArchive() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkpath(QStringLiteral("payload/deep")));
        {
            QFile file(root.filePath(QStringLiteral("payload/deep/leaf.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("smart extract payload") > 0);
        }
        // Single-root archive named differently from its root folder, so the
        // smart flatten is observable ("payload" appears, no "wrapped" folder).
        const QString zip = root.filePath(QStringLiteral("wrapped.zip"));
        QVERIFY(sak::FileExplorerArchiveService::compressToZip(
                    zip, {root.filePath(QStringLiteral("payload"))})
                    .ok);
        QVERIFY(QDir(root.filePath(QStringLiteral("payload"))).removeRecursively());

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("wrapped")) >= 0);
        QVERIFY(waitForListingQuiescence(table));
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();

        // Ctrl+Shift+E (Files DecompressArchiveHereSmart): the single-root
        // archive flattens - its root folder lands directly in the current dir.
        QVERIFY(selectRowStable(table, QStringLiteral("wrapped")));
        QTest::keyClick(table, Qt::Key_E, Qt::ControlModifier | Qt::ShiftModifier);
        const QString flattened = root.filePath(QStringLiteral("payload/deep/leaf.txt"));
        QVERIFY2(QTest::qWaitFor([&flattened]() { return QFile::exists(flattened); }, 5000),
                 "smart extract did not flatten the single-root archive");
        QVERIFY(!QDir(root.filePath(QStringLiteral("wrapped"))).exists());

        // The extract ran on the archive worker: the Files two-card pattern
        // leaves one terminal Success card ("Extracted \"{zip}\" to ...").
        QTRY_COMPARE(panel.statusCenterModel()->inProgressCount(), 0);
        QTRY_VERIFY(panel.statusCenterModel()->hasAnyItem());
        const auto* card = panel.statusCenterModel()->items().first();
        QCOMPARE(card->kind(), sak::FileExplorerStatusItemKind::Successful);
        // The prefix probe stops immediately before the destination, so an empty m_destination
        // -- the exact failure mode headerText() guards -- renders `to ""` and still passes.
        QCOMPARE(
            card->header(),
            QStringLiteral("Extracted \"wrapped.zip\" to \"%1\"").arg(QDir(dir.path()).dirName()));
    }

    void compressContextMenuRunsOnWorkerWithCompressCard() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        {
            QFile file(root.filePath(QStringLiteral("alpha.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("compress worker payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("alpha")) >= 0);
        QVERIFY(waitForListingQuiescence(table));

        // Files Compress > "Create alpha.zip" packs on the archive worker and
        // leaves a terminal Compress card pointing at the archive itself.
        QVERIFY(selectRowStable(table, QStringLiteral("alpha")));
        QVERIFY(triggerContextSubmenuAction(table->viewport(),
                                            QStringLiteral("fileExplorerCompressMenu"),
                                            QStringLiteral("Create ")));
        QTRY_VERIFY(panel.statusCenterModel()->hasAnyItem());
        // Files GenerateArchiveNameFromItems: a single item keeps its own
        // full name (extension included), so alpha.txt packs to alpha.txt.zip.
        const QString zip = root.filePath(QStringLiteral("alpha.txt.zip"));
        QVERIFY2(QTest::qWaitFor([&zip]() { return QFile::exists(zip); }, 5000),
                 "compress worker did not write the zip");
        QTRY_COMPARE(panel.statusCenterModel()->inProgressCount(), 0);
        QTRY_VERIFY(panel.statusCenterModel()->hasAnyItem());
        const auto* card = panel.statusCenterModel()->items().first();
        QCOMPARE(card->kind(), sak::FileExplorerStatusItemKind::Successful);
        QCOMPARE(card->header(), QStringLiteral("Compressed 1 item to \"alpha.txt.zip\""));
    }

    // Drives the sidebar context menu's "Reorder Sidebar Items..." into the
    // Files ReorderSidebarItemsDialog: swap the two pins and Save. Takes
    // parameters so QtTest does not run it as a test slot.
    void driveReorderFavoritesDialog(QListWidget* list, bool* dialog_driven) {
        QTimer::singleShot(0, [dialog_driven]() {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) {
                return;
            }
            QAction* reorder = nullptr;
            for (auto* action : menu->actions()) {
                if (action->objectName() == QStringLiteral("fileExplorerReorderSidebarItems")) {
                    reorder = action;
                    break;
                }
            }
            if (reorder && reorder->isEnabled()) {
                // Not a zero timer: the press queues what it does, and a zero timer would run
                // first.
                QTimer::singleShot(1, [dialog_driven]() {
                    auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
                    if (!dialog) {
                        return;
                    }
                    auto* items =
                        dialog->findChild<QListWidget*>(QStringLiteral("fileExplorerReorderList"));
                    auto* buttons = dialog->findChild<QDialogButtonBox*>(
                        QStringLiteral("fileExplorerReorderButtons"));
                    if (!items || !buttons || items->count() != 2) {
                        dialog->reject();
                        return;
                    }
                    items->insertItem(1, items->takeItem(0));
                    *dialog_driven = true;
                    buttons->button(QDialogButtonBox::Save)->click();
                });
                reorder->trigger();
                QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
            }
            menu->close();
        });
        const QPoint corner(4, list->viewport()->rect().bottom() - 4);
        QContextMenuEvent event(QContextMenuEvent::Mouse,
                                corner,
                                list->viewport()->mapToGlobal(corner));
        QApplication::sendEvent(list->viewport(), &event);
        QApplication::processEvents();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    }

    void sidebarCompactRailAndReorderDialogFollowFiles() {
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.setValue(QStringLiteral("FavoriteTargetIds"),
                          QStringList{QStringLiteral("disk:98:partition:8"),
                                      QStringLiteral("disk:97:partition:7")});
        settings.endGroup();
        settings.sync();

        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* sidebar = panel.findChild<sak::FileExplorerSidebar*>();
        auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(sidebar);
        QVERIFY(list);

        // Ctrl+B (Files ToggleSidebarAction): Expanded <-> the 56px icon-only
        // compact rail; the sidebar stays visible instead of hiding.
        panel.activateWindow();
        QTest::keyClick(&panel, Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(sidebar->isCompact());
        QVERIFY(sidebar->isVisible());
        QCOMPARE(sidebar->maximumWidth(), 56);
        QVERIFY(list->count() > 0);
        for (int row = 0; row < list->count(); ++row) {
            QVERIFY2(list->item(row)->text().isEmpty(), "compact rail row still shows text");
        }
        QTest::keyClick(&panel, Qt::Key_B, Qt::ControlModifier);
        QTRY_VERIFY(!sidebar->isCompact());
        bool any_text = false;
        for (int row = 0; row < list->count(); ++row) {
            any_text = any_text || !list->item(row)->text().isEmpty();
        }
        QVERIFY2(any_text, "expanded sidebar rows did not restore their text");

        bool dialog_driven = false;
        driveReorderFavoritesDialog(list, &dialog_driven);
        QVERIFY2(dialog_driven, "reorder dialog was not driven");
        sak::PortableSettings after;
        after.beginGroup(QStringLiteral("FileManagementExplorer"));
        QCOMPARE(after.value(QStringLiteral("FavoriteTargetIds")).toStringList(),
                 (QStringList{QStringLiteral("disk:97:partition:7"),
                              QStringLiteral("disk:98:partition:8")}));
    }

    void selectionCommandsCopyPathAndHiddenToggleFollowFiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        const auto writeText = [&root](const QString& name) {
            QFile file(root.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write("selection payload") > 0;
        };
        QVERIFY(writeText(QStringLiteral("a_sel.txt")));
        QVERIFY(writeText(QStringLiteral("b_sel.txt")));
        QVERIFY(writeText(QStringLiteral(".dot_hidden.txt")));

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("a_sel")) >= 0);
        QVERIFY(waitForListingQuiescence(table));

        // Files ToggleShowHiddenItemsAction (Ctrl+H): the dot file appears
        // and disappears with the toggle.
        QCOMPARE(table->model()->rowCount(), 2);
        panel.activateWindow();
        table->setFocus();
        QTest::keyClick(table, Qt::Key_H, Qt::ControlModifier);
        QTRY_COMPARE(table->model()->rowCount(), 3);
        QTest::keyClick(table, Qt::Key_H, Qt::ControlModifier);
        QTRY_COMPARE(table->model()->rowCount(), 2);

        // Files SelectAll (Ctrl+A) / InvertSelection (selection flyout) /
        // ClearSelection (Esc).
        QTest::keyClick(table, Qt::Key_A, Qt::ControlModifier);
        QTRY_COMPARE(table->selectionModel()->selectedRows().size(), 2);
        auto* selectionButton = child<QToolButton>(&panel, "fileExplorerSelectionButton");
        QVERIFY(selectionButton);
        QVERIFY(selectionButton->menu());
        selectionButton->menu()->popup(QPoint(10, 10));
        QApplication::processEvents();
        QAction* invert = actionStartingWith(selectionButton->menu(),
                                             QStringLiteral("Invert Selection"));
        QVERIFY(invert);
        invert->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        selectionButton->menu()->hide();
        QTRY_COMPARE(table->selectionModel()->selectedRows().size(), 0);
        QVERIFY(selectRowStable(table, QStringLiteral("a_sel")));
        QTest::keyClick(table, Qt::Key_Escape);
        QTRY_COMPARE(table->selectionModel()->selectedRows().size(), 0);

        // Files CopyItemPathAction (Ctrl+Shift+C) and the quoted variant
        // (Ctrl+Alt+C).
        QVERIFY(selectRowStable(table, QStringLiteral("a_sel")));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
        // The whole line: contains() passes on a truncated path, a wrong parent, or a second
        // leaked row, and the quote probes never look at what got quoted.
        const QString expected_path = root.filePath(QStringLiteral("a_sel.txt"));
        QTRY_COMPARE(QApplication::clipboard()->text(), expected_path);
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier | Qt::AltModifier);
        QTRY_COMPARE(QApplication::clipboard()->text(),
                     QStringLiteral("\"%1\"").arg(expected_path));
    }

    void armAutoDismissMessageBox(QString* captured_text) {
        auto* dismiss = new QTimer(this);
        dismiss->setInterval(50);
        connect(dismiss, &QTimer::timeout, this, [dismiss, captured_text]() {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                *captured_text = box->text();
                dismiss->stop();
                dismiss->deleteLater();
                box->accept();
            }
        });
        dismiss->start();
    }

    void newFolderOverExistingIsRefusedAndKeepsContents() {
        // New Folder uses mkpath, which succeeds on an existing folder; without a
        // guard it journals a CreateNew whose undo would recycle the pre-existing
        // folder. The guard must refuse the create and leave the folder intact.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkpath(QStringLiteral("New Folder")));
        const QString keeper = root.filePath(QStringLiteral("New Folder/keep.txt"));
        {
            QFile file(keeper);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("must survive") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("New Folder")) >= 0);
        QVERIFY(waitForListingQuiescence(table));

        // Ctrl+Shift+N auto-accepts the default name "New Folder", which already
        // exists; the guard should warn and refuse.
        QString input_label;
        QString warning_text;
        armAutoAcceptInputDialog(&input_label);
        armAutoDismissMessageBox(&warning_text);
        panel.activateWindow();
        table->setFocus();
        QTest::keyClick(table, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        // The OTHER branch of the same guard -- "Could not verify whether %1 already exists
        // here; nothing was created." -- also contains the fragment, so a destinationEntryKind()
        // regression returning Unknown (which refuses genuinely vacant paths too) passed today.
        QTRY_COMPARE(warning_text, QStringLiteral("An item named New Folder already exists here."));

        // The pre-existing folder and its file are untouched, and an undo has
        // nothing to remove (no CreateNew was journaled).
        QVERIFY(QFileInfo(keeper).isFile());
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QTest::keyClick(table, Qt::Key_Z, Qt::ControlModifier);
        QApplication::processEvents();
        QVERIFY2(QFileInfo(keeper).isFile(), "undo deleted a pre-existing folder");
    }

    void createFolderWithSelectionSwallowsSelection() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        {
            QFile file(root.filePath(QStringLiteral("move_me.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("swallow payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("move_me")) >= 0);
        QVERIFY(waitForListingQuiescence(table));

        // Files CreateFolderWithSelectionAction: the prompt (auto-accepted
        // default "New folder") creates the folder and moves the selection
        // into it through the same-target kernel.
        QVERIFY(selectRowStable(table, QStringLiteral("move_me")));
        QString input_label;
        armAutoAcceptInputDialog(&input_label);
        QVERIFY(triggerContextMenuActionStartingWith(
            table->viewport(), QStringLiteral("Create Folder with Selection")));
        const QString moved = root.filePath(QStringLiteral("New folder/move_me.txt"));
        QTRY_VERIFY2(QFile::exists(moved), "selection was not moved into the new folder");
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("move_me.txt"))));
    }

    // The Files sort-flyout placement radios (folders first / files first /
    // together) reorder the fixture (mmm_folder, aaa.txt, zzz.txt) live.
    // Takes parameters so QtTest does not run it as a test slot.
    void verifySortPlacementRadios(sak::FileManagementExplorerPanel& panel, QTableView* table) {
        const auto rowText = [table](const int row) {
            return table->model()->index(row, 0).data(Qt::DisplayRole).toString();
        };
        // Files default placement: folders before files.
        QCOMPARE(rowText(0), QStringLiteral("mmm_folder"));
        auto* sortButton = child<QToolButton>(&panel, "fileExplorerSortButton");
        QVERIFY(sortButton);
        QVERIFY(sortButton->menu());
        // The flyout rebuilds on aboutToShow, so pop it up before reading.
        const auto sortMenuAction = [sortButton](const QString& prefix) {
            sortButton->menu()->popup(QPoint(10, 10));
            QApplication::processEvents();
            QAction* action = actionStartingWith(sortButton->menu(), prefix);
            sortButton->menu()->hide();
            return action;
        };
        QAction* files_first = sortMenuAction(QStringLiteral("Sort files first"));
        QVERIFY(files_first);
        files_first->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QTRY_COMPARE(rowText(2), QStringLiteral("mmm_folder"));
        QAction* together = sortMenuAction(QStringLiteral("Sort files and folders together"));
        QVERIFY(together);
        together->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QTRY_COMPARE(rowText(1), QStringLiteral("mmm_folder"));
        QAction* folders_first = sortMenuAction(QStringLiteral("Sort folders first"));
        QVERIFY(folders_first);
        folders_first->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QTRY_COMPARE(rowText(0), QStringLiteral("mmm_folder"));
    }

    void initialListingIsSortedByNameAscending() {
        // Files SortOption default: Name ascending with folders first, before
        // the user ever touches a header or the sort flyout (A/B screenshot
        // pass caught the listing in raw enumeration order).
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkdir(QStringLiteral("nnn_dir")));
        const auto writeText = [&root](const QString& name) {
            QFile file(root.filePath(name));
            return file.open(QIODevice::WriteOnly) && file.write("sorted payload") > 0;
        };
        QVERIFY(writeText(QStringLiteral("zzz.txt")));
        QVERIFY(writeText(QStringLiteral("aaa.txt")));

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("aaa")) >= 0);
        const auto rowText = [table](const int row) {
            return table->model()->index(row, 0).data(Qt::DisplayRole).toString();
        };
        QVERIFY2(rowText(0).startsWith(QStringLiteral("nnn_dir")), qPrintable(rowText(0)));
        QVERIFY2(rowText(1).startsWith(QStringLiteral("aaa")), qPrintable(rowText(1)));
        QVERIFY2(rowText(2).startsWith(QStringLiteral("zzz")), qPrintable(rowText(2)));
    }

    void newFileCreatesEmptyAndSortPlacementReorders() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkdir(QStringLiteral("mmm_folder")));
        const auto writeText = [&root](const QString& name) {
            QFile file(root.filePath(name));
            if (!file.open(QIODevice::WriteOnly)) {
                return false;
            }
            return file.write("placement payload") > 0;
        };
        QVERIFY(writeText(QStringLiteral("aaa.txt")));
        QVERIFY(writeText(QStringLiteral("zzz.txt")));

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("aaa")) >= 0);
        QVERIFY(waitForListingQuiescence(table));

        verifySortPlacementRadios(panel, table);
        if (QTest::currentTestFailed()) {
            return;
        }

        // New > New File (Files' CreateFileAction): name prompt (auto-accepted
        // default "New File"), then an empty file lands through the bridge.
        table->clearSelection();
        QString input_label;
        armAutoAcceptInputDialog(&input_label);
        const QPoint empty_spot(table->viewport()->rect().center().x(),
                                table->viewport()->rect().bottom() - 4);
        QVERIFY(triggerContextSubmenuAction(table->viewport(),
                                            QStringLiteral("fileExplorerContextNewMenu"),
                                            QStringLiteral("New File"),
                                            empty_spot));
        const QString created = root.filePath(QStringLiteral("New File"));
        QTRY_VERIFY(QFileInfo::exists(created));
        QCOMPARE(QFileInfo(created).size(), qint64(0));
    }

    void itemContextMenuFollowsFilesOrder() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            QFile file(QDir(dir.path()).filePath(QStringLiteral("menu_probe.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("menu probe") > 0);
        }
        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("menu_probe")) >= 0);
        QVERIFY(waitForListingQuiescence(table));
        QVERIFY(selectRowStable(table, QStringLiteral("menu_probe")));

        // Files ContentPageContextFlyoutFactory order for a selection: these
        // anchors must appear in this exact relative order.
        const QStringList actions = collectContextMenuTexts(table->viewport());
        const QStringList anchors = {QStringLiteral("Open"),
                                     QStringLiteral("Cut"),
                                     QStringLiteral("Copy"),
                                     QStringLiteral("Rename"),
                                     QStringLiteral("Delete"),
                                     QStringLiteral("Properties"),
                                     QStringLiteral("Tags"),
                                     QStringLiteral("Edit in Notepad"),
                                     QStringLiteral("Open in Terminal"),
                                     QStringLiteral("Preview")};
        int cursor = -1;
        for (const QString& anchor : anchors) {
            int found = -1;
            for (int index = cursor + 1; index < actions.size(); ++index) {
                if (actions.at(index).startsWith(anchor)) {
                    found = index;
                    break;
                }
            }
            QVERIFY2(found > cursor,
                     qPrintable(QStringLiteral("anchor '%1' out of order in: %2")
                                    .arg(anchor, actions.join(QStringLiteral(" | ")))));
            cursor = found;
        }
        // Background-only groups never leak into the selection menu.
        QVERIFY(!containsTextStartingWith(actions, QStringLiteral("Layout")));
        QVERIFY(!containsTextStartingWith(actions, QStringLiteral("Sort by")));
    }

    void responsiveLayoutCollapsesAtNarrowWidth() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(680, 640);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* details = child<QWidget>(&panel, "fileExplorerInfoPane");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(details);
        QVERIFY(table);
        QApplication::processEvents();

        QResizeEvent narrowResize(QSize(680, 640), panel.size());
        QApplication::sendEvent(&panel, &narrowResize);
        QApplication::processEvents();

        QVERIFY(!targetList->isVisible());
        QVERIFY(!details->isVisible());
        QVERIFY(table->isVisible());
        captureBaseline(&panel, QStringLiteral("narrow"));

        // Files adaptive triggers restore both panes once the shell widens
        // again (a transient narrow resize must not hide them for good).
        panel.resize(1200, 640);
        QApplication::processEvents();
        QVERIFY(targetList->isVisible());
        QVERIFY(details->isVisible());

        // The info-pane toggle is a user preference: once switched off it
        // stays off through adaptive resizes (Files IsInfoPaneEnabled).
        auto* detailsToggle = child<QPushButton>(&panel, "fileExplorerDetailsToggleButton");
        QVERIFY(detailsToggle);
        detailsToggle->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QVERIFY(!details->isVisible());
        panel.resize(1300, 640);
        QApplication::processEvents();
        QVERIFY(!details->isVisible());
        detailsToggle->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QVERIFY(details->isVisible());
    }

    void paneStateLabelTracksLoadingEmptyAndError() {
        sak::FileExplorerPane pane;
        pane.resize(800, 500);
        pane.show();
        QVERIFY(QTest::qWaitForWindowExposed(&pane));

        auto* state = child<QLabel>(&pane, "fileExplorerStateLabel");
        QVERIFY(state);
        QVERIFY(!state->isVisible());

        pane.showLoadingState(QStringLiteral("Loading /fixture..."));
        QVERIFY(state->isVisible());
        QCOMPARE(state->text(), QStringLiteral("Loading /fixture..."));

        pane.showEmptyState(QStringLiteral("This folder is empty."));
        QVERIFY(state->isVisible());
        QCOMPARE(state->text(), QStringLiteral("This folder is empty."));

        pane.showErrorState(QStringLiteral("Listing failed."));
        QVERIFY(state->isVisible());
        QCOMPARE(state->text(), QStringLiteral("Listing failed."));

        pane.showReadyState();
        QVERIFY(!state->isVisible());
    }

    void detailsColumnResizePersists() {
        QCoreApplication::setOrganizationName(QStringLiteral("SAKUtilityTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FileExplorerPanelTests"));
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
        settings.remove(QString());
        settings.endGroup();

        sak::FileExplorerItemModel source;
        source.setEntries({testEntry(QStringLiteral("Docs"), true),
                           testEntry(QStringLiteral("note.txt"), false)});
        sak::FileExplorerSortFilterModel proxy;
        proxy.setSourceModel(&source);

        {
            sak::FileExplorerDetailsView view;
            view.setModel(&proxy);
            view.resize(900, 400);
            view.show();
            QVERIFY(QTest::qWaitForWindowExposed(&view));
            QCOMPARE(view.model()->columnCount(),
                     static_cast<int>(sak::FileExplorerItemModel::ColumnCount));
            // Name takes what the other columns leave (review 5, Z9), so a width the technician
            // gives one of them is what is kept.
            view.horizontalHeader()->resizeSection(sak::FileExplorerItemModel::SizeColumn, 121);
            QCOMPARE(view.columnWidth(sak::FileExplorerItemModel::SizeColumn), 121);
            view.saveColumnState();
        }
        sak::PortableSettings savedSettings;
        savedSettings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
        const QVariantList savedWidths =
            savedSettings.value(QStringLiteral("ColumnWidths")).toList();
        savedSettings.endGroup();
        QVERIFY(!savedWidths.isEmpty());
        QCOMPARE(savedWidths.at(sak::FileExplorerItemModel::SizeColumn).toInt(), 121);

        sak::FileExplorerDetailsView restored;
        restored.setModel(&proxy);
        restored.resize(900, 400);
        restored.show();
        QVERIFY(QTest::qWaitForWindowExposed(&restored));
        QCOMPARE(restored.columnWidth(sak::FileExplorerItemModel::SizeColumn), 121);
        QCOMPARE(restored.horizontalHeader()->length(), restored.viewport()->width());

        settings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
        settings.remove(QString());
        settings.endGroup();
    }

    // Review 5 (Z9): side by side with the details pane open, each pane was about 320 px and Type,
    // Size and Modified sat past its edge. A narrow view drops the least needed columns, Tags first
    // and Type last, keeps Name readable and every shown column inside it, takes them back when it
    // widens, and never saves a column it dropped for room as hidden.
    void narrowDetailsDropColumnsAndTakeThemBack() {
        QCoreApplication::setOrganizationName(QStringLiteral("SAKUtilityTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FileExplorerPanelTests"));
        const auto clear = []() {
            sak::PortableSettings settings;
            settings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
            settings.remove(QString());
            settings.endGroup();
        };
        clear();
        const auto cleanup = qScopeGuard(clear);
        using Model = sak::FileExplorerItemModel;
        Model source;
        source.setEntries({testEntry(QStringLiteral("Docs"), true),
                           testEntry(QStringLiteral("note.txt"), false)});
        sak::FileExplorerSortFilterModel proxy;
        proxy.setSourceModel(&source);
        sak::FileExplorerDetailsView view;
        view.setModel(&proxy);
        view.resize(320, 400);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCoreApplication::processEvents();
        QVERIFY(view.horizontalHeader()->length() <= view.viewport()->width());
        QVERIFY(view.columnWidth(Model::NameColumn) >= 160);
        QVERIFY(view.isColumnHidden(Model::TagsColumn));
        QVERIFY(!view.isColumnHidden(Model::TypeColumn));
        view.saveColumnState();

        view.resize(1000, 400);
        QCoreApplication::processEvents();
        for (const int column :
             {Model::TypeColumn, Model::SizeColumn, Model::ModifiedColumn, Model::TagsColumn}) {
            QVERIFY2(!view.isColumnHidden(column), qPrintable(QString::number(column)));
        }
        QVERIFY(view.columnsDroppedForRoom().isEmpty());

        // Saved while narrow, restored wide: every column the technician chose is back.
        sak::FileExplorerDetailsView restored;
        restored.setModel(&proxy);
        restored.resize(1000, 400);
        restored.show();
        QVERIFY(QTest::qWaitForWindowExposed(&restored));
        QCoreApplication::processEvents();
        QVERIFY(!restored.isColumnHidden(Model::TagsColumn));
        QVERIFY(!restored.isColumnHidden(Model::ModifiedColumn));
    }

    // The last column, which the header stretches, was counted at its stretched width: in a wide
    // window Tags kept the spare room, empty, and Name stayed at its least and cut its names
    // (screen check, 2027-01-01). What the other columns do not need is Name's, the owner's column
    // rule.
    void aWiderWindowGivesItsRoomToTheName() {
        QCoreApplication::setOrganizationName(QStringLiteral("SAKUtilityTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FileExplorerPanelTests"));
        clearDetailsViewSettings();
        const auto cleanup = qScopeGuard(&clearDetailsViewSettings);
        using Model = sak::FileExplorerItemModel;
        Model source;
        source.setEntries({testEntry(QStringLiteral("Docs"), true),
                           testEntry(QStringLiteral("note.txt"), false)});
        sak::FileExplorerSortFilterModel proxy;
        proxy.setSourceModel(&source);
        sak::FileExplorerDetailsView view;
        view.setModel(&proxy);
        view.resize(1000, 400);
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCoreApplication::processEvents();
        QVERIFY(view.columnsDroppedForRoom().isEmpty());
        const int name = view.columnWidth(Model::NameColumn);
        const int tags = view.columnWidth(Model::TagsColumn);
        view.resize(1600, 400);
        QCoreApplication::processEvents();
        QVERIFY2(view.columnWidth(Model::NameColumn) >= name + 590 &&
                     view.columnWidth(Model::TagsColumn) <= tags + 10,
                 qPrintable(QStringLiteral("600 px wider: Name %1 to %2, Tags %3 to %4")
                                .arg(name)
                                .arg(view.columnWidth(Model::NameColumn))
                                .arg(tags)
                                .arg(view.columnWidth(Model::TagsColumn))));
        QCOMPARE(view.horizontalHeader()->length(), view.viewport()->width());
    }

    // The first nightly's ASan job: opening pane B asserted in QHeaderViewPrivate::resizeSections,
    // QList::takeFirst on an empty list (undefined behavior in Release). The header's layout pass
    // queues a size for each column shown when it starts, then emits sectionResized as it goes. A
    // column hidden since the last pass still holds its width, so the pass zeroes it and emits for
    // it too. The view refitted from that signal and showed columns it had dropped for room, and
    // the pass then met a shown column it had queued no size for. Both tests below force that pass
    // with only the view's own calls. No sectionResized emission may change which columns show,
    // and the refit must still land once events run.

    // The splitter's sequence: it resizes a new pane several times with no event loop between.
    // Narrowed until Name's width comes out unchanged, the fit's last hide is left to Qt's posted
    // pass, and the next, wider resize runs that pass from FileExplorerDetailsView::resizeEvent.
    void splitterResizesNeverChangeColumnsInsideTheHeaderPass() {
        QCoreApplication::setOrganizationName(QStringLiteral("SAKUtilityTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FileExplorerPanelTests"));
        clearDetailsViewSettings();
        const auto cleanup = qScopeGuard(&clearDetailsViewSettings);
        using Model = sak::FileExplorerItemModel;
        Model source;
        source.setEntries({testEntry(QStringLiteral("Docs"), true),
                           testEntry(QStringLiteral("note.txt"), false)});
        sak::FileExplorerSortFilterModel proxy;
        proxy.setSourceModel(&source);

        // A child view: its resizes are delivered at once, as the splitter's are.
        QWidget host;
        host.resize(1200, 500);
        auto* view = new sak::FileExplorerDetailsView(&host);
        view->setModel(&proxy);
        view->setGeometry(0, 0, 1000, 400);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        QCoreApplication::processEvents();
        QVERIFY(view->columnsDroppedForRoom().isEmpty());

        HeaderPassProbe probe;
        probe.view = view;
        const QMetaObject::Connection connection =
            connect(view->horizontalHeader(),
                    &QHeaderView::sectionResized,
                    &host,
                    [&probe](int section, int /*old_size*/, int new_size) {
                        probe.onSectionResized(section, new_size);
                    });
        const auto disconnect = qScopeGuard([&connection]() { QObject::disconnect(connection); });

        // Narrow: Tags, Modified and Size drop, and Name takes what Type leaves.
        view->resize(320, 400);
        QVERIFY(view->isColumnHidden(Model::TagsColumn));
        QVERIFY(!view->isColumnHidden(Model::TypeColumn));
        const int name_width = view->columnWidth(Model::NameColumn);
        const int frame = view->width() - view->viewport()->width();
        // Narrower, to exactly Name's width: Type drops too and Name keeps its width.
        view->resize(name_width + frame, 400);
        QVERIFY(view->isColumnHidden(Model::TypeColumn));
        probe.arm();
        view->resize(1000, 400);
        probe.armed = false;
        verifyNoColumnChangedInsideThePass(probe);
        if (QTest::currentTestFailed()) {
            return;
        }

        QCoreApplication::processEvents();
        for (const int column :
             {Model::TypeColumn, Model::SizeColumn, Model::ModifiedColumn, Model::TagsColumn}) {
            QVERIFY2(!view->isColumnHidden(column), qPrintable(QString::number(column)));
            QVERIFY2(view->columnWidth(column) > 0, qPrintable(QString::number(column)));
        }
        QVERIFY(view->columnsDroppedForRoom().isEmpty());
        QVERIFY(view->columnWidth(Model::NameColumn) >= 160);
        QCOMPARE(view->horizontalHeader()->length(), view->viewport()->width());
    }

    // The header menu's sequence in a narrow pane: hiding a column frees room, and saving the
    // layout queries the header, which runs Qt's pass for that hide at once.
    void hidingAColumnInANarrowPaneNeverChangesColumnsInsideTheHeaderPass() {
        QCoreApplication::setOrganizationName(QStringLiteral("SAKUtilityTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FileExplorerPanelTests"));
        clearDetailsViewSettings();
        const auto cleanup = qScopeGuard(&clearDetailsViewSettings);
        using Model = sak::FileExplorerItemModel;
        Model source;
        source.setEntries({testEntry(QStringLiteral("Docs"), true),
                           testEntry(QStringLiteral("note.txt"), false)});
        sak::FileExplorerSortFilterModel proxy;
        proxy.setSourceModel(&source);

        QWidget host;
        host.resize(1200, 500);
        auto* view = new sak::FileExplorerDetailsView(&host);
        view->setModel(&proxy);
        view->setGeometry(0, 0, 320, 400);
        host.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host));
        QCoreApplication::processEvents();
        QVERIFY(view->isColumnHidden(Model::SizeColumn));
        QVERIFY(!view->isColumnHidden(Model::TypeColumn));

        HeaderPassProbe probe;
        probe.view = view;
        const QMetaObject::Connection connection =
            connect(view->horizontalHeader(),
                    &QHeaderView::sectionResized,
                    &host,
                    [&probe](int section, int /*old_size*/, int new_size) {
                        probe.onSectionResized(section, new_size);
                    });
        const auto disconnect = qScopeGuard([&connection]() { QObject::disconnect(connection); });

        // What the header menu's Type toggle does first: hide it, then save the layout.
        view->setColumnHidden(Model::TypeColumn, true);
        probe.arm();
        view->saveColumnState();
        probe.armed = false;
        verifyNoColumnChangedInsideThePass(probe);
        if (QTest::currentTestFailed()) {
            return;
        }

        // Then it refits: Type's width is room again, so Size comes back.
        view->fitNameColumn();
        QCoreApplication::processEvents();
        QVERIFY(view->isColumnHidden(Model::TypeColumn));
        QVERIFY(!view->isColumnHidden(Model::SizeColumn));
        QVERIFY(view->columnWidth(Model::SizeColumn) > 0);
        QVERIFY(view->columnWidth(Model::NameColumn) >= 160);
    }

    // Dual pane: every pane's details view saves and restores the one layout. A column the
    // technician hides in one pane stays hidden in the other, which had dropped it for room, once
    // that pane is shown again and has room; it came back on that pane's next refit (2026-12-02).
    void aColumnHiddenInOnePaneStaysHiddenInTheOther() {
        QCoreApplication::setOrganizationName(QStringLiteral("SAKUtilityTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FileExplorerPanelTests"));
        clearDetailsViewSettings();
        const auto cleanup = qScopeGuard(&clearDetailsViewSettings);
        using Model = sak::FileExplorerItemModel;
        Model source;
        source.setEntries({testEntry(QStringLiteral("Docs"), true),
                           testEntry(QStringLiteral("note.txt"), false)});
        sak::FileExplorerSortFilterModel proxy;
        proxy.setSourceModel(&source);

        // Pane B, narrow: Tags drops for room.
        QWidget host_b;
        host_b.resize(1200, 500);
        auto* pane_b = new sak::FileExplorerDetailsView(&host_b);
        pane_b->setModel(&proxy);
        pane_b->setGeometry(0, 0, 320, 400);
        host_b.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host_b));
        QCoreApplication::processEvents();
        QVERIFY(pane_b->columnsDroppedForRoom().contains(Model::TagsColumn));
        pane_b->saveColumnState();

        // Pane A, wide, restores that layout: the columns pane B dropped for room show again.
        // Then the technician hides Tags through pane A's header column menu.
        QWidget host_a;
        host_a.resize(1200, 500);
        auto* pane_a = new sak::FileExplorerDetailsView(&host_a);
        pane_a->setModel(&proxy);
        pane_a->setGeometry(0, 0, 1000, 400);
        host_a.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host_a));
        QCoreApplication::processEvents();
        QVERIFY2(!pane_a->isColumnHidden(Model::TagsColumn) &&
                     !pane_a->isColumnHidden(Model::ModifiedColumn),
                 "a column in the saved dropped-for-room list did not show again on restore");
        QVERIFY2(untickHeaderMenuEntry(pane_a->horizontalHeader(), QStringLiteral("Tags")),
                 "Tags was not a ticked entry of pane A's column menu");
        QVERIFY(pane_a->isColumnHidden(Model::TagsColumn));

        // Pane B is shown again, as a tab or dual-pane switch shows it, and then has room: the
        // columns it dropped for room come back, and Tags, hidden by the technician, does not.
        host_b.hide();
        host_b.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host_b));
        QCoreApplication::processEvents();
        pane_b->resize(1000, 400);
        QCoreApplication::processEvents();
        QVERIFY2(pane_b->isColumnHidden(Model::TagsColumn), "Tags came back in pane B");
        QVERIFY2(!pane_b->isColumnHidden(Model::ModifiedColumn),
                 "pane B did not show a column it had dropped for room once it had room");

        // Pane A, shown again, restores the layout pane B saved last.
        host_a.hide();
        host_a.show();
        QVERIFY(QTest::qWaitForWindowExposed(&host_a));
        QCoreApplication::processEvents();
        QVERIFY2(pane_a->isColumnHidden(Model::TagsColumn), "Tags came back in pane A");
    }

    // With a saved layout, as the product nearly always has one: a view resized narrow before its
    // first show drops columns for room before its show restores that layout, and takes them back
    // once it has room again, while a column the saved layout hides stays hidden.
    void narrowViewWithASavedLayoutDropsColumnsAndTakesThemBack() {
        QCoreApplication::setOrganizationName(QStringLiteral("SAKUtilityTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FileExplorerPanelTests"));
        clearDetailsViewSettings();
        const auto cleanup = qScopeGuard(&clearDetailsViewSettings);
        using Model = sak::FileExplorerItemModel;
        Model source;
        source.setEntries({testEntry(QStringLiteral("Docs"), true),
                           testEntry(QStringLiteral("note.txt"), false)});
        sak::FileExplorerSortFilterModel proxy;
        proxy.setSourceModel(&source);
        {
            // The saved layout: the default columns shown, none dropped, the opt-in ones hidden.
            sak::FileExplorerDetailsView wide;
            wide.setModel(&proxy);
            wide.resize(1000, 400);
            wide.show();
            QVERIFY(QTest::qWaitForWindowExposed(&wide));
            QCoreApplication::processEvents();
            QVERIFY(wide.columnsDroppedForRoom().isEmpty());
            QVERIFY(wide.isColumnHidden(Model::CreatedColumn));
            wide.saveColumnState();
        }

        sak::FileExplorerDetailsView view;
        view.setModel(&proxy);
        view.resize(320, 400);  // before its first show
        view.show();
        QVERIFY(QTest::qWaitForWindowExposed(&view));
        QCoreApplication::processEvents();
        const QSet<int> dropped = view.columnsDroppedForRoom();
        QVERIFY2(dropped.contains(Model::TagsColumn), "a narrow view dropped nothing for room");
        for (const int column : dropped) {
            QVERIFY2(view.isColumnHidden(column), qPrintable(QString::number(column)));
        }

        view.resize(1000, 400);
        QCoreApplication::processEvents();
        for (const int column : dropped) {
            QVERIFY2(
                !view.isColumnHidden(column),
                qPrintable(
                    QStringLiteral("column %1 dropped for room did not come back").arg(column)));
        }
        QVERIFY(view.columnsDroppedForRoom().isEmpty());
        QVERIFY2(view.isColumnHidden(Model::CreatedColumn),
                 "a column the saved layout hides came back with the room");
    }

    void doubleClickDirectoryOpensFolderWhenAvailable() {
        const QDir root(deterministicLocalRoot().path());
        QVERIFY(root.mkpath(QStringLiteral("double-click-target")));
        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(table);
        QVERIFY(pathEdit);
        QVERIFY(targetList);
        QVERIFY2(firstTargetRow(targetList) >= 0,
                 "Injected temporary local target row is missing.");

        QTRY_VERIFY(table->model() && table->model()->rowCount() > 0);
        int directoryRow = -1;
        for (int row = 0; row < table->model()->rowCount(); ++row) {
            const QModelIndex index = table->model()->index(row,
                                                            sak::FileExplorerItemModel::NameColumn);
            if (index.data(sak::FileExplorerItemModel::EntryDirectoryRole).toBool()) {
                directoryRow = row;
                break;
            }
        }
        QVERIFY2(directoryRow >= 0,
                 "Injected temporary local target did not expose its directory fixture.");

        const QString beforePath = pathEdit->text();
        const QModelIndex index = table->model()->index(directoryRow,
                                                        sak::FileExplorerItemModel::NameColumn);
        table->selectRow(directoryRow);
        QVERIFY(QMetaObject::invokeMethod(
            &panel, "onItemDoubleClicked", Qt::DirectConnection, Q_ARG(QModelIndex, index)));
        QTRY_VERIFY(pathEdit->text() != beforePath);
    }

    void shortcutsRefreshAndToggleDetailsWithoutLosingPath() {
        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* details = child<QWidget>(&panel, "fileExplorerInfoPane");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(details);
        QVERIFY2(firstTargetRow(targetList) >= 0,
                 "Injected temporary local target row is missing.");

        const QString beforePath = pathEdit->text();
        panel.setFocus();
        QTest::keyClick(&panel, Qt::Key_F5);
        QApplication::processEvents();
        QCOMPARE(pathEdit->text(), beforePath);

        QVERIFY(details->isVisible());
        QTest::keyClick(&panel, Qt::Key_I, Qt::ControlModifier | Qt::AltModifier);
        QApplication::processEvents();
        QVERIFY(!details->isVisible());
        QTest::keyClick(&panel, Qt::Key_I, Qt::ControlModifier | Qt::AltModifier);
        QApplication::processEvents();
        QVERIFY(details->isVisible());
    }

    void filesTabHotkeysDriveTabStrip() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* tabBar = child<QTabBar>(&panel, "fileExplorerTabBar");
        QVERIFY(tabBar);
        const int before = tabBar->count();
        panel.setFocus();

        // Files NewTabAction: Ctrl+T opens a tab at the current location.
        QTest::keyClick(&panel, Qt::Key_T, Qt::ControlModifier);
        QApplication::processEvents();
        QCOMPARE(tabBar->count(), before + 1);

        // MainPage accelerators: Ctrl+1 selects the first tab, Ctrl+9 the last.
        QTest::keyClick(&panel, Qt::Key_1, Qt::ControlModifier);
        QApplication::processEvents();
        QCOMPARE(tabBar->currentIndex(), 0);
        QTest::keyClick(&panel, Qt::Key_9, Qt::ControlModifier);
        QApplication::processEvents();
        QCOMPARE(tabBar->currentIndex(), tabBar->count() - 1);

        // Files NextTabAction: Ctrl+Tab cycles (wraps to the first tab here).
        QTest::keyClick(&panel, Qt::Key_Tab, Qt::ControlModifier);
        QApplication::processEvents();
        QCOMPARE(tabBar->currentIndex(), 0);

        // Files CloseSelectedTabAction: Ctrl+W closes the current tab.
        QTest::keyClick(&panel, Qt::Key_W, Qt::ControlModifier);
        QApplication::processEvents();
        QCOMPARE(tabBar->count(), before);
    }

    void inlineRenameCommitsThroughBridgeAndRevertsOnEscape() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString source_file = QDir(dir.path()).filePath(QStringLiteral("alpha.txt"));
        {
            QFile file(source_file);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("inline rename payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        const int row = navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("alpha"));
        QVERIFY2(row >= 0, "source file not listed after navigation");
        table->selectRow(row);
        QApplication::processEvents();

        // F2 (Files RenameAction) opens the inline editor with the base name
        // selected and the extension excluded.
        QTest::keyClick(&panel, Qt::Key_F2);
        auto* editor = table->findChild<QLineEdit*>(QStringLiteral("fileExplorerRenameEditor"));
        QVERIFY2(editor, "inline rename editor did not open");
        // Base-name selection is applied one event-loop tick after open.
        QTRY_COMPARE(editor->selectedText(), QStringLiteral("alpha"));

        // Restricted characters are stripped live (Files BeforeTextChanging).
        QTest::keyClicks(editor, QStringLiteral("be?ta"));
        QCOMPARE(editor->text(), QStringLiteral("beta.txt"));

        // Enter commits through the bridge; the file is renamed on disk.
        QTest::keyClick(editor, Qt::Key_Return);
        QVERIFY2(QTest::qWaitFor(
                     [&dir]() {
                         return QFile::exists(
                             QDir(dir.path()).filePath(QStringLiteral("beta.txt")));
                     },
                     5000),
                 "rename did not land on disk");
        QVERIFY(!QFile::exists(source_file));

        // Escape reverts: the editor claims the key ahead of the panel's
        // clear-selection shortcut and no rename is issued.
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("beta")) >= 0);
        QVERIFY(selectRowStable(table, QStringLiteral("beta")));
        QTest::keyClick(&panel, Qt::Key_F2);
        auto* second_editor =
            table->findChild<QLineEdit*>(QStringLiteral("fileExplorerRenameEditor"));
        QVERIFY(second_editor);
        QTest::keyClicks(second_editor, QStringLiteral("gamma"));
        QTest::keyClick(second_editor, Qt::Key_Escape);
        QTest::qWait(200);
        QVERIFY(QFile::exists(QDir(dir.path()).filePath(QStringLiteral("beta.txt"))));
        QVERIFY(!QFile::exists(QDir(dir.path()).filePath(QStringLiteral("gamma.txt"))));
    }

    void cutPasteIntoSelectedFolderMovesFile() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("dest")));
        const QString source_file = QDir(dir.path()).filePath(QStringLiteral("mover.txt"));
        {
            QFile file(source_file);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("move payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("mover")) >= 0);

        // Files CutItemAction: Ctrl+X publishes a move operation and dims
        // the cut row.
        QVERIFY(selectRowStable(table, QStringLiteral("mover")));
        QTest::keyClick(table, Qt::Key_X, Qt::ControlModifier);
        const QMimeData* mime = QApplication::clipboard()->mimeData();
        QVERIFY(mime && mime->hasFormat(QStringLiteral("application/x-sak-file-explorer-items")));
        QVERIFY(
            QString::fromUtf8(mime->data(QStringLiteral("application/x-sak-file-explorer-items")))
                .contains(QStringLiteral("\"operation\":\"move\"")));

        // Files PasteItemToSelectionAction (Ctrl+Shift+V): pasting a cut
        // file into the selected folder moves it (same-target renameEntry).
        QVERIFY(selectRowStable(table, QStringLiteral("dest")));
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        const QString moved = QDir(dir.path()).filePath(QStringLiteral("dest/mover.txt"));
        QVERIFY2(QTest::qWaitFor([&moved]() { return QFile::exists(moved); }, 5000),
                 "cut-paste did not move the file");
        QVERIFY(!QFile::exists(source_file));
        // A completed move consumes the clipboard (ReportOperationCompleted).
        QTRY_VERIFY(!QApplication::clipboard()->mimeData() ||
                    !QApplication::clipboard()->mimeData()->hasFormat(
                        QStringLiteral("application/x-sak-file-explorer-items")));
    }

    void copyPasteInSameFolderDuplicatesWithIncrementalName() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString source_file = QDir(dir.path()).filePath(QStringLiteral("dup.txt"));
        {
            QFile file(source_file);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("duplicate payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("dup")) >= 0);

        // Files same-folder paste: no dialog, the copy lands as
        // "dup (2).txt" (GetIncrementalName starts at 2).
        QVERIFY(selectRowStable(table, QStringLiteral("dup")));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier);
        const QString duplicate = QDir(dir.path()).filePath(QStringLiteral("dup (2).txt"));
        QVERIFY2(QTest::qWaitFor([&duplicate]() { return QFile::exists(duplicate); }, 5000),
                 "same-folder paste did not duplicate");
        QVERIFY(QFile::exists(source_file));
    }

    void folderCopyPasteRecursesGuardsSubtreeAndMoves() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        // Folder names must not contain each other: selectRowStable matches by
        // fragment, and the listing order depends on the persisted sort.
        QVERIFY(root.mkpath(QStringLiteral("bundle/deep")));
        QVERIFY(root.mkdir(QStringLiteral("copy_pocket")));
        QVERIFY(root.mkdir(QStringLiteral("move_pocket")));
        const auto writeFile = [](const QString& path, const QByteArray& data) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(data), data.size());
        };
        writeFile(root.filePath(QStringLiteral("bundle/inner.txt")),
                  QByteArrayLiteral("inner payload"));
        writeFile(root.filePath(QStringLiteral("bundle/deep/leaf.txt")),
                  QByteArrayLiteral("leaf payload"));

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("bundle")) >= 0);
        // A late listing reset would wipe the selection and reroute the paste
        // to the current folder; settle before selecting. The panel shortcuts
        // are focus-scoped, so pin the focus before the first key sequence.
        QVERIFY(waitForListingQuiescence(table));
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();

        // Copying a folder and pasting it into another folder lands the whole
        // tree (importDirectoryFromHost), source left intact.
        QVERIFY(selectRowStable(table, QStringLiteral("bundle")));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QVERIFY(selectRowStable(table, QStringLiteral("copy_pocket")));
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        const QString copied_leaf =
            root.filePath(QStringLiteral("copy_pocket/bundle/deep/leaf.txt"));
        // inner.txt sorts after the "deep" subdirectory, so the walk writes it LAST;
        // waiting on the leaf alone races the still-unwritten inner.txt. Wait on both,
        // and on complete readable bytes rather than existence (see waitForCompleteFile).
        const QString copied_inner = root.filePath(QStringLiteral("copy_pocket/bundle/inner.txt"));
        QFile copied_leaf_file(copied_leaf);
        QVERIFY2(waitForCompleteFile(copied_leaf_file, QByteArrayLiteral("leaf payload").size()),
                 "folder paste did not recurse to the leaf");
        QFile copied(copied_inner);
        QVERIFY2(waitForCompleteFile(copied, QByteArrayLiteral("inner payload").size()),
                 "folder paste did not produce a complete, readable inner.txt");
        QVERIFY(copied.open(QIODevice::ReadOnly));
        QCOMPARE(copied.readAll(), QByteArrayLiteral("inner payload"));
        QVERIFY(QFile::exists(root.filePath(QStringLiteral("bundle/inner.txt"))));

        verifyFolderSubtreeGuardAndCutMove(panel, pathEdit, table, dir.path());
    }

    void verifyFolderSubtreeGuardAndCutMove(sak::FileManagementExplorerPanel& panel,
                                            QLineEdit* pathEdit,
                                            QTableView* table,
                                            const QString& root_path) {
        const QDir root(root_path);

        // Pasting a folder into its own subtree fails closed (Files
        // ShellFilesystemOperations subtree guard); the warning box is captured
        // and dismissed by a timer so the run stays non-interactive.
        QVERIFY(navigateAndFindRow(pathEdit, table, root_path, QStringLiteral("bundle")) >= 0);
        // The copy-paste reload above resets the model; settle before selecting.
        QVERIFY(waitForListingQuiescence(table));
        QVERIFY(selectRowStable(table, QStringLiteral("bundle")));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QString warning_text;
        QTimer dismiss;
        dismiss.setInterval(50);
        connect(&dismiss, &QTimer::timeout, this, [&warning_text, &dismiss]() {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                warning_text = box->text();
                dismiss.stop();
                box->close();
            }
        });
        dismiss.start();
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        dismiss.stop();
        // Ctrl+C makes this a COPY, so the paste wording is the contract; the move and copy
        // siblings at two other call sites carry the same fragment.
        QCOMPARE(warning_text, QStringLiteral("Cannot paste bundle into its own subfolder."));
        QVERIFY(!QDir(root.filePath(QStringLiteral("bundle/bundle"))).exists());

        // The dismissed modal cleared the focus; the panel shortcuts are
        // focus-scoped, so restore it before the next key sequence.
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();

        // Cut + paste into another folder is a real same-target folder move
        // (renameEntry): the tree relocates and the source disappears.
        QVERIFY(selectRowStable(table, QStringLiteral("bundle")));
        QTest::keyClick(table, Qt::Key_X, Qt::ControlModifier);
        QVERIFY(selectRowStable(table, QStringLiteral("move_pocket")));
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        const QString moved_leaf =
            root.filePath(QStringLiteral("move_pocket/bundle/deep/leaf.txt"));
        QVERIFY2(QTest::qWaitFor([&moved_leaf]() { return QFile::exists(moved_leaf); }, 5000),
                 "folder cut-paste did not move the tree");
        QVERIFY(!QDir(root.filePath(QStringLiteral("bundle"))).exists());
    }

    // Deliver a synthetic drag-enter + drop at @p pos on the view's viewport.
    // Takes parameters so QtTest does not run it as a test slot.
    void sendDrop(QAbstractItemView* view,
                  const QPointF& pos,
                  const QMimeData* mime,
                  Qt::KeyboardModifiers modifiers) {
        QDragEnterEvent enter(
            dragEventPos(pos), Qt::CopyAction | Qt::MoveAction, mime, Qt::LeftButton, modifiers);
        QApplication::sendEvent(view->viewport(), &enter);
        QDropEvent drop(pos, Qt::CopyAction | Qt::MoveAction, mime, Qt::LeftButton, modifiers);
        QApplication::sendEvent(view->viewport(), &drop);
        QApplication::processEvents();
    }

    void dropMovesWithinTargetAndCopiesExternalUrls() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkdir(QStringLiteral("drop_zone")));
        {
            QFile file(root.filePath(QStringLiteral("dragme.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("drag payload") > 0);
        }
        QTemporaryDir outside_dir;
        QVERIFY(outside_dir.isValid());
        const QString outside = QDir(outside_dir.path()).filePath(QStringLiteral("outside.txt"));
        {
            QFile file(outside);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("external payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        const int zone_row =
            navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("drop_zone"));
        QVERIFY(zone_row >= 0);
        QVERIFY(waitForListingQuiescence(table));
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();

        // Same-target drop with no modifiers is a MOVE (Files DragDropHelpers
        // cascade): reuse the copy payload shape via Ctrl+C, drop onto the folder row.
        QVERIFY(selectRowStable(table, QStringLiteral("dragme")));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        const QMimeData* clip = QApplication::clipboard()->mimeData();
        QVERIFY(clip && clip->hasFormat(QStringLiteral("application/x-sak-file-explorer-items")));
        QMimeData drag_mime;
        drag_mime.setData(QStringLiteral("application/x-sak-file-explorer-items"),
                          clip->data(QStringLiteral("application/x-sak-file-explorer-items")));
        const QPointF zone_center = table->visualRect(table->model()->index(zone_row, 0)).center();
        sendDrop(table, zone_center, &drag_mime, Qt::NoModifier);
        const QString moved = root.filePath(QStringLiteral("drop_zone/dragme.txt"));
        QVERIFY2(QTest::qWaitFor([&moved]() { return QFile::exists(moved); }, 5000),
                 "drop did not move the file into the folder");
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("dragme.txt"))));

        // External URL drop onto empty space copies into the current folder.
        QMimeData url_mime;
        url_mime.setUrls({QUrl::fromLocalFile(outside)});
        const QPointF empty_spot(table->viewport()->rect().bottomRight() - QPoint(4, 4));
        sendDrop(table, empty_spot, &url_mime, Qt::NoModifier);
        const QString copied = root.filePath(QStringLiteral("outside.txt"));
        QVERIFY2(QTest::qWaitFor([&copied]() { return QFile::exists(copied); }, 5000),
                 "external drop did not copy the file");
        QVERIFY(QFile::exists(outside));
    }

    // Auto-accept the next modal question box (clicks Yes) and capture its text,
    // keeping offscreen runs non-interactive. Takes a parameter so QtTest does
    // not run it as a test slot.
    void armAutoAcceptQuestion(QString* captured) {
        auto* accept = new QTimer(this);
        accept->setInterval(50);
        connect(accept, &QTimer::timeout, this, [accept, captured]() {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                *captured = box->text();
                accept->stop();
                accept->deleteLater();
                box->button(QMessageBox::Yes)->click();
            }
        });
        accept->start();
    }

    // confirmHistoryDelete builds a fixed four-part message -- header, path list, scope
    // notes, "Continue?" -- and hands it to ui::asLiteralRichText, which escapes it and
    // turns each newline into <br/>. Pinning the head and the tail leaves only the
    // host-dependent temp path list unchecked.
    static void verifyUndoConfirmation(const QString& question_text,
                                       const QString& header,
                                       const QString& scope) {
        QVERIFY2(question_text.startsWith(sak::ui::literalRichTextOpenTag() + header +
                                          QStringLiteral("<br/><br/>")),
                 qPrintable(question_text));
        QVERIFY2(question_text.endsWith(QStringLiteral("<br/><br/>") + scope +
                                        QStringLiteral("<br/><br/>Continue?") +
                                        sak::ui::literalRichTextCloseTag()),
                 qPrintable(question_text));
    }

    // deleteConfirmationText() is "<head>\n\n<paths>" through the same wrapper; the paths
    // are host-dependent, so the tail is anchored on the entry name that is about to be
    // destroyed -- the field the old fragment probes never looked at.
    static void verifyDeleteConfirmation(const QString& question_text,
                                         const QString& head,
                                         const QString& entry_name) {
        QVERIFY2(question_text.startsWith(sak::ui::literalRichTextOpenTag() + head),
                 qPrintable(question_text));
        QVERIFY2(question_text.endsWith(entry_name + sak::ui::literalRichTextCloseTag()),
                 qPrintable(question_text));
    }

    // The permanent leg names the host-dependent target label between two fixed halves, so
    // the middle is bridged by a third anchor instead of being pinned.
    static void verifyPermanentDeleteConfirmation(const QString& question_text,
                                                  const QString& entry_name) {
        verifyDeleteConfirmation(question_text, QStringLiteral("Delete 1 item from '"), entry_name);
        QVERIFY2(question_text.contains(QStringLiteral("'? This permanently removes data from "
                                                       "the selected target.<br/><br/>")),
                 qPrintable(question_text));
    }

    void deleteRecyclesLocallyAndShiftDeleteIsPermanent() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        const auto makeFile = [&root](const QString& name) {
            QFile file(root.filePath(name));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("delete payload") > 0);
        };
        makeFile(QStringLiteral("bin_me.txt"));
        makeFile(QStringLiteral("perma.txt"));

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("bin_me")) >= 0);
        QVERIFY(waitForListingQuiescence(table));
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();

        // Files DeleteItemAction: plain Delete on a local volume recycles after
        // the always-on confirmation. The dialog is auto-accepted by a timer so
        // the run stays non-interactive.
        QString question_text;
        QVERIFY(selectRowStable(table, QStringLiteral("bin_me")));
        armAutoAcceptQuestion(&question_text);
        QTest::keyClick(table, Qt::Key_Delete);
        QVERIFY2(QTest::qWaitFor(
                     [&root]() {
                         return !QFile::exists(root.filePath(QStringLiteral("bin_me.txt")));
                     },
                     5000),
                 "delete did not recycle the file");
        // The count and the path list -- what tells the user what is about to be destroyed --
        // are what the fragment never looked at.
        verifyDeleteConfirmation(question_text,
                                 QStringLiteral("Move 1 item to the Recycle Bin?<br/><br/>"),
                                 QStringLiteral("bin_me.txt"));

        // Shift+Delete is the permanent path (DeleteItemPermanentlyAction).
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QVERIFY(selectRowStable(table, QStringLiteral("perma")));
        question_text.clear();
        armAutoAcceptQuestion(&question_text);
        QTest::keyClick(table, Qt::Key_Delete, Qt::ShiftModifier);
        QVERIFY2(QTest::qWaitFor(
                     [&root]() {
                         return !QFile::exists(root.filePath(QStringLiteral("perma.txt")));
                     },
                     5000),
                 "shift-delete did not remove the file");
        verifyPermanentDeleteConfirmation(question_text, QStringLiteral("perma.txt"));
    }

    void activationMatrixAndMouseNavigation() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("subdir")));

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* tabBar = child<QTabBar>(&panel, "fileExplorerTabBar");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY(tabBar);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("subdir")) >= 0);

        // Ctrl+Enter opens the selected folder in a new tab (Files
        // FileList_PreviewKeyDown) and focuses it.
        const int tabs_before = tabBar->count();
        QVERIFY(selectRowStable(table, QStringLiteral("subdir")));
        QTest::keyClick(table, Qt::Key_Return, Qt::ControlModifier);
        QTRY_COMPARE(tabBar->count(), tabs_before + 1);
        QTRY_VERIFY(pathEdit->text().contains(QStringLiteral("subdir")));

        // Plain Enter opens the selected folder in place (OpenItemAction).
        QTest::keyClick(&panel, Qt::Key_1, Qt::ControlModifier);
        QTRY_VERIFY(!pathEdit->text().contains(QStringLiteral("subdir")));
        QVERIFY(selectRowStable(table, QStringLiteral("subdir")));
        QTest::keyClick(table, Qt::Key_Return);
        QTRY_VERIFY(pathEdit->text().contains(QStringLiteral("subdir")));

        verifyMouseNavigationAndWheel(panel, pathEdit, table);
    }

    void verifyMouseNavigationAndWheel(sak::FileManagementExplorerPanel& panel,
                                       QLineEdit* pathEdit,
                                       QTableView* table) {
        // Mouse button 4 navigates back (NavigateBackAction ThirdHotKey).
        {
            const QPoint pos = table->viewport()->rect().center();
            QMouseEvent back_press(QEvent::MouseButtonPress,
                                   pos,
                                   table->viewport()->mapToGlobal(pos),
                                   Qt::BackButton,
                                   Qt::BackButton,
                                   Qt::NoModifier);
            QVERIFY(QApplication::sendEvent(table->viewport(), &back_press));
        }
        QTRY_VERIFY(!pathEdit->text().contains(QStringLiteral("subdir")));

        // Double-click on empty space navigates up (DoubleClickToGoUp,
        // Files default true).
        const QString before_up = pathEdit->text();
        QTest::mouseDClick(table->viewport(),
                           Qt::LeftButton,
                           {},
                           table->viewport()->rect().bottomRight() - QPoint(5, 5));
        QTRY_VERIFY(pathEdit->text() != before_up);

        // Ctrl+mouse-wheel zooms the ACTIVE layout only (BaseLayoutViewModel
        // routes to LayoutIncreaseSize): the Details size kind steps while
        // the other layouts' kinds stay untouched.
        auto* pane = panel.findChild<sak::FileExplorerPane*>();
        QVERIFY(pane);
        QCOMPARE(pane->viewMode(), sak::FileExplorerViewMode::Details);
        const int details_before = pane->layoutSizes().details;
        const int grid_before = pane->layoutSizes().grid;
        const QPoint wheel_pos = table->viewport()->rect().center();
        QWheelEvent wheel(wheel_pos,
                          table->viewport()->mapToGlobal(wheel_pos),
                          QPoint(),
                          QPoint(0, 120),
                          Qt::NoButton,
                          Qt::ControlModifier,
                          Qt::NoScrollPhase,
                          false);
        QVERIFY(QApplication::sendEvent(table->viewport(), &wheel));
        QTRY_VERIFY(pane->layoutSizes().details != details_before);
        QCOMPARE(pane->layoutSizes().grid, grid_before);
    }

    void headerMenuOffersSizeAllColumnsToFit() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(table);

        // Files DetailsLayoutPage header menu ends with the auto-fit entry.
        // (Context-menu events on a scroll area land on its viewport.)
        const QStringList headerActions =
            collectContextMenuTexts(table->horizontalHeader()->viewport());
        // One checkable entry per column except Name, which showColumnMenu deliberately skips
        // so it can never be hidden -- a functional contract the membership probe cannot see,
        // along with a lost, renamed or reordered column.
        QCOMPARE(headerActions,
                 (QStringList{QStringLiteral("Type"),
                              QStringLiteral("Size"),
                              QStringLiteral("Modified"),
                              QStringLiteral("Created"),
                              QStringLiteral("ID"),
                              QStringLiteral("Attributes"),
                              QStringLiteral("Tags"),
                              QStringLiteral("Path"),
                              QStringLiteral("Size All Columns to Fit")}));

        auto* details = qobject_cast<sak::FileExplorerDetailsView*>(table);
        QVERIFY(details);
        table->setColumnWidth(sak::FileExplorerItemModel::NameColumn, 555);
        details->autoFitAllColumns();
        QVERIFY(table->columnWidth(sak::FileExplorerItemModel::NameColumn) != 555);
    }

    // Owner (2026-11-20): the header's column chooser is a multi-select menu
    // (sak::MultiSelectMenu): its entries are check boxes and a tick leaves it open.
    void theColumnChooserStaysOpenWhileTicked() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(table);
        bool multi_select = false;
        bool open_after_tick = false;
        QTimer::singleShot(0, [&multi_select, &open_after_tick]() {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (menu == nullptr) {
                return;
            }
            multi_select = menu->property(sak::kMultiSelectMenuProperty).toBool();
            QAction* first = menu->actions().value(0);
            if (first != nullptr && first->isCheckable()) {
                QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(first).center());
                open_after_tick = menu->isVisible();
                QTest::mouseClick(menu, Qt::LeftButton, {}, menu->actionGeometry(first).center());
            }
            menu->close();
        });
        QWidget* header = table->horizontalHeader()->viewport();
        const QPoint point = header->rect().center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, point, header->mapToGlobal(point));
        QApplication::sendEvent(header, &event);
        QApplication::processEvents();
        QVERIFY2(multi_select, "the column chooser is not a multi-select menu");
        QVERIFY2(open_after_tick, "a tick closed the column chooser");
    }

    void filterHeaderTogglesAndFiltersListing() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* pane = panel.findChild<sak::FileExplorerPane*>();
        QVERIFY(pane);
        QVERIFY(pane->sortFilterModel());

        // Files ToggleFilterHeaderAction: hidden by default, Ctrl+Shift+F
        // shows the "Filtering for" row and focuses the Filename box.
        auto* header = child<QWidget>(&panel, "fileExplorerFilterHeader");
        auto* filterBox = child<QLineEdit>(&panel, "fileExplorerFilterBox");
        QVERIFY(header);
        QVERIFY(filterBox);
        QVERIFY(!header->isVisible());
        panel.setFocus();
        QTest::keyClick(&panel, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(header->isVisible());

        // Typing filters the loaded listing after the 250 ms debounce.
        filterBox->setText(QStringLiteral("codex-filter-no-match"));
        QTRY_COMPARE_WITH_TIMEOUT(pane->sortFilterModel()->nameFilter(),
                                  QStringLiteral("codex-filter-no-match"),
                                  2000);

        // Esc returns focus to the file list (FilterTextBox_PreviewKeyDown).
        QTest::keyClick(filterBox, Qt::Key_Escape);
        QApplication::processEvents();
        QVERIFY(!filterBox->hasFocus());

        // Toggling again hides the row; the persisted setting flips too.
        QTest::keyClick(&panel, Qt::Key_F, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY(!header->isVisible());
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        QVERIFY(!settings.value(QStringLiteral("ShowFilterHeader"), false).toBool());
        settings.endGroup();
    }

    void commandPaletteShortcutEntersInlineOmnibarMode() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        // Ctrl+Shift+P switches the omnibar into the inline palette mode
        // (Files Omnibar): palette placeholder, suggestion popup visible with
        // executable commands, Esc backs out to the breadcrumb.
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(pathEdit);
        panel.setFocus();
        QTest::keyClick(&panel, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        QApplication::processEvents();
        QCOMPARE(pathEdit->placeholderText(), QStringLiteral("Find features and commands..."));
        auto* suggestions =
            panel.findChild<QListWidget*>(QStringLiteral("fileExplorerOmnibarSuggestions"));
        QVERIFY(suggestions);
        QTRY_VERIFY(suggestions->isVisible());
        QVERIFY(suggestions->count() > 0);
        // Rows are executable-only and carry the command id role (UserRole+3).
        for (int i = 0; i < suggestions->count(); ++i) {
            QVERIFY(suggestions->item(i)->data(Qt::UserRole + 4).toBool());
        }

        // Two-stage Escape: first closes the popup, second reverts to Path
        // mode (breadcrumb visible again).
        QTest::keyClick(pathEdit, Qt::Key_Escape);
        QTRY_VERIFY(!suggestions->isVisible());
        QTest::keyClick(pathEdit, Qt::Key_Escape);
        QTRY_VERIFY(!panel.findChild<sak::FileExplorerOmnibar*>()->addressEditMode());
    }

    void editPathShortcutsEnterAddressEditMode() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        // Files EditPathAction: Ctrl+L and Alt+D swap the breadcrumb for the
        // editable path field. MainWindow must not shadow Ctrl+L with an
        // application-wide shortcut (the log toggle lives on Ctrl+Shift+L);
        // an ambiguous binding leaves Qt firing neither and the keystrokes
        // leak into the item view's type-ahead search.
        auto* omnibar = panel.findChild<sak::FileExplorerOmnibar*>();
        QVERIFY(omnibar);
        QVERIFY(!omnibar->addressEditMode());
        panel.setFocus();
        QTest::keyClick(&panel, Qt::Key_L, Qt::ControlModifier);
        QTRY_VERIFY(omnibar->addressEditMode());

        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(pathEdit);
        QTest::keyClick(pathEdit, Qt::Key_Escape);
        QTRY_VERIFY(!omnibar->addressEditMode());

        QTest::keyClick(&panel, Qt::Key_D, Qt::AltModifier);
        QTRY_VERIFY(omnibar->addressEditMode());
        // Files EditPath commit: Enter navigates and restores the breadcrumb.
        QTest::keyClick(pathEdit, Qt::Key_Return);
        QTRY_VERIFY(!omnibar->addressEditMode());
    }

    void explorerTabCloseRemovesTabKeepingLast() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* tabs = child<QTabBar>(&panel, "fileExplorerTabBar");
        auto* newTab = child<QPushButton>(&panel, "fileExplorerNewTabButton");
        QVERIFY(tabs);
        QVERIFY(newTab);

        newTab->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(tabs->count(), 2);

        // Close the second tab through its auto-generated close button.
        QWidget* closeButton = tabs->tabButton(1, QTabBar::RightSide);
        if (!closeButton) {
            closeButton = tabs->tabButton(1, QTabBar::LeftSide);
        }
        QVERIFY(closeButton);
        QTest::mouseClick(closeButton, Qt::LeftButton);
        QApplication::processEvents();
        QCOMPARE(tabs->count(), 1);

        // Closing the final tab is refused so the explorer always has one tab.
        QWidget* lastClose = tabs->tabButton(0, QTabBar::RightSide);
        if (!lastClose) {
            lastClose = tabs->tabButton(0, QTabBar::LeftSide);
        }
        if (lastClose) {
            QTest::mouseClick(lastClose, Qt::LeftButton);
            QApplication::processEvents();
        }
        QCOMPARE(tabs->count(), 1);
    }

    // The owner (2026-11-19): a tab's close X sat against the tab's right edge and was barely
    // visible on the dark theme. Its ink now sits as far from the tab's right edge as the tab's
    // text is from its left edge, on a selected, an unselected and a hovered tab, and it reads at
    // kTabGlyphContrastFloor or better on each in both themes.
    void explorerTabCloseXIsInsetAsTheTextAndVisible() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            sak::FileManagementExplorerPanel panel;
            panel.resize(1200, 760);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* tabs = child<QTabBar>(&panel, "fileExplorerTabBar");
            auto* new_tab = child<QPushButton>(&panel, "fileExplorerNewTabButton");
            QVERIFY(tabs && new_tab);
            new_tab->click();
            new_tab->click();
            QApplication::processEvents();
            QCOMPARE(tabs->count(), 3);
            tabs->setCurrentIndex(1);
            // Tab 2 is hovered, tab 0 is neither selected nor hovered. QTabBar takes its hovered
            // tab from hover events, which a synthetic mouse move does not produce offscreen.
            const QPointF over = tabs->tabRect(2).center();
            QHoverEvent enter(QEvent::HoverEnter, over, tabs->mapToGlobal(over), QPointF(-1, -1));
            QApplication::sendEvent(tabs, &enter);
            QHoverEvent hover(QEvent::HoverMove, over, tabs->mapToGlobal(over), over);
            QApplication::sendEvent(tabs, &hover);
            QApplication::processEvents();

            const QImage bar = grabInWindow(*tabs);
            if (const QString shots = qEnvironmentVariable("SAK_THEME_SCREENSHOT_DIR");
                !shots.isEmpty()) {
                bar.save(
                    QDir(shots).filePath(QStringLiteral("tab-bar-%1.png").arg(themeName(mode))));
            }
            std::array<QColor, 3> backgrounds{};
            for (int i = 0; i < tabs->count(); ++i) {
                const QString which =
                    QStringLiteral("%1 theme, tab %2").arg(themeName(mode)).arg(i);
                auto* close = qobject_cast<QToolButton*>(tabs->tabButton(i, QTabBar::RightSide));
                QVERIFY2(close, qPrintable(which + ": no close button"));
                QCOMPARE(close->objectName(), QStringLiteral("fileExplorerTabCloseButton"));
                QVERIFY(!close->accessibleName().isEmpty());
                const TabInk ink = measureTabInk(bar, *tabs, i, *close);
                backgrounds.at(static_cast<size_t>(i)) = ink.background;
                QVERIFY2(ink.text_first >= 0 && ink.x_last >= 0,
                         qPrintable(which + ": no text or no X found"));
                QVERIFY2(std::abs(ink.start_gap - ink.end_gap) <= 1.0,
                         qPrintable(QStringLiteral("%1: text %2 px from the start edge, X %3 px "
                                                   "from the end edge")
                                        .arg(which)
                                        .arg(ink.start_gap)
                                        .arg(ink.end_gap)));
                QVERIFY2(ink.x_contrast >= kTabGlyphContrastFloor,
                         qPrintable(QStringLiteral("%1: X contrast %2:1")
                                        .arg(which)
                                        .arg(ink.x_contrast, 0, 'f', 2)));
            }
            // The hovered tab really was drawn hovered: it is not the plain tab's color.
            QVERIFY2(backgrounds.at(2) != backgrounds.at(0),
                     "tab 2 did not take the hover background");
        }
    }

    // The owner (2026-11-19): the "+" floated above the tab line, and the tab-actions button
    // showed only a chevron in its corner. The row is one strip: both buttons a tab's height on
    // the tabs' center line, the "+" square right after the last tab, each the same gap from the
    // tabs as two tabs are from each other, with a visible "+" and a visible icon and chevron.
    void explorerTabRowIsOneStrip() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            sak::FileManagementExplorerPanel panel;
            panel.resize(1200, 760);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* tabs = child<QTabBar>(&panel, "fileExplorerTabBar");
            auto* new_tab = child<QPushButton>(&panel, "fileExplorerNewTabButton");
            auto* actions = child<QToolButton>(&panel, "fileExplorerTabActionsButton");
            QVERIFY(tabs && new_tab && actions);
            QCOMPARE(sak::ui::buttonLabelKind(actions), sak::ui::ButtonLabelKind::IconAndChevron);
            for (const int count : {1, 3}) {
                while (tabs->count() < count) {
                    new_tab->click();
                }
                QApplication::processEvents();
                const QString which =
                    QStringLiteral("%1 theme, %2 tab(s)").arg(themeName(mode)).arg(count);
                const QStringList wrong = tabRowGeometryProblems(*tabs, *new_tab, *actions) +
                                          plusGlyphProblems(*new_tab) +
                                          tabActionsGlyphProblems(*actions);
                QVERIFY2(wrong.isEmpty(),
                         qPrintable(which + QStringLiteral(":\n  ") +
                                    wrong.join(QStringLiteral("\n  "))));
            }
        }
    }

    void dualPaneToggleAddsSecondPane() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1200, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(view);
        QVERIFY(view->menu());

        QAction* dualPane = actionStartingWith(view->menu(), QStringLiteral("Dual Pane"));
        QVERIFY(dualPane);
        QVERIFY(dualPane->isEnabled());

        QCOMPARE(panel.findChildren<sak::FileExplorerPane*>().size(), 1);
        dualPane->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(panel.findChildren<sak::FileExplorerPane*>().size(), 2);
    }

    // Shared M8 dual-pane fixture: a parent folder holding "sub/inner.txt" and
    // "top.txt", navigated to in pane A with "sub" selected. The panel already
    // owns an injected temporary local target, so target selection is deterministic.
    bool openDualPaneFixture(sak::FileManagementExplorerPanel& panel,
                             const QString& parent_path,
                             sak::FileExplorerPane** pane_a) {
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        if (targetList == nullptr || pathEdit == nullptr || table == nullptr) {
            return false;
        }
        if (selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) < 0) {
            return false;
        }
        if (navigateAndFindRow(pathEdit, table, parent_path, QStringLiteral("sub")) < 0) {
            return false;
        }
        if (!waitForListingQuiescence(table) || !selectRowStable(table, QStringLiteral("sub"))) {
            return false;
        }
        const auto panes = panel.findChildren<sak::FileExplorerPane*>();
        if (panes.size() != 1) {
            return false;
        }
        *pane_a = panes.first();
        // Files FileList_PreviewKeyDown: Ctrl+Shift+Enter opens the selection in
        // the other pane (OpenInSecondPane), creating that pane if needed.
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QTest::keyClick(table, Qt::Key_Return, Qt::ControlModifier | Qt::ShiftModifier);
        return true;
    }

    // The pane that is not @p pane_a, once the split exists.
    static sak::FileExplorerPane* otherPane(sak::FileManagementExplorerPanel& panel,
                                            const sak::FileExplorerPane* pane_a) {
        for (auto* pane : panel.findChildren<sak::FileExplorerPane*>()) {
            if (pane != pane_a) {
                return pane;
            }
        }
        return nullptr;
    }

    // Names listed in @p pane's own item model (the unfiltered source rows).
    static QStringList paneEntryNames(const sak::FileExplorerPane* pane) {
        QStringList names;
        const auto* model = pane->itemModel();
        for (int row = 0; row < model->rowCount(); ++row) {
            names.append(model->index(row, 0).data().toString());
        }
        return names;
    }

    void openFolderInSecondPaneListsThatFolderInPaneB() {
        // M8 lane: Open In Second Pane must land the SELECTED FOLDER's contents in
        // pane B and leave pane A where it was. dualPaneToggleAddsSecondPane only
        // counts panes, so a second pane that opened the wrong path -- or mirrored
        // pane A -- satisfied it.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkpath(QStringLiteral("sub")));
        const auto write = [&root](const QString& relative) {
            QFile file(root.filePath(relative));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("dual-pane fixture") > 0);
        };
        write(QStringLiteral("top.txt"));
        write(QStringLiteral("sub/inner.txt"));

        DeterministicExplorerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        sak::FileExplorerPane* pane_a = nullptr;
        QVERIFY2(openDualPaneFixture(panel, dir.path(), &pane_a),
                 "Injected local target could not open the dual-pane fixture.");

        QTRY_COMPARE(panel.findChildren<sak::FileExplorerPane*>().size(), 2);
        auto* pane_b = otherPane(panel, pane_a);
        QVERIFY(pane_b);
        // Pane B shows sub/, pane A still shows the parent. Both halves matter: a
        // second pane that simply cloned pane A would show "sub" and "top.txt" too.
        QTRY_VERIFY2(paneEntryNames(pane_b).contains(QStringLiteral("inner.txt")),
                     qPrintable(paneEntryNames(pane_b).join(QLatin1Char(','))));
        QVERIFY2(!paneEntryNames(pane_b).contains(QStringLiteral("top.txt")),
                 qPrintable(paneEntryNames(pane_b).join(QLatin1Char(','))));
        const QStringList left = paneEntryNames(pane_a);
        QVERIFY2(left.contains(QStringLiteral("top.txt")), qPrintable(left.join(QLatin1Char(','))));
        QVERIFY2(left.contains(QStringLiteral("sub")), qPrintable(left.join(QLatin1Char(','))));
        // Review 3: the dual-pane status named the other pane "Left: C:/SAK-Samples/Docs".
        const QString expected_left = QStringLiteral("Left: ") +
                                      QDir::toNativeSeparators(QDir::cleanPath(dir.path()));
        QTRY_VERIFY2(chromePrimary(panel).contains(QStringLiteral("Active pane:")) &&
                         chromePrimary(panel).contains(expected_left, Qt::CaseInsensitive),
                     qPrintable(chromePrimary(panel) + QStringLiteral(" / ") + expected_left));
        captureBaseline(&panel, QStringLiteral("dual-pane"));
    }

    // Clicks empty space below @p pane's rows, which activates the pane without selecting.
    static void pressEmptySpace(const sak::FileExplorerPane* pane) {
        auto* view = pane->tableView();
        const QPoint empty_space(view->viewport()->rect().center().x(),
                                 view->viewport()->rect().bottom() - 4);
        QVERIFY(!view->indexAt(empty_space).isValid());
        QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, empty_space);
        QApplication::processEvents();
    }

    // The owner: the status bar shows the ACTIVE pane's count, selection, provider and access,
    // and swaps when the other pane is focused, and back.
    void focusingTheOtherPaneSwapsTheStatusBar() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkpath(QStringLiteral("sub")));
        for (const QString& relative :
             {QStringLiteral("top.txt"), QStringLiteral("sub/inner.txt")}) {
            QFile file(root.filePath(relative));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("dual-pane fixture") > 0);
        }
        DeterministicExplorerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        sak::FileExplorerPane* pane_a = nullptr;
        QVERIFY2(openDualPaneFixture(panel, dir.path(), &pane_a),
                 "Injected local target could not open the dual-pane fixture.");
        QTRY_COMPARE(panel.findChildren<sak::FileExplorerPane*>().size(), 2);
        auto* pane_b = otherPane(panel, pane_a);
        QVERIFY(pane_b);
        QTRY_VERIFY(paneEntryNames(pane_b).contains(QStringLiteral("inner.txt")));

        // Pane B (sub/, one item) is active.
        const QString items = QStringLiteral("items");
        const QString selected = QStringLiteral("selected");
        QTRY_COMPARE(chromeSecondary(panel, items), QStringLiteral("1 item"));
        QTRY_VERIFY2(chromePrimary(panel).contains(QStringLiteral("Active pane: Right")),
                     qPrintable(chromePrimary(panel)));
        QVERIFY(selectRowStable(pane_b->tableView(), QStringLiteral("inner.txt")));
        QTRY_VERIFY2(chromeSecondary(panel, selected).startsWith(QStringLiteral("1 item selected")),
                     qPrintable(chromeSecondary(panel, selected)));

        // Focusing pane A (the parent, two items) swaps every value to pane A's.
        pressEmptySpace(pane_a);
        QTRY_COMPARE(chromeSecondary(panel, items), QStringLiteral("2 items"));
        QTRY_VERIFY2(chromePrimary(panel).contains(QStringLiteral("Active pane: Left")),
                     qPrintable(chromePrimary(panel)));
        QTRY_VERIFY2(chromeSecondary(panel, selected).isEmpty(),
                     qPrintable(chromeSecondary(panel, selected)));
        // Pane B keeps its own status while it is not shown.
        QVERIFY2(pane_b->statusText().startsWith(QStringLiteral("Test local target | ")),
                 qPrintable(pane_b->statusText()));

        // And back.
        pressEmptySpace(pane_b);
        QTRY_COMPARE(chromeSecondary(panel, items), QStringLiteral("1 item"));
        QTRY_VERIFY2(chromePrimary(panel).contains(QStringLiteral("Active pane: Right")),
                     qPrintable(chromePrimary(panel)));
    }

    void commandsActOnTheActivePaneOnly() {
        // M8 lane: a command must act on the ACTIVE pane's folder, and clicking into
        // the other pane must make that pane active first (Files ShellPanesPage
        // Pane_PointerPressed -> Pane_GotFocus). Before that wiring existed, only
        // Enter / mouse4-5 / middle-click / double-click-empty switched panes, so a
        // left-click in the inactive pane followed by New Folder or Delete acted on
        // the pane the user had visibly left.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkpath(QStringLiteral("sub")));
        {
            QFile file(root.filePath(QStringLiteral("sub/inner.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("dual-pane fixture") > 0);
        }
        {
            QFile file(root.filePath(QStringLiteral("top.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("dual-pane fixture") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        sak::FileExplorerPane* pane_a = nullptr;
        QVERIFY2(openDualPaneFixture(panel, dir.path(), &pane_a),
                 "Injected local target could not open the dual-pane fixture.");
        QTRY_COMPARE(panel.findChildren<sak::FileExplorerPane*>().size(), 2);
        auto* pane_b = otherPane(panel, pane_a);
        QVERIFY(pane_b);
        QTRY_VERIFY(paneEntryNames(pane_b).contains(QStringLiteral("inner.txt")));
        // activatePane() re-points the omnibar at the newly active pane, so the
        // address field is the direct read-out of WHICH pane is active -- pin it
        // rather than inferring activation from where a command happened to land.
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(pathEdit);
        const QString sub_path = root.filePath(QStringLiteral("sub"));
        QTRY_COMPARE(pathEdit->text(), sub_path);

        verifyNewFolderFollowsTheActivePane(panel, pane_a, pane_b, pathEdit, root);
        verifyEmptySpacePressActivatesPane(pane_b, pathEdit, sub_path);
    }

    // New Folder must land under whichever pane is active, and clicking into the
    // other pane must move activation there and drop the selection left behind.
    void verifyNewFolderFollowsTheActivePane(sak::FileManagementExplorerPanel& panel,
                                             const sak::FileExplorerPane* pane_a,
                                             const sak::FileExplorerPane* pane_b,
                                             QLineEdit* pathEdit,
                                             const QDir& root) {
        const QString in_sub = root.filePath(QStringLiteral("sub/New Folder"));
        const QString in_parent = root.filePath(QStringLiteral("New Folder"));
        QString label;
        armAutoAcceptInputDialog(&label);
        panel.activateWindow();
        pane_b->tableView()->setFocus();
        QApplication::processEvents();
        QTest::keyClick(pane_b->tableView(), Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY2(QFileInfo(in_sub).isDir(), qPrintable(in_sub));
        QVERIFY2(!QFileInfo::exists(in_parent), "New Folder landed in the INACTIVE pane's folder");

        // Selecting a row in pane B and then clicking into pane A must transfer
        // activation AND clear pane B's selection, so the next command can neither
        // read pane B's path nor its rows.
        QVERIFY(selectRowStable(pane_b->tableView(), QStringLiteral("inner.txt")));
        auto* view_a = pane_a->tableView();
        QVERIFY(view_a->model()->rowCount() > 0);
        const QRect row_rect = view_a->visualRect(view_a->model()->index(0, 0));
        QVERIFY2(row_rect.isValid() && !row_rect.isEmpty(), "pane A has no laid-out row to click");
        QTest::mouseClick(view_a->viewport(), Qt::LeftButton, Qt::NoModifier, row_rect.center());
        QApplication::processEvents();
        QTRY_COMPARE(pathEdit->text(), root.path());
        QTRY_COMPARE(pane_b->sharedSelectionModel()->selectedRows().size(), 0);
        // Review 4 (Y6): both footers said "Active pane: ...", and the one left behind was
        // stale. The status bar names the active pane; the pane left behind keeps no such line.
        QTRY_VERIFY2(chromePrimary(panel).contains(QStringLiteral("Active pane: Left")),
                     qPrintable(chromePrimary(panel)));
        QVERIFY2(!pane_b->statusText().contains(QStringLiteral("Active pane:")),
                 qPrintable(pane_b->statusText()));

        // Pane A is now the active pane: the same command lands under the parent.
        QString second_label;
        armAutoAcceptInputDialog(&second_label);
        panel.activateWindow();
        view_a->setFocus();
        QApplication::processEvents();
        QTest::keyClick(view_a, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
        QTRY_VERIFY2(QFileInfo(in_parent).isDir(), qPrintable(in_parent));
        // sub/ still holds exactly the one folder made while pane B was active.
        QCOMPARE(QDir(root.filePath(QStringLiteral("sub")))
                     .entryList(QDir::Dirs | QDir::NoDotAndDotDot)
                     .size(),
                 1);
    }

    // Files Pane_PointerPressed: a press on EMPTY space in the inactive pane
    // activates it too. This is the case selection cannot cover -- clicking a row
    // promotes a pane through connectPaneSignals' selectionChanged handler, but a
    // press below the last row changes no selection, so without the press-time
    // activation the pane the user just clicked into stays inactive and the next
    // command silently runs against the other pane's folder.
    void verifyEmptySpacePressActivatesPane(const sak::FileExplorerPane* pane_b,
                                            QLineEdit* pathEdit,
                                            const QString& sub_path) {
        auto* view_b = pane_b->tableView();
        const int last_row = view_b->model()->rowCount() - 1;
        QVERIFY(last_row >= 0);
        const QRect last_rect = view_b->visualRect(view_b->model()->index(last_row, 0));
        const QPoint empty_space(view_b->viewport()->rect().center().x(),
                                 view_b->viewport()->rect().bottom() - 4);
        QVERIFY2(empty_space.y() > last_rect.bottom(), "pane B has no empty space to click");
        QVERIFY(!view_b->indexAt(empty_space).isValid());
        QTest::mouseClick(view_b->viewport(), Qt::LeftButton, Qt::NoModifier, empty_space);
        QApplication::processEvents();
        QTRY_COMPARE(pathEdit->text(), sub_path);
        QCOMPARE(pane_b->sharedSelectionModel()->selectedRows().size(), 0);
    }

    void staleFavoriteRendersOfflineSidebarRow() {
        // Seed a favorite id that cannot resolve to any connected target, then verify
        // the sidebar keeps it as a disabled, warning-marked "offline" row instead of
        // dropping it silently.
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        const QStringList previous =
            settings.value(QStringLiteral("FavoriteTargetIds")).toStringList();
        settings.setValue(QStringLiteral("FavoriteTargetIds"),
                          QStringList{QStringLiteral("disk:99:partition:9")});
        settings.endGroup();
        settings.sync();

        bool foundOffline = false;
        {
            sak::FileManagementExplorerPanel panel;
            panel.resize(1100, 700);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
            QVERIFY(list);
            for (int i = 0; i < list->count(); ++i) {
                const QListWidgetItem* item = list->item(i);
                if (item->text().contains(QStringLiteral("[offline]")) &&
                    item->flags() == Qt::NoItemFlags) {
                    foundOffline = true;
                    break;
                }
            }
        }

        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.setValue(QStringLiteral("FavoriteTargetIds"), previous);
        settings.endGroup();
        settings.sync();

        QVERIFY(foundOffline);
    }

    void staleFavoriteContextMenuRemovesThePin() {
        // An offline favorite has no connected target, but the pin itself must stay
        // removable through its own context menu (the only defect-free removal path).
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        const QStringList previous =
            settings.value(QStringLiteral("FavoriteTargetIds")).toStringList();
        settings.setValue(QStringLiteral("FavoriteTargetIds"),
                          QStringList{QStringLiteral("disk:99:partition:9")});
        settings.endGroup();
        settings.sync();

        {
            sak::FileManagementExplorerPanel panel;
            panel.resize(1100, 700);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
            QVERIFY(list);
            int staleRow = -1;
            for (int i = 0; i < list->count(); ++i) {
                if (list->item(i)->text().contains(QStringLiteral("[offline]"))) {
                    staleRow = i;
                    break;
                }
            }
            QVERIFY2(staleRow >= 0, "offline favorite row not rendered");

            QTimer::singleShot(0, []() {
                auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
                if (!menu) {
                    return;
                }
                for (auto* action : menu->actions()) {
                    if (action->objectName() == QStringLiteral("fileExplorerRemoveStaleFavorite")) {
                        action->trigger();
                        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
                        break;
                    }
                }
                menu->close();
            });
            const QRect rect = list->visualItemRect(list->item(staleRow));
            QContextMenuEvent event(QContextMenuEvent::Mouse,
                                    rect.center(),
                                    list->viewport()->mapToGlobal(rect.center()));
            QApplication::sendEvent(list->viewport(), &event);
            QApplication::processEvents();
            QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        }

        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        const QStringList after =
            settings.value(QStringLiteral("FavoriteTargetIds")).toStringList();
        settings.setValue(QStringLiteral("FavoriteTargetIds"), previous);
        settings.endGroup();
        settings.sync();

        QVERIFY2(!after.contains(QStringLiteral("disk:99:partition:9")),
                 "stale favorite id still pinned after Remove from Favorites");
    }

    void sidebarRebuildKeepsCurrentFolder() {
        // Sidebar rebuilds (tag edits, favorite reorder, clear-recent) re-select the
        // active target; that reselect must not reset navigation back to the root.
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        const QStringList previous_favorites =
            settings.value(QStringLiteral("FavoriteTargetIds")).toStringList();
        settings.endGroup();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("inner")));

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        const QString inner = QDir(dir.path()).filePath(QStringLiteral("inner"));
        pathEdit->setText(inner);
        QTest::keyClick(pathEdit, Qt::Key_Return);
        QVERIFY(QTest::qWaitFor(
            [pathEdit]() {
                return QDir::fromNativeSeparators(pathEdit->text())
                    .contains(QStringLiteral("inner"));
            },
            5000));

        // Pin the current target as a favorite: this saves state and rebuilds the sidebar.
        QTimer::singleShot(0, []() {
            auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
            if (!menu) {
                return;
            }
            for (auto* action : menu->actions()) {
                if (action->text().startsWith(QStringLiteral("Pin Favorite")) ||
                    action->text().startsWith(QStringLiteral("Unpin Favorite"))) {
                    action->trigger();
                    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
                    break;
                }
            }
            menu->close();
        });
        // Context-click the CURRENT target row (not blind viewport center:
        // shell geometry changes must not silently retarget the test).
        QVERIFY(targetList->currentItem());
        const QPoint center = targetList->visualItemRect(targetList->currentItem()).center();
        QContextMenuEvent event(QContextMenuEvent::Mouse,
                                center,
                                targetList->viewport()->mapToGlobal(center));
        QApplication::sendEvent(targetList->viewport(), &event);
        QApplication::processEvents();
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);

        // Navigation must be exactly where it was.
        const QString path_after_rebuild = pathEdit->text();
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.setValue(QStringLiteral("FavoriteTargetIds"), previous_favorites);
        settings.endGroup();
        settings.sync();
        QVERIFY2(QDir::fromNativeSeparators(path_after_rebuild).contains(QStringLiteral("inner")),
                 qPrintable(QStringLiteral("pane jumped to: ") + path_after_rebuild));
    }

    void dualPaneSurvivesTabSessionRoundTrip() {
        // Dual-pane arrangement is part of the tab session: enabling the split, saving
        // the session (panel destruction), and restoring must bring the split back.
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer/TabSession"));
        settings.remove(QString());
        settings.endGroup();
        settings.sync();

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            DeterministicExplorerPanel panel;
            panel.enableTabSessionPersistence();
            panel.resize(1200, 760);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
            auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
            QVERIFY(targetList);
            QVERIFY(pathEdit);
            QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >=
                         0,
                     "Injected temporary local target was not selectable.");
            auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
            QVERIFY(view && view->menu());
            actionStartingWith(view->menu(), QStringLiteral("Dual Pane"))->trigger();
            QApplication::processEvents();
        }

        {
            DeterministicExplorerPanel panel;
            panel.enableTabSessionPersistence();
            panel.resize(1200, 760);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            QApplication::processEvents();
            auto* splitter = child<QSplitter>(&panel, "fileExplorerPaneSplitter");
            QVERIFY(splitter);
            int visible_panes = 0;
            for (int i = 0; i < splitter->count(); ++i) {
                if (splitter->widget(i)->isVisible()) {
                    ++visible_panes;
                }
            }
            QCOMPARE(visible_panes, 2);
        }

        settings.beginGroup(QStringLiteral("FileManagementExplorer/TabSession"));
        settings.remove(QString());
        settings.endGroup();
        settings.sync();
    }

    void favoritesAndRecentPersistAcrossConstruction() {
        // Favorites and recent target ids saved to QSettings are re-read on the next
        // panel construction and rendered as sidebar rows (persistence round trip).
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        const QStringList prevFav =
            settings.value(QStringLiteral("FavoriteTargetIds")).toStringList();
        const QStringList prevRecent =
            settings.value(QStringLiteral("RecentTargetIds")).toStringList();
        settings.setValue(QStringLiteral("FavoriteTargetIds"),
                          QStringList{QStringLiteral("disk:77:partition:3")});
        settings.setValue(QStringLiteral("RecentTargetIds"),
                          QStringList{QStringLiteral("disk:88:partition:4")});
        settings.endGroup();
        settings.sync();

        bool foundFavorite = false;
        bool foundRecent = false;
        {
            sak::FileManagementExplorerPanel panel;
            panel.resize(1100, 700);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* list = child<QListWidget>(&panel, "fileExplorerTargetList");
            QVERIFY(list);
            for (int i = 0; i < list->count(); ++i) {
                const QString text = list->item(i)->text();
                foundFavorite = foundFavorite ||
                                text.contains(QStringLiteral("disk:77:partition:3"));
                foundRecent = foundRecent || text.contains(QStringLiteral("disk:88:partition:4"));
            }
        }

        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.setValue(QStringLiteral("FavoriteTargetIds"), prevFav);
        settings.setValue(QStringLiteral("RecentTargetIds"), prevRecent);
        settings.endGroup();
        settings.sync();

        // The offline favorite renders as its stale row; the recent id, absent from the
        // connected targets, is dropped silently (recents do not warn). Assert the
        // favorite persisted and rendered.
        QVERIFY2(foundFavorite, "persisted favorite id not rendered after reconstruction");
        // foundRecent was computed above and never asserted, so the other half of the contract
        // -- only Favorites passes warn_when_missing, so a disconnected RECENT id must render
        // nothing at all -- went unchecked. A connected target renders its label, never the
        // raw id, so this stays host-independent.
        QVERIFY2(!foundRecent, "an unconnected recent id must not render a sidebar row");
    }

    void tagColumnShowsProviderTagsInDetailsView() {
        // The details view exposes a Tags column backed by the injected provider, and it
        // repaints after a tag edit (refreshTags).
        sak::FileExplorerItemModel model;
        sak::FileManagementEntry entry;
        entry.name = QStringLiteral("tagged.txt");
        entry.path = QStringLiteral("/tagged.txt");
        entry.regular_file = true;
        model.setEntries({entry});
        QStringList provided;
        model.setTagProvider([&provided](const QString&) { return provided; });
        QCOMPARE(model.index(0, sak::FileExplorerItemModel::TagsColumn).data().toString(),
                 QString());
        provided = {QStringLiteral("project-x")};
        model.refreshTags();
        QCOMPARE(model.index(0, sak::FileExplorerItemModel::TagsColumn).data().toString(),
                 QStringLiteral("project-x"));
    }

    void dualPaneStackActionFlipsSplitterOrientation() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1200, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(view);
        QVERIFY(view->menu());
        auto* splitter = child<QSplitter>(&panel, "fileExplorerPaneSplitter");
        QVERIFY(splitter);
        QCOMPARE(splitter->orientation(), Qt::Horizontal);

        // Stacking is inert until dual pane is active.
        QAction* stack = actionStartingWith(view->menu(), QStringLiteral("Stack Panes Vertically"));
        QVERIFY(stack);
        QVERIFY(!stack->isEnabled());

        actionStartingWith(view->menu(), QStringLiteral("Dual Pane"))->trigger();
        QApplication::processEvents();

        stack = actionStartingWith(view->menu(), QStringLiteral("Stack Panes Vertically"));
        QVERIFY(stack->isEnabled());
        stack->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(splitter->orientation(), Qt::Vertical);

        // Menu rebuild reflects the current orientation as checked.
        stack = actionStartingWith(view->menu(), QStringLiteral("Stack Panes Vertically"));
        QVERIFY(stack->isChecked());
        stack->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(splitter->orientation(), Qt::Horizontal);
    }

    void copyPasteRoundTripsLocalFileThroughClipboard() {
        // End-to-end M9 local paste: copy a file from one local folder through the explorer
        // Copy command, navigate to another local folder, Paste, and verify a byte-exact copy.
        QTemporaryDir source_dir;
        QTemporaryDir destination_dir;
        QVERIFY(source_dir.isValid());
        QVERIFY(destination_dir.isValid());
        const QByteArray payload = QByteArrayLiteral("sak paste round trip \x01\x02\x03 payload");
        const QString source_file = QDir(source_dir.path()).filePath(QStringLiteral("note.bin"));
        {
            QFile file(source_file);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(payload), payload.size());
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);

        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");

        const int file_row =
            navigateAndFindRow(pathEdit, table, source_dir.path(), QStringLiteral("note"));
        QVERIFY2(file_row >= 0, "source file not listed after navigation");
        table->selectRow(file_row);
        QApplication::processEvents();

        // Copy through the explorer command; the clipboard must carry the internal
        // payload plus real file URLs for OS interop.
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QApplication::processEvents();
        const QMimeData* mime = QApplication::clipboard()->mimeData();
        QVERIFY(mime);
        QVERIFY(mime->hasFormat(QStringLiteral("application/x-sak-file-explorer-items")));
        QVERIFY(mime->hasUrls());

        // Navigate to the destination folder and paste.
        pathEdit->setText(destination_dir.path());
        QTest::keyClick(pathEdit, Qt::Key_Return);
        QVERIFY(QTest::qWaitFor(
            [pathEdit, &destination_dir]() {
                return QDir::fromNativeSeparators(pathEdit->text())
                    .contains(QDir(destination_dir.path()).dirName());
            },
            5000));
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier);
        QApplication::processEvents();

        QFile copied(QDir(destination_dir.path()).filePath(QStringLiteral("note.bin")));
        QVERIFY2(waitForCompleteFile(copied, payload.size()),
                 "paste did not produce a complete, readable destination file");
        QVERIFY(copied.open(QIODevice::ReadOnly));
        QCOMPARE(copied.readAll(), payload);
    }

    void omnibarSearchModeShowsRecentsAndLiveSuggestions() {
        // Files Omnibar search mode: empty query lists the recent searches;
        // typed text debounces into live file suggestions; Enter on a file
        // suggestion navigates to it.
        sak::PortableSettings settings;
        settings.beginGroup(QStringLiteral("FileManagementExplorer"));
        settings.setValue(QStringLiteral("SearchHistory"),
                          QStringList{QStringLiteral("prior-query")});
        settings.endGroup();
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        {
            QFile file(QDir(dir.path()).filePath(QStringLiteral("sak-suggest-probe.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("suggestion payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        auto* searchButton = child<QPushButton>(&panel, "fileExplorerSearchButton");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY(searchButton);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("sak-suggest")) >=
                0);

        // The search button enters search mode: search placeholder + recents.
        searchButton->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(pathEdit->placeholderText(), QStringLiteral("Search for files and folders..."));
        auto* suggestions =
            panel.findChild<QListWidget*>(QStringLiteral("fileExplorerOmnibarSuggestions"));
        QVERIFY(suggestions);
        QTRY_VERIFY(suggestions->isVisible());
        bool recent_seen = false;
        for (int i = 0; i < suggestions->count(); ++i) {
            recent_seen = recent_seen ||
                          suggestions->item(i)->text() == QStringLiteral("prior-query");
        }
        QVERIFY2(recent_seen, "recent search query row missing");

        verifyLiveSearchSuggestionOpens(panel, pathEdit, suggestions, dir.path());
    }

    void verifyLiveSearchSuggestionOpens(sak::FileManagementExplorerPanel& panel,
                                         QLineEdit* pathEdit,
                                         QListWidget* suggestions,
                                         const QString& dir_path) {
        // Typing repopulates with debounced live matches carrying the path
        // (kSearchPathRole = UserRole + 9).
        QTest::keyClicks(pathEdit, QStringLiteral("sak-suggest-probe"));
        QTRY_VERIFY2_WITH_TIMEOUT(
            [suggestions]() {
                for (int i = 0; i < suggestions->count(); ++i) {
                    if (!suggestions->item(i)->data(Qt::UserRole + 9).isNull()) {
                        return true;
                    }
                }
                return false;
            }(),
            "no live file suggestion appeared",
            8000);

        // Enter on the file suggestion opens its location and selects it.
        for (int i = 0; i < suggestions->count(); ++i) {
            if (!suggestions->item(i)->data(Qt::UserRole + 9).isNull()) {
                suggestions->setCurrentRow(i);
                break;
            }
        }
        QTest::keyClick(pathEdit, Qt::Key_Return);
        QTRY_VERIFY(pathEdit->text().contains(dir_path.mid(3), Qt::CaseInsensitive) ||
                    pathEdit->text().compare(dir_path, Qt::CaseInsensitive) == 0);
        auto* omnibar = panel.findChild<sak::FileExplorerOmnibar*>();
        QVERIFY(omnibar);
        QCOMPARE(omnibar->mode(), sak::FileExplorerOmnibarMode::Path);
    }

    void evidenceReportsMatchTargetByPath() {
        // The Evidence pane surfaces live-cert report paths whose target_path matches the
        // current target; non-matching and malformed reports are ignored.
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString target_path =
            QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk9\\Partition2");
        const QDir dir(root.path());
        QVERIFY(dir.mkpath(QStringLiteral("run-a")));
        QVERIFY(dir.mkpath(QStringLiteral("run-b")));
        const auto writeReport = [](const QString& path, const QString& reportedTarget) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            const QString json =
                QStringLiteral("{\"targets\":[{\"target_path\":\"%1\"}]}")
                    .arg(QString(reportedTarget)
                             .replace(QStringLiteral("\\"), QStringLiteral("\\\\")));
            file.write(json.toUtf8());
        };
        writeReport(dir.filePath(QStringLiteral("run-a/report.json")), target_path);
        writeReport(dir.filePath(QStringLiteral("run-b/report.json")),
                    QStringLiteral("\\\\?\\GLOBALROOT\\Device\\Harddisk1\\Partition1"));
        {
            QFile junk(dir.filePath(QStringLiteral("run-b/notes.json")));
            QVERIFY(junk.open(QIODevice::WriteOnly));
            junk.write("not json at all");
        }

        const QStringList matches =
            sak::FileManagementExplorerPanel::evidenceReportsForTarget(root.path(), target_path);
        QCOMPARE(matches.size(), 1);
        QVERIFY(matches.first().contains(QStringLiteral("run-a")));

        // No target path -> no matches.
        QVERIFY(sak::FileManagementExplorerPanel::evidenceReportsForTarget(root.path(), QString())
                    .isEmpty());
    }

    void commandPaletteFilterNarrowsAndExecutesInline() {
        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        QVERIFY(targetList);
        QVERIFY2(firstTargetRow(targetList) >= 0,
                 "Injected temporary local target row is missing.");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(pathEdit);
        panel.setFocus();
        QTest::keyClick(&panel, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        QApplication::processEvents();
        auto* suggestions =
            panel.findChild<QListWidget*>(QStringLiteral("fileExplorerOmnibarSuggestions"));
        QVERIFY(suggestions);
        const int fullCount = suggestions->count();
        QVERIFY(fullCount > 0);

        // Typing narrows by case-insensitive contains (Files palette filter).
        QTest::keyClicks(pathEdit, QStringLiteral("Hidden"));
        QApplication::processEvents();
        const int filteredCount = suggestions->count();
        QVERIFY(filteredCount > 0);
        QVERIFY(filteredCount < fullCount);
        // ToggleHiddenItems is the only command whose searchable text matches, and the row
        // label carries its shortcut suffix. The count floor and the fragment hide both a
        // dropped suffix and a filter that stopped narrowing.
        QCOMPARE(filteredCount, 1);
        QCOMPARE(suggestions->item(0)->text(), QStringLiteral("Hidden Items (Ctrl+H)"));

        // Enter executes the selected suggestion (ToggleHiddenItems) and the
        // omnibar reverts to Path mode.
        auto* pane = panel.findChild<sak::FileExplorerPane*>();
        QVERIFY(pane);
        const bool hidden_before = pane->showHiddenItems();
        QTest::keyClick(pathEdit, Qt::Key_Return);
        QApplication::processEvents();
        QTRY_COMPARE(pane->showHiddenItems(), !hidden_before);
        QTRY_VERIFY(!suggestions->isVisible());
        auto* omnibar = panel.findChild<sak::FileExplorerOmnibar*>();
        QVERIFY(omnibar);
        QCOMPARE(omnibar->mode(), sak::FileExplorerOmnibarMode::Path);
    }

    // Review 5 (Z12): in the light theme the palette's results let the listing show through
    // (#f5f5f6, 1.09:1), and one result filled a 312 px box. Opaque in both themes, as tall as
    // its results.
    void commandPaletteIsOpaqueAndAsTallAsItsResults() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            DeterministicExplorerPanel panel;
            panel.resize(1100, 700);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
            QVERIFY(pathEdit);
            panel.setFocus();
            QTest::keyClick(&panel, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
            QApplication::processEvents();
            QTest::keyClicks(pathEdit, QStringLiteral("Hidden"));
            QApplication::processEvents();
            auto* suggestions =
                panel.findChild<QListWidget*>(QStringLiteral("fileExplorerOmnibarSuggestions"));
            QVERIFY(suggestions && suggestions->count() == 1);
            QWidget* frame = suggestions->parentWidget();
            QVERIFY(frame && frame->isVisible());
            const int one_row = suggestions->sizeHintForRow(0);
            QVERIFY2(
                frame->height() <= one_row + 8,
                qPrintable(
                    QStringLiteral("%1 px for one %2 px row").arg(frame->height()).arg(one_row)));
            // Read with the row unselected, clear of its text: the popup's own fill.
            suggestions->setCurrentRow(-1);
            suggestions->clearSelection();
            QApplication::processEvents();
            const QImage drawn = panel.grab().toImage();
            const QPoint inside = frame->mapTo(&panel,
                                               QPoint(frame->width() - 6, frame->height() / 2));
            const QColor base = QApplication::palette().color(QPalette::Base);
            QVERIFY2(drawn.pixelColor(inside).rgb() == base.rgb(),
                     qPrintable(QStringLiteral("%1 inside the popup, the base is %2")
                                    .arg(drawn.pixelColor(inside).name(), base.name())));
        }
    }

    void commandPaletteReportsNoMatchRow() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(pathEdit);
        panel.setFocus();
        QTest::keyClick(&panel, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        QApplication::processEvents();
        auto* suggestions =
            panel.findChild<QListWidget*>(QStringLiteral("fileExplorerOmnibarSuggestions"));
        QVERIFY(suggestions);

        // Files NoCommandsFound: a single non-selectable row reports the miss.
        QTest::keyClicks(pathEdit, QStringLiteral("zz-no-such-command"));
        QApplication::processEvents();
        QCOMPARE(suggestions->count(), 1);
        QCOMPARE(suggestions->item(0)->flags(), Qt::NoItemFlags);
        // A row that lost .arg(needle) still contains the fragment.
        QCOMPARE(suggestions->item(0)->text(),
                 QStringLiteral("There are no commands containing zz-no-such-command"));
    }

    // Review 3: with one pane open, "compare" answered "There are no commands containing compare"
    // while the right-click menu listed Compare Panes and why it was off. A match that cannot run
    // yet is named, grayed, with what it needs.
    void commandPaletteNamesAMatchThatCannotRunYet() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(pathEdit);
        panel.setFocus();
        QTest::keyClick(&panel, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        QApplication::processEvents();
        auto* suggestions =
            panel.findChild<QListWidget*>(QStringLiteral("fileExplorerOmnibarSuggestions"));
        QVERIFY(suggestions);
        QTest::keyClicks(pathEdit, QStringLiteral("compare"));
        QApplication::processEvents();
        QCOMPARE(suggestions->count(), 1);
        QCOMPARE(suggestions->item(0)->flags(), Qt::NoItemFlags);
        QCOMPARE(suggestions->item(0)->text(),
                 QStringLiteral("Compare Panes - Enable dual pane first."));
    }

    // A toggle shows its state, as Show Hidden Items does. Unmarked, a click on Dual Pane with two
    // panes open, as a restored session leaves them, closed the second pane.
    void dualPaneMenuItemShowsItsState() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1200, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(view && view->menu());
        QAction* dualPane = actionStartingWith(view->menu(), QStringLiteral("Dual Pane"));
        QVERIFY(dualPane);
        QVERIFY(dualPane->isCheckable());
        QVERIFY(!dualPane->isChecked());
        dualPane->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(panel.findChildren<sak::FileExplorerPane*>().size(), 2);
        dualPane = actionStartingWith(view->menu(), QStringLiteral("Dual Pane"));
        QVERIFY(dualPane);
        QVERIFY(dualPane->isChecked());
        // Review 5: the state has to show. Under the theme a checked entry with an icon draws the
        // icon where the tick goes, and Dual Pane read the same on and off; every on/off toggle in
        // the view menu is drawn with a tick, so none carries an icon. (The layouts are one
        // exclusive choice, and the view button shows the current one with its icon.)
        for (QAction* action : view->menu()->actions()) {
            const bool layout = action->actionGroup() != nullptr &&
                                action->actionGroup()->isExclusive();
            if (action->isCheckable() && !layout) {
                QVERIFY2(action->icon().isNull(), qPrintable(action->text()));
            }
        }
    }

    // Review 5 (Z11): the view menu's "Item size" label was drawn in #cbd5e1 (1.36:1; dark
    // #334155, 1.72:1) beside a live slider, on a gray band of its own. In the theme, both themes,
    // the label reads as the menu's entries do, on the menu's own fill.
    void theItemSizeRowReadsAsTheMenuDoes() {
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        for (const auto mode : {sak::ui::AppThemeMode::Light, sak::ui::AppThemeMode::Dark}) {
            sak::ui::applyWindows11Theme(*qApp, mode);
            sak::FileManagementExplorerPanel panel;
            panel.resize(1200, 760);
            panel.show();
            QVERIFY(QTest::qWaitForWindowExposed(&panel));
            auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
            QVERIFY(view && view->menu());
            QMenu* menu = view->menu();
            menu->popup(view->mapToGlobal(QPoint(0, view->height())));
            QVERIFY(QTest::qWaitForWindowExposed(menu));
            const auto close = qScopeGuard([menu]() { menu->hide(); });
            auto* row = menu->findChild<QWidget*>(QStringLiteral("fileExplorerItemSizeRow"));
            QVERIFY(row != nullptr);
            QLabel* label = row->findChild<QLabel*>();
            QVERIFY(label != nullptr && label->isEnabled());
            const QImage drawn = menu->grab().toImage();
            const QPoint at = label->mapTo(menu, QPoint(0, 0));
            const QColor fill = drawn.pixelColor(at.x() - 2, at.y() + 2);
            const QColor menu_fill = drawn.pixelColor(menu->width() / 2, 3);
            double best = 1.0;
            for (int y = at.y(); y < at.y() + label->height(); ++y) {
                for (int x = at.x(); x < at.x() + label->width(); ++x) {
                    best = std::max(best, contrastBetween(drawn.pixelColor(x, y), fill));
                }
            }
            const char* theme = mode == sak::ui::AppThemeMode::Dark ? "dark" : "light";
            QVERIFY2(best >= 4.5,
                     qPrintable(QStringLiteral("%1: \"Item size\" at %2:1")
                                    .arg(QLatin1String(theme))
                                    .arg(best, 0, 'f', 2)));
            QVERIFY2(fill.rgb() == menu_fill.rgb(),
                     qPrintable(QStringLiteral("%1: the row on %2, the menu %3")
                                    .arg(QLatin1String(theme), fill.name(), menu_fill.name())));
        }
    }

    // Review 5 (Z9): side by side, each pane's Type read "Dire" with Size and Modified off behind a
    // scroll bar, and the two panes ended 16 px apart, one footer a line taller. Every column in
    // view in both panes, and both end at one height.
    void dualPanesShowEveryColumnAndEndTogether() {
        // The first-run columns, not widths an earlier test saved.
        QCoreApplication::setOrganizationName(QStringLiteral("SAKUtilityTests"));
        QCoreApplication::setApplicationName(QStringLiteral("FileExplorerPanelTests"));
        {
            sak::PortableSettings settings;
            settings.beginGroup(QStringLiteral("FileExplorerDetailsView"));
            settings.remove(QString());
            settings.endGroup();
        }
        DeterministicExplorerPanel panel;
        panel.resize(1280, 760);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(view && view->menu());
        QAction* dualPane = actionStartingWith(view->menu(), QStringLiteral("Dual Pane"));
        QVERIFY(dualPane);
        dualPane->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        const auto panes = panel.findChildren<sak::FileExplorerPane*>();
        QCOMPARE(panes.size(), 2);
        for (const sak::FileExplorerPane* pane : panes) {
            auto* table = pane->findChild<sak::FileExplorerDetailsView*>();
            QVERIFY(table != nullptr);
            QTRY_VERIFY(table->isVisible());
            QStringList widths;
            for (int column = 0; column < table->model()->columnCount(); ++column) {
                if (!table->isColumnHidden(column)) {
                    widths << QStringLiteral("%1 %2")
                                  .arg(
                                      table->model()->headerData(column, Qt::Horizontal).toString())
                                  .arg(table->columnWidth(column));
                }
            }
            QVERIFY2(table->horizontalHeader()->length() <= table->viewport()->width(),
                     qPrintable(QStringLiteral("%1 px of columns in a %2 px pane: %3")
                                    .arg(table->horizontalHeader()->length())
                                    .arg(table->viewport()->width())
                                    .arg(widths.join(QStringLiteral(", ")))));
        }
        const auto bottom_of = [&panel](const sak::FileExplorerPane* pane) {
            const auto* table = pane->findChild<sak::FileExplorerDetailsView*>();
            return table->mapTo(&panel, QPoint(0, table->height())).y();
        };
        QTRY_COMPARE(bottom_of(panes.at(0)), bottom_of(panes.at(1)));
    }

    void duplicateTabClonesCurrentTab() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* tabs = child<QTabBar>(&panel, "fileExplorerTabBar");
        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(tabs);
        QVERIFY(view);
        QVERIFY(view->menu());
        QCOMPARE(tabs->count(), 1);

        QAction* duplicate = actionStartingWith(view->menu(), QStringLiteral("Duplicate Tab"));
        QVERIFY(duplicate);
        QVERIFY(duplicate->isEnabled());
        duplicate->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(tabs->count(), 2);
    }

    void reopenClosedTabRestoresLastClosedTab() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        auto* tabs = child<QTabBar>(&panel, "fileExplorerTabBar");
        auto* newTab = child<QPushButton>(&panel, "fileExplorerNewTabButton");
        auto* view = child<QToolButton>(&panel, "fileExplorerViewButton");
        QVERIFY(tabs);
        QVERIFY(newTab);
        QVERIFY(view);

        // Reopen is disabled until a tab has actually been closed.
        QVERIFY(
            !actionStartingWith(view->menu(), QStringLiteral("Reopen Closed Tab"))->isEnabled());

        newTab->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QCOMPARE(tabs->count(), 2);

        QWidget* closeButton = tabs->tabButton(1, QTabBar::RightSide);
        if (!closeButton) {
            closeButton = tabs->tabButton(1, QTabBar::LeftSide);
        }
        QVERIFY(closeButton);
        QTest::mouseClick(closeButton, Qt::LeftButton);
        QApplication::processEvents();
        QCOMPARE(tabs->count(), 1);

        // Run "Reopen Closed Tab" through the inline palette (it now resolves
        // to enabled from the live context) to restore the closed tab.
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        QVERIFY(pathEdit);
        panel.setFocus();
        QTest::keyClick(&panel, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        QApplication::processEvents();
        auto* suggestions =
            panel.findChild<QListWidget*>(QStringLiteral("fileExplorerOmnibarSuggestions"));
        QVERIFY(suggestions);
        QTest::keyClicks(pathEdit, QStringLiteral("Reopen Closed Tab"));
        QApplication::processEvents();
        // Exactly one command matches the typed phrase, and its label carries the shortcut.
        // The count floor plus the prefix probe accept a dropped suffix and extra rows.
        QCOMPARE(suggestions->count(), 1);
        QCOMPARE(suggestions->item(0)->text(), QStringLiteral("Reopen Closed Tab (Ctrl+Shift+T)"));
        QTest::keyClick(pathEdit, Qt::Key_Return);
        QApplication::processEvents();
        QCOMPARE(tabs->count(), 2);
    }

    void transferWorkerCopiesTreeReportsProgressAndCancels() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkpath(QStringLiteral("bundle/deep")));
        QVERIFY(root.mkdir(QStringLiteral("dest")));
        const auto writeFile = [](const QString& path, const QByteArray& data) {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(data), data.size());
        };
        const QByteArray big_payload(1'500'000, 'a');
        const QByteArray leaf_payload(500'000, 'b');
        writeFile(root.filePath(QStringLiteral("bundle/a.bin")), big_payload);
        writeFile(root.filePath(QStringLiteral("bundle/deep/b.bin")), leaf_payload);

        // Full run: discovery counts the tree, byte progress reaches the
        // total, and the copy lands byte-exact.
        sak::FileExplorerTransferRequest request;
        request.source_target = sak::FileManagementFileSystemBridge::localTarget(dir.path());
        request.destination_target = request.source_target;
        request.items = {{root.filePath(QStringLiteral("bundle")),
                          root.filePath(QStringLiteral("dest/bundle")),
                          0,
                          true}};
        request.raw_read_cap = 512ULL * 1024 * 1024;
        sak::FileExplorerTransferWorker worker(request);
        QSignalSpy progress_spy(&worker, &sak::FileExplorerTransferWorker::statusProgress);
        QSignalSpy finished_spy(&worker, &QThread::finished);
        worker.start();
        QTRY_COMPARE_WITH_TIMEOUT(finished_spy.count(), 1, 10'000);
        QVERIFY2(worker.blockers().isEmpty(),
                 qPrintable(worker.blockers().join(QStringLiteral("; "))));
        QCOMPARE(worker.completedItems().size(), 1);
        QFile copied(root.filePath(QStringLiteral("dest/bundle/deep/b.bin")));
        QVERIFY(copied.open(QIODevice::ReadOnly));
        QCOMPARE(copied.readAll(), leaf_payload);
        QVERIFY(progress_spy.count() > 0);
        const auto last = progress_spy.last().first().value<sak::FileExplorerStatusProgress>();
        QVERIFY(last.enumeration_completed);
        QCOMPARE(last.processed_size,
                 static_cast<qint64>(big_payload.size() + leaf_payload.size()));
        QCOMPARE(last.total_size, last.processed_size);
        QCOMPARE(last.processed_items_count, 1);

        // Cancel at start (WorkerBase::run resets the stop flag on entry, so
        // the request lands via started() on the worker thread): the worker
        // reports canceled and copies nothing.
        sak::FileExplorerTransferRequest canceled_request = request;
        canceled_request.items = {{root.filePath(QStringLiteral("bundle")),
                                   root.filePath(QStringLiteral("dest/bundle2")),
                                   0,
                                   true}};
        sak::FileExplorerTransferWorker canceled_worker(canceled_request);
        QSignalSpy cancelled_spy(&canceled_worker, &WorkerBase::cancelled);
        QSignalSpy canceled_finished(&canceled_worker, &QThread::finished);
        connect(&canceled_worker,
                &WorkerBase::started,
                &canceled_worker,
                &WorkerBase::requestStop,
                Qt::DirectConnection);
        canceled_worker.start();
        QTRY_COMPARE_WITH_TIMEOUT(canceled_finished.count(), 1, 10'000);
        QCOMPARE(cancelled_spy.count(), 1);
        QVERIFY(canceled_worker.completedItems().isEmpty());
        QVERIFY(!QDir(root.filePath(QStringLiteral("dest/bundle2"))).exists());
    }

    void incompleteCopyIsNotReportedAsACompletedItem() {
        // R5 p9_filemgmt-10: completedItems() promises "landed whole", but an ordinary
        // (non-move) copy was appended to it on transferEntry's plain ok, even when the
        // walk silently dropped entries at the depth bound. Such a copy must now be
        // reported as a failed item with a blocker instead. Since lane CAPFIX the walk
        // itself fails at the depth guard, naming the folder it stopped at.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QString deep = QStringLiteral("tree");
        for (int level = 0; level < 40; ++level) {
            deep += QStringLiteral("/d");
        }
        QVERIFY(root.mkpath(deep));
        {
            QFile bottom(root.filePath(deep + QStringLiteral("/leaf.txt")));
            QVERIFY(bottom.open(QIODevice::WriteOnly));
            QVERIFY(bottom.write("deep leaf") > 0);
        }
        QVERIFY(root.mkdir(QStringLiteral("dest")));

        sak::FileExplorerTransferRequest request;
        request.source_target = sak::FileManagementFileSystemBridge::localTarget(dir.path());
        request.destination_target = request.source_target;
        request.items = {{root.filePath(QStringLiteral("tree")),
                          root.filePath(QStringLiteral("dest/tree")),
                          0,
                          true}};
        request.raw_read_cap = 512ULL * 1024 * 1024;
        sak::FileExplorerTransferWorker worker(request);
        QSignalSpy finished_spy(&worker, &QThread::finished);
        worker.start();
        QTRY_COMPARE_WITH_TIMEOUT(finished_spy.count(), 1, 20'000);

        QVERIFY2(worker.completedItems().isEmpty(),
                 "a copy that dropped entries was still listed as completed");
        // Both path arguments, in order: the joined-substring probe hides a mis-pairing of
        // source and destination -- the classic bug in a two-.arg() message -- and hides the
        // list size, so extra blockers from the depth cap would go unnoticed.
        constexpr int kStoppedDepth = 33;  // one past the walk's 32-folder depth guard
        QString stopped = root.filePath(QStringLiteral("tree"));
        for (int level = 0; level < kStoppedDepth; ++level) {
            stopped += QStringLiteral("/d");
        }
        QCOMPARE(worker.blockers(),
                 (QStringList{
                     QStringLiteral("Folder import stopped at %1: it lies more than 32 folders "
                                    "below the folder being copied, so its contents (1 item) were "
                                    "not copied. Nothing more was copied after it, and the import "
                                    "is marked failed because it is incomplete.")
                         .arg(stopped)}));
        // The source is untouched (this is a copy, not a move).
        QVERIFY(QFileInfo(root.filePath(QStringLiteral("tree"))).isDir());
    }

    void itemCountedAndZeroByteRunsReachATerminalStatus() {
        // R5 p9_filemgmt-11: the reporter's auto-success needs a non-zero size
        // denominator, which the delete family (and a batch of zero-byte files) never
        // has, and execute() only ever set Cancelled/Failed. A clean run therefore sat
        // at InProgress forever: the card spun and completed-item cleanup never reaped
        // it. execute() now sets Success explicitly on a clean run.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        {
            QFile doomed(root.filePath(QStringLiteral("doomed.txt")));
            QVERIFY(doomed.open(QIODevice::WriteOnly));
            QVERIFY(doomed.write("delete me") > 0);
        }

        sak::FileExplorerTransferRequest deletion;
        deletion.source_target = sak::FileManagementFileSystemBridge::localTarget(dir.path());
        deletion.destination_target = deletion.source_target;
        deletion.kind = sak::FileExplorerTransferKind::Delete;
        deletion.items = {{root.filePath(QStringLiteral("doomed.txt")), QString(), 9, false}};
        sak::FileExplorerTransferWorker delete_worker(deletion);
        QSignalSpy delete_progress(&delete_worker,
                                   &sak::FileExplorerTransferWorker::statusProgress);
        QSignalSpy delete_finished(&delete_worker, &QThread::finished);
        delete_worker.start();
        QTRY_COMPARE_WITH_TIMEOUT(delete_finished.count(), 1, 10'000);
        QVERIFY2(delete_worker.blockers().isEmpty(),
                 qPrintable(delete_worker.blockers().join(QStringLiteral("; "))));
        QVERIFY(!QFile::exists(root.filePath(QStringLiteral("doomed.txt"))));
        QVERIFY(delete_progress.count() > 0);
        QCOMPARE(delete_progress.last().first().value<sak::FileExplorerStatusProgress>().status,
                 sak::FileExplorerReturnResult::Success);

        // A byte-moving transfer whose items are all zero-byte has the same zero
        // denominator, so it needs the same explicit terminal status.
        QVERIFY(root.mkdir(QStringLiteral("empty-dest")));
        {
            QFile empty(root.filePath(QStringLiteral("empty.txt")));
            QVERIFY(empty.open(QIODevice::WriteOnly));
        }
        sak::FileExplorerTransferRequest copy;
        copy.source_target = deletion.source_target;
        copy.destination_target = deletion.source_target;
        copy.items = {{root.filePath(QStringLiteral("empty.txt")),
                       root.filePath(QStringLiteral("empty-dest/empty.txt")),
                       0,
                       false}};
        sak::FileExplorerTransferWorker copy_worker(copy);
        QSignalSpy copy_progress(&copy_worker, &sak::FileExplorerTransferWorker::statusProgress);
        QSignalSpy copy_finished(&copy_worker, &QThread::finished);
        copy_worker.start();
        QTRY_COMPARE_WITH_TIMEOUT(copy_finished.count(), 1, 10'000);
        QVERIFY2(copy_worker.blockers().isEmpty(),
                 qPrintable(copy_worker.blockers().join(QStringLiteral("; "))));
        QCOMPARE(copy_worker.completedItems().size(), 1);
        QVERIFY(copy_progress.count() > 0);
        QCOMPARE(copy_progress.last().first().value<sak::FileExplorerStatusProgress>().status,
                 sak::FileExplorerReturnResult::Success);
    }

    void recycleRefusesVolumesWithoutABinInsteadOfDeletingPermanently() {
        // R5 p9_filemgmt-7: on a volume with no Recycle Bin (a UNC share is the
        // canonical case) the shell's FOF_ALLOWUNDO delete is PERMANENT, so a recycle
        // there silently destroyed the item while the worker reported a recoverable
        // move to the bin. The worker now refuses outright and names the reason. The
        // path is rejected before any shell/network call, so no host is contacted.
        sak::FileExplorerTransferRequest request;
        request.source_target = sak::FileManagementFileSystemBridge::localTarget(QString());
        request.destination_target = request.source_target;
        request.kind = sak::FileExplorerTransferKind::Recycle;
        request.items = {
            {QStringLiteral("\\\\sak-no-such-host\\share\\payload.txt"), QString(), 0, false}};
        sak::FileExplorerTransferWorker worker(request);
        QSignalSpy finished_spy(&worker, &QThread::finished);
        worker.start();
        QTRY_COMPARE_WITH_TIMEOUT(finished_spy.count(), 1, 10'000);

        QVERIFY(worker.completedItems().isEmpty());
        // The whole blocker: the sibling this test exists to exclude is "Could not move %1 to
        // the Recycle Bin.", which is what a regressed pathVolumeHasRecycleBin would produce
        // after actually attempting the shell delete.
        QCOMPARE(worker.blockers(),
                 (QStringList{QStringLiteral("\\\\sak-no-such-host\\share\\payload.txt is not on "
                                             "a volume with a Recycle Bin, so it was left in "
                                             "place; use Delete to remove it permanently.")}));
    }

    void pasteCopyRunsOnWorkerWithStatusCards() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QDir root(dir.path());
        QVERIFY(root.mkdir(QStringLiteral("pocket")));
        {
            QFile file(root.filePath(QStringLiteral("payload.txt")));
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("worker paste payload") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("payload")) >= 0);

        // Copy + paste into the selected folder runs on the transfer worker:
        // the file lands, and the Files two-card pattern leaves one terminal
        // Success card ("Copied 1 item to ...") in the status center.
        QVERIFY(selectRowStable(table, QStringLiteral("payload")));
        QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
        QVERIFY(selectRowStable(table, QStringLiteral("pocket")));
        QTest::keyClick(table, Qt::Key_V, Qt::ControlModifier | Qt::ShiftModifier);
        const QString pasted = root.filePath(QStringLiteral("pocket/payload.txt"));
        QVERIFY2(QTest::qWaitFor([&pasted]() { return QFile::exists(pasted); }, 5000),
                 "worker paste did not land");
        QTRY_COMPARE(panel.statusCenterModel()->inProgressCount(), 0);
        QTRY_VERIFY(panel.statusCenterModel()->hasAnyItem());
        const auto* card = panel.statusCenterModel()->items().first();
        QCOMPARE(card->kind(), sak::FileExplorerStatusItemKind::Successful);
        QCOMPARE(card->header(), QStringLiteral("Copied 1 item to \"pocket\""));
    }

    // The flyout was a plain child of the window: the page showed through it, it stayed over every
    // other page, and it took the clicks meant for the Search button under it (screen check,
    // 2027-01-01). It is a popup with a surface of its own; a press outside closes it, and that
    // press goes no further, so its own button does not open it again.
    void statusCenterFlyoutIsAPopupWithItsOwnSurface() {
        constexpr int kInside = 4;
        constexpr int kOutside = -40;
        const auto restore = qScopeGuard(
            []() { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
        sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Dark);
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* button = child<QPushButton>(&panel, "fileExplorerStatusCenterButton");
        QVERIFY(button);
        QTest::mouseClick(button, Qt::LeftButton);
        auto* flyout =
            panel.window()->findChild<QFrame*>(QStringLiteral("fileExplorerStatusCenterFlyout"));
        QVERIFY(flyout);
        QTRY_VERIFY(flyout->isVisible());
        QVERIFY(flyout->windowType() == Qt::Popup);
        QVERIFY(flyout->testAttribute(Qt::WA_NoMouseReplay));
        const QColor surface = flyout->palette().color(QPalette::Base);
        QCOMPARE(flyout->grab().toImage().pixelColor(kInside, kInside).name(), surface.name());

        const QPointF outside(kOutside, kOutside);
        QMouseEvent press(QEvent::MouseButtonPress,
                          outside,
                          flyout->mapToGlobal(outside),
                          Qt::LeftButton,
                          Qt::LeftButton,
                          Qt::NoModifier);
        QApplication::sendEvent(flyout, &press);
        QTRY_VERIFY(!flyout->isVisible());
    }

    void statusCenterFlyoutOpensWithEmptyState() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        // Files ShowStatusCenterButton at the toolbar's right edge toggles
        // the flyout; with no operations it shows the empty state and a
        // disabled "Clear completed".
        auto* button = child<QPushButton>(&panel, "fileExplorerStatusCenterButton");
        QVERIFY(button);
        QVERIFY(!button->icon().isNull());
        QTest::mouseClick(button, Qt::LeftButton);
        QApplication::processEvents();
        auto* flyout =
            panel.window()->findChild<QFrame*>(QStringLiteral("fileExplorerStatusCenterFlyout"));
        QVERIFY(flyout);
        QTRY_VERIFY(flyout->isVisible());
        auto* title = child<QLabel>(flyout, "fileExplorerStatusCenterTitle");
        QVERIFY(title);
        QCOMPARE(title->text(), QStringLiteral("Status center"));
        auto* empty = child<QLabel>(flyout, "fileExplorerStatusEmptyLabel");
        QVERIFY(empty);
        QVERIFY(empty->isVisible());
        QCOMPARE(empty->text(), QStringLiteral("No ongoing file operations"));
        auto* clear = child<QPushButton>(flyout, "fileExplorerStatusClearCompleted");
        QVERIFY(clear);
        QVERIFY(!clear->isEnabled());

        // Second click closes the flyout again.
        QTest::mouseClick(button, Qt::LeftButton);
        QTRY_VERIFY(!flyout->isVisible());
    }

    void verifyInProgressCardAndCancel(QFrame* flyout, sak::FileExplorerStatusCenterItem* item) {
        auto* card = flyout->findChild<QFrame*>(QStringLiteral("fileExplorerStatusCard"));
        QVERIFY(card);
        auto* title = child<QLabel>(card, "fileExplorerStatusCardTitle");
        QVERIFY(title);
        QCOMPARE(title->text(), QStringLiteral("Discovered 2 items"));
        auto* progressBar = child<QProgressBar>(card, "fileExplorerStatusCardProgressBar");
        QVERIFY(progressBar);
        QVERIFY(progressBar->isVisible());
        // In-progress cards carry no dismiss X (Files CloseItemButton loads
        // only for completed cards) but do offer the expand chevron.
        auto* dismiss = child<QToolButton>(card, "fileExplorerStatusCardDismiss");
        QVERIFY(dismiss);
        QVERIFY(!dismiss->isVisible());
        auto* expand = child<QToolButton>(card, "fileExplorerStatusCardExpand");
        QVERIFY(expand);
        QVERIFY(expand->isVisible());

        // A progress report drives the bar; expanding swaps it for the speed
        // graph with the Speed/Name rows (Files expanded card).
        sak::FileExplorerStatusProgress progress;
        progress.enumeration_completed = true;
        progress.total_size = 1000;
        progress.processed_size = 400;
        progress.items_count = 2;
        progress.processed_items_count = 1;
        progress.size_speed = 800.0;
        progress.file_name = QStringLiteral("a.txt");
        item->reportProgress(progress);
        QApplication::processEvents();
        QCOMPARE(progressBar->value(), 40);
        expand->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        auto* graphFrame = child<QFrame>(card, "fileExplorerStatusCardGraphFrame");
        QVERIFY(graphFrame);
        QTRY_VERIFY(graphFrame->isVisible());
        QVERIFY(!progressBar->isVisible());
        auto* speed = child<QLabel>(card, "fileExplorerStatusCardSpeed");
        QVERIFY(speed);
        QCOMPARE(speed->text(), QStringLiteral("Speed: 800 B/s"));
        auto* name = child<QLabel>(card, "fileExplorerStatusCardName");
        QVERIFY(name);
        QVERIFY(name->isVisible());
        QCOMPARE(name->text(), QStringLiteral("Name: a.txt"));
        expand->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();

        // Cancel through the more-options flyout: the card flags Canceling,
        // goes indeterminate, and loses its cancel affordance.
        auto* more = child<QToolButton>(card, "fileExplorerStatusCardMore");
        QVERIFY(more);
        QVERIFY(more->isVisible());
        auto* cancelAction =
            card->findChild<QAction*>(QStringLiteral("fileExplorerStatusCardCancel"));
        QVERIFY(cancelAction);
        cancelAction->trigger();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
        QApplication::processEvents();
        QVERIFY(item->isCancelRequested());
        // requestCancel prepends, so the surviving tail is the contract: the rebuilt copy
        // header plus the live percentage the progress report above drove to 40.
        QCOMPARE(title->text(), QStringLiteral("Canceling - Copying 2 items to \"Bundle\" (40%)"));
        QVERIFY(!more->isVisible());
    }

    void statusCenterCardsRenderCancelAndDismiss() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));

        // An in-progress copy card: the toolbar button swaps its icon for the
        // ring+badge overlays (Files hides the icon while the ring shows).
        sak::FileExplorerStatusCardRequest request;
        request.operation = sak::FileExplorerOperationType::Copy;
        request.result = sak::FileExplorerReturnResult::InProgress;
        request.destination = {QStringLiteral("C:/exports/Bundle")};
        request.items_count = 2;
        request.can_provide_progress = true;
        request.cancelable = true;
        auto* item = panel.statusCenterModel()->addItem(request);
        auto* button = child<QPushButton>(&panel, "fileExplorerStatusCenterButton");
        QVERIFY(button);
        QTRY_VERIFY(button->icon().isNull());

        QTest::mouseClick(button, Qt::LeftButton);
        QApplication::processEvents();
        auto* flyout =
            panel.window()->findChild<QFrame*>(QStringLiteral("fileExplorerStatusCenterFlyout"));
        QVERIFY(flyout);
        QTRY_VERIFY(flyout->isVisible());
        verifyInProgressCardAndCancel(flyout, item);
        if (QTest::currentTestFailed()) {
            return;
        }

        // The Files two-card pattern: the in-progress card is removed and a
        // terminal success card takes its place, dismissible via its X.
        panel.statusCenterModel()->removeItem(item);
        request.result = sak::FileExplorerReturnResult::Success;
        request.cancelable = false;
        panel.statusCenterModel()->addItem(request);
        QApplication::processEvents();
        auto* card = flyout->findChild<QFrame*>(QStringLiteral("fileExplorerStatusCard"));
        QVERIFY(card);
        auto* titleLabel = child<QLabel>(card, "fileExplorerStatusCardTitle");
        QVERIFY(titleLabel);
        QCOMPARE(titleLabel->text(), QStringLiteral("Copied 2 items to \"Bundle\""));
        auto* dismiss = child<QToolButton>(card, "fileExplorerStatusCardDismiss");
        QVERIFY(dismiss);
        QTRY_VERIFY(dismiss->isVisible());
        QTest::mouseClick(dismiss, Qt::LeftButton);
        QApplication::processEvents();
        QVERIFY(!panel.statusCenterModel()->hasAnyItem());
        auto* empty = child<QLabel>(flyout, "fileExplorerStatusEmptyLabel");
        QVERIFY(empty);
        QTRY_VERIFY(empty->isVisible());
    }

    void statusCenterTerminalProgressHeadersDropLivePercentage() {
        struct TerminalCase {
            sak::FileExplorerReturnResult result{};
            sak::FileExplorerStatusItemKind kind{};
            QString header;
        };
        const std::array cases{
            TerminalCase{sak::FileExplorerReturnResult::Success,
                         sak::FileExplorerStatusItemKind::Successful,
                         QStringLiteral("Deleted 1 item from \"example\"")},
            TerminalCase{sak::FileExplorerReturnResult::Failed,
                         sak::FileExplorerStatusItemKind::Error,
                         QStringLiteral("Error deleting 1 item from \"example\"")},
            TerminalCase{sak::FileExplorerReturnResult::Cancelled,
                         sak::FileExplorerStatusItemKind::Canceled,
                         QStringLiteral("Canceled deleting 1 item from \"example\"")},
        };
        for (const auto& terminal : cases) {
            sak::FileExplorerStatusCardRequest request;
            request.operation = sak::FileExplorerOperationType::Delete;
            request.source = {QStringLiteral("C:/fixtures/example/doomed.txt")};
            request.items_count = 1;
            request.can_provide_progress = true;
            sak::FileExplorerStatusCenterItem item(request);
            sak::FileExplorerStatusProgress progress;
            progress.status = terminal.result;
            progress.enumeration_completed = true;
            progress.total_size = 9;
            progress.processed_size = 9;
            progress.items_count = 1;
            progress.processed_items_count = 1;
            item.reportProgress(progress);
            QCOMPARE(item.kind(), terminal.kind);
            QCOMPARE(item.progressPercentage(), 100);
            QCOMPARE(item.header(), terminal.header);
        }
    }

    void permanentDeleteRunsOnWorkerWithDeleteCard() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString doomed = QDir(dir.path()).filePath(QStringLiteral("doomed.txt"));
        {
            QFile file(doomed);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QVERIFY(file.write("delete me") > 0);
        }

        DeterministicExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* targetList = child<QListWidget>(&panel, "fileExplorerTargetList");
        auto* pathEdit = child<QLineEdit>(&panel, "fileExplorerPathEdit");
        auto* table = child<QTableView>(&panel, "fileExplorerTable");
        QVERIFY(targetList);
        QVERIFY(pathEdit);
        QVERIFY(table);
        QVERIFY2(selectLocalTargetRow(targetList, pathEdit, deterministicLocalRoot().path()) >= 0,
                 "Injected temporary local target was not selectable.");
        QVERIFY(navigateAndFindRow(pathEdit, table, dir.path(), QStringLiteral("doomed")) >= 0);

        // Shift+Delete: permanent delete runs on the worker and posts the
        // Files Delete-family card ("Deleted N items from ...").
        QVERIFY(selectRowStable(table, QStringLiteral("doomed")));
        panel.activateWindow();
        table->setFocus();
        QApplication::processEvents();
        QString question_text;
        armAutoAcceptQuestion(&question_text);
        QTest::keyClick(table, Qt::Key_Delete, Qt::ShiftModifier);
        QTRY_VERIFY(!QFile::exists(doomed));
        verifyPermanentDeleteConfirmation(question_text, QStringLiteral("doomed.txt"));
        QTRY_COMPARE(panel.statusCenterModel()->inProgressCount(), 0);
        QTRY_VERIFY(panel.statusCenterModel()->hasAnyItem());
        const auto* card = panel.statusCenterModel()->items().first();
        QCOMPARE(card->kind(), sak::FileExplorerStatusItemKind::Successful);
        // The prefix probe drops the second field entirely, so `Deleted 1 item from ""` -- the
        // exact empty-m_source failure mode -- passes.
        QCOMPARE(card->header(),
                 QStringLiteral("Deleted 1 item from \"%1\"").arg(QDir(dir.path()).dirName()));
    }

    void statusCenterVisibilitySettingTogglesButton() {
        sak::FileManagementExplorerPanel panel;
        panel.resize(1100, 700);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        auto* button = child<QPushButton>(&panel, "fileExplorerStatusCenterButton");
        QVERIFY(button);
        QVERIFY(button->isVisible());

        // Files StatusCenterVisibility = DuringOngoingFileOperations: the
        // settings dialog persists it and the idle button hides; any card
        // brings it back.
        QTimer::singleShot(0, [&panel]() {
            auto* dialog = panel.findChild<QDialog*>(QStringLiteral("fileExplorerSettingsDialog"));
            QVERIFY(dialog);
            auto* combo =
                dialog->findChild<QComboBox*>(QStringLiteral("fileExplorerSettingsStatusCenter"));
            QVERIFY(combo);
            QCOMPARE(combo->currentIndex(), 0);
            combo->setCurrentIndex(1);
            dialog->accept();
        });
        QTest::keyClick(&panel, Qt::Key_Comma, Qt::ControlModifier);
        QApplication::processEvents();
        QTRY_VERIFY(!button->isVisible());

        sak::FileExplorerStatusCardRequest request;
        request.result = sak::FileExplorerReturnResult::Success;
        request.operation = sak::FileExplorerOperationType::Copy;
        request.destination = {QStringLiteral("C:/exports/Bundle")};
        request.items_count = 1;
        panel.statusCenterModel()->addItem(request);
        QTRY_VERIFY(button->isVisible());
    }

    // CODEX_REVIEW_2 file_management_explorer_panel.cpp:3800 -- redo of a
    // create must never rewrite an empty file over data (or a folder) the user
    // placed at the historical path since.
    void redoCreateActionRefusesToClobberOccupiedPaths() {
        using sak::FileExplorerOccupant;
        using sak::FileExplorerRedoCreateAction;

        // Vacant paths recreate; an unauthoritative listing fails closed.
        QCOMPARE(sak::fileExplorerRedoCreateAction(FileExplorerOccupant::Vacant, false, false),
                 FileExplorerRedoCreateAction::Create);
        QCOMPARE(sak::fileExplorerRedoCreateAction(FileExplorerOccupant::Vacant, true, false),
                 FileExplorerRedoCreateAction::Create);
        QCOMPARE(sak::fileExplorerRedoCreateAction(FileExplorerOccupant::Unknown, false, false),
                 FileExplorerRedoCreateAction::Block);

        // A file create finds a same-named file: only an empty one is the item
        // it produced; a populated file would be clobbered, so block it.
        QCOMPARE(sak::fileExplorerRedoCreateAction(FileExplorerOccupant::File, false, true),
                 FileExplorerRedoCreateAction::SkipIdentical);
        QCOMPARE(sak::fileExplorerRedoCreateAction(FileExplorerOccupant::File, false, false),
                 FileExplorerRedoCreateAction::Block);

        // Kind swaps never recreate over the other kind.
        QCOMPARE(sak::fileExplorerRedoCreateAction(FileExplorerOccupant::Directory, false, false),
                 FileExplorerRedoCreateAction::Block);
        QCOMPARE(sak::fileExplorerRedoCreateAction(FileExplorerOccupant::File, true, false),
                 FileExplorerRedoCreateAction::Block);

        // A directory create is idempotent when a directory already exists.
        QCOMPARE(sak::fileExplorerRedoCreateAction(FileExplorerOccupant::Directory, true, false),
                 FileExplorerRedoCreateAction::SkipIdentical);
    }

    // CODEX_REVIEW_2 file_management_explorer_panel.cpp:3925 -- undo-delete
    // must re-verify identity (kind + size/child-count), not just kind, before
    // recycling or (on raw targets) permanently deleting.
    void historyDeleteVerdictRefusesMismatchedIdentity() {
        using sak::FileExplorerHistoryDeleteVerdict;
        using sak::FileExplorerOccupant;

        // Vacant needs nothing; an unauthoritative listing fails closed.
        QCOMPARE(sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::Vacant, false, -1, 0),
                 FileExplorerHistoryDeleteVerdict::Skip);
        QCOMPARE(sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::Unknown, false, 0, 0),
                 FileExplorerHistoryDeleteVerdict::Block);

        // Identity holds: a file whose size still matches the captured value
        // (0 for a created empty file, N for a copy) may be deleted.
        QCOMPARE(sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::File, false, 0, 0),
                 FileExplorerHistoryDeleteVerdict::Delete);
        QCOMPARE(sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::File, false, 42, 42),
                 FileExplorerHistoryDeleteVerdict::Delete);

        // A different size, an unmeasurable entry, or a missing identity
        // source all block so an unrelated same-named entry is never deleted.
        QCOMPARE(sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::File, false, 99, 0),
                 FileExplorerHistoryDeleteVerdict::Block);
        QCOMPARE(sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::File, false, -1, 0),
                 FileExplorerHistoryDeleteVerdict::Block);
        QCOMPARE(sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::File, false, 42, -1),
                 FileExplorerHistoryDeleteVerdict::Block);

        // Kind mismatch (a folder now sits where a file was) blocks; matching
        // empty directories delete; non-empty ones block.
        QCOMPARE(
            sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::Directory, false, 0, 0),
            FileExplorerHistoryDeleteVerdict::Block);
        QCOMPARE(sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::Directory, true, 0, 0),
                 FileExplorerHistoryDeleteVerdict::Delete);
        QCOMPARE(sak::fileExplorerHistoryDeleteVerdict(FileExplorerOccupant::Directory, true, 3, 0),
                 FileExplorerHistoryDeleteVerdict::Block);
    }

    // The properties size walk runs on a QtConcurrent worker whose future ignores
    // QFuture::cancel(); cancellation is cooperative via a shared flag threaded
    // through the directory lister. A set flag must stop the walk cold so the
    // dialog's destructor waitForFinished() returns instead of freezing the GUI.
    void propertiesSizeWalkStopsWhenCancelFlagIsSet() {
        int calls = 0;
        sak::DirectoryLister base = [&calls](const QString& path, int) {
            ++calls;
            sak::FileManagementListResult listing;
            listing.ok = true;
            sak::FileManagementEntry file;
            file.regular_file = true;
            file.size_bytes = 100;
            file.path = path + QStringLiteral("/f");
            listing.entries.append(file);
            return listing;
        };

        auto flag = std::make_shared<std::atomic_bool>(false);
        const sak::DirectoryLister lister = sak::makeCancelableLister(base, flag);

        const sak::TreeSizeResult counted = sak::treeSize(lister, QStringLiteral("/root"), 3, 100);
        QVERIFY(counted.complete);
        QCOMPARE(counted.bytes, quint64(100));
        QVERIFY(calls > 0);

        calls = 0;
        flag->store(true);
        const sak::TreeSizeResult cancelled =
            sak::treeSize(lister, QStringLiteral("/root"), 3, 100);
        // Canceled: base lister never runs, nothing is counted, and the total is
        // flagged incomplete so it can only ever be shown as a lower bound.
        QCOMPARE(calls, 0);
        QCOMPARE(cancelled.bytes, quint64(0));
        QVERIFY(!cancelled.complete);
    }
};

// A file over 512 MB read "(read failed)" beside every digest: the reader it used for a file on
// this PC refuses more than it may hand over at once. Such a file is read in pieces, to its end.
void FileManagementExplorerPanelTests::aLargeFileIsHashedWhole() {
    constexpr qint64 kOverTheOldLimit = (512LL * 1024 * 1024) + 1;
    constexpr int kHashTimeoutMs = 120'000;
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("large.bin"));
    QFile large(path);
    QVERIFY(large.open(QIODevice::ReadWrite));
    QVERIFY(large.resize(kOverTheOldLimit));
    QVERIFY(large.seek(kOverTheOldLimit - 1));
    QCOMPARE(large.write("x", 1), 1);
    large.close();
    QCryptographicHash expected(QCryptographicHash::Sha256);
    QVERIFY(large.open(QIODevice::ReadOnly));
    QVERIFY(expected.addData(&large));
    large.close();

    sak::FileManagementEntry entry;
    entry.name = QStringLiteral("large.bin");
    entry.path = path;
    entry.regular_file = true;
    entry.size_bytes = kOverTheOldLimit;
    sak::FileExplorerPropertiesDialog dialog(localTarget(dir.path(),
                                                         QStringLiteral("Properties target")),
                                             QVector<sak::FileManagementEntry>{entry});
    auto* tabs = dialog.findChild<QTabWidget*>(QStringLiteral("fileExplorerPropertiesTabs"));
    QVERIFY(tabs != nullptr);
    tabs->setCurrentIndex(1);
    auto* digest = dialog.findChild<QLabel*>(QStringLiteral("fileExplorerPropertiesHash-SHA-256"));
    QVERIFY(digest != nullptr);
    QTRY_COMPARE_WITH_TIMEOUT(digest->text(),
                              QString::fromLatin1(expected.result().toHex()),
                              kHashTimeoutMs);
}

// The sidebar's settings button had the three dots of a "more" menu. It has a glyph of its own.
void FileManagementExplorerPanelTests::theSidebarsSettingsButtonHasItsOwnGlyph() {
    sak::FileManagementExplorerPanel panel;
    const auto* button =
        panel.findChild<QPushButton*>(QStringLiteral("fileExplorerSettingsButton"));
    QVERIFY(button != nullptr);
    constexpr int kSide = 20;
    const auto drawn = [](const QIcon& icon) {
        return icon.pixmap(kSide, kSide).toImage().convertToFormat(QImage::Format_ARGB32);
    };
    const QImage shown = drawn(button->icon());
    QVERIFY(!shown.isNull());
    QCOMPARE(shown, drawn(sak::FileExplorerIconRegistry::iconForKey(QStringLiteral("settings"))));
    QVERIFY(shown != drawn(sak::FileExplorerIconRegistry::iconForKey(QStringLiteral("more"))));
}

// The Properties dialog's destructor joined its size and hash calculations on the GUI thread
// without bound. Their tasks hold only copies and a shared cancel flag, so closing no longer waits.
void FileManagementExplorerPanelTests::propertiesCloseDoesNotWaitForItsCalculation() {
    constexpr qint64 kSafetyMs = 60'000;
    constexpr int kSettleTimeoutMs = 10'000;
    auto may_return = std::make_shared<std::atomic<bool>>(false);
    auto entered = std::make_shared<std::atomic<bool>>(false);
    auto returned = std::make_shared<std::atomic<bool>>(false);
    sak::FileManagementEntry folder;
    folder.name = QStringLiteral("folder");
    folder.path = deterministicLocalRoot().path();
    folder.directory = true;
    auto dialog = std::make_unique<sak::FileExplorerPropertiesDialog>(
        localTarget(deterministicLocalRoot().path(), QStringLiteral("Properties target")),
        QVector<sak::FileManagementEntry>{folder});
    // Stands for a size walk stuck in one slow folder, where it cannot see its cancel flag.
    dialog->m_size_watcher.setFuture(QtConcurrent::run([may_return, entered, returned]() {
        entered->store(true);
        QElapsedTimer safety;
        safety.start();
        while (!may_return->load() && safety.elapsed() < kSafetyMs) {
            QThread::msleep(5);
        }
        returned->store(true);
        return sak::TreeSizeResult{};
    }));
    QTRY_VERIFY_WITH_TIMEOUT(entered->load(), kSettleTimeoutMs);
    dialog.reset();
    QVERIFY2(!returned->load(), "closing Properties waited for its calculation");
    may_return->store(true);
    QThreadPool::globalInstance()->waitForDone(kSettleTimeoutMs);
}

QTEST_MAIN(FileManagementExplorerPanelTests)
#include "test_file_management_explorer_panel.moc"
