#include "ui/builtinmanager.h"

#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "ui/browserview.h"

#include <QJsonObject>
#include <QStackedWidget>

namespace okapi {

namespace {

constexpr auto kOpenTool = "builtin__browser_open";
constexpr auto kClickTool = "builtin__browser_click";
constexpr auto kEnterDataTool = "builtin__browser_enter_data";
constexpr auto kDownloadTool = "builtin__browser_download";
constexpr auto kNewTabTool = "builtin__browser_new_tab";
constexpr auto kCloseTabTool = "builtin__browser_close_tab";
constexpr auto kSelectTabTool = "builtin__browser_select_tab";
constexpr auto kListTabsTool = "builtin__browser_list_tabs";
constexpr auto kShowTool = "builtin__browser_show";

QJsonObject stringProperty(const QString &description) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"), description},
    };
}

QJsonObject tabIdProperty() {
    return stringProperty(QObject::tr("Optional stable tab ID returned by open, new_tab, or "
                                      "list_tabs. The active tab is used when omitted."));
}

QJsonObject toolSchema(const QString &name, const QString &description,
                       const QJsonObject &properties, const QJsonArray &required) {
    const QJsonObject parameters{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), properties},
        {QStringLiteral("required"), required},
        {QStringLiteral("additionalProperties"), false},
    };
    const QJsonObject function{
        {QStringLiteral("name"), name},
        {QStringLiteral("description"), description},
        {QStringLiteral("parameters"), parameters},
    };
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("function")},
        {QStringLiteral("function"), function},
    };
}

bool isTabManagementTool(const QString &name) {
    return name == QLatin1String(kNewTabTool) || name == QLatin1String(kCloseTabTool) ||
           name == QLatin1String(kSelectTabTool) || name == QLatin1String(kListTabsTool);
}

bool isKnownTool(const QString &name) {
    return name == QLatin1String(kOpenTool) || name == QLatin1String(kClickTool) ||
           name == QLatin1String(kEnterDataTool) || name == QLatin1String(kDownloadTool) ||
           isTabManagementTool(name) || name == QLatin1String(kShowTool);
}

} // namespace

BuiltinManager::BuiltinManager(BuiltinSettings *settings, QObject *parent)
    : BuiltinToolProvider(parent), m_settings(settings), m_timeToolProvider(settings),
      m_fileToolProvider(settings), m_followUpToolProvider(settings),
      m_browserStack(new QStackedWidget()) {
    m_browserStack->setObjectName(QStringLiteral("browserSessionStack"));
    connect(m_settings, &BuiltinSettings::changed, this, &BuiltinManager::toolsChanged);
    connect(&m_timeToolProvider, &BuiltinToolProvider::toolResultReady, this,
            &BuiltinToolProvider::toolResultReady);
    connect(&m_fileToolProvider, &BuiltinToolProvider::toolResultReady, this,
            &BuiltinToolProvider::toolResultReady);
    connect(&m_followUpToolProvider, &BuiltinToolProvider::toolResultReady, this,
            &BuiltinToolProvider::toolResultReady);
    connect(&m_followUpToolProvider, &FollowUpToolProvider::followUpRequested, this,
            &BuiltinManager::followUpRequested);
}

BuiltinManager::~BuiltinManager() {
    m_destroyed = true;
    qDeleteAll(m_sessions);
    m_sessions.clear();
    if (m_browserStack && !m_browserStack->parentWidget())
        delete m_browserStack;
}

BuiltinManager::SessionState *BuiltinManager::findState(const QUuid &sessionId) const {
    const auto it = m_sessions.constFind(sessionId);
    return it == m_sessions.constEnd() ? nullptr : it.value();
}

BuiltinManager::SessionState *BuiltinManager::ensureSession(ChatSession *session) {
    if (!session)
        return nullptr;
    const QUuid id = session->id();
    if (auto *state = findState(id))
        return state;

    auto *state = new SessionState();
    state->view = new BrowserView(m_settings, nullptr, m_headless);
    m_sessions.insert(id, state);
    m_browserStack->addWidget(state->view);
    connect(state->view, &BrowserView::showRequested, this,
            [this, id] { emit showBrowserRequested(id); });
    connect(state->view, &BrowserView::closeRequested, this,
            [this, id] { emit closeBrowserRequested(id); });
    connect(state->view, &BrowserView::statusMessage, this, &BuiltinManager::statusMessage);
    connect(session, &QObject::destroyed, this, [this, id] { removeSession(id); });
    return state;
}

void BuiltinManager::removeSession(const QUuid &sessionId) {
    const auto it = m_sessions.find(sessionId);
    if (it == m_sessions.end())
        return;
    SessionState *state = it.value();
    m_sessions.erase(it);
    if (m_currentSessionId == sessionId)
        m_currentSessionId = QUuid();
    m_browserStack->removeWidget(state->view);
    delete state->view;
    delete state;
}

BrowserView *BuiltinManager::browserView(ChatSession *session) {
    auto *state = ensureSession(session);
    return state ? state->view : nullptr;
}

void BuiltinManager::setCurrentSession(ChatSession *session, bool create) {
    m_currentSessionId = session ? session->id() : QUuid();
    SessionState *state = create ? ensureSession(session) : findState(m_currentSessionId);
    if (state)
        m_browserStack->setCurrentWidget(state->view);
}

bool BuiltinManager::handlesToolCall(const QString &name) {
    return name.startsWith(QStringLiteral("builtin__"));
}

QJsonArray BuiltinManager::availableTools() const {
    QJsonArray tools = m_timeToolProvider.availableTools();
    const QJsonArray fileTools = m_fileToolProvider.availableTools();
    for (const auto &tool : fileTools)
        tools.append(tool);
    if (!m_headless) {
        const QJsonArray followUpTools = m_followUpToolProvider.availableTools();
        for (const auto &tool : followUpTools)
            tools.append(tool);
    }
    if (!m_settings->assistantEnabled())
        return tools;
    if (m_settings->openUrlsEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kOpenTool),
            tr("Open an HTTP(S) URL in this chat's browser without showing the browser panel. "
               "Uses the active tab or tab_id and returns a bounded Markdown snapshot with text, "
               "links, form controls, CSS selectors, and the stable tab ID."),
            QJsonObject{
                {QStringLiteral("url"), stringProperty(tr("The absolute HTTP(S) URL to open."))},
                {QStringLiteral("tab_id"), tabIdProperty()},
            },
            QJsonArray{QStringLiteral("url")}));
    }
    if (m_settings->clickingEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kClickTool),
            tr("Click a link, button, or other element without showing the browser panel."),
            QJsonObject{
                {
                    QStringLiteral("selector"),
                    stringProperty(tr("CSS selector of the element to click.")),
                },
                {QStringLiteral("tab_id"), tabIdProperty()},
            },
            QJsonArray{QStringLiteral("selector")}));
    }
    if (m_settings->formsEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kEnterDataTool),
            tr("Enter data into a form control or editable element without showing the browser "
               "panel."),
            QJsonObject{
                {
                    QStringLiteral("selector"),
                    stringProperty(tr("CSS selector of the form control.")),
                },
                {
                    QStringLiteral("value"),
                    stringProperty(tr("Text or option value to enter. For checkboxes and radio "
                                      "buttons, use true or false.")),
                },
                {QStringLiteral("tab_id"), tabIdProperty()},
            },
            QJsonArray{QStringLiteral("selector"), QStringLiteral("value")}));
    }
    if (m_settings->downloadsEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kDownloadTool),
            tr("Download an HTTP(S) file with this chat's browser profile into the configured "
               "download folder without showing the browser panel."),
            QJsonObject{
                {QStringLiteral("url"), stringProperty(tr("Absolute HTTP(S) URL of the file."))},
                {
                    QStringLiteral("filename"),
                    stringProperty(tr("Optional file name without directory components.")),
                },
                {QStringLiteral("tab_id"), tabIdProperty()},
            },
            QJsonArray{QStringLiteral("url")}));
    }
    if (m_settings->tabManagementEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kNewTabTool),
            tr("Create a tab in this chat's browser without showing the browser panel. With a "
               "URL, returns a page snapshot; without one, returns the tab list."),
            QJsonObject{
                {QStringLiteral("url"), stringProperty(tr("Optional absolute HTTP(S) URL."))},
            },
            QJsonArray{}));
        tools.append(toolSchema(
            QString::fromLatin1(kCloseTabTool),
            tr("Close a tab in this chat's browser without showing the panel and return the "
               "remaining tab list."),
            QJsonObject{
                {QStringLiteral("tab_id"), tabIdProperty()},
            },
            QJsonArray{}));
        tools.append(toolSchema(
            QString::fromLatin1(kSelectTabTool),
            tr("Select a tab in this chat's browser without showing the panel and return its "
               "page snapshot."),
            QJsonObject{
                {
                    QStringLiteral("tab_id"),
                    stringProperty(tr("Stable tab ID returned by new_tab or list_tabs.")),
                },
            },
            QJsonArray{QStringLiteral("tab_id")}));
        tools.append(toolSchema(
            QString::fromLatin1(kListTabsTool),
            tr("List this chat's browser tabs as JSON, including stable IDs, titles, URLs, and "
               "the active tab, without showing the panel."),
            QJsonObject{}, QJsonArray{}));
    }
    if (!m_headless && m_settings->showBrowserEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kShowTool),
            tr("Show this chat's browser panel so the user can interact with it, for example to "
               "enter credentials. Other browser tools do not show the panel."),
            QJsonObject{
                {QStringLiteral("tab_id"), tabIdProperty()},
            },
            QJsonArray{}));
    }
    return tools;
}

bool BuiltinManager::capabilityEnabled(const QString &toolName) const {
    if (!m_settings->assistantEnabled())
        return false;
    if (toolName == QLatin1String(kOpenTool))
        return m_settings->openUrlsEnabled();
    if (toolName == QLatin1String(kClickTool))
        return m_settings->clickingEnabled();
    if (toolName == QLatin1String(kEnterDataTool))
        return m_settings->formsEnabled();
    if (toolName == QLatin1String(kDownloadTool))
        return m_settings->downloadsEnabled();
    if (isTabManagementTool(toolName))
        return m_settings->tabManagementEnabled();
    if (toolName == QLatin1String(kShowTool))
        return !m_headless && m_settings->showBrowserEnabled();
    return false;
}

bool BuiltinManager::executeToolCall(ChatSession *session, const ToolCall &call) {
    if (!handlesToolCall(call.name))
        return false;
    if (TimeToolProvider::handlesToolCall(call.name))
        return m_timeToolProvider.executeToolCall(session, call);
    if (FileToolProvider::handlesToolCall(call.name))
        return m_fileToolProvider.executeToolCall(session, call);
    if (!session)
        return false;
    if (FollowUpToolProvider::handlesToolCall(call.name)) {
        if (m_headless) {
            appendResult(session, call, tr("Follow-up suggestions are only available in GUI mode."),
                         true);
            return true;
        }
        return m_followUpToolProvider.executeToolCall(session, call);
    }
    if (!isKnownTool(call.name)) {
        appendResult(session, call, tr("Unknown built-in tool \"%1\".").arg(call.name), true);
        return true;
    }
    if (m_headless && call.name == QLatin1String(kShowTool)) {
        appendResult(session, call, tr("Showing the browser panel is only available in GUI mode."),
                     true);
        return true;
    }
    if (!capabilityEnabled(call.name)) {
        appendResult(session, call,
                     tr("Built-in tool \"%1\" is disabled by the user.").arg(call.name), true);
        return true;
    }

    auto *state = ensureSession(session);
    state->pendingOperations.enqueue(PendingOperation{.session = session, .call = call});
    runNextOperation(session->id());
    return true;
}

void BuiltinManager::runNextOperation(const QUuid &sessionId) {
    SessionState *state = findState(sessionId);
    if (m_destroyed || !state || state->operationRunning)
        return;
    while (!state->pendingOperations.isEmpty()) {
        const PendingOperation pending = state->pendingOperations.dequeue();
        if (!pending.session)
            continue;
        state->operationRunning = true;
        QPointer<BuiltinManager> guardedManager(this);
        auto callback = [guardedManager, sessionId, pending](const BrowserResult &result) {
            if (!guardedManager || guardedManager->m_destroyed)
                return;
            auto *current = guardedManager->findState(sessionId);
            if (!current)
                return;
            current->operationRunning = false;
            guardedManager->appendResult(pending.session.data(), pending.call,
                                         result.success ? result.text : result.error,
                                         !result.success);
            guardedManager->runNextOperation(sessionId);
        };
        const ToolCall &call = pending.call;
        const QString tabId = call.arguments.value(QStringLiteral("tab_id")).toString();
        if (call.name == QLatin1String(kOpenTool)) {
            state->view->openUrl(QUrl(call.arguments.value(QStringLiteral("url")).toString()),
                                 std::move(callback), tabId);
        } else if (call.name == QLatin1String(kClickTool)) {
            state->view->click(call.arguments.value(QStringLiteral("selector")).toString(),
                               std::move(callback), tabId);
        } else if (call.name == QLatin1String(kEnterDataTool)) {
            state->view->enterData(call.arguments.value(QStringLiteral("selector")).toString(),
                                   call.arguments.value(QStringLiteral("value")).toString(),
                                   std::move(callback), tabId);
        } else if (call.name == QLatin1String(kDownloadTool)) {
            state->view->download(QUrl(call.arguments.value(QStringLiteral("url")).toString()),
                                  call.arguments.value(QStringLiteral("filename")).toString(),
                                  std::move(callback), tabId);
        } else if (call.name == QLatin1String(kNewTabTool)) {
            state->view->newTab(QUrl(call.arguments.value(QStringLiteral("url")).toString()),
                                std::move(callback));
        } else if (call.name == QLatin1String(kCloseTabTool)) {
            state->view->closeTab(tabId, callback);
        } else if (call.name == QLatin1String(kSelectTabTool)) {
            state->view->selectTab(tabId, std::move(callback));
        } else if (call.name == QLatin1String(kListTabsTool)) {
            state->view->listTabs(callback);
        } else if (call.name == QLatin1String(kShowTool)) {
            state->view->showBrowser(tabId, callback);
        }
        return;
    }
}

void BuiltinManager::appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                                  bool isError) {
    if (!session)
        return;
    Message message;
    message.role = Role::Tool;
    message.toolCallId = call.id;
    message.toolName = call.name;
    message.content = text;
    session->appendMessage(message);
    emit toolResultReady(session->id(), call.name, text, isError);
}

} // namespace okapi
