#include "core/chatsession.h"

#include "ui/webchatview.h"

#include <QClipboard>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QGuiApplication>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocale>
#include <QMenu>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QUrl>

#include <QVBoxLayout>
#include <QWebChannel>
#include <QWebEnginePage>
#include <QWebEngineSettings>
#include <algorithm>

namespace okapi {

namespace {

QString jsString(const QString &s) {
    QJsonArray arr;
    arr.append(s);
    QString json = QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    return json.mid(1, json.size() - 2); // strip the array brackets -> bare JSON string
}

QString webTranslationsToJs() {
    const QJsonObject translations{
        {QStringLiteral("copyCode"), WebChatView::tr("Copy code")},
        {QStringLiteral("copyMessage"), WebChatView::tr("Copy message")},
        {QStringLiteral("copied"), WebChatView::tr("Copied")},
        {QStringLiteral("editMessage"), WebChatView::tr("Edit message")},
        {QStringLiteral("moveToBottom"), WebChatView::tr("Move to Bottom")},
        {QStringLiteral("thinking"), WebChatView::tr("Thinking")},
        {QStringLiteral("parameters"), WebChatView::tr("Parameters")},
        {QStringLiteral("result"), WebChatView::tr("Result")},
        {QStringLiteral("working"), WebChatView::tr("Working: %1")},
        {QStringLiteral("workedFor"), WebChatView::tr("Worked for %1")},
        {QStringLiteral("second"), WebChatView::tr("second")},
        {QStringLiteral("seconds"), WebChatView::tr("seconds")},
        {QStringLiteral("minute"), WebChatView::tr("minute")},
        {QStringLiteral("minutes"), WebChatView::tr("minutes")},
        {QStringLiteral("outputTokens"), WebChatView::tr("%1 output token/s")},
        {QStringLiteral("image"), WebChatView::tr("image")},
        {QStringLiteral("file"), WebChatView::tr("file")},
    };
    return QString::fromUtf8(QJsonDocument(translations).toJson(QJsonDocument::Compact));
}

QString toolCallStatusToJs(ToolCallStatus status) {
    switch (status) {
    case ToolCallStatus::Done:
        return QStringLiteral("done");
    case ToolCallStatus::Failed:
        return QStringLiteral("failed");
    case ToolCallStatus::Running:
        break;
    }
    return QStringLiteral("running");
}

// Tool calls of one message as a JSON array, passed to the page as a JS
// literal: [{id, name, arguments, status, result}, ...] in call order.
QString toolCallsToJs(const QVector<ToolCall> &toolCalls) {
    QJsonArray arr;
    for (const auto &call : toolCalls) {
        arr.append(QJsonObject{
            {QStringLiteral("id"), call.id},
            {QStringLiteral("name"), call.name},
            {QStringLiteral("arguments"), call.arguments},
            {QStringLiteral("status"), toolCallStatusToJs(call.status)},
            {QStringLiteral("result"), call.result},
        });
    }
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

// Each thinking phase as a JSON array element, passed to the page as a JS
// literal: ["phase one", "phase two", ...].
QString reasoningToJs(const Message &m) {
    QJsonArray arr;
    for (const auto &segment : m.reasoningSegments)
        arr.append(segment);
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

// The message's element order as a JSON array, passed to the page as a JS
// literal: ["thinking:0", "tool:0", "thinking:1", ...].
QString elementOrderToJs(const Message &m) {
    QJsonArray arr;
    for (const auto &token : m.elementOrder)
        arr.append(token);
    return QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact));
}

// The message's attachments as a JSON object, passed to the page as a JS
// literal: {images: [{fileName, mimeType, data(base64)}, ...],
//           files: [{fileName, thumbnail(base64 PNG, may be empty)}, ...]}.
// Rendered below the text of user messages.
QString attachmentsToJs(const Message &m) {
    QJsonArray images;
    for (const auto &img : m.images) {
        images.append(QJsonObject{
            {QStringLiteral("fileName"), img.fileName},
            {QStringLiteral("mimeType"), img.mimeType},
            {QStringLiteral("sourcePath"), img.sourcePath},
            {QStringLiteral("data"), QString::fromLatin1(img.data.toBase64())},
        });
    }
    QJsonArray files;
    for (const auto &file : m.files) {
        files.append(QJsonObject{
            {QStringLiteral("fileName"), file.fileName},
            {QStringLiteral("sourcePath"), file.sourcePath},
            {QStringLiteral("thumbnail"), QString::fromLatin1(file.thumbnail.toBase64())},
        });
    }
    return QString::fromUtf8(QJsonDocument(QJsonObject{
                                               {QStringLiteral("images"), images},
                                               {QStringLiteral("files"), files},
                                           })
                                 .toJson(QJsonDocument::Compact));
}

// Env-gated tracing of the chat element rendering: set OKAPI_DEBUG_CHAT to
// see on stderr, for every message pushed to the web view, the element
// sequence (thinking phases vs. tool calls) the page is told to render.
void logChatElements(const Message &m) {
    static const bool on = qEnvironmentVariableIsSet("OKAPI_DEBUG_CHAT");
    if (!on)
        return;
    QJsonArray calls;
    for (const auto &call : m.toolCalls) {
        calls.append(QJsonObject{
            {QStringLiteral("id"), call.id},
            {QStringLiteral("name"), call.name},
            {QStringLiteral("status"), static_cast<int>(call.status)},
        });
    }
    QJsonArray order;
    for (const auto &token : m.elementOrder)
        order.append(token);
    qWarning().noquote() << "[okapi chat]" << m.id.toString(QUuid::WithoutBraces) << m.roleName()
                         << "streaming=" << m.streaming
                         << "thinkingPhases=" << m.reasoningSegments.size() << "toolCalls="
                         << QString::fromUtf8(QJsonDocument(calls).toJson(QJsonDocument::Compact))
                         << "elementOrder="
                         << QString::fromUtf8(QJsonDocument(order).toJson(QJsonDocument::Compact));
}

} // namespace

WebChatView::WebChatView(QWidget *parent) : QWebEngineView(parent) {
    m_bridge = new WebChatBridge(this);
    m_channel = new QWebChannel(this);
    m_channel->registerObject(QStringLiteral("qtBridge"), m_bridge);
    connect(m_bridge, &WebChatBridge::scrolledToTop, this, &WebChatView::olderMessagesRequested);
    connect(m_bridge, &WebChatBridge::linkActivated, this, &WebChatView::linkActivated);
    connect(m_bridge, &WebChatBridge::linkHovered, this, &WebChatView::linkHovered);
    connect(m_bridge, &WebChatBridge::attachmentOpenRequested, this,
            &WebChatView::attachmentOpenRequested);
    connect(m_bridge, &WebChatBridge::messageEditRequested, this,
            &WebChatView::messageEditRequested);
    page()->setWebChannel(m_channel);

    settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessFileUrls, true);
    settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
    settings()->setAttribute(QWebEngineSettings::ShowScrollBars, false);

    connect(this, &QWebEngineView::loadFinished, this, [this](bool ok) {
        if (!ok)
            return;
        m_ready = true;
        callJs(QStringLiteral("setTranslations(%1, %2)")
                   .arg(webTranslationsToJs(),
                        jsString(QLocale().name().replace(QLatin1Char('_'), QLatin1Char('-')))));
        // Apply the throughput flag that may have been set before the page
        // was ready (callJs() is a no-op until then).
        callJs(QStringLiteral("setShowThroughput(%1)")
                   .arg(m_showThroughput ? QStringLiteral("true") : QStringLiteral("false")));
        callJs(QStringLiteral("setTheme(%1)")
                   .arg(m_darkMode ? QStringLiteral("true") : QStringLiteral("false")));
        callJs(QStringLiteral("setSearchQuery(%1)").arg(jsString(m_searchQuery)));
        if (m_session) {
            for (const auto &message : m_session->messages())
                onMessageAdded(message);
        }
    });

    // Dropping files/images onto the chat view forwards them to the
    // composer's attachment strip; a highlight marks the drop target.
    setAcceptDrops(true);

    setUrl(QUrl(QStringLiteral("qrc:/resources/web/chat.html")));
}

void WebChatView::dragEnterEvent(QDragEnterEvent *event) {
    const QMimeData *mime = event->mimeData();
    const bool droppable =
        mime->hasImage() ||
        std::ranges::any_of(mime->urls(), [](const QUrl &url) { return url.isLocalFile(); });
    if (droppable) {
        event->acceptProposedAction();
        setStyleSheet(QStringLiteral("WebChatView { border: 2px dashed palette(highlight); }"));
    } else {
        event->ignore();
    }
}

void WebChatView::dragLeaveEvent(QDragLeaveEvent *event) {
    setStyleSheet(QString());
    QWebEngineView::dragLeaveEvent(event);
}

void WebChatView::dropEvent(QDropEvent *event) {
    setStyleSheet(QString());
    const QMimeData *mime = event->mimeData();
    if (mime->hasImage()) {
        emit imageDropped(qvariant_cast<QImage>(mime->imageData()));
        event->acceptProposedAction();
        return;
    }
    if (mime->hasUrls()) {
        QList<QUrl> local;
        for (const QUrl &url : mime->urls()) {
            if (url.isLocalFile())
                local.append(url);
        }
        if (!local.isEmpty()) {
            emit urlsDropped(local);
            event->acceptProposedAction();
            return;
        }
    }
    event->ignore();
}

void WebChatView::callJs(const QString &expr) {
    if (m_ready)
        page()->runJavaScript(expr);
}

void WebChatView::scrollByPage(int direction) {
    if (direction == 0)
        return;
    m_lastScrollDirection = direction;
    // Half of the previous step: a full (or almost full) page left too few
    // lines of the previous page in view to follow the text across the jump.
    callJs(QStringLiteral("window.scrollBy(0, %1 * window.innerHeight * %2)")
               .arg(direction)
               .arg(kPageScrollFraction));
}

void WebChatView::setSession(ChatSession *session) {
    if (m_session)
        disconnect(m_session, nullptr, this, nullptr);
    m_session = session;
    callJs(QStringLiteral("clearLog()"));
    if (!m_session)
        return;
    connect(m_session, &ChatSession::messageAdded, this, &WebChatView::onMessageAdded);
    connect(m_session, &ChatSession::messageUpdated, this, &WebChatView::onMessageUpdated);
    connect(m_session, &ChatSession::messagesTruncated, this, [this](const QUuid &fromId) {
        callJs(
            QStringLiteral("removeMessagesFrom('%1')").arg(fromId.toString(QUuid::WithoutBraces)));
    });
    for (const auto &message : m_session->messages())
        onMessageAdded(message);
}

void WebChatView::prependMessages(const QVector<Message> &messages) {
    // Web view appends; older messages are prepended by re-setting the session
    // content. For simplicity, re-render all messages in order.
    if (!m_session)
        return;
    callJs(QStringLiteral("clearLog()"));
    for (const auto &message : m_session->messages())
        onMessageAdded(message);
}

void WebChatView::onMessageAdded(const Message &message) {
    logChatElements(message);
    callJs(QStringLiteral("setMessage(%1, %2, %3, %4, %5, %6, %7, %8, %9, %10, %11)")
               .arg(jsString(message.id.toString(QUuid::WithoutBraces)),
                    jsString(message.roleName()), jsString(message.content),
                    message.streaming ? QStringLiteral("true") : QStringLiteral("false"),
                    reasoningToJs(message),
                    message.reasoningStreaming ? QStringLiteral("true") : QStringLiteral("false"),
                    toolCallsToJs(message.toolCalls), elementOrderToJs(message),
                    QString::number(message.tokensPerSecond), attachmentsToJs(message),
                    QString::number(message.workingDurationMs)));
}

void WebChatView::setDarkMode(bool dark) {
    if (m_darkMode == dark)
        return;
    m_darkMode = dark;
    callJs(QStringLiteral("setTheme(%1)")
               .arg(dark ? QStringLiteral("true") : QStringLiteral("false")));
}

void WebChatView::setShowThroughput(bool enabled) {
    if (m_showThroughput == enabled)
        return;
    m_showThroughput = enabled;
    callJs(QStringLiteral("setShowThroughput(%1)")
               .arg(enabled ? QStringLiteral("true") : QStringLiteral("false")));
    // Re-render so the new flag applies to all messages already shown.
    if (m_session)
        setSession(m_session);
}

void WebChatView::setSearchQuery(const QString &query) {
    if (m_searchQuery == query)
        return;
    m_searchQuery = query;
    callJs(QStringLiteral("setSearchQuery(%1)").arg(jsString(query)));
}

void WebChatView::onMessageUpdated(const Message &message) {
    onMessageAdded(message);
}

// The default page menu offers "Save Page"/"View Page Source", which do
// nothing for a qrc:// page; replace it with working variants.
void WebChatView::contextMenuEvent(QContextMenuEvent *event) {
    QMenu menu(this);
    QAction *savePage = menu.addAction(tr("Save Page\u2026"));
    connect(savePage, &QAction::triggered, this, &WebChatView::savePageAs);
    QAction *viewSource = menu.addAction(tr("View Page Source"));
    connect(viewSource, &QAction::triggered, this, &WebChatView::showPageSource);
    menu.exec(event->globalPos());
}

void WebChatView::savePageAs() {
    const QString path =
        QFileDialog::getSaveFileName(this, tr("Save Page"), QStringLiteral("chat.html"),
                                     tr("HTML files (*.html);;All files (*)"));
    if (path.isEmpty())
        return;
    page()->toHtml([path](const QString &html) {
        QFile file(path);
        if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
            file.write(html.toUtf8());
    });
}

void WebChatView::showPageSource() {
    auto *dialog = new QDialog(this);
    dialog->setWindowTitle(tr("Page Source"));
    dialog->resize(800, 600);
    auto *edit = new QPlainTextEdit(dialog);
    edit->setReadOnly(true);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(edit);
    page()->toHtml([edit](const QString &html) { edit->setPlainText(html); });
    dialog->show();
}

} // namespace okapi
