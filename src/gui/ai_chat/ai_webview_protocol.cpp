// Copyright (c) 2026 Randy Northrup. All rights reserved.
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "sak/ai_chat/ai_webview_protocol.h"

#include "sak/ai/agent/ai_agent_event_json.h"

#include <QJsonArray>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>

namespace sak::ai {

namespace {

// ======================================================================================
// The page commands' shapes: the subset of webview-to-host.schema.json S.A.K. takes, field for
// field (test_ai_webview_protocol checks every sample against the vendored schema itself).
// ======================================================================================

enum class FieldType : std::uint8_t {
    String,
    Number,
    Integer,
    Bool,
    StringArray,
    /// An array of integers, each held to the field's minimum and maximum.
    IntegerArray,
    Object,
    ObjectArray,
    /// An object of one of several shapes (the schema's anyOf of objects).
    ObjectChoice,
    Any,
};

struct ObjectSpec;

struct FieldSpec {
    QLatin1StringView name;
    FieldType type{FieldType::String};
    bool required{false};
    /// The shortest string allowed, in code points; the fewest items of an array.
    qsizetype min_length{0};
    /// The longest string allowed, in code points; the most items of an array; -1 for no limit.
    qsizetype max_length{-1};
    std::span<const QLatin1StringView> allowed;
    /// A JSON Schema pattern a string must match (a search, as the schema means it); empty: none.
    QLatin1StringView pattern;
    const ObjectSpec* nested{nullptr};
    /// The shapes an ObjectChoice field may take; it must match at least one.
    std::span<const ObjectSpec* const> any_of;
    /// The least value of an integer field.
    double minimum{0};
    /// The greatest value of an integer field.
    double maximum{std::numeric_limits<double>::infinity()};
};

struct ObjectSpec {
    std::span<const FieldSpec> fields;
};

constexpr qsizetype kMaxContextMeterChars = 240;
constexpr qsizetype kMaxWebviewErrorMessageChars = 1000;
constexpr qsizetype kMaxWebviewErrorStackChars = 4000;
constexpr qsizetype kMaxClarificationChars = 500;
constexpr qsizetype kMaxErrorCodeChars = 64;
constexpr qsizetype kMaxErrorFrames = 16;
constexpr qsizetype kMaxFramePathChars = 260;
/// The longest id of an open question, its session, item or turn.
constexpr qsizetype kMaxOpenQuestionIdChars = 100;
/// The schemas' largest integer: JavaScript's Number.MAX_SAFE_INTEGER (2^53 - 1).
constexpr double kMaxSafeInteger = 9007199254740991.0;
/// The most reminders an open question carries.
constexpr double kMaxOpenQuestionReminders = 2;
/// The picker's limits (selectionCatalog and selectionChanged).
constexpr qsizetype kMaxSelectionModelIdChars = 200;
constexpr qsizetype kMaxSelectionLabelChars = 80;
constexpr qsizetype kMaxThinkingBudgets = 12;
/// A provider id: a lowercase letter, then up to 47 lowercase letters, digits or hyphens.
constexpr QLatin1StringView kProviderIdPattern{"^[a-z][a-z0-9-]{0,47}$"};

constexpr auto kReferenceIntents = std::to_array<QLatin1StringView>(
    {QLatin1StringView("reply"), QLatin1StringView("question"), QLatin1StringView("comment")});
constexpr auto kGitDrafts = std::to_array<QLatin1StringView>(
    {QLatin1StringView("commitMessage"), QLatin1StringView("pullRequest")});
constexpr auto kMeterLevels = std::to_array<QLatin1StringView>({
    QLatin1StringView("none"),
    QLatin1StringView("normal"),
    QLatin1StringView("medium"),
    QLatin1StringView("high"),
    QLatin1StringView("over"),
});
constexpr auto kErrorSources = std::to_array<QLatin1StringView>({
    QLatin1StringView("render"),
    QLatin1StringView("window"),
    QLatin1StringView("promise"),
    QLatin1StringView("hostMessage"),
});
constexpr auto kErrorKinds = std::to_array<QLatin1StringView>({
    QLatin1StringView("windowError"),
    QLatin1StringView("unhandledRejection"),
    QLatin1StringView("reactBoundary"),
});
constexpr auto kJumpDirections =
    std::to_array<QLatin1StringView>({QLatin1StringView("next"), QLatin1StringView("previous")});
/// hostAction's words, as the bundle spells them (its protocol's data, never S.A.K.'s wording).
constexpr auto kHostActions = std::to_array<QLatin1StringView>({
    QLatin1StringView("openSettings"),
    QLatin1StringView("openKeybindings"),
    QLatin1StringView("openLog"),
    QLatin1StringView("toggleFocusView"),
    QLatin1StringView("toggleCtrlEnterToSend"),
    QLatin1StringView("hideOnboarding"),
    QLatin1StringView("reload"),
    QLatin1StringView("openMuseSettings"),
    QLatin1StringView("manageSkills"),
    QLatin1StringView("importSkills"),
    QLatin1StringView("importFromAgents"),
    QLatin1StringView("showMcpServers"),
    QLatin1StringView("showHooks"),
    QLatin1StringView("showMemory"),
    QLatin1StringView("newWorktree"),
    QLatin1StringView("removeWorktree"),
    QLatin1StringView("openPullRequestInConversation"),
    QLatin1StringView("openModelApiStatus"),
    QLatin1StringView("openTasksTab"),
    QLatin1StringView("openUsagePage"),
    QLatin1StringView("installBundledSkills"),
    QLatin1StringView("updateBundledSkills"),
    QLatin1StringView("declineBundledSkills"),
    QLatin1StringView("startWithOwnModel"),
    QLatin1StringView("addModelProvider"),
    QLatin1StringView("manageModels"),
    QLatin1StringView("showWhatsNew"),
});
constexpr auto kOpenQuestionStates = std::to_array<QLatin1StringView>({
    QLatin1StringView("waiting"),
    QLatin1StringView("open"),
    QLatin1StringView("answered"),
    QLatin1StringView("cancelled"),
    QLatin1StringView("clarified"),
    QLatin1StringView("answeredLater"),
    QLatin1StringView("answeredOnReask"),
    QLatin1StringView("dismissed"),
    QLatin1StringView("expired"),
});
constexpr auto kModelApiBackend = std::to_array<QLatin1StringView>({kAiWebviewBackendModelApi});
constexpr auto kEffortLevels = std::to_array<QLatin1StringView>({
    QLatin1StringView("minimal"),
    QLatin1StringView("low"),
    QLatin1StringView("medium"),
    QLatin1StringView("high"),
    QLatin1StringView("xhigh"),
    QLatin1StringView("max"),
});
constexpr auto kThinkingToggleKind =
    std::to_array<QLatin1StringView>({QLatin1StringView("toggle")});
constexpr auto kThinkingBudgetKind =
    std::to_array<QLatin1StringView>({QLatin1StringView("budget")});

constexpr auto kTypeField = FieldSpec{
    .name = QLatin1StringView("type"),
    .required = true,
    .allowed = {},
    .pattern = {},
    .any_of = {},
};

constexpr auto kNoFields = std::to_array<FieldSpec>({kTypeField});
constexpr ObjectSpec kNoFieldsSpec{kNoFields};

constexpr auto kEpochFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("attachmentEpoch"),
        .type = FieldType::Number,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kEpochSpec{kEpochFields};

constexpr auto kSaveStateFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("state"),
        .type = FieldType::Any,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kSaveStateSpec{kSaveStateFields};

constexpr auto kReferenceFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("intent"),
        .required = true,
        .allowed = kReferenceIntents,
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("role"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {.name = QLatin1StringView("entryId"), .allowed = {}, .pattern = {}, .any_of = {}},
    {
        .name = QLatin1StringView("text"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kReferenceSpec{kReferenceFields};

constexpr auto kSendMessageFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("localId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("text"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("attachmentIds"),
        .type = FieldType::StringArray,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("includeEditorContext"),
        .type = FieldType::Bool,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("reference"),
        .type = FieldType::Object,
        .allowed = {},
        .pattern = {},
        .nested = &kReferenceSpec,
        .any_of = {},
    },
    {
        .name = QLatin1StringView("secretAccepted"),
        .type = FieldType::Bool,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {.name = QLatin1StringView("gitDraft"), .allowed = kGitDrafts, .pattern = {}, .any_of = {}},
    {.name = QLatin1StringView("gitDraftBase"), .allowed = {}, .pattern = {}, .any_of = {}},
});
constexpr ObjectSpec kSendMessageSpec{kSendMessageFields};

constexpr auto kWithdrawFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("localId"),
        .required = true,
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("turnId"),
        .required = true,
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("userMessageId"),
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kWithdrawSpec{kWithdrawFields};

constexpr auto kRequirementFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("approvalId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("sourceIndex"),
        .type = FieldType::Number,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kRequirementSpec{kRequirementFields};

constexpr auto kDecideFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("approvalId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("choiceId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("requirementId"),
        .type = FieldType::Object,
        .required = true,
        .allowed = {},
        .pattern = {},
        .nested = &kRequirementSpec,
        .any_of = {},
    },
    {.name = QLatin1StringView("feedback"), .allowed = {}, .pattern = {}, .any_of = {}},
});
constexpr ObjectSpec kDecideSpec{kDecideFields};

constexpr auto kAnswerItemFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("questionId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {.name = QLatin1StringView("selectedLabel"), .allowed = {}, .pattern = {}, .any_of = {}},
    {
        .name = QLatin1StringView("selectedLabels"),
        .type = FieldType::StringArray,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {.name = QLatin1StringView("freeText"), .allowed = {}, .pattern = {}, .any_of = {}},
});
constexpr ObjectSpec kAnswerItemSpec{kAnswerItemFields};

constexpr auto kAnswerFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("userInputId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("answers"),
        .type = FieldType::ObjectArray,
        .required = true,
        .allowed = {},
        .pattern = {},
        .nested = &kAnswerItemSpec,
        .any_of = {},
    },
});
constexpr ObjectSpec kAnswerSpec{kAnswerFields};

constexpr auto kQuestionFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("userInputId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kQuestionSpec{kQuestionFields};

constexpr auto kClarifyFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("userInputId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("text"),
        .required = true,
        .max_length = kMaxClarificationChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kClarifySpec{kClarifyFields};

constexpr auto kModeFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("modeId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kModeSpec{kModeFields};

constexpr auto kMeterFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("text"),
        .required = true,
        .max_length = kMaxContextMeterChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("level"),
        .required = true,
        .allowed = kMeterLevels,
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kMeterSpec{kMeterFields};

constexpr auto kFocusFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("focused"),
        .type = FieldType::Bool,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kFocusSpec{kFocusFields};

constexpr auto kTextFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("text"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kTextSpec{kTextFields};

constexpr auto kUrlFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("url"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kUrlSpec{kUrlFields};

constexpr auto kWebviewErrorFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("source"),
        .required = true,
        .allowed = kErrorSources,
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("message"),
        .required = true,
        .max_length = kMaxWebviewErrorMessageChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("stack"),
        .max_length = kMaxWebviewErrorStackChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kWebviewErrorSpec{kWebviewErrorFields};

constexpr auto kFrameFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("path"),
        .required = true,
        .min_length = 1,
        .max_length = kMaxFramePathChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("line"),
        .type = FieldType::Integer,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
        .minimum = 1,
    },
    {
        .name = QLatin1StringView("column"),
        .type = FieldType::Integer,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kFrameSpec{kFrameFields};

constexpr auto kReportErrorFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("kind"),
        .required = true,
        .allowed = kErrorKinds,
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("source"),
        .required = true,
        .allowed = kErrorSources,
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("code"),
        .required = true,
        .min_length = 1,
        .max_length = kMaxErrorCodeChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("frames"),
        .type = FieldType::ObjectArray,
        .required = true,
        .max_length = kMaxErrorFrames,
        .allowed = {},
        .pattern = {},
        .nested = &kFrameSpec,
        .any_of = {},
    },
});
constexpr ObjectSpec kReportErrorSpec{kReportErrorFields};

/// A required id of an open question, its session, item or turn: 1 to 100 characters.
constexpr FieldSpec openQuestionId(QLatin1StringView name) {
    return {
        .name = name,
        .required = true,
        .min_length = 1,
        .max_length = kMaxOpenQuestionIdChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    };
}

constexpr auto kOpenAnswersReplyFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("answers"),
        .type = FieldType::ObjectArray,
        .required = true,
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .nested = &kAnswerItemSpec,
        .any_of = {},
    },
});
constexpr ObjectSpec kOpenAnswersReplySpec{kOpenAnswersReplyFields};

constexpr auto kOpenExplanationReplyFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("explanation"),
        .required = true,
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kOpenExplanationReplySpec{kOpenExplanationReplyFields};

/// answerOpenQuestion's reply: the answers, or an explanation instead.
constexpr auto kOpenReplyShapes =
    std::to_array<const ObjectSpec*>({&kOpenAnswersReplySpec, &kOpenExplanationReplySpec});

constexpr auto kAnswerOpenFields = std::to_array<FieldSpec>({
    kTypeField,
    openQuestionId(QLatin1StringView("sessionId")),
    openQuestionId(QLatin1StringView("userInputId")),
    {
        .name = QLatin1StringView("reply"),
        .type = FieldType::ObjectChoice,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = kOpenReplyShapes,
    },
});
constexpr ObjectSpec kAnswerOpenSpec{kAnswerOpenFields};

constexpr auto kDismissOpenFields = std::to_array<FieldSpec>({
    kTypeField,
    openQuestionId(QLatin1StringView("sessionId")),
    openQuestionId(QLatin1StringView("userInputId")),
});
constexpr ObjectSpec kDismissOpenSpec{kDismissOpenFields};

constexpr auto kJumpOpenFields = std::to_array<FieldSpec>({
    kTypeField,
    openQuestionId(QLatin1StringView("sessionId")),
    {
        .name = QLatin1StringView("direction"),
        .required = true,
        .allowed = kJumpDirections,
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kJumpOpenSpec{kJumpOpenFields};

constexpr auto kHostActionFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("action"),
        .required = true,
        .allowed = kHostActions,
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kHostActionSpec{kHostActionFields};

// runReport carries a request id and the words after /report, nothing else: no field names a
// place, and the host never takes one from the page (the copy elsewhere is the host's own dialog).
constexpr auto kRunReportFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("requestId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("argumentsText"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kRunReportSpec{kRunReportFields};

// The chat's attachments. A path the page sends is shape-checked here and never read.
constexpr qsizetype kMaxAttachRequestIdChars = 256;
constexpr qsizetype kMaxPathTokenChars = 4096;
/// The longest base64 a pasted picture may come as (the schema's limit).
constexpr qsizetype kMaxPastedImageBase64Chars = 42'666'668;
constexpr auto kAttachMediaFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("requestId"),
        .required = true,
        .min_length = 1,
        .max_length = kMaxAttachRequestIdChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("pathToken"),
        .required = true,
        .min_length = 1,
        .max_length = kMaxPathTokenChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("attachmentEpoch"),
        .type = FieldType::Integer,
        .allowed = {},
        .pattern = {},
        .any_of = {},
        .maximum = kMaxSafeInteger,
    },
});
constexpr ObjectSpec kAttachMediaSpec{kAttachMediaFields};
constexpr auto kAttachImageDataFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("name"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("mediaType"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("base64"),
        .required = true,
        .max_length = kMaxPastedImageBase64Chars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {.name = QLatin1StringView("requestId"), .allowed = {}, .pattern = {}, .any_of = {}},
    // A counter, as attachMedia's is: a whole number (the schema says only "number").
    {
        .name = QLatin1StringView("attachmentEpoch"),
        .type = FieldType::Integer,
        .allowed = {},
        .pattern = {},
        .any_of = {},
        .maximum = kMaxSafeInteger,
    },
});
constexpr ObjectSpec kAttachImageDataSpec{kAttachImageDataFields};
constexpr auto kRemoveAttachmentFields = std::to_array<FieldSpec>({
    kTypeField,
    {.name = QLatin1StringView("id"), .required = true, .allowed = {}, .pattern = {}, .any_of = {}},
});
constexpr ObjectSpec kRemoveAttachSpec{kRemoveAttachmentFields};
constexpr auto kDroppedUrisFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("uris"),
        .type = FieldType::StringArray,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kDroppedUrisSpec{kDroppedUrisFields};
constexpr auto kOpenFileFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("path"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("startLine"),
        .type = FieldType::Number,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("endLine"),
        .type = FieldType::Number,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kOpenFileSpec{kOpenFileFields};

// renameSession carries the name the header title was given, nothing else.
constexpr auto kRenameSessionFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("name"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kRenameSessionSpec{kRenameSessionFields};

// The page's attachment generation on a chat change: a counter, as attachMedia's is (the schema
// says only "number").
constexpr FieldSpec kChatChangeEpochField{
    .name = QLatin1StringView("attachmentEpoch"),
    .type = FieldType::Integer,
    .allowed = {},
    .pattern = {},
    .any_of = {},
    .maximum = kMaxSafeInteger,
};
constexpr auto kForkSessionFields = std::to_array<FieldSpec>({
    kTypeField,
    {.name = QLatin1StringView("lastTurnId"), .allowed = {}, .pattern = {}, .any_of = {}},
    kChatChangeEpochField,
});
constexpr ObjectSpec kForkSessionSpec{kForkSessionFields};
constexpr auto kRewindConversationFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("sourceSessionId"),
        .required = true,
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("itemId"),
        .required = true,
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("turnId"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {.name = QLatin1StringView("lastTurnId"), .allowed = {}, .pattern = {}, .any_of = {}},
    {
        .name = QLatin1StringView("text"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("imageCount"),
        .type = FieldType::Number,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    kChatChangeEpochField,
});
constexpr ObjectSpec kRewindConversationSpec{kRewindConversationFields};
// resumeSession: the chosen chat's id and the page's attachment generation.
constexpr auto kResumeSessionFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("sessionId"),
        .required = true,
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    kChatChangeEpochField,
});
constexpr ObjectSpec kResumeSessionSpec{kResumeSessionFields};

// ======================================================================================
// The host's openQuestions message, field for field as host-to-webview.schema.json has it: the
// snapshot is built outside this file, so it is checked before it is posted.
// ======================================================================================

constexpr auto kCardSelectionFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("mode"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("minSelections"),
        .type = FieldType::Number,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("maxSelections"),
        .type = FieldType::Number,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kCardSelectionSpec{kCardSelectionFields};

constexpr auto kCardOptionFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("label"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {.name = QLatin1StringView("description"), .allowed = {}, .pattern = {}, .any_of = {}},
});
constexpr ObjectSpec kCardOptionSpec{kCardOptionFields};

constexpr auto kCardQuestionFields = std::to_array<FieldSpec>({
    {.name = QLatin1StringView("id"), .required = true, .allowed = {}, .pattern = {}, .any_of = {}},
    {
        .name = QLatin1StringView("header"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("question"),
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("selection"),
        .type = FieldType::Object,
        .required = true,
        .allowed = {},
        .pattern = {},
        .nested = &kCardSelectionSpec,
        .any_of = {},
    },
    {
        .name = QLatin1StringView("options"),
        .type = FieldType::ObjectArray,
        .required = true,
        .allowed = {},
        .pattern = {},
        .nested = &kCardOptionSpec,
        .any_of = {},
    },
});
constexpr ObjectSpec kCardQuestionSpec{kCardQuestionFields};

/// A time of an open question, in milliseconds since the epoch: 0 to the largest safe integer.
constexpr FieldSpec openQuestionTime(QLatin1StringView name, bool required) {
    return {
        .name = name,
        .type = FieldType::Integer,
        .required = required,
        .allowed = {},
        .pattern = {},
        .any_of = {},
        .maximum = kMaxSafeInteger,
    };
}

constexpr auto kOpenQuestionFields = std::to_array<FieldSpec>({
    openQuestionId(QLatin1StringView("userInputId")),
    openQuestionId(QLatin1StringView("sessionId")),
    openQuestionId(QLatin1StringView("itemId")),
    openQuestionId(QLatin1StringView("turnId")),
    {
        .name = QLatin1StringView("questions"),
        .type = FieldType::ObjectArray,
        .required = true,
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .nested = &kCardQuestionSpec,
        .any_of = {},
    },
    {
        .name = QLatin1StringView("key"),
        .required = true,
        .min_length = 1,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("state"),
        .required = true,
        .allowed = kOpenQuestionStates,
        .pattern = {},
        .any_of = {},
    },
    openQuestionTime(QLatin1StringView("askedAt"), true),
    openQuestionTime(QLatin1StringView("deadlineAt"), false),
    openQuestionTime(QLatin1StringView("deferredAt"), false),
    {
        .name = QLatin1StringView("reminders"),
        .type = FieldType::Integer,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
        .maximum = kMaxOpenQuestionReminders,
    },
    {
        .name = QLatin1StringView("backend"),
        .required = true,
        .allowed = kModelApiBackend,
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kOpenQuestionSpec{kOpenQuestionFields};

constexpr auto kOpenQuestionsSnapshotFields = std::to_array<FieldSpec>({
    openQuestionId(QLatin1StringView("sessionId")),
    {
        .name = QLatin1StringView("questions"),
        .type = FieldType::ObjectArray,
        .required = true,
        .allowed = {},
        .pattern = {},
        .nested = &kOpenQuestionSpec,
        .any_of = {},
    },
});
constexpr ObjectSpec kOpenQuestionsSnapshotSpec{kOpenQuestionsSnapshotFields};

constexpr auto kOpenQuestionsFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("snapshot"),
        .type = FieldType::Object,
        .required = true,
        .allowed = {},
        .pattern = {},
        .nested = &kOpenQuestionsSnapshotSpec,
        .any_of = {},
    },
});
constexpr ObjectSpec kOpenQuestionsSpec{kOpenQuestionsFields};

// ======================================================================================
// The provider and model picker, field for field as both schemas have it: selectionChanged
// from the page, selectionCatalog to it (built in this file from S.A.K.'s values, and checked
// all the same, since those values come from outside).
// ======================================================================================

constexpr auto kThinkingSelectionFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("isOn"),
        .type = FieldType::Bool,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("budget"),
        .type = FieldType::Integer,
        .allowed = {},
        .pattern = {},
        .any_of = {},
        .minimum = 1,
        .maximum = kMaxSafeInteger,
    },
});
constexpr ObjectSpec kThinkingSelectionSpec{kThinkingSelectionFields};

constexpr auto kSelectionFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("providerId"),
        .allowed = {},
        .pattern = kProviderIdPattern,
        .any_of = {},
    },
    {
        .name = QLatin1StringView("modelId"),
        .max_length = kMaxSelectionModelIdChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {.name = QLatin1StringView("effort"), .allowed = kEffortLevels, .pattern = {}, .any_of = {}},
    {
        .name = QLatin1StringView("thinking"),
        .type = FieldType::Object,
        .allowed = {},
        .pattern = {},
        .nested = &kThinkingSelectionSpec,
        .any_of = {},
    },
});
constexpr ObjectSpec kSelectionSpec{kSelectionFields};

constexpr auto kSelectionChangedFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("selection"),
        .type = FieldType::Object,
        .required = true,
        .allowed = {},
        .pattern = {},
        .nested = &kSelectionSpec,
        .any_of = {},
    },
});
constexpr ObjectSpec kSelectionChangedSpec{kSelectionChangedFields};

constexpr auto kCatalogProviderFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("id"),
        .required = true,
        .allowed = {},
        .pattern = kProviderIdPattern,
        .any_of = {},
    },
    {
        .name = QLatin1StringView("label"),
        .required = true,
        .min_length = 1,
        .max_length = kMaxSelectionLabelChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("isLocal"),
        .type = FieldType::Bool,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kCatalogProviderSpec{kCatalogProviderFields};

constexpr auto kThinkingToggleFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("kind"),
        .required = true,
        .allowed = kThinkingToggleKind,
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("isOnByDefault"),
        .type = FieldType::Bool,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kThinkingToggleSpec{kThinkingToggleFields};

constexpr auto kThinkingBudgetFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("kind"),
        .required = true,
        .allowed = kThinkingBudgetKind,
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("budgets"),
        .type = FieldType::IntegerArray,
        .required = true,
        .min_length = 1,
        .max_length = kMaxThinkingBudgets,
        .allowed = {},
        .pattern = {},
        .any_of = {},
        .minimum = 1,
        .maximum = kMaxSafeInteger,
    },
    {
        .name = QLatin1StringView("canTurnOff"),
        .type = FieldType::Bool,
        .required = true,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
});
constexpr ObjectSpec kThinkingBudgetSpec{kThinkingBudgetFields};

/// A model's thinking: a toggle or a choice of budgets (the schema's oneOf, told apart by kind).
constexpr auto kThinkingChoiceShapes =
    std::to_array<const ObjectSpec*>({&kThinkingToggleSpec, &kThinkingBudgetSpec});

constexpr auto kCatalogModelFields = std::to_array<FieldSpec>({
    {
        .name = QLatin1StringView("providerId"),
        .required = true,
        .allowed = {},
        .pattern = kProviderIdPattern,
        .any_of = {},
    },
    {
        .name = QLatin1StringView("modelId"),
        .required = true,
        .min_length = 1,
        .max_length = kMaxSelectionModelIdChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("label"),
        .required = true,
        .min_length = 1,
        .max_length = kMaxSelectionLabelChars,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("isDefault"),
        .type = FieldType::Bool,
        .allowed = {},
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("contextLimit"),
        .type = FieldType::Integer,
        .allowed = {},
        .pattern = {},
        .any_of = {},
        .minimum = 1,
        .maximum = kMaxSafeInteger,
    },
    {
        .name = QLatin1StringView("efforts"),
        .type = FieldType::StringArray,
        .min_length = 1,
        .allowed = kEffortLevels,
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("defaultEffort"),
        .allowed = kEffortLevels,
        .pattern = {},
        .any_of = {},
    },
    {
        .name = QLatin1StringView("thinking"),
        .type = FieldType::ObjectChoice,
        .allowed = {},
        .pattern = {},
        .any_of = kThinkingChoiceShapes,
    },
});
constexpr ObjectSpec kCatalogModelSpec{kCatalogModelFields};

constexpr auto kSelectionCatalogFields = std::to_array<FieldSpec>({
    kTypeField,
    {
        .name = QLatin1StringView("providers"),
        .type = FieldType::ObjectArray,
        .required = true,
        .max_length = kAiChatMaxSelectionProviders,
        .allowed = {},
        .pattern = {},
        .nested = &kCatalogProviderSpec,
        .any_of = {},
    },
    {
        .name = QLatin1StringView("models"),
        .type = FieldType::ObjectArray,
        .required = true,
        .max_length = kAiChatMaxSelectionModels,
        .allowed = {},
        .pattern = {},
        .nested = &kCatalogModelSpec,
        .any_of = {},
    },
    {
        .name = QLatin1StringView("selection"),
        .type = FieldType::Object,
        .required = true,
        .allowed = {},
        .pattern = {},
        .nested = &kSelectionSpec,
        .any_of = {},
    },
});
constexpr ObjectSpec kSelectionCatalogSpec{kSelectionCatalogFields};

struct CommandSpec {
    AiPageCommandKind kind{AiPageCommandKind::Ready};
    QLatin1StringView type;
    const ObjectSpec* spec{nullptr};
};

/// One attachment command, on one line.
constexpr CommandSpec attachCommand(AiPageCommandKind kind,
                                    const char* type,
                                    const ObjectSpec* spec) {
    return {
        .kind = kind,
        .type = QLatin1StringView(type),
        .spec = spec,
    };
}

constexpr auto kCommands = std::to_array<CommandSpec>({
    {
        .kind = AiPageCommandKind::Ready,
        .type = QLatin1StringView("ready"),
        .spec = &kEpochSpec,
    },
    {
        .kind = AiPageCommandKind::SaveState,
        .type = QLatin1StringView("saveState"),
        .spec = &kSaveStateSpec,
    },
    {
        .kind = AiPageCommandKind::SendMessage,
        .type = QLatin1StringView("sendMessage"),
        .spec = &kSendMessageSpec,
    },
    {
        .kind = AiPageCommandKind::CancelTurn,
        .type = QLatin1StringView("cancelTurn"),
        .spec = &kNoFieldsSpec,
    },
    {
        .kind = AiPageCommandKind::WithdrawQueued,
        .type = QLatin1StringView("withdrawQueued"),
        .spec = &kWithdrawSpec,
    },
    {
        .kind = AiPageCommandKind::DecideApproval,
        .type = QLatin1StringView("decideApproval"),
        .spec = &kDecideSpec,
    },
    {
        .kind = AiPageCommandKind::AnswerQuestion,
        .type = QLatin1StringView("answerQuestion"),
        .spec = &kAnswerSpec,
    },
    {
        .kind = AiPageCommandKind::CancelQuestion,
        .type = QLatin1StringView("cancelQuestion"),
        .spec = &kQuestionSpec,
    },
    {
        .kind = AiPageCommandKind::ClarifyQuestion,
        .type = QLatin1StringView("clarifyQuestion"),
        .spec = &kClarifySpec,
    },
    {
        .kind = AiPageCommandKind::HostModeSelected,
        .type = QLatin1StringView("hostModeSelected"),
        .spec = &kModeSpec,
    },
    {
        .kind = AiPageCommandKind::ContextMeterText,
        .type = QLatin1StringView("contextMeterText"),
        .spec = &kMeterSpec,
    },
    {
        .kind = AiPageCommandKind::InputFocusChanged,
        .type = QLatin1StringView("inputFocusChanged"),
        .spec = &kFocusSpec,
    },
    {
        .kind = AiPageCommandKind::SurfaceFocused,
        .type = QLatin1StringView("surfaceFocused"),
        .spec = &kNoFieldsSpec,
    },
    {
        .kind = AiPageCommandKind::CopyText,
        .type = QLatin1StringView("copyText"),
        .spec = &kTextSpec,
    },
    {
        .kind = AiPageCommandKind::OpenExternal,
        .type = QLatin1StringView("openExternal"),
        .spec = &kUrlSpec,
    },
    {
        .kind = AiPageCommandKind::ClearConversation,
        .type = QLatin1StringView("clearConversation"),
        .spec = &kEpochSpec,
    },
    {
        .kind = AiPageCommandKind::WebviewError,
        .type = QLatin1StringView("webviewError"),
        .spec = &kWebviewErrorSpec,
    },
    {
        .kind = AiPageCommandKind::ReportWebviewError,
        .type = QLatin1StringView("reportWebviewError"),
        .spec = &kReportErrorSpec,
    },
    {
        .kind = AiPageCommandKind::AnswerOpenQuestion,
        .type = QLatin1StringView("answerOpenQuestion"),
        .spec = &kAnswerOpenSpec,
    },
    {
        .kind = AiPageCommandKind::DismissOpenQuestion,
        .type = QLatin1StringView("dismissOpenQuestion"),
        .spec = &kDismissOpenSpec,
    },
    {
        .kind = AiPageCommandKind::JumpToOpenQuestion,
        .type = QLatin1StringView("jumpToOpenQuestion"),
        .spec = &kJumpOpenSpec,
    },
    {
        .kind = AiPageCommandKind::HostAction,
        .type = QLatin1StringView("hostAction"),
        .spec = &kHostActionSpec,
    },
    {
        .kind = AiPageCommandKind::OpenAccounts,
        .type = QLatin1StringView("openAccounts"),
        .spec = &kNoFieldsSpec,
    },
    {
        .kind = AiPageCommandKind::Compact,
        .type = QLatin1StringView("compact"),
        .spec = &kNoFieldsSpec,
    },
    {
        .kind = AiPageCommandKind::SelectionChanged,
        .type = QLatin1StringView("selectionChanged"),
        .spec = &kSelectionChangedSpec,
    },
    {
        .kind = AiPageCommandKind::RunReport,
        .type = QLatin1StringView("runReport"),
        .spec = &kRunReportSpec,
    },
    // The chat's attachments.
    attachCommand(AiPageCommandKind::PickFile, "pickFile", &kNoFieldsSpec),
    attachCommand(AiPageCommandKind::AttachMedia, "attachMedia", &kAttachMediaSpec),
    attachCommand(AiPageCommandKind::AttachImageData, "attachImageData", &kAttachImageDataSpec),
    attachCommand(AiPageCommandKind::RemoveAttachment, "removeAttachment", &kRemoveAttachSpec),
    attachCommand(AiPageCommandKind::DroppedUris, "droppedUris", &kDroppedUrisSpec),
    attachCommand(AiPageCommandKind::OpenFile, "openFile", &kOpenFileSpec),
    // The chat's sessions (H6).
    {
        .kind = AiPageCommandKind::RenameSession,
        .type = QLatin1StringView("renameSession"),
        .spec = &kRenameSessionSpec,
    },
    {
        .kind = AiPageCommandKind::ForkSession,
        .type = QLatin1StringView("forkSession"),
        .spec = &kForkSessionSpec,
    },
    {
        .kind = AiPageCommandKind::RewindConversation,
        .type = QLatin1StringView("rewindConversation"),
        .spec = &kRewindConversationSpec,
    },
    {
        .kind = AiPageCommandKind::ListSessions,
        .type = QLatin1StringView("listSessions"),
        .spec = &kNoFieldsSpec,
    },
    {
        .kind = AiPageCommandKind::ResumeSession,
        .type = QLatin1StringView("resumeSession"),
        .spec = &kResumeSessionSpec,
    },
});

constexpr auto kHostTypes = std::to_array<QLatin1StringView>({
    host_message::kRestoreState,
    host_message::kUiTable,
    host_message::kInit,
    host_message::kHostTheme,
    host_message::kHostModeChanged,
    host_message::kAgentEvent,
    host_message::kTurnAccepted,
    host_message::kSendFailed,
    host_message::kQueuedWithdrawn,
    host_message::kWithdrawRefused,
    host_message::kNotice,
    host_message::kConversationCleared,
    host_message::kFocusInput,
    host_message::kAuthState,
    host_message::kOpenQuestions,
    host_message::kSelectionCatalog,
    host_message::kReportCommandResult,
    host_message::kAttachmentAdded,
    host_message::kAttachmentRejected,
    host_message::kAttachmentsCleared,
    host_message::kSessionInfo,
    host_message::kRestoreDraft,
    host_message::kSurfaceState,
    host_message::kSessionList,
    host_message::kHistoryLoaded,
});

/// A host message whose fields are checked before it is posted: one this file does not build.
struct HostShape {
    QLatin1StringView type;
    const ObjectSpec* spec{nullptr};
};

constexpr auto kHostShapes = std::to_array<HostShape>({
    {.type = host_message::kOpenQuestions, .spec = &kOpenQuestionsSpec},
    {.type = host_message::kSelectionCatalog, .spec = &kSelectionCatalogSpec},
});

/// The keys that name a backend anywhere in a message (the schemas' "backend" and "sourceBackend").
constexpr auto kBackendKeys = std::to_array<QLatin1StringView>(
    {QLatin1StringView("backend"), QLatin1StringView("sourceBackend")});

const CommandSpec* commandFor(const QString& type) {
    for (const CommandSpec& command : kCommands) {
        if (type == command.type) {
            return &command;
        }
    }
    return nullptr;
}

const ObjectSpec* hostShapeFor(const QString& type) {
    for (const HostShape& shape : kHostShapes) {
        if (type == shape.type) {
            return shape.spec;
        }
    }
    return nullptr;
}

const FieldSpec* fieldFor(const ObjectSpec& spec, const QString& name) {
    for (const FieldSpec& field : spec.fields) {
        if (name == field.name) {
            return &field;
        }
    }
    return nullptr;
}

/// JSON Schema counts a string's length in code points.
qsizetype codePoints(const QString& text) {
    return text.toUcs4().size();
}

std::expected<void, QString> checkObject(const QJsonObject& object,
                                         const ObjectSpec& spec,
                                         const QString& path);

/// @p path is refused as not being @p what unless @p ok.
std::expected<void, QString> refuseUnless(bool ok, const QString& path, QLatin1StringView what) {
    if (ok) {
        return {};
    }
    return std::unexpected(QStringLiteral("%1 is not %2").arg(path, what));
}

/// Whether @p text is one of @p allowed; any text when the list is empty.
bool isAllowed(const QString& text, std::span<const QLatin1StringView> allowed) {
    return allowed.empty() ||
           std::ranges::any_of(allowed, [&text](QLatin1StringView value) { return text == value; });
}

/// Whether @p text matches @p pattern. JSON Schema's pattern is a search, not a whole-string
/// match; the schemas anchor their own patterns. Any text when there is no pattern.
bool matchesPattern(const QString& text, QLatin1StringView pattern) {
    return pattern.isEmpty() || QRegularExpression(QString(pattern)).match(text).hasMatch();
}

std::expected<void, QString> checkString(const QJsonValue& value,
                                         const FieldSpec& field,
                                         const QString& path) {
    if (!value.isString()) {
        return std::unexpected(QStringLiteral("%1 is not a string").arg(path));
    }
    const QString text = value.toString();
    const qsizetype length = codePoints(text);
    if (length < field.min_length) {
        return std::unexpected(
            QStringLiteral("%1 is shorter than %2").arg(path).arg(field.min_length));
    }
    if (field.max_length >= 0 && length > field.max_length) {
        return std::unexpected(
            QStringLiteral("%1 is longer than %2 characters").arg(path).arg(field.max_length));
    }
    if (!matchesPattern(text, field.pattern)) {
        return std::unexpected(QStringLiteral("%1 does not match its pattern").arg(path));
    }
    return refuseUnless(isAllowed(text, field.allowed),
                        path,
                        QLatin1StringView("one of its allowed values"));
}

std::expected<void, QString> checkInteger(const QJsonValue& value,
                                          const FieldSpec& field,
                                          const QString& path) {
    const double number = value.toDouble();
    if (!value.isDouble() || std::floor(number) != number) {
        return std::unexpected(QStringLiteral("%1 is not an integer").arg(path));
    }
    if (number < field.minimum) {
        return std::unexpected(QStringLiteral("%1 is below %2").arg(path).arg(field.minimum));
    }
    if (number > field.maximum) {
        return std::unexpected(QStringLiteral("%1 is above %2").arg(path).arg(field.maximum));
    }
    return {};
}

std::expected<void, QString> checkNested(const QJsonValue& value,
                                         const FieldSpec& field,
                                         const QString& path) {
    if (!value.isObject()) {
        return std::unexpected(QStringLiteral("%1 is not an object").arg(path));
    }
    return checkObject(value.toObject(), *field.nested, path);
}

/// An object that matches at least one of @p field's shapes (the schema's anyOf).
std::expected<void, QString> checkChoice(const QJsonValue& value,
                                         const FieldSpec& field,
                                         const QString& path) {
    if (!value.isObject()) {
        return std::unexpected(QStringLiteral("%1 is not an object").arg(path));
    }
    const QJsonObject object = value.toObject();
    const bool matched = std::ranges::any_of(field.any_of, [&](const ObjectSpec* shape) {
        return checkObject(object, *shape, path).has_value();
    });
    return refuseUnless(matched, path, QLatin1StringView("one of its allowed shapes"));
}

std::expected<void, QString> checkItem(const QJsonValue& item,
                                       const FieldSpec& field,
                                       const QString& item_path) {
    if (field.type == FieldType::StringArray) {
        if (!item.isString()) {
            return refuseUnless(false, item_path, QLatin1StringView("a string item"));
        }
        return refuseUnless(isAllowed(item.toString(), field.allowed),
                            item_path,
                            QLatin1StringView("one of its allowed values"));
    }
    if (field.type == FieldType::IntegerArray) {
        return checkInteger(item, field, item_path);
    }
    return checkNested(item, field, item_path);
}

std::expected<void, QString> checkArray(const QJsonValue& value,
                                        const FieldSpec& field,
                                        const QString& path) {
    if (!value.isArray()) {
        return std::unexpected(QStringLiteral("%1 is not an array").arg(path));
    }
    const QJsonArray items = value.toArray();
    if (items.size() < field.min_length) {
        return std::unexpected(
            QStringLiteral("%1 has fewer than %2 items").arg(path).arg(field.min_length));
    }
    if (field.max_length >= 0 && items.size() > field.max_length) {
        return std::unexpected(
            QStringLiteral("%1 has more than %2 items").arg(path).arg(field.max_length));
    }
    for (qsizetype index = 0; index < items.size(); ++index) {
        const QString item_path = QStringLiteral("%1[%2]").arg(path).arg(index);
        if (auto checked = checkItem(items.at(index), field, item_path); !checked) {
            return checked;
        }
    }
    return {};
}

bool isArrayType(FieldType type) {
    return type == FieldType::StringArray || type == FieldType::IntegerArray ||
           type == FieldType::ObjectArray;
}

/// A string, number, integer or boolean field.
std::expected<void, QString> checkScalar(const QJsonValue& value,
                                         const FieldSpec& field,
                                         const QString& path) {
    if (field.type == FieldType::String) {
        return checkString(value, field, path);
    }
    if (field.type == FieldType::Number) {
        return refuseUnless(value.isDouble(), path, QLatin1StringView("a number"));
    }
    if (field.type == FieldType::Integer) {
        return checkInteger(value, field, path);
    }
    Q_ASSERT(field.type == FieldType::Bool);
    return refuseUnless(value.isBool(), path, QLatin1StringView("a boolean"));
}

std::expected<void, QString> checkValue(const QJsonValue& value,
                                        const FieldSpec& field,
                                        const QString& path) {
    if (isArrayType(field.type)) {
        return checkArray(value, field, path);
    }
    if (field.type == FieldType::Object) {
        return checkNested(value, field, path);
    }
    if (field.type == FieldType::ObjectChoice) {
        return checkChoice(value, field, path);
    }
    if (field.type == FieldType::Any) {
        return {};
    }
    return checkScalar(value, field, path);
}

std::expected<void, QString> checkObject(const QJsonObject& object,
                                         const ObjectSpec& spec,
                                         const QString& path) {
    for (auto it = object.begin(); it != object.end(); ++it) {
        const QString field_path = path.isEmpty() ? it.key() : path + QLatin1Char('.') + it.key();
        const FieldSpec* field = fieldFor(spec, it.key());
        if (field == nullptr) {
            return std::unexpected(
                QStringLiteral("%1 is a field its schema does not define").arg(field_path));
        }
        if (auto checked = checkValue(it.value(), *field, field_path); !checked) {
            return checked;
        }
    }
    for (const FieldSpec& field : spec.fields) {
        if (field.required && !object.contains(field.name)) {
            const QString field_path = path.isEmpty() ? QString(field.name)
                                                      : path + QLatin1Char('.') + field.name;
            return std::unexpected(QStringLiteral("%1 is required and missing").arg(field_path));
        }
    }
    return {};
}

std::optional<QString> foreignBackendIn(const QJsonObject& object);

std::optional<QString> foreignBackendInValue(const QJsonValue& value) {
    if (value.isObject()) {
        return foreignBackendIn(value.toObject());
    }
    if (!value.isArray()) {
        return std::nullopt;
    }
    for (const QJsonValue item : value.toArray()) {
        if (auto found = foreignBackendInValue(item)) {
            return found;
        }
    }
    return std::nullopt;
}

bool namesBackend(const QString& key) {
    return std::ranges::any_of(kBackendKeys, [&key](QLatin1StringView backend_key) {
        return key == backend_key;
    });
}

std::optional<QString> foreignBackendIn(const QJsonObject& object) {
    for (auto it = object.begin(); it != object.end(); ++it) {
        if (namesBackend(it.key()) && it.value().toString() != kAiWebviewBackendModelApi) {
            // A backend that is not a string names no backend S.A.K. offers either.
            return it.value().isString() ? it.value().toString() : QStringLiteral("(not a string)");
        }
        if (auto found = foreignBackendInValue(it.value())) {
            return found;
        }
    }
    return std::nullopt;
}

QJsonObject typed(QLatin1StringView type) {
    return QJsonObject{{QStringLiteral("type"), QString(type)}};
}

QJsonObject initSettings() {
    return QJsonObject{
        {QStringLiteral("preferredLocation"), QStringLiteral("panel")},
        {QStringLiteral("initialPermissionMode"), QStringLiteral("manual")},
        {QStringLiteral("autosave"), false},
        {QStringLiteral("attachOpenFile"), false},
        {QStringLiteral("useCtrlEnterToSend"), false},
        {QStringLiteral("hideOnboarding"), true},
        {QStringLiteral("focusView"), false},
        {QStringLiteral("respectGitIgnore"), true},
        {QStringLiteral("confidentialWorkspace"), false},
        {QStringLiteral("allowDangerouslySkipPermissions"), false},
        {QStringLiteral("archiveInactiveSessions"), 0},
        {QStringLiteral("modelApiReplyUsage"), false},
        {QStringLiteral("schedules"), false},
        {QStringLiteral("estimator.optimize"), QStringLiteral("cost")},
    };
}

QJsonArray modesJson(const QList<AiChatHostMode>& modes) {
    QJsonArray array;
    for (const AiChatHostMode& mode : modes) {
        QJsonObject entry{
            {QStringLiteral("id"), mode.id},
            {QStringLiteral("label"), mode.label},
            {QStringLiteral("isCycled"), mode.cycled},
        };
        if (!mode.detail.isEmpty()) {
            entry.insert(QStringLiteral("detail"), mode.detail);
        }
        array.append(entry);
    }
    return array;
}

QJsonObject selectionJson(const AiChatSelection& selection) {
    QJsonObject object;
    if (selection.provider_id) {
        object.insert(QStringLiteral("providerId"), *selection.provider_id);
    }
    if (selection.model_id) {
        object.insert(QStringLiteral("modelId"), *selection.model_id);
    }
    if (selection.effort) {
        object.insert(QStringLiteral("effort"), *selection.effort);
    }
    if (selection.thinking_on) {
        QJsonObject thinking{{QStringLiteral("isOn"), *selection.thinking_on}};
        if (selection.thinking_budget) {
            thinking.insert(QStringLiteral("budget"), *selection.thinking_budget);
        }
        object.insert(QStringLiteral("thinking"), thinking);
    }
    return object;
}

QJsonObject thinkingChoiceJson(const AiChatThinkingChoice& thinking) {
    if (thinking.kind == AiChatThinkingChoice::Kind::Toggle) {
        return QJsonObject{
            {QStringLiteral("kind"), QStringLiteral("toggle")},
            {QStringLiteral("isOnByDefault"), thinking.is_on_by_default},
        };
    }
    QJsonArray budgets;
    for (const qint64 budget : thinking.budgets) {
        budgets.append(budget);
    }
    return QJsonObject{
        {QStringLiteral("kind"), QStringLiteral("budget")},
        {QStringLiteral("budgets"), budgets},
        {QStringLiteral("canTurnOff"), thinking.can_turn_off},
    };
}

QJsonObject modelChoiceJson(const AiChatModelChoice& model) {
    QJsonObject object{
        {QStringLiteral("providerId"), model.provider_id},
        {QStringLiteral("modelId"), model.model_id},
        {QStringLiteral("label"), model.label},
        {QStringLiteral("isDefault"), model.is_default},
    };
    if (model.context_limit) {
        object.insert(QStringLiteral("contextLimit"), *model.context_limit);
    }
    if (!model.efforts.isEmpty()) {
        object.insert(QStringLiteral("efforts"), QJsonArray::fromStringList(model.efforts));
    }
    if (model.default_effort) {
        object.insert(QStringLiteral("defaultEffort"), *model.default_effort);
    }
    if (model.thinking) {
        object.insert(QStringLiteral("thinking"), thinkingChoiceJson(*model.thinking));
    }
    return object;
}

QJsonObject hostProfileJson(const AiChatHostProfile& profile, const QJsonObject& theme) {
    return QJsonObject{
        {QStringLiteral("id"), QString(kAiWebviewHostProfileId)},
        {QStringLiteral("protocolVersion"), kAiWebviewProtocolVersion},
        {
            QStringLiteral("brand"),
            QJsonObject{
                {QStringLiteral("assistantName"), profile.assistant_name},
                {QStringLiteral("productName"), profile.product_name},
                {QStringLiteral("markSvg"), profile.mark_svg},
            },
        },
        {QStringLiteral("modes"), modesJson(profile.modes)},
        {QStringLiteral("initialModeId"), profile.initial_mode_id},
        {QStringLiteral("hiddenSurfaces"), QJsonArray::fromStringList(profile.hidden_surfaces)},
        {QStringLiteral("theme"), theme},
    };
}

}  // namespace

QStringList aiHandledPageMessageTypes() {
    QStringList types;
    for (const CommandSpec& command : kCommands) {
        types.append(QString(command.type));
    }
    return types;
}

QStringList aiChatEffortLevels() {
    QStringList levels;
    for (const QLatin1StringView level : kEffortLevels) {
        levels.append(QString(level));
    }
    return levels;
}

QStringList aiHostMessageTypes() {
    QStringList types;
    for (const QLatin1StringView type : kHostTypes) {
        types.append(QString(type));
    }
    return types;
}

std::optional<QString> aiForeignBackend(const QJsonValue& value) {
    return foreignBackendInValue(value);
}

std::expected<AiPageCommand, QString> aiDecodePageMessage(const QJsonObject& message) {
    const QString type = message.value(QStringLiteral("type")).toString();
    if (const auto backend = aiForeignBackend(message)) {
        return std::unexpected(
            QStringLiteral(
                "The chat page's '%1' message names the backend '%2'; S.A.K. offers only "
                "the model API.")
                .arg(type, *backend));
    }
    const CommandSpec* command = commandFor(type);
    if (command == nullptr) {
        return std::unexpected(
            QStringLiteral("The chat page sent '%1', which S.A.K.'s chat does not take.")
                .arg(type));
    }
    if (auto checked = checkObject(message, *command->spec, QString()); !checked) {
        return std::unexpected(QStringLiteral("The chat page's '%1' message was refused: %2.")
                                   .arg(type, checked.error()));
    }
    return AiPageCommand{.kind = command->kind, .message = message};
}

std::expected<void, QString> aiCheckHostMessage(const QJsonObject& message) {
    const QString type = message.value(QStringLiteral("type")).toString();
    if (!aiHostMessageTypes().contains(type)) {
        return std::unexpected(
            QStringLiteral("S.A.K.'s chat host does not send the message type '%1'.").arg(type));
    }
    if (const auto foreign = aiForeignBackend(message)) {
        return std::unexpected(
            QStringLiteral("S.A.K. refuses to send the chat page the backend '%1'; it offers only "
                           "the model API.")
                .arg(*foreign));
    }
    if (const ObjectSpec* shape = hostShapeFor(type); shape != nullptr) {
        if (auto checked = checkObject(message, *shape, QString()); !checked) {
            return std::unexpected(
                QStringLiteral("S.A.K. refuses to send the chat page its '%1' message: %2.")
                    .arg(type, checked.error()));
        }
    }
    return {};
}

QJsonObject aiRestoreStateMessage(const QJsonValue& saved_state) {
    QJsonObject message = typed(host_message::kRestoreState);
    message.insert(QStringLiteral("state"),
                   saved_state.isUndefined() ? QJsonValue(QJsonValue::Null) : saved_state);
    return message;
}

QJsonObject aiUiTableMessage(const QString& locale, const std::optional<QJsonObject>& table) {
    QJsonObject message = typed(host_message::kUiTable);
    message.insert(QStringLiteral("locale"), locale);
    if (table && locale != kAiWebviewDefaultLocale) {
        message.insert(QStringLiteral("table"), *table);
    }
    return message;
}

QJsonObject aiInitMessage(const AiChatInitText& text,
                          const AiChatHostProfile& profile,
                          const QJsonObject& theme) {
    QJsonObject message = typed(host_message::kInit);
    message.insert(QStringLiteral("emptyStateHint"), text.empty_state_hint);
    message.insert(QStringLiteral("composerPlaceholder"), text.composer_placeholder);
    message.insert(QStringLiteral("settings"), initSettings());
    message.insert(QStringLiteral("hostProfile"), hostProfileJson(profile, theme));
    return message;
}

QJsonObject aiHostThemeMessage(const QJsonObject& theme) {
    QJsonObject message = typed(host_message::kHostTheme);
    message.insert(QStringLiteral("theme"), theme);
    return message;
}

QJsonObject aiHostModeChangedMessage(const QString& mode_id) {
    QJsonObject message = typed(host_message::kHostModeChanged);
    message.insert(QStringLiteral("modeId"), mode_id);
    return message;
}

QJsonObject aiAgentEventMessage(const AiAgentEvent& event) {
    QJsonObject message = typed(host_message::kAgentEvent);
    message.insert(QStringLiteral("event"), aiAgentEventToJson(event));
    return message;
}

QJsonObject aiTurnAcceptedMessage(const QString& local_id,
                                  const QString& turn_id,
                                  const std::optional<QString>& user_message_id,
                                  const QString& disposition) {
    QJsonObject message = typed(host_message::kTurnAccepted);
    message.insert(QStringLiteral("localId"), local_id);
    message.insert(QStringLiteral("turnId"), turn_id);
    if (user_message_id && !user_message_id->isEmpty()) {
        message.insert(QStringLiteral("userMessageId"), *user_message_id);
    }
    if (!disposition.isEmpty()) {
        message.insert(QStringLiteral("disposition"), disposition);
    }
    return message;
}

QJsonObject aiTypedHostMessage(QLatin1StringView type) {
    return typed(type);
}

QJsonObject aiSendFailedMessage(const QString& local_id, const QString& reason) {
    QJsonObject message = typed(host_message::kSendFailed);
    message.insert(QStringLiteral("localId"), local_id);
    message.insert(QStringLiteral("reason"), reason);
    return message;
}

QJsonObject aiQueuedWithdrawnMessage(const QString& local_id) {
    QJsonObject message = typed(host_message::kQueuedWithdrawn);
    message.insert(QStringLiteral("localId"), local_id);
    return message;
}

QJsonObject aiWithdrawRefusedMessage(const QString& local_id, const QString& reason) {
    QJsonObject message = typed(host_message::kWithdrawRefused);
    message.insert(QStringLiteral("localId"), local_id);
    message.insert(QStringLiteral("reason"), reason);
    return message;
}

QJsonObject aiNoticeMessage(const QString& level, const QString& text) {
    QJsonObject message = typed(host_message::kNotice);
    message.insert(QStringLiteral("level"), level);
    message.insert(QStringLiteral("text"), text);
    return message;
}

QJsonObject aiConversationClearedMessage() {
    return typed(host_message::kConversationCleared);
}

QJsonObject aiFocusInputMessage() {
    return typed(host_message::kFocusInput);
}

QJsonObject aiReportCommandResultMessage(const QString& request_id, bool accepted) {
    QJsonObject message = typed(host_message::kReportCommandResult);
    message.insert(QStringLiteral("requestId"), request_id);
    message.insert(QStringLiteral("accepted"), accepted);
    return message;
}

QJsonObject aiSessionInfoMessage(const QString& model_id, const QString& session_id) {
    QJsonObject message = typed(host_message::kSessionInfo);
    message.insert(QStringLiteral("modelId"), model_id);
    message.insert(QStringLiteral("sessionId"), session_id);
    message.insert(QStringLiteral("canEditSessions"), true);
    return message;
}

QJsonObject aiRestoreDraftMessage(const QString& text) {
    QJsonObject message = typed(host_message::kRestoreDraft);
    message.insert(QStringLiteral("text"), text);
    return message;
}

QJsonObject aiSurfaceStateMessage(const QString& session_id,
                                  qint64 attachment_epoch,
                                  const std::optional<QString>& active_turn_id) {
    QJsonObject message = typed(host_message::kSurfaceState);
    message.insert(QStringLiteral("sessionId"), session_id);
    message.insert(QStringLiteral("attachmentEpoch"), static_cast<double>(attachment_epoch));
    if (active_turn_id) {
        message.insert(QStringLiteral("activeTurnId"), *active_turn_id);
    }
    return message;
}

QJsonObject aiSessionListMessage(const QList<AiChatHistoryRow>& rows,
                                 const QHash<QString, int>& open_question_counts) {
    QJsonArray sessions;
    for (const AiChatHistoryRow& row : rows) {
        const QString status = row.running ? QStringLiteral("running") : QStringLiteral("idle");
        sessions.append(QJsonObject{
            {QStringLiteral("sessionId"), row.session_id},
            {QStringLiteral("title"), row.title},
            {QStringLiteral("isNamed"), row.is_named},
            {QStringLiteral("createdAt"), row.created_at.toUTC().toString(Qt::ISODateWithMs)},
            {QStringLiteral("updatedAt"), row.updated_at.toUTC().toString(Qt::ISODateWithMs)},
            {QStringLiteral("status"), status},
            {QStringLiteral("turnCount"), row.turn_count},
            {QStringLiteral("isFork"), row.is_fork},
        });
    }
    QJsonObject message = typed(host_message::kSessionList);
    message.insert(QStringLiteral("sessions"), sessions);
    message.insert(QStringLiteral("archivedIds"), QJsonArray());  // S.A.K. archives no chat
    QJsonObject counts;
    for (auto it = open_question_counts.constBegin(); it != open_question_counts.constEnd(); ++it) {
        if (it.value() > 0) {
            counts.insert(it.key(), it.value());
        }
    }
    if (!counts.isEmpty()) {
        message.insert(QStringLiteral("openQuestionCounts"), counts);
    }
    return message;
}

QJsonObject aiHistoryLoadedMessage(const QString& session_id,
                                   const QList<AiTranscriptItem>& items,
                                   const QList<AiTodoItem>& todos,
                                   const QString& name) {
    QJsonArray item_array;
    for (const AiTranscriptItem& item : items) {
        item_array.append(aiTranscriptItemToJson(item));
    }
    QJsonArray todo_array;
    for (const AiTodoItem& todo : todos) {
        QJsonObject entry{
            {QStringLiteral("text"), todo.text},
            {QStringLiteral("status"), todo.status},
        };
        if (todo.active_form.has_value()) {
            entry.insert(QStringLiteral("activeForm"), *todo.active_form);
        }
        todo_array.append(entry);
    }
    QJsonObject message = typed(host_message::kHistoryLoaded);
    message.insert(QStringLiteral("sessionId"), session_id);
    message.insert(QStringLiteral("items"), item_array);
    message.insert(QStringLiteral("todos"), todo_array);
    if (!name.isEmpty()) {
        message.insert(QStringLiteral("name"), name);
    }
    return message;
}

QJsonObject aiAuthStateMessage(QLatin1StringView status, const QString& detail) {
    QJsonObject message = typed(host_message::kAuthState);
    message.insert(QStringLiteral("status"), QString(status));
    message.insert(QStringLiteral("backend"), QString(kAiWebviewBackendModelApi));
    if (!detail.isEmpty()) {
        message.insert(QStringLiteral("detail"), detail);
    }
    return message;
}

QJsonObject aiSelectionCatalogMessage(const AiChatSelectionCatalog& catalog) {
    QJsonArray providers;
    for (const AiChatProviderChoice& provider : catalog.providers) {
        QJsonObject entry{
            {QStringLiteral("id"), provider.id},
            {QStringLiteral("label"), provider.label},
        };
        if (provider.is_local) {
            entry.insert(QStringLiteral("isLocal"), true);
        }
        providers.append(entry);
    }
    QJsonArray models;
    for (const AiChatModelChoice& model : catalog.models) {
        models.append(modelChoiceJson(model));
    }
    QJsonObject message = typed(host_message::kSelectionCatalog);
    message.insert(QStringLiteral("providers"), providers);
    message.insert(QStringLiteral("models"), models);
    message.insert(QStringLiteral("selection"), selectionJson(catalog.selection));
    return message;
}

AiChatSelection aiSelectionFromJson(const QJsonObject& selection) {
    AiChatSelection out;
    const auto text = [&selection](const char* key) -> std::optional<QString> {
        const QJsonValue value = selection.value(QLatin1String(key));
        return value.isString() ? std::optional(value.toString()) : std::nullopt;
    };
    out.provider_id = text("providerId");
    out.model_id = text("modelId");
    out.effort = text("effort");
    const QJsonValue thinking = selection.value(QStringLiteral("thinking"));
    if (thinking.isObject()) {
        out.thinking_on = thinking.toObject().value(QStringLiteral("isOn")).toBool();
        const QJsonValue budget = thinking.toObject().value(QStringLiteral("budget"));
        if (budget.isDouble()) {
            out.thinking_budget = budget.toInteger();
        }
    }
    return out;
}

}  // namespace sak::ai
