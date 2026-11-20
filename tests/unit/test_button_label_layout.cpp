// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_button_label_layout.cpp
/// @brief The button label layout, read back from rendered pixels: an icon and its text
/// kUiIconTextGap apart and centred as one group, an icon-only menu button's icon and chevron
/// centred together, a bare chevron centred both ways, and icon-only, text-only and left-aligned
/// buttons drawn exactly as Qt draws them; a one-colour glyph drawn in its button's text colour at
/// 3:1, a multi-colour icon in its own. Registered three times: at scale 1.0, and at 1.5 and 1.25
/// through QT_SCALE_FACTOR, where every distance is checked in device pixels.

#include "sak/button_label_layout.h"
#include "sak/style_constants.h"
#include "sak/user_profile_backup_wizard.h"
#include "sak/windows11_theme.h"

#include <QApplication>
#include <QDir>
#include <QFont>
#include <QFontDatabase>
#include <QImage>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QStringList>
#include <QToolButton>
#include <QtTest/QtTest>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

using sak::ui::AppThemeMode;

/// A Q_OBJECT subclass: the layout leaves it to Qt, so it is the reference for "as Qt draws it".
class QtLabelPushButton final : public QPushButton {
    Q_OBJECT

public:
    using QPushButton::QPushButton;
};

class QtLabelToolButton final : public QToolButton {
    Q_OBJECT

public:
    using QToolButton::QToolButton;
};

namespace {

// A channel sum this far from the empty frame is label ink, past antialiasing noise.
constexpr int kInkThreshold = 60;
// The outlined chevron's 1.3 px stroke, drawn 12 px tall, can rasterize a pixel either way of
// its box's centre.
constexpr int kChevronAntialiasPx = 1;
constexpr int kIconSourcePx = 64;
constexpr int kWideButtonPx = 280;
constexpr int kMenuButtonWidthPx = 44;
constexpr int kMenuButtonHeightPx = 30;
// A padded flyout, as File Explorer's command bar has it: a 1 px border and 9 px side padding (5 px
// above and below) round its icon and chevron, the explorer's own menu-indicator rule with them.
constexpr int kPaddedBorderPx = 1;
constexpr int kPaddedPaddingXPx = 9;
constexpr int kPaddedPaddingYPx = 5;
constexpr int kPaddedInsetXPx = kPaddedBorderPx + kPaddedPaddingXPx;
// A probe icon no theme colour comes near: magenta, opaque to its edges. Its right half is a second
// magenta, so it is a two-colour drawing the layout leaves in its own colours (a one-colour glyph
// is drawn in the text's colour, and would no longer tell the icon from the text).
constexpr QRgb kProbeIconColor = 0xFF'FF'00'FF;
constexpr QRgb kProbeIconSecondColor = 0xFF'D8'00'FF;
constexpr int kMagentaFloor = 190;
constexpr int kMagentaGreenCeiling = 90;

QIcon probeIcon() {
    QPixmap pixmap(kIconSourcePx, kIconSourcePx);
    pixmap.fill(QColor::fromRgba(kProbeIconColor));
    QPainter painter(&pixmap);
    painter.fillRect(kIconSourcePx / 2,
                     0,
                     kIconSourcePx / 2,
                     kIconSourcePx,
                     QColor::fromRgba(kProbeIconSecondColor));
    painter.end();
    return QIcon(pixmap);
}

/// A one-colour glyph, opaque to its edges, in @p color.
QIcon solidIcon(QRgb color) {
    QPixmap pixmap(kIconSourcePx, kIconSourcePx);
    pixmap.fill(QColor::fromRgba(color));
    return QIcon(pixmap);
}

bool isProbeIcon(QRgb pixel) {
    return qRed(pixel) >= kMagentaFloor && qBlue(pixel) >= kMagentaFloor &&
           qGreen(pixel) <= kMagentaGreenCeiling;
}

int distance(QRgb a, QRgb b) {
    return std::abs(qRed(a) - qRed(b)) + std::abs(qGreen(a) - qGreen(b)) +
           std::abs(qBlue(a) - qBlue(b));
}

/// The widget as drawn. With SAK_THEME_SCREENSHOT_DIR set each one is also saved, numbered, for
/// review of what a measurement saw.
QImage render(QWidget* widget) {
    const QImage image = widget->grab().toImage().convertToFormat(QImage::Format_ARGB32);
    const QString shots = qEnvironmentVariable("SAK_THEME_SCREENSHOT_DIR");
    if (!shots.isEmpty()) {
        static int count = 0;
        const auto* button = qobject_cast<const QAbstractButton*>(widget);
        const QString name = button != nullptr ? button->text() : QString();
        image.save(QDir(shots).filePath(
            QStringLiteral("render-%1-%2.png")
                .arg(++count, 3, 10, QLatin1Char('0'))
                .arg(QString(name).replace(QLatin1Char(' '), QLatin1Char('_')))));
    }
    return image;
}

/// Where the label's ink is, in device pixels: the icon's columns, the other ink's (text or
/// chevron), and the whole label's rows.
struct LabelInk {
    int icon_first = -1;
    int icon_last = -1;
    int other_first = -1;
    int other_last = -1;
    int top = -1;
    int bottom = -1;
    int width = 0;
    int height = 0;

    [[nodiscard]] int first() const {
        if (icon_first < 0 || other_first < 0) {
            return std::max(icon_first, other_first);
        }
        return std::min(icon_first, other_first);
    }
    [[nodiscard]] int last() const { return std::max(icon_last, other_last); }
};

void include(int& first, int& last, int value) {
    first = first < 0 ? value : std::min(first, value);
    last = std::max(last, value);
}

LabelInk measure(const QImage& label, const QImage& blank) {
    LabelInk ink;
    ink.width = label.width();
    ink.height = label.height();
    for (int y = 0; y < label.height(); ++y) {
        for (int x = 0; x < label.width(); ++x) {
            const QRgb pixel = label.pixel(x, y);
            if (distance(pixel, blank.pixel(x, y)) < kInkThreshold) {
                continue;
            }
            if (isProbeIcon(pixel)) {
                include(ink.icon_first, ink.icon_last, x);
            } else {
                include(ink.other_first, ink.other_last, x);
            }
            include(ink.top, ink.bottom, y);
        }
    }
    return ink;
}

bool columnInked(const QImage& image, const QImage& blank, int x) {
    for (int y = 0; y < image.height(); ++y) {
        if (distance(image.pixel(x, y), blank.pixel(x, y)) >= kInkThreshold) {
            return true;
        }
    }
    return false;
}

/// A text menu button's chevron: the ink after the last empty column before the button's end,
/// its rows, its strongest pixel, and where the text before it ends.
struct TrailingChevron {
    int first = -1;
    int text_last = -1;
    int top = -1;
    int bottom = -1;
    QColor strongest;
    QColor background;  ///< The button's own colour at the strongest pixel
};

TrailingChevron measureTrailingChevron(const QImage& image,
                                       const QImage& blank,
                                       const LabelInk& ink) {
    TrailingChevron chevron;
    chevron.first = ink.other_last;
    while (chevron.first > ink.other_first && columnInked(image, blank, chevron.first - 1)) {
        --chevron.first;
    }
    chevron.text_last = chevron.first - 1;
    while (chevron.text_last > ink.other_first && !columnInked(image, blank, chevron.text_last)) {
        --chevron.text_last;
    }
    int strongest_distance = -1;
    for (int x = chevron.first; x <= ink.other_last; ++x) {
        for (int y = 0; y < image.height(); ++y) {
            const int away = distance(image.pixel(x, y), blank.pixel(x, y));
            if (away < kInkThreshold) {
                continue;
            }
            include(chevron.top, chevron.bottom, y);
            if (away > strongest_distance) {
                strongest_distance = away;
                chevron.strongest = image.pixelColor(x, y);
                chevron.background = blank.pixelColor(x, y);
            }
        }
    }
    return chevron;
}

// A one-colour glyph's colour as drawn: a neutral grey, as the app's glyphs are, far from every
// label colour (white, the slate text tones, the disabled greys: 51 apart at the nearest), so a
// glyph left untinted cannot pass for one in the text's colour.
constexpr QRgb kGlyphSourceColor = 0xFF'80'80'80;
// A two-colour drawing, an app icon's dark grey outline and green fill, neither near a theme
// colour. The grey is neutral and comes first, so a drawing read as its first colour alone would
// be taken for a glyph and tinted.
constexpr QRgb kDrawingGrey = 0xFF'30'30'30;
constexpr QRgb kDrawingGreen = 0xFF'20'C0'20;
// A one-colour icon in a colour that means something: Partition Manager's cyan undo and redo.
constexpr QRgb kSemanticCyan = 0xFF'06'B6'D4;
// A slate text tone (kColorTextMuted): a little blue, still a neutral glyph.
constexpr QRgb kSlateGlyphColor = 0xFF'60'6F'85;
// A glyph pixel is in the label's colour within this channel-sum distance: the colour comes
// through the pixmap's premultiplied alpha and the scaled draw.
constexpr int kTintTolerance = 30;
// Graphics beside text read at 3:1 (WCAG 1.4.11); contrast ratios are rounded to two places.
constexpr double kNonTextContrast = 3.0;
constexpr double kContrastRounding = 0.05;
// At least nine in ten of a glyph's pixels must hold, leaving the edges a scaled draw rounds.
constexpr int kMostOfTenths = 9;
constexpr int kTenths = 10;
// A drawn 16 px icon covers at least this many device pixels, a quarter of it even when bounded.
constexpr int kLeastIconInk = 64;

QIcon transparentIcon() {
    return solidIcon(QColor(Qt::transparent).rgba());
}

QIcon twoColourIcon() {
    QPixmap pixmap(kIconSourcePx, kIconSourcePx);
    pixmap.fill(QColor::fromRgba(kDrawingGrey));
    QPainter painter(&pixmap);
    painter.fillRect(
        kIconSourcePx / 2, 0, kIconSourcePx / 2, kIconSourcePx, QColor::fromRgba(kDrawingGreen));
    painter.end();
    return QIcon(pixmap);
}

double relativeLuminance(const QColor& color) {
    const auto linear = [](double channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return (0.2126 * linear(color.redF())) + (0.7152 * linear(color.greenF())) +
           (0.0722 * linear(color.blueF()));
}

double contrastRatio(const QColor& first, const QColor& second) {
    const double a = relativeLuminance(first);
    const double b = relativeLuminance(second);
    return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

/// @p pixel drawn over the opaque @p under, for a grab that kept some transparency.
QColor opaqueOver(const QColor& pixel, const QColor& under) {
    const double alpha = pixel.alphaF();
    return QColor::fromRgbF(
        static_cast<float>((pixel.redF() * alpha) + (under.redF() * (1 - alpha))),
        static_cast<float>((pixel.greenF() * alpha) + (under.greenF() * (1 - alpha))),
        static_cast<float>((pixel.blueF() * alpha) + (under.blueF() * (1 - alpha))));
}

/// A plain tool button: no fill, the theme's text colour (transparentHoverButtonStyle is the push
/// button's).
const QString kPlainToolButtonStyle =
    QStringLiteral("QToolButton { background: transparent; border: 1px solid transparent; }");

struct ButtonSpec {
    bool tool = false;
    QString text;
    QString style;
    bool enabled = true;
};

/// A push or tool button as @p spec has it, showing @p icon beside its text (or alone), polished
/// and at its size hint.
std::unique_ptr<QAbstractButton> makeButton(const ButtonSpec& spec, const QIcon& icon) {
    std::unique_ptr<QAbstractButton> button;
    if (spec.tool) {
        auto tool = std::make_unique<QToolButton>();
        tool->setToolButtonStyle(spec.text.isEmpty() ? Qt::ToolButtonIconOnly
                                                     : Qt::ToolButtonTextBesideIcon);
        button = std::move(tool);
    } else {
        button = std::make_unique<QPushButton>();
    }
    button->setText(spec.text);
    button->setIcon(icon);
    button->setIconSize(QSize(sak::ui::kUiIconSmall, sak::ui::kUiIconSmall));
    button->setStyleSheet(spec.style);
    button->setEnabled(spec.enabled);
    button->ensurePolished();
    button->resize(button->sizeHint());
    return button;
}

/// The icon's pixels: where @p drawn differs from @p twin, the same button with a transparent icon.
struct GlyphReading {
    int ink = 0;
    int in_label_color = 0;
    int legible = 0;  ///< At 3:1 on the button, or at least as the label colour reads there
};

GlyphReading readGlyph(const QImage& drawn,
                       const QImage& twin,
                       const QColor& label,
                       const QColor& window) {
    GlyphReading reading;
    for (int y = 0; y < drawn.height(); ++y) {
        for (int x = 0; x < drawn.width(); ++x) {
            if (distance(drawn.pixel(x, y), twin.pixel(x, y)) < kInkThreshold) {
                continue;
            }
            ++reading.ink;
            const QColor background = opaqueOver(twin.pixelColor(x, y), window);
            const QColor pixel = opaqueOver(drawn.pixelColor(x, y), background);
            reading.in_label_color += distance(pixel.rgb(), label.rgb()) <= kTintTolerance ? 1 : 0;
            // The disabled text of a plain button is itself under 3:1 (the theme's disabled
            // colour); there the glyph must read as its text does.
            const double bar = std::min(kNonTextContrast, contrastRatio(label, background));
            reading.legible += contrastRatio(pixel, background) >= bar - kContrastRounding ? 1 : 0;
        }
    }
    return reading;
}

/// "dark tool toned disabled icon only": a glyphIconTakesTheLabelColour row.
QString glyphRowName(AppThemeMode mode, bool tool, bool toned, bool enabled, const QString& label) {
    QStringList words;
    words << (mode == AppThemeMode::Light ? QStringLiteral("light") : QStringLiteral("dark"));
    words << (tool ? QStringLiteral("tool") : QStringLiteral("push"));
    words << (toned ? QStringLiteral("toned") : QStringLiteral("plain"));
    words << (enabled ? QStringLiteral("enabled") : QStringLiteral("disabled"));
    words << (label.isEmpty() ? QStringLiteral("icon only") : QStringLiteral("icon and text"));
    return words.join(u' ');
}

}  // namespace

class ButtonLabelLayoutTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();
    void iconAndTextAreGappedAndCentred_data();
    void iconAndTextAreGappedAndCentred();
    void toolButtonIconAndTextAreGappedAndCentred_data();
    void toolButtonIconAndTextAreGappedAndCentred();
    void qtOwnLabelIsWhatTheLayoutReplaces();
    void untouchedButtonsDrawAsQtDraws_data();
    void untouchedButtonsDrawAsQtDraws();
    void iconOnlyMenuButtonCentresIconAndChevron();
    void paddedMenuButtonKeepsIconAndChevronInsideItsPadding();
    void bareMenuButtonCentresItsChevron();
    void textMenuButtonEndsWithTheChevron_data();
    void textMenuButtonEndsWithTheChevron();
    void theOwnersButtonsAreLaidOut();
    void iconSitsOnTheTextsCapMiddle_data();
    void iconSitsOnTheTextsCapMiddle();
    void monochromeGlyphIsOneColour();
    void glyphIconTakesTheLabelColour_data();
    void glyphIconTakesTheLabelColour();
    void multiColourIconKeepsItsColours_data();
    void multiColourIconKeepsItsColours();
    void semanticColourIconKeepsItsColour_data();
    void semanticColourIconKeepsItsColour();

private:
    [[nodiscard]] double scale() const;
    [[nodiscard]] int devicePx(int logical) const;
    void applyTheme(AppThemeMode mode);
    void checkGroup(const LabelInk& ink, const QString& label);
};

double ButtonLabelLayoutTests::scale() const {
    QPushButton probe;
    return probe.devicePixelRatio();
}

/// A logical distance in device pixels, less the one pixel a fractional scale can round away.
int ButtonLabelLayoutTests::devicePx(int logical) const {
    const double device = logical * scale();
    const bool fractional = std::floor(scale()) != scale();
    return static_cast<int>(std::floor(device)) - (fractional ? 1 : 0);
}

void ButtonLabelLayoutTests::initTestCase() {
    // Windows' own UI font: the offscreen platform has no fonts and draws each glyph as a box that
    // the font metrics the layout centres by do not describe.
    const QString segoe =
        QDir(qEnvironmentVariable("WINDIR")).filePath(QStringLiteral("Fonts/segoeui.ttf"));
    QVERIFY2(QFontDatabase::addApplicationFont(segoe) >= 0, qPrintable(segoe));
    constexpr int kWindowsUiPointSize = 9;
    QApplication::setFont(QFont(QStringLiteral("Segoe UI"), kWindowsUiPointSize));
    sak::ui::installButtonLabelLayout(*qApp);
    const QByteArray requested = qgetenv("QT_SCALE_FACTOR");
    if (!requested.isEmpty()) {
        // The 1.5 registration proves nothing if the scale did not take.
        QCOMPARE(scale(), requested.toDouble());
    }
}

void ButtonLabelLayoutTests::applyTheme(AppThemeMode mode) {
    sak::ui::applyWindows11Theme(*qApp, mode);
}

/// The gap at least the constant, and the group's two margins equal within one logical pixel.
void ButtonLabelLayoutTests::checkGroup(const LabelInk& ink, const QString& label) {
    QVERIFY2(ink.icon_first >= 0, qPrintable(label + ": no icon drawn"));
    QVERIFY2(ink.other_first >= 0, qPrintable(label + ": no text drawn"));
    const int gap = ink.other_first - ink.icon_last - 1;
    QVERIFY2(gap >= devicePx(sak::ui::kUiIconTextGap),
             qPrintable(QStringLiteral("%1: icon-to-text gap %2 device px, want >= %3")
                            .arg(label)
                            .arg(gap)
                            .arg(devicePx(sak::ui::kUiIconTextGap))));
    const int left = ink.first();
    const int right = ink.width - 1 - ink.last();
    QVERIFY2(std::abs(left - right) <= std::ceil(scale()),
             qPrintable(QStringLiteral("%1: margins %2 left, %3 right (device px)")
                            .arg(label)
                            .arg(left)
                            .arg(right)));
}

void ButtonLabelLayoutTests::iconAndTextAreGappedAndCentred_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("label");
    QTest::addColumn<bool>("wide");
    for (const auto mode : {AppThemeMode::Light, AppThemeMode::Dark}) {
        const char* theme = mode == AppThemeMode::Light ? "light" : "dark";
        for (const char* label : {"Scan Users", "Scan Applications", "Reset to Defaults"}) {
            QTest::addRow("%s %s at size hint", theme, label)
                << static_cast<int>(mode) << QString::fromLatin1(label) << false;
            QTest::addRow("%s %s wide", theme, label)
                << static_cast<int>(mode) << QString::fromLatin1(label) << true;
        }
    }
}

void ButtonLabelLayoutTests::iconAndTextAreGappedAndCentred() {
    QFETCH(int, mode);
    QFETCH(QString, label);
    QFETCH(bool, wide);
    applyTheme(static_cast<AppThemeMode>(mode));

    QPushButton button(label);
    button.setIcon(probeIcon());
    button.setStyleSheet(sak::ui::kSecondaryButtonStyle);
    button.ensurePolished();
    const QSize size = wide ? QSize(kWideButtonPx, button.sizeHint().height()) : button.sizeHint();
    button.resize(size);
    QtLabelPushButton blank;
    blank.setStyleSheet(sak::ui::kSecondaryButtonStyle);
    blank.ensurePolished();
    blank.resize(size);

    checkGroup(measure(render(&button), render(&blank)), label);
}

void ButtonLabelLayoutTests::toolButtonIconAndTextAreGappedAndCentred_data() {
    QTest::addColumn<QString>("label");
    QTest::addColumn<bool>("wide");
    for (const char* label : {"New", "Scan Applications"}) {
        QTest::addRow("%s at size hint", label) << QString::fromLatin1(label) << false;
        QTest::addRow("%s wide", label) << QString::fromLatin1(label) << true;
    }
}

void ButtonLabelLayoutTests::toolButtonIconAndTextAreGappedAndCentred() {
    QFETCH(QString, label);
    QFETCH(bool, wide);
    applyTheme(AppThemeMode::Light);

    QToolButton button;
    button.setText(label);
    button.setIcon(probeIcon());
    button.setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    button.ensurePolished();
    const QSize size = wide ? QSize(kWideButtonPx, button.sizeHint().height()) : button.sizeHint();
    button.resize(size);
    QtLabelToolButton blank;
    blank.setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    blank.ensurePolished();
    blank.resize(size);

    checkGroup(measure(render(&button), render(&blank)), label);
}

/// The measure can see what the layout fixes: Qt's own label, on the reference class, is the
/// near-touching, off-centre pair the owner reported.
void ButtonLabelLayoutTests::qtOwnLabelIsWhatTheLayoutReplaces() {
    applyTheme(AppThemeMode::Light);
    QtLabelPushButton qt_drawn(QStringLiteral("Scan Users"));
    qt_drawn.setIcon(probeIcon());
    qt_drawn.setStyleSheet(sak::ui::kSecondaryButtonStyle);
    qt_drawn.ensurePolished();
    qt_drawn.resize(qt_drawn.sizeHint());
    QtLabelPushButton blank;
    blank.setStyleSheet(sak::ui::kSecondaryButtonStyle);
    blank.ensurePolished();
    blank.resize(qt_drawn.size());

    const LabelInk ink = measure(render(&qt_drawn), render(&blank));
    QVERIFY(ink.icon_first >= 0 && ink.other_first >= 0);
    const int gap = ink.other_first - ink.icon_last - 1;
    QVERIFY2(gap < devicePx(sak::ui::kUiIconTextGap),
             qPrintable(QStringLiteral("Qt's own gap measured %1 device px").arg(gap)));
}

void ButtonLabelLayoutTests::untouchedButtonsDrawAsQtDraws_data() {
    QTest::addColumn<QString>("text");
    QTest::addColumn<bool>("icon");
    QTest::addColumn<bool>("left_aligned");
    QTest::addRow("icon only") << QString() << true << false;
    QTest::addRow("text only") << QStringLiteral("Scan Users") << false << false;
    QTest::addRow("left-aligned icon and text") << QStringLiteral("Scan Users") << true << true;
}

void ButtonLabelLayoutTests::untouchedButtonsDrawAsQtDraws() {
    QFETCH(QString, text);
    QFETCH(bool, icon);
    QFETCH(bool, left_aligned);
    applyTheme(AppThemeMode::Light);

    auto setUp = [&](QPushButton& button) {
        button.setText(text);
        if (icon) {
            button.setIcon(probeIcon());
        }
        if (left_aligned) {
            button.setProperty(sak::ui::kLeftAlignedLabelProperty, true);
        }
        button.setStyleSheet(sak::ui::kSecondaryButtonStyle);
        button.ensurePolished();
        button.resize(button.sizeHint());
    };
    QPushButton button;
    setUp(button);
    QtLabelPushButton reference;
    setUp(reference);
    QCOMPARE(sak::ui::buttonLabelKind(&button), sak::ui::ButtonLabelKind::Untouched);
    QCOMPARE(render(&button), render(&reference));
}

void ButtonLabelLayoutTests::iconOnlyMenuButtonCentresIconAndChevron() {
    applyTheme(AppThemeMode::Light);
    QMenu menu;
    menu.addAction(QStringLiteral("Split"));
    QToolButton button;
    button.setIcon(probeIcon());
    button.setPopupMode(QToolButton::InstantPopup);
    button.setMenu(&menu);
    button.setFixedSize(kMenuButtonWidthPx, kMenuButtonHeightPx);
    button.ensurePolished();
    QCOMPARE(sak::ui::buttonLabelKind(&button), sak::ui::ButtonLabelKind::IconAndChevron);
    QtLabelToolButton blank;
    blank.setFixedSize(button.size());
    blank.ensurePolished();

    const LabelInk ink = measure(render(&button), render(&blank));
    QVERIFY2(ink.icon_first >= 0, "no icon drawn");
    QVERIFY2(ink.other_first >= 0, "no chevron drawn");
    QVERIFY2(ink.other_first - ink.icon_last - 1 >= devicePx(sak::ui::kUiIconChevronGap),
             "chevron closer to the icon than kUiIconChevronGap");
    // The chevron's box is centred on its ink; the group is the icon's box and that box.
    const double chevron_center = (ink.other_first + ink.other_last) / 2.0;
    const double box_right = chevron_center + (sak::ui::kUiMenuChevronSize * scale() / 2.0);
    const double left = ink.icon_first;
    const double right = ink.width - box_right;
    QVERIFY2(std::abs(left - right) <= std::ceil(scale()) + 1,
             qPrintable(QStringLiteral("group margins %1 left, %2 right").arg(left).arg(right)));
}

/// File Explorer's selection and sort flyouts: a tool button with a 1 px border and 9 px side
/// padding, exactly as wide as that inset at each end of its icon, the gap and the chevron. The
/// icon starts the inset in from the left, the chevron's ink ends at least the inset in from the
/// right, and the group is centred. Qt alone drew the icon 19 px in and the chevron 5 px from the
/// right edge, the style sheet's menu indicator in the right padding.
void ButtonLabelLayoutTests::paddedMenuButtonKeepsIconAndChevronInsideItsPadding() {
    applyTheme(AppThemeMode::Light);
    const QString style =
        QStringLiteral(
            "QToolButton { background: transparent; border: %1px solid transparent; "
            "padding: %2px %3px; }"
            "QToolButton::menu-indicator { subcontrol-position: right center; "
            "subcontrol-origin: padding; left: -2px; }")
            .arg(kPaddedBorderPx)
            .arg(kPaddedPaddingYPx)
            .arg(kPaddedPaddingXPx);
    const int width = kPaddedInsetXPx + sak::ui::kUiIconSmall + sak::ui::kUiIconChevronGap +
                      sak::ui::kUiMenuChevronSize + kPaddedInsetXPx;
    QMenu menu;
    menu.addAction(QStringLiteral("Select all"));
    QToolButton button;
    button.setIcon(probeIcon());
    button.setIconSize(QSize(sak::ui::kUiIconSmall, sak::ui::kUiIconSmall));
    button.setPopupMode(QToolButton::InstantPopup);
    button.setMenu(&menu);
    button.setStyleSheet(style);
    button.setFixedSize(width, sak::ui::kUiButtonSizeInline);
    button.ensurePolished();
    QCOMPARE(sak::ui::buttonLabelKind(&button), sak::ui::ButtonLabelKind::IconAndChevron);
    QtLabelToolButton blank;
    blank.setStyleSheet(style);
    blank.setFixedSize(button.size());
    blank.ensurePolished();

    const LabelInk ink = measure(render(&button), render(&blank));
    QVERIFY2(ink.icon_first >= 0, "no icon drawn");
    QVERIFY2(ink.other_first >= 0, "no chevron drawn");
    const int inset = devicePx(kPaddedInsetXPx);
    const int right_gap = ink.width - 1 - ink.other_last;
    QVERIFY2(ink.icon_first >= inset && right_gap >= inset,
             qPrintable(QStringLiteral("icon ink %1 px from the left edge, chevron ink %2 px from "
                                       "the right edge, want >= %3 (device px)")
                            .arg(ink.icon_first)
                            .arg(right_gap)
                            .arg(inset)));
    // The probe icon is opaque to its edges; the chevron's box is centred on its ink.
    const double chevron_center = (ink.other_first + ink.other_last) / 2.0;
    const double box_right = chevron_center + (sak::ui::kUiMenuChevronSize * scale() / 2.0);
    const double left = ink.icon_first;
    const double right = ink.width - box_right;
    QVERIFY2(std::abs(left - right) <= std::ceil(scale()) + kChevronAntialiasPx,
             qPrintable(QStringLiteral("group margins %1 left, %2 right").arg(left).arg(right)));
}

void ButtonLabelLayoutTests::bareMenuButtonCentresItsChevron() {
    applyTheme(AppThemeMode::Light);
    QMenu menu;
    menu.addAction(QStringLiteral("Close pane"));
    QToolButton button;
    button.setPopupMode(QToolButton::InstantPopup);
    button.setMenu(&menu);
    button.setFixedSize(kMenuButtonHeightPx, kMenuButtonHeightPx);
    button.ensurePolished();
    QCOMPARE(sak::ui::buttonLabelKind(&button), sak::ui::ButtonLabelKind::ChevronOnly);
    QtLabelToolButton blank;
    blank.setFixedSize(button.size());
    blank.ensurePolished();

    const LabelInk ink = measure(render(&button), render(&blank));
    QVERIFY2(ink.other_first >= 0, "no chevron drawn");
    const int left = ink.other_first;
    const int right = ink.width - 1 - ink.other_last;
    const int top = ink.top;
    const int bottom = ink.height - 1 - ink.bottom;
    QVERIFY2(std::abs(left - right) <= std::ceil(scale()) + kChevronAntialiasPx,
             qPrintable(QStringLiteral("chevron margins %1 left, %2 right").arg(left).arg(right)));
    QVERIFY2(std::abs(top - bottom) <= std::ceil(scale()) + kChevronAntialiasPx,
             qPrintable(QStringLiteral("chevron margins %1 top, %2 bottom").arg(top).arg(bottom)));
}

void ButtonLabelLayoutTests::textMenuButtonEndsWithTheChevron_data() {
    QTest::addColumn<bool>("own_menu");
    QTest::addRow("setMenu") << false;
    QTest::addRow("opens its menu itself") << true;
}

/// "Regex Patterns" had a filled triangle in its text (owner, 2026-11-19: one chevron style,
/// outlined). A text menu button ends with the outlined chevron, vertically centred, clear of its
/// text, in its text's colour.
void ButtonLabelLayoutTests::textMenuButtonEndsWithTheChevron() {
    QFETCH(bool, own_menu);
    applyTheme(AppThemeMode::Light);
    QMenu menu;
    menu.addAction(QStringLiteral("Email address"));
    QPushButton button(QStringLiteral("Regex Patterns"));
    if (own_menu) {
        button.setProperty(sak::ui::kOpensMenuProperty, true);
    } else {
        button.setMenu(&menu);
    }
    button.setStyleSheet(sak::ui::kSecondaryButtonStyle);
    button.ensurePolished();
    button.resize(button.sizeHint());
    QCOMPARE(sak::ui::buttonLabelKind(&button), sak::ui::ButtonLabelKind::TextAndChevron);
    QtLabelPushButton blank;
    blank.setStyleSheet(sak::ui::kSecondaryButtonStyle);
    blank.ensurePolished();
    blank.resize(button.size());
    const QImage image = render(&button);
    const QImage empty = render(&blank);
    const LabelInk ink = measure(image, empty);
    QVERIFY(ink.other_first >= 0);
    const TrailingChevron chevron = measureTrailingChevron(image, empty, ink);

    QVERIFY2(chevron.text_last > ink.other_first, "no text before the chevron");
    QVERIFY2(chevron.first - chevron.text_last - 1 >= devicePx(sak::ui::kUiIconChevronGap),
             "chevron closer to the text than kUiIconChevronGap");
    QVERIFY2(ink.width - 1 - ink.other_last <=
                 devicePx(sak::ui::kSpacingTight + sak::ui::kSpacingTight),
             "chevron not at the button's end");
    const int above = chevron.top;
    const int below = image.height() - 1 - chevron.bottom;
    QVERIFY2(std::abs(above - below) <= std::ceil(scale()) + kChevronAntialiasPx,
             qPrintable(QStringLiteral("chevron %1 px from the top, %2 from the bottom")
                            .arg(above)
                            .arg(below)));
    // The chevron's strongest ink is the button's text colour.
    const QColor text = button.palette().color(QPalette::Active, QPalette::ButtonText);
    // At 12 px the outlined stroke is never a whole pixel wide, so its strongest pixel is a blend:
    // it must lie at least half way from the button's own colour there towards the text colour.
    QVERIFY2(distance(chevron.strongest.rgb(), text.rgb()) * 2 <=
                 distance(chevron.background.rgb(), text.rgb()),
             qPrintable(
                 QStringLiteral("chevron %1, text %2").arg(chevron.strongest.name(), text.name())));
}

void ButtonLabelLayoutTests::iconSitsOnTheTextsCapMiddle_data() {
    QTest::addColumn<QString>("label");
    QTest::addColumn<bool>("tool");
    QTest::addColumn<bool>("glyph");
    // Without descenders, and with them: the line box differs, the capitals do not. A one-colour
    // glyph goes through the tint, a tool button through its own paint; neither may move it.
    for (const char* label : {"Send", "Display", "Apply"}) {
        QTest::addRow("%s", label) << QString::fromLatin1(label) << false << false;
        QTest::addRow("%s glyph", label) << QString::fromLatin1(label) << false << true;
        QTest::addRow("%s tool button", label) << QString::fromLatin1(label) << true << false;
        QTest::addRow("%s tool button glyph", label) << QString::fromLatin1(label) << true << true;
    }
}

/// The owner (2026-11-19, the AI composer's Send): the icon looked taller than the text and the
/// button lopsided. The icon is no taller than the text's line, and its centre is on the text's
/// cap-height middle, measured on the label's first capital. The icon's pixels are where the
/// button differs from its twin with a transparent icon, so a glyph in the text's colour is found
/// as a magenta probe is; the text's are where the twin differs from an empty button.
void ButtonLabelLayoutTests::iconSitsOnTheTextsCapMiddle() {
    QFETCH(QString, label);
    QFETCH(bool, tool);
    QFETCH(bool, glyph);
    applyTheme(AppThemeMode::Light);
    const ButtonSpec spec{.tool = tool,
                          .text = label,
                          .style = tool ? QString() : sak::ui::kSecondaryButtonStyle};
    const auto button = makeButton(spec, glyph ? solidIcon(kGlyphSourceColor) : probeIcon());
    const auto twin = makeButton(spec, transparentIcon());
    twin->resize(button->size());
    std::unique_ptr<QAbstractButton> blank;
    if (tool) {
        blank = std::make_unique<QtLabelToolButton>();
    } else {
        blank = std::make_unique<QtLabelPushButton>();
    }
    blank->setStyleSheet(spec.style);
    blank->ensurePolished();
    blank->resize(button->size());
    const QImage image = render(button.get());
    const QImage text_only = render(twin.get());
    const QImage empty = render(blank.get());
    const LabelInk text = measure(text_only, empty);
    QVERIFY(text.other_first >= 0);

    int icon_top = -1;
    int icon_bottom = -1;
    int cap_top = -1;
    int cap_bottom = -1;
    const int cap_last =
        text.other_first +
        static_cast<int>(button->fontMetrics().horizontalAdvance(label.front()) * scale()) - 1;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (distance(image.pixel(x, y), text_only.pixel(x, y)) >= kInkThreshold) {
                include(icon_top, icon_bottom, y);
            }
            if (x >= text.other_first && x <= cap_last &&
                distance(text_only.pixel(x, y), empty.pixel(x, y)) >= kInkThreshold) {
                include(cap_top, cap_bottom, y);
            }
        }
    }
    QVERIFY2(icon_top >= 0, "no icon drawn");
    QVERIFY2(icon_bottom - icon_top + 1 <= std::ceil(button->fontMetrics().height() * scale()),
             "icon taller than the text's line");
    const double icon_middle = (icon_top + icon_bottom) / 2.0;
    const double cap_middle = (cap_top + cap_bottom) / 2.0;
    QVERIFY2(std::abs(icon_middle - cap_middle) <= std::ceil(scale()),
             qPrintable(QStringLiteral("%1: icon middle %2, cap middle %3 (device px)")
                            .arg(label)
                            .arg(icon_middle)
                            .arg(cap_middle)));
}

/// What tells a glyph from a drawing (button_label_layout.h): one neutral colour among the pixels
/// at least half opaque, its faint anti-aliased edge aside. A single saturated colour is no glyph.
void ButtonLabelLayoutTests::monochromeGlyphIsOneColour() {
    constexpr int kSide = 16;
    constexpr int kFaintAlpha = 60;
    constexpr int kWithinSpread = 8;
    const QColor source = QColor::fromRgba(kGlyphSourceColor);
    QImage glyph(kSide, kSide, QImage::Format_ARGB32);
    glyph.fill(source);
    QVERIFY(sak::ui::isMonochromeGlyph(glyph));

    QImage edged = glyph;
    edged.setPixelColor(0, 0, QColor(0, 0, 0xFF, kFaintAlpha));
    edged.setPixelColor(
        1, 0, QColor(source.red() + kWithinSpread, source.green(), source.blue() - kWithinSpread));
    QVERIFY2(sak::ui::isMonochromeGlyph(edged), "a faint edge or a rounded shade made two colours");

    QImage drawing = glyph;
    drawing.setPixelColor(kSide - 1, kSide - 1, QColor::fromRgba(kDrawingGreen));
    QVERIFY2(!sak::ui::isMonochromeGlyph(drawing), "a second colour passed for one");

    QImage nothing(kSide, kSide, QImage::Format_ARGB32);
    nothing.fill(Qt::transparent);
    QVERIFY2(!sak::ui::isMonochromeGlyph(nothing), "an empty drawing passed for a glyph");
    QVERIFY2(!sak::ui::isMonochromeGlyph(twoColourIcon().pixmap(kSide, kSide).toImage()),
             "the two-colour drawing passed for a glyph");

    QImage slate(kSide, kSide, QImage::Format_ARGB32);
    slate.fill(QColor::fromRgba(kSlateGlyphColor));
    QVERIFY2(sak::ui::isMonochromeGlyph(slate), "a slate text tone was taken for a colour");
    QImage semantic(kSide, kSide, QImage::Format_ARGB32);
    semantic.fill(QColor::fromRgba(kSemanticCyan));
    QVERIFY2(!sak::ui::isMonochromeGlyph(semantic),
             "a one-colour icon in a saturated colour passed for a neutral glyph");
}

void ButtonLabelLayoutTests::glyphIconTakesTheLabelColour_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("tool");
    QTest::addColumn<bool>("toned");
    QTest::addColumn<bool>("enabled");
    QTest::addColumn<QString>("label");
    for (const auto mode : {AppThemeMode::Light, AppThemeMode::Dark}) {
        for (const bool tool : {false, true}) {
            for (const bool toned : {false, true}) {
                for (const bool enabled : {true, false}) {
                    for (const QString& label : {QStringLiteral("Add Raw/Image"), QString()}) {
                        QTest::newRow(qPrintable(glyphRowName(mode, tool, toned, enabled, label)))
                            << static_cast<int>(mode) << tool << toned << enabled << label;
                    }
                }
            }
        }
    }
}

/// The owner (2026-11-20) saw a dim "Add" icon: the explorer's glyphs were drawn in the window's
/// text colour, dark slate on the theme's blue buttons. A one-colour glyph is drawn in its
/// button's text colour for the state (white on a toned button, the theme's text on a plain one,
/// the disabled text colour while disabled), laid out by the layout or left to Qt, and reads 3:1
/// on the button, or as the text does where the theme's disabled text is itself under 3:1.
void ButtonLabelLayoutTests::glyphIconTakesTheLabelColour() {
    QFETCH(int, mode);
    QFETCH(bool, tool);
    QFETCH(bool, toned);
    QFETCH(bool, enabled);
    QFETCH(QString, label);
    applyTheme(static_cast<AppThemeMode>(mode));
    QString style;
    if (!toned) {
        style = tool ? kPlainToolButtonStyle
                     : sak::ui::transparentHoverButtonStyle(sak::ui::kColorBgPageHover);
    } else if (!tool) {
        style = sak::ui::kPrimaryButtonStyle;
    }
    const ButtonSpec spec{.tool = tool, .text = label, .style = style, .enabled = enabled};
    const auto button = makeButton(spec, solidIcon(kGlyphSourceColor));
    const auto twin = makeButton(spec, transparentIcon());
    twin->resize(button->size());
    const QColor text = button->palette().color(enabled ? QPalette::Active : QPalette::Disabled,
                                                QPalette::ButtonText);
    if (toned && enabled) {
        QCOMPARE(text.name(), QString::fromLatin1(sak::ui::kColorButtonTextOnTone));
    }
    const GlyphReading glyph = readGlyph(render(button.get()),
                                         render(twin.get()),
                                         text,
                                         QApplication::palette().color(QPalette::Window));
    QVERIFY2(glyph.ink >= kLeastIconInk * scale() * scale(),
             qPrintable(QStringLiteral("%1 icon pixels").arg(glyph.ink)));
    QVERIFY2(glyph.in_label_color * kTenths >= glyph.ink * kMostOfTenths,
             qPrintable(QStringLiteral("%1 of %2 icon pixels in the text colour %3")
                            .arg(glyph.in_label_color)
                            .arg(glyph.ink)
                            .arg(text.name())));
    QVERIFY2(glyph.legible * kTenths >= glyph.ink * kMostOfTenths,
             qPrintable(QStringLiteral("%1 of %2 icon pixels at 3:1 (text %3)")
                            .arg(glyph.legible)
                            .arg(glyph.ink)
                            .arg(text.name())));
}

void ButtonLabelLayoutTests::multiColourIconKeepsItsColours_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<QString>("label");
    for (const auto mode : {AppThemeMode::Light, AppThemeMode::Dark}) {
        const char* theme = mode == AppThemeMode::Light ? "light" : "dark";
        QTest::addRow("%s icon and text", theme) << static_cast<int>(mode) << QStringLiteral("Add");
        QTest::addRow("%s icon only", theme) << static_cast<int>(mode) << QString();
    }
}

/// An app or brand icon, a colour illustration: a drawing of two colours is drawn in its own.
void ButtonLabelLayoutTests::multiColourIconKeepsItsColours() {
    QFETCH(int, mode);
    QFETCH(QString, label);
    applyTheme(static_cast<AppThemeMode>(mode));
    const auto button = makeButton({.text = label, .style = sak::ui::kPrimaryButtonStyle},
                                   twoColourIcon());
    const QImage image = render(button.get());
    int grey = 0;
    int green = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            grey += distance(image.pixel(x, y), kDrawingGrey) < kInkThreshold ? 1 : 0;
            green += distance(image.pixel(x, y), kDrawingGreen) < kInkThreshold ? 1 : 0;
        }
    }
    QVERIFY2(grey > 0 && green > 0,
             qPrintable(QStringLiteral("%1 grey and %2 green pixels").arg(grey).arg(green)));
}

void ButtonLabelLayoutTests::semanticColourIconKeepsItsColour_data() {
    QTest::addColumn<int>("mode");
    QTest::addColumn<bool>("toned");
    for (const auto mode : {AppThemeMode::Light, AppThemeMode::Dark}) {
        const char* theme = mode == AppThemeMode::Light ? "light" : "dark";
        QTest::addRow("%s plain", theme) << static_cast<int>(mode) << false;
        QTest::addRow("%s toned", theme) << static_cast<int>(mode) << true;
    }
}

/// Partition Manager's cyan undo and redo, a red or green status mark: an icon of one saturated
/// colour says something with it, and keeps it on a plain or a toned button; only a neutral glyph
/// takes the text's colour.
void ButtonLabelLayoutTests::semanticColourIconKeepsItsColour() {
    QFETCH(int, mode);
    QFETCH(bool, toned);
    applyTheme(static_cast<AppThemeMode>(mode));
    const QString style = toned ? sak::ui::kPrimaryButtonStyle
                                : sak::ui::transparentHoverButtonStyle(sak::ui::kColorBgPageHover);
    const auto button = makeButton({.text = QStringLiteral("Undo"), .style = style},
                                   solidIcon(kSemanticCyan));
    const QImage image = render(button.get());
    int cyan = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            cyan += distance(image.pixel(x, y), kSemanticCyan) < kInkThreshold ? 1 : 0;
        }
    }
    QVERIFY2(cyan * kTenths >= kLeastIconInk * scale() * scale() * kMostOfTenths,
             qPrintable(QStringLiteral("%1 cyan icon pixels").arg(cyan)));
}

// The three buttons the owner reported (2026-11-19), on their real wizard pages. Each is found
/// and, where its theme icon resolves (the native Windows platform; the offscreen platform has no
/// icon theme), laid out by the layout. With SAK_THEME_SCREENSHOT_DIR set, each is also saved
/// as Qt drew it (kLeftAlignedLabelProperty set: the layout leaves the label to Qt, as every
/// build before it did) and as the layout draws it, for review.
void ButtonLabelLayoutTests::theOwnersButtonsAreLaidOut() {
    const QString shots = qEnvironmentVariable("SAK_THEME_SCREENSHOT_DIR");
    constexpr int kPageWidth = 760;
    constexpr int kPageHeight = 560;
    constexpr int kShotMargin = 14;
    QVector<sak::UserProfile> users;
    sak::SmartFilter filter;
    for (const auto mode : {AppThemeMode::Light, AppThemeMode::Dark}) {
        applyTheme(mode);
        sak::UserProfileBackupSelectUsersPage select_users(users);
        sak::UserProfileBackupInstalledAppsPage installed_apps;
        sak::UserProfileBackupSmartFiltersPage smart_filters(filter);
        const std::array<std::pair<QWidget*, QString>, 3> pages{{
            {&select_users, QStringLiteral("Scan Users")},
            {&installed_apps, QStringLiteral("Scan Applications")},
            {&smart_filters, QStringLiteral("Reset to Defaults")},
        }};
        for (const auto& [page, label] : pages) {
            page->resize(kPageWidth, kPageHeight);
            page->show();
            QVERIFY(QTest::qWaitForWindowExposed(page));
            QPushButton* button = nullptr;
            for (QPushButton* candidate : page->findChildren<QPushButton*>()) {
                if (candidate->text() == label) {
                    button = candidate;
                }
            }
            QVERIFY2(button != nullptr, qPrintable(label + QStringLiteral(" not on its page")));
            if (!button->icon().isNull()) {
                QCOMPARE(sak::ui::buttonLabelKind(button), sak::ui::ButtonLabelKind::IconAndText);
            }
            if (shots.isEmpty()) {
                continue;
            }
            const QRect area =
                button->geometry().adjusted(-kShotMargin, -kShotMargin, kShotMargin, kShotMargin);
            const QString stem = QStringLiteral("%1-x%2-%3")
                                     .arg(mode == AppThemeMode::Dark ? "dark" : "light")
                                     .arg(scale())
                                     .arg(QString(label).replace(u' ', u'_'));
            for (const bool qt_label : {true, false}) {
                button->setProperty(sak::ui::kLeftAlignedLabelProperty, qt_label);
                button->repaint();
                QVERIFY(page->grab(area).save(
                    QDir(shots).filePath(stem + (qt_label ? QStringLiteral("-before.png")
                                                          : QStringLiteral("-after.png")))));
            }
            button->setProperty(sak::ui::kLeftAlignedLabelProperty, QVariant());
        }
    }
}

QTEST_MAIN(ButtonLabelLayoutTests)
#include "test_button_label_layout.moc"
