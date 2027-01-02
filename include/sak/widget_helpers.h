// Copyright (c) 2025-2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file widget_helpers.h
/// @brief Shared UI helper functions for panel headers, accessibility,
///        status coloring, and table widget styling.

#pragma once

#include "sak/format_utils.h"
#include "sak/layout_constants.h"
#include "sak/rich_text_safety.h"

#include "style_constants.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QDate>
#include <QEvent>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QIconEngine>
#include <QImage>
#include <QLabel>
#include <QLayout>
#include <QList>
#include <QMargins>
#include <QPainter>
#include <QPixmap>
#include <QPoint>
#include <QPushButton>
#include <QRect>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QSplitter>
#include <QString>
#include <QStyledItemDelegate>
#include <QTableView>
#include <QTableWidgetItem>
#include <QVBoxLayout>
#include <QWidget>
#include <QWizard>
#include <QWizardPage>

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace sak {

/// @brief A table cell that sorts by the number it carries, not by its text. A plain item sorts
///        on the displayed string, so "9.0 KB" sorted above "10.0 MB".
class NumericSortTableItem : public QTableWidgetItem {
public:
    static constexpr int kSortRole = Qt::UserRole + 64;

    NumericSortTableItem(const QString& text, qlonglong value) : QTableWidgetItem(text) {
        setData(kSortRole, value);
    }

    [[nodiscard]] bool operator<(const QTableWidgetItem& other) const override {
        return data(kSortRole).toLongLong() < other.data(kSortRole).toLongLong();
    }
};

/// @brief A group box's own layout takes no margins: the theme pads a group box (UI standard
///        section 2). Margins of its own set a group's contents lower and further in than those of
///        the group beside it.
inline void useGroupBoxPadding(QLayout* layout) {
    layout->setContentsMargins(QMargins());
}

/// @brief Widens every column of @p table that is narrower than its header label to the label's
///        width: fixed widths cut "Response Time" and "Enabled" to fragments.
inline void fitHeaderLabels(QTableView* table) {
    table->ensurePolished();  // the theme's header font, not the default one, sets the width
    QHeaderView* header = table->horizontalHeader();
    for (int section = 0; section < header->count(); ++section) {
        if (header->isSectionHidden(section) ||
            header->sectionResizeMode(section) == QHeaderView::Stretch) {
            continue;
        }
        const int needed = header->sectionSizeHint(section);
        if (header->sectionSize(section) < needed) {
            header->resizeSection(section, needed);
        }
    }
}

/// @brief @p label as much of it as fits in @p width, or nothing when too little would show to
///        read. A disk bar's segment a few pixels wide drew ": ." from "*: 16.0 MB" (review 2,
///        F32); a segment that narrow says what it is in its tooltip and the table, not in glyphs.
inline QString labelThatFits(const QFontMetrics& metrics, const QString& label, int width) {
    if (metrics.horizontalAdvance(label) <= width) {
        return label;
    }
    // Two characters and an ellipsis ("E:...") read as noise, not as a name.
    constexpr qsizetype kFewestCharsShown = 3;
    const QString elided = metrics.elidedText(label, Qt::ElideRight, width);
    return elided.size() > kFewestCharsShown ? elided : QString();
}

/// @brief Where a bar's label of @p text_width goes so that no mark crosses it: centered on the
/// whole
///        @p track when it clears every mark in @p mark_xs by @p clearance, else the widest stretch
///        of the track between its ends and the marks. Create Partition's size handle sat in the
///        middle of "New 1.00 GB | Remaining 1.98 GB" and split it (review 2).
inline QRect labelRectClearOfMarks(const QRect& track,
                                   int text_width,
                                   QList<int> mark_xs,
                                   int clearance) {
    const int text_left = track.center().x() - (text_width / 2);
    const int text_right = text_left + text_width;
    const bool crossed = std::ranges::any_of(mark_xs, [&](int x) {
        return x + clearance >= text_left && x - clearance <= text_right;
    });
    if (!crossed) {
        return track;
    }
    std::ranges::sort(mark_xs);
    QRect widest;
    int from = track.left();
    mark_xs.append(track.right() + 1 + clearance);
    for (const int x : mark_xs) {
        const QRect gap(from, track.top(), (x - clearance) - from, track.height());
        if (gap.width() > widest.width()) {
            widest = gap;
        }
        from = std::max(from, x + clearance + 1);
    }
    return widest;
}

/// @brief Gives @p labels one width, the widest one's, so the fields after them in their rows
///        start at one left edge. For forms built row by row rather than with a QFormLayout.
inline void alignLabelColumn(std::initializer_list<QLabel*> labels) {
    int width = 0;
    for (QLabel* label : labels) {
        width = std::max(width, label->sizeHint().width());
    }
    for (QLabel* label : labels) {
        label->setMinimumWidth(width);
    }
}

/// @brief A one-color glyph icon (the black icons8 glyphs) in the theme's body text color: drawn
///        as shipped they were black on the dark surfaces, 1.2:1.
inline QIcon themedGlyphIcon(const QString& path) {
    const QIcon source(path);
    if (!ui::usingDarkUiTheme()) {
        return source;
    }
    constexpr int kGlyphSizes[] = {16, 20, 24, 32, 48};
    QIcon tinted;
    for (const int size : kGlyphSizes) {
        QPixmap pixmap = source.pixmap(size, size);
        QPainter painter(&pixmap);
        painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
        painter.fillRect(pixmap.rect(), ui::themedColor(ui::kColorTextBody));
        painter.end();
        tinted.addPixmap(pixmap);
    }
    return tinted;
}

/// A button's glyph leaves out only what is drawn white (Run Details' "i"): a pale fill is part of
/// the drawing, and leaving out Rename Chat's pale blue field (#c2e8ff) left only its text
/// cursor, an "!". The palest fill a button icon uses is Send's #e1ebf2.
inline constexpr int kButtonGlyphNearWhite = 240;

/// The ratio ButtonIconEngine asks its drawing for: the size it is handed is already in device
/// pixels, so the drawing comes at exactly that many, with no ratio of its own on top.
inline constexpr qreal kButtonIconSourceDevicePixelRatio = 1.0;

/// The ratio ThemedIconEngine::pixmap asks the theme's drawing for, for the same reason: the size
/// it is handed is already in device pixels.
inline constexpr qreal kThemedIconSourceDevicePixelRatio = 1.0;

/// @brief @p drawn as a one-color glyph in @p color: every part of it in that color, except the
///        parts at least @p near_white in every channel, which are left out, so a white page or
///        question mark shows as a hole. A plain silhouette made Help's and About's tab icons
///        blank discs.
inline QPixmap toneGlyphPixmap(const QPixmap& drawn, QColor color, int near_white) {
    QImage image = drawn.toImage().convertToFormat(QImage::Format_ARGB32);
    const QRgb left_out = QColor(Qt::transparent).rgba();
    for (int y = 0; y < image.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            const QRgb pixel = line[x];
            const bool white = std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)}) >= near_white;
            color.setAlpha(qAlpha(pixel));
            line[x] = white ? left_out : color.rgba();
        }
    }
    QPixmap glyph = QPixmap::fromImage(image);
    glyph.setDevicePixelRatio(drawn.devicePixelRatio());
    return glyph;
}

/// @brief A button icon drawn as its button's label is: a one-color glyph (toneGlyphPixmap) in
///        the label's color, white on the toned buttons that carry these icons, and in the
///        color a disabled button's label takes (the muted text color) while disabled. Qt
///        grayed each drawing its own way, so on the AI page a disabled black glyph vanished on
///        dark (1.06:1) while a white and blue drawing stayed bright there (review 3, X2); and
///        enabled, three secondary buttons showed a blue paperclip, a white book and a black bin
///        beside their white labels (review 4, Y4). The colors are read as the icon is drawn, so
///        a change of theme takes effect at once.
class ButtonIconEngine final : public QIconEngine {
public:
    explicit ButtonIconEngine(QString path) : m_path(std::move(path)), m_source(m_path) {}

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        // What is white is decided on the drawing, not on its anti-aliased button-size pixels:
        // at 20 px Run Details' white "i" is nowhere a whole pixel wide, so read at that size it
        // is no whiter than a pale fill. Toned at four times the size, then scaled down.
        constexpr int kOversample = 4;
        // @p size is already in device pixels. The overload without a ratio applies the
        // application's ratio again: at 150 % Partition Manager's 30 px ribbon icon (45 device
        // px) came back 68 px, which Qt then shrank to fit.
        const QPixmap drawn = m_source.pixmap(
            size * kOversample, kButtonIconSourceDevicePixelRatio, QIcon::Normal, state);
        const QColor color = mode == QIcon::Disabled
                                 ? ui::themedColor(ui::kColorTextMuted)
                                 : QColor(QString::fromLatin1(ui::kColorButtonTextOnTone));
        // As many device pixels as the drawing would have had at the size asked for.
        QPixmap glyph =
            toneGlyphPixmap(drawn, color, kButtonGlyphNearWhite)
                .scaled(drawn.size() / kOversample, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        glyph.setDevicePixelRatio(drawn.devicePixelRatio());
        return glyph;
    }

    void paint(QPainter* painter,
               const QRect& rect,
               QIcon::Mode mode,
               QIcon::State state) override {
        const qreal ratio = painter->device() != nullptr ? painter->device()->devicePixelRatioF()
                                                         : 1.0;
        const QSize device_size(qRound(rect.width() * ratio), qRound(rect.height() * ratio));
        painter->drawPixmap(rect, pixmap(device_size, mode, state));
    }

    [[nodiscard]] QIconEngine* clone() const override { return new ButtonIconEngine(m_path); }

private:
    QString m_path;
    QIcon m_source;
};

/// @brief The icon a button shows, through ButtonIconEngine.
inline QIcon buttonIcon(const QString& path) {
    return QIcon(new ButtonIconEngine(path));
}

/// @brief A label that shortens its text with an ellipsis when it is given less room than the text
///        needs, and keeps the whole text in its tooltip. A plain QLabel squeezed by the status bar
///        cut the AI status mid-word ("Context: pe", review 3, S22).
class ElidingLabel final : public QLabel {
public:
    using QLabel::QLabel;

    void setFullText(const QString& text) {
        m_full = text;
        setToolTip(ui::asLiteralRichText(text));
        updateGeometry();
        elide();
    }

    [[nodiscard]] QString fullText() const { return m_full; }

    /// Where the ellipsis goes: at the end (the default), or in the middle, which keeps a
    /// message's last words, often the file or folder it names.
    void setElideMode(Qt::TextElideMode mode) {
        m_mode = mode;
        elide();
    }

    [[nodiscard]] QSize sizeHint() const override {
        const QSize hint = QLabel::sizeHint();
        const QMargins margins = contentsMargins();
        return {fontMetrics().horizontalAdvance(m_full) + margins.left() + margins.right(),
                hint.height()};
    }

    [[nodiscard]] QSize minimumSizeHint() const override {
        // Room for a few characters and the ellipsis; the status bar gives it what is left.
        constexpr int kFewestCharacters = 8;
        return {fontMetrics().averageCharWidth() * kFewestCharacters,
                QLabel::minimumSizeHint().height()};
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QLabel::resizeEvent(event);
        elide();
    }

private:
    void elide() {
        const int room = contentsRect().width();
        setText(fontMetrics().horizontalAdvance(m_full) <= room
                    ? m_full
                    : fontMetrics().elidedText(m_full, m_mode, room));
    }

    QString m_full;
    Qt::TextElideMode m_mode{Qt::ElideRight};
};

/// @brief The dark-theme drawing of @p path ("panel_email-dark.svg" beside "panel_email.svg") when
///        there is one, else @p path.
inline QString darkIconPath(const QString& path) {
    const QString suffix = QStringLiteral(".svg");
    if (!path.endsWith(suffix)) {
        return path;
    }
    QString dark = path;
    dark.insert(dark.size() - suffix.size(), QStringLiteral("-dark"));
    return QFileInfo::exists(dark) ? dark : path;
}

/// @brief @p path, or its dark-theme drawing while the dark theme shows and the drawing exists.
///        Artwork drawn for a light surface loses its lines on a dark one: the Linux card's black
///        penguin, the File Management tab's gray lines at 1.41:1 (UI review DN4, DN5).
inline QString themedIconPath(const QString& path) {
    return ui::usingDarkUiTheme() ? darkIconPath(path) : path;
}

/// @brief An icon in the theme's drawing of @p path (themedIconPath), chosen each time it is drawn,
///        so it follows a change of theme. Partition Manager's table, action list, menus and disk
///        map built QIcon(path) and showed the light disk drawing on the dark theme, at 1.3-2.1:1
///        (review 5, RG7).
class ThemedIconEngine final : public QIconEngine {
public:
    explicit ThemedIconEngine(QString path)
        : m_path(std::move(path)), m_light(m_path), m_dark(darkIconPath(m_path)) {}

    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        // @p size is already in device pixels. The overload without a ratio applies the
        // application's ratio again: at 150 % a 30 px icon asked for here (45 device px) came
        // back 68 px. Qt's own drawing goes through scaledPixmap, so only a direct caller saw it.
        return current().pixmap(size, kThemedIconSourceDevicePixelRatio, mode, state);
    }

    QPixmap scaledPixmap(const QSize& size,
                         QIcon::Mode mode,
                         QIcon::State state,
                         qreal scale) override {
        return current().pixmap(size, scale, mode, state);
    }

    QSize actualSize(const QSize& size, QIcon::Mode mode, QIcon::State state) override {
        return current().actualSize(size, mode, state);
    }

    void paint(QPainter* painter,
               const QRect& rect,
               QIcon::Mode mode,
               QIcon::State state) override {
        current().paint(painter, rect, Qt::AlignCenter, mode, state);
    }

    [[nodiscard]] QIconEngine* clone() const override { return new ThemedIconEngine(m_path); }

private:
    [[nodiscard]] const QIcon& current() const { return ui::usingDarkUiTheme() ? m_dark : m_light; }

    QString m_path;
    QIcon m_light;
    QIcon m_dark;
};

/// @brief @p path as an icon that follows the theme (ThemedIconEngine).
inline QIcon themedIcon(const QString& path) {
    return QIcon(new ThemedIconEngine(path));
}

/// @brief @p path as a tab icon: the theme's drawing of it, the same whether its tab is selected
///        (QIcon::On) or not. A white silhouette on the selected tab lost every line inside the
///        drawing (the owner, 2026-11-10), so the selected tab is filled with what the drawings
///        read on instead (themeTabAndButtonStyles).
inline QIcon tabIcon(const QString& path, int size) {
    QIcon icon;
    const QIcon drawn(themedIconPath(path));
    constexpr int kTabIconScales[] = {1, 2};  // normal and high-DPI pixmaps
    for (const int scale : kTabIconScales) {
        const int side = size * scale;
        const QPixmap pixmap = drawn.pixmap(side, side);
        icon.addPixmap(pixmap, QIcon::Normal, QIcon::Off);
        icon.addPixmap(pixmap, QIcon::Normal, QIcon::On);
    }
    return icon;
}

/// @brief Keeps a label's icon pixmap in the theme's drawing when the theme changes while the
///        label is up.
class ThemedIconLabelRefresher final : public QObject {
public:
    ThemedIconLabelRefresher(QLabel* label, QString path, int size)
        : QObject(label), m_label(label), m_path(std::move(path)), m_size(size) {
        label->installEventFilter(this);
        refresh();
    }

    void refresh() const {
        m_label->setPixmap(QIcon(themedIconPath(m_path)).pixmap(m_size, m_size));
    }

    /// Shows @p path from now on, in the theme's drawing.
    void setPath(QString path) {
        m_path = std::move(path);
        refresh();
    }

    /// The drawing shown, as given (before the theme picks its variant).
    [[nodiscard]] const QString& path() const { return m_path; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == m_label && event->type() == QEvent::PaletteChange) {
            refresh();
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QLabel* m_label;
    QString m_path;
    int m_size;
};

/// @brief Keeps the back arrow Qt makes for the Aero wizard frame hidden. Qt creates it with every
///        wizard; under ModernStyle it still came up, grayed, in the top-left corner of the page,
///        over the first letter of the title. A wizard here goes back with its own Back button.
class AeroBackArrowHider final : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            if (auto* arrow = qobject_cast<QWidget*>(watched)) {
                // Queued: hiding a widget inside its own Show event leaves Qt's state half set.
                QMetaObject::invokeMethod(arrow, &QWidget::hide, Qt::QueuedConnection);
            }
        }
        return QObject::eventFilter(watched, event);
    }
};

/// @brief The Aero frame's back arrow (Qt's private QVistaBackButton), or null.
///        That class has no Q_OBJECT of its own, so its meta-object is QAbstractButton's and asking
///        whether it inherits "QVistaBackButton" is always false: the first hider matched nothing.
///        It is the one button QWizard parents to itself; every wizard button and a side widget
///        live in the wizard's inner frame.
inline QAbstractButton* aeroBackArrowOf(QWizard* wizard) {
    for (QObject* child : wizard->children()) {
        auto* button = qobject_cast<QAbstractButton*>(child);
        if (button != nullptr && button->metaObject() == &QAbstractButton::staticMetaObject) {
            return button;
        }
    }
    return nullptr;
}

/// @brief Gives every page of a wizard the inset the user sees in a dialog: 16 px (the large
///        margin) from the wizard's inner frame to the page's content on the left and the right,
///        and from the header's bottom edge (the frame's top when no header shows) down to it
///        (coordinator ruling, 2026-11-23). QWizard first insets a page by margins of its own,
///        which come from the style and the screen's scale, so any fixed page layout margin put
///        the content at 16 for one style and scale only. The page's layout margin
///        is what is left of 16 after QWizard's inset, measured where the page sits, each time it
///        is shown, moved or resized. Each fit first runs the wizard's own layouts, so it reads
///        where the header and the page are now, and then runs the page's, so the content is
///        placed before the page is first painted: no visible jump.
class WizardPageInset final : public QObject {
public:
    explicit WizardPageInset(QWizard* wizard) : QObject(wizard), m_wizard(wizard) {}

    /// @brief Fits @p page now and again whenever it or its page area moves or resizes.
    void watch(QWizardPage* page) {
        QWidget* area = pageAreaOf(page);
        if (area == nullptr) {
            return;
        }
        page->installEventFilter(this);
        area->installEventFilter(this);
        fit(page);
    }

    /// @brief The child of @p ancestor that holds @p widget, or nullptr when it is not inside.
    static QWidget* childHolding(const QWidget* ancestor, QWidget* widget) {
        QWidget* child = widget;
        while (child != nullptr && child->parentWidget() != ancestor) {
            child = child->parentWidget();
        }
        return child;
    }

    /// @brief Where the band above @p area ends in @p frame: the lowest bottom edge of a child of
    ///        @p frame that is not hidden and lies wholly above @p area (the wizard's header), or
    ///        0. Not hidden rather than visible: a page is fitted in its Show event, before QWizard
    ///        has shown the header beside it, and a header taken as missing then left the page's
    ///        content 4 px under it (b13, both wizards).
    static int headerBottom(const QWidget* frame, const QWidget* area) {
        int bottom = 0;
        for (const QObject* object : frame->children()) {
            const auto* child = qobject_cast<const QWidget*>(object);
            if (child == nullptr || child == area || child->isHidden()) {
                continue;
            }
            const int child_bottom = child->y() + child->height();
            if (child_bottom <= area->y()) {
                bottom = std::max(bottom, child_bottom);
            }
        }
        return bottom;
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        const QEvent::Type type = event->type();
        if (type == QEvent::Show || type == QEvent::Move || type == QEvent::Resize) {
            auto* page = qobject_cast<QWizardPage*>(watched);
            fit(page != nullptr ? page : m_wizard->currentPage());
        }
        return QObject::eventFilter(watched, event);
    }

private:
    /// The wizard's inner frame (its child that holds the header, the pages and the buttons).
    QWidget* innerFrameOf(QWidget* page) const { return childHolding(m_wizard, page); }

    /// The inner frame's child that holds @p page (QWizard's page area), or nullptr.
    QWidget* pageAreaOf(QWizardPage* page) const {
        const QWidget* frame = page != nullptr ? innerFrameOf(page) : nullptr;
        return frame != nullptr ? childHolding(frame, page) : nullptr;
    }

    /// Runs @p widget's layout now, if it has one, so its children stand where they are to be.
    static void settle(const QWidget* widget) {
        if (widget != nullptr && widget->layout() != nullptr) {
            widget->layout()->activate();
        }
    }

    /// The box layout in @p layout (or nested in it) that holds @p button, or nullptr.
    static QBoxLayout* rowHolding(QLayout* layout, const QWidget* button) {
        if (layout == nullptr || button == nullptr) {
            return nullptr;
        }
        auto* row = qobject_cast<QBoxLayout*>(layout);
        if (row != nullptr && row->indexOf(button) >= 0) {
            return row;
        }
        for (int index = 0; index < layout->count(); ++index) {
            if (QBoxLayout* inner = rowHolding(layout->itemAt(index)->layout(), button)) {
                return inner;
            }
        }
        return nullptr;
    }

    /// The button row stands 16 px in from the frame's sides and bottom, as a dialog's buttons do,
    /// and 12 below the line above it (UI standard sections 2 and 18); QWizard gave it the style's
    /// 11 on every side, and gives it again whenever it rebuilds its layout, so each fit sets it.
    void fitButtonRow(const QWidget* frame) const {
        QBoxLayout* row = rowHolding(frame->layout(), m_wizard->button(QWizard::CancelButton));
        if (row != nullptr) {
            row->setContentsMargins(
                ui::kMarginLarge, ui::kMarginMedium, ui::kMarginLarge, ui::kMarginLarge);
        }
    }

    void fit(QWizardPage* page) {
        const QWidget* area = pageAreaOf(page);
        QLayout* layout = page != nullptr ? page->layout() : nullptr;
        if (area == nullptr || layout == nullptr || m_fitting) {
            return;
        }
        // Running the layouts moves and resizes the page, whose events come back here.
        m_fitting = true;
        const QWidget* frame = innerFrameOf(page);
        fitButtonRow(frame);
        settle(frame);
        settle(area);
        const QRect inner = page->contentsRect();
        const QPoint at = page->mapTo(frame, inner.topLeft());
        const int left_inset = at.x();
        const int right_inset = frame->width() - (at.x() + inner.width());
        const int top_inset = at.y() - headerBottom(frame, area);
        const int left = std::max(0, ui::kMarginLarge - left_inset);
        const int right = std::max(0, ui::kMarginLarge - right_inset);
        const int top = std::max(0, ui::kMarginLarge - top_inset);
        // QWizard pads the page area by one margin above and below, so the bottom takes the top's.
        layout->setContentsMargins(left, top, right, top);
        layout->activate();
        m_fitting = false;
    }

    QWizard* m_wizard = nullptr;
    bool m_fitting = false;
};

/// @brief One look for every wizard, in both themes. Left to the platform, a wizard took Windows'
///        Aero frame in light and fell back to the classic one, with "< Back" and "Next >", in
///        dark; the backup and restore wizards chose ModernStyle, so the Partition Manager wizards
///        looked different from them in light and from themselves in dark.
///        In light, Qt starts a wizard in AeroStyle and marks the Aero back arrow to be shown
///        before this runs; changing the style before the window exists does not take that back,
///        so the arrow came up at the page's top-left over the title (testpc1, 2026-11-06).
inline void useAppWizardStyle(QWizard* wizard) {
    wizard->setWizardStyle(QWizard::ModernStyle);
    if (QAbstractButton* arrow = aeroBackArrowOf(wizard)) {
        arrow->hide();
        arrow->installEventFilter(new AeroBackArrowHider(arrow));
    }
    // One tone per role, as in every dialog (UI review F27): Next and Finish go on with the work
    // and are primary; Back and Cancel only go back or leave.
    for (const QWizard::WizardButton which : {QWizard::BackButton, QWizard::CancelButton}) {
        wizard->button(which)->setStyleSheet(ui::kSecondaryButtonStyle);
    }
    // Plain words, no "<" or ">" drawn as arrows (owner, 2026-11-19): Qt's own labels are "< Back"
    // and "Next >" in some styles. The mnemonics stay, as Qt has them, for Alt+B, Alt+N, Alt+F.
    wizard->setButtonText(QWizard::BackButton, QObject::tr("&Back"));
    wizard->setButtonText(QWizard::NextButton, QObject::tr("&Next"));
    wizard->setButtonText(QWizard::FinishButton, QObject::tr("&Finish"));
    wizard->setButtonText(QWizard::CancelButton, QObject::tr("Cancel"));
    // The visible page inset, 16 px in every style and at every scale (WizardPageInset).
    auto* inset = new WizardPageInset(wizard);
    QObject::connect(wizard, &QWizard::currentIdChanged, inset, [wizard, inset](int /*id*/) {
        inset->watch(wizard->currentPage());
    });
}

/// @brief An item delegate that puts a cell widget in its whole cell. Qt places a cell widget in
///        the item's text area, which the theme's 6 px item padding shrinks on every side, so an
///        editor lost 12 px of a row sized for it and its text was cut through the middle.
class WholeCellWidgetDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void updateEditorGeometry(QWidget* editor,
                              const QStyleOptionViewItem& option,
                              const QModelIndex& /*index*/) const override {
        editor->setGeometry(option.rect);
    }
};

/// @brief Gives @p view's cell widgets (setCellWidget, setItemWidget) their whole cells, and a
///        table's rows the height its cell widgets ask for.
inline void placeCellWidgetsInWholeCells(QAbstractItemView* view) {
    view->setItemDelegate(new WholeCellWidgetDelegate(view));
    if (auto* table = qobject_cast<QTableView*>(view)) {
        // A row of the header's default height was a pixel or two shorter than a themed combo box
        // in Segoe UI, and the combo cut its descenders ("Morgan", "Merge": review 3, N2).
        table->verticalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    }
}

/// @brief Every column of @p header as wide as its contents but @p stretch_column, which takes
///        the room left. Columns of equal shares cut names and paths while a neighbor had slack:
///        the restore's "Microsoft.Windows.SecureAssessmen..." beside a half-empty package column,
///        "VS Code Extensi..." beside the size (review 4, Y8); and a check-box column was 177 px
///        wide with its box at the left under a centered header (Y16).
///        Every column stays resizable by its user (owner, 2026-11-19), and the default no longer
///        squeezes the name column: ResizeToContents on Version and Publisher took the whole width
///        before the Stretch name column got any, so the backup wizard's application list showed
///        "App", no names and blank group rows. See ReadableColumns.
/// The object name ReadableColumns carries on its header: it has no Q_OBJECT (a header-only class
/// AUTOMOC does not see), so findChild<ReadableColumns*> cannot find it; hasReadableColumns can.
inline constexpr auto kReadableColumnsObjectName = "sakReadableColumns";

class ReadableColumns final : public QObject {
public:
    ReadableColumns(QHeaderView* header, int primary_column)
        : QObject(header), m_header(header), m_primary(primary_column) {
        setObjectName(QString::fromLatin1(kReadableColumnsObjectName));
        header->setSectionResizeMode(QHeaderView::Interactive);
        header->setStretchLastSection(true);
        auto* view = qobject_cast<QAbstractItemView*>(header->parentWidget());
        if (view != nullptr) {
            // Wider than the view: scroll sideways rather than squeeze a column (owner,
            // 2026-11-19).
            view->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
            view->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
            view->viewport()->installEventFilter(this);
        }
        // Only a divider the user drags (or double-clicks) ends the automatic fit: the stretched
        // last section is resized by Qt on every view resize too.
        header->viewport()->installEventFilter(this);
        connect(header, &QHeaderView::sectionResized, this, [this] {
            m_user_sized = m_user_sized || (m_pressed && !m_fitting);
        });
        if (const QAbstractItemModel* model = header->model()) {
            connect(model, &QAbstractItemModel::rowsInserted, this, &ReadableColumns::scheduleFit);
            connect(model, &QAbstractItemModel::modelReset, this, &ReadableColumns::scheduleFit);
            connect(model, &QAbstractItemModel::layoutChanged, this, &ReadableColumns::scheduleFit);
        }
        scheduleFit();
    }

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (watched == m_header->viewport()) {
            if (event->type() == QEvent::MouseButtonPress ||
                event->type() == QEvent::MouseButtonDblClick) {
                m_pressed = true;
            } else if (event->type() == QEvent::MouseButtonRelease) {
                m_pressed = false;
            }
            return false;
        }
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show) {
            scheduleFit();
        }
        return false;
    }

private:
    void scheduleFit() {
        if (m_user_sized || m_pending) {
            return;
        }
        m_pending = true;
        QMetaObject::invokeMethod(
            this,
            [this] {
                m_pending = false;
                fit();
            },
            Qt::QueuedConnection);
    }

    /// A section's least width: its header text with the padding and sort chevron, and never
    /// under the header's minimum section size, to which Qt raises any narrower section. A
    /// check-box or icon column with no header text came out at that minimum, wider than counted,
    /// so the row ran past the view and a table scrolled sideways (pm5, Advanced Uninstall).
    [[nodiscard]] int headerTextWidth(int section) const {
        constexpr int kSectionPadding = (2 * ui::kCssPaddingLargePx) + ui::kUiIconTiny;
        const QString label = m_header->model()->headerData(section, Qt::Horizontal).toString();
        return std::max(m_header->fontMetrics().horizontalAdvance(label) + kSectionPadding,
                        m_header->minimumSectionSize());
    }

    /// The name column's least width: its header, and its contents up to a third of the view.
    [[nodiscard]] int primaryNeed(const QAbstractItemView* view, int available) const {
        constexpr int kPrimaryShareDivisor = 3;
        return std::max(headerTextWidth(m_primary),
                        std::min(view->sizeHintForColumn(m_primary),
                                 available / kPrimaryShareDivisor));
    }

    /// Sizes every visible column but the name column to its contents, never under its header;
    /// returns their total width.
    int sizeOtherColumns(const QAbstractItemView* view) {
        int others = 0;
        for (int section = 0; section < m_header->count(); ++section) {
            if (section == m_primary || m_header->isSectionHidden(section)) {
                continue;
            }
            const int width = std::max(headerTextWidth(section), view->sizeHintForColumn(section));
            m_header->resizeSection(section, width);
            others += width;
        }
        return others;
    }

    void fit() {
        const auto* view = qobject_cast<const QAbstractItemView*>(m_header->parentWidget());
        if (m_user_sized || view == nullptr || m_header->model() == nullptr) {
            return;
        }
        const int available = view->viewport()->width();
        // Every other column as wide as its contents (a publisher, an address, a path reads whole),
        // and the name column the room left, never under a third of the view (or its contents, when
        // narrower). When that is wider than the view, the view scrolls sideways rather than
        // squeeze a column (owner, 2026-11-19).
        const bool has_primary = m_primary >= 0 && m_primary < m_header->count();
        const int primary_need = has_primary ? primaryNeed(view, available) : 0;
        m_fitting = true;
        const int others = sizeOtherColumns(view);
        if (has_primary) {
            m_header->resizeSection(m_primary, std::max(available - others, primary_need));
        }
        m_fitting = false;
    }

    QHeaderView* m_header;
    int m_primary;
    bool m_fitting{false};
    bool m_pending{false};
    bool m_pressed{false};
    bool m_user_sized{false};
};

/// @brief Gives @p header the app's column policy (ReadableColumns), @p stretch_column the name.
inline void fitColumnsToContents(QHeaderView* header, int stretch_column) {
    new ReadableColumns(header, stretch_column);
}

/// @brief True when fitColumnsToContents sizes @p header's columns.
inline bool hasReadableColumns(const QHeaderView* header) {
    return header->findChild<QObject*>(QString::fromLatin1(kReadableColumnsObjectName),
                                       Qt::FindDirectChildrenOnly) != nullptr;
}

/// @brief Keeps what stands beside a divider of @p splitter a medium space off it, on the sides
///        that have one. Every pane needs its layout before this is called. The panes of Advanced
///        Search and Workflows touched the divider, headings and buttons too (screen check,
///        2027-01-01).
inline void padPanesFromDividers(QSplitter* splitter) {
    const int last = splitter->count() - 1;
    for (int index = 0; index <= last; ++index) {
        QLayout* layout = splitter->widget(index)->layout();
        if (layout == nullptr) {
            continue;
        }
        QMargins margins = layout->contentsMargins();
        if (splitter->orientation() == Qt::Horizontal) {
            margins.setLeft(index > 0 ? ui::kSpacingMedium : margins.left());
            margins.setRight(index < last ? ui::kSpacingMedium : margins.right());
        } else {
            margins.setTop(index > 0 ? ui::kSpacingMedium : margins.top());
            margins.setBottom(index < last ? ui::kSpacingMedium : margins.bottom());
        }
        layout->setContentsMargins(margins);
    }
}

/// @brief Sets @p item's text color, or clears it back to the view's own when @p color is
///        invalid: an invalid QColor given to setForeground() paints black, 1.2:1 on dark.
inline void setItemForeground(QTableWidgetItem* item, const QColor& color) {
    if (color.isValid()) {
        item->setForeground(color);
    } else {
        item->setData(Qt::ForegroundRole, QVariant());
    }
}

/// @brief A registry InstallDate ("20261104") as "2026-11-04", which still sorts as text; any
///        other value as it is.
inline QString readableRegistryDate(const QString& value) {
    const QDate date = QDate::fromString(value.trimmed(), QStringLiteral("yyyyMMdd"));
    return date.isValid() ? date.toString(Qt::ISODate) : value;
}

/// @brief A compiler __DATE__ ("Nov  4 2026") as "November 4, 2026", or simplified if it does
///        not parse.
inline QString readableBuildDate(const char* compiler_date) {
    const QString raw = QString::fromLatin1(compiler_date).simplified();
    const QDate date = QDate::fromString(raw, QStringLiteral("MMM d yyyy"));
    return date.isValid() ? date.toString(QStringLiteral("MMMM d, yyyy")) : raw;
}

// -- Panel Header Factory ----------------------------------------------------

/// @brief Pointers returned by createDynamicPanelHeader for runtime updates.
struct PanelHeaderWidgets {
    QLabel* iconLabel{nullptr};
    QLabel* titleLabel{nullptr};
    QLabel* subtitleLabel{nullptr};
};

namespace detail {

constexpr int kPanelIconSize = 48;

inline QLabel* createHeaderTitleLabel(QWidget* parent, const QString& title) {
    auto* title_label = new QLabel(title, parent);
    // Through the style sheet: the theme's "* { font-size: 10pt }" wins over a QFont size, so a
    // setFont() title drew at 10pt, smaller than the 13pt card titles under it.
    title_label->setStyleSheet(ui::fontSizeStyle(ui::kFontSizeSection) + ui::kFontWeightBoldStyle);
    return title_label;
}

inline QLabel* createHeaderSubtitleLabel(QWidget* parent, const QString& subtitle) {
    auto* subtitle_label = new QLabel(subtitle, parent);
    subtitle_label->setWordWrap(true);
    subtitle_label->setStyleSheet(ui::panelSubtitleStyle());
    // A label whose sheet has a margin counts as framed, and Qt indents a framed label's text by
    // half an "x": the line began 3 px right of the title above it (screen check, 2027-01-01).
    subtitle_label->setIndent(0);
    return subtitle_label;
}

inline PanelHeaderWidgets createPanelHeaderImpl(QWidget* parent,
                                                const QString& iconPath,
                                                const QString& title,
                                                const QString& subtitle,
                                                QVBoxLayout* layout) {
    QLabel* iconLabel = nullptr;
    auto* titleLayout = new QVBoxLayout();

    if (!iconPath.isEmpty()) {
        auto* headerRow = new QHBoxLayout();
        headerRow->setSpacing(ui::kSpacingLarge);

        iconLabel = new QLabel(parent);
        iconLabel->setFixedSize(kPanelIconSize, kPanelIconSize);
        // The theme's drawing, as a tab and a card show it: the light drawings of the tab icons
        // are drawn dark for the light tab, and lost their lines on a dark page (review 4, Y3).
        new ThemedIconLabelRefresher(iconLabel, iconPath, kPanelIconSize);
        iconLabel->setAccessibleName(title + QStringLiteral(" icon"));
        iconLabel->setAccessibleDescription(QStringLiteral("The icon for ") + title);
        headerRow->addWidget(iconLabel);
        headerRow->addLayout(titleLayout, 1);
        layout->addLayout(headerRow);
    } else {
        layout->addLayout(titleLayout);
    }

    auto* title_label = createHeaderTitleLabel(parent, title);
    titleLayout->addWidget(title_label);

    auto* subtitle_label = createHeaderSubtitleLabel(parent, subtitle);
    titleLayout->addWidget(subtitle_label);

    return {iconLabel, title_label, subtitle_label};
}

}  // namespace detail

/// @brief Create a consistent panel header with bold title and muted subtitle.
///
/// Every panel should call this to produce the same visual structure:
///   - A bold title at kFontSizeSection (13 pt)
///   - A muted subtitle in kColorTextMuted with 5 px bottom margin
///
/// @param parent   The parent widget that owns the labels.
/// @param title    The panel title text (e.g. "Quick Actions").
/// @param subtitle A one-line description of the panel's purpose.
/// @param layout   The QVBoxLayout to which the labels are appended.
inline void createPanelHeader(QWidget* parent,
                              const QString& title,
                              const QString& subtitle,
                              QVBoxLayout* layout) {
    (void)detail::createPanelHeaderImpl(parent, QString(), title, subtitle, layout);
}

/// @brief Create a panel header with an icon to the left of the title/subtitle.
///
/// Mirrors the About panel's icon layout: a 48x48 SVG icon in an HBox
/// alongside the bold title and muted subtitle in a VBox.
///
/// @param parent   The parent widget that owns the labels.
/// @param iconPath Qt resource path to the SVG icon (e.g. ":/icons/icons/panel_foo.svg").
/// @param title    The panel title text.
/// @param subtitle A one-line description of the panel's purpose.
/// @param layout   The QVBoxLayout to which the header row is appended.
inline void createPanelHeader(QWidget* parent,
                              const QString& iconPath,
                              const QString& title,
                              const QString& subtitle,
                              QVBoxLayout* layout) {
    (void)detail::createPanelHeaderImpl(parent, iconPath, title, subtitle, layout);
}

// -- Dynamic Panel Header ----------------------------------------------------

/// @brief Create a panel header whose icon, title, and subtitle can be updated
///        at runtime (e.g. when switching sub-tabs inside a composite panel).
[[nodiscard]] inline PanelHeaderWidgets createDynamicPanelHeader(QWidget* parent,
                                                                 const QString& iconPath,
                                                                 const QString& title,
                                                                 const QString& subtitle,
                                                                 QVBoxLayout* layout) {
    return detail::createPanelHeaderImpl(parent, iconPath, title, subtitle, layout);
}

/// @brief Update a dynamic panel header's icon, title, and subtitle in-place.
inline void updatePanelHeader(const PanelHeaderWidgets& hw,
                              const QString& iconPath,
                              const QString& title,
                              const QString& subtitle) {
    if (hw.iconLabel) {
        // The refresher has no meta-object of its own, so it is found by its C++ type.
        ThemedIconLabelRefresher* refresher = nullptr;
        for (QObject* child : hw.iconLabel->children()) {
            refresher = refresher != nullptr ? refresher
                                             : dynamic_cast<ThemedIconLabelRefresher*>(child);
        }
        if (refresher != nullptr) {
            refresher->setPath(iconPath);
        } else {
            hw.iconLabel->setPixmap(QIcon(themedIconPath(iconPath))
                                        .pixmap(detail::kPanelIconSize, detail::kPanelIconSize));
        }
        hw.iconLabel->setAccessibleName(title + QStringLiteral(" icon"));
        hw.iconLabel->setAccessibleDescription(QStringLiteral("The icon for ") + title);
    }
    if (hw.titleLabel) {
        hw.titleLabel->setText(title);
    }
    if (hw.subtitleLabel) {
        hw.subtitleLabel->setText(subtitle);
    }
}

// -- Action Card Factory -----------------------------------------------------

struct ActionCardWidgets {
    QFrame* card{nullptr};
    QLabel* iconLabel{nullptr};
    QLabel* titleLabel{nullptr};
    QLabel* descriptionLabel{nullptr};
    QPushButton* button{nullptr};
};

inline QString actionCardStyle() {
    return ui::cardFrameStyle(ui::kCssRadiusXLargePx, ui::kMarginMedium);
}

inline QString actionCardTitleStyle() {
    return ui::cardTitleTextStyle();
}

inline QString actionCardDescriptionStyle() {
    return ui::cardDescriptionTextStyle();
}

/// @brief The app's one action card: a 48 px logo, the title and description centered under it,
///        and @p button at the foot. Help, Backup and Restore and the Image Flasher build their
///        cards with it (UI review F41).
[[nodiscard]] inline ActionCardWidgets createActionCard(QWidget* parent,
                                                        const QString& iconPath,
                                                        const QString& title,
                                                        const QString& description,
                                                        QPushButton* button) {
    Q_ASSERT(parent);
    Q_ASSERT(button);

    auto* card = new QFrame(parent);
    card->setProperty("sakCard", true);
    card->setStyleSheet(actionCardStyle());
    card->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::MinimumExpanding);

    auto* layout = new QVBoxLayout(card);
    layout->setSpacing(ui::kSpacingMedium);
    layout->setContentsMargins(
        sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone, sak::ui::kMarginNone);

    auto* logo = new QLabel(card);
    new ThemedIconLabelRefresher(logo, iconPath, detail::kPanelIconSize);
    logo->setAlignment(Qt::AlignCenter);
    logo->setStyleSheet(ui::kTransparentWidgetStyle);
    logo->setAccessibleName(title + QStringLiteral(" icon"));
    logo->setAccessibleDescription(QStringLiteral("The icon for ") + title);
    layout->addWidget(logo);

    auto* titleLabel = new QLabel(title, card);
    titleLabel->setAlignment(Qt::AlignCenter);
    titleLabel->setStyleSheet(actionCardTitleStyle());
    layout->addWidget(titleLabel);

    auto* descLabel = new QLabel(description, card);
    descLabel->setWordWrap(true);
    descLabel->setAlignment(Qt::AlignCenter);
    descLabel->setStyleSheet(actionCardDescriptionStyle());
    layout->addWidget(descLabel);

    layout->addStretch();
    button->setParent(card);
    layout->addWidget(button);
    return {card, logo, titleLabel, descLabel, button};
}

// -- Untrusted Text Helpers --------------------------------------------------

/// @brief QLabel that shows @p text verbatim, never as markup.
///
/// QLabel defaults to Qt::AutoText, so a value carrying markup (a registry program name, a file
/// name read off a raw image, AI output) is silently rendered as rich text. Use this factory --
/// or setTextFormat(Qt::PlainText) on a label that is filled in later -- for any label whose
/// template contains no intended markup of its own. See sak/rich_text_safety.h.
///
/// @param text   The untrusted text to display.
/// @param parent Owning widget.
[[nodiscard]] inline QLabel* plainTextLabel(const QString& text, QWidget* parent = nullptr) {
    auto* label = new QLabel(text, parent);
    label->setTextFormat(Qt::PlainText);
    return label;
}

// -- Accessibility Helpers ---------------------------------------------------

/// @brief Set accessible name and optional description on any QWidget.
///
/// Use this instead of calling setAccessibleName / setAccessibleDescription
/// individually to ensure widgets are never left without accessibility info.
///
/// @param widget The target widget (null-safe).
/// @param name   Short accessible name (read by screen readers).
/// @param description Optional longer description for context.
inline void setAccessible(QWidget* widget, const QString& name, const QString& description = {}) {
    if (!widget) {
        return;
    }
    widget->setAccessibleName(name);
    if (!description.isEmpty()) {
        widget->setAccessibleDescription(description);
    }
}

/// @brief Apply the standard read-only table baseline shared across panels.
inline void configureStandardTable(QTableView* table, QAbstractItemView::SelectionMode mode) {
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(mode);
    table->setAlternatingRowColors(true);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->setVisible(false);
}

/// A tooltip that shows @p text exactly as written. Qt shows a tooltip as rich text whenever it
/// looks like markup (Qt::mightBeRichText), and escaping alone would then show the entities on a
/// tooltip that does not look like markup, so the text is escaped AND marked as rich text (<qt>);
/// line breaks are kept. For tooltips built from outside text (a mail subject, a folder name).
inline QString plainToolTip(const QString& text) {
    if (text.isEmpty()) {
        return {};
    }
    return QStringLiteral("<qt>%1</qt>")
        .arg(text.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
}

}  // namespace sak
