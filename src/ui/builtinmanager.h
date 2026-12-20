#pragma once

#include "core/message.h"

#include <QJsonArray>
#include <QObject>
#include <QPointer>
#include <QQueue>

namespace okapi {

class BrowserView;
class BuiltinSettings;
class ChatSession;

class BuiltinManager : public QObject {
    Q_OBJECT

public:
    explicit BuiltinManager(BuiltinSettings *settings, QObject *parent = nullptr);
    ~BuiltinManager() override;

    [[nodiscard]] BrowserView *browserView() const { return m_browserView; }
    [[nodiscard]] QJsonArray availableTools() const;
    [[nodiscard]] static bool handlesToolCall(const QString &name);
    bool executeToolCall(ChatSession *session, const ToolCall &call);

signals:
    void toolsChanged();
    void automationRequested();
    void toolResultReady(const QString &toolName, const QString &resultText, bool isError);

private:
    struct PendingOperation {
        QPointer<ChatSession> session;
        ToolCall call;
    };

    void appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                      bool isError);
    [[nodiscard]] bool capabilityEnabled(const QString &toolName) const;
    void runNextOperation();

    BuiltinSettings *m_settings;
    BrowserView *m_browserView;
    QQueue<PendingOperation> m_pendingOperations;
    bool m_operationRunning = false;
    bool m_destroyed = false;
};

} // namespace okapi
