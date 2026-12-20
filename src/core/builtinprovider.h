#pragma once

#include <QJsonArray>
#include <QObject>
#include <QString>
#include <QUuid>

namespace okapi {

class ChatSession;
struct ToolCall;

class BuiltinToolProvider : public QObject {
    Q_OBJECT

public:
    explicit BuiltinToolProvider(QObject *parent = nullptr) : QObject(parent) {}
    ~BuiltinToolProvider() override = default;

    [[nodiscard]] virtual QJsonArray availableTools() const = 0;
    virtual bool executeToolCall(ChatSession *session, const ToolCall &call) = 0;

signals:
    void toolResultReady(const QUuid &sessionId, const QString &toolName, const QString &resultText,
                         bool isError);
};

} // namespace okapi
