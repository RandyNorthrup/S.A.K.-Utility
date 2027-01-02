// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_preview_pages.cpp
/// @brief The Email Inspector's preview on the real UNTRUSTED web view (label web-runtime, needs a
///        loadable QtWebEngine): no web view until the first HTML message, images inlined within
///        the caps and text only past them, the page inert, the CSP first, nothing stripped
///        arriving, no channel, links asked about, a second message replacing the first, a busy
///        strip only after its delay, the ready timeout's Retry, the canvas white by pixel in both
///        themes, a clicked file: link refused, and form actions stripped.
///
/// Runs offscreen with the web host's fixture fonts, as a standard user (never S4U).

#include "sak/app_paths.h"
#include "sak/busy_feedback.h"
#include "sak/elevation_manager.h"
#include "sak/email_inspector_panel.h"
#include "sak/email_preview_pane.h"
#include "sak/email_preview_view_adapter.h"
#include "sak/email_safe_text_browser.h"
#include "sak/style_constants.h"
#include "sak/web_host_policy.h"
#include "sak/web_host_runtime.h"
#include "sak/windows11_theme.h"

#include "../support/pst_fixture.h"
#include "../support/shell_open_record.h"

#include <QAbstractButton>
#include <QApplication>
#include <QBuffer>
#include <QEventLoop>
#include <QFile>
#include <QFrame>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>
#include <QVBoxLayout>
#include <QWebEnginePage>
#include <QWebEngineScript>
#include <QWebEngineView>

#include <cstdio>

namespace {

using sak::email_preview::PreviewInput;

constexpr int kReadyTimeoutMs = 30'000;
constexpr int kScriptTimeoutMs = 5000;
constexpr int kSettleMs = 3000;
constexpr int kDialogPollMs = 20;
constexpr int kDialogTimeoutMs = 15'000;
constexpr int kWindowWidth = 900;
constexpr int kWindowHeight = 700;
constexpr int kNoiseSide = 290;  // a noise PNG this square is about 250 KiB
constexpr int kColorTolerance = 6;

QByteArray pngOf(const QImage& image) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

QByteArray solidPng(const QColor& color, int width = 60, int height = 40) {
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(color);
    return pngOf(image);
}

/// About 250 KiB of PNG that does not compress: well inside the 512 KiB per-image cap.
QByteArray noisePng(quint32 seed) {
    QImage image(kNoiseSide, kNoiseSide, QImage::Format_RGB32);
    QRandomGenerator random(seed);
    for (int y = 0; y < image.height(); ++y) {
        auto* line = reinterpret_cast<QRgb*>(image.scanLine(y));
        for (int x = 0; x < image.width(); ++x) {
            line[x] = random.generate() | 0xFF'00'00'00U;
        }
    }
    return pngOf(image);
}

QWebEngineView* engineView(const sak::EmailPreviewPane* pane) {
    // The web view lives in the pane once the first HTML message made it.
    return pane->findChild<QWebEngineView*>();
}

/// The color the view painted at (@p x, @p y) in device-independent pixels.
QColor pixelAt(const sak::EmailPreviewPane* pane, int x, int y) {
    const QImage image = engineView(pane)->grab().toImage();
    const qreal ratio = image.devicePixelRatio();
    return image.pixelColor(static_cast<int>(x * ratio), static_cast<int>(y * ratio));
}

bool closeTo(const QColor& seen, const QColor& wanted) {
    return qAbs(seen.red() - wanted.red()) <= kColorTolerance &&
           qAbs(seen.green() - wanted.green()) <= kColorTolerance &&
           qAbs(seen.blue() - wanted.blue()) <= kColorTolerance;
}

QVariant runInWorld(QWebEnginePage* page, const QString& script, quint32 world) {
    QVariant result;
    QEventLoop loop;
    page->runJavaScript(script, world, [&](const QVariant& value) {
        result = value;
        loop.quit();
    });
    QTimer::singleShot(kScriptTimeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    return result;
}

QVariant runInApplicationWorld(QWebEnginePage* page, const QString& script) {
    return runInWorld(page, script, QWebEngineScript::ApplicationWorld);
}

QString pageText(const sak::EmailPreviewPane* pane) {
    return runInApplicationWorld(engineView(pane)->page(),
                                 QStringLiteral("document.body.innerText"))
        .toString();
}

/// The document the view loaded, decoded from its data: URL.
QString loadedDocument(const sak::EmailPreviewPane* pane) {
    const QByteArray url = engineView(pane)->page()->url().toEncoded();
    const qsizetype comma = url.indexOf("base64,");
    if (comma < 0) {
        return {};
    }
    return QString::fromUtf8(QByteArray::fromBase64(url.mid(comma + 7)));
}

/// A pane in its own shown window, as the Email Inspector holds it.
struct Host {
    std::unique_ptr<QWidget> window;
    sak::EmailPreviewPane* pane{nullptr};
};

Host makeHost() {
    Host host;
    host.window = std::make_unique<QWidget>();
    host.window->resize(kWindowWidth, kWindowHeight);
    auto* layout = new QVBoxLayout(host.window.get());
    host.pane = new sak::EmailPreviewPane(QStringLiteral("Select an email"), host.window.get());
    layout->addWidget(host.pane);
    host.window->show();
    return host;
}

QPoint centreOf(QWebEnginePage* page, const QString& element_id) {
    const QJsonObject rect =
        QJsonDocument::fromJson(
            runInApplicationWorld(page,
                                  QStringLiteral("JSON.stringify(document.getElementById('%1')"
                                                 ".getBoundingClientRect())")
                                      .arg(element_id))
                .toString()
                .toUtf8())
            .object();
    return {
        rect.value(QStringLiteral("x")).toInt() + rect.value(QStringLiteral("width")).toInt() / 2,
        rect.value(QStringLiteral("y")).toInt() + rect.value(QStringLiteral("height")).toInt() / 2};
}

void clickElement(const sak::EmailPreviewPane* pane, const QString& element_id) {
    QWebEngineView* view = engineView(pane);
    const QPoint centre = centreOf(view->page(), element_id);
    QTest::mouseClick(view->focusProxy(), Qt::LeftButton, Qt::NoModifier, centre);
}

class MessageBoxAnswerer : public QObject {
public:
    explicit MessageBoxAnswerer(QMessageBox::StandardButton answer) : m_answer(answer) {
        m_timer.setInterval(kDialogPollMs);
        connect(&m_timer, &QTimer::timeout, this, [this]() { answerIfOpen(); });
        m_timer.start();
        QTimer::singleShot(kDialogTimeoutMs, &m_timer, &QTimer::stop);
    }
    bool seen{false};
    QString title;
    QString text;

private:
    void answerIfOpen() {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box == nullptr) {
            return;
        }
        m_timer.stop();
        seen = true;
        title = box->windowTitle();
        text = box->text();
        if (QAbstractButton* button = box->button(m_answer)) {
            button->click();
        } else {
            box->reject();
        }
    }
    QMessageBox::StandardButton m_answer;
    QTimer m_timer;
};

/// A mail whose four images sit at known places on a white page.
PreviewInput fourImageMail() {
    PreviewInput input;
    input.body_html = QStringLiteral(
        "<div style=\"margin:0\">"
        "<img src=\"cid:green@test\" style=\"position:absolute;left:10px;top:10px\">"
        "<img src=\"cid:red@test\" style=\"position:absolute;left:80px;top:10px\">"
        "<img src=\"cid:blue@test\" style=\"position:absolute;left:150px;top:10px\">"
        "<img src=\"cid:yellow@test\" style=\"position:absolute;left:220px;top:10px\">"
        "<p style=\"position:absolute;top:80px\">message text</p></div>");
    input.cid_images.insert(QStringLiteral("<green@test>"), solidPng(QColor(0, 200, 0)));
    input.cid_images.insert(QStringLiteral("<red@test>"), solidPng(QColor(200, 0, 0)));
    input.cid_images.insert(QStringLiteral("<blue@test>"), solidPng(QColor(0, 0, 200)));
    input.cid_images.insert(QStringLiteral("<yellow@test>"), solidPng(QColor(200, 200, 0)));
    return input;
}

/// @p count noise images (about 250 KiB each) after one green marker image, and @p padding
/// characters of text.
PreviewInput heavyMail(int count, qsizetype padding) {
    PreviewInput input;
    QString html = QStringLiteral(
        "<img src=\"cid:marker@test\" style=\"position:absolute;left:10px;top:10px\">");
    input.cid_images.insert(QStringLiteral("<marker@test>"), solidPng(QColor(0, 200, 0)));
    for (int i = 0; i < count; ++i) {
        const QString id = QStringLiteral("noise%1@test").arg(i);
        html += QStringLiteral("<img src=\"cid:%1\" width=\"1\" height=\"1\">").arg(id);
        input.cid_images.insert(QLatin1Char('<') + id + QLatin1Char('>'),
                                noisePng(static_cast<quint32>(i + 1)));
    }
    html += QStringLiteral("<p style=\"position:absolute;top:80px\">message text</p><p>") +
            QString(padding, QLatin1Char('x')) + QStringLiteral("</p>");
    input.body_html = html;
    input.body_plain = QStringLiteral("The sender's own words.");
    return input;
}

}  // namespace

class EmailPreviewPagesTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void theWebViewIsMadeOnlyOnFirstPreview();
    void normalEmailShowsItsImages();
    void theDarkThemeStillPaintsMailOnWhite();
    void aLongEmailHasTheAppsOwnScrollBar();
    void justUnderTheDocumentLimitStillShowsImages();
    void overTheImageCapIsTextOnlyWithTheNotice();
    void anInertEmailStaysInert();
    void theCspMetaIsFirstInTheHead();
    void strippedMarkupNeverArrives();
    void theContentViewHasNoChannel();
    void aClickedLinkIsAskedAbout();
    void aClickedInternationalLinkShowsItsPunycode();
    void aClickedFileLinkIsRefusedWithAReason();
    void aSecondMessageReplacesTheFirst();
    void theReadyTimeoutOffersRetry();
    void theBusyStripWaitsForItsDelay();

private:
    /// Shows @p input and waits for the view's own load; false when it never came.
    static bool showAndWait(sak::EmailPreviewPane* pane, const PreviewInput& input);
};

bool EmailPreviewPagesTests::showAndWait(sak::EmailPreviewPane* pane, const PreviewInput& input) {
    pane->showMessage(input);
    if (!pane->m_view) {
        return false;
    }
    QSignalSpy ready(pane->m_view.get(), &sak::EmailPreviewView::contentReady);
    return ready.wait(kReadyTimeoutMs) || !ready.isEmpty();
}

void EmailPreviewPagesTests::theWebViewIsMadeOnlyOnFirstPreview() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("store.pst"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(sak::pst_fixture::buildHnidCellTcStore());
    file.close();

    sak::EmailInspectorPanel panel;
    panel.resize(kWindowWidth, kWindowHeight);
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.m_controller->openFile(path);
    QTRY_COMPARE_WITH_TIMEOUT(panel.m_controller->currentState(),
                              EmailInspectorController::State::Idle,
                              kReadyTimeoutMs);
    // The Email Inspector open, a store open, nothing selected: no web view is made. (That no
    // WebEngine DLL is loaded either is test_email_preview_loading's: this program links
    // QtWebEngine to reach the page.)
    QVERIFY(panel.m_preview->m_view == nullptr);

    sak::PstItemDetail mail;
    mail.item_type = sak::EmailItemType::Email;
    mail.body_html = QStringLiteral("<p>first</p>");
    panel.displayItemDetail(mail);
    QVERIFY(panel.m_preview->m_view != nullptr);
    QSignalSpy ready(panel.m_preview->m_view.get(), &sak::EmailPreviewView::contentReady);
    QVERIFY(ready.wait(kReadyTimeoutMs));
    QVERIFY(ready.first().at(0).toBool());
}

void EmailPreviewPagesTests::normalEmailShowsItsImages() {
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, fourImageMail()));
    QVERIFY(host.pane->m_notice->isHidden());
    // All four carried images were inlined into the one document as data: URIs.
    const QString document = loadedDocument(host.pane);
    QCOMPARE(document.count(QStringLiteral("src=\"data:image/png;base64,")), 4);
    QVERIFY(!document.contains(QStringLiteral("cid:")));
    QTest::qWait(kSettleMs);
    QVERIFY(closeTo(pixelAt(host.pane, 40, 30), QColor(0, 200, 0)));
    QVERIFY(closeTo(pixelAt(host.pane, 110, 30), QColor(200, 0, 0)));
    QVERIFY(closeTo(pixelAt(host.pane, 180, 30), QColor(0, 0, 200)));
    QVERIFY(closeTo(pixelAt(host.pane, 250, 30), QColor(200, 200, 0)));
    QVERIFY(closeTo(pixelAt(host.pane, 600, 400), QColor(255, 255, 255)));
}

void EmailPreviewPagesTests::theDarkThemeStillPaintsMailOnWhite() {
    sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Dark);
    const auto restore =
        qScopeGuard([] { sak::ui::applyWindows11Theme(*qApp, sak::ui::AppThemeMode::Light); });
    PreviewInput input;
    input.body_html = QStringLiteral("<p>no colours of its own</p>");
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, input));
    QTest::qWait(kSettleMs);
    QVERIFY(closeTo(pixelAt(host.pane, 600, 400), QColor(255, 255, 255)));
}

// A long email had Chromium's thick gray bar with a filled triangle at either end beside S.A.K.'s
// thin ones (screen check, 2027-01-01).
void EmailPreviewPagesTests::aLongEmailHasTheAppsOwnScrollBar() {
    Host host = makeHost();
    PreviewInput input;
    input.body_html = QStringLiteral("<div style=\"height: 5000px\">long</div>");
    QVERIFY(showAndWait(host.pane, input));
    const QString bar =
        QStringLiteral("String(window.innerWidth - document.documentElement.clientWidth)");
    QTRY_COMPARE_WITH_TIMEOUT(runInApplicationWorld(engineView(host.pane)->page(), bar).toString(),
                              QString::number(sak::ui::kUiScrollBarThickness),
                              kReadyTimeoutMs);
}

void EmailPreviewPagesTests::justUnderTheDocumentLimitStillShowsImages() {
    // Four images of about 250 KiB (under 1 MiB together) and text, so the one data: document
    // comes close to the 2 MiB a data: URL may hold without passing it.
    const PreviewInput base = heavyMail(4, 0);
    const auto size_of = [](const PreviewInput& input) {
        const auto shown =
            sak::web_host::inlineContentDocument(sak::email_preview::buildContent(input));
        return shown ? shown->url.toEncoded().size() : qsizetype{-1};
    };
    const qsizetype base_size = size_of(base);
    QVERIFY(base_size > 0);
    const qsizetype room = sak::web_host::kMaxDataDocumentUrlChars - base_size;
    QVERIFY2(room > 0, qPrintable(QString::number(base_size)));
    // base64 turns 3 bytes into 4 characters; keep 2 KiB of margin under the limit.
    const PreviewInput input = heavyMail(4, (room - 2048) * 3 / 4);
    const qsizetype size = size_of(input);
    QVERIFY2(size > sak::web_host::kMaxDataDocumentUrlChars - 8192 &&
                 size <= sak::web_host::kMaxDataDocumentUrlChars,
             qPrintable(QString::number(size)));

    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, input));
    QVERIFY(!pageText(host.pane).startsWith(QStringLiteral("Images too large")));
    QVERIFY(loadedDocument(host.pane).contains(QStringLiteral("src=\"data:image/png;base64,")));
    QTest::qWait(kSettleMs);
    QVERIFY(closeTo(pixelAt(host.pane, 40, 30), QColor(0, 200, 0)));
}

void EmailPreviewPagesTests::overTheImageCapIsTextOnlyWithTheNotice() {
    // Five images of about 250 KiB: past 1 MiB of images, so the email is shown as text only,
    // never refused and never opened anywhere else.
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, heavyMail(5, 0)));
    QTest::qWait(kSettleMs);
    const QString text = pageText(host.pane);
    QVERIFY2(text.startsWith(
                 QStringLiteral("Images too large to preview: this email is shown as text only.")),
             qPrintable(text.left(200)));
    QVERIFY2(text.contains(QStringLiteral("The sender's own words.")), qPrintable(text.left(400)));
    QVERIFY(!loadedDocument(host.pane).contains(QStringLiteral("data:image/")));
}

void EmailPreviewPagesTests::anInertEmailStaysInert() {
    PreviewInput input;
    input.body_html = QStringLiteral(
        "<html><head><title>inert</title>"
        "<meta http-equiv=\"refresh\" content=\"1;url=https://example.invalid/refresh\"></head>"
        "<body><img id=\"r\" src=\"https://192.0.2.1/remote.png\" width=\"10\" height=\"10\">"
        "<script>document.title = 'script ran';</script>"
        "<form id=\"f\" action=\"https://example.invalid/post\" method=\"post\">"
        "<input name=\"a\" value=\"b\"></form>"
        "<a id=\"w\" href=\"#\" onclick=\"window.open('https://example.invalid/popup')\">w</a>"
        "</body></html>");
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, input));
    QWebEnginePage* page = engineView(host.pane)->page();
    const QUrl loaded = page->url();
    QTest::qWait(kSettleMs);
    QCOMPARE(page->url(), loaded);
    QCOMPARE(runInApplicationWorld(page, QStringLiteral("document.title")).toString(),
             QStringLiteral("inert"));
    // The remote image was never fetched (the CSP allows data: images only).
    QCOMPARE(runInApplicationWorld(page,
                                   QStringLiteral("document.getElementById('r').naturalWidth"))
                 .toInt(),
             0);
    runInApplicationWorld(
        page, QStringLiteral("var f = document.getElementById('f'); if (f) f.submit(); 1"));
    MessageBoxAnswerer none(QMessageBox::No);
    clickElement(host.pane, QStringLiteral("w"));
    QTest::qWait(kSettleMs);
    // href="#" moves within the same document (a fragment); the page never leaves it.
    QCOMPARE(page->url().adjusted(QUrl::RemoveFragment), loaded);
}

void EmailPreviewPagesTests::theCspMetaIsFirstInTheHead() {
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, fourImageMail()));
    const QString document = loadedDocument(host.pane);
    // The loaded document starts with the host's head, whose first element is the CSP meta.
    const QString head = QString::fromUtf8(sak::web_host::contentDocumentHead());
    QVERIFY2(document.startsWith(head), qPrintable(document.left(400)));
    const QString meta =
        QString::fromUtf8(sak::web_host::cspMetaElement(sak::web_host::untrustedCsp()));
    QCOMPARE(document.indexOf(meta), document.indexOf(QStringLiteral("<head>")) + 6);
    const QString csp = sak::web_host::untrustedCsp();
    QVERIFY2(csp.contains(QStringLiteral("default-src 'none'")), qPrintable(csp));
    QVERIFY2(csp.contains(QStringLiteral("img-src data:")), qPrintable(csp));
    QVERIFY2(csp.contains(QStringLiteral("form-action 'none'")), qPrintable(csp));
    QVERIFY2(csp.contains(QStringLiteral("base-uri 'none'")), qPrintable(csp));
}

void EmailPreviewPagesTests::strippedMarkupNeverArrives() {
    PreviewInput input;
    input.body_html = QStringLiteral(
        "<head><meta http-equiv=\"Content-Security-Policy\" content=\"img-src *\">"
        "<meta http-equiv=\"refresh\" content=\"0;url=https://example.invalid/\">"
        "<base href=\"https://example.invalid/\"><link rel=\"stylesheet\" "
        "href=\"https://example.invalid/s.css\">"
        "</head><body onload=\"x()\"><SCRIPT>bad()</SCRIPT><object data=\"x\"></object>"
        "<embed src=\"x\"><iframe src=\"https://example.invalid/\"></iframe>"
        "<form action=\"https://example.invalid/post\"><input>"
        "<button formaction=\"https://example.invalid/b\">b</button></form>"
        "<p onclick=\"y()\">kept text</p></body>");
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, input));
    const QString document = loadedDocument(host.pane);
    QVERIFY2(document.contains(QStringLiteral("kept text")), qPrintable(document));
    QCOMPARE(document.count(QStringLiteral("http-equiv"), Qt::CaseInsensitive), 1);
    for (const char* banned : {"<script",
                               "<base",
                               "<link",
                               "<object",
                               "<embed",
                               "<iframe",
                               "onload",
                               "onclick",
                               "action=",
                               "formaction=",
                               "img-src *"}) {
        QVERIFY2(!document.contains(QLatin1String(banned), Qt::CaseInsensitive),
                 qPrintable(QStringLiteral("%1 arrived: %2").arg(QLatin1String(banned), document)));
    }
}

void EmailPreviewPagesTests::theContentViewHasNoChannel() {
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, fourImageMail()));
    QWebEnginePage* page = engineView(host.pane)->page();
    QVERIFY(page->webChannel() == nullptr);
    for (const quint32 world :
         {quint32{QWebEngineScript::ApplicationWorld}, quint32{QWebEngineScript::UserWorld}}) {
        QCOMPARE(runInWorld(page, QStringLiteral("typeof qt"), world).toString(),
                 QStringLiteral("undefined"));
    }
}

void EmailPreviewPagesTests::aClickedLinkIsAskedAbout() {
    PreviewInput input;
    input.body_html = QStringLiteral(
        "<a id=\"l\" href=\"https://example.invalid/clicked?x=1\" "
        "style=\"display:block;width:200px;height:40px\">link</a>");
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, input));
    sak::test_support::ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(sak::test_support::recordShellOpens(record));

    MessageBoxAnswerer no(QMessageBox::No);
    clickElement(host.pane, QStringLiteral("l"));
    QTRY_VERIFY_WITH_TIMEOUT(no.seen, kDialogTimeoutMs);
    QVERIFY2(no.text.contains(QStringLiteral("https://example.invalid/clicked?x=1")),
             qPrintable(no.text));
    QVERIFY(record.addresses.isEmpty());

    MessageBoxAnswerer yes(QMessageBox::Yes);
    clickElement(host.pane, QStringLiteral("l"));
    QTRY_VERIFY_WITH_TIMEOUT(yes.seen, kDialogTimeoutMs);
    QTRY_COMPARE_WITH_TIMEOUT(record.addresses.size(), 1, kDialogTimeoutMs);
    QCOMPARE(record.addresses.first(), QStringLiteral("https://example.invalid/clicked?x=1"));
    QCOMPARE(record.directories.first(), QStringList{sak::app_paths::childWorkingDirectory()});
    // The page itself never left.
    QVERIFY(engineView(host.pane)->page()->url().scheme() == QLatin1String("data"));
}

void EmailPreviewPagesTests::aClickedInternationalLinkShowsItsPunycode() {
    PreviewInput input;
    input.body_html = QStringLiteral(
        "<a id=\"l\" href=\"https://xn--bcher-kva.example/\" "
        "style=\"display:block;width:200px;height:40px\">books</a>");
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, input));
    MessageBoxAnswerer no(QMessageBox::No);
    clickElement(host.pane, QStringLiteral("l"));
    QTRY_VERIFY_WITH_TIMEOUT(no.seen, kDialogTimeoutMs);
    QVERIFY2(no.text.contains(QStringLiteral("xn--bcher-kva.example")), qPrintable(no.text));
    QVERIFY2(no.text.contains(QStringLiteral("b") + QChar(0x00FC) + QStringLiteral("cher.example")),
             qPrintable(no.text));
}

void EmailPreviewPagesTests::aClickedFileLinkIsRefusedWithAReason() {
    PreviewInput input;
    input.body_html = QStringLiteral(
        "<a id=\"l\" href=\"file:///C:/Windows/notepad.exe\" "
        "style=\"display:block;width:200px;height:40px\">run</a>");
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, input));
    sak::test_support::ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(sak::test_support::recordShellOpens(record));
    MessageBoxAnswerer ok(QMessageBox::Ok);
    clickElement(host.pane, QStringLiteral("l"));
    QTRY_VERIFY_WITH_TIMEOUT(ok.seen, kDialogTimeoutMs);
    QCOMPARE(ok.title, QStringLiteral("Link Not Opened"));
    QVERIFY2(ok.text.contains(QStringLiteral("\"file:\"")), qPrintable(ok.text));
    QVERIFY(record.addresses.isEmpty());
}

void EmailPreviewPagesTests::aSecondMessageReplacesTheFirst() {
    PreviewInput first;
    first.body_html = QStringLiteral("<p>first message</p>");
    PreviewInput second;
    second.body_html = QStringLiteral("<p>second message</p>");
    Host host = makeHost();
    QVERIFY(showAndWait(host.pane, first));
    const QUrl first_url = engineView(host.pane)->page()->url();
    QVERIFY(showAndWait(host.pane, second));
    QTRY_VERIFY_WITH_TIMEOUT(pageText(host.pane).contains(QStringLiteral("second message")),
                             kReadyTimeoutMs);
    // The first document's one-shot allowance was used (or revoked): loading it again is refused.
    engineView(host.pane)->page()->setUrl(first_url);
    QTest::qWait(kSettleMs);
    QVERIFY(pageText(host.pane).contains(QStringLiteral("second message")));
}

void EmailPreviewPagesTests::theReadyTimeoutOffersRetry() {
    Host host = makeHost();
    PreviewInput input;
    input.body_html = QStringLiteral("<p>retry me</p>");
    host.pane->showMessage(input);
    QVERIFY(host.pane->m_awaiting_ready);
    // As if the view had not loaded within kReadyTimeoutMs.
    host.pane->onReadyTimeout();
    QVERIFY(host.pane->m_stack->currentWidget() == host.pane->m_error_page);
    QCOMPARE(host.pane->m_error_label->text(),
             QStringLiteral("The message preview did not start in time."));
    QCOMPARE(host.pane->m_retry_button->minimumHeight(), sak::email_preview::kButtonHeight);
    QCOMPARE(host.pane->m_retry_button->maximumHeight(), sak::email_preview::kButtonHeight);
    host.pane->m_retry_button->click();
    QVERIFY(host.pane->m_view != nullptr);
    QSignalSpy ready(host.pane->m_view.get(), &sak::EmailPreviewView::contentReady);
    QVERIFY(ready.wait(kReadyTimeoutMs));
    QVERIFY(host.pane->m_stack->currentWidget() == host.pane->m_frame);
    // Once loaded, nothing is still waiting to report a timeout.
    QVERIFY(!host.pane->m_ready_timer->isActive());
    QVERIFY(!host.pane->m_awaiting_ready);
}

void EmailPreviewPagesTests::theBusyStripWaitsForItsDelay() {
    Host host = makeHost();
    PreviewInput input;
    input.body_html = QStringLiteral("<p>busy</p>");
    host.pane->showMessage(input);
    QVERIFY(!host.pane->m_busy->isBusy());
    QVERIFY(host.pane->m_busy_delay->isActive());
    QCOMPARE(host.pane->m_busy_delay->interval(), sak::email_preview::kBusyDelayMs);
    // As if the first preview were still starting after the delay.
    host.pane->onBusyDelay();
    QVERIFY(host.pane->m_busy->isBusy());
    QSignalSpy ready(host.pane->m_view.get(), &sak::EmailPreviewView::contentReady);
    QVERIFY(ready.wait(kReadyTimeoutMs));
    QVERIFY(!host.pane->m_busy->isBusy());
    // A delay that ends after the page is ready shows nothing.
    host.pane->onBusyDelay();
    QVERIFY(!host.pane->m_busy->isBusy());
}

int main(int argc, char** argv) {
    const auto prepared =
        sak::WebHostRuntime::prepareBeforeApplication(sak::ElevationManager::isElevated());
    if (!prepared) {
        std::fprintf(stderr, "web host not prepared: %s\n", qPrintable(prepared.error()));
        return 1;
    }
    sak::app_paths::captureChildWorkingDirectory();
    QApplication app(argc, argv);
    if (!sak::app_paths::initializeDataRoot() || !sak::app_paths::establishSessionTempDirectory()) {
        std::fprintf(stderr, "no data folder or run folder\n");
        return 1;
    }
    sak::ui::applyWindows11Theme(app, sak::ui::AppThemeMode::Light);
    EmailPreviewPagesTests test;
    const int result = QTest::qExec(&test, argc, argv);
    sak::app_paths::removeSessionTempDirectory();
    return result;
}

#include "test_email_preview_pages.moc"
