// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_flows_panel.cpp
/// @brief The Workflows tab on screen: the library's two groups, its count, check and outcomes in
/// the status bar (PanelChrome), its actions in the Log footer row, the outline of the selected
/// workflow, the buttons the selection allows, the import review that refuses a clashing id, and
/// every word the technician reads says "workflow".

#include "sak/ai/ai_unattended_session.h"
#include "sak/ai/approval/ai_approval_service.h"
#include "sak/ai/tools/ai_elevation_holds.h"
#include "sak/ai_chat/ai_flow_chat_runs_forwarder.h"
#include "sak/app_action_service.h"
#include "sak/color_constants.h"
#include "sak/detachable_log_window.h"
#include "sak/flow/flow_catalog.h"
#include "sak/flow/flow_run_store.h"
#include "sak/flow_import_dialog.h"
#include "sak/flow_outline_view.h"
#include "sak/flow_web_canvas.h"
#include "sak/flows_panel.h"
#include "sak/layout_constants.h"
#include "sak/panel_chrome.h"
#include "sak/quick_action_controller.h"
#include "sak/style_constants.h"
#include "sak/widget_helpers.h"
#include "sak/windows11_theme.h"

#include "flow_test_support.h"
#include "support/ai_fake_tool_runner.h"

#include <QAbstractButton>
#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSignalSpy>
#include <QSplitter>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest/QtTest>
#include <QVBoxLayout>

#include <algorithm>
#include <expected>
#include <memory>
#include <utility>

using namespace sak::flow;
using namespace sak::flow::test;

namespace {

const QString kDiskCheck = QStringLiteral("disk-check");
const QString kRiskyCleanup = QStringLiteral("risky-cleanup");
const QString kTidyTemp = QStringLiteral("tidy-temp");
const QString kShopCheck = QStringLiteral("Shop check");
/// A command of three lines: a cell shows the first, and nothing of it may be hidden.
const QString kThreeLines = QStringLiteral("Get-Volume\nGet-Disk\nGet-Partition");
/// What a test's web host says, for the log and the Details expander only, when it cannot load.
constexpr auto kFakeUnavailableDetail =
    "sak_web_host.dll or a module it needs did not load (a test's web host).";

/// start -> scan (read-only) -> tidy (a change) -> report.
QJsonObject twoCommandFlow() {
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            actionStep(QStringLiteral("scan"),
                       QStringLiteral("Get-Volume"),
                       QStringLiteral("read_only"),
                       1),
            actionStep(QStringLiteral("tidy"),
                       QStringLiteral("Remove-Item C:\\Temp\\x"),
                       QStringLiteral("system_change"),
                       2),
            node(QStringLiteral("report"),
                 QStringLiteral("output"),
                 QStringLiteral("Write the report"),
                 3)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan")),
                   edge(QStringLiteral("scan"), QStringLiteral("tidy")),
                   edge(QStringLiteral("tidy"), QStringLiteral("report"))},
        QStringLiteral("Tidy the temp folder"));
}

/// A step that claims less risk than its command has: the check finds an error.
QJsonObject riskyFlow() {
    return flowWith(
        QJsonArray{
            node(QStringLiteral("begin"), QStringLiteral("start"), QStringLiteral("Begin"), 0),
            actionStep(QStringLiteral("scan"),
                       QStringLiteral("Remove-Item C:\\Temp\\x"),
                       QStringLiteral("read_only"),
                       1)},
        QJsonArray{edge(QStringLiteral("begin"), QStringLiteral("scan"))},
        QStringLiteral("Risky cleanup"));
}

/// Plant @p document as the built-in @p id of @p collection under @p built_in.
bool plantIn(const QTemporaryDir& built_in,
             FlowCollection collection,
             const QString& id,
             const QJsonObject& document) {
    const QString folder = collection == FlowCollection::Flows ? QStringLiteral("flows")
                                                               : QStringLiteral("parts");
    if (!QDir(built_in.path()).mkpath(folder)) {
        return false;
    }
    QFile file(built_in.filePath(QStringLiteral("%1/%2.json").arg(folder, id)));
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    const QByteArray bytes = FlowSchema::canonicalBytes(collection, document);
    return file.write(bytes) == bytes.size();
}

bool plant(const QTemporaryDir& built_in, const QString& id, const QJsonObject& flow) {
    return plantIn(built_in, FlowCollection::Flows, id, flow);
}

/// An outline of one step that runs kThreeLines, for the view on its own.
FlowOutline threeLineOutline() {
    FlowOutlineStep step;
    step.id = QStringLiteral("scan");
    step.kind = QStringLiteral("step");
    step.title = QStringLiteral("Read the disks");
    step.risk = QStringLiteral("read_only");
    step.tool = QStringLiteral("run_powershell");
    step.command = kThreeLines;
    FlowOutline outline;
    outline.id = kDiskCheck;
    outline.name = QStringLiteral("Check the disk");
    outline.steps.append(step);
    return outline;
}

/// Three built-ins and one workflow of the technician's own, in temporary folders, on a panel.
struct Bench {
    QTemporaryDir built_in;
    QTemporaryDir user;
    FlowLibrary* library{nullptr};
    std::unique_ptr<sak::FlowsPanel> panel;
    QString user_id;
    bool ready{false};

    Bench() {
        if (!plant(built_in, kDiskCheck, minimalFlow()) ||
            !plant(built_in, kRiskyCleanup, riskyFlow()) ||
            !plant(built_in, kTidyTemp, twoCommandFlow())) {
            return;
        }
        auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(user.path()));
        if (!root) {
            return;
        }
        auto opened = FlowStore::open(std::move(*root));
        if (!opened) {
            return;
        }
        auto owned = std::make_unique<FlowLibrary>(built_in.path(),
                                                   std::make_unique<FlowStore>(std::move(*opened)),
                                                   FlowLintContext{});
        const auto created = owned->createBlank(kShopCheck);
        if (!created) {
            return;
        }
        user_id = *created;
        library = owned.get();
        panel = std::make_unique<sak::FlowsPanel>(std::move(owned));
        ready = true;
    }
};

/// The workflows S.A.K. ships, checked as the program checks them, and none of the technician's
/// own, on a panel at the main window's first size (the default, at 1x).
struct ShippedBench {
    std::shared_ptr<sak::QuickActionController> quick = sak::createAppQuickActionController();
    std::unique_ptr<sak::FlowsPanel> panel;
    QStringList built_in_names;

    ShippedBench() {
        auto owned = std::make_unique<FlowLibrary>(QString::fromLatin1(FlowCatalog::kBuiltInRoot),
                                                   nullptr,
                                                   appFlowLintContext(*quick),
                                                   QStringLiteral("No store in this test."));
        for (const FlowLibraryItem& item : owned->items()) {
            if (item.built_in) {
                built_in_names.append(item.name);
            }
        }
        panel = std::make_unique<sak::FlowsPanel>(std::move(owned));
        panel->resize(sak::kMainWindowInitW, sak::kMainWindowInitH);
        panel->show();
    }
};

/// The name of @p names that takes the most room in @p metrics.
QString widestName(const QStringList& names, const QFontMetrics& metrics) {
    QString widest;
    for (const QString& name : names) {
        if (metrics.horizontalAdvance(name) > metrics.horizontalAdvance(widest)) {
            widest = name;
        }
    }
    return widest;
}

/// Every item under @p item, @p item included.
void collectItems(QTreeWidgetItem* item, QList<QTreeWidgetItem*>* items) {
    items->append(item);
    for (int index = 0; index < item->childCount(); ++index) {
        collectItems(item->child(index), items);
    }
}

/// The last message @p sent carried to the page, read back as JSON.
QJsonObject lastPageMessage(const QSignalSpy& sent) {
    return sent.isEmpty() ? QJsonObject{}
                          : QJsonDocument::fromJson(sent.last().at(0).toString().toUtf8()).object();
}

/// The color the status bar draws a @p tone item in, in the theme applied now.
QString statusBarTone(sak::StatusTone tone) {
    return sak::statusToneColour(tone, QColor()).name(QColor::HexRgb);
}

/// Puts the light theme back when a test that changed the theme ends, passed or failed.
class LightThemeAfter {
public:
    explicit LightThemeAfter(QApplication& app) : m_app(&app) {}
    LightThemeAfter(const LightThemeAfter&) = delete;
    LightThemeAfter& operator=(const LightThemeAfter&) = delete;
    LightThemeAfter(LightThemeAfter&&) = delete;
    LightThemeAfter& operator=(LightThemeAfter&&) = delete;
    ~LightThemeAfter() { sak::ui::applyWindows11Theme(*m_app, sak::ui::AppThemeMode::Light); }

private:
    QApplication* m_app;
};

QTreeWidgetItem* childWithText(QTreeWidgetItem* group, const QString& text) {
    for (int index = 0; index < group->childCount(); ++index) {
        if (group->child(index)->text(0) == text) {
            return group->child(index);
        }
    }
    return nullptr;
}

QTreeWidgetItem* topLevelWithText(QTreeWidget* tree, const QString& text) {
    for (int index = 0; index < tree->topLevelItemCount(); ++index) {
        if (tree->topLevelItem(index)->text(0) == text) {
            return tree->topLevelItem(index);
        }
    }
    return nullptr;
}

void addItemTexts(QTreeWidgetItem* item, int columns, QStringList* texts) {
    for (int column = 0; column < columns; ++column) {
        texts->append(item->text(column));
        texts->append(item->toolTip(column));
    }
    for (int index = 0; index < item->childCount(); ++index) {
        addItemTexts(item->child(index), columns, texts);
    }
}

void addViewTexts(QWidget* widget, QStringList* texts) {
    if (auto* tree = qobject_cast<QTreeWidget*>(widget)) {
        addItemTexts(tree->headerItem(), tree->columnCount(), texts);
        for (int index = 0; index < tree->topLevelItemCount(); ++index) {
            addItemTexts(tree->topLevelItem(index), tree->columnCount(), texts);
        }
    }
    if (auto* table = qobject_cast<QTableWidget*>(widget)) {
        for (int column = 0; column < table->columnCount(); ++column) {
            texts->append(table->horizontalHeaderItem(column)->text());
            for (int row = 0; row < table->rowCount(); ++row) {
                texts->append(table->item(row, column)->text());
            }
        }
    }
}

/// Every word on @p root a technician can read or hear.
QStringList visibleTexts(QWidget* root) {
    QStringList texts;
    QList<QWidget*> widgets = root->findChildren<QWidget*>();
    widgets.prepend(root);
    for (QWidget* widget : widgets) {
        texts << widget->windowTitle() << widget->toolTip() << widget->accessibleName()
              << widget->accessibleDescription();
        if (auto* label = qobject_cast<QLabel*>(widget)) {
            texts.append(label->text());
        }
        if (auto* button = qobject_cast<QAbstractButton*>(widget)) {
            texts.append(button->text());
        }
        if (auto* edit = qobject_cast<QLineEdit*>(widget)) {
            texts.append(edit->placeholderText());
        }
        addViewTexts(widget, &texts);
    }
    texts.removeAll(QString());
    return texts;
}

/// The texts that name a flow without saying workflow (the .sakflow file name is the owner's).
QStringList bareFlowTexts(const QStringList& texts) {
    QStringList bad;
    for (const QString& text : texts) {
        QString lowered = text.toLower();
        lowered.remove(QStringLiteral("workflow")).remove(QStringLiteral("sakflow"));
        if (lowered.contains(QStringLiteral("flow"))) {
            bad.append(text);
        }
    }
    return bad;
}

/// The panel's status-bar secondary under @p key; an empty one when it has none.
sak::StatusSecondaryItem statusItem(const sak::FlowsPanel& panel, const QString& key) {
    const sak::PanelChrome* chrome = sak::PanelChrome::find(&panel);
    if (chrome == nullptr) {
        return {};
    }
    const QList<sak::StatusSecondaryItem> items = chrome->secondaries();
    const auto found = std::ranges::find_if(items, [&key](const sak::StatusSecondaryItem& item) {
        return item.key == key;
    });
    return found == items.end() ? sak::StatusSecondaryItem{} : *found;
}

/// Every word the panel puts in the main window's status bar.
QStringList statusTexts(const sak::FlowsPanel& panel) {
    const sak::PanelChrome* chrome = sak::PanelChrome::find(&panel);
    if (chrome == nullptr) {
        return {};
    }
    QStringList texts{chrome->primary(), chrome->primaryToolTip()};
    for (const sak::StatusSecondaryItem& item : chrome->secondaries()) {
        texts << item.text << item.tool_tip;
    }
    texts.removeAll(QString());
    return texts;
}

/// The Log footer row @p host sits in.
const QHBoxLayout* footerRowOf(const sak::PanelFooterHost& host) {
    for (const QHBoxLayout* row : host.parentWidget()->findChildren<QHBoxLayout*>()) {
        if (row->indexOf(&host) >= 0) {
            return row;
        }
    }
    return nullptr;
}

/// What a test's web host saw of the canvas: how often it was asked whether it can load, how
/// many views it made, and what the canvas loaded into the last one, with the sinks it gave it.
struct CanvasHostRecord {
    int asked{0};
    int views_made{0};
    QString qrc_prefix;
    QString entry;
    sak::WebHostBridge* bridge{nullptr};
    /// The last view's sinks, while that view lives (a view drops its sinks when it goes).
    sak::WebHostViewSinks sinks;
    /// Which view (views_made when it was made) the sinks belong to.
    int sinks_of{0};

    /// What the last view says when it refuses something, as the web host's view forwards it.
    void pageFailed(const QString& reason) const {
        if (sinks.page_failed) {
            sinks.page_failed(reason);
        }
    }
    void linkRefused(const QUrl& url, const QString& reason) const {
        if (sinks.link_refused) {
            sinks.link_refused(url, reason);
        }
    }
    /// What the last view says when its page is gone (its renderer stopped).
    void pageGone(const QString& reason) const {
        if (sinks.page_gone) {
            sinks.page_gone(reason);
        }
    }
};

/// A view of the web host's interface with no QtWebEngine behind it: a plain widget, and the
/// bundle, bridge and sinks it was given.
class FakeWebHostView final : public sak::IWebHostView {
public:
    FakeWebHostView(CanvasHostRecord* record, QWidget* parent)
        : m_record(record), m_widget(new QWidget(parent)), m_made_as(record->views_made) {}
    ~FakeWebHostView() override {
        // Its sinks go first, as the web host's own view drops them before its widget.
        if (m_record->sinks_of == m_made_as) {
            m_record->sinks = {};
        }
        delete m_widget.data();
    }
    FakeWebHostView(const FakeWebHostView&) = delete;
    FakeWebHostView& operator=(const FakeWebHostView&) = delete;
    FakeWebHostView(FakeWebHostView&&) = delete;
    FakeWebHostView& operator=(FakeWebHostView&&) = delete;

    std::expected<void, QString> loadBundle(const sak::WebHostBundle& bundle,
                                            sak::WebHostBridge* bridge) override {
        m_record->qrc_prefix = bundle.qrc_prefix;
        m_record->entry = bundle.entry;
        m_record->bridge = bridge;
        return {};
    }
    sak::ShowContentResult showContent(const sak::WebHostContent& /*content*/) override {
        return {};
    }
    void applyTheme() override {}
    [[nodiscard]] QWidget* widget() const override { return m_widget.data(); }
    [[nodiscard]] sak::WebHostProfile profile() const override {
        return sak::WebHostProfile::Trusted;
    }

private:
    CanvasHostRecord* m_record;
    QPointer<QWidget> m_widget;
    int m_made_as;
};

/// A web host whose process is prepared and whose DLL loads (@p loads) or not, with the owner's
/// reason; its views are FakeWebHostView. Everything it is asked goes in @p record.
sak::FlowWebCanvasHost fakeCanvasHost(CanvasHostRecord* record, bool loads) {
    sak::FlowWebCanvasHost host;
    host.prepared = []() -> std::expected<void, QString> {
        return {};
    };
    host.availability = [record, loads] {
        ++record->asked;
        sak::WebHostAvailability web;
        web.available = loads;
        if (!loads) {
            web.user_reason = QString::fromLatin1(sak::kWebHostUnavailableReason);
            web.detail = QString::fromLatin1(kFakeUnavailableDetail);
        }
        return web;
    };
    host.create_view = [record](sak::WebHostViewSinks sinks,
                                QWidget* parent) -> std::unique_ptr<sak::IWebHostView> {
        ++record->views_made;
        record->sinks = sinks;
        record->sinks_of = record->views_made;
        return std::make_unique<FakeWebHostView>(record, parent);
    };
    return host;
}

/// The label under @p root that reads exactly @p text; null when none does.
QLabel* labelReading(const QWidget* root, const QString& text) {
    for (QLabel* label : root->findChildren<QLabel*>()) {
        if (label->text() == text) {
            return label;
        }
    }
    return nullptr;
}

QPushButton* buttonReading(const QWidget* root, const QString& text) {
    for (QPushButton* button : root->findChildren<QPushButton*>()) {
        if (button->text() == text) {
            return button;
        }
    }
    return nullptr;
}

/// How many labels under @p root read exactly @p text.
int labelsReading(const QWidget* root, const QString& text) {
    const QList<QLabel*> labels = root->findChildren<QLabel*>();
    return static_cast<int>(std::ranges::count_if(labels, [&text](const QLabel* label) {
        return label->text() == text;
    }));
}

/// The notice the Workflows tab shows when its canvas stopped.
const QString kCanvasStopped =
    QStringLiteral("The workflow canvas stopped, so the workflow is shown as an outline.");

/// Clicks the Show canvas button under @p root; false when there is none.
bool clickShowCanvas(const QWidget* root) {
    QPushButton* show_canvas = buttonReading(root, QStringLiteral("Show canvas"));
    if (show_canvas == nullptr) {
        return false;
    }
    show_canvas->click();
    return true;
}

/// The last message of @p type that @p sent carried to the page, read back as JSON; empty when
/// it carried none.
QJsonObject lastPageMessageOfType(const QSignalSpy& sent, const QString& type) {
    for (qsizetype index = sent.size() - 1; index >= 0; --index) {
        const QJsonObject message =
            QJsonDocument::fromJson(sent.at(index).at(0).toString().toUtf8()).object();
        if (message.value(QStringLiteral("type")).toString() == type) {
            return message;
        }
    }
    return {};
}

/// What the fake runner's prepare() gives a PowerShell call: a change that needs a lease.
/// The chat's approval service context: Step by step, a lease manager there.
sak::ai::AiApprovalContext chatContext() {
    return sak::ai::AiApprovalContext{.mode = sak::ai::AiAccessMode::AssistedFullAccess,
                                      .unattended_confirmed = false,
                                      .lease_manager_available = true};
}

/// The sessions' clock: monotonic milliseconds a test moves by hand.
qint64& fakeClockMs() {
    static qint64 now = 0;
    return now;
}

/// How many danger questions ("turn Unattended on?") the sessions asked.
int& dangerQuestionsAsked() {
    static int asked = 0;
    return asked;
}

/// The elevated helper's idle limit (kHelperTimeoutMs): idle this long, it exits.
constexpr qint64 kHelperIdleExitMs = qint64{5} * 60 * 1000;

/// The AI and flow side's elevated helper, as a fake that counts UAC prompts: it exits after
/// kHelperIdleExitMs without a message (a refresh or a task), and starting it again is a prompt.
class CountingHelper final : public sak::ai::IAiElevationHelper {
public:
    bool start() override {
        const qint64 now = fakeClockMs();
        if (!m_alive || now - m_last >= kHelperIdleExitMs) {
            ++prompts;
            m_alive = true;
        }
        m_last = now;
        return true;
    }
    bool refresh() override {
        const qint64 now = fakeClockMs();
        if (!m_alive || now - m_last >= kHelperIdleExitMs) {
            m_alive = false;
            return false;
        }
        m_last = now;
        return true;
    }
    void shutdown() override { m_alive = false; }

    int prompts{0};

private:
    bool m_alive{false};
    qint64 m_last{0};
};

/// Without a restore point (Proceed Without), or with one made through @p restore_point (the
/// panel's, read from the connected source); a failed one is answered with the default, Stop.
/// An Unattended session whose danger question is answered yes, without a restore point
/// (Proceed Without) or with one made through @p restore_point (the panel's, read from the
/// connected source); a failed one is answered with the default, Stop. Its helper is the panel's
/// hold, @p elevation, on the connected source's helper.
std::unique_ptr<sak::ai::UnattendedSession> unattendedSession(
    std::function<void(sak::ai::UnattendedRestorePointDone)> restore_point,
    std::unique_ptr<sak::ai::UnattendedElevationHold> elevation,
    bool with_restore_point) {
    sak::ai::UnattendedSessionSeams seams;
    seams.prompt = [with_restore_point](const sak::ai::UnattendedPrompt& prompt) {
        switch (prompt.kind) {
        case sak::ai::UnattendedPromptKind::Danger:
            ++dangerQuestionsAsked();
            return sak::ai::UnattendedPromptChoice::Accept;
        case sak::ai::UnattendedPromptKind::RestorePoint:
            return with_restore_point ? sak::ai::UnattendedPromptChoice::Accept
                                      : sak::ai::UnattendedPromptChoice::Secondary;
        case sak::ai::UnattendedPromptKind::RestorePointFailed:
            break;
        }
        return sak::ai::UnattendedPromptChoice::Cancel;
    };
    seams.create_restore_point_async = std::move(restore_point);
    seams.elevation = std::move(elevation);
    seams.clock_ms = [] {
        return fakeClockMs();
    };
    seams.refresh_timer = false;
    return std::make_unique<sak::ai::UnattendedSession>(std::move(seams));
}

std::unique_ptr<sak::ai::UnattendedSession> grantedUnattended(
    QWidget* /*parent*/,
    std::function<void(sak::ai::UnattendedRestorePointDone)> restore_point,
    std::unique_ptr<sak::ai::UnattendedElevationHold> elevation) {
    return unattendedSession(std::move(restore_point), std::move(elevation), false);
}

std::unique_ptr<sak::ai::UnattendedSession> restoringUnattended(
    QWidget* /*parent*/,
    std::function<void(sak::ai::UnattendedRestorePointDone)> restore_point,
    std::unique_ptr<sak::ai::UnattendedElevationHold> elevation) {
    return unattendedSession(std::move(restore_point), std::move(elevation), true);
}

/// Every runs folder a test handed to a panel (keepRunsIn), for cleanup() to check it is gone.
QStringList& handedRunsFolders() {
    static QStringList folders;
    return folders;
}

/// The Unattended prompt for the failed restore point, as the session builds it.
sak::ai::UnattendedPrompt failedRestorePointPrompt() {
    return sak::ai::UnattendedSession::restorePointFailedPrompt(
        QStringLiteral("System Restore is turned off"));
}

/// How a test answers one of Unattended's native questions.
enum class QuestionAnswer : std::uint8_t {
    Enter,   ///< the highlighted default button
    Escape,  ///< the back-out key
    Close,   ///< the window closed
    Accept,  ///< a press of the accept button
};

/// What askUnattendedQuestion gave, and the text of the button its dialog highlighted.
struct QuestionOutcome {
    sak::ai::UnattendedPromptChoice choice{sak::ai::UnattendedPromptChoice::Cancel};
    QString default_text;
};

/// Answers askUnattendedQuestion's dialog for @p prompt with @p how, as the technician would.
QuestionOutcome answerQuestion(const sak::ai::UnattendedPrompt& prompt, QuestionAnswer how) {
    const auto default_text = std::make_shared<QString>();
    QTimer::singleShot(0, [how, default_text, accept_text = prompt.accept_text] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (box == nullptr) {
            return;
        }
        if (box->defaultButton() != nullptr) {
            *default_text = box->defaultButton()->text();
        }
        switch (how) {
        case QuestionAnswer::Enter:
            QTest::keyClick(box, Qt::Key_Return);
            break;
        case QuestionAnswer::Escape:
            QTest::keyClick(box, Qt::Key_Escape);
            break;
        case QuestionAnswer::Close:
            box->close();
            break;
        case QuestionAnswer::Accept:
            for (QAbstractButton* button : box->buttons()) {
                if (button->text() == accept_text) {
                    button->click();
                }
            }
            break;
        }
    });
    const sak::ai::UnattendedPromptChoice choice = sak::askUnattendedQuestion(nullptr, prompt);
    return {.choice = choice, .default_text = *default_text};
}

/// What a chat's run_workflow call of the disk check asks, in @p mode, as call @p call_id.
FlowChatRunRequest chatRequest(FlowRunMode mode, const QString& call_id) {
    return FlowChatRunRequest{
        .chat_id = QStringLiteral("chat-1"),
        .turn_id = QStringLiteral("turn-1"),
        .call_id = call_id,
        .item_id = QStringLiteral("item-") + call_id,
        .flow_id = kDiskCheck,
        .inputs = {},
        .mode = mode,
        .user_message = QStringLiteral("check the disk"),
    };
}

/// A chat that records what a run tells it.
class ChatSink final : public IFlowChatSink {
public:
    void postEvent(const sak::ai::AiAgentEvent& /*event*/) override {}
    void callFinished(const FlowChatCallResult& result) override { results.append(result); }
    QList<FlowChatCallResult> results;
};

/// The workflow ids @p entries lists.
QStringList catalogIds(const QList<FlowChatCatalogEntry>& entries) {
    QStringList ids;
    for (const FlowChatCatalogEntry& entry : entries) {
        ids.append(entry.flow_id);
    }
    ids.sort();
    return ids;
}

sak::ai::AiToolPreparation leasedShellPreparation() {
    sak::ai::AiToolPreparation preparation;
    preparation.mutating = true;
    preparation.query.tool_name = QStringLiteral("run_powershell");
    preparation.query.tool_class = sak::ai::AiToolClass::Shell;
    preparation.query.policy_decision.allowed = true;
    preparation.query.policy_decision.risky_change = true;
    preparation.query.policy_decision.requires_lease = true;
    preparation.subject.kind = QStringLiteral("tool");
    preparation.subject.tool_name = QStringLiteral("run_powershell");
    return preparation;
}

}  // namespace

class FlowsPanelTests : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void cleanup();
    void libraryListsBothGroupsAndCountsInTheStatusBar();
    void footerHoldsTheLibraryActions();
    void thePanesStandOffTheirDivider();
    void statusShowsTheCheckAndEachOutcome();
    void outlineShowsTheSelectedWorkflow();
    void buttonsFollowTheSelection();
    void duplicateAddsAnEditableCopy();
    void deleteTakesOnlyYourOwn();
    void importReviewListsEveryCommand();
    void importIsRefusedWhileTheIdClashes();
    void importReviewShowsEveryPart();
    void importReviewShowsAWholeCommand();
    void outlineShowsAWholeCommand();
    void onlyAnImportedWorkflowShowsItsOrigin();
    void outlineNamesThePartAFindingIsIn();
    void everyWordSaysWorkflow();
    void libraryNamesAreCutInTheMiddleAndWholeInTheirTooltips();
    void libraryNameColumnTakesTheRoomAndScrollsSideways();
    void canvasUnavailableShowsThePlainReasonAndMakesNoView();
    void canvasIsMadeAfterTheFirstShowAndLoadsTheWorkflowPage();
    void aCanvasWhosePageIsGoneGivesWayToTheOutline();
    void aRefusalKeepsTheCanvas();
    void showCanvasMakesANewCanvasThatShowsTheOpenRun();
    void runProgressIsInTheStatusBar();
    void runGoesThroughTheConnectedToolRunner();
    void chatRunsAreThePanelsOwnOverItsLibrary();
    void chatForwarder_unjoined_refusesEveryCallWithItsReason();
    void chatForwarder_joined_delegatesToThePanelsRuns_andJoinsOnce();
    void chatForwarder_afterThePanelIsDestroyed_refusesEveryCall();
    void chatForwarder_letsGoBeforeThePanelsRunsGo();
    void aChatRunIsKeptInThePanelsRunStore();
    void anUnattendedTabRunRefusesAnUnattendedChatRun();
    void anUnattendedChatRunRefusesAnUnattendedTabRun();
    void theTabsRestorePointIsMadeThroughTheConnectedSource();
    void aTabRunWhoseRestorePointCannotBeMadeDoesNotStart();
    void theRestorePointQuestionsStopByDefault();
    void aQuestionsDefaultIsWhatEnterGivesAndEscapeAlwaysCancels();
    void aMissingOrInvalidDefaultChoiceStops();
    void aRestorePointQuestionNeverDefaultsToGoingOn();
    void anUnattendedRunHoldsTheAiHelperAcrossIdleSteps();
    void aChatAndItsOwnWorkflowRunShareUnattended();
    void anEmptyChatIdNeverMatchesAHolder();
    void anUnattendedChatsWorkflowAsksItsOwnDangerQuestion();
    // Last: it changes the application's theme.
    void canvasGetsTheStatusBarsErrorAndWarningTones();

private:
    /// Keeps @p panel's runs in @p runs, with no disk reader and no Unattended session, and
    /// records @p runs for cleanup(). Declare @p runs BEFORE the panel (the Bench): the run store
    /// holds its folder open without delete sharing (no_follow), so the folder can go only after
    /// the panel has.
    static void keepRunsIn(sak::FlowsPanel& panel, const QTemporaryDir& runs);
    /// keepRunsIn(), with an Unattended session that turns on without a restore point, and
    /// @p runner (holding every call it starts) connected with a lease manager and a counting
    /// helper (returned) as the AI and flow side's elevated helper.
    static std::shared_ptr<CountingHelper> runUnattendedOn(sak::FlowsPanel& panel,
                                                           const QTemporaryDir& runs,
                                                           sak::test::AiFakeToolRunner& runner);
};

void FlowsPanelTests::libraryListsBothGroupsAndCountsInTheStatusBar() {
    Bench bench;
    QVERIFY(bench.ready);
    bench.panel->show();
    QTreeWidget* tree = bench.panel->m_tree;
    QCOMPARE(tree->topLevelItemCount(), 2);
    QCOMPARE(tree->topLevelItem(0)->text(sak::FlowsPanel::kNameColumn), QStringLiteral("Built-in"));
    QCOMPARE(tree->topLevelItem(0)->childCount(), 3);
    QCOMPARE(tree->topLevelItem(1)->text(sak::FlowsPanel::kNameColumn),
             QStringLiteral("My workflows"));
    QCOMPARE(tree->topLevelItem(1)->childCount(), 1);
    QCOMPARE(tree->topLevelItem(1)->child(0)->text(sak::FlowsPanel::kNameColumn), kShopCheck);
    QTreeWidgetItem* risky = childWithText(tree->topLevelItem(0), QStringLiteral("Risky cleanup"));
    QVERIFY(risky != nullptr);
    QVERIFY2(risky->text(sak::FlowsPanel::kCheckColumn).contains(QStringLiteral("error")),
             qPrintable(risky->text(sak::FlowsPanel::kCheckColumn)));
    // The count is the panel's status, which the main window's status bar shows in place of
    // "Ready" while the tab is shown (owner, 2026-11-19).
    const sak::PanelChrome* chrome = sak::PanelChrome::find(bench.panel.get());
    QVERIFY(chrome != nullptr);
    QCOMPARE(chrome->primary(), QStringLiteral("4 workflows"));
    QCOMPARE(chrome->primaryTone(), sak::StatusTone::Normal);
    // Nothing is selected yet, and nothing has been done.
    QVERIFY(statusItem(*bench.panel, QStringLiteral("check")).text.isEmpty());
    QVERIFY(statusItem(*bench.panel, QStringLiteral("result")).text.isEmpty());
}

// The owner (2026-11-19): a panel's actions sit in its page's Log footer row, put there through
// its PanelChrome in role order, never into the row by hand. As a sub-tab the panel has no Log
// row of its own: the page that holds it (the AI panel's) has the one. New workflow, Import...
// and Export... are three library actions, none the page's primary step; Duplicate and Delete
// stay with the selected workflow in its pane's header.
void FlowsPanelTests::footerHoldsTheLibraryActions() {
    // The page that holds the panel, with its one Log footer row under it, as the AI panel has.
    QWidget page;
    auto* page_layout = new QVBoxLayout(&page);
    auto* toggle = new sak::LogToggleSwitch(QStringLiteral("Log"), &page);
    Bench bench;  // After the page: the panel goes before the page that holds it.
    QVERIFY(bench.ready);
    sak::FlowsPanel* panel = bench.panel.get();
    page_layout->addWidget(panel, 1);
    sak::addLogFooter(page_layout, toggle);
    QVERIFY2(panel->findChild<sak::PanelFooterHost*>() == nullptr,
             "the Workflows panel has a Log footer row of its own");
    QVERIFY(panel->findChild<sak::LogToggleSwitch*>() == nullptr);
    page.show();
    QCoreApplication::processEvents();
    const sak::PanelChrome* chrome = sak::PanelChrome::find(panel);
    QVERIFY(chrome != nullptr);
    QWidget* actions = chrome->footerActions();
    QVERIFY(actions != nullptr);
    const QList<QPushButton*> expected{
        panel->m_new_button,
        panel->m_import_button,
        panel->m_export_button,
    };
    for (int index = 0; index < expected.size(); ++index) {
        QPushButton* button = expected.at(index);
        QVERIFY2(actions->isAncestorOf(button), qPrintable(button->text()));
        QCOMPARE(button->property(sak::kFooterRoleProperty).toInt(),
                 static_cast<int>(sak::FooterRole::Action));
        QCOMPARE(actions->layout()->indexOf(button), index);
    }
    QVERIFY(!actions->isAncestorOf(panel->m_duplicate_button));
    QVERIFY(!actions->isAncestorOf(panel->m_delete_button));
    // Five filled buttons in a row said nothing about which one matters (screen check,
    // 2027-01-01): New workflow is filled, the rest are not.
    QVERIFY(panel->m_new_button->styleSheet() != sak::ui::kSecondaryButtonStyle);
    for (const QPushButton* button : {panel->m_import_button,
                                      panel->m_export_button,
                                      panel->m_duplicate_button,
                                      panel->m_delete_button}) {
        QVERIFY2(button->styleSheet() == sak::ui::kSecondaryButtonStyle,
                 qPrintable(button->text()));
    }

    // The row itself holds the Log switch and the host that shows the actions, nothing else.
    const auto* host = page.findChild<sak::PanelFooterHost*>(QString(), Qt::FindDirectChildrenOnly);
    QVERIFY(host != nullptr);
    QTRY_VERIFY(host->shownChrome() == chrome);
    QVERIFY(host->isAncestorOf(actions));
    QVERIFY(actions->isVisible());
    const QHBoxLayout* row = footerRowOf(*host);
    QVERIFY(row != nullptr);
    QVERIFY(row->indexOf(toggle) >= 0);
    for (int index = 0; index < row->count(); ++index) {
        const QWidget* widget = row->itemAt(index)->widget();
        QVERIFY2(widget == nullptr || widget == host || widget == toggle,
                 widget == nullptr ? "" : widget->metaObject()->className());
    }
}

// The list touched the divider on one side and the heading and buttons on the other (screen check,
// 2027-01-01).
void FlowsPanelTests::thePanesStandOffTheirDivider() {
    Bench bench;
    QVERIFY(bench.ready);
    const sak::FlowsPanel* panel = bench.panel.get();
    const auto* splitter = panel->findChild<QSplitter*>();
    QVERIFY(splitter != nullptr);
    QCOMPARE(splitter->count(), 2);
    QCOMPARE(splitter->widget(0)->layout()->contentsMargins().right(), sak::ui::kSpacingMedium);
    QCOMPARE(splitter->widget(1)->layout()->contentsMargins().left(), sak::ui::kSpacingMedium);
}

// The status bar says the count, the selected workflow's check in its color, and what the last
// action did: a success beside the count, an error in the primary in the error color until an
// action succeeds, the count then beside it.
void FlowsPanelTests::statusShowsTheCheckAndEachOutcome() {
    Bench bench;
    QVERIFY(bench.ready);
    sak::FlowsPanel* panel = bench.panel.get();
    const sak::PanelChrome* chrome = sak::PanelChrome::find(panel);
    QVERIFY(chrome != nullptr);

    panel->selectWorkflow(kRiskyCleanup);
    sak::StatusSecondaryItem check = statusItem(*panel, QStringLiteral("check"));
    QVERIFY2(check.text.startsWith(QStringLiteral("Check: ")) &&
                 check.text.contains(QStringLiteral("error")),
             qPrintable(check.text));
    QCOMPARE(check.tone, sak::StatusTone::Error);
    QVERIFY(check.tool_tip.contains(QStringLiteral("Risky cleanup")));

    // The same words as the selected row's Check column.
    panel->selectWorkflow(bench.user_id);
    QVERIFY(panel->m_tree->currentItem() != nullptr);
    check = statusItem(*panel, QStringLiteral("check"));
    QCOMPARE(check.text,
             QStringLiteral("Check: ") +
                 panel->m_tree->currentItem()->text(sak::FlowsPanel::kCheckColumn));

    panel->selectWorkflow(kDiskCheck);
    QVERIFY(panel->duplicateSelected());
    QCOMPARE(chrome->primary(), QStringLiteral("5 workflows"));
    QCOMPARE(chrome->primaryTone(), sak::StatusTone::Normal);
    const sak::StatusSecondaryItem done = statusItem(*panel, QStringLiteral("result"));
    QVERIFY2(done.text.startsWith(QStringLiteral("Duplicated")), qPrintable(done.text));
    QCOMPARE(done.tone, sak::StatusTone::Success);

    // A built-in cannot be deleted: the refusal takes the primary, in the error color.
    panel->selectWorkflow(kDiskCheck);
    QVERIFY(!panel->removeSelected(QStringLiteral("not used here")));
    QVERIFY2(chrome->primary().contains(QStringLiteral("was not deleted")),
             qPrintable(chrome->primary()));
    QCOMPARE(chrome->primaryTone(), sak::StatusTone::Error);
    QCOMPARE(chrome->primaryToolTip(), chrome->primary());
    QCOMPARE(statusItem(*panel, QStringLiteral("count")).text, QStringLiteral("5 workflows"));
    QVERIFY(statusItem(*panel, QStringLiteral("result")).text.isEmpty());
    // The panel draws no error row of its own: its store is fine, so its notice stays hidden.
    QVERIFY(panel->m_error->isHidden());

    QVERIFY(panel->duplicateSelected());
    QCOMPARE(chrome->primary(), QStringLiteral("6 workflows"));
    QCOMPARE(chrome->primaryTone(), sak::StatusTone::Normal);
    QVERIFY(statusItem(*panel, QStringLiteral("count")).text.isEmpty());
    QCOMPARE(statusItem(*panel, QStringLiteral("result")).tone, sak::StatusTone::Success);
}

void FlowsPanelTests::outlineShowsTheSelectedWorkflow() {
    Bench bench;
    QVERIFY(bench.ready);
    bench.panel->selectWorkflow(kTidyTemp);
    QCOMPARE(bench.panel->selectedId(), kTidyTemp);
    sak::FlowOutlineView* outline = bench.panel->m_outline;
    QCOMPARE(outline->m_title->text(), QStringLiteral("Tidy the temp folder"));
    QCOMPARE(outline->m_summary->text(), QStringLiteral("Reads the disk's health."));
    QVERIFY(outline->m_meta->text().contains(QStringLiteral("Built into S.A.K.")));
    QTreeWidgetItem* steps = topLevelWithText(outline->m_tree, QStringLiteral("Steps"));
    QVERIFY(steps != nullptr);
    QCOMPARE(steps->childCount(), 4);
    QCOMPARE(steps->child(0)->text(sak::FlowOutlineView::kItemColumn), QStringLiteral("1. Begin"));
    QCOMPARE(steps->child(1)->text(sak::FlowOutlineView::kRiskColumn), QStringLiteral("read only"));
    QCOMPARE(steps->child(1)->text(sak::FlowOutlineView::kDetailsColumn),
             QStringLiteral("PowerShell: Get-Volume"));
    QCOMPARE(steps->child(2)->text(sak::FlowOutlineView::kRiskColumn),
             QStringLiteral("system change"));
    QCOMPARE(steps->child(3)->text(sak::FlowOutlineView::kItemColumn),
             QStringLiteral("4. Write the report"));
    QVERIFY(topLevelWithText(outline->m_tree, QStringLiteral("Check")) != nullptr);

    bench.panel->selectWorkflow(kRiskyCleanup);
    QTreeWidgetItem* check = topLevelWithText(outline->m_tree, QStringLiteral("Check"));
    QVERIFY(check != nullptr);
    bool has_error = false;
    for (int index = 0; index < check->childCount(); ++index) {
        has_error = has_error || check->child(index)->text(sak::FlowOutlineView::kKindColumn) ==
                                     QLatin1String(FlowLint::kError);
    }
    QVERIFY(has_error);

    bench.panel->selectWorkflow({});
    QCOMPARE(outline->m_tree->topLevelItemCount(), 0);
    QVERIFY(outline->m_title->isHidden());
}

void FlowsPanelTests::buttonsFollowTheSelection() {
    Bench bench;
    QVERIFY(bench.ready);
    sak::FlowsPanel* panel = bench.panel.get();
    QVERIFY(panel->m_new_button->isEnabled());
    QVERIFY(panel->m_import_button->isEnabled());
    QVERIFY(!panel->m_export_button->isEnabled());
    QVERIFY(!panel->m_duplicate_button->isEnabled());
    QVERIFY(!panel->m_delete_button->isEnabled());

    panel->selectWorkflow(kDiskCheck);
    QVERIFY(panel->m_export_button->isEnabled());
    QVERIFY(panel->m_duplicate_button->isEnabled());
    QVERIFY(!panel->m_delete_button->isEnabled());
    QVERIFY2(panel->m_delete_button->toolTip().contains(QStringLiteral("built-in")),
             qPrintable(panel->m_delete_button->toolTip()));

    panel->selectWorkflow(bench.user_id);
    QVERIFY(panel->m_export_button->isEnabled());
    QVERIFY(panel->m_duplicate_button->isEnabled());
    QVERIFY(panel->m_delete_button->isEnabled());
}

void FlowsPanelTests::duplicateAddsAnEditableCopy() {
    Bench bench;
    QVERIFY(bench.ready);
    sak::FlowsPanel* panel = bench.panel.get();
    panel->selectWorkflow(kDiskCheck);
    QVERIFY(panel->duplicateSelected());
    QCOMPARE(panel->m_tree->topLevelItem(1)->childCount(), 2);
    QCOMPARE(panel->selectedId(), QStringLiteral("disk-check-copy"));
    QVERIFY(panel->m_delete_button->isEnabled());
    QVERIFY(panel->m_outline->m_meta->text().contains(QStringLiteral("Copied from disk-check.")));
    QVERIFY(!statusItem(*panel, QStringLiteral("result")).text.isEmpty());
    QVERIFY(panel->m_error->isHidden());
}

void FlowsPanelTests::deleteTakesOnlyYourOwn() {
    Bench bench;
    QVERIFY(bench.ready);
    sak::FlowsPanel* panel = bench.panel.get();
    panel->selectWorkflow(kDiskCheck);
    QVERIFY(!panel->removeSelected(QStringLiteral("not used here")));
    QCOMPARE(sak::PanelChrome::of(panel)->primaryTone(), sak::StatusTone::Error);
    QVERIFY(bench.library->item(kDiskCheck).has_value());

    panel->selectWorkflow(bench.user_id);
    QVERIFY(panel->removeSelected(QStringLiteral("replaced")));
    QVERIFY(!bench.library->item(bench.user_id).has_value());
    QVERIFY(panel->selectedId().isEmpty());
    QVERIFY(panel->m_error->isHidden());
    QCOMPARE(sak::PanelChrome::of(panel)->primaryTone(), sak::StatusTone::Normal);
    // "My workflows" says it is empty instead of showing nothing.
    QCOMPARE(panel->m_tree->topLevelItem(1)->childCount(), 1);
    QVERIFY(panel->m_tree->topLevelItem(1)->child(0)->data(0, Qt::UserRole).toString().isEmpty());
}

void FlowsPanelTests::importReviewListsEveryCommand() {
    Bench bench;
    QVERIFY(bench.ready);
    const auto bytes = bench.library->exportBytes(kTidyTemp);
    QVERIFY(bytes.has_value());
    const auto review = bench.library->previewImport(*bytes);
    QVERIFY2(review.has_value(), qPrintable(review ? QString() : review.error()));
    sak::FlowImportDialog dialog(
        *review,
        QStringLiteral("tidy-temp.sakflow"),
        [&bench](const QString& id) { return bench.library->importIdProblem(id); },
        bench.library->freeId(review->flow_id));
    QTableWidget* commands = dialog.m_commands;
    QCOMPARE(commands->rowCount(), 2);
    QCOMPARE(commands->rowCount(), static_cast<int>(review->commands.size()));
    QVERIFY(commands->item(0, sak::FlowImportDialog::kRunsColumn)
                ->text()
                .contains(QStringLiteral("Get-Volume")));
    QVERIFY(commands->item(1, sak::FlowImportDialog::kRunsColumn)
                ->text()
                .contains(QStringLiteral("Remove-Item")));
    QCOMPARE(commands->item(1, sak::FlowImportDialog::kRiskColumn)->text(),
             QStringLiteral("system change"));
    // S.A.K.'s own class for each: the read-only command reads, the removal changes the system.
    QCOMPARE(commands->item(0, sak::FlowImportDialog::kClassColumn)->text(),
             QStringLiteral("read only"));
    QCOMPARE(commands->item(1, sak::FlowImportDialog::kClassColumn)->text(),
             QStringLiteral("system change"));
}

void FlowsPanelTests::importIsRefusedWhileTheIdClashes() {
    Bench bench;
    QVERIFY(bench.ready);
    const auto bytes = bench.library->exportBytes(kDiskCheck);
    QVERIFY(bytes.has_value());
    const auto review = bench.library->previewImport(*bytes);
    QVERIFY(review.has_value());
    QVERIFY(review->id_taken);
    sak::FlowImportDialog dialog(
        *review,
        QStringLiteral("disk-check.sakflow"),
        [&bench](const QString& id) { return bench.library->importIdProblem(id); },
        bench.library->freeId(review->flow_id));
    QCOMPARE(dialog.chosenId(), kDiskCheck);
    QVERIFY(!dialog.canImport());
    QVERIFY(!dialog.m_import_button->isEnabled());
    QVERIFY(!dialog.m_id_problem_label->isHidden());
    QVERIFY2(dialog.m_id_problem_label->text().contains(QStringLiteral("disk-check-2")),
             qPrintable(dialog.m_id_problem_label->text()));
    dialog.accept();
    QVERIFY(dialog.result() != QDialog::Accepted);

    dialog.m_id_edit->setText(QStringLiteral("Not An Id"));
    QVERIFY(!dialog.m_import_button->isEnabled());
    dialog.m_id_edit->setText(QStringLiteral("disk-check-2"));
    QVERIFY(dialog.m_import_button->isEnabled());
    QVERIFY(dialog.m_id_problem_label->isHidden());

    QVERIFY(bench.panel->commitImport(
        *review, dialog.chosenId(), QStringLiteral("disk-check.sakflow")));
    QCOMPARE(bench.panel->selectedId(), QStringLiteral("disk-check-2"));
    const std::optional<FlowLibraryItem> built_in = bench.library->item(kDiskCheck);
    QVERIFY(built_in.has_value());
    QVERIFY(built_in->built_in);
}

void FlowsPanelTests::importReviewShowsEveryPart() {
    Bench bench;
    QVERIFY(bench.ready);
    // The workflow comes from another drive's built-ins, with its three parts.
    QTemporaryDir source;
    const QString flow_id = QStringLiteral("three-parts");
    QVERIFY(
        plantIn(source, FlowCollection::Parts, QString::fromLatin1(kSamePartId), sameWordsPart()));
    QVERIFY(plantIn(
        source, FlowCollection::Parts, QString::fromLatin1(kDifferingPartId), minimalPart()));
    QVERIFY(
        plantIn(source, FlowCollection::Parts, QString::fromLatin1(kCommandPartId), commandPart()));
    QVERIFY(plantIn(source, FlowCollection::Flows, flow_id, flowUsingThreeParts()));
    const FlowLibrary from(source.path(), nullptr, FlowLintContext{}, QStringLiteral("read only"));
    const auto bytes = from.exportBytes(flow_id);
    QVERIFY2(bytes.has_value(), qPrintable(bytes ? QString() : bytes.error()));
    // This drive has the first part as it is and the second in its own words.
    QVERIFY(plantIn(
        bench.built_in, FlowCollection::Parts, QString::fromLatin1(kSamePartId), sameWordsPart()));
    QVERIFY(plantIn(bench.built_in,
                    FlowCollection::Parts,
                    QString::fromLatin1(kDifferingPartId),
                    ourDifferingPart()));
    bench.library->reload();
    const auto review = bench.library->previewImport(*bytes);
    QVERIFY2(review.has_value(), qPrintable(review ? QString() : review.error()));
    sak::FlowImportDialog dialog(
        *review,
        QStringLiteral("three-parts.sakflow"),
        [&bench](const QString& id) { return bench.library->importIdProblem(id); },
        bench.library->freeId(review->flow_id));
    QTableWidget* parts = dialog.m_parts;
    QCOMPARE(parts->rowCount(), 3);
    QCOMPARE(parts->item(0, sak::FlowImportDialog::kPartIdColumn)->text(),
             QString::fromLatin1(kCommandPartId));
    QCOMPARE(parts->item(0, sak::FlowImportDialog::kOutcomeColumn)->text(),
             QStringLiteral("Added"));
    QCOMPARE(parts->item(1, sak::FlowImportDialog::kPartIdColumn)->text(),
             QString::fromLatin1(kDifferingPartId));
    QVERIFY2(parts->item(1, sak::FlowImportDialog::kOutcomeColumn)
                 ->text()
                 .startsWith(QStringLiteral("Comes in as %1-imported:")
                                 .arg(QString::fromLatin1(kDifferingPartId))),
             qPrintable(parts->item(1, sak::FlowImportDialog::kOutcomeColumn)->text()));
    QCOMPARE(parts->item(2, sak::FlowImportDialog::kPartIdColumn)->text(),
             QString::fromLatin1(kSamePartId));
    QCOMPARE(parts->item(2, sak::FlowImportDialog::kOutcomeColumn)->text(),
             QStringLiteral("Already here, the same: the one here is used"));
    // The part's command is in the command table, with its class.
    QTableWidget* commands = dialog.m_commands;
    QCOMPARE(commands->rowCount(), 1);
    QCOMPARE(commands->item(0, sak::FlowImportDialog::kRunsColumn)->text(),
             QStringLiteral("PowerShell: %1").arg(QString::fromLatin1(kPartCommand)));
    QCOMPARE(commands->item(0, sak::FlowImportDialog::kClassColumn)->text(),
             QStringLiteral("system change"));
}

void FlowsPanelTests::importReviewShowsAWholeCommand() {
    FlowBundleCommand command;
    command.node_id = QStringLiteral("scan");
    command.title = QStringLiteral("Read the disks");
    command.tool = QStringLiteral("run_powershell");
    command.operation = QStringLiteral("diagnose");
    command.command = kThreeLines;
    command.risk = QStringLiteral("read_only");
    command.policy_class = QStringLiteral("read_only");
    FlowBundleReview review;
    review.flow_id = kDiskCheck;
    review.flow_name = QStringLiteral("Check the disk");
    review.commands.append(command);
    sak::FlowImportDialog dialog(
        review, QStringLiteral("disk-check.sakflow"), [](const QString&) { return QString(); }, {});
    // The dialog names the workflow by the title its file gives it.
    const QList<QLabel*> labels = dialog.findChildren<QLabel*>();
    QVERIFY(std::ranges::any_of(labels, [](const QLabel* label) {
        return label->text().contains(QStringLiteral("Check the disk"));
    }));
    // The cell says there is more than it shows; the view below shows all of it.
    const QString cell = dialog.m_commands->item(0, sak::FlowImportDialog::kRunsColumn)->text();
    QVERIFY2(!cell.contains(QStringLiteral("Get-Partition")), qPrintable(cell));
    QVERIFY2(cell.contains(QStringLiteral("3 lines")), qPrintable(cell));
    QCOMPARE(dialog.m_commands->currentRow(), 0);
    const QString shown = dialog.m_command_text->toPlainText();
    QVERIFY2(shown.contains(QStringLiteral("PowerShell: ") + kThreeLines), qPrintable(shown));
}

// The screen check, 2027-01-01: 25 built-in workflows showed the notes of their own conversion.
void FlowsPanelTests::onlyAnImportedWorkflowShowsItsOrigin() {
    const QString origin = QStringLiteral("Imported from a file made by another technician.");
    sak::flow::FlowOutline outline = threeLineOutline();
    outline.origin = origin;
    sak::FlowOutlineView view;
    outline.built_in = true;
    view.showOutline(outline);
    QVERIFY2(!view.m_meta->text().contains(origin), qPrintable(view.m_meta->text()));
    outline.built_in = false;
    view.showOutline(outline);
    QVERIFY2(view.m_meta->text().contains(origin), qPrintable(view.m_meta->text()));
}

void FlowsPanelTests::outlineShowsAWholeCommand() {
    sak::FlowOutlineView view;
    view.showOutline(threeLineOutline());
    QTreeWidgetItem* steps = topLevelWithText(view.m_tree, QStringLiteral("Steps"));
    QVERIFY(steps != nullptr);
    QCOMPARE(steps->childCount(), 1);
    QTreeWidgetItem* row = steps->child(0);
    const QString cell = row->text(sak::FlowOutlineView::kDetailsColumn);
    QVERIFY2(!cell.contains(QStringLiteral("Get-Partition")), qPrintable(cell));
    QVERIFY2(cell.contains(QStringLiteral("3 lines")), qPrintable(cell));
    view.m_tree->setCurrentItem(row);
    const QString shown = view.m_full_text->toPlainText();
    QVERIFY2(shown.contains(QStringLiteral("PowerShell: ") + kThreeLines), qPrintable(shown));
    view.showOutline(std::nullopt);
    QVERIFY(view.m_full_text->toPlainText().isEmpty());
}

void FlowsPanelTests::outlineNamesThePartAFindingIsIn() {
    const QString part = QStringLiteral("part-call-ahead");
    FlowLintFinding finding;
    finding.level = QString::fromLatin1(FlowLint::kError);
    finding.rule = QStringLiteral("secret");
    finding.file = FlowSchema::fileOf(FlowCollection::Parts, part);
    finding.path = QStringLiteral("(document)");
    finding.message = QStringLiteral("holds an email address");
    FlowOutline outline = threeLineOutline();
    outline.parts = QStringList{part};
    outline.findings.append(finding);
    sak::FlowOutlineView view;
    view.showOutline(outline);
    QTreeWidgetItem* check = topLevelWithText(view.m_tree, QStringLiteral("Check"));
    QVERIFY(check != nullptr);
    QCOMPARE(check->childCount(), 1);
    QCOMPARE(check->child(0)->text(sak::FlowOutlineView::kDetailsColumn),
             QStringLiteral("in the part part-call-ahead: (document)"));
}

void FlowsPanelTests::everyWordSaysWorkflow() {
    Bench bench;
    QVERIFY(bench.ready);
    bench.panel->show();
    bench.panel->selectWorkflow(kTidyTemp);
    QStringList texts = visibleTexts(bench.panel.get()) + statusTexts(*bench.panel);
    bench.panel->selectWorkflow(kDiskCheck);
    texts += visibleTexts(bench.panel.get()) + statusTexts(*bench.panel);
    bench.panel->selectWorkflow(kRiskyCleanup);
    texts += visibleTexts(bench.panel.get()) + statusTexts(*bench.panel);
    // What the status bar says after refusals and a success. A copy of Risky cleanup keeps its
    // check error, which the store refuses to save; Check the disk copies cleanly.
    QVERIFY(!bench.panel->duplicateSelected());
    texts += statusTexts(*bench.panel);
    bench.panel->selectWorkflow(kDiskCheck);
    QVERIFY(!bench.panel->removeSelected(QStringLiteral("not used here")));
    texts += statusTexts(*bench.panel);
    QVERIFY(bench.panel->duplicateSelected());
    texts += statusTexts(*bench.panel);
    QVERIFY(texts.contains(QStringLiteral("New workflow")));
    QVERIFY(texts.contains(QStringLiteral("4 workflows")));
    const auto bytes = bench.library->exportBytes(kDiskCheck);
    QVERIFY(bytes.has_value());
    const auto review = bench.library->previewImport(*bytes);
    QVERIFY(review.has_value());
    sak::FlowImportDialog dialog(
        *review,
        QStringLiteral("disk-check.sakflow"),
        [&bench](const QString& id) { return bench.library->importIdProblem(id); },
        bench.library->freeId(review->flow_id));
    texts += visibleTexts(&dialog);
    QVERIFY(texts.contains(QStringLiteral("Import workflow")));
    const QStringList bad = bareFlowTexts(texts);
    QVERIFY2(bad.isEmpty(), qPrintable(bad.join(QStringLiteral(" | "))));
}

// The owner (2026-11-19, UI standard "Tables and lists"): a name too long for its column is cut
// in the middle, so its start and its end both show, and its tooltip has it whole.
void FlowsPanelTests::libraryNamesAreCutInTheMiddleAndWholeInTheirTooltips() {
    ShippedBench bench;
    QVERIFY(QTest::qWaitForWindowExposed(bench.panel.get()));
    QTreeWidget* tree = bench.panel->m_tree;
    const QString longest_name = widestName(bench.built_in_names, tree->fontMetrics());
    QVERIFY(!longest_name.isEmpty());
    QCOMPARE(tree->textElideMode(), Qt::ElideMiddle);
    QTreeWidgetItem* longest = childWithText(tree->topLevelItem(0), longest_name);
    QVERIFY(longest != nullptr);
    QCOMPARE(longest->toolTip(sak::FlowsPanel::kNameColumn), longest_name);
    // As its cell draws it once the columns are fitted (queued; a child row sits two indentation
    // steps in): the name's start and its end both show, whether the whole name fits or not.
    QHeaderView* header = tree->header();
    QTRY_VERIFY(header->sectionSize(sak::FlowsPanel::kNameColumn) +
                    header->sectionSize(sak::FlowsPanel::kCategoryColumn) +
                    header->sectionSize(sak::FlowsPanel::kCheckColumn) >=
                tree->viewport()->width());
    const int text_width = header->sectionSize(sak::FlowsPanel::kNameColumn) -
                           2 * tree->indentation();
    const QString drawn =
        tree->fontMetrics().elidedText(longest_name, tree->textElideMode(), text_width);
    constexpr qsizetype kEndShown = 3;
    QVERIFY2(drawn.endsWith(longest_name.right(kEndShown)), qPrintable(drawn));
    QVERIFY2(drawn.startsWith(longest_name.left(kEndShown)), qPrintable(drawn));
    // Every name cell, a group's and the empty group's line included.
    QList<QTreeWidgetItem*> items;
    for (int index = 0; index < tree->topLevelItemCount(); ++index) {
        collectItems(tree->topLevelItem(index), &items);
    }
    for (const QTreeWidgetItem* item : items) {
        QCOMPARE(item->toolTip(sak::FlowsPanel::kNameColumn),
                 item->text(sak::FlowsPanel::kNameColumn));
    }
}

// The owner (2026-11-19, UI standard "Tables and lists"): every column is the technician's to
// resize and the last fills the row; the name column takes the room the others leave; a view
// whose columns need more room scrolls sideways, per pixel, rather than squeezing one
// (fitColumnsToContents, sak::ReadableColumns).
void FlowsPanelTests::libraryNameColumnTakesTheRoomAndScrollsSideways() {
    ShippedBench bench;
    QVERIFY(QTest::qWaitForWindowExposed(bench.panel.get()));
    QTreeWidget* tree = bench.panel->m_tree;
    QHeaderView* header = tree->header();
    QVERIFY(sak::hasReadableColumns(header));
    QVERIFY(header->stretchLastSection());
    for (int column = 0; column < header->count(); ++column) {
        QCOMPARE(header->sectionResizeMode(column), QHeaderView::Interactive);
    }
    // The columns are fitted once the view has its size (queued): the name column gets what the
    // others leave, so it is the widest and the row fills the view without a bar.
    const auto name_takes_the_room = [tree, header] {
        const int name = header->sectionSize(sak::FlowsPanel::kNameColumn);
        const int others = header->sectionSize(sak::FlowsPanel::kCategoryColumn) +
                           header->sectionSize(sak::FlowsPanel::kCheckColumn);
        return name > header->sectionSize(sak::FlowsPanel::kCategoryColumn) &&
               name > header->sectionSize(sak::FlowsPanel::kCheckColumn) &&
               name + others >= tree->viewport()->width();
    };
    QTRY_VERIFY2(name_takes_the_room(),
                 qPrintable(QStringLiteral("name %1, category %2, check %3, view %4")
                                .arg(header->sectionSize(sak::FlowsPanel::kNameColumn))
                                .arg(header->sectionSize(sak::FlowsPanel::kCategoryColumn))
                                .arg(header->sectionSize(sak::FlowsPanel::kCheckColumn))
                                .arg(tree->viewport()->width())));
    QVERIFY(tree->horizontalScrollBarPolicy() != Qt::ScrollBarAlwaysOff);
    QCOMPARE(tree->horizontalScrollMode(), QAbstractItemView::ScrollPerPixel);
}

// R5: when webHostAvailability() says the web host cannot load, the panel keeps its outline and
// says so in the owner's plain words; the module and the error are only behind Details (and in
// the log); and no view is asked of the web DLL. Nothing is asked before the panel is shown.
void FlowsPanelTests::canvasUnavailableShowsThePlainReasonAndMakesNoView() {
    CanvasHostRecord record;
    Bench bench;
    QVERIFY(bench.ready);
    *bench.panel->m_canvas_host = fakeCanvasHost(&record, false);
    const QString reason = QString::fromLatin1(sak::kWebHostUnavailableReason);
    const QString detail = QString::fromLatin1(kFakeUnavailableDetail);
    QCOMPARE(record.asked, 0);
    bench.panel->show();
    // Queued behind the first paint, not asked from inside show().
    QCOMPARE(record.asked, 0);
    QTRY_COMPARE(record.asked, 1);
    QCOMPARE(record.views_made, 0);
    QVERIFY(bench.panel->m_canvas == nullptr);
    QLabel* notice = labelReading(bench.panel->m_view_host, reason);
    QVERIFY2(notice != nullptr, "the owner's reason is not shown");
    QCOMPARE(notice->textFormat(), Qt::PlainText);
    // A widget put in a shown layout is shown on the next pass of the event loop.
    QTRY_VERIFY(notice->isVisible());
    QLabel* details = labelReading(bench.panel->m_view_host, detail);
    QVERIFY2(details != nullptr, "the detail is not behind Details");
    QVERIFY(details->isHidden());
    QVERIFY(labelReading(bench.panel->m_view_host, reason + detail) == nullptr);
    QPushButton* toggle = buttonReading(bench.panel->m_view_host, QStringLiteral("Details"));
    QVERIFY(toggle != nullptr);
    toggle->click();
    QVERIFY(!details->isHidden());
    QVERIFY(!bench.panel->m_outline->isHidden());
    // The outline is still the view: a selection shows there.
    bench.panel->selectWorkflow(kTidyTemp);
    QCOMPARE(bench.panel->m_outline->m_title->text(), QStringLiteral("Tidy the temp folder"));
    // A second show asks nothing more.
    bench.panel->hide();
    bench.panel->show();
    QCoreApplication::processEvents();
    QCOMPARE(record.asked, 1);
}

// R5: when the web host loads, the canvas is a view made through the factory after the first
// show, given the workflow page (qrc:/web/flows/index.html) and the panel's bridge, in place of
// the outline; it goes with the panel.
void FlowsPanelTests::canvasIsMadeAfterTheFirstShowAndLoadsTheWorkflowPage() {
    CanvasHostRecord record;
    Bench bench;
    QVERIFY(bench.ready);
    *bench.panel->m_canvas_host = fakeCanvasHost(&record, true);
    bench.panel->selectWorkflow(kDiskCheck);
    QCOMPARE(record.views_made, 0);
    bench.panel->show();
    QCOMPARE(record.views_made, 0);
    QTRY_COMPARE(record.views_made, 1);
    QCOMPARE(record.asked, 1);
    QCOMPARE(record.qrc_prefix, QStringLiteral("/web/flows/"));
    QCOMPARE(record.entry, QStringLiteral("index.html"));
    QCOMPARE(record.bridge, static_cast<sak::WebHostBridge*>(bench.panel->m_bridge.get()));
    QVERIFY(bench.panel->m_canvas != nullptr);
    const QPointer<QWidget> view = bench.panel->m_canvas->widget();
    QVERIFY(!view.isNull());
    QCOMPARE(view->parentWidget(), bench.panel->m_view_host);
    QVERIFY(bench.panel->m_outline->isHidden());
    QVERIFY(labelReading(bench.panel->m_view_host,
                         QString::fromLatin1(sak::kWebHostUnavailableReason)) == nullptr);
    // The selection goes to the page through the bridge from now on.
    QSignalSpy sent(bench.panel->m_bridge.get(), &sak::WebHostBridge::hostMessage);
    bench.panel->selectWorkflow(kTidyTemp);
    const bool selected = std::ranges::any_of(sent, [](const QList<QVariant>& call) {
        const QJsonObject message =
            QJsonDocument::fromJson(call.at(0).toString().toUtf8()).object();
        return message.value(QStringLiteral("type")).toString() == QLatin1String("select") &&
               message.value(QStringLiteral("id")).toString() == kTidyTemp;
    });
    QVERIFY2(selected, "the selection did not go to the page");
    bench.panel.reset();
    QVERIFY(view.isNull());
}

// When the canvas's page is gone (its renderer stopped), the panel drops that canvas on the next
// turn of the event loop, never inside the page's own signal. The outline is the view again,
// showing the selection, under one notice in plain words with Show canvas and the reason behind
// Details; a second word from the same page adds nothing. The panel still works: a selection shows
// in the outline and a run starts.
void FlowsPanelTests::aCanvasWhosePageIsGoneGivesWayToTheOutline() {
    CanvasHostRecord record;
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    *bench.panel->m_canvas_host = fakeCanvasHost(&record, true);
    keepRunsIn(*bench.panel, runs);
    bench.panel->selectWorkflow(kTidyTemp);
    bench.panel->show();
    QTRY_VERIFY(bench.panel->m_canvas != nullptr);
    const QPointer<QWidget> view = bench.panel->m_canvas->widget();
    QVERIFY(bench.panel->m_outline->isHidden());
    const QString reason =
        QStringLiteral("TEST: The Workflows page's renderer stopped (status 2, exit code 1).");

    record.pageGone(reason);
    record.pageGone(reason);
    // Not under the page's signal: the canvas is there until the event loop turns.
    QVERIFY(bench.panel->m_canvas != nullptr);
    QTRY_VERIFY(bench.panel->m_canvas == nullptr);
    QCoreApplication::processEvents();
    QVERIFY(view.isNull());
    QVERIFY(!bench.panel->m_outline->isHidden());
    QCOMPARE(bench.panel->m_outline->m_title->text(), QStringLiteral("Tidy the temp folder"));
    QCOMPARE(labelsReading(bench.panel->m_view_host, kCanvasStopped), 1);
    QLabel* notice = labelReading(bench.panel->m_view_host, kCanvasStopped);
    QVERIFY(notice != nullptr);
    QCOMPARE(notice->textFormat(), Qt::PlainText);
    QTRY_VERIFY(notice->isVisible());
    QPushButton* show_canvas = buttonReading(bench.panel->m_view_host,
                                             QStringLiteral("Show canvas"));
    QVERIFY(show_canvas != nullptr);
    QCOMPARE(show_canvas->accessibleName(), QStringLiteral("Show canvas"));
    QVERIFY(show_canvas->focusPolicy() & Qt::TabFocus);
    QLabel* details = labelReading(bench.panel->m_view_host, reason);
    QVERIFY2(details != nullptr, "the reason is not behind Details");
    QCOMPARE(details->textFormat(), Qt::PlainText);
    QVERIFY(details->isHidden());
    QPushButton* toggle = buttonReading(bench.panel->m_view_host, QStringLiteral("Details"));
    QVERIFY(toggle != nullptr);
    QCOMPARE(toggle->accessibleName(), QStringLiteral("Details"));
    toggle->click();
    QVERIFY(!details->isHidden());

    // The panel still works without its canvas.
    bench.panel->selectWorkflow(kDiskCheck);
    QCOMPARE(bench.panel->m_outline->m_title->text(), QStringLiteral("Check the disk"));
    QVERIFY(bench.panel->startRun(kDiskCheck, FlowRunMode::Assisted, {}));
    const sak::StatusSecondaryItem waiting = statusItem(*bench.panel, QStringLiteral("run"));
    QVERIFY2(waiting.text.contains(QStringLiteral("waiting for you")), qPrintable(waiting.text));
    QVERIFY(bench.panel->cancelRun());
}

// A refusal is not a gone page: whatever the canvas's view refuses it has logged, and the canvas
// stays, with no notice.
void FlowsPanelTests::aRefusalKeepsTheCanvas() {
    CanvasHostRecord record;
    Bench bench;
    QVERIFY(bench.ready);
    *bench.panel->m_canvas_host = fakeCanvasHost(&record, true);
    bench.panel->show();
    QTRY_VERIFY(bench.panel->m_canvas != nullptr);
    const QPointer<QWidget> view = bench.panel->m_canvas->widget();

    record.pageFailed(
        QStringLiteral("TEST: The page tried to leave for a reload; it stays where it is."));
    record.linkRefused(QUrl(QStringLiteral("https://example.invalid/")),
                       QStringLiteral("TEST: the link was not followed"));
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();
    QVERIFY(bench.panel->m_canvas != nullptr);
    QVERIFY(!view.isNull());
    QCOMPARE(bench.panel->m_canvas->widget(), view.data());
    QVERIFY(bench.panel->m_outline->isHidden());
    QVERIFY(bench.panel->m_canvas_gone_notice == nullptr);
    QVERIFY(buttonReading(bench.panel->m_view_host, QStringLiteral("Show canvas")) == nullptr);
}

// Show canvas makes a new canvas, as the first show did, on the panel's own bridge, and a run that
// was open is on it again: a run is answered only on the canvas, so the new page's ready reply
// carries that run, still open and waiting, as the gone page left it. A canvas that stops again
// goes the same way, each time under one notice, and each Show canvas makes a new one.
void FlowsPanelTests::showCanvasMakesANewCanvasThatShowsTheOpenRun() {
    CanvasHostRecord record;
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    *bench.panel->m_canvas_host = fakeCanvasHost(&record, true);
    keepRunsIn(*bench.panel, runs);
    bench.panel->selectWorkflow(kTidyTemp);
    bench.panel->show();
    QTRY_COMPARE(record.views_made, 1);
    QSignalSpy sent(bench.panel->m_bridge.get(), &sak::WebHostBridge::hostMessage);
    QVERIFY(bench.panel->startRun(kDiskCheck, FlowRunMode::Assisted, {}));
    QTRY_VERIFY(!lastPageMessageOfType(sent, QStringLiteral("run_event")).isEmpty());
    const QJsonObject before = lastPageMessageOfType(sent, QStringLiteral("run_event"))
                                   .value(QStringLiteral("run"))
                                   .toObject();
    QVERIFY(!before.value(QStringLiteral("run_id")).toString().isEmpty());
    QCOMPARE(before.value(QStringLiteral("state")).toString(), QStringLiteral("open"));
    QVERIFY(!before.value(QStringLiteral("cards")).toArray().isEmpty());

    record.pageGone(QStringLiteral("TEST: The Workflows page's renderer stopped."));
    QTRY_VERIFY(bench.panel->m_canvas == nullptr);
    QVERIFY(clickShowCanvas(bench.panel->m_view_host));
    QTRY_COMPARE(record.views_made, 2);
    QVERIFY(bench.panel->m_canvas != nullptr);
    QCOMPARE(record.bridge, static_cast<sak::WebHostBridge*>(bench.panel->m_bridge.get()));
    QCOMPARE(record.qrc_prefix, QStringLiteral("/web/flows/"));
    QVERIFY(bench.panel->m_outline->isHidden());
    QVERIFY(bench.panel->m_canvas_gone_notice == nullptr);
    QVERIFY(buttonReading(bench.panel->m_view_host, QStringLiteral("Show canvas")) == nullptr);

    // The new page says it is ready: the reply has the selection and the open run as it was.
    sent.clear();
    bench.panel->m_bridge->receive(QStringLiteral("{\"v\":1,\"type\":\"ready\",\"req\":\"t3\"}"));
    const QJsonObject ready = lastPageMessage(sent);
    QCOMPARE(ready.value(QStringLiteral("select")).toString(), kTidyTemp);
    const QJsonObject run = ready.value(QStringLiteral("run")).toObject();
    QCOMPARE(run.value(QStringLiteral("run_id")).toString(),
             before.value(QStringLiteral("run_id")).toString());
    QCOMPARE(run.value(QStringLiteral("state")).toString(), QStringLiteral("open"));
    QVERIFY(!run.value(QStringLiteral("stopping")).toBool());
    QCOMPARE(run.value(QStringLiteral("cards")).toArray().size(),
             before.value(QStringLiteral("cards")).toArray().size());
    // A selection reaches the new page.
    sent.clear();
    bench.panel->selectWorkflow(kDiskCheck);
    const QJsonObject select = lastPageMessageOfType(sent, QStringLiteral("select"));
    QCOMPARE(select.value(QStringLiteral("id")).toString(), kDiskCheck);

    // The new canvas stops too: it goes the same way, under one notice again, and Show canvas
    // makes another.
    const QPointer<QWidget> second = bench.panel->m_canvas->widget();
    record.pageGone(QStringLiteral("TEST: The Workflows page's renderer stopped again."));
    QTRY_VERIFY(bench.panel->m_canvas == nullptr);
    QCoreApplication::processEvents();
    QVERIFY(second.isNull());
    QVERIFY(!bench.panel->m_outline->isHidden());
    QCOMPARE(labelsReading(bench.panel->m_view_host, kCanvasStopped), 1);
    QVERIFY(clickShowCanvas(bench.panel->m_view_host));
    QTRY_COMPARE(record.views_made, 3);
    QVERIFY(bench.panel->m_canvas != nullptr);
    QCOMPARE(labelsReading(bench.panel->m_view_host, kCanvasStopped), 0);
    QVERIFY(bench.panel->cancelRun());
}

// The canvas draws a finding's severity in words and by its border's weight, and the border in
// the color the status bar gives an error or a warning (PanelChrome's tones), in either theme.
void FlowsPanelTests::canvasGetsTheStatusBarsErrorAndWarningTones() {
    auto* app = qobject_cast<QApplication*>(QCoreApplication::instance());
    QVERIFY(app != nullptr);
    const LightThemeAfter restore(*app);
    sak::ui::applyWindows11Theme(*app, sak::ui::AppThemeMode::Light);
    Bench bench;
    QVERIFY(bench.ready);
    bench.panel->show();
    QSignalSpy sent(bench.panel->m_bridge.get(), &sak::WebHostBridge::hostMessage);
    // A page that loads now reads them in its ready reply: the light theme's status tokens.
    bench.panel->m_bridge->receive(QStringLiteral("{\"v\":1,\"type\":\"ready\",\"req\":\"t1\"}"));
    const QJsonObject light = lastPageMessage(sent).value(QStringLiteral("tones")).toObject();
    QCOMPARE(light.value(QStringLiteral("error")).toString(),
             statusBarTone(sak::StatusTone::Error));
    QCOMPARE(light.value(QStringLiteral("warning")).toString(),
             statusBarTone(sak::StatusTone::Warning));
    QCOMPARE(light.value(QStringLiteral("error")).toString(),
             QString::fromLatin1(sak::ui::kColorError));
    QCOMPARE(light.value(QStringLiteral("warning")).toString(),
             QString::fromLatin1(sak::ui::kColorWarning));
    // A theme change pushes the dark theme's, as the status bar now draws them.
    sent.clear();
    sak::ui::applyWindows11Theme(*app, sak::ui::AppThemeMode::Dark);
    QTRY_VERIFY(lastPageMessage(sent).value(QStringLiteral("type")).toString() ==
                QLatin1String("theme"));
    const QJsonObject dark = lastPageMessage(sent).value(QStringLiteral("tones")).toObject();
    QCOMPARE(dark.value(QStringLiteral("error")).toString(), statusBarTone(sak::StatusTone::Error));
    QCOMPARE(dark.value(QStringLiteral("warning")).toString(),
             statusBarTone(sak::StatusTone::Warning));
    QVERIFY(dark.value(QStringLiteral("error")).toString() !=
            light.value(QStringLiteral("error")).toString());
}

// Every runs folder a test handed to a panel is gone once the test has ended, passed or failed:
// nothing a test makes stays in the temporary folder. One still there is removed here (the panel
// and its handles are gone by now), and the test fails.
void FlowsPanelTests::cleanup() {
    QStringList left;
    for (const QString& folder : std::exchange(handedRunsFolders(), {})) {
        if (QFileInfo::exists(folder)) {
            left.append(folder);
            QDir(folder).removeRecursively();
        }
    }
    QVERIFY2(left.isEmpty(),
             qPrintable(QStringLiteral("runs folders left behind: ") + left.join(u", ")));
}

// A run's progress is the panel's status, in the main window's status bar (owner, 2026-11-19),
// never drawn by the canvas: waiting for the technician in the warning tone, and how it ended.
// Runs are kept in a temporary folder; nothing here reads a disk.
void FlowsPanelTests::runProgressIsInTheStatusBar() {
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    keepRunsIn(*bench.panel, runs);
    bench.panel->show();
    QVERIFY(statusItem(*bench.panel, QStringLiteral("run")).text.isEmpty());

    QVERIFY(bench.panel->startRun(kDiskCheck, FlowRunMode::Assisted, {}));
    const sak::StatusSecondaryItem waiting = statusItem(*bench.panel, QStringLiteral("run"));
    QVERIFY2(waiting.text.startsWith(QStringLiteral("Workflow run: ")) &&
                 waiting.text.contains(QStringLiteral("waiting for you")),
             qPrintable(waiting.text));
    QCOMPARE(waiting.tone, sak::StatusTone::Warning);
    // A second run while one is open is refused.
    QVERIFY(!bench.panel->startRun(kDiskCheck, FlowRunMode::Assisted, {}));

    QVERIFY(bench.panel->cancelRun());
    QTRY_VERIFY(statusItem(*bench.panel, QStringLiteral("run"))
                    .text.startsWith(QStringLiteral("Workflow run finished")));
    QCOMPARE(statusItem(*bench.panel, QStringLiteral("run")).tone, sak::StatusTone::Warning);

    // Run all with no Unattended session to start is refused, and the run before it stays shown.
    const auto unattended = bench.panel->startRun(kDiskCheck, FlowRunMode::Unattended, {});
    QVERIFY2(!unattended && unattended.error().contains(QStringLiteral("Unattended")),
             qPrintable(unattended ? QString() : unattended.error()));
    const QStringList bad = bareFlowTexts(statusTexts(*bench.panel));
    QVERIFY2(bad.isEmpty(), qPrintable(bad.join(QStringLiteral(" | "))));
}

// The program's tool runner and its lease manager reach a run through connectToolRunner (the
// panel makes no runner of its own): without a lease manager the engine refuses the step that
// needs one; with one, the step is asked about and, approved, runs on that runner.
void FlowsPanelTests::runGoesThroughTheConnectedToolRunner() {
    sak::test::AiFakeToolRunner runner;  // first: it outlives the panel's runs
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    keepRunsIn(*bench.panel, runs);
    runner.scriptPreparation(QStringLiteral("run_powershell"), leasedShellPreparation());
    bool lease = false;
    bench.panel->connectToolRunner(sak::FlowToolRunnerSource{
        .runner = [&runner] { return &runner; },
        .restore_point = {},
        .elevation_holds = {},
        .lease_manager_available = [&lease] { return lease; },
    });
    QVERIFY(bench.panel->startRun(kDiskCheck, FlowRunMode::Assisted, {}));
    const FlowRunItem* scan = bench.panel->m_run->currentRun().item(QStringLiteral("scan"));
    QVERIFY(scan != nullptr);
    QCOMPARE(scan->status, FlowItemStatus::Skipped);
    QVERIFY2(scan->reason.contains(QStringLiteral("lease")), qPrintable(scan->reason));
    QVERIFY(bench.panel->cancelRun());
    QTRY_VERIFY(!bench.panel->m_run->isOpen());

    lease = true;
    QVERIFY(bench.panel->startRun(kDiskCheck, FlowRunMode::Assisted, {}));
    QCOMPARE(bench.panel->m_run->cards().size(), 1);
    const FlowRunCard card = bench.panel->m_run->cards().first();
    QCOMPARE(card.node_id, QStringLiteral("scan"));
    QVERIFY(bench.panel->answerRun(card.id, QString(sak::ai::kAiApprovalChoiceAllowOnce), {}));
    QTRY_COMPARE(runner.startedRequests().size(), 1);
    QCOMPARE(runner.startedRequests().first().call.name, QStringLiteral("run_powershell"));
}

// The chat's runs are the panel's: built once over the panel's own library (a workflow the
// library gains afterwards is listed at once, so it is the same instance, not a copy), the same
// object on a second call, and refused for another tool runner.
void FlowsPanelTests::chatRunsAreThePanelsOwnOverItsLibrary() {
    sak::test::AiFakeToolRunner runner;  // first: they outlive the panel's runs
    sak::test::AiFakeToolRunner other;
    sak::ai::AiApprovalService approvals(&chatContext);
    Bench bench;
    QVERIFY(bench.ready);
    const auto runs = bench.panel->chatRuns(&runner, approvals);
    QVERIFY2(runs.has_value(), qPrintable(runs ? QString() : runs.error()));
    const QStringList listed = catalogIds(runs->get().catalog());
    QCOMPARE(listed, catalogIds(flowChatCatalog(*bench.library)));
    QVERIFY(listed.contains(kDiskCheck));
    const auto copy = bench.library->duplicate(kDiskCheck);
    QVERIFY2(copy.has_value(), qPrintable(copy ? QString() : copy.error()));
    QVERIFY(catalogIds(runs->get().catalog()).contains(*copy));
    const auto again = bench.panel->chatRuns(&runner, approvals);
    QVERIFY(again.has_value());
    QCOMPARE(&again->get(), &runs->get());
    QVERIFY(!bench.panel->chatRuns(&other, approvals).has_value());
}

namespace {

/// Every IFlowChatRuns call through @p forwarder that can be refused, refused with @p reason.
bool refusesAll(sak::ai::AiFlowChatRunsForwarder& forwarder, const QString& reason) {
    ChatSink sink;
    const auto run = forwarder.runFlow(chatRequest(FlowRunMode::Assisted, QStringLiteral("call-x")),
                                       &sink);
    const auto step = forwarder.flowStep(FlowChatStepRequest{.chat_id = QStringLiteral("chat-1"),
                                                             .turn_id = {},
                                                             .call_id = {},
                                                             .run_id = QStringLiteral("r1"),
                                                             .node_id = {},
                                                             .choice = {},
                                                             .text = {}});
    const auto answer = forwarder.answerQuestion(
        QStringLiteral("chat-1"),
        sak::ai::AiQuestionSettledEvent{.user_input_id = QStringLiteral("q1"),
                                        .outcome = {},
                                        .answers = {},
                                        .clarification = {}});
    // The two notices are logged and do nothing.
    forwarder.callAbandoned(QStringLiteral("chat-1"),
                            QStringLiteral("call-x"),
                            QStringLiteral("gone"));
    forwarder.cancelChat(QStringLiteral("chat-1"), QStringLiteral("gone"));
    return forwarder.catalog().isEmpty() && !run && run.error().message == reason && !step &&
           step.error().message == reason && !answer && answer.error().message == reason &&
           sink.results.isEmpty();
}

}  // namespace

// The chat's forwarder (the runner's IFlowChatRuns until the Workflows tab's runs exist), before
// it is joined: no workflow is listed and every call is refused with its reason.
void FlowsPanelTests::chatForwarder_unjoined_refusesEveryCallWithItsReason() {
    const QString reason = QStringLiteral("TEST: not joined yet");
    sak::ai::AiFlowChatRunsForwarder forwarder(reason);
    QVERIFY(!forwarder.isBound());
    QVERIFY(refusesAll(forwarder, reason));
}

// Joined, every call reaches the panel's own runs: the same catalog, their own refusals (an
// unknown run, an unknown question), a run started. Joined once: another panel is refused.
void FlowsPanelTests::chatForwarder_joined_delegatesToThePanelsRuns_andJoinsOnce() {
    sak::test::AiFakeToolRunner runner;
    sak::ai::AiApprovalService approvals(&chatContext);
    const QString reason = QStringLiteral("TEST: not joined yet");
    sak::ai::AiFlowChatRunsForwarder forwarder(reason);
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    keepRunsIn(*bench.panel, runs);
    const auto joined = forwarder.bindTo(*bench.panel, &runner, approvals);
    QVERIFY2(joined.has_value(), qPrintable(joined ? QString() : joined.error()));
    QVERIFY(forwarder.isBound());
    const auto own = bench.panel->chatRuns(&runner, approvals);
    QVERIFY(own.has_value());
    QCOMPARE(catalogIds(forwarder.catalog()), catalogIds(own->get().catalog()));
    QVERIFY(catalogIds(forwarder.catalog()).contains(kDiskCheck));
    const auto step = forwarder.flowStep(FlowChatStepRequest{.chat_id = QStringLiteral("chat-1"),
                                                             .turn_id = {},
                                                             .call_id = {},
                                                             .run_id = QStringLiteral("no-run"),
                                                             .node_id = {},
                                                             .choice = {},
                                                             .text = {}});
    QVERIFY(!step.has_value());
    QCOMPARE(step.error().code, FlowChatRefusalCode::UnknownRun);
    QVERIFY(step.error().message != reason);
    // A card's answer for a question no run of the chat asked: the runs refuse it, with why.
    const auto answer = forwarder.answerQuestion(
        QStringLiteral("chat-1"),
        sak::ai::AiQuestionSettledEvent{.user_input_id = QStringLiteral("no-question"),
                                        .outcome = {},
                                        .answers = {},
                                        .clarification = {}});
    QVERIFY(!answer.has_value());
    QCOMPARE(answer.error().code, FlowChatRefusalCode::UnknownQuestion);
    QVERIFY(!answer.error().message.isEmpty());
    QVERIFY(answer.error().message != reason);
    ChatSink sink;
    const auto started = forwarder.runFlow(chatRequest(FlowRunMode::Assisted, QStringLiteral("c1")),
                                           &sink);
    QVERIFY2(started.has_value(), qPrintable(started ? QString() : started.error().message));
    QTRY_VERIFY(!sink.results.isEmpty());
    Bench other;
    QVERIFY(other.ready);
    QVERIFY(!forwarder.bindTo(*other.panel, &runner, approvals).has_value());
    QVERIFY(forwarder.isBound());
}

// A real panel destroyed: the forwarder lets go, and every call after is refused, never reaching
// the runs that went with the panel.
void FlowsPanelTests::chatForwarder_afterThePanelIsDestroyed_refusesEveryCall() {
    sak::test::AiFakeToolRunner runner;
    sak::ai::AiApprovalService approvals(&chatContext);
    sak::ai::AiFlowChatRunsForwarder forwarder(QStringLiteral("TEST: not joined yet"));
    Bench bench;
    QVERIFY(bench.ready);
    QVERIFY(forwarder.bindTo(*bench.panel, &runner, approvals).has_value());
    bench.panel.reset();
    QVERIFY(!forwarder.isBound());
    QVERIFY(!forwarder.refusalReason().isEmpty());
    QVERIFY(refusesAll(forwarder, forwarder.refusalReason()));
}

// The forwarder lets go while the panel's runs still exist (chatRunsClosing, sent first in the
// panel's destructor), not on QObject::destroyed, which comes after they are gone: a call made
// during the panel's teardown, after the forwarder heard it, is refused and reaches no runs.
void FlowsPanelTests::chatForwarder_letsGoBeforeThePanelsRunsGo() {
    sak::test::AiFakeToolRunner runner;
    sak::ai::AiApprovalService approvals(&chatContext);
    sak::ai::AiFlowChatRunsForwarder forwarder(QStringLiteral("TEST: not joined yet"));
    Bench bench;
    QVERIFY(bench.ready);
    QVERIFY(forwarder.bindTo(*bench.panel, &runner, approvals).has_value());
    bool heard = false;
    bool bound_during_teardown = true;
    bool refused_during_teardown = false;
    // Connected after the forwarder's own connection, so it runs after the forwarder let go.
    QObject::connect(bench.panel.get(), &sak::FlowsPanel::chatRunsClosing, &forwarder, [&] {
        heard = true;
        bound_during_teardown = forwarder.isBound();
        // Only an unbound forwarder is called here: a bound one would reach runs mid-teardown.
        if (!bound_during_teardown) {
            refused_during_teardown = refusesAll(forwarder, forwarder.refusalReason());
        }
    });
    bench.panel.reset();
    QVERIFY(heard);
    QVERIFY(!bound_during_teardown);
    QVERIFY(refused_during_teardown);
}

// A run the chat starts is kept where the tab's runs are: the panel's own run store.
void FlowsPanelTests::aChatRunIsKeptInThePanelsRunStore() {
    sak::test::AiFakeToolRunner runner;
    sak::ai::AiApprovalService approvals(&chatContext);
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    keepRunsIn(*bench.panel, runs);
    const auto chat = bench.panel->chatRuns(&runner, approvals);
    QVERIFY(chat.has_value());
    ChatSink sink;
    const auto started =
        chat->get().runFlow(chatRequest(FlowRunMode::Assisted, QStringLiteral("c1")), &sink);
    QVERIFY2(started.has_value(), qPrintable(started ? QString() : started.error().message));
    QTRY_VERIFY(!sink.results.isEmpty());
    auto root = sak::no_follow::HeldDirectory::open(QDir::toNativeSeparators(runs.path()));
    QVERIFY(root.has_value());
    const auto store = FlowRunStore::open(*root);
    QVERIFY(store.has_value());
    const auto kept = store->list();
    QVERIFY2(kept.has_value() && !kept->isEmpty(), "the chat's run is not in the panel's store");
}

// One Unattended run at a time, program-wide: while the tab's run holds it, a chat's Unattended
// run is refused, naming the tab's run; a chat's Step by step run is not.
void FlowsPanelTests::anUnattendedTabRunRefusesAnUnattendedChatRun() {
    sak::test::AiFakeToolRunner runner;
    sak::ai::AiApprovalService approvals(&chatContext);
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    runUnattendedOn(*bench.panel, runs, runner);
    const auto tab = bench.panel->startRun(kDiskCheck, FlowRunMode::Unattended, {});
    QVERIFY2(tab.has_value(), qPrintable(tab ? QString() : tab.error()));
    QVERIFY(bench.panel->m_run->isOpen());
    const auto chat = bench.panel->chatRuns(&runner, approvals);
    QVERIFY(chat.has_value());
    ChatSink sink;
    const auto refused =
        chat->get().runFlow(chatRequest(FlowRunMode::Unattended, QStringLiteral("c1")), &sink);
    QVERIFY(!refused.has_value());
    QCOMPARE(refused.error().code, FlowChatRefusalCode::FlowNotRunnable);
    QVERIFY2(refused.error().message.contains(QStringLiteral("the Workflows tab's run of")) &&
                 refused.error().message.contains(bench.panel->m_run->currentRun().run_id),
             qPrintable(refused.error().message));
    QVERIFY(chat->get()
                .runFlow(chatRequest(FlowRunMode::Assisted, QStringLiteral("c2")), &sink)
                .has_value());
}

// And the other way: while a chat's run holds Unattended, the tab's Unattended run is refused,
// naming the chat's run.
void FlowsPanelTests::anUnattendedChatRunRefusesAnUnattendedTabRun() {
    sak::test::AiFakeToolRunner runner;
    sak::ai::AiApprovalService approvals(&chatContext);
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    runUnattendedOn(*bench.panel, runs, runner);
    const auto chat = bench.panel->chatRuns(&runner, approvals);
    QVERIFY(chat.has_value());
    ChatSink sink;
    const auto started =
        chat->get().runFlow(chatRequest(FlowRunMode::Unattended, QStringLiteral("c1")), &sink);
    QVERIFY2(started.has_value(), qPrintable(started ? QString() : started.error().message));
    QVERIFY(!chat->get().unattendedRunHolders().isEmpty());
    QTRY_COMPARE(runner.startedRequests().size(), 1);  // started, its step held
    const auto refused = bench.panel->startRun(kDiskCheck, FlowRunMode::Unattended, {});
    QVERIFY(!refused.has_value());
    QVERIFY2(refused.error().contains(QStringLiteral("the chat's run of")),
             qPrintable(refused.error()));
}

// Run all with a restore point from the Workflows tab: the restore point is made through the
// connected source (the chat host's one restore-point service), once, before the run opens.
void FlowsPanelTests::theTabsRestorePointIsMadeThroughTheConnectedSource() {
    sak::test::AiFakeToolRunner runner;
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    runUnattendedOn(*bench.panel, runs, runner);
    int made = 0;
    sak::FlowToolRunnerSource source = bench.panel->m_run_env->tool_runner;
    source.restore_point = [&made](sak::ai::UnattendedRestorePointDone done) {
        ++made;
        QTimer::singleShot(0, [done = std::move(done)] { done({}); });
    };
    bench.panel->connectToolRunner(source);
    bench.panel->m_run_env->make_unattended = &restoringUnattended;
    const auto started = bench.panel->startRun(kDiskCheck, FlowRunMode::Unattended, {});
    QVERIFY2(started.has_value(), qPrintable(started ? QString() : started.error()));
    QTRY_VERIFY(bench.panel->m_run->isOpen());
    QCOMPARE(made, 1);
}

// No restore point can be made (nothing connected yet): the session asks whether to go on
// without one, its default is Stop, and the run does not start; nothing runs.
void FlowsPanelTests::aTabRunWhoseRestorePointCannotBeMadeDoesNotStart() {
    sak::test::AiFakeToolRunner runner;
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    runUnattendedOn(*bench.panel, runs, runner);
    bench.panel->m_run_env->make_unattended = &restoringUnattended;
    const auto started = bench.panel->startRun(kDiskCheck, FlowRunMode::Unattended, {});
    QVERIFY(!started.has_value());
    QVERIFY2(started.error().contains(QStringLiteral("did not start")),
             qPrintable(started.error()));
    QVERIFY(runner.startedRequests().isEmpty());
}

// The native question: Enter (the default button) and Escape both stop; only a press of the
// accept button goes on, and on the failed restore point that is "go on without one".
void FlowsPanelTests::theRestorePointQuestionsStopByDefault() {
    const auto answerWith = [](const std::function<void(QMessageBox*)>& press) {
        QTimer::singleShot(0, [press] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (box != nullptr) {
                press(box);
            }
        });
        return sak::askUnattendedQuestion(nullptr, failedRestorePointPrompt());
    };
    QCOMPARE(answerWith([](QMessageBox* box) { QTest::keyClick(box, Qt::Key_Return); }),
             sak::ai::UnattendedPromptChoice::Cancel);
    QCOMPARE(answerWith([](QMessageBox* box) { QTest::keyClick(box, Qt::Key_Escape); }),
             sak::ai::UnattendedPromptChoice::Cancel);
    const QString accept_text = failedRestorePointPrompt().accept_text;
    QCOMPARE(answerWith([accept_text](QMessageBox* box) {
                 for (QAbstractButton* button : box->buttons()) {
                     if (button->text() == accept_text) {
                         button->click();
                     }
                 }
             }),
             sak::ai::UnattendedPromptChoice::Accept);
}

// A question's default_choice is what Enter (the highlighted default button) gives. Escape and
// closing the dialog always cancel, on every kind, whatever the default: Escape never turns
// anything on.
void FlowsPanelTests::aQuestionsDefaultIsWhatEnterGivesAndEscapeAlwaysCancels() {
    using sak::ai::UnattendedPromptChoice;
    sak::ai::UnattendedPrompt turn_on = sak::ai::UnattendedSession::dangerPrompt();
    turn_on.default_choice = UnattendedPromptChoice::Accept;
    QVERIFY(sak::ai::unattendedQuestionDefault(turn_on).overruled.isEmpty());
    const QuestionOutcome entered = answerQuestion(turn_on, QuestionAnswer::Enter);
    QCOMPARE(entered.choice, UnattendedPromptChoice::Accept);
    QCOMPARE(entered.default_text, turn_on.accept_text);
    QCOMPARE(answerQuestion(turn_on, QuestionAnswer::Escape).choice,
             UnattendedPromptChoice::Cancel);
    QCOMPARE(answerQuestion(turn_on, QuestionAnswer::Close).choice, UnattendedPromptChoice::Cancel);

    sak::ai::UnattendedPrompt second = sak::ai::UnattendedSession::dangerPrompt();
    second.secondary_text = QStringLiteral("Not Now");
    second.default_choice = UnattendedPromptChoice::Secondary;
    QVERIFY(sak::ai::unattendedQuestionDefault(second).overruled.isEmpty());
    const QuestionOutcome later = answerQuestion(second, QuestionAnswer::Enter);
    QCOMPARE(later.choice, UnattendedPromptChoice::Secondary);
    QCOMPARE(later.default_text, second.secondary_text);
    QCOMPARE(answerQuestion(second, QuestionAnswer::Escape).choice, UnattendedPromptChoice::Cancel);

    const sak::ai::UnattendedPrompt asked_today = sak::ai::UnattendedSession::dangerPrompt();
    const QuestionOutcome stopped = answerQuestion(asked_today, QuestionAnswer::Enter);
    QCOMPARE(stopped.choice, UnattendedPromptChoice::Cancel);
    QCOMPARE(stopped.default_text, asked_today.cancel_text);
}

// A question built without a default stops on Enter. One whose default is not one of its choices
// (not a choice at all, or a second choice it has no button for) stops too, and says why.
void FlowsPanelTests::aMissingOrInvalidDefaultChoiceStops() {
    using sak::ai::UnattendedPromptChoice;
    const sak::ai::UnattendedPrompt unset{
        .kind = sak::ai::UnattendedPromptKind::Danger,
        .window_title = QStringLiteral("Turn On Unattended"),
        .heading = QStringLiteral("The assistant will change this PC without asking first."),
        .body = QStringLiteral("A question that names no default."),
        .command_text = QStringLiteral("Access: Unattended"),
        .accept_text = QStringLiteral("Turn On"),
        .secondary_text = {},
        .cancel_text = QStringLiteral("Cancel"),
    };
    const sak::ai::UnattendedQuestionDefault as_built = sak::ai::unattendedQuestionDefault(unset);
    QCOMPARE(as_built.choice, UnattendedPromptChoice::Cancel);
    QVERIFY(as_built.overruled.isEmpty());
    QCOMPARE(answerQuestion(unset, QuestionAnswer::Enter).choice, UnattendedPromptChoice::Cancel);

    sak::ai::UnattendedPrompt no_second = sak::ai::UnattendedSession::dangerPrompt();
    no_second.default_choice = UnattendedPromptChoice::Secondary;
    const sak::ai::UnattendedQuestionDefault buttonless =
        sak::ai::unattendedQuestionDefault(no_second);
    QCOMPARE(buttonless.choice, UnattendedPromptChoice::Cancel);
    QVERIFY2(buttonless.overruled.contains(QStringLiteral("no second button")),
             qPrintable(buttonless.overruled));
    QCOMPARE(answerQuestion(no_second, QuestionAnswer::Enter).choice,
             UnattendedPromptChoice::Cancel);

    constexpr std::uint8_t kNotAChoice = 7;
    sak::ai::UnattendedPrompt unknown = sak::ai::UnattendedSession::dangerPrompt();
    unknown.default_choice = static_cast<UnattendedPromptChoice>(kNotAChoice);
    const sak::ai::UnattendedQuestionDefault not_a_choice =
        sak::ai::unattendedQuestionDefault(unknown);
    QCOMPARE(not_a_choice.choice, UnattendedPromptChoice::Cancel);
    QVERIFY2(not_a_choice.overruled.contains(QStringLiteral("not one of its choices")),
             qPrintable(not_a_choice.overruled));
    QCOMPARE(answerQuestion(unknown, QuestionAnswer::Enter).choice, UnattendedPromptChoice::Cancel);
}

// The owner's restore-point policy: a restore-point question stops on Enter, Escape and close
// whatever its default asks for ("Continue Anyway", "Proceed Without", even "Create Restore
// Point"), and says why. Going on without one is only ever a press of its button.
void FlowsPanelTests::aRestorePointQuestionNeverDefaultsToGoingOn() {
    using sak::ai::UnattendedPromptChoice;
    sak::ai::UnattendedPrompt failed = failedRestorePointPrompt();
    failed.default_choice = UnattendedPromptChoice::Accept;
    const sak::ai::UnattendedQuestionDefault stops = sak::ai::unattendedQuestionDefault(failed);
    QCOMPARE(stops.choice, UnattendedPromptChoice::Cancel);
    QVERIFY2(stops.overruled.contains(QStringLiteral("restore-point question always stops")),
             qPrintable(stops.overruled));
    const QuestionOutcome entered = answerQuestion(failed, QuestionAnswer::Enter);
    QCOMPARE(entered.choice, UnattendedPromptChoice::Cancel);
    QCOMPARE(entered.default_text, failed.cancel_text);
    QCOMPARE(answerQuestion(failed, QuestionAnswer::Escape).choice, UnattendedPromptChoice::Cancel);
    QCOMPARE(answerQuestion(failed, QuestionAnswer::Close).choice, UnattendedPromptChoice::Cancel);
    QCOMPARE(answerQuestion(failed, QuestionAnswer::Accept).choice, UnattendedPromptChoice::Accept);

    for (const UnattendedPromptChoice asked :
         {UnattendedPromptChoice::Secondary, UnattendedPromptChoice::Accept}) {
        sak::ai::UnattendedPrompt create = sak::ai::UnattendedSession::restorePointPrompt();
        create.default_choice = asked;
        const sak::ai::UnattendedQuestionDefault overruled =
            sak::ai::unattendedQuestionDefault(create);
        QCOMPARE(overruled.choice, UnattendedPromptChoice::Cancel);
        QVERIFY2(overruled.overruled.contains(QStringLiteral("restore-point question")),
                 qPrintable(overruled.overruled));
        const QuestionOutcome outcome = answerQuestion(create, QuestionAnswer::Enter);
        QCOMPARE(outcome.choice, UnattendedPromptChoice::Cancel);
        QCOMPARE(outcome.default_text, create.cancel_text);
        QCOMPARE(answerQuestion(create, QuestionAnswer::Escape).choice,
                 UnattendedPromptChoice::Cancel);
    }
}

// Run all holds the AI and flow side's own elevated helper (the one its elevated steps use) for
// the whole run: one UAC prompt, at the start, and none for a step after a long quiet spell,
// because the session refreshes it. Without that helper connected, Run all is refused plainly.
void FlowsPanelTests::anUnattendedRunHoldsTheAiHelperAcrossIdleSteps() {
    constexpr qint64 kMinuteMs = 60'000;
    constexpr int kQuietMinutes = 6;
    fakeClockMs() = 0;
    sak::test::AiFakeToolRunner runner;
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    const std::shared_ptr<CountingHelper> helper = runUnattendedOn(*bench.panel, runs, runner);
    const std::shared_ptr<sak::ai::AiElevationHolds> holds =
        bench.panel->m_run_env->tool_runner.elevation_holds;

    sak::FlowToolRunnerSource without = bench.panel->m_run_env->tool_runner;
    without.elevation_holds.reset();
    bench.panel->connectToolRunner(without);
    const auto refused = bench.panel->startRun(kDiskCheck, FlowRunMode::Unattended, {});
    QVERIFY(!refused.has_value());
    QVERIFY2(refused.error().contains(QStringLiteral("elevated helper")),
             qPrintable(refused.error()));

    without.elevation_holds = holds;
    bench.panel->connectToolRunner(without);
    const auto started = bench.panel->startRun(kDiskCheck, FlowRunMode::Unattended, {});
    QVERIFY2(started.has_value(), qPrintable(started ? QString() : started.error()));
    QTRY_VERIFY(bench.panel->m_run->isOpen());
    QCOMPARE(holds->holderCount(), 1);
    QCOMPARE(helper->prompts, 1);  // the one prompt, when Unattended turned on
    QVERIFY(helper->start());      // an elevated step now: the helper is reused
    for (int minute = 1; minute <= kQuietMinutes; ++minute) {
        fakeClockMs() = minute * kMinuteMs;
        bench.panel->m_unattended->pollElevation();
    }
    QVERIFY(helper->start());  // the next elevated step, six quiet minutes later
    QCOMPARE(helper->prompts, 1);
}

// One Unattended execution at a time, program-wide, with one pass: a chat and its own workflow
// run share it (matched by chat id). While chat-1's turn holds Unattended, chat-1 may start a
// workflow run in Unattended and is told nothing; chat-2 is refused, naming chat-1; Step by step
// is never refused for it.
void FlowsPanelTests::aChatAndItsOwnWorkflowRunShareUnattended() {
    sak::test::AiFakeToolRunner runner;
    sak::ai::AiApprovalService approvals(&chatContext);
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    runUnattendedOn(*bench.panel, runs, runner);
    bench.panel->setUnattendedHolder([]() -> std::optional<FlowUnattendedHolder> {
        return FlowUnattendedHolder{.chat_id = QStringLiteral("chat-1"),
                                    .name = QStringLiteral("the chat \"Fix the printer\"")};
    });
    QVERIFY(!bench.panel->unattendedHeldBy(FlowRunMode::Unattended, QStringLiteral("chat-1")));
    const std::optional<QString> other = bench.panel->unattendedHeldBy(FlowRunMode::Unattended,
                                                                       QStringLiteral("chat-2"));
    QVERIFY(other.has_value());
    QVERIFY2(other->contains(QStringLiteral("the chat \"Fix the printer\"")), qPrintable(*other));
    QVERIFY(!bench.panel->unattendedHeldBy(FlowRunMode::Assisted, QStringLiteral("chat-2")));

    const auto chat = bench.panel->chatRuns(&runner, approvals);
    QVERIFY(chat.has_value());
    ChatSink sink;
    FlowChatRunRequest own = chatRequest(FlowRunMode::Unattended, QStringLiteral("c1"));
    QCOMPARE(own.chat_id, QStringLiteral("chat-1"));
    const auto started = chat->get().runFlow(own, &sink);
    QVERIFY2(started.has_value(), qPrintable(started ? QString() : started.error().message));
    FlowChatRunRequest another = chatRequest(FlowRunMode::Unattended, QStringLiteral("c2"));
    another.chat_id = QStringLiteral("chat-2");
    const auto refused = chat->get().runFlow(another, &sink);
    QVERIFY(!refused.has_value());
    QVERIFY2(refused.error().message.contains(QStringLiteral("the chat")),
             qPrintable(refused.error().message));
}

// An empty chat id never matches a holder: the Workflows tab (asking with no id) is refused by
// a chat's holder and by its own run's, and a chat is refused by the tab's run.
void FlowsPanelTests::anEmptyChatIdNeverMatchesAHolder() {
    sak::test::AiFakeToolRunner runner;
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    runUnattendedOn(*bench.panel, runs, runner);
    bench.panel->setUnattendedHolder([]() -> std::optional<FlowUnattendedHolder> {
        return FlowUnattendedHolder{.chat_id = QStringLiteral("chat-1"),
                                    .name = QStringLiteral("the chat \"Fix the printer\"")};
    });
    QVERIFY(bench.panel->unattendedHeldBy(FlowRunMode::Unattended).has_value());

    bench.panel->setUnattendedHolder({});
    const auto tab = bench.panel->startRun(kDiskCheck, FlowRunMode::Unattended, {});
    QVERIFY2(tab.has_value(), qPrintable(tab ? QString() : tab.error()));
    QVERIFY(bench.panel->m_run->isOpen());
    const std::optional<QString> tab_asks = bench.panel->unattendedHeldBy(FlowRunMode::Unattended);
    QVERIFY(tab_asks.has_value());
    QVERIFY2(tab_asks->contains(QStringLiteral("the Workflows tab's run of")),
             qPrintable(*tab_asks));
    QVERIFY(bench.panel->unattendedHeldBy(FlowRunMode::Unattended, QStringLiteral("chat-1"))
                .has_value());
}

// A workflow started from an Unattended chat asks its own danger question (naming the workflow
// and its package steps): the chat's confirmation is never inherited.
void FlowsPanelTests::anUnattendedChatsWorkflowAsksItsOwnDangerQuestion() {
    sak::test::AiFakeToolRunner runner;
    sak::ai::AiApprovalService approvals(&chatContext);
    QTemporaryDir runs;
    QVERIFY(runs.isValid());
    Bench bench;
    QVERIFY(bench.ready);
    runUnattendedOn(*bench.panel, runs, runner);
    bench.panel->setUnattendedHolder([]() -> std::optional<FlowUnattendedHolder> {
        return FlowUnattendedHolder{.chat_id = QStringLiteral("chat-1"),
                                    .name = QStringLiteral("the chat \"Fix the printer\"")};
    });
    const auto chat = bench.panel->chatRuns(&runner, approvals);
    QVERIFY(chat.has_value());
    ChatSink sink;
    dangerQuestionsAsked() = 0;
    const auto started =
        chat->get().runFlow(chatRequest(FlowRunMode::Unattended, QStringLiteral("c1")), &sink);
    QVERIFY2(started.has_value(), qPrintable(started ? QString() : started.error().message));
    QTRY_COMPARE(runner.startedRequests().size(), 1);  // the run started, its step held
    QCOMPARE(dangerQuestionsAsked(), 1);
}

std::shared_ptr<CountingHelper> FlowsPanelTests::runUnattendedOn(
    sak::FlowsPanel& panel, const QTemporaryDir& runs, sak::test::AiFakeToolRunner& runner) {
    keepRunsIn(panel, runs);
    panel.m_run_env->make_unattended = &grantedUnattended;
    runner.setHoldRuns(true);
    auto helper = std::make_shared<CountingHelper>();
    panel.connectToolRunner(sak::FlowToolRunnerSource{
        .runner = [&runner] { return &runner; },
        .restore_point = {},
        .elevation_holds = sak::ai::AiElevationHolds::create(helper),
        .lease_manager_available = [] { return true; },
    });
    return helper;
}

void FlowsPanelTests::keepRunsIn(sak::FlowsPanel& panel, const QTemporaryDir& runs) {
    handedRunsFolders().append(runs.path());
    const QString folder = QDir::toNativeSeparators(runs.path());
    panel.m_run_env->open_store = [folder]() -> std::expected<FlowRunStore, QString> {
        auto root = sak::no_follow::HeldDirectory::open(folder);
        if (!root) {
            return std::unexpected(root.error());
        }
        return FlowRunStore::open(*root);
    };
    panel.m_run_env->read_disks = {};
    panel.m_run_env->make_unattended = {};
}

QTEST_MAIN(FlowsPanelTests)
#include "test_flows_panel.moc"
