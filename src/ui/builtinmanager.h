#pragma once

#include "core/message.h"

#include <QHash>
#include <QJsonArray>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QUuid>

class QStackedWidget;

namespace okapi {

class BrowserView;
class BuiltinSettings;
class ChatSession;

class BuiltinManager : public QObject {
    Q_OBJECT

public:
    explicit BuiltinManager(BuiltinSettings *settings, QObject *parent = nullptr);
    ~BuiltinManager() override;

    [[nodiscard]] QStackedWidget *browserStack() const { return m_browserStack; }
    [[nodiscard]] BrowserView *browserView(ChatSession *session);
    void setCurrentSession(ChatSession *session, bool create = false);
    [[nodiscard]] QJsonArray availableTools() const;
    [[nodiscard]] static bool handlesToolCall(const QString &name);
    bool executeToolCall(ChatSession *session, const ToolCall &call);

signals:
    void toolsChanged();
    void showBrowserRequested(const QUuid &sessionId);
    void closeBrowserRequested(const QUuid &sessionId);
    void statusMessage(const QString &message);
    void toolResultReady(const QUuid &sessionId, const QString &toolName, const QString &resultText,
                         bool isError);

private:
    struct PendingOperation {
        QPointer<ChatSession> session;
        ToolCall call;
    };

    struct SessionState {
        BrowserView *view = nullptr;
        QQueue<PendingOperation> pendingOperations;
        bool operationRunning = false;
    };

    SessionState *ensureSession(ChatSession *session);
    [[nodiscard]] SessionState *findState(const QUuid &sessionId) const;
    void removeSession(const QUuid &sessionId);
    void runNextOperation(const QUuid &sessionId);
    void appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                      bool isError);
    [[nodiscard]] bool capabilityEnabled(const QString &toolName) const;

    BuiltinSettings *m_settings;
    QStackedWidget *m_browserStack;
    QHash<QUuid, SessionState *> m_sessions;
    QUuid m_currentSessionId;
    bool m_destroyed = false;
};

} // namespace okapi
