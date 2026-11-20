// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_panel_web_mount.cpp
/// @brief The REAL AiAssistantPanel in a build with the web host (label web-runtime): the Chat
/// page is the chat view, so the old chat never takes the shared model client's turns.
///  - After the panel is built, and again after the client is connected once more, the old chat's
///    four turn slots do not listen to the client, while its model-list slot does.
///  - A reply with a tool call that reaches the old chat anyway is refused: nothing is
///    dispatched, run or asked for, and the refusal is logged.
///
/// The first case moved from test_ai_chat_session_host, whose check could not see a connection.
/// The panel connects with pointers-to-member, and a QMetaMethod disconnect never matches a
/// connection made that way, so the old control always failed and the old negatives held
/// whatever the panel did. As the panel's friend, this test disconnects by the same
/// pointers-to-member, and QObject::disconnect then says whether that exact connection existed.
/// Chats go to a temporary folder (ConversationStore's test root).

#include "sak/ai/ai_conversation_store.h"
#include "sak/ai/ai_model_client.h"
#include "sak/ai/openai_response_types.h"
#include "sak/ai_assistant_panel.h"

#include <QScopeGuard>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <memory>
#include <utility>

namespace sak {

class AiPanelWebMountTest : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void initTestCase();

    void panelMount_detachesTheOldChatFromTheModelClient();
    void panelMount_reconnectingTheClient_neverAttachesTheOldChat();
    void panelMount_oldToolLoop_refusesAReplysCalls();

private:
    QTemporaryDir m_chats;
};

void AiPanelWebMountTest::initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
    QVERIFY(m_chats.isValid());
    ai::ConversationStore::setDefaultRootDirectoryForTesting(m_chats.path());
}

// The Chat page mounts as the panel is built: the old chat's four turn slots no longer listen to
// the shared model client, and its model-list slot still does. Each check disconnects that one
// connection, so it is made once per signal.
void AiPanelWebMountTest::panelMount_detachesTheOldChatFromTheModelClient() {
    auto panel = std::make_unique<AiAssistantPanel>();
    ai::ModelClient* client = panel->m_client.get();
    QVERIFY(client != nullptr);
    AiAssistantPanel* receiver = panel.get();
    // Control: the mount keeps the model list's connection, and the check finds it.
    QVERIFY2(QObject::disconnect(
                 client, &ai::ModelClient::modelsReady, receiver, &AiAssistantPanel::onModelsReady),
             "the model list no longer reaches onModelsReady");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::responseReady,
                                  receiver,
                                  &AiAssistantPanel::onResponseReady),
             "responseReady still reaches the old chat's onResponseReady");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestStarted,
                                  receiver,
                                  &AiAssistantPanel::onRequestStarted),
             "requestStarted still reaches the old chat's onRequestStarted");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestFinished,
                                  receiver,
                                  &AiAssistantPanel::onRequestFinished),
             "requestFinished still reaches the old chat's onRequestFinished");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestFailed,
                                  receiver,
                                  &AiAssistantPanel::onRequestFailed),
             "requestFailed still reaches the old chat's onRequestFailed");
    AiAssistantPanel::release(std::move(panel));
}

// Whatever connects the client again after the mount (a later connectAiClient()), the old chat's
// four turn slots stay off it: they are never connected while the Chat page is the chat view,
// which a detach run once after the panel is built could not promise.
void AiPanelWebMountTest::panelMount_reconnectingTheClient_neverAttachesTheOldChat() {
    auto panel = std::make_unique<AiAssistantPanel>();
    panel->connectAiClient();
    ai::ModelClient* client = panel->m_client.get();
    QVERIFY(client != nullptr);
    AiAssistantPanel* receiver = panel.get();
    // Control: the reconnect did connect the model list again, and the check finds it.
    QVERIFY2(QObject::disconnect(
                 client, &ai::ModelClient::modelsReady, receiver, &AiAssistantPanel::onModelsReady),
             "after a reconnect, the model list does not reach onModelsReady");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::responseReady,
                                  receiver,
                                  &AiAssistantPanel::onResponseReady),
             "after a reconnect, responseReady reaches the old chat's onResponseReady");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestStarted,
                                  receiver,
                                  &AiAssistantPanel::onRequestStarted),
             "after a reconnect, requestStarted reaches the old chat's onRequestStarted");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestFinished,
                                  receiver,
                                  &AiAssistantPanel::onRequestFinished),
             "after a reconnect, requestFinished reaches the old chat's onRequestFinished");
    QVERIFY2(!QObject::disconnect(client,
                                  &ai::ModelClient::requestFailed,
                                  receiver,
                                  &AiAssistantPanel::onRequestFailed),
             "after a reconnect, requestFailed reaches the old chat's onRequestFailed");
    AiAssistantPanel::release(std::move(panel));
}

// A reply with a tool call that reaches the old chat anyway (its turn slot called directly) is
// refused before anything runs: the tool loop does not start, no call is counted, no tool turn
// begins, no request goes to the client, and the refusal is logged. The call is a read-only
// skill list, so a panel without the refusal runs nothing that asks or leaves the machine.
void AiPanelWebMountTest::panelMount_oldToolLoop_refusesAReplysCalls() {
    auto panel = std::make_unique<AiAssistantPanel>();
    const auto release = qScopeGuard([&panel] { AiAssistantPanel::release(std::move(panel)); });
    QSignalSpy log(panel.get(), &AiAssistantPanel::logOutput);
    const int iterations = panel->m_toolTurnIterations;
    const int calls = panel->m_toolCallsThisSession;
    const int active_tools = panel->m_runState.active_tools;
    ai::OpenAIFunctionCall call;
    call.call_id = QStringLiteral("call_skill_1");
    call.name = QStringLiteral("sak_skill");
    call.arguments_json = QStringLiteral("{\"operation\":\"list\",\"skill_id\":\"\"}");
    ai::OpenAIResponseResult reply;
    reply.id = QStringLiteral("resp_skill_1");
    reply.function_calls.append(call);
    panel->onResponseReady(reply);
    QVERIFY2(panel->m_toolTurnIterations == iterations,
             "the old chat's tool loop took a reply's calls");
    QVERIFY2(panel->m_toolCallsThisSession == calls, "the old chat counted a reply's tool calls");
    QVERIFY2(panel->m_runState.active_tools == active_tools,
             "the old chat's run state took a reply's tool calls");
    QVERIFY2(!panel->m_toolTurn.active(), "the old chat began a tool turn for a reply's calls");
    QVERIFY2(!panel->m_client->isBusy(), "the old chat sent a request for a reply's calls");
    bool refusal_logged = false;
    for (const QList<QVariant>& line : std::as_const(log)) {
        refusal_logged = refusal_logged ||
                         line.at(0).toString().contains(QLatin1String("refused 1 tool call"));
    }
    QVERIFY2(refusal_logged, "the old chat's refusal of a reply's calls was not logged");
}

}  // namespace sak

QTEST_MAIN(sak::AiPanelWebMountTest)
#include "test_ai_panel_web_mount.moc"
