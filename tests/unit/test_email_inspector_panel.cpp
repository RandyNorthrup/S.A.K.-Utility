// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_email_inspector_panel.cpp
/// @brief Email Inspector search: what the technician asked for is searched, and what it finds
///        reaches the screen.

#include "sak/app_paths.h"
#include "sak/email_inspector_panel.h"
#include "sak/email_preview_pane.h"
#include "sak/email_safe_text_browser.h"
#include "sak/panel_chrome.h"
#include "sak/style_constants.h"
#include "sak/view_empty_state.h"

#include "../support/pst_fixture.h"
#include "../support/shell_open_record.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QFile>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QScopeGuard>
#include <QSplitter>
#include <QTableWidget>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest/QtTest>

namespace {

constexpr int kOpenTimeoutMs = 30'000;
constexpr int kSearchTimeoutMs = 30'000;
constexpr int kDialogPollMs = 20;
constexpr int kDialogTimeoutMs = 10'000;
constexpr uint64_t kNoSuchFolder = 0x1234;

/// Answers the next message box with @p answer and records what it said and how.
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
    Qt::TextFormat format{Qt::AutoText};
    Qt::TextInteractionFlags flags;
    QMessageBox::StandardButton default_button{QMessageBox::NoButton};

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
        format = box->textFormat();
        flags = box->textInteractionFlags();
        default_button = box->standardButton(box->defaultButton());
        QAbstractButton* button = box->button(m_answer);
        if (button != nullptr) {
            button->click();
        } else {
            box->reject();
        }
    }
    QMessageBox::StandardButton m_answer;
    QTimer m_timer;
};

/// The host b(U+00FC)cher.example, written without a non-ASCII byte in the source.
QString buecherHost() {
    return QStringLiteral("b") + QChar(0x00FC) + QStringLiteral("cher.example");
}

/// Mail-file text that would render as bold text and fetch an image if read as markup.
const QString kHostileText = QStringLiteral("<b>x</b><img src=http://192.0.2.1/t.png>");

/// What Qt shows for @p text in a widget whose text format is @p format: AutoText reads text that
/// looks like markup as rich text, as QLabel, QMessageBox and QToolTip all do.
QString shownAs(const QString& text, Qt::TextFormat format) {
    QTextDocument document;
    if (format == Qt::RichText || (format == Qt::AutoText && Qt::mightBeRichText(text))) {
        document.setHtml(text);
    } else {
        document.setPlainText(text);
    }
    return document.toPlainText();
}

QByteArray mailboxBytes() {
    QByteArray content;
    content += "From a@example.com Mon Jan  1 00:00:00 2024\r\n";
    content += "From: Sender One <a@example.com>\r\n";
    content += "To: Zebra Recipient <zebracontact@example.com>\r\n";
    content += "Subject: Reaches the zebra person\r\n";
    content += "Date: Mon, 1 Jan 2024 12:00:00 +0000\r\n";
    content += "\r\n";
    content += "Plain body.\r\n";
    content += "\r\n";
    content += "From b@example.com Mon Jan  2 00:00:00 2024\r\n";
    content += "From: Sender Two <b@example.com>\r\n";
    content += "To: Someone <someone@example.com>\r\n";
    content += "Subject: Carries a file\r\n";
    content += "Date: Tue, 2 Jan 2024 12:00:00 +0000\r\n";
    content += "MIME-Version: 1.0\r\n";
    content += "Content-Type: multipart/mixed; boundary=\"BOUND\"\r\n";
    content += "\r\n";
    content += "--BOUND\r\n";
    content += "Content-Type: text/plain; charset=UTF-8\r\n";
    content += "\r\n";
    content += "Body text.\r\n";
    content += "--BOUND\r\n";
    content += "Content-Type: application/octet-stream; name=\"quarterly.bin\"\r\n";
    content += "Content-Transfer-Encoding: base64\r\n";
    content += "Content-Disposition: attachment; filename=\"quarterly.bin\"\r\n";
    content += "\r\n";
    content += "SGVsbG8gQXR0YWNo\r\n";
    content += "--BOUND--\r\n";
    return content;
}

bool writeBytes(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
}

/// The panel's status in the main window's status bar (its PanelChrome primary).
QString panelStatus(const sak::EmailInspectorPanel& panel) {
    const auto* chrome = sak::PanelChrome::find(&panel);
    return chrome != nullptr ? chrome->primary() : QString();
}

/// The item list's count, the "items" secondary of the panel's status section.
QString itemCount(const sak::EmailInspectorPanel& panel) {
    const auto* chrome = sak::PanelChrome::find(&panel);
    if (chrome == nullptr) {
        return {};
    }
    for (const sak::StatusSecondaryItem& item : chrome->secondaries()) {
        if (item.key == QStringLiteral("items")) {
            return item.text;
        }
    }
    return {};
}

QStringList columnTexts(const QTableWidget& table, int column) {
    QStringList texts;
    for (int row = 0; row < table.rowCount(); ++row) {
        const QTableWidgetItem* item = table.item(row, column);
        texts << (item != nullptr ? item->text() : QString());
    }
    return texts;
}

/// Answers the next QInputDialog, recording its title. Polls, because the dialog runs its own
/// nested event loop inside the call that opened it.
class InputDialogAnswerer : public QObject {
public:
    explicit InputDialogAnswerer(QString answer, bool accept = true)
        : m_answer(std::move(answer)), m_accept(accept) {
        m_timer.setInterval(kDialogPollMs);
        connect(&m_timer, &QTimer::timeout, this, [this]() { answerIfOpen(); });
        m_timer.start();
        QTimer::singleShot(kDialogTimeoutMs, &m_timer, &QTimer::stop);
    }
    QString title;
    bool seen{false};

private:
    void answerIfOpen() {
        auto* dialog = qobject_cast<QInputDialog*>(QApplication::activeModalWidget());
        if (dialog == nullptr) {
            return;
        }
        m_timer.stop();
        seen = true;
        title = dialog->windowTitle();
        dialog->setTextValue(m_answer);
        dialog->done(m_accept ? QDialog::Accepted : QDialog::Rejected);
    }
    QString m_answer;
    bool m_accept;
    QTimer m_timer;
};

}  // namespace

class EmailInspectorPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void panelSearchCoversRecipientsAndAttachmentNames();
    void searchCriteriaScopesOnlyWhenAFolderIsGiven();
    void resultsAreListedSoTheyCanBeOpened();
    void aSearchThatFindsNothingSaysSo();
    void leavingTheResultsForAFolderListsThatFolder();
    void searchInFolderSearchesOnlyThatFolder();
    void searchInFolderCancelledSearchesNothing();
    void searchInFolderWithNoFolderIdAsksNothing();
    void folderMenuItemOpensTheScopedSearch();

    void filtersStartOffAndOutOfTheWay();
    void anAttachmentFilterNarrowsTheRibbonSearch();
    void aDateFilterNarrowsTheRibbonSearch();
    void filtersApplyInSearchInThisFolder();
    void filtersAloneListWhatTheyMatch();
    void noTextAndNoFilterSearchesNothing();
    void anMboxSaysItHoldsOnlyEmail();
    void aCancelledFolderSearchWithFiltersSearchesNothing();
    void clearAndClosingTurnFiltersOff();
    // UI review F11, F12: ribbon labels sized 9 px instead of 9 pt, and a second "Email Tools"
    // header under the one Email Tools already shows above its sub-tabs.
    void ribbonLabelsAreNoteSized();
    void thePanelHasNoHeaderOfItsOwn();
    // Capture notes item 16: the ribbon's Attachments button and the detail pane's Attachments tab
    // had one accessible name.
    void noButtonSharesItsNameWithATab();
    // UI review F46: the Folders pane's right edge was at 267 px with search results listed and at
    // 321 px with a message open, because the Items pane's count text set its narrowest width.
    void theFoldersPaneKeepsItsWidthWhateverTheCountSays();
    // Review 4 (Y20): the status bar said "3 hits" beside the list's "3 search results", and
    // "1 hits" for one.
    void aFinishedSearchCountsResultsAsTheListDoes();
    // Review 5 (Z20): the pager's ">" sat 120 px from its "<", with the page between them in the
    // middle of the pane, and the list's sort arrow stood over the check-box column.
    void thePagerArrowsSitTogetherAndNoArrowIsOnTheChecks();
    // L13: a status row ("Ready", a progress bar, Stop) and a row of Save Selected Email and two
    // Log-style switches sat under the panes. The status and the item count are the panel's
    // status-bar section, the progress is the main window's bar, and the controls are in the
    // Email page's Log footer row, the preview options as check boxes.
    void theStatusAndControlsAreInThePageChrome();
    // The panel's status line colored a failed export and an error red, a canceled search and
    // an export with notes orange; in the status bar each keeps its color (sak::StatusTone).
    void aWarningOrAnErrorKeepsItsStatusColour();
    // Sweep S6: the status read a store's own display name as rich text.
    void theStatusLineShowsTheStoreNameAsWritten();
    // Sweep S7: a search hit's tooltip read the folder path from the mail file as rich text.
    void aSearchHitsTooltipShowsTheFolderAsWritten();
    // The message preview (docs/WEB_HOST_PLAN.md, UNTRUSTED): without the web host, text only.
    void withoutTheWebHostTheEmailIsTextOnly();
    void anUnavailableWebHostRunsNoWebCode();
    // A link from an email opens only after the person says yes, and only a web or mail link.
    void aLinkOpensOnlyAfterYes();
    // W-D9: a mail link said Yes to opens in the child working directory, through the mail helper.
    void aMailLinkOpensInTheChildWorkingDirectory();
    // W-D9: a scheme the person was never asked about reaches no shell, even if handed over.
    void anUnaskedSchemeNeverReachesTheShell();
    void aDeclinedLinkOpensNothing();
    void aLinkThatDoesNotOpenSaysWhy();
    void aRefusedLinkSaysWhyAndOpensNothing();
    void anInternationalLinkShowsItsPunycode();
    // Sweep S4: the sticky note's card escapes the note's own text.
    void aStickyNoteShowsItsTextAsWritten();
    // The first preview builds no web view until a message needs one.
    void openingThePanelMakesNoWebView();
    // L14b: the ribbon's buttons and the pager's arrows stand kSpacingSmall (6 px) apart.
    void theButtonRowsLeaveSixPixelGaps();
    // A folder the mail file gives no name never shows a blank name: a top folder shows the
    // store's name (else its file name), a subfolder "(no name)" in italics.
    void aNamelessRootShowsTheStoreName();
    void aNamelessRootOfANamelessStoreShowsItsFileName();
    void aNamelessSubfolderSaysItHasNoName();
    // L14b: icons on the icon scale, the text preview on the type scale, every column resizable.
    void theEmailToolsFollowTheUiStandard();
    void theAttachmentsPageSaysNoneOnlyForAnEmail();

private:
    void openMailbox();
    void openStore();
    void runRibbonSearch(const QString& query);
    void waitForSearchToFinish();

    QTemporaryDir m_dir;
    std::unique_ptr<sak::EmailInspectorPanel> m_panel;
};

void EmailInspectorPanelTests::init() {
    QVERIFY(m_dir.isValid());
    m_panel = std::make_unique<sak::EmailInspectorPanel>();
}

void EmailInspectorPanelTests::cleanup() {
    m_panel.reset();
}

void EmailInspectorPanelTests::openMailbox() {
    const QString path = m_dir.filePath(QStringLiteral("mail.mbox"));
    QVERIFY(writeBytes(path, mailboxBytes()));
    m_panel->m_controller->openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(m_panel->m_search_edit->isEnabled(), kOpenTimeoutMs);
    QTRY_COMPARE_WITH_TIMEOUT(m_panel->m_controller->currentState(),
                              EmailInspectorController::State::Idle,
                              kOpenTimeoutMs);
}

void EmailInspectorPanelTests::openStore() {
    const QString path = m_dir.filePath(QStringLiteral("store.pst"));
    QVERIFY(writeBytes(path, sak::pst_fixture::buildHnidCellTcStore()));
    m_panel->m_controller->openFile(path);
    QTRY_VERIFY_WITH_TIMEOUT(m_panel->m_search_edit->isEnabled(), kOpenTimeoutMs);
    QTRY_COMPARE_WITH_TIMEOUT(m_panel->m_controller->currentState(),
                              EmailInspectorController::State::Idle,
                              kOpenTimeoutMs);
}

void EmailInspectorPanelTests::waitForSearchToFinish() {
    QTRY_COMPARE_WITH_TIMEOUT(m_panel->m_controller->currentState(),
                              EmailInspectorController::State::Idle,
                              kSearchTimeoutMs);
    QTRY_VERIFY_WITH_TIMEOUT(!itemCount(*m_panel).isEmpty(), kSearchTimeoutMs);
}

void EmailInspectorPanelTests::runRibbonSearch(const QString& query) {
    m_panel->m_search_edit->setText(query);
    m_panel->m_search_button->click();
    QCOMPARE(m_panel->m_controller->currentState(), EmailInspectorController::State::Searching);
    waitForSearchToFinish();
}

// The worker has always been able to search these two; the panel never asked it to.
void EmailInspectorPanelTests::panelSearchCoversRecipientsAndAttachmentNames() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    runRibbonSearch(QStringLiteral("zebracontact"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
    QCOMPARE(m_panel->m_item_list->item(0, sak::EmailInspectorPanel::ColSubject)->text(),
             QStringLiteral("Reaches the zebra person"));

    runRibbonSearch(QStringLiteral("quarterly.bin"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
    QCOMPARE(m_panel->m_item_list->item(0, sak::EmailInspectorPanel::ColSubject)->text(),
             QStringLiteral("Carries a file"));
}

void EmailInspectorPanelTests::searchCriteriaScopesOnlyWhenAFolderIsGiven() {
    const auto everywhere = sak::EmailInspectorPanel::searchCriteria(QStringLiteral("q"), 0);
    QCOMPARE(everywhere.folder_scope_id, uint64_t{0});
    QVERIFY(everywhere.search_subject);
    QVERIFY(everywhere.search_body);
    QVERIFY(everywhere.search_sender);
    QVERIFY(everywhere.search_recipients);
    QVERIFY(everywhere.search_attachment_names);

    const auto scoped = sak::EmailInspectorPanel::searchCriteria(QStringLiteral("q"), 42);
    QCOMPARE(scoped.folder_scope_id, uint64_t{42});
}

// The panel used to throw every hit away and print only a count: a search showed nothing a
// technician could open. Each hit is now a row, and clicking it opens that message.
void EmailInspectorPanelTests::resultsAreListedSoTheyCanBeOpened() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    runRibbonSearch(QStringLiteral("Carries"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
    const auto id = m_panel->itemIdForRow(0);
    QVERIFY(id.has_value());
    QCOMPARE(*id, uint64_t{1});
    QVERIFY2(itemCount(*m_panel).contains(QStringLiteral("1 search result")),
             qPrintable(itemCount(*m_panel)));
    QVERIFY(!itemCount(*m_panel).contains(QStringLiteral("1 search results")));
    QVERIFY(columnTexts(*m_panel->m_item_list, sak::EmailInspectorPanel::ColFrom)
                .first()
                .contains(QStringLiteral("Sender Two")));

    QSignalSpy opened(m_panel->m_controller.get(),
                      &EmailInspectorController::mboxMessageDetailLoaded);
    m_panel->onItemListCellClicked(0, sak::EmailInspectorPanel::ColSubject);
    QTRY_COMPARE_WITH_TIMEOUT(opened.count(), 1, kSearchTimeoutMs);
}

void EmailInspectorPanelTests::aSearchThatFindsNothingSaysSo() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    runRibbonSearch(QStringLiteral("no-such-text-anywhere"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 0);
    QVERIFY2(itemCount(*m_panel).contains(QStringLiteral("0 search results")),
             qPrintable(itemCount(*m_panel)));
}

void EmailInspectorPanelTests::leavingTheResultsForAFolderListsThatFolder() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    runRibbonSearch(QStringLiteral("Carries"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);

    m_panel->onFolderTreeItemClicked(m_panel->m_folder_tree->topLevelItem(0), 0);
    QTRY_COMPARE_WITH_TIMEOUT(m_panel->m_item_list->rowCount(), 2, kSearchTimeoutMs);
}

// The menu item only focused the search box, and the box then searched the whole store.
void EmailInspectorPanelTests::searchInFolderSearchesOnlyThatFolder() {
    openStore();
    if (QTest::currentTestFailed()) {
        return;
    }
    {
        InputDialogAnswerer answerer(QStringLiteral("HI"));
        m_panel->searchInFolder(uint64_t{sak::pst_fixture::kRootFolderNid}, QStringLiteral("Root"));
        QVERIFY(answerer.seen);
        QCOMPARE(answerer.title, QStringLiteral("Search in Root"));
    }
    waitForSearchToFinish();
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
    QVERIFY2(itemCount(*m_panel).contains(QStringLiteral("in Root")),
             qPrintable(itemCount(*m_panel)));

    // The same text, the same store, a folder the message is not in.
    {
        InputDialogAnswerer answerer(QStringLiteral("HI"));
        m_panel->searchInFolder(kNoSuchFolder, QStringLiteral("Elsewhere"));
        QVERIFY(answerer.seen);
    }
    waitForSearchToFinish();
    QCOMPARE(m_panel->m_item_list->rowCount(), 0);
    QVERIFY2(itemCount(*m_panel).contains(QStringLiteral("in Elsewhere")),
             qPrintable(itemCount(*m_panel)));

    // The ribbon box still means the whole store: no scope carries over from the menu.
    runRibbonSearch(QStringLiteral("HI"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
}

void EmailInspectorPanelTests::searchInFolderCancelledSearchesNothing() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    InputDialogAnswerer answerer(QStringLiteral("Carries"), false);
    m_panel->searchInFolder(uint64_t{0}, QStringLiteral("Inbox"));
    QVERIFY(answerer.seen);
    QCOMPARE(m_panel->m_controller->currentState(), EmailInspectorController::State::Idle);
    QVERIFY(!m_panel->m_showing_search_results);
}

void EmailInspectorPanelTests::searchInFolderWithNoFolderIdAsksNothing() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    InputDialogAnswerer answerer(QStringLiteral("Carries"));
    m_panel->searchInFolder(std::nullopt, QStringLiteral("Broken"));
    QVERIFY(!answerer.seen);
    QCOMPARE(m_panel->m_controller->currentState(), EmailInspectorController::State::Idle);
}

// The item in the folder's right-click menu, end to end: the title proves it is this folder's
// search that opened, and the list proves it ran.
void EmailInspectorPanelTests::folderMenuItemOpensTheScopedSearch() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    constexpr int kWindowWidth = 1200;
    constexpr int kWindowHeight = 800;
    m_panel->resize(kWindowWidth, kWindowHeight);
    m_panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_panel.get()));
    QTreeWidgetItem* inbox = m_panel->m_folder_tree->topLevelItem(0);
    QVERIFY(inbox != nullptr);
    const QPoint position = m_panel->m_folder_tree->visualItemRect(inbox).center();

    bool chosen = false;
    QTimer poll;
    poll.setInterval(kDialogPollMs);
    connect(&poll, &QTimer::timeout, this, [&chosen, &poll]() {
        auto* menu = qobject_cast<QMenu*>(QApplication::activePopupWidget());
        if (menu == nullptr) {
            return;
        }
        const auto actions = menu->actions();
        for (QAction* action : actions) {
            if (action->text() == QStringLiteral("Search in This Folder...")) {
                poll.stop();
                chosen = true;
                menu->setActiveAction(action);
                QTest::keyClick(menu, Qt::Key_Return);
                return;
            }
        }
    });
    poll.start();
    QTimer::singleShot(kDialogTimeoutMs, &poll, &QTimer::stop);

    InputDialogAnswerer answerer(QStringLiteral("Carries"));
    m_panel->onFolderTreeContextMenu(position);
    QVERIFY(chosen);
    QVERIFY(answerer.seen);
    QVERIFY2(answerer.title.startsWith(QStringLiteral("Search in Inbox")),
             qPrintable(answerer.title));
    waitForSearchToFinish();
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
}

void EmailInspectorPanelTests::ribbonLabelsAreNoteSized() {
    auto* ribbon = m_panel->findChild<QWidget*>(QStringLiteral("ribbonBar"));
    QVERIFY(ribbon != nullptr);
    const auto buttons = ribbon->findChildren<QToolButton*>();
    QVERIFY(!buttons.isEmpty());
    for (QToolButton* button : buttons) {
        button->ensurePolished();
        QVERIFY2(qFuzzyCompare(button->font().pointSizeF(), double(sak::ui::kFontSizeNote)),
                 qPrintable(QStringLiteral("%1: %2 pt, %3 px")
                                .arg(button->text())
                                .arg(button->font().pointSizeF())
                                .arg(button->font().pixelSize())));
    }
}

void EmailInspectorPanelTests::thePanelHasNoHeaderOfItsOwn() {
    for (const QLabel* label : m_panel->findChildren<QLabel*>()) {
        QVERIFY2(label->text() != QStringLiteral("Email Tools"),
                 "the inspector draws its own Email Tools header");
    }
}

void EmailInspectorPanelTests::noButtonSharesItsNameWithATab() {
    QStringList tabs;
    for (const QTabWidget* tab_widget : m_panel->findChildren<QTabWidget*>()) {
        for (int index = 0; index < tab_widget->count(); ++index) {
            tabs << tab_widget->tabText(index).remove(QLatin1Char('&'));
        }
    }
    QVERIFY(tabs.contains(QStringLiteral("Attachments")));
    for (const QAbstractButton* button : m_panel->findChildren<QAbstractButton*>()) {
        QVERIFY2(!tabs.contains(button->accessibleName()),
                 qPrintable(QStringLiteral("a button and a tab are both named \"%1\"")
                                .arg(button->accessibleName())));
    }
}

void EmailInspectorPanelTests::theFoldersPaneKeepsItsWidthWhateverTheCountSays() {
    // The capture's window size, where the review measured the two edges.
    constexpr int kWindowWidth = 1280;
    constexpr int kWindowHeight = 860;
    m_panel->resize(kWindowWidth, kWindowHeight);
    m_panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_panel.get()));
    m_panel->showItemCount(QStringLiteral("6 items"));
    QApplication::processEvents();
    const QList<int> short_count = m_panel->m_main_splitter->sizes();
    const QList<int> short_items = m_panel->m_content_splitter->sizes();
    // Review 3 (RG2): with the count on a line of its own the Items pane fell from 447 px to 399,
    // and senders were cut ("Marisc", "Theo B").
    QVERIFY2(short_items.at(0) >= 447, qPrintable(QString::number(short_items.at(0))));
    for (const QString& text : {QStringLiteral("4 search results (filtered)"),
                                QStringLiteral("125 search results in Deleted Items (filtered)"),
                                QStringLiteral("Showing 1\u2013100 of 25000")}) {
        m_panel->showItemCount(text);
        QApplication::processEvents();
        QCOMPARE(m_panel->m_main_splitter->sizes(), short_count);
        QCOMPARE(m_panel->m_content_splitter->sizes(), short_items);
    }
}

void EmailInspectorPanelTests::theStatusAndControlsAreInThePageChrome() {
    sak::EmailInspectorPanel& panel = *m_panel;
    // Idle and nothing open: no "Ready", in the status section or in a label.
    QVERIFY(panelStatus(panel).isEmpty());
    for (const QLabel* label : panel.findChildren<QLabel*>()) {
        QVERIFY2(label->text() != QStringLiteral("Ready"), "a status label of its own");
    }
    // No operation bar of the panel's own. The one bar it may hold is the message preview's own
    // BusyStrip ("Opening the preview..."), hidden until a web view is slow to open.
    for (const QProgressBar* bar : panel.findChildren<QProgressBar*>()) {
        QVERIFY2(panel.m_preview->isAncestorOf(bar), "a progress bar of the panel's own");
        QVERIFY(!bar->isVisibleTo(&panel));
    }

    panel.updateStatusBar(QStringLiteral("Archive - 2 MB - 12 items"));
    QCOMPARE(panelStatus(panel), QStringLiteral("Archive - 2 MB - 12 items"));
    panel.showItemCount(QStringLiteral("12 items"));
    QCOMPARE(itemCount(panel), QStringLiteral("12 items"));
    panel.onFileClosed();
    QVERIFY(panelStatus(panel).isEmpty());
    QVERIFY(itemCount(panel).isEmpty());

    // The running operation's bar is the main window's: busy while it runs, gone at its end.
    QSignalSpy progress(&panel, &sak::EmailInspectorPanel::progressUpdate);
    QSignalSpy reset(&panel, &sak::EmailInspectorPanel::progressReset);
    panel.setOperationRunning(true);
    QCOMPARE(progress.count(), 1);
    QCOMPARE(progress.last().at(1).toInt(), 0);
    panel.setOperationRunning(false);
    QCOMPARE(reset.count(), 1);

    const auto* chrome = sak::PanelChrome::find(&panel);
    QVERIFY(chrome != nullptr && chrome->footerActions() != nullptr);
    const auto role = [](const QWidget* widget) {
        return static_cast<sak::FooterRole>(widget->property(sak::kFooterRoleProperty).toInt());
    };
    QVERIFY(qobject_cast<QCheckBox*>(panel.m_images_check) != nullptr);
    QVERIFY(qobject_cast<QCheckBox*>(panel.m_html_check) != nullptr);
    QCOMPARE(panel.m_images_check->accessibleName(), QStringLiteral("Images"));
    QCOMPARE(panel.m_html_check->accessibleName(), QStringLiteral("HTML"));
    QVERIFY(!panel.m_images_check->isChecked());
    QVERIFY(panel.m_html_check->isChecked());
    QCOMPARE(role(panel.m_images_check), sak::FooterRole::Option);
    QCOMPARE(role(panel.m_html_check), sak::FooterRole::Option);
    QCOMPARE(role(panel.m_export_emails_button), sak::FooterRole::Primary);
    QCOMPARE(role(panel.m_cancel_operation_button), sak::FooterRole::Cancel);
    for (const QWidget* widget : {static_cast<QWidget*>(panel.m_images_check),
                                  static_cast<QWidget*>(panel.m_html_check),
                                  static_cast<QWidget*>(panel.m_export_emails_button),
                                  static_cast<QWidget*>(panel.m_cancel_operation_button)}) {
        QVERIFY(chrome->footerActions()->isAncestorOf(widget));
    }
    // The HTML box still switches the preview to plain text.
    panel.m_html_check->setChecked(false);
    QVERIFY(!panel.m_show_html);

    // The pager's "Page 2 of 5" is part of the pager, the one count a panel keeps.
    QVERIFY(panel.m_page_label->property(sak::kCountInControlProperty).toBool());
}

void EmailInspectorPanelTests::aWarningOrAnErrorKeepsItsStatusColour() {
    sak::EmailInspectorPanel& panel = *m_panel;
    const auto tone = [&panel] {
        const auto* chrome = sak::PanelChrome::find(&panel);
        return chrome != nullptr ? chrome->primaryTone() : sak::StatusTone::Normal;
    };
    panel.onErrorOccurred(QStringLiteral("the file is locked"));
    QCOMPARE(panelStatus(panel), QStringLiteral("Error: the file is locked"));
    QCOMPARE(tone(), sak::StatusTone::Error);
    panel.onSearchComplete(1);
    QCOMPARE(tone(), sak::StatusTone::Normal);
    panel.onSearchCancelled(2);
    QVERIFY2(panelStatus(panel).startsWith(QStringLiteral("Search canceled")),
             qPrintable(panelStatus(panel)));
    QCOMPARE(tone(), sak::StatusTone::Warning);

    sak::EmailExportResult failed;
    failed.export_path = QStringLiteral("C:/Export");
    failed.items_exported = 3;
    failed.items_failed = 2;
    panel.onExportComplete(failed);
    QVERIFY2(panelStatus(panel).startsWith(QStringLiteral("Export INCOMPLETE")),
             qPrintable(panelStatus(panel)));
    QCOMPARE(tone(), sak::StatusTone::Error);

    sak::EmailExportResult noted;
    noted.export_path = QStringLiteral("C:/Export");
    noted.items_exported = 3;
    noted.notes = {QStringLiteral("a repeating event was written as one event")};
    panel.onExportComplete(noted);
    QVERIFY2(panelStatus(panel).contains(QStringLiteral("in the log")),
             qPrintable(panelStatus(panel)));
    QCOMPARE(tone(), sak::StatusTone::Warning);

    sak::EmailExportResult clean;
    clean.export_path = QStringLiteral("C:/Export");
    clean.items_exported = 3;
    panel.onExportComplete(clean);
    QVERIFY2(panelStatus(panel).startsWith(QStringLiteral("Export complete")),
             qPrintable(panelStatus(panel)));
    QCOMPARE(tone(), sak::StatusTone::Normal);
}

void EmailInspectorPanelTests::filtersStartOffAndOutOfTheWay() {
    QVERIFY(m_panel->m_filter_row->isHidden());
    QVERIFY(!m_panel->m_filter_button->isEnabled());
    QVERIFY(!m_panel->searchFiltersActive());
    // Nothing set adds nothing to what a plain search asks for.
    sak::EmailSearchCriteria plain;
    m_panel->applySearchFilters(plain);
    QVERIFY(!plain.date_from.isValid());
    QVERIFY(!plain.date_to.isValid());
    QVERIFY(!plain.has_attachment_only);
    QCOMPARE(plain.item_type_filter, sak::EmailItemType::Unknown);

    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(m_panel->m_filter_button->isEnabled());
    QVERIFY(m_panel->m_filter_row->isHidden());
    m_panel->m_filter_button->setChecked(true);
    QVERIFY(!m_panel->m_filter_row->isHidden());
    QCOMPARE(m_panel->m_filter_button->text(), QStringLiteral("Filters"));
}

void EmailInspectorPanelTests::anAttachmentFilterNarrowsTheRibbonSearch() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    runRibbonSearch(QStringLiteral("Sender"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 2);
    QVERIFY(!itemCount(*m_panel).contains(QStringLiteral("filtered")));

    m_panel->m_filter_attachment_check->setChecked(true);
    QCOMPARE(m_panel->m_filter_button->text(), QStringLiteral("Filters (1)"));
    runRibbonSearch(QStringLiteral("Sender"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
    QVERIFY(columnTexts(*m_panel->m_item_list, sak::EmailInspectorPanel::ColSubject)
                .first()
                .contains(QStringLiteral("Carries a file")));
    QVERIFY(itemCount(*m_panel).contains(QStringLiteral("filtered")));
}

void EmailInspectorPanelTests::aDateFilterNarrowsTheRibbonSearch() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    m_panel->m_filter_to_check->setChecked(true);
    m_panel->m_filter_to_date->setDate(QDate(2024, 1, 1));
    runRibbonSearch(QStringLiteral("Sender"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
    QVERIFY(columnTexts(*m_panel->m_item_list, sak::EmailInspectorPanel::ColSubject)
                .first()
                .contains(QStringLiteral("zebra")));

    // A day in the range means all of that day.
    m_panel->m_filter_to_check->setChecked(false);
    m_panel->m_filter_from_check->setChecked(true);
    m_panel->m_filter_from_date->setDate(QDate(2024, 1, 2));
    QCOMPARE(m_panel->m_filter_from_date->isEnabled(), true);
    runRibbonSearch(QStringLiteral("Sender"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
    QVERIFY(columnTexts(*m_panel->m_item_list, sak::EmailInspectorPanel::ColSubject)
                .first()
                .contains(QStringLiteral("Carries a file")));
}

void EmailInspectorPanelTests::filtersApplyInSearchInThisFolder() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    m_panel->m_filter_attachment_check->setChecked(true);
    {
        InputDialogAnswerer answerer(QStringLiteral("Sender"));
        m_panel->searchInFolder(uint64_t{0}, QStringLiteral("Inbox"));
        QVERIFY(answerer.seen);
    }
    waitForSearchToFinish();
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
    QVERIFY(itemCount(*m_panel).contains(QStringLiteral("in Inbox")));
}

void EmailInspectorPanelTests::filtersAloneListWhatTheyMatch() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    m_panel->m_filter_attachment_check->setChecked(true);
    runRibbonSearch(QString());
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
}

void EmailInspectorPanelTests::noTextAndNoFilterSearchesNothing() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    m_panel->m_search_edit->clear();
    m_panel->m_search_button->click();
    QCOMPARE(m_panel->m_controller->currentState(), EmailInspectorController::State::Idle);
    QVERIFY(!m_panel->m_showing_search_results);
}

void EmailInspectorPanelTests::aFinishedSearchCountsResultsAsTheListDoes() {
    m_panel->onSearchComplete(1);
    QCOMPARE(panelStatus(*m_panel), QStringLiteral("Search complete: 1 result"));
    m_panel->onSearchComplete(3);
    QCOMPARE(panelStatus(*m_panel), QStringLiteral("Search complete: 3 results"));
    QVERIFY2(itemCount(*m_panel).startsWith(QStringLiteral("3 search results")),
             qPrintable(itemCount(*m_panel)));
}

// An empty list would read as "none matched". The file cannot hold them, and it says that.
void EmailInspectorPanelTests::anMboxSaysItHoldsOnlyEmail() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    QVERIFY(!m_panel->m_filter_mbox_note->isHidden());
    m_panel->m_filter_type_combo->setCurrentIndex(
        m_panel->m_filter_type_combo->findText(QStringLiteral("Calendar")));
    m_panel->m_search_edit->setText(QStringLiteral("Sender"));
    m_panel->m_search_button->click();
    QCOMPARE(m_panel->m_controller->currentState(), EmailInspectorController::State::Idle);
    QVERIFY(!m_panel->m_showing_search_results);
    QVERIFY2(panelStatus(*m_panel).contains(QStringLiteral("holds only email")) &&
                 panelStatus(*m_panel).contains(QStringLiteral("calendar")),
             qPrintable(panelStatus(*m_panel)));

    // Asking it for email is a question it can answer.
    m_panel->m_filter_type_combo->setCurrentIndex(
        m_panel->m_filter_type_combo->findText(QStringLiteral("Email")));
    runRibbonSearch(QStringLiteral("Sender"));
    QCOMPARE(m_panel->m_item_list->rowCount(), 2);
}

// With filters set, an empty answer means "list them", so Cancel has to be told apart from it.
void EmailInspectorPanelTests::aCancelledFolderSearchWithFiltersSearchesNothing() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    m_panel->m_filter_attachment_check->setChecked(true);
    InputDialogAnswerer answerer(QString(), false);
    m_panel->searchInFolder(uint64_t{0}, QStringLiteral("Inbox"));
    QVERIFY(answerer.seen);
    QCOMPARE(m_panel->m_controller->currentState(), EmailInspectorController::State::Idle);
    QVERIFY(!m_panel->m_showing_search_results);
}

void EmailInspectorPanelTests::clearAndClosingTurnFiltersOff() {
    openMailbox();
    if (QTest::currentTestFailed()) {
        return;
    }
    m_panel->m_filter_attachment_check->setChecked(true);
    m_panel->m_filter_from_check->setChecked(true);
    QCOMPARE(m_panel->m_filter_button->text(), QStringLiteral("Filters (2)"));
    m_panel->m_filter_clear_button->click();
    QVERIFY(!m_panel->searchFiltersActive());
    QCOMPARE(m_panel->m_filter_button->text(), QStringLiteral("Filters"));

    m_panel->m_filter_attachment_check->setChecked(true);
    m_panel->m_filter_button->setChecked(true);
    m_panel->m_controller->closeFile();
    QVERIFY(!m_panel->searchFiltersActive());
    QVERIFY(m_panel->m_filter_row->isHidden());
    QVERIFY(!m_panel->m_filter_button->isEnabled());
    QVERIFY(m_panel->m_filter_mbox_note->isHidden());
}

void EmailInspectorPanelTests::thePagerArrowsSitTogetherAndNoArrowIsOnTheChecks() {
    m_panel->resize(1280, 860);
    m_panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_panel.get()));
    QCoreApplication::processEvents();
    const QWidget* previous = m_panel->m_prev_page_button;
    const QWidget* next = m_panel->m_next_page_button;
    const int previous_right = previous->mapTo(m_panel.get(), QPoint(previous->width(), 0)).x();
    const int next_left = next->mapTo(m_panel.get(), QPoint(0, 0)).x();
    QVERIFY2(next_left - previous_right <= sak::ui::kSpacingLarge,
             qPrintable(
                 QStringLiteral("%1 px between the arrows").arg(next_left - previous_right)));
    QVERIFY(m_panel->m_item_list->horizontalHeader()->sortIndicatorSection() !=
            sak::EmailInspectorPanel::ColSelect);
}

void EmailInspectorPanelTests::theStatusLineShowsTheStoreNameAsWritten() {
    sak::PstFileInfo info;
    info.display_name = kHostileText;
    info.total_items = 0;
    m_panel->updateFileInfoBar(info);
    // The status is the panel's section of the main window's status bar (sak::PanelChrome): the
    // strip draws the text as text and shows the tooltip through ui::asLiteralRichText, so both
    // must reach it exactly as written, the store's name included, never escaped or as markup.
    const sak::PanelChrome* chrome = sak::PanelChrome::find(m_panel.get());
    QVERIFY(chrome != nullptr);
    const QString expected =
        QStringLiteral("%1: this file opened and holds no messages").arg(kHostileText);
    QCOMPARE(chrome->primary(), expected);
    QCOMPARE(chrome->primaryToolTip(), expected);
}

void EmailInspectorPanelTests::aSearchHitsTooltipShowsTheFolderAsWritten() {
    m_panel->m_showing_search_results = true;
    sak::EmailSearchHit hit;
    hit.item_node_id = 7;
    hit.subject = QStringLiteral("Quarterly figures");
    hit.match_field = QStringLiteral("subject");
    hit.folder_path = kHostileText;
    m_panel->onSearchHit(hit);
    QCOMPARE(m_panel->m_item_list->rowCount(), 1);
    const QString tip =
        m_panel->m_item_list->item(0, sak::EmailInspectorPanel::ColSubject)->toolTip();
    QCOMPARE(shownAs(tip, Qt::AutoText), QStringLiteral("Found in %1 (subject)").arg(kHostileText));
}

void EmailInspectorPanelTests::withoutTheWebHostTheEmailIsTextOnly() {
    // This program never prepares the web host, so the preview cannot use it (and a build
    // without SAK_WEB_HOST has none): the email is shown as text under a plain notice, and no
    // markup is rendered anywhere.
    sak::email_preview::PreviewInput input;
    input.body_html = QStringLiteral(
        "<table><tr><td><a href=\"https://x.example/\">Click here</a>"
        "<img src=\"data:image/png;base64,iVBORw0KGgo=\"></td></tr></table>");
    sak::EmailPreviewPane* pane = m_panel->m_preview;
    pane->showMessage(input);
    QVERIFY(!pane->m_notice->isHidden());
    QVERIFY2(pane->m_notice->text().startsWith(QStringLiteral("This email is shown as text only")),
             qPrintable(pane->m_notice->text()));
    QCOMPARE(pane->m_notice->textFormat(), Qt::PlainText);
    QCOMPARE(pane->shownText(), QStringLiteral("Click here"));
    const QString document = pane->m_text->document()->toHtml();
    QVERIFY2(!document.contains(QStringLiteral("<img")), qPrintable(document));
    QVERIFY2(!document.contains(QStringLiteral("<table")), qPrintable(document));
    QVERIFY2(!document.contains(QStringLiteral("href")), qPrintable(document));
}

void EmailInspectorPanelTests::anUnavailableWebHostRunsNoWebCode() {
    // The web host's files missing or damaged: the plain reason, the details on request, the
    // email as text, and no view is ever asked for.
    sak::EmailPreviewPane* pane = m_panel->m_preview;
    int views_made = 0;
    pane->m_source = {
        .availability =
            [] {
                return sak::EmailPreviewAvailability{
                    .available = false,
                    .user_reason = QStringLiteral("The built-in browser could not start."),
                    .detail = QStringLiteral("Qt6WebEngineCore.dll: error 126"),
                };
            },
        .make = [&views_made](QWidget* /*parent*/) -> std::unique_ptr<sak::EmailPreviewView> {
            ++views_made;
            return nullptr;
        },
    };
    sak::email_preview::PreviewInput input;
    input.body_html = QStringLiteral("<p>Hello <b>there</b></p>");
    pane->showMessage(input);
    QCOMPARE(views_made, 0);
    QVERIFY(pane->m_view == nullptr);
    QCOMPARE(pane->m_notice->text(),
             QStringLiteral(
                 "This email is shown as text only. The built-in browser could not start."));
    QVERIFY(!pane->m_details_button->isHidden());
    QVERIFY(pane->m_details->isHidden());
    pane->m_details_button->click();
    QVERIFY(!pane->m_details->isHidden());
    QCOMPARE(pane->m_details->text(), QStringLiteral("Qt6WebEngineCore.dll: error 126"));
    QCOMPARE(pane->shownText(), QStringLiteral("Hello there"));
}

void EmailInspectorPanelTests::aLinkOpensOnlyAfterYes() {
    sak::test_support::ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(sak::test_support::recordShellOpens(record));
    const QUrl link(QStringLiteral("https://shop.example/pay?account=7#now"));
    MessageBoxAnswerer yes(QMessageBox::Yes);
    m_panel->m_preview->onLinkActivated(link);
    QVERIFY(yes.seen);
    QCOMPARE(yes.title, QStringLiteral("Open Link"));
    QCOMPARE(yes.format, Qt::PlainText);
    QCOMPARE(yes.default_button, QMessageBox::No);
    QVERIFY2(yes.text.contains(QStringLiteral("https://shop.example/pay?account=7#now")),
             qPrintable(yes.text));
    // The browser helper, in the child working directory (W-D9), never QDesktopServices.
    QCOMPARE(record.addresses, QStringList{link.toString(QUrl::FullyEncoded)});
    QCOMPARE(record.directories,
             QList<QStringList>{QStringList{sak::app_paths::childWorkingDirectory()}});
}

void EmailInspectorPanelTests::aMailLinkOpensInTheChildWorkingDirectory() {
    sak::test_support::ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(sak::test_support::recordShellOpens(record));
    const QUrl link(QStringLiteral("mailto:someone@example.com?subject=Ticket%2048213"));
    MessageBoxAnswerer yes(QMessageBox::Yes);
    m_panel->m_preview->onLinkActivated(link);
    QVERIFY(yes.seen);
    QCOMPARE(record.addresses, QStringList{link.toString(QUrl::FullyEncoded)});
    QCOMPARE(record.directories,
             QList<QStringList>{QStringList{sak::app_paths::childWorkingDirectory()}});
}

void EmailInspectorPanelTests::anUnaskedSchemeNeverReachesTheShell() {
    sak::test_support::ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(sak::test_support::recordShellOpens(record));
    QVERIFY(!sak::EmailPreviewPane::openApprovedLink(QUrl(QStringLiteral("javascript:alert(1)")))
                 .has_value());
    QVERIFY(!sak::EmailPreviewPane::openApprovedLink(
                 QUrl(QStringLiteral("file:///C:/Windows/notepad.exe")))
                 .has_value());
    QVERIFY2(record.addresses.isEmpty(), qPrintable(record.addresses.join(u' ')));
}

// A link said Yes to that does not open says why, with the reason selectable; the address, which
// is the email's text, is not written to the log.
void EmailInspectorPanelTests::aLinkThatDoesNotOpenSaysWhy() {
    const sak::ScopedProcessFaultInjector guard(
        [](const QString&, const QStringList&) -> std::optional<sak::ProcessResult> {
            sak::ProcessResult refused;
            refused.exit_code = 1;
            return refused;
        });
    const QUrl link(QStringLiteral("https://shop.example/pay?account=7"));
    MessageBoxAnswerer yes(QMessageBox::Yes);
    m_panel->m_preview->onLinkActivated(link);
    QVERIFY(yes.seen);
    MessageBoxAnswerer failure(QMessageBox::Ok);
    QTRY_VERIFY(failure.seen);
    QCOMPARE(failure.title, QStringLiteral("Could Not Open"));
    QCOMPARE(failure.format, Qt::PlainText);
    QVERIFY(failure.flags.testFlag(Qt::TextSelectableByMouse));
    QVERIFY2(failure.text.contains(QStringLiteral("TEST: the browser launch was refused")),
             qPrintable(failure.text));
}

void EmailInspectorPanelTests::aDeclinedLinkOpensNothing() {
    sak::test_support::ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(sak::test_support::recordShellOpens(record));
    MessageBoxAnswerer no(QMessageBox::No);
    m_panel->m_preview->onLinkActivated(QUrl(QStringLiteral("https://shop.example/")));
    QVERIFY(no.seen);
    MessageBoxAnswerer no_mail(QMessageBox::No);
    m_panel->m_preview->onLinkActivated(QUrl(QStringLiteral("mailto:someone@example.com")));
    QVERIFY(no_mail.seen);
    QVERIFY(no_mail.text.startsWith(QStringLiteral("Open this mail link")));
    QVERIFY(record.addresses.isEmpty());
}

void EmailInspectorPanelTests::aRefusedLinkSaysWhyAndOpensNothing() {
    sak::test_support::ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(sak::test_support::recordShellOpens(record));
    MessageBoxAnswerer ok(QMessageBox::Ok);
    m_panel->m_preview->onLinkActivated(QUrl(QStringLiteral("file:///C:/Windows/notepad.exe")));
    QVERIFY(ok.seen);
    QCOMPARE(ok.title, QStringLiteral("Link Not Opened"));
    QVERIFY2(ok.text.contains(QStringLiteral("\"file:\"")), qPrintable(ok.text));
    // A link the web host itself refused (R7) is explained the same way.
    MessageBoxAnswerer ok_refused(QMessageBox::Ok);
    m_panel->m_preview->onLinkRefused(QUrl(QStringLiteral("javascript:alert(1)")),
                                      QStringLiteral("refused by the web host"));
    QVERIFY(ok_refused.seen);
    QVERIFY2(ok_refused.text.contains(QStringLiteral("\"javascript:\"")),
             qPrintable(ok_refused.text));
    QVERIFY(record.addresses.isEmpty());
}

void EmailInspectorPanelTests::anInternationalLinkShowsItsPunycode() {
    sak::test_support::ShellOpenRecord record;
    const sak::ScopedProcessFaultInjector guard(sak::test_support::recordShellOpens(record));
    MessageBoxAnswerer no(QMessageBox::No);
    m_panel->m_preview->onLinkActivated(QUrl(QStringLiteral("https://") + buecherHost() + "/"));
    QVERIFY(no.seen);
    QVERIFY2(no.text.contains(QStringLiteral("xn--bcher-kva.example")), qPrintable(no.text));
    QVERIFY2(no.text.contains(buecherHost()), qPrintable(no.text));
    QVERIFY(record.addresses.isEmpty());
}

void EmailInspectorPanelTests::aStickyNoteShowsItsTextAsWritten() {
    sak::PstItemDetail note;
    note.item_type = sak::EmailItemType::StickyNote;
    note.subject = kHostileText;
    note.body_plain = kHostileText;
    m_panel->displayItemDetail(note);
    const QString shown = m_panel->m_preview->shownText();
    QCOMPARE(shown.count(kHostileText), 2);
    QVERIFY(!m_panel->m_preview->m_text->document()->toHtml().contains(
        QStringLiteral("<img src=\"http")));
}

void EmailInspectorPanelTests::openingThePanelMakesNoWebView() {
    openStore();
    QVERIFY(m_panel->m_preview->m_view == nullptr);
    sak::PstItemDetail mail;
    mail.item_type = sak::EmailItemType::Email;
    mail.body_plain = QStringLiteral("Plain only");
    m_panel->displayItemDetail(mail);
    // A message with no HTML body needs no web view either.
    QVERIFY(m_panel->m_preview->m_view == nullptr);
    QCOMPARE(m_panel->m_preview->shownText(), QStringLiteral("Plain only"));
}

void EmailInspectorPanelTests::theButtonRowsLeaveSixPixelGaps() {
    constexpr int kWindowWidth = 1400;
    constexpr int kWindowHeight = 800;
    m_panel->resize(kWindowWidth, kWindowHeight);
    m_panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_panel.get()));
    const auto gap = [](const QWidget* left, const QWidget* right) {
        return right->mapTo(right->window(), QPoint(0, 0)).x() -
               (left->mapTo(left->window(), QPoint(0, 0)).x() + left->width());
    };
    const struct {
        const char* row;
        const QWidget* left;
        const QWidget* right;
    } pairs[] = {
        {"Scan, Open", m_panel->m_scan_files_button, m_panel->m_open_button},
        {"Open, Close", m_panel->m_open_button, m_panel->m_close_button},
        {"Search, its button", m_panel->m_search_edit, m_panel->m_search_button},
        {"search button, Filters", m_panel->m_search_button, m_panel->m_filter_button},
        {"Contacts, Calendar", m_panel->m_contacts_button, m_panel->m_calendar_button},
        {"pager arrows", m_panel->m_prev_page_button, m_panel->m_next_page_button},
    };
    for (const auto& pair : pairs) {
        QVERIFY(pair.left->isVisible() && pair.right->isVisible());
        const int seen = gap(pair.left, pair.right);
        QVERIFY2(seen >= sak::ui::kSpacingSmall,
                 qPrintable(QStringLiteral("%1: %2 px apart, at least %3 wanted")
                                .arg(QLatin1String(pair.row))
                                .arg(seen)
                                .arg(sak::ui::kSpacingSmall)));
    }
}

// With no email selected, or no file open, the page said "This email has no attachments" (screen
// check, 2027-01-01).
void EmailInspectorPanelTests::theAttachmentsPageSaysNoneOnlyForAnEmail() {
    const QString before = QStringLiteral("Select an email to see its attachments");
    QCOMPARE(m_panel->m_attachments_empty_state->overlayText(), before);
    m_panel->displayAttachments({});
    QVERIFY(m_panel->m_attachments_empty_state->isOverlayVisible());
    QCOMPARE(m_panel->m_attachments_empty_state->overlayText(),
             QStringLiteral("This email has no attachments"));
    m_panel->onFileClosed();
    QCOMPARE(m_panel->m_attachments_empty_state->overlayText(), before);
}

void EmailInspectorPanelTests::theEmailToolsFollowTheUiStandard() {
    constexpr int kWindowWidth = 1400;
    constexpr int kWindowHeight = 800;
    constexpr int kRibbonIcon = 24;  // docs/UI_STANDARD.md section 7: a ribbon's icon, 24 or 32
    m_panel->resize(kWindowWidth, kWindowHeight);
    m_panel->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_panel.get()));
    // Icons on the scale: the ribbon's tool buttons at the ribbon size, the search button at a
    // button's (L14b icon-size: 28 and 22 were off it).
    for (const QToolButton* button : {m_panel->m_scan_files_button,
                                      m_panel->m_open_button,
                                      m_panel->m_close_button,
                                      m_panel->m_attachments_button,
                                      m_panel->m_contacts_button,
                                      m_panel->m_calendar_button}) {
        QCOMPARE(button->iconSize(), QSize(kRibbonIcon, kRibbonIcon));
    }
    QCOMPARE(m_panel->m_search_button->iconSize(),
             QSize(sak::ui::kUiIconSmall, sak::ui::kUiIconSmall));
    // The text-only preview in a type-scale point size, not 13 px (L14b type-scale).
    const QTextBrowser* text = m_panel->m_preview->m_text;
    QCOMPARE(text->font().pixelSize(), -1);
    QCOMPARE(qRound(text->font().pointSizeF()), sak::ui::kFontSizeBody);
    // Every column the user's to resize and the last filling the row (L14b column-sizing).
    for (const QTableWidget* table : {m_panel->m_item_list, m_panel->m_attachments_table}) {
        const QHeaderView* header = table->horizontalHeader();
        QVERIFY2(sak::hasReadableColumns(header), qPrintable(table->accessibleName()));
        QVERIFY(header->stretchLastSection());
        for (int section = 0; section < header->count(); ++section) {
            QVERIFY2(header->sectionResizeMode(section) == QHeaderView::Interactive,
                     qPrintable(
                         QStringLiteral("%1 column %2").arg(table->accessibleName()).arg(section)));
        }
    }
}

namespace {

/// A store whose top folder and its one subfolder carry no display name (the mail file gives none).
sak::PstFolderTree namelessFolders() {
    sak::PstFolder child;
    child.node_id = 0x8022;
    child.parent_node_id = 0x122;
    child.container_class = QStringLiteral("IPF.Note");
    sak::PstFolder root;
    root.node_id = 0x122;
    root.parent_node_id = 0x122;
    root.content_count = 3;
    root.container_class = QStringLiteral("IPF.Note");
    root.children = {child};
    return {root};
}

sak::PstFileInfo storeNamed(const QString& display_name) {
    sak::PstFileInfo info;
    info.file_path = QStringLiteral("C:/Mail/archive-2019.pst");
    info.display_name = display_name;
    return info;
}

}  // namespace

void EmailInspectorPanelTests::aNamelessRootShowsTheStoreName() {
    m_panel->onFileOpened(storeNamed(QStringLiteral("Archive 2019")));
    m_panel->populateFolderTree(namelessFolders());
    const QTreeWidgetItem* root = m_panel->m_folder_tree->topLevelItem(0);
    QVERIFY(root != nullptr);
    QCOMPARE(root->text(0), QStringLiteral("Archive 2019 (3)"));
    QCOMPARE(root->data(0, Qt::AccessibleTextRole).toString(), QStringLiteral("Archive 2019 (3)"));
}

void EmailInspectorPanelTests::aNamelessRootOfANamelessStoreShowsItsFileName() {
    m_panel->onFileOpened(storeNamed(QString()));
    m_panel->populateFolderTree(namelessFolders());
    const QTreeWidgetItem* root = m_panel->m_folder_tree->topLevelItem(0);
    QVERIFY(root != nullptr);
    QCOMPARE(root->text(0), QStringLiteral("archive-2019.pst (3)"));
    QCOMPARE(root->data(0, Qt::AccessibleTextRole).toString(),
             QStringLiteral("archive-2019.pst (3)"));
}

void EmailInspectorPanelTests::aNamelessSubfolderSaysItHasNoName() {
    m_panel->onFileOpened(storeNamed(QStringLiteral("Archive 2019")));
    m_panel->populateFolderTree(namelessFolders());
    const QTreeWidgetItem* root = m_panel->m_folder_tree->topLevelItem(0);
    QVERIFY(root != nullptr && root->childCount() == 1);
    const QTreeWidgetItem* child = root->child(0);
    QCOMPARE(child->text(0), QStringLiteral("(no name) (0)"));
    QCOMPARE(child->data(0, Qt::AccessibleTextRole).toString(), QStringLiteral("(no name) (0)"));
    QVERIFY(child->font(0).italic());
    QVERIFY(!root->font(0).italic());
}

QTEST_MAIN(EmailInspectorPanelTests)
#include "test_email_inspector_panel.moc"
