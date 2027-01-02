// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_wifi_manager_panel.cpp
/// @brief Unit tests for WifiManagerPanel::buildWindowsScript SSID injection safety

#include "sak/button_label_layout.h"
#include "sak/detachable_log_window.h"
#include "sak/field_height_policy.h"
#include "sak/panel_chrome.h"
#include "sak/process_runner.h"
#include "sak/style_constants.h"
#include "sak/thread_custody.h"
#include "sak/wifi_manager_panel.h"
#include "sak/windows11_theme.h"

#include "../support/junction_fixture.h"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QHeaderView>
#include <QIcon>
#include <QImage>
#include <QJsonDocument>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QScopeGuard>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolButton>
#include <QtTest/QtTest>

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <optional>

using namespace sak;

namespace {

QPushButton* buttonNamed(const QWidget& owner, const QString& name) {
    for (auto* button : owner.findChildren<QPushButton*>()) {
        if (button->accessibleName() == name || button->text() == name) {
            return button;
        }
    }
    return nullptr;
}

/// What one page of a QR dialog shows: whether Cancel sits right of the action, which buttons are
/// primary, and the Browse button's style.
struct QrButtonRow {
    bool cancel_last{false};
    QStringList primary;
    QString browse_style;
};

QrButtonRow readQrButtonRow(QWidget* dialog, const QString& action) {
    QrButtonRow row;
    QPushButton* action_button = nullptr;
    QPushButton* cancel = nullptr;
    for (auto* button : dialog->findChildren<QPushButton*>()) {
        if (!button->isVisibleTo(dialog)) {
            continue;
        }
        if (button->styleSheet() == sak::ui::kPrimaryButtonStyle) {
            row.primary.append(button->text());
        }
        if (button->text() == action) {
            action_button = button;
        } else if (button->text() == QStringLiteral("Cancel")) {
            cancel = button;
        } else if (button->text() == QStringLiteral("Browse...")) {
            row.browse_style = button->styleSheet();
        }
    }
    row.cancel_last = action_button != nullptr && cancel != nullptr &&
                      cancel->mapTo(dialog, QPoint()).x() >
                          action_button->mapTo(dialog, QPoint()).x();
    return row;
}

/// The dialog's Location header option is a check box, as the formats beside it, and no slider
/// switch is in the dialog: the Log switch is the only one (owner, 2026-11-19).
bool locationHeaderIsACheckBox(const QDialog* dialog) {
    bool box = false;
    for (const QCheckBox* check : dialog->findChildren<QCheckBox*>()) {
        box = box || check->text() == QStringLiteral("Location header");
    }
    return box && dialog->findChildren<sak::LogToggleSwitch*>().isEmpty();
}

/// Presses Generate QR Code and hands the dialog it opens to @p inspect, inside its own loop.
void inspectQrDialog(const WifiManagerPanel& panel, const std::function<void(QDialog*)>& inspect) {
    bool seen = false;
    QTimer::singleShot(1, qApp, [&seen, inspect]() {
        auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr) {
            return;
        }
        seen = true;
        inspect(dialog);
        dialog->reject();
    });
    QPushButton* generate = buttonNamed(panel, QStringLiteral("Generate QR Code"));
    QVERIFY(generate != nullptr);
    generate->click();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::MetaCall);
    QVERIFY(seen);
}

/// A channel sum this far between the button drawn with its icon and without it is the icon's ink.
constexpr int kIconInkThreshold = 60;
/// A pixel of an icon's own drawing at least half opaque is its ink.
constexpr int kIconDrawingInkAlpha = 128;

/// The tool button named @p name outside the saved-networks table (whose rows have eye buttons of
/// their own).
QToolButton* formToolButtonNamed(const QWidget& owner, const QString& name) {
    for (auto* button : owner.findChildren<QToolButton*>()) {
        bool in_table = false;
        for (const QWidget* up = button->parentWidget(); up != nullptr; up = up->parentWidget()) {
            in_table = in_table || qobject_cast<const QTableWidget*>(up) != nullptr;
        }
        if (!in_table && button->accessibleName() == name) {
            return button;
        }
    }
    return nullptr;
}

/// @p widget drawn on its own, through the same style and button painter. Not the window's area at
/// its place: for the previous and next buttons, at the right end of the search row inside the
/// panel's scroll area, that area came back the same with and without the icon (the show-password
/// button's did not), so it was not the button's drawing.
QImage grabWidget(QWidget& widget) {
    return widget.grab().toImage().convertToFormat(QImage::Format_ARGB32);
}

/// Where @p with differs from @p without: the icon's ink, the frame and fill being the same.
QRect differenceBounds(const QImage& with, const QImage& without) {
    QRect bounds;
    for (int y = 0; y < with.height(); ++y) {
        for (int x = 0; x < with.width(); ++x) {
            const QRgb shown = with.pixel(x, y);
            const QRgb bare = without.pixel(x, y);
            const int distance = std::abs(qRed(shown) - qRed(bare)) +
                                 std::abs(qGreen(shown) - qGreen(bare)) +
                                 std::abs(qBlue(shown) - qBlue(bare));
            if (distance > kIconInkThreshold) {
                bounds |= QRect(x, y, 1, 1);
            }
        }
    }
    return bounds;
}

/// The box of @p drawing's (an icon's own pixmap) ink pixels; null for none.
QRect drawingInkBounds(const QImage& drawing) {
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

/// What is wrong with an icon-only button on a field's row: it is exactly the kUiFieldHeight
/// square, has a tooltip and an accessible name, and draws its icon whole (its ink no smaller than
/// its drawing's, give or take the faint edge) and centered within 1 px both ways, measured against
/// where the icon's own drawing has ink. The ink is what changes when the icon is taken away, so
/// the toned fill's gradient and the border are not counted.
QStringList fieldRowIconButtonProblems(QToolButton& button) {
    QStringList wrong;
    const QString name = button.accessibleName();
    if (button.size() != QSize(ui::kUiFieldHeight, ui::kUiFieldHeight)) {
        wrong << QStringLiteral("%1 is %2 x %3 px, not %4 square")
                     .arg(name)
                     .arg(button.width())
                     .arg(button.height())
                     .arg(ui::kUiFieldHeight);
    }
    if (name.trimmed().isEmpty() || button.toolTip().trimmed().isEmpty()) {
        wrong << QStringLiteral("a field-row icon button has no accessible name or tooltip");
    }
    button.clearFocus();
    const qreal dpr = button.devicePixelRatio();
    const QIcon icon = button.icon();
    const QImage with = grabWidget(button);
    button.setIcon(QIcon());
    const QImage without = grabWidget(button);
    button.setIcon(icon);
    const QRect drawn = differenceBounds(with, without);
    const QImage drawing =
        icon.pixmap(button.iconSize(), dpr).toImage().convertToFormat(QImage::Format_ARGB32);
    const QRect glyph = drawingInkBounds(drawing);
    if (drawn.isNull() || glyph.isNull()) {
        return wrong << QStringLiteral("%1 draws no icon").arg(name);
    }
    const auto centre = [](int first, int last) {
        return (first + last + 1) / 2.0;
    };
    const double off_x =
        centre(drawn.left(), drawn.right()) -
        (((with.width() - drawing.width()) / 2.0) + centre(glyph.left(), glyph.right()));
    const double off_y =
        centre(drawn.top(), drawn.bottom()) -
        (((with.height() - drawing.height()) / 2.0) + centre(glyph.top(), glyph.bottom()));
    if (std::abs(off_x) > dpr || std::abs(off_y) > dpr) {
        wrong << QStringLiteral("%1: icon %2, %3 px off center")
                     .arg(name)
                     .arg(off_x / dpr)
                     .arg(off_y / dpr);
    }
    const int edge = static_cast<int>(std::ceil(dpr));
    if (drawn.width() < glyph.width() - edge || drawn.height() < glyph.height() - edge) {
        wrong << QStringLiteral("%1: icon ink %2 x %3, its drawing's %4 x %5: clipped or shrunk")
                     .arg(name)
                     .arg(drawn.width())
                     .arg(drawn.height())
                     .arg(glyph.width())
                     .arg(glyph.height());
    }
    return wrong;
}

}  // namespace

class WifiManagerPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void savedNetworksShowNoRowNumbers();
    void normalSsidProducesScript();
    void percentSsidIsDoubled();
    void ampersandSsidIsCaretEscaped();
    void quoteSsidIsRejected();
    void controlCharSsidIsRejected();
    void envVarSsidNotExpandedInConnect();
    void jsonWriteFailsClosedOnShortWrite();
    void networkTableIsNeverWrittenThroughAJunction();
    void installRefusesIncompleteRows();
    void deleteSelectedNeedsASelectedRow();
    void thePasswordRowLinesUpWithTheOthers();
    void anEmptyTableSaysHowToFillIt();
    void qrDialogsPutCancelLastWithOnePrimaryButton();
    void teardownLeavesAStuckProfileInstallToCustody();
    void theActionsAreInTheFooterRow();
    void theShareButtonsWaitForANetwork();
    void fieldRowIconButtonsAreFieldHeightSquares();
};

// Owner (2026-11-21, lane L14b's icon-button report): an icon-only button on a single-line field's
// row is the kUiFieldHeight square, with a tooltip and an accessible name. The previous and next
// match buttons beside the search field and the show-password button beside the password field
// took the field's height but kept the theme's padding, 49 x 32. With the application's button
// and field policies under the real theme in both themes (and again at scale 1.5 as
// test_wifi_manager_panel_icons_scaled): each is exactly 32 x 32, named, its icon whole and
// centered (fieldRowIconButtonProblems).
void WifiManagerPanelTests::fieldRowIconButtonsAreFieldHeightSquares() {
    // As initializeAppTheme installs them for the application, without its saved preference.
    static bool installed = false;
    if (!installed) {
        ui::installButtonLabelLayout(*qApp);
        ui::installFieldHeightPolicy(*qApp);
        installed = true;
    }
    const auto restore =
        qScopeGuard([] { ui::applyWindows11Theme(*qApp, ui::AppThemeMode::Light); });
    for (const auto mode : {ui::AppThemeMode::Light, ui::AppThemeMode::Dark}) {
        ui::applyWindows11Theme(*qApp, mode);
        const QString which = mode == ui::AppThemeMode::Dark ? QStringLiteral("dark theme: ")
                                                             : QStringLiteral("light theme: ");
        WifiManagerPanel panel;
        panel.resize(1280, 800);
        panel.show();
        QVERIFY(QTest::qWaitForWindowExposed(&panel));
        QStringList wrong;
        for (const QString& name : {QStringLiteral("Previous search match"),
                                    QStringLiteral("Next search match"),
                                    QStringLiteral("Toggle password visibility")}) {
            QToolButton* button = formToolButtonNamed(panel, name);
            QVERIFY2(button != nullptr && button->isVisible(), qPrintable(which + name));
            wrong << fieldRowIconButtonProblems(*button);
        }
        QVERIFY2(wrong.isEmpty(), qPrintable(which + wrong.join(QStringLiteral("; "))));
    }
}

// Generate QR Code, the two scripts and Scan Known Networks sat in a row of their own at the
// panel's foot, over the Network Management page's Log footer row: a second footer row (owner,
// 2026-11-19). They are in that row, the tools first and Generate QR Code its primary.
void WifiManagerPanelTests::theActionsAreInTheFooterRow() {
    WifiManagerPanel panel;
    const PanelChrome* chrome = PanelChrome::find(&panel);
    QVERIFY(chrome != nullptr);
    QVERIFY(chrome->footerActions() != nullptr);
    const auto expect = [&panel, chrome](const QString& name, FooterRole role) {
        const QPushButton* button = buttonNamed(panel, name);
        QVERIFY2(button != nullptr, qPrintable(name));
        const QVariant placed = button->property(sak::kFooterRoleProperty);
        QVERIFY2(placed.isValid(), qPrintable(name + QStringLiteral(" is not in the footer")));
        QCOMPARE(placed.toInt(), static_cast<int>(role));
        QVERIFY2(chrome->footerActions()->isAncestorOf(button), qPrintable(name));
    };
    expect(QStringLiteral("Generate Windows Script"), FooterRole::Action);
    expect(QStringLiteral("Generate macOS Profile"), FooterRole::Action);
    expect(QStringLiteral("Scan Known Networks"), FooterRole::Action);
    expect(QStringLiteral("Generate QR Code"), FooterRole::Primary);
}

// With no network typed or checked, the buttons that share one were live and only said so when
// pressed (screen check, 2027-01-01).
void WifiManagerPanelTests::theShareButtonsWaitForANetwork() {
    WifiManagerPanel panel;
    const QStringList sharing{QStringLiteral("Generate QR Code"),
                              QStringLiteral("Generate Windows Script"),
                              QStringLiteral("Generate macOS Profile"),
                              QStringLiteral("Connect with Phone/Tablet")};
    const auto live = [&panel](const QStringList& names) {
        QStringList enabled;
        for (const QString& name : names) {
            const QPushButton* button = buttonNamed(panel, name);
            if (button == nullptr || button->isEnabled()) {
                enabled << (button == nullptr ? name + QStringLiteral(" missing") : name);
            }
        }
        return enabled;
    };
    const QStringList add{QStringLiteral("Add to Table")};
    QCOMPARE(live(sharing + add), QStringList());
    panel.m_ssid_input->setText(QStringLiteral("   "));
    QCOMPARE(live(sharing + add), QStringList());
    panel.m_ssid_input->setText(QStringLiteral("Example-Guest"));
    QCOMPARE(live(sharing + add), sharing + add);

    buttonNamed(panel, QStringLiteral("Add to Table"))->click();
    QCOMPARE(panel.m_network_table->rowCount(), 1);
    panel.m_ssid_input->clear();
    QCOMPARE(live(sharing + add), QStringList());
    panel.m_network_table->item(0, 0)->setCheckState(Qt::Checked);
    QCOMPARE(live(sharing + add), sharing);
}

// Review 3 (X10): the QR dialogs put Cancel before Next, Generate and Batch Generate, where every
// other dialog puts it last, and Browse was a second primary button beside Generate. Owner
// (2026-11-19): plain "Back" and "Next", no "<" or ">", and Location header a check box.
void WifiManagerPanelTests::qrDialogsPutCancelLastWithOnePrimaryButton() {
    WifiManagerPanel panel;
    QLineEdit* ssid = nullptr;
    for (auto* edit : panel.findChildren<QLineEdit*>()) {
        if (edit->accessibleName() == QStringLiteral("Network SSID")) {
            ssid = edit;
        }
    }
    QVERIFY(ssid != nullptr);
    ssid->setText(QStringLiteral("Example-Guest"));

    QrButtonRow format_page;
    QrButtonRow output_page;
    bool single_header_box = false;
    inspectQrDialog(panel, [&](QDialog* dialog) {
        auto* pages = dialog->findChild<QStackedWidget*>();
        QVERIFY(pages != nullptr);
        single_header_box = locationHeaderIsACheckBox(dialog);
        format_page = readQrButtonRow(dialog, QStringLiteral("Next"));
        pages->setCurrentIndex(1);
        dialog->layout()->activate();
        output_page = readQrButtonRow(dialog, QStringLiteral("Generate"));
    });
    QVERIFY(format_page.cancel_last);
    QVERIFY(single_header_box);
    QCOMPARE(format_page.primary, QStringList{QStringLiteral("Next")});
    QVERIFY(output_page.cancel_last);
    QCOMPARE(output_page.primary, QStringList{QStringLiteral("Generate")});
    QCOMPARE(output_page.browse_style, QString(sak::ui::kSecondaryButtonStyle));

    // Two ticked rows take the batch dialog.
    QPushButton* add = buttonNamed(panel, QStringLiteral("Add to Table"));
    QVERIFY(add != nullptr);
    add->click();
    ssid->setText(QStringLiteral("Example-Office"));
    add->click();
    QTableWidget* table = nullptr;
    for (auto* candidate : panel.findChildren<QTableWidget*>()) {
        if (candidate->accessibleName() == QStringLiteral("Saved Wi-Fi Networks Table")) {
            table = candidate;
        }
    }
    QVERIFY(table != nullptr);
    QCOMPARE(table->rowCount(), 2);
    for (int row = 0; row < table->rowCount(); ++row) {
        QVERIFY(table->item(row, 0) != nullptr);
        table->item(row, 0)->setCheckState(Qt::Checked);
    }
    QrButtonRow batch;
    bool batch_header_box = false;
    inspectQrDialog(panel, [&](QDialog* dialog) {
        batch_header_box = locationHeaderIsACheckBox(dialog);
        batch = readQrButtonRow(dialog, QStringLiteral("Batch Generate"));
    });
    QVERIFY(batch_header_box);
    QVERIFY(batch.cancel_last);
    QCOMPARE(batch.browse_style, QString(sak::ui::kSecondaryButtonStyle));
    // Batch Generate starts disabled, until a folder is chosen; it is still the one primary.
    QCOMPARE(batch.primary, QStringList{QStringLiteral("Batch Generate")});
}

// Review 2: the Password field stood 10 px in from the fields above and below it, its label riding
// above it, because its row kept a layout's own margins.
void WifiManagerPanelTests::thePasswordRowLinesUpWithTheOthers() {
    WifiManagerPanel panel;
    panel.resize(1280, 800);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    QLineEdit* ssid = nullptr;
    QLineEdit* password = nullptr;
    for (auto* edit : panel.findChildren<QLineEdit*>()) {
        if (edit->accessibleName() == QStringLiteral("Network SSID")) {
            ssid = edit;
        } else if (edit->accessibleName() == QStringLiteral("Network Password")) {
            password = edit;
        }
    }
    QVERIFY(ssid != nullptr && password != nullptr);
    QCOMPARE(password->mapTo(&panel, QPoint(0, 0)).x(), ssid->mapTo(&panel, QPoint(0, 0)).x());
}

// Review 2 (F35): the empty Saved Networks table said nothing.
void WifiManagerPanelTests::anEmptyTableSaysHowToFillIt() {
    WifiManagerPanel panel;
    QTableWidget* table = nullptr;
    for (auto* candidate : panel.findChildren<QTableWidget*>()) {
        if (candidate->accessibleName() == QStringLiteral("Saved Wi-Fi Networks Table")) {
            table = candidate;
        }
    }
    QVERIFY(table != nullptr);
    const QLabel* empty = table->viewport()->findChild<QLabel*>();
    QVERIFY(empty != nullptr);
    QVERIFY2(empty->text().startsWith(QStringLiteral("No networks yet.")),
             qPrintable(empty->text()));
}

// A benign SSID yields a runnable script with the base64 profile and netsh call.
void WifiManagerPanelTests::normalSsidProducesScript() {
    const QString script = WifiManagerPanel::buildWindowsScript("MyNetwork", "pw", "WPA2", false);
    QVERIFY(!script.isEmpty());
    // netsh is invoked by its absolute System32 path (anti-hijack), so match the
    // command + args rather than a bare "netsh" token.
    QVERIFY(
        script.contains(QStringLiteral("\"%SystemRoot%\\System32\\netsh.exe\" wlan add profile")));
    QVERIFY(script.contains(
        QStringLiteral("\"%SystemRoot%\\System32\\netsh.exe\" wlan connect name=\"MyNetwork\"")));
}

// P-W10 (SSID injection): '%' must be doubled so it is not expanded as an
// environment variable when the generated .cmd runs.
void WifiManagerPanelTests::percentSsidIsDoubled() {
    const QString script = WifiManagerPanel::buildWindowsScript("Net%PATH%", "pw", "WPA2", false);
    QVERIFY(!script.isEmpty());
    QVERIFY(script.contains(QStringLiteral("Net%%PATH%%")));
    QVERIFY(!script.contains(QStringLiteral("Net%PATH%")));  // raw form must never appear
}

// Caret metacharacters stay neutralized with a leading '^'.
void WifiManagerPanelTests::ampersandSsidIsCaretEscaped() {
    const QString script = WifiManagerPanel::buildWindowsScript("A&B|C", "pw", "WPA2", false);
    QVERIFY(!script.isEmpty());
    QVERIFY(script.contains(QStringLiteral("A^&B^|C")));
}

// A double quote would break out of the quoted netsh argument: fail closed.
void WifiManagerPanelTests::quoteSsidIsRejected() {
    const QString script =
        WifiManagerPanel::buildWindowsScript("Evil\" & calc & \"", "pw", "WPA2", false);
    QVERIFY(script.isEmpty());
}

// Control characters break the .cmd line structure: fail closed.
void WifiManagerPanelTests::controlCharSsidIsRejected() {
    QVERIFY(WifiManagerPanel::buildWindowsScript("Net\nrogue", "pw", "WPA2", false).isEmpty());
    QVERIFY(WifiManagerPanel::buildWindowsScript(QStringLiteral("Net\rX"), "pw", "WPA2", false)
                .isEmpty());
}

// The connect line must not carry an expandable env-var reference either.
void WifiManagerPanelTests::envVarSsidNotExpandedInConnect() {
    const QString script = WifiManagerPanel::buildWindowsScript("%COMSPEC%", "pw", "WPA2", false);
    QVERIFY(!script.isEmpty());
    QVERIFY(script.contains(QStringLiteral("name=\"%%COMSPEC%%\"")));
    QVERIFY(!script.contains(QStringLiteral("name=\"%COMSPEC%\"")));
}

// Fail-closed rule: the credential-table JSON write reports success only when
// every byte landed AND the atomic commit succeeded. A short write or a failed
// commit must never be reported as success (a truncated credential table).
void WifiManagerPanelTests::jsonWriteFailsClosedOnShortWrite() {
    // Full write + successful commit -> success.
    QVERIFY(WifiManagerPanel::jsonWriteSucceeded(128, 128, true));
    // Short write (partial byte count) -> failure regardless of commit flag.
    QVERIFY(!WifiManagerPanel::jsonWriteSucceeded(64, 128, true));
    QVERIFY(!WifiManagerPanel::jsonWriteSucceeded(64, 128, false));
    // Full byte count but the commit failed -> failure.
    QVERIFY(!WifiManagerPanel::jsonWriteSucceeded(128, 128, false));
    // QIODevice::write returns -1 on error -> failure.
    QVERIFY(!WifiManagerPanel::jsonWriteSucceeded(-1, 128, true));
}

// What a security label MEANS is no longer decided here. This panel used to carry its own
// resolver, and it disagreed with the shared one on the panel's OWN default label: it tested for
// "WPA3" before "WPA", so "WPA/WPA2/WPA3" -- the first entry in the panel's security combo, and
// therefore the setting every network gets unless the technician changes it -- resolved to a
// WPA3SAE-ONLY profile, which cannot associate with a WPA2-only access point and is rejected
// outright by pre-1903 Windows. Resolution now happens once, in sak::addWifiProfileWindows, whose
// own test pins every mapping including that combined label.
//
// What remains the panel's own rule is whether a ROW is complete enough to install at all.
void WifiManagerPanelTests::installRefusesIncompleteRows() {
    const auto row = [](const QString& ssid, const QString& security) {
        WifiManagerPanel::WifiConfig cfg;
        cfg.ssid = ssid;
        cfg.security = security;
        return cfg;
    };

    // A complete row is NOT refused -- without this the assertions below would pass just as
    // happily against a rule that refused everything.
    QCOMPARE(WifiManagerPanel::wifiProfileInstallRefusal(
                 row(QStringLiteral("Lab"), QStringLiteral("WPA/WPA2/WPA3"))),
             QString());

    QVERIFY(!WifiManagerPanel::wifiProfileInstallRefusal(
                 row(QString(), QStringLiteral("WPA/WPA2/WPA3")))
                 .isEmpty());
    QVERIFY(!WifiManagerPanel::wifiProfileInstallRefusal(
                 row(QStringLiteral("   "), QStringLiteral("WPA/WPA2/WPA3")))
                 .isEmpty());

    // An EMPTY security label is refused HERE, even though the shared installer would read it as
    // "caller did not specify, use the interoperable default". That default is right for the
    // assistant's connect_wifi, where security is an optional argument; it is wrong for this
    // table, where every row has a security column, so an empty one means the row is malformed.
    QVERIFY(!WifiManagerPanel::wifiProfileInstallRefusal(row(QStringLiteral("Lab"), QString()))
                 .isEmpty());
    QVERIFY(!WifiManagerPanel::wifiProfileInstallRefusal(
                 row(QStringLiteral("Lab"), QStringLiteral("  ")))
                 .isEmpty());

    // The two refusals name different causes, so a log line says which field was missing.
    QVERIFY(WifiManagerPanel::wifiProfileInstallRefusal(
                row(QString(), QStringLiteral("WPA/WPA2/WPA3"))) !=
            WifiManagerPanel::wifiProfileInstallRefusal(row(QStringLiteral("Lab"), QString())));
}

// UI review F20: the danger button was enabled with an empty table and nothing selected.
void WifiManagerPanelTests::deleteSelectedNeedsASelectedRow() {
    WifiManagerPanel panel;
    QPushButton* remove = nullptr;
    for (QPushButton* button : panel.findChildren<QPushButton*>()) {
        if (button->accessibleName() == QStringLiteral("Delete Selected Networks")) {
            remove = button;
        }
    }
    QVERIFY(remove != nullptr);
    QVERIFY(!remove->isEnabled());
    QTableWidget* table = nullptr;
    for (QTableWidget* candidate : panel.findChildren<QTableWidget*>()) {
        if (candidate->selectionBehavior() == QAbstractItemView::SelectRows &&
            candidate->selectionMode() == QAbstractItemView::ExtendedSelection) {
            table = candidate;
        }
    }
    QVERIFY(table != nullptr);
    table->insertRow(0);
    for (int column = 0; column < table->columnCount(); ++column) {
        table->setItem(0, column, new QTableWidgetItem(QStringLiteral("Cafe")));
    }
    QVERIFY(!remove->isEnabled());
    table->selectRow(0);
    QVERIFY(remove->isEnabled());
    table->clearSelection();
    QVERIFY(!remove->isEnabled());
}

// UI review F42: only this table showed row numbers, "1", "2", beside its rows.
void WifiManagerPanelTests::savedNetworksShowNoRowNumbers() {
    WifiManagerPanel panel;
    QTableWidget* table = nullptr;
    for (QTableWidget* candidate : panel.findChildren<QTableWidget*>()) {
        if (candidate->accessibleName() == QStringLiteral("Saved Wi-Fi Networks Table")) {
            table = candidate;
        }
    }
    QVERIFY(table != nullptr);
    QVERIFY(table->verticalHeader()->isHidden());
}

// The panel's destructor waited on the GUI thread for an "add to Windows profiles" install that
// was still in a netsh call. A call that does not return now leaves teardown at once: the task
// stops before its next profile and stays, with the flag it reads, in custody until it returns.
void WifiManagerPanelTests::teardownLeavesAStuckProfileInstallToCustody() {
    constexpr qint64 kSafetyMs = 60'000;
    constexpr int kEnterTimeoutMs = 60'000;
    constexpr int kReapTimeoutMs = 60'000;
    struct Facts {
        std::atomic<bool> entered{false};
        std::atomic<bool> may_return{false};
        std::atomic<bool> returned{false};
        std::atomic<int> adds{0};
    };
    const auto facts = std::make_shared<Facts>();
    // netsh wlan add profile that does not return until the test lets it.
    const sak::ScopedProcessFaultInjector stuck_netsh(
        [facts](const QString&, const QStringList& args) -> std::optional<sak::ProcessResult> {
            if (!args.contains(QStringLiteral("wlan")) || !args.contains(QStringLiteral("add"))) {
                return std::nullopt;
            }
            facts->adds.fetch_add(1);
            facts->entered.store(true);
            QElapsedTimer safety;
            safety.start();
            while (!facts->may_return.load() && safety.elapsed() < kSafetyMs) {
                QThread::msleep(5);
            }
            facts->returned.store(true);
            return sak::ProcessResult{};
        });
    auto panel = std::make_unique<WifiManagerPanel>();
    WifiManagerPanel::WifiConfig first;
    first.ssid = QStringLiteral("L2-Lab-A");
    first.password = QStringLiteral("not-a-real-key");
    first.security = QStringLiteral("WPA/WPA2/WPA3");
    WifiManagerPanel::WifiConfig second = first;
    second.ssid = QStringLiteral("L2-Lab-B");
    panel->startAddToWindowsProfiles({first, second});
    QTRY_VERIFY_WITH_TIMEOUT(facts->entered.load(), kEnterTimeoutMs);

    const int custody_before = sak::ThreadCustody::retainedCount();
    panel.reset();
    QVERIFY2(!facts->returned.load(), "teardown waited for the netsh call in flight");
    QCOMPARE(sak::ThreadCustody::retainedCount(), custody_before + 1);

    facts->may_return.store(true);
    QTRY_COMPARE_WITH_TIMEOUT(sak::ThreadCustody::retainedCount(), custody_before, kReapTimeoutMs);
    // The cancel set at teardown stopped the install before the second profile.
    QCOMPARE(facts->adds.load(), 1);
}

// F-L4-3 (RELEASE_READINESS item 14): Save Table and Save Checked into a folder planted as a
// junction land nothing where it points (the table, with its passwords, was written with
// QSaveFile, which followed the junction).
void WifiManagerPanelTests::networkTableIsNeverWrittenThroughAJunction() {
    WifiManagerPanel panel;
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString canary = temp.filePath(QStringLiteral("canary"));
    const QString canary_name = QStringLiteral("canary.txt");
    const QByteArray canary_bytes = QByteArrayLiteral("the canary must survive");
    QVERIFY(sak::test::createCanary(canary, canary_name, canary_bytes));
    const QString link = temp.filePath(QStringLiteral("tables"));
    QVERIFY(sak::test::createJunction(link, canary));

    QVERIFY(!panel.writeNetworksJson(link + QStringLiteral("/networks.json"), {}));
    QVERIFY(sak::test::canaryIntact(canary, canary_name, canary_bytes));
    QCOMPARE(QDir(canary).entryList(QDir::Files | QDir::Hidden | QDir::System),
             QStringList{canary_name});

    // An ordinary folder still gets the table.
    const QString plain = temp.filePath(QStringLiteral("networks.json"));
    QVERIFY(panel.writeNetworksJson(plain, {}));
    QFile written(plain);
    QVERIFY(written.open(QIODevice::ReadOnly));
    QVERIFY(QJsonDocument::fromJson(written.readAll()).isArray());
}

QTEST_MAIN(WifiManagerPanelTests)
#include "test_wifi_manager_panel.moc"
