// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file button_label_layout.cpp
/// @brief One layout for every button label that pairs an icon with text or with a menu chevron.

#include "sak/button_label_layout.h"

#include "sak/style_constants.h"

#include <QApplication>
#include <QEvent>
#include <QFontMetrics>
#include <QIcon>
#include <QImage>
#include <QPainter>
#include <QPushButton>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QToolButton>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <optional>

namespace sak::ui {

namespace {

/// Qt's own icon-to-text gap, which its size hints reserve; the layout never goes below it.
constexpr int kQtReservedIconTextGap = 4;

/// How close to the frame's inner edge a label group may come when it uses the padding.
constexpr int kLabelEdgeInsetPx = kSpacingTight;

/// A label's room counts both its edges; centring halves what is left.
constexpr int kBothEdges = 2;
constexpr int kHalves = 2;

/// A pixel at least half opaque shows its drawing's colour. A fainter one is an anti-aliased edge,
/// whose colour is rounded through its small alpha.
constexpr int kGlyphInkAlpha = 128;

/// How far, per channel, one fill's opaque pixels may differ once rendered, scaled and
/// unpremultiplied. Two fills of one drawing differ by far more: the icons8 search glass's
/// #788b9c ring and #b6c9d6 lens by 62.
constexpr int kGlyphColorSpread = 16;

/// How far apart, at most, a neutral ink's channels are: a grey, black or white. The app's slate
/// text tones are a little blue and still read as grey (#0f172a 27 apart, #606f85 37); a colour
/// that means something is far further (Partition Manager's cyan #06b6d4 206, red #dc2626 182,
/// green #16a34a 141), and a one-colour icon in it keeps its colour.
constexpr int kGlyphNeutralChroma = 48;

bool isNeutralInk(QRgb ink) {
    const int high = std::max({qRed(ink), qGreen(ink), qBlue(ink)});
    const int low = std::min({qRed(ink), qGreen(ink), qBlue(ink)});
    return high - low <= kGlyphNeutralChroma;
}

bool sameInk(QRgb first, QRgb second) {
    return std::abs(qRed(first) - qRed(second)) <= kGlyphColorSpread &&
           std::abs(qGreen(first) - qGreen(second)) <= kGlyphColorSpread &&
           std::abs(qBlue(first) - qBlue(second)) <= kGlyphColorSpread;
}

/// The widest group that, centred on @p area's centre, stays kLabelEdgeInsetPx inside @p frame.
int fitAround(const QRect& area, const QRect& frame) {
    const int twice_center = area.left() + area.right();
    const int left_room = twice_center - (kBothEdges * frame.left());
    const int right_room = (kBothEdges * frame.right()) - twice_center;
    return std::min(left_room, right_room) - (kBothEdges * kLabelEdgeInsetPx);
}

/// Reads the style option a button paints with. initStyleOption is protected; a pointer to it is
/// formed through a derived class, the standard way to reach a protected member without
/// subclassing every button. The call dispatches virtually, as the button's own paintEvent does.
template <typename Button, typename Option>
struct StyleOptionReader : Button {
    static Option read(const Button& button) {
        Option option;
        (button.*(&StyleOptionReader::initStyleOption))(&option);
        return option;
    }
};

QStyleOptionButton pushButtonOption(const QPushButton& button) {
    return StyleOptionReader<QPushButton, QStyleOptionButton>::read(button);
}

QStyleOptionToolButton toolButtonOption(const QToolButton& button) {
    return StyleOptionReader<QToolButton, QStyleOptionToolButton>::read(button);
}

/// The text as drawn: a single '&' marks a mnemonic and is not shown, "&&" shows one '&'.
QString visibleText(const QString& text) {
    QString shown;
    shown.reserve(text.size());
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) == u'&' && i + 1 < text.size()) {
            ++i;
        }
        shown.append(text.at(i));
    }
    return shown;
}

/// A button whose class paints itself (a Q_OBJECT subclass with its own paintEvent, such as the
/// status-center button's progress ring) keeps its own painting.
bool isPlainButton(const QAbstractButton* button) {
    const QMetaObject* meta = button->metaObject();
    return meta == &QPushButton::staticMetaObject || meta == &QToolButton::staticMetaObject;
}

bool keepsQtLabel(const QAbstractButton* button) {
    if (button->property(kLeftAlignedLabelProperty).toBool()) {
        return true;
    }
    // A button whose own style sheet places its text (text-align) has QStyleSheetStyle draw its
    // label as asked; the layout does not second-guess it.
    return button->styleSheet().contains(QLatin1String("text-align"));
}

/// What a button shows, as the layout sees it.
struct Content {
    bool icon = false;
    bool text = false;
    bool chevron = false;  ///< A menu the layout draws the chevron for
};

ButtonLabelKind kindOf(const Content& content) {
    if (content.text) {
        if (content.icon) {
            return ButtonLabelKind::IconAndText;
        }
        return content.chevron ? ButtonLabelKind::TextAndChevron : ButtonLabelKind::Untouched;
    }
    if (!content.chevron) {
        return ButtonLabelKind::Untouched;
    }
    return content.icon ? ButtonLabelKind::IconAndChevron : ButtonLabelKind::ChevronOnly;
}

Content pushButtonContent(const QPushButton* button) {
    return {
        .icon = !button->icon().isNull(),
        .text = !button->text().isEmpty(),
        .chevron = (button->menu() != nullptr || button->property(kOpensMenuProperty).toBool()) &&
                   !button->property(kNoMenuChevronProperty).toBool(),
    };
}

/// Null when the layout leaves the tool button to Qt: an arrow button, a text-under-icon ribbon
/// button (a vertical pair Qt already centres), or a split button (its menu half is the style's).
std::optional<Content> toolButtonContent(const QToolButton* button) {
    const QStyleOptionToolButton option = toolButtonOption(*button);
    if ((option.features & QStyleOptionToolButton::Arrow) != 0 ||
        (option.features & QStyleOptionToolButton::MenuButtonPopup) != 0 ||
        option.toolButtonStyle == Qt::ToolButtonTextUnderIcon) {
        return std::nullopt;
    }
    return Content{
        .icon = !option.icon.isNull() && option.toolButtonStyle != Qt::ToolButtonTextOnly,
        .text = !option.text.isEmpty() && option.toolButtonStyle != Qt::ToolButtonIconOnly,
        .chevron = (option.features & QStyleOptionToolButton::HasMenu) != 0 &&
                   !button->property(kNoMenuChevronProperty).toBool(),
    };
}

bool hasTrailingChevron(ButtonLabelKind kind, bool chevron) {
    return chevron &&
           (kind == ButtonLabelKind::IconAndText || kind == ButtonLabelKind::TextAndChevron);
}

QIcon::Mode pushIconMode(const QStyleOption& option) {
    if ((option.state & QStyle::State_Enabled) == 0) {
        return QIcon::Disabled;
    }
    return (option.state & QStyle::State_HasFocus) != 0 ? QIcon::Active : QIcon::Normal;
}

QIcon::Mode toolIconMode(const QStyleOptionToolButton& option) {
    if ((option.state & QStyle::State_Enabled) == 0) {
        return QIcon::Disabled;
    }
    if ((option.state & QStyle::State_MouseOver) != 0 &&
        (option.state & QStyle::State_AutoRaise) != 0) {
        return QIcon::Active;
    }
    return QIcon::Normal;
}

QIcon::State iconState(const QStyleOption& option) {
    return (option.state & QStyle::State_On) != 0 ? QIcon::On : QIcon::Off;
}

QSize logicalSize(const QPixmap& pixmap) {
    if (pixmap.isNull()) {
        return {};
    }
    return (QSizeF(pixmap.size()) / pixmap.devicePixelRatio()).toSize();
}

QPoint sunkenShift(const QStyle* style, const QStyleOption& option, const QWidget* widget) {
    if ((option.state & (QStyle::State_Sunken | QStyle::State_On)) == 0) {
        return {};
    }
    return {style->pixelMetric(QStyle::PM_ButtonShiftHorizontal, &option, widget),
            style->pixelMetric(QStyle::PM_ButtonShiftVertical, &option, widget)};
}

/// The colour the style draws the button's text in for its state: the style sheet's colour, which
/// QStyleSheetStyle puts in the palette's ButtonText, the Disabled group's while disabled.
QColor labelColor(const QStyleOption& option) {
    const QPalette::ColorGroup group =
        (option.state & QStyle::State_Enabled) != 0 ? QPalette::Active : QPalette::Disabled;
    return option.palette.color(group, QPalette::ButtonText);
}

/// Every pixel of @p pixmap in @p color, each keeping its own coverage.
void paintInColor(QPixmap& pixmap, const QColor& color) {
    QPainter tint(&pixmap);
    tint.setCompositionMode(QPainter::CompositionMode_SourceIn);
    tint.fillRect(QRect(QPoint(0, 0), logicalSize(pixmap)), color);
}

/// The app's one chevron (the combo box's outlined kIconSelectorChevronDown), in the colour the
/// button's text is drawn in, so it reads on a toned, a plain or a disabled button alike.
QPixmap chevronPixmap(const QWidget* button, const QStyleOption& option) {
    QPixmap pixmap = QIcon(kIconSelectorChevronDown)
                         .pixmap(QSize(kUiMenuChevronSize, kUiMenuChevronSize),
                                 button->devicePixelRatio());
    paintInColor(pixmap, labelColor(option));
    return pixmap;
}

/// @p icon at @p size as its button's glyph: in the label's colour when the drawing is a neutral
/// one-colour glyph, else null. The drawing is read in the Normal mode and the state's colour comes
/// from the label: a Disabled pixmap Qt generates is a grey of its own, not the disabled text's
/// colour. The explorer's glyphs were drawn in the window's text colour, dark slate on the theme's
/// blue buttons, and read dim beside their white text (owner, 2026-11-20).
QPixmap glyphPixmap(const QIcon& icon,
                    const QSize& size,
                    const QWidget* button,
                    const QStyleOption& option) {
    QPixmap drawn = icon.pixmap(size, button->devicePixelRatio(), QIcon::Normal, iconState(option));
    if (drawn.isNull() || !isMonochromeGlyph(drawn.toImage())) {
        return {};
    }
    paintInColor(drawn, labelColor(option));
    return drawn;
}

/// The icon a labelled button shows: its glyph in the label's colour, or any other drawing as the
/// icon gives it for @p mode.
QPixmap labelIconPixmap(const QIcon& icon,
                        const QSize& size,
                        const QWidget* button,
                        const QStyleOption& option,
                        QIcon::Mode mode) {
    QPixmap glyph = glyphPixmap(icon, size, button, option);
    if (!glyph.isNull()) {
        return glyph;
    }
    return icon.pixmap(size, button->devicePixelRatio(), mode, iconState(option));
}

/// @p pixmap for every mode and state, so the style draws it as it is whatever the button's state.
QIcon everyModeIcon(const QPixmap& pixmap) {
    QIcon icon;
    for (const QIcon::Mode mode :
         {QIcon::Normal, QIcon::Disabled, QIcon::Active, QIcon::Selected}) {
        icon.addPixmap(pixmap, mode, QIcon::Off);
        icon.addPixmap(pixmap, mode, QIcon::On);
    }
    return icon;
}

/// A push button the layout leaves to Qt (icon only, left-aligned, its own text-align) still gets
/// its glyph in its text colour: the style draws the whole button, as QPushButton::paintEvent does,
/// with the glyph in place of the icon. False, and nothing drawn, when it has no glyph.
bool paintQtLabelWithGlyph(QPushButton* button) {
    QStyleOptionButton option = pushButtonOption(*button);
    if (option.icon.isNull()) {
        return false;
    }
    const QPixmap glyph = glyphPixmap(option.icon, option.iconSize, button, option);
    if (glyph.isNull()) {
        return false;
    }
    option.icon = everyModeIcon(glyph);
    QStylePainter painter(button);
    painter.drawControl(QStyle::CE_PushButton, option);
    return true;
}

/// The same for a tool button, as QToolButton::paintEvent draws it. An arrow button draws its
/// arrow, not its icon.
bool paintQtLabelWithGlyph(QToolButton* button) {
    QStyleOptionToolButton option = toolButtonOption(*button);
    if (option.icon.isNull() || option.toolButtonStyle == Qt::ToolButtonTextOnly ||
        (option.features & QStyleOptionToolButton::Arrow) != 0) {
        return false;
    }
    const QPixmap glyph = glyphPixmap(option.icon, option.iconSize, button, option);
    if (glyph.isNull()) {
        return false;
    }
    option.icon = everyModeIcon(glyph);
    QStylePainter painter(button);
    painter.drawComplexControl(QStyle::CC_ToolButton, option);
    return true;
}

bool paintQtLabelWithGlyph(QAbstractButton* button) {
    if (auto* push = qobject_cast<QPushButton*>(button); push != nullptr) {
        return paintQtLabelWithGlyph(push);
    }
    auto* tool = qobject_cast<QToolButton*>(button);
    return tool != nullptr && paintQtLabelWithGlyph(tool);
}

/// A text menu button's chevron: at the end of @p lane (the frame inside its line), kept
/// kLabelEdgeInsetPx from it as a label is, and vertically centred.
QRect trailingChevronIn(const QRect& lane, bool right_to_left) {
    const int top = lane.top() + ((lane.height() - kUiMenuChevronSize) / kHalves);
    const int left = right_to_left ? lane.left() + kLabelEdgeInsetPx
                                   : lane.right() + 1 - kLabelEdgeInsetPx - kUiMenuChevronSize;
    return {left, top, kUiMenuChevronSize, kUiMenuChevronSize};
}

/// Ends @p rect kUiIconChevronGap before @p chevron, when it reaches that far.
void clearOfChevron(QRect& rect, const QRect& chevron, bool right_to_left) {
    if (right_to_left) {
        rect.setLeft(std::max(rect.left(), chevron.right() + 1 + kUiIconChevronGap));
    } else {
        rect.setRight(std::min(rect.right(), chevron.left() - 1 - kUiIconChevronGap));
    }
}

/// A rect a centring style call draws @p text into so that its glyph run starts at @p origin_x:
/// one pixel of room each side, so an elision or a rounding never moves or cuts it.
///
/// The rect is also moved up or down so the text's cap-height middle, not its line box (which
/// takes in the descenders), sits on the area's centre line, where the icon's centre is: centred
/// on its line box the text read low beside its icon, and the button lopsided (owner, 2026-11-19).
/// A vertically centred line's cap middle is (descent - ascent + cap height) / 2 above the line
/// box's middle.
QRect textRectAt(int origin_x,
                 const QRect& area,
                 const QFontMetrics& metrics,
                 const QString& text) {
    const int advance = metrics.horizontalAdvance(text);
    const int cap_shift =
        static_cast<int>(std::lround((metrics.descent() - metrics.ascent() + metrics.capHeight()) /
                                     static_cast<double>(kHalves)));
    return {origin_x - 1, area.top() + cap_shift, advance + kBothEdges, area.height()};
}

/// The icon's size on a labelled button: as set, but never taller than the text's line, so the
/// icon does not stand taller than the text beside it.
QSize labelledIconSize(const QSize& icon_size, const QFontMetrics& metrics) {
    return icon_size.boundedTo(QSize(icon_size.width(), metrics.height()));
}

/// Where the icon and the text (or the chevron) go, centred as one group.
LabelPlacement placeContent(ButtonLabelKind kind,
                            const LabelArea& where,
                            const QPixmap& icon,
                            const QFontMetrics& metrics,
                            const QString& shown) {
    if (kind == ButtonLabelKind::IconAndChevron || kind == ButtonLabelKind::ChevronOnly) {
        return placeLabel(where,
                          logicalSize(icon),
                          QRect(0, 0, kUiMenuChevronSize, kUiMenuChevronSize),
                          kUiIconChevronGap);
    }
    return placeLabel(where, logicalSize(icon), metrics.tightBoundingRect(shown), kUiIconTextGap);
}

void paintPushButton(QPushButton* button, ButtonLabelKind kind, bool chevron) {
    const QStyleOptionButton option = pushButtonOption(*button);
    const QStyle* style = button->style();
    QStylePainter painter(button);

    // The style draws the frame, background, focus and states, with an empty label and no menu
    // indicator: the layout draws the chevron itself.
    QStyleOptionButton frame = option;
    frame.text.clear();
    frame.icon = QIcon();
    frame.features.setFlag(QStyleOptionButton::HasMenu, false);
    painter.drawControl(QStyle::CE_PushButton, frame);

    const bool rtl = option.direction == Qt::RightToLeft;
    QRect area = style->subElementRect(QStyle::SE_PushButtonContents, &frame, button);
    // The padding is room the group may use; the chevron's column is not.
    QRect room = style->subElementRect(QStyle::SE_PushButtonBevel, &frame, button);
    QRect chevron_box;
    if (hasTrailingChevron(kind, chevron)) {
        // In the end padding, as a tool button's: the label keeps the rest of its contents.
        const int line = style->pixelMetric(QStyle::PM_DefaultFrameWidth, &frame, button);
        chevron_box = trailingChevronIn(room.adjusted(line, line, -line, -line), rtl);
        clearOfChevron(area, chevron_box, rtl);
        clearOfChevron(room, chevron_box, rtl);
    }
    const QPixmap icon =
        kind == ButtonLabelKind::TextAndChevron || kind == ButtonLabelKind::ChevronOnly
            ? QPixmap()
            : labelIconPixmap(option.icon,
                              labelledIconSize(option.iconSize, option.fontMetrics),
                              button,
                              option,
                              pushIconMode(option));
    const QString shown = visibleText(option.text);
    const LabelPlacement placement =
        placeContent(kind,
                     {.area = area, .fit_width = fitAround(area, room), .right_to_left = rtl},
                     icon,
                     option.fontMetrics,
                     shown);

    const QPoint shift = sunkenShift(style, option, button);
    if (!icon.isNull()) {
        painter.drawPixmap(placement.icon.translated(shift), icon);
    }
    if (kind == ButtonLabelKind::IconAndChevron || kind == ButtonLabelKind::ChevronOnly) {
        chevron_box = placement.second;
    } else {
        // The style draws the text (it shifts it itself when the button is down), so the style
        // sheet's colour for the state, its font and the mnemonic underline all still apply.
        QStyleOptionButton text_option = frame;
        text_option.text = option.text;
        text_option.rect = textRectAt(placement.text_origin_x, area, option.fontMetrics, shown);
        painter.drawControl(QStyle::CE_PushButtonLabel, text_option);
    }
    if (chevron) {
        painter.drawPixmap(chevron_box.translated(shift), chevronPixmap(button, option));
    }
}

/// The label area of a tool button: its frame less the frame line. Its padding is symmetric, so
/// centring in the frame is centring in the contents.
QRect toolButtonArea(const QToolButton* button, const QStyleOptionToolButton& option) {
    const QStyle* style = button->style();
    const QRect area =
        style->subControlRect(QStyle::CC_ToolButton, &option, QStyle::SC_ToolButton, button);
    const int frame = style->pixelMetric(QStyle::PM_DefaultFrameWidth, &option, button);
    return area.adjusted(frame, frame, -frame, -frame);
}

void paintToolButton(QToolButton* button, ButtonLabelKind kind, bool chevron) {
    const QStyleOptionToolButton option = toolButtonOption(*button);
    const QStyle* style = button->style();
    QStylePainter painter(button);

    QStyleOptionToolButton frame = option;
    frame.text.clear();
    frame.icon = QIcon();
    frame.features &= ~(QStyleOptionToolButton::HasMenu | QStyleOptionToolButton::Menu);
    painter.drawComplexControl(QStyle::CC_ToolButton, frame);

    const bool rtl = option.direction == Qt::RightToLeft;
    QRect area = toolButtonArea(button, option);
    QRect chevron_box;
    if (hasTrailingChevron(kind, chevron)) {
        chevron_box = trailingChevronIn(area, rtl);
        clearOfChevron(area, chevron_box, rtl);
    }
    const QPixmap icon =
        kind == ButtonLabelKind::TextAndChevron || kind == ButtonLabelKind::ChevronOnly
            ? QPixmap()
            : labelIconPixmap(option.icon,
                              labelledIconSize(option.iconSize.boundedTo(area.size()),
                                               QFontMetrics(option.font)),
                              button,
                              option,
                              toolIconMode(option));
    const QString shown = visibleText(option.text);
    const QFontMetrics metrics(option.font);
    const LabelPlacement placement =
        placeContent(kind,
                     {.area = area, .fit_width = fitAround(area, area), .right_to_left = rtl},
                     icon,
                     metrics,
                     shown);

    const QPoint shift = sunkenShift(style, option, button);
    if (!icon.isNull()) {
        painter.drawPixmap(placement.icon.translated(shift), icon);
    }
    if (kind == ButtonLabelKind::IconAndChevron || kind == ButtonLabelKind::ChevronOnly) {
        chevron_box = placement.second;
    } else {
        // The style draws the text as a text-only label, centred in a rect cut to it, with the
        // palette and font the style sheet gave the button.
        QStyleOptionToolButton text_option = frame;
        text_option.text = option.text;
        text_option.toolButtonStyle = Qt::ToolButtonTextOnly;
        text_option.rect = textRectAt(placement.text_origin_x, area, metrics, shown);
        painter.drawControl(QStyle::CE_ToolButtonLabel, text_option);
    }
    if (chevron) {
        painter.drawPixmap(chevron_box.translated(shift), chevronPixmap(button, option));
    }
}

class ButtonLabelPainter final : public QObject {
public:
    using QObject::QObject;

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::Paint) {
            return false;
        }
        auto* button = qobject_cast<QAbstractButton*>(watched);
        const ButtonLabelKind kind = buttonLabelKind(button);
        if (kind == ButtonLabelKind::Untouched) {
            return paintQtLabelWithGlyph(button);
        }
        if (auto* push = qobject_cast<QPushButton*>(button); push != nullptr) {
            paintPushButton(push, kind, pushButtonContent(push).chevron);
        } else {
            auto* tool = qobject_cast<QToolButton*>(button);
            paintToolButton(tool, kind, toolButtonContent(tool).value_or(Content{}).chevron);
        }
        return true;
    }
};

/// Hands every push and tool button the painter when it is first polished. The painter itself
/// decides on each paint, so a button whose icon, text or menu changes later is laid out as it is
/// then.
class ButtonLabelLayoutInstaller final : public QObject {
public:
    explicit ButtonLabelLayoutInstaller(QObject* parent)
        : QObject(parent), m_painter(new ButtonLabelPainter(this)) {}

    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() != QEvent::Polish) {
            return false;
        }
        auto* button = qobject_cast<QAbstractButton*>(watched);
        if (button != nullptr && isPlainButton(button) &&
            button->property(kInstalledProperty).isNull()) {
            button->setProperty(kInstalledProperty, true);
            button->installEventFilter(m_painter);
        }
        return false;
    }

private:
    static constexpr const char* kInstalledProperty = "sakButtonLabelLayout";
    ButtonLabelPainter* m_painter;
};

}  // namespace

ButtonLabelKind buttonLabelKind(const QAbstractButton* button) {
    if (button == nullptr || !isPlainButton(button) || keepsQtLabel(button)) {
        return ButtonLabelKind::Untouched;
    }
    if (const auto* push = qobject_cast<const QPushButton*>(button); push != nullptr) {
        return kindOf(pushButtonContent(push));
    }
    if (const auto* tool = qobject_cast<const QToolButton*>(button); tool != nullptr) {
        const std::optional<Content> content = toolButtonContent(tool);
        return content ? kindOf(*content) : ButtonLabelKind::Untouched;
    }
    return ButtonLabelKind::Untouched;
}

LabelPlacement placeLabel(const LabelArea& where,
                          const QSize& icon_size,
                          const QRect& text_ink,
                          int gap) {
    const QRect& area = where.area;
    const bool right_to_left = where.right_to_left;
    const int icon_width = icon_size.width();
    const int second_width = text_ink.width();
    if (icon_width <= 0) {
        gap = 0;
    } else {
        // Too narrow for the whole gap: give up gap, never below Qt's own, before overflowing.
        const int room = where.fit_width - icon_width - second_width;
        gap = std::clamp(room, std::min(gap, kQtReservedIconTextGap), gap);
    }
    const int group = icon_width + gap + second_width;
    const int left = area.left() + ((area.width() - group) / kHalves);
    const int center_y = area.top() + (area.height() / kHalves);

    LabelPlacement placement;
    const int icon_left = right_to_left ? left + second_width + gap : left;
    const int second_left = right_to_left ? left : left + icon_width + gap;
    placement.icon =
        QRect(icon_left, center_y - (icon_size.height() / kHalves), icon_width, icon_size.height());
    placement.second = QRect(
        second_left, center_y - (text_ink.height() / kHalves), second_width, text_ink.height());
    placement.text_origin_x = second_left - text_ink.left();
    return placement;
}

bool isMonochromeGlyph(const QImage& drawing) {
    const QImage image = drawing.convertToFormat(QImage::Format_ARGB32);
    std::optional<QRgb> ink;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QRgb pixel = image.pixel(x, y);
            if (qAlpha(pixel) < kGlyphInkAlpha) {
                continue;
            }
            if (!ink.has_value()) {
                ink = pixel;
            } else if (!sameInk(*ink, pixel)) {
                return false;
            }
        }
    }
    // One colour, and a neutral one: a single saturated colour (a cyan undo, a red or green status
    // mark) says something, and keeps it.
    return ink.has_value() && isNeutralInk(*ink);
}

void installButtonLabelLayout(QApplication& app) {
    app.installEventFilter(new ButtonLabelLayoutInstaller(&app));
}

}  // namespace sak::ui
