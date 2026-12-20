#include "ui/builtinmanager.h"

#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "ui/browserview.h"

#include <QJsonObject>
#include <QPointer>

namespace okapi {

namespace {

constexpr auto kOpenTool = "builtin__browser_open";
constexpr auto kClickTool = "builtin__browser_click";
constexpr auto kEnterDataTool = "builtin__browser_enter_data";
constexpr auto kDownloadTool = "builtin__browser_download";

QJsonObject stringProperty(const QString &description) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"), description},
    };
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

} // namespace

BuiltinManager::BuiltinManager(BuiltinSettings *settings, QObject *parent)
    : QObject(parent), m_settings(settings), m_browserView(new BrowserView(settings)) {
    connect(m_settings, &BuiltinSettings::changed, this, &BuiltinManager::toolsChanged);
    connect(m_browserView, &BrowserView::automationRequested, this,
            &BuiltinManager::automationRequested);
}

BuiltinManager::~BuiltinManager() {
    m_destroyed = true;
    if (m_browserView && !m_browserView->parentWidget())
        delete m_browserView;
}

bool BuiltinManager::handlesToolCall(const QString &name) {
    return name.startsWith(QStringLiteral("builtin__"));
}

QJsonArray BuiltinManager::availableTools() const {
    QJsonArray tools;
    if (!m_settings->assistantEnabled())
        return tools;
    if (m_settings->openUrlsEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kOpenTool),
            tr("Open an HTTP(S) URL in the shared Okapi browser and return a bounded Markdown "
               "snapshot with page text, links, form controls, and CSS selectors."),
            QJsonObject{
                {QStringLiteral("url"), stringProperty(tr("The absolute HTTP(S) URL to open."))},
            },
            QJsonArray{QStringLiteral("url")}));
    }
    if (m_settings->clickingEnabled()) {
        tools.append(toolSchema(QString::fromLatin1(kClickTool),
                                tr("Click a link, button, or other element on the current browser "
                                   "page using a CSS selector from a page snapshot."),
                                QJsonObject{
                                    {
                                        QStringLiteral("selector"),
                                        stringProperty(tr("CSS selector of the element to click.")),
                                    },
                                },
                                QJsonArray{QStringLiteral("selector")}));
    }
    if (m_settings->formsEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kEnterDataTool),
            tr("Enter data into an input, textarea, select, checkbox, radio button, or "
               "editable element on the current browser page."),
            QJsonObject{
                {
                    QStringLiteral("selector"),
                    stringProperty(tr("CSS selector of the form control.")),
                },
                {
                    QStringLiteral("value"),
                    stringProperty(tr("Text or option value to enter. For checkboxes and "
                                      "radio buttons, use true or false.")),
                },
            },
            QJsonArray{QStringLiteral("selector"), QStringLiteral("value")}));
    }
    if (m_settings->downloadsEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kDownloadTool),
            tr("Download an HTTP(S) file with the shared browser profile into the configured "
               "download folder."),
            QJsonObject{
                {QStringLiteral("url"), stringProperty(tr("Absolute HTTP(S) URL of the file."))},
                {
                    QStringLiteral("filename"),
                    stringProperty(tr("Optional file name without directory components.")),
                },
            },
            QJsonArray{QStringLiteral("url")}));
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
    return false;
}

bool BuiltinManager::executeToolCall(ChatSession *session, const ToolCall &call) {
    if (!handlesToolCall(call.name))
        return false;
    const bool known =
        call.name == QLatin1String(kOpenTool) || call.name == QLatin1String(kClickTool) ||
        call.name == QLatin1String(kEnterDataTool) || call.name == QLatin1String(kDownloadTool);
    if (!known) {
        appendResult(session, call, tr("Unknown built-in tool \"%1\".").arg(call.name), true);
        return true;
    }
    if (!capabilityEnabled(call.name)) {
        appendResult(session, call,
                     tr("Built-in tool \"%1\" is disabled by the user.").arg(call.name), true);
        return true;
    }

    m_pendingOperations.enqueue(PendingOperation{.session = session, .call = call});
    runNextOperation();
    return true;
}

void BuiltinManager::runNextOperation() {
    if (m_destroyed || m_operationRunning)
        return;
    while (!m_pendingOperations.isEmpty()) {
        const PendingOperation pending = m_pendingOperations.dequeue();
        if (!pending.session)
            continue;
        m_operationRunning = true;
        QPointer<BuiltinManager> guardedManager(this);
        auto callback = [guardedManager, pending](const BrowserResult &result) {
            if (!guardedManager || guardedManager->m_destroyed)
                return;
            guardedManager->m_operationRunning = false;
            guardedManager->appendResult(pending.session.data(), pending.call,
                                         result.success ? result.text : result.error,
                                         !result.success);
            guardedManager->runNextOperation();
        };
        const ToolCall &call = pending.call;
        if (call.name == QLatin1String(kOpenTool)) {
            m_browserView->openUrl(QUrl(call.arguments.value(QStringLiteral("url")).toString()),
                                   std::move(callback));
        } else if (call.name == QLatin1String(kClickTool)) {
            m_browserView->click(call.arguments.value(QStringLiteral("selector")).toString(),
                                 std::move(callback));
        } else if (call.name == QLatin1String(kEnterDataTool)) {
            m_browserView->enterData(call.arguments.value(QStringLiteral("selector")).toString(),
                                     call.arguments.value(QStringLiteral("value")).toString(),
                                     std::move(callback));
        } else if (call.name == QLatin1String(kDownloadTool)) {
            m_browserView->download(QUrl(call.arguments.value(QStringLiteral("url")).toString()),
                                    call.arguments.value(QStringLiteral("filename")).toString(),
                                    std::move(callback));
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
    emit toolResultReady(call.name, text, isError);
}

} // namespace okapi
