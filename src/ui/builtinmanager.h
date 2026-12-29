#pragma once

#include "core/builtinprovider.h"
#include "core/filetool.h"
#include "core/followuptool.h"
#include "core/mathtool.h"
#include "core/message.h"
#include "core/searchtool.h"
#include "core/timetool.h"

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

class BuiltinManager : public BuiltinToolProvider {
    Q_OBJECT

public:
    explicit BuiltinManager(BuiltinSettings *settings, QObject *parent = nullptr);
    ~BuiltinManager() override;

    [[nodiscard]] QStackedWidget *browserStack() const { return m_browserStack; }
    [[nodiscard]] BrowserView *browserView(ChatSession *session);
    void setCurrentSession(ChatSession *session, bool create = false);
    void setHeadless(bool headless) { m_headless = headless; }
    [[nodiscard]] QJsonArray availableTools() const override;
    [[nodiscard]] static bool handlesToolCall(const QString &name);
    bool executeToolCall(ChatSession *session, const ToolCall &call) override;

signals:
    void toolsChanged();
    void followUpRequested(const QUuid &sessionId, const okapi::FollowUpRequest &request);
    void showBrowserRequested(const QUuid &sessionId);
    void closeBrowserRequested(const QUuid &sessionId);
    void statusMessage(const QString &message);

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
    TimeToolProvider m_timeToolProvider;
    MathToolProvider m_mathToolProvider;
    FileToolProvider m_fileToolProvider;
    SearchToolProvider m_searchToolProvider;
    FollowUpToolProvider m_followUpToolProvider;
    QStackedWidget *m_browserStack;
    QHash<QUuid, SessionState *> m_sessions;
    QUuid m_currentSessionId;
    bool m_headless = false;
    bool m_destroyed = false;
};

} // namespace okapi
