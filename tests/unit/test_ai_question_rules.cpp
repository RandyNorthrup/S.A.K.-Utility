// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

/// @file test_ai_question_rules.cpp
/// @brief What a question card may ask and which answers it accepts (ai_question_rules.h): the
/// ask_user arguments as the model sends them (the strict schema's empty description included),
/// the question rules (ids, headers, modes, options, selection bounds, the card's size), the
/// answer rules ported from the reference harness (one answer per question; offered labels only,
/// no repeats; as many as the selection allows; options or text, never both or neither), the
/// clarification bounds, and the texts the model reads back.

#include "sak/ai/agent/ai_question_rules.h"
#include "sak/ai/ai_harness_constants.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest/QtTest>

using namespace sak::ai;

namespace {

AiQuestion question(const QString& id,
                    const QStringList& labels,
                    const QString& mode = QString(kAiQuestionSelectionSingle)) {
    AiQuestion out{
        .id = id,
        .header = QStringLiteral("Drive"),
        .question = QStringLiteral("Which drive?"),
        .selection = AiQuestionSelection{.mode = mode, .min_selections = {}, .max_selections = {}},
        .options = {}};
    for (const QString& label : labels) {
        out.options.append(AiQuestionOption{.label = label, .description = {}});
    }
    return out;
}

AiQuestionAnswer chose(const QString& id, const QString& label) {
    return AiQuestionAnswer{
        .question_id = id, .selected_label = label, .selected_labels = {}, .free_text = {}};
}

AiQuestionAnswer wrote(const QString& id, const QString& text) {
    return AiQuestionAnswer{
        .question_id = id, .selected_label = {}, .selected_labels = {}, .free_text = text};
}

QString askJson(const QJsonArray& questions) {
    return QString::fromUtf8(
        QJsonDocument(QJsonObject{{QStringLiteral("questions"), questions}}).toJson());
}

QJsonObject wireQuestion(const QString& id, const QString& mode, const QJsonArray& options) {
    return QJsonObject{
        {QStringLiteral("id"), id},
        {QStringLiteral("header"), QStringLiteral("Drive")},
        {QStringLiteral("question"), QStringLiteral("Which drive?")},
        {QStringLiteral("selection"), QJsonObject{{QStringLiteral("mode"), mode}}},
        {QStringLiteral("options"), options},
    };
}

}  // namespace

class TestAiQuestionRules : public QObject {
    Q_OBJECT

private Q_SLOTS:
    void askUserArguments_parseAsTheModelSendsThem();
    void askUserArguments_thatAreNotTheShape_areRefused();
    void questionRules_refuseWhatACardCannotAsk();
    void aCardWithTooManyQuestions_isRefused();
    void oneAnswerPerQuestion_isRequired();
    void anOptionNotOfferedIsRefused();
    void optionsOrTextNeverBothOrNeither();
    void selectionCountsFollowTheMode();
    void clarificationIsTrimmedAndBounded();
    void modelTexts_areTheReferences();
};

void TestAiQuestionRules::askUserArguments_parseAsTheModelSendsThem() {
    const QJsonArray options{
        QJsonObject{{QStringLiteral("label"), QStringLiteral("C:")},
                    {QStringLiteral("description"), QString()}},
        QJsonObject{{QStringLiteral("label"), QStringLiteral("D:")},
                    {QStringLiteral("description"), QStringLiteral("The data drive")}},
    };
    const auto parsed = aiParseAskUserArguments(
        askJson({wireQuestion(QStringLiteral("q1"), QStringLiteral("single"), options)}));
    QVERIFY2(parsed.has_value(), qPrintable(parsed ? QString() : parsed.error()));
    QCOMPARE(parsed->size(), 1);
    const AiQuestion& first = parsed->front();
    QCOMPARE(first.id, QStringLiteral("q1"));
    QCOMPARE(first.selection.mode, QString(kAiQuestionSelectionSingle));
    QCOMPARE(first.options.size(), 2);
    // The strict schema's empty description means none.
    QVERIFY(!first.options.at(0).description.has_value());
    QCOMPARE(first.options.at(1).description,
             std::optional<QString>(QStringLiteral("The data drive")));
}

void TestAiQuestionRules::askUserArguments_thatAreNotTheShape_areRefused() {
    QVERIFY(!aiParseAskUserArguments(QStringLiteral("{not json")));
    QVERIFY(!aiParseAskUserArguments(QStringLiteral("{\"questions\":{}}")));
    QVERIFY(!aiParseAskUserArguments(QStringLiteral("{\"questions\":[]}")));
    QVERIFY(!aiParseAskUserArguments(QStringLiteral("{\"questions\":[{\"id\":\"q1\"}]}")));
    const QJsonObject no_selection{{QStringLiteral("id"), QStringLiteral("q1")},
                                   {QStringLiteral("header"), QStringLiteral("H")},
                                   {QStringLiteral("question"), QStringLiteral("Q?")},
                                   {QStringLiteral("options"), QJsonArray{}}};
    QVERIFY(!aiParseAskUserArguments(askJson({no_selection})));
    QJsonObject bad_bound = wireQuestion(QStringLiteral("q1"), QStringLiteral("multiple"), {});
    bad_bound.insert(QStringLiteral("selection"),
                     QJsonObject{{QStringLiteral("mode"), QStringLiteral("multiple")},
                                 {QStringLiteral("minSelections"), -1}});
    QVERIFY(!aiParseAskUserArguments(askJson({bad_bound})));
}

void TestAiQuestionRules::questionRules_refuseWhatACardCannotAsk() {
    QVERIFY(aiValidateQuestions({question(QStringLiteral("q1"), {QStringLiteral("A")})}));
    // A question without options is answered in free text.
    QVERIFY(aiValidateQuestions({question(QStringLiteral("q1"), {})}));
    QVERIFY(!aiValidateQuestions({}));
    QVERIFY(!aiValidateQuestions({question(QString(), {QStringLiteral("A")})}));
    QVERIFY(!aiValidateQuestions(
        {question(QString(kAiQuestionIdMaxChars + 1, QLatin1Char('x')), {QStringLiteral("A")})}));
    QVERIFY(!aiValidateQuestions({question(QStringLiteral("q1"), {QStringLiteral("A")}),
                                  question(QStringLiteral("q1"), {QStringLiteral("B")})}));
    QVERIFY(!aiValidateQuestions(
        {question(QStringLiteral("q1"), {QStringLiteral("A"), QStringLiteral("A")})}));
    QVERIFY(!aiValidateQuestions({question(QStringLiteral("q1"), {QStringLiteral(" ")})}));
    QVERIFY(!aiValidateQuestions(
        {question(QStringLiteral("q1"), {QStringLiteral("A")}, QStringLiteral("ranked"))}));
    AiQuestion no_header = question(QStringLiteral("q1"), {QStringLiteral("A")});
    no_header.header.clear();
    QVERIFY(!aiValidateQuestions({no_header}));
    AiQuestion impossible = question(QStringLiteral("q1"),
                                     {QStringLiteral("A"), QStringLiteral("B")},
                                     QStringLiteral("multiple"));
    impossible.selection.min_selections = 3;
    QVERIFY(!aiValidateQuestions({impossible}));
    QStringList many;
    for (qsizetype index = 0; index <= kAiMaxOptionsPerQuestion; ++index) {
        many.append(QStringLiteral("o%1").arg(index));
    }
    QVERIFY(!aiValidateQuestions({question(QStringLiteral("q1"), many)}));
}

void TestAiQuestionRules::aCardWithTooManyQuestions_isRefused() {
    QList<AiQuestion> questions;
    for (qsizetype index = 0; index < kAiMaxQuestionsPerAsk; ++index) {
        questions.append(question(QStringLiteral("q%1").arg(index), {QStringLiteral("A")}));
    }
    QVERIFY(aiValidateQuestions(questions));
    questions.append(question(QStringLiteral("extra"), {QStringLiteral("A")}));
    QVERIFY(!aiValidateQuestions(questions));
}

void TestAiQuestionRules::oneAnswerPerQuestion_isRequired() {
    const QList<AiQuestion> card{question(QStringLiteral("q1"), {QStringLiteral("A")}),
                                 question(QStringLiteral("q2"), {QStringLiteral("B")})};
    QVERIFY(aiValidateQuestionAnswers(card,
                                      {chose(QStringLiteral("q1"), QStringLiteral("A")),
                                       chose(QStringLiteral("q2"), QStringLiteral("B"))}));
    QVERIFY(!aiValidateQuestionAnswers(card, {chose(QStringLiteral("q1"), QStringLiteral("A"))}));
    // Two answers, but both for q1: q2 has none.
    QVERIFY(!aiValidateQuestionAnswers(card,
                                       {chose(QStringLiteral("q1"), QStringLiteral("A")),
                                        chose(QStringLiteral("q1"), QStringLiteral("A"))}));
}

void TestAiQuestionRules::anOptionNotOfferedIsRefused() {
    const QList<AiQuestion> card{
        question(QStringLiteral("q1"), {QStringLiteral("C:"), QStringLiteral("D:")})};
    QVERIFY(aiValidateQuestionAnswers(card, {chose(QStringLiteral("q1"), QStringLiteral("D:"))}));
    const auto refused =
        aiValidateQuestionAnswers(card, {chose(QStringLiteral("q1"), QStringLiteral("E:"))});
    QVERIFY(!refused);
    QVERIFY(refused.error().contains(QStringLiteral("does not offer")));
}

void TestAiQuestionRules::optionsOrTextNeverBothOrNeither() {
    const QList<AiQuestion> card{question(QStringLiteral("q1"), {QStringLiteral("A")})};
    QVERIFY(
        aiValidateQuestionAnswers(card, {wrote(QStringLiteral("q1"), QStringLiteral("other"))}));
    AiQuestionAnswer both = chose(QStringLiteral("q1"), QStringLiteral("A"));
    both.free_text = QStringLiteral("and this");
    QVERIFY(!aiValidateQuestionAnswers(card, {both}));
    QVERIFY(!aiValidateQuestionAnswers(card,
                                       {AiQuestionAnswer{.question_id = QStringLiteral("q1"),
                                                         .selected_label = {},
                                                         .selected_labels = {},
                                                         .free_text = {}}}));
    QVERIFY(!aiValidateQuestionAnswers(card, {wrote(QStringLiteral("q1"), QStringLiteral("  "))}));
    AiQuestionAnswer twice = chose(QStringLiteral("q1"), QStringLiteral("A"));
    twice.selected_labels = QStringList{QStringLiteral("A")};
    QVERIFY(!aiValidateQuestionAnswers(card, {twice}));
}

void TestAiQuestionRules::selectionCountsFollowTheMode() {
    const QStringList labels{QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")};
    const QList<AiQuestion> single{question(QStringLiteral("q1"), labels)};
    AiQuestionAnswer two{.question_id = QStringLiteral("q1"),
                         .selected_label = {},
                         .selected_labels = QStringList{QStringLiteral("A"), QStringLiteral("B")},
                         .free_text = {}};
    QVERIFY(!aiValidateQuestionAnswers(single, {two}));
    QList<AiQuestion> multiple{
        question(QStringLiteral("q1"), labels, QString(kAiQuestionSelectionMultiple))};
    QVERIFY(aiValidateQuestionAnswers(multiple, {two}));
    AiQuestionAnswer repeated{.question_id = QStringLiteral("q1"),
                              .selected_label = {},
                              .selected_labels = QStringList{QStringLiteral("A"),
                                                             QStringLiteral("A")},
                              .free_text = {}};
    QVERIFY(!aiValidateQuestionAnswers(multiple, {repeated}));
    multiple.front().selection.max_selections = 1;
    QVERIFY(!aiValidateQuestionAnswers(multiple, {two}));
    multiple.front().selection.max_selections = std::nullopt;
    multiple.front().selection.min_selections = 3;
    QVERIFY(!aiValidateQuestionAnswers(multiple, {two}));
}

void TestAiQuestionRules::clarificationIsTrimmedAndBounded() {
    const auto trimmed = aiValidateClarification(QStringLiteral("  Neither, use E:  "));
    QVERIFY(trimmed);
    QCOMPARE(*trimmed, QStringLiteral("Neither, use E:"));
    QVERIFY(!aiValidateClarification(QStringLiteral("   ")));
    QVERIFY(aiValidateClarification(QString(kAiClarificationMaxChars, QLatin1Char('x'))));
    QVERIFY(!aiValidateClarification(QString(kAiClarificationMaxChars + 1, QLatin1Char('x'))));
}

void TestAiQuestionRules::modelTexts_areTheReferences() {
    const QString answered =
        aiQuestionAnsweredText({chose(QStringLiteral("q1"), QStringLiteral("D:"))});
    QVERIFY(answered.startsWith(QStringLiteral("The user answered:\n")));
    const QJsonDocument wire =
        QJsonDocument::fromJson(answered.section(QLatin1Char('\n'), 1).toUtf8());
    QVERIFY(wire.isArray());
    const QJsonObject first = wire.array().first().toObject();
    QCOMPARE(first.value(QStringLiteral("questionId")).toString(), QStringLiteral("q1"));
    QCOMPARE(first.value(QStringLiteral("selectedLabel")).toString(), QStringLiteral("D:"));
    QCOMPARE(aiQuestionClarifiedText(QStringLiteral("Use E:")),
             QStringLiteral("The user chose none of the options and explained instead:\nUse E:"));
    QCOMPARE(aiQuestionDeclinedText(),
             QStringLiteral("The user declined to answer. Proceed with your best judgment."));
}

QTEST_GUILESS_MAIN(TestAiQuestionRules)
#include "test_ai_question_rules.moc"
