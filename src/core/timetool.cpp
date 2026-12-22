#include "core/timetool.h"

#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "core/message.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>

namespace okapi {

namespace {
constexpr auto kTimeTool = "builtin__time";
}

TimeToolProvider::TimeToolProvider(BuiltinSettings *settings, QObject *parent)
    : BuiltinToolProvider(parent), m_settings(settings) {}

bool TimeToolProvider::handlesToolCall(const QString &name) {
    return name == QLatin1String(kTimeTool);
}

QJsonArray TimeToolProvider::availableTools() const {
    if (!m_settings->timeEnabled())
        return {};
    const QJsonObject parameters{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), QJsonObject{}},
        {QStringLiteral("required"), QJsonArray{}},
        {QStringLiteral("additionalProperties"), false},
    };
    const QJsonObject function{
        {QStringLiteral("name"), QString::fromLatin1(kTimeTool)},
        {
            QStringLiteral("description"),
            tr("Get the current local time as ISO 8601 with its UTC offset and the system "
               "timezone."),
        },
        {QStringLiteral("parameters"), parameters},
    };
    return QJsonArray{
        QJsonObject{
            {QStringLiteral("type"), QStringLiteral("function")},
            {QStringLiteral("function"), function},
        },
    };
}

bool TimeToolProvider::executeToolCall(ChatSession *session, const ToolCall &call) {
    if (!handlesToolCall(call.name) || !session)
        return false;
    if (!m_settings->timeEnabled()) {
        appendResult(session, call,
                     tr("Built-in tool \"%1\" is disabled by the user.").arg(call.name), true);
        return true;
    }
    const QDateTime now = QDateTime::currentDateTime();
    const QJsonObject result{
        {QStringLiteral("localTime"), now.toString(Qt::ISODateWithMs)},
        {QStringLiteral("timezone"), QString::fromUtf8(QTimeZone::systemTimeZoneId())},
    };
    appendResult(session, call,
                 QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)), false);
    return true;
}

void TimeToolProvider::appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                                    bool isError) {
    Message message;
    message.role = Role::Tool;
    message.toolCallId = call.id;
    message.toolName = call.name;
    message.content = text;
    session->appendMessage(message);
    emit toolResultReady(session->id(), call.name, text, isError);
}

} // namespace okapi
