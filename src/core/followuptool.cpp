#include "core/followuptool.h"

#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "core/message.h"

#include <QJsonObject>
#include <QRegularExpression>

namespace okapi {

namespace {

constexpr auto kFollowUpTool = "builtin__follow_up";
constexpr int kMaxOptionWords = 100;

int wordCount(const QString &text) {
    static const QRegularExpression whitespace(QStringLiteral("\\s+"));
    return static_cast<int>(text.split(whitespace, Qt::SkipEmptyParts).size());
}

QString validateOption(const QJsonValue &value, FollowUpOption *option) {
    if (!value.isObject())
        return QObject::tr("Each option must be an object.");
    const QJsonObject object = value.toObject();
    for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
        if (it.key() != QLatin1String("heading") && it.key() != QLatin1String("text"))
            return QObject::tr("Unknown option argument \"%1\".").arg(it.key());
    }
    const QJsonValue headingValue = object.value(QStringLiteral("heading"));
    const QJsonValue textValue = object.value(QStringLiteral("text"));
    if (!headingValue.isUndefined() && !headingValue.isString())
        return QObject::tr("Each option heading must be a string.");
    if (!textValue.isString())
        return QObject::tr("Each option needs a string text.");
    option->heading = headingValue.toString().trimmed();
    option->text = textValue.toString().trimmed();
    if (option->text.isEmpty())
        return QObject::tr("Option text must not be empty.");
    if (wordCount(option->heading + QLatin1Char(' ') + option->text) > kMaxOptionWords)
        return QObject::tr("Each option, including its heading, must contain at most 100 words.");
    return {};
}

QString validateOptions(const QJsonValue &value, bool hasQuestion,
                        QVector<FollowUpOption> *validatedOptions) {
    if (!value.isArray())
        return QObject::tr("The options argument must be an array.");
    const QJsonArray options = value.toArray();
    const qsizetype count = options.size();
    const bool validCount = hasQuestion ? count >= 2 && count <= 4 : count >= 1 && count <= 3;
    if (!validCount) {
        return hasQuestion ? QObject::tr("Provide 2 to 4 answer options with a question.")
                           : QObject::tr("Provide 1 to 3 suggestions when no question is set.");
    }
    for (const auto &optionValue : options) {
        FollowUpOption option;
        const QString error = validateOption(optionValue, &option);
        if (!error.isEmpty())
            return error;
        validatedOptions->append(option);
    }
    return {};
}

QString validateRequest(const QJsonObject &arguments, FollowUpRequest *request) {
    for (auto it = arguments.constBegin(); it != arguments.constEnd(); ++it) {
        if (it.key() != QLatin1String("question") && it.key() != QLatin1String("options"))
            return QObject::tr("Unknown argument \"%1\".").arg(it.key());
    }
    const QJsonValue question = arguments.value(QStringLiteral("question"));
    if (!question.isUndefined() && !question.isString())
        return QObject::tr("The question must be a string.");
    request->question = question.toString().trimmed();
    return validateOptions(arguments.value(QStringLiteral("options")), !request->question.isEmpty(),
                           &request->options);
}

} // namespace

FollowUpToolProvider::FollowUpToolProvider(BuiltinSettings *settings, QObject *parent)
    : BuiltinToolProvider(parent), m_settings(settings) {}

bool FollowUpToolProvider::handlesToolCall(const QString &name) {
    return name == QLatin1String(kFollowUpTool);
}

QJsonArray FollowUpToolProvider::availableTools() const {
    if (!m_settings->followUpEnabled())
        return {};
    const QJsonObject heading{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"), tr("Optional short heading displayed above the option.")},
    };
    const QJsonObject text{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"),
         tr("The message sent as a normal user message when the user selects this option.")},
    };
    const QJsonObject option{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"),
         QJsonObject{
             {QStringLiteral("heading"), heading},
             {QStringLiteral("text"), text},
         }},
        {QStringLiteral("required"), QJsonArray{QStringLiteral("text")}},
        {QStringLiteral("additionalProperties"), false},
    };
    const QJsonObject parameters{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"),
         QJsonObject{
             {QStringLiteral("question"),
              QJsonObject{
                  {QStringLiteral("type"), QStringLiteral("string")},
                  {QStringLiteral("description"),
                   tr("Optional follow-up question. When set, provide 2 to 4 answer options.")},
              }},
             {QStringLiteral("options"),
              QJsonObject{
                  {QStringLiteral("type"), QStringLiteral("array")},
                  {QStringLiteral("description"),
                   tr("Use 1 to 3 suggestions without a question, or 2 to 4 answers with a "
                      "question. Each option, including its heading, must contain at most 100 "
                      "words.")},
                  {QStringLiteral("minItems"), 1},
                  {QStringLiteral("maxItems"), 4},
                  {QStringLiteral("items"), option},
              }},
         }},
        {QStringLiteral("required"), QJsonArray{QStringLiteral("options")}},
        {QStringLiteral("additionalProperties"), false},
    };
    const QJsonObject function{
        {QStringLiteral("name"), QString::fromLatin1(kFollowUpTool)},
        {QStringLiteral("description"),
         tr("Ask a follow-up question or offer optional next steps as native buttons above the "
            "chat input. The user can select an option or type any reply instead. The current "
            "turn waits for that reply; do not call this tool again in the same turn.")},
        {QStringLiteral("parameters"), parameters},
    };
    return QJsonArray{
        QJsonObject{
            {QStringLiteral("type"), QStringLiteral("function")},
            {QStringLiteral("function"), function},
        },
    };
}

bool FollowUpToolProvider::executeToolCall(ChatSession *session, const ToolCall &call) {
    if (!handlesToolCall(call.name) || !session)
        return false;
    if (!m_settings->followUpEnabled()) {
        appendResult(session, call,
                     tr("Built-in tool \"%1\" is disabled by the user.").arg(call.name), true);
        return true;
    }

    FollowUpRequest request;
    const QString validationError = validateRequest(call.arguments, &request);
    if (!validationError.isEmpty()) {
        appendResult(session, call, validationError, true);
        return true;
    }

    emit followUpRequested(session->id(), request);
    appendResult(session, call,
                 tr("Follow-up request accepted. Wait for the user's next message; do not "
                    "continue automatically."),
                 false);
    return true;
}

void FollowUpToolProvider::appendResult(ChatSession *session, const ToolCall &call,
                                        const QString &text, bool isError) {
    Message message;
    message.role = Role::Tool;
    message.toolCallId = call.id;
    message.toolName = call.name;
    message.content = text;
    session->appendMessage(message);
    emit toolResultReady(session->id(), call.name, text, isError);
}

} // namespace okapi
