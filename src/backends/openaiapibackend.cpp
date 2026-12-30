#include "backends/openaiapibackend.h"
#include "backends/contentparts.h"
#include "backends/sseclient.h"
#include "core/chatsession.h"
#include "core/debuglog.h"

#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

namespace okapi {

namespace {

QUrl endpoint(const BackendConfig &config, const QString &path) {
    QUrl url(config.effectiveBaseUrl());
    QString basePath = url.path();
    if (!basePath.endsWith('/'))
        basePath.append('/');
    url.setPath(basePath + path);
    return url;
}

QNetworkRequest makeRequest(const QUrl &url, const QString &apiKey) {
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    if (!apiKey.isEmpty())
        request.setRawHeader("Authorization", QByteArray("Bearer ") + apiKey.toUtf8());
    return request;
}

QJsonArray imagePartsForMessage(const Message &message) {
    QJsonArray parts;
    for (const auto &image : message.images) {
        parts.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("image_url")},
            {QStringLiteral("image_url"),
             QJsonObject{
                 {QStringLiteral("url"),
                  QStringLiteral("data:%1;base64,%2").arg(image.mimeType, image.base64Data())}}},
        });
    }
    return parts;
}

QJsonValue contentForMessage(const Message &message) {
    const QString text = message.textForModel();
    if (message.images.isEmpty())
        return text;
    QJsonArray parts;
    if (!text.isEmpty()) {
        parts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                 {QStringLiteral("text"), text}});
    }
    const QJsonArray imageParts = imagePartsForMessage(message);
    for (const auto &part : imageParts)
        parts.append(part);
    return parts;
}

QJsonObject assistantMessageToJson(const Message &message) {
    QJsonObject object{
        {QStringLiteral("role"), message.roleName()},
        {QStringLiteral("content"), message.content.isEmpty() ? QJsonValue() : message.content},
    };
    if (message.hasToolCalls()) {
        QJsonArray toolCalls;
        for (const auto &call : message.toolCalls) {
            toolCalls.append(QJsonObject{
                {QStringLiteral("id"), call.id},
                {QStringLiteral("type"), QStringLiteral("function")},
                {QStringLiteral("function"),
                 QJsonObject{
                     {QStringLiteral("name"), call.name},
                     {QStringLiteral("arguments"),
                      QString::fromUtf8(
                          QJsonDocument(call.arguments).toJson(QJsonDocument::Compact))},
                 }},
            });
        }
        object.insert(QStringLiteral("tool_calls"), toolCalls);
    }
    return object;
}

QJsonObject toolMessageToJson(const Message &message) {
    return {
        {QStringLiteral("role"), QStringLiteral("tool")},
        {QStringLiteral("tool_call_id"), message.toolCallId},
        {QStringLiteral("name"), message.toolName},
        {QStringLiteral("content"), message.content},
    };
}

} // namespace

OpenAiApiBackend::OpenAiApiBackend(BackendConfig config, QObject *parent)
    : IBackend(std::move(config), parent), m_nam(new QNetworkAccessManager(this)) {}

OpenAiApiBackend::~OpenAiApiBackend() = default;

void OpenAiApiBackend::listModels() {
    if (m_modelsReply) {
        m_modelsReply->disconnect(this);
        m_modelsReply->deleteLater();
    }
    QNetworkRequest request =
        makeRequest(endpoint(m_config, QStringLiteral("models")), m_config.apiKey);
    m_modelsReply = m_nam->get(request);
    connect(m_modelsReply, &QNetworkReply::finished, this, [this]() {
        auto *reply = m_modelsReply;
        m_modelsReply = nullptr;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            emit modelsFailed(reply->errorString());
            return;
        }
        const auto doc = QJsonDocument::fromJson(reply->readAll());
        const auto data = doc.object().value(QStringLiteral("data")).toArray();
        QStringList names;
        names.reserve(data.size());
        for (const auto &value : data)
            names.append(value.toObject().value(QStringLiteral("id")).toString());
        emit modelsReady(names);
    });
}

namespace {

QJsonArray conversationToJson(const ChatSession *session, const QUuid &currentMessageId) {
    QJsonArray messages;
    QJsonArray pendingImageMessages;
    const auto flushImageMessages = [&messages, &pendingImageMessages]() {
        for (const auto &imageMessage : pendingImageMessages)
            messages.append(imageMessage);
        pendingImageMessages = QJsonArray();
    };
    for (const auto &message : session->messages()) {
        // Skip the assistant message currently being generated only while it is
        // still empty (initial send); once it carries tool calls it must be
        // part of the conversation, and tool-result messages appended after
        // it must stay in the conversation as well.
        if (message.id == currentMessageId && message.content.isEmpty() && !message.hasToolCalls())
            continue;
        if (!message.error.isEmpty())
            continue;
        if (message.role == Role::System) {
            flushImageMessages();
            messages.append(QJsonObject{
                {QStringLiteral("role"), QStringLiteral("system")},
                {QStringLiteral("content"), message.textForModel()},
            });
            const QJsonArray imageParts = imagePartsForMessage(message);
            if (!imageParts.isEmpty()) {
                messages.append(QJsonObject{
                    {QStringLiteral("role"), QStringLiteral("user")},
                    {QStringLiteral("content"), imageParts},
                });
            }
            continue;
        }
        if (message.role == Role::Assistant && message.hasToolCalls()) {
            flushImageMessages();
            messages.append(assistantMessageToJson(message));
            continue;
        }
        if (message.role == Role::Tool) {
            messages.append(toolMessageToJson(message));
            const QJsonArray imageParts = imagePartsForMessage(message);
            if (!imageParts.isEmpty()) {
                pendingImageMessages.append(QJsonObject{
                    {QStringLiteral("role"), QStringLiteral("user")},
                    {QStringLiteral("content"), imageParts},
                });
            }
            continue;
        }
        flushImageMessages();
        messages.append(QJsonObject{
            {QStringLiteral("role"), message.roleName()},
            {QStringLiteral("content"), contentForMessage(message)},
        });
    }
    flushImageMessages();
    return messages;
}

} // namespace

void OpenAiApiBackend::sendMessage(ChatSession *session, const QString &model,
                                   const QUuid &continueMessageId) {
    cancel();
    // The assistant message is streaming from the moment it exists: the
    // reply is being generated even before the first token arrives (reasoning
    // models can think for a long time), and the chat must not yet show the
    // copy button that belongs to a finished message.
    m_currentMessageId =
        beginAssistantMessage(session, continueMessageId, m_accumulated, m_accumulatedReasoning);
    m_pendingToolCalls.clear();
    m_argumentsBuffer.clear();
    m_hasToolCalls = false;

    const QJsonArray requestMessages = conversationToJson(session, m_currentMessageId);
    debugLogRequest(QStringLiteral("OpenAiApiBackend"), requestMessages);
    QJsonObject payload{
        {QStringLiteral("model"), model},
        {QStringLiteral("messages"), requestMessages},
        {QStringLiteral("stream"), true},
    };
    if (m_toolsEnabled) {
        payload.insert(QStringLiteral("tools"), m_availableTools);
        payload.insert(QStringLiteral("tool_choice"), QStringLiteral("auto"));
    }

    m_stream = std::make_unique<SseClient>(m_nam, this);
    connect(m_stream.get(), &SseClient::eventReceived, this,
            [this](const QByteArray &, const QByteArray &data) { onStreamEvent(data); });
    connect(m_stream.get(), &SseClient::httpError, this,
            [this](int status, const QByteArray &body) {
                const auto error = QJsonDocument::fromJson(body)
                                       .object()
                                       .value(QStringLiteral("error"))
                                       .toObject()
                                       .value(QStringLiteral("message"))
                                       .toString();
                emit failed(m_currentMessageId, error.isEmpty() ? QString::fromUtf8(body) : error,
                            status);
            });
    connect(m_stream.get(), &SseClient::networkError, this,
            [this](const QString &error) { emit failed(m_currentMessageId, error); });
    connect(m_stream.get(), &SseClient::finished, this,
            [this]() { emit finished(m_currentMessageId); });

    m_stream->post(
        makeRequest(endpoint(m_config, QStringLiteral("chat/completions")), m_config.apiKey),
        QJsonDocument(payload).toJson(QJsonDocument::Compact));
}

namespace {

QString contentText(const QJsonObject &delta) {
    return okapiContentText(delta.value(QStringLiteral("content")));
}

// Reasoning ("thinking") delta: OpenAI-compatible servers send it either
// as "reasoning_content" (DeepSeek-style) or "reasoning" (OpenRouter-style)
// fields, or as thinking parts of the "content" array (GLM-style).
QString reasoningText(const QJsonObject &delta) {
    QString text = delta.value(QStringLiteral("reasoning_content")).toString();
    if (text.isEmpty())
        text = delta.value(QStringLiteral("reasoning")).toString();
    if (text.isEmpty())
        text = okapiContentThinking(delta.value(QStringLiteral("content")));
    return text;
}

} // namespace

void OpenAiApiBackend::onStreamEvent(const QByteArray &data) {
    const QString text = QString::fromUtf8(data);
    if (text == QStringLiteral("[DONE]"))
        return;
    QJsonParseError parseError;
    const auto doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError) {
        // Malformed events would otherwise be dropped silently, hiding stream
        // corruption from the user (e.g. the first tokens of a reply).
        qWarning() << "OpenAI-compatible stream: JSON parse error at offset" << parseError.offset
                   << ":" << parseError.errorString() << "in"
                   << debugSanitize::clip(debugSanitize::redact(data), 500);
        return;
    }
    const auto object = doc.object();
    const auto choices = object.value(QStringLiteral("choices")).toArray();
    if (choices.isEmpty())
        return;
    const auto choice = choices.first().toObject();
    const auto delta = choice.value(QStringLiteral("delta")).toObject();
    const QString reasoningToken = reasoningText(delta);
    if (!reasoningToken.isEmpty()) {
        m_accumulatedReasoning.append(reasoningToken);
        emit reasoningReceived(m_currentMessageId, m_accumulatedReasoning);
    }
    const QString token = contentText(delta);
    if (!token.isEmpty()) {
        m_accumulated.append(token);
        emit tokenReceived(m_currentMessageId, m_accumulated);
    }
    processToolCallDeltas(delta.value(QStringLiteral("tool_calls")).toArray());
    const QString finishReason = choice.value(QStringLiteral("finish_reason")).toString();
    if (finishReason == QStringLiteral("stop") || finishReason == QStringLiteral("length") ||
        finishReason == QStringLiteral("tool_calls")) {
        finishIfToolCallsComplete();
        emit finished(m_currentMessageId);
    }
}

void OpenAiApiBackend::processToolCallDeltas(const QJsonArray &toolCallDeltas) {
    if (toolCallDeltas.isEmpty())
        return;
    for (const auto &value : toolCallDeltas) {
        const auto toolCallDelta = value.toObject();
        const int index = toolCallDelta.value(QStringLiteral("index")).toInt();
        while (m_pendingToolCalls.size() <= index)
            m_pendingToolCalls.append(ToolCall{});
        auto &call = m_pendingToolCalls[index];
        const QString id = toolCallDelta.value(QStringLiteral("id")).toString();
        if (!id.isEmpty())
            call.id = id;
        const auto function = toolCallDelta.value(QStringLiteral("function")).toObject();
        // OpenAI-compatible servers (OpenRouter, DeepSeek, ...) send the id and
        // the function name only with the FIRST delta of a tool call; the
        // following deltas carry argument fragments without them. Assigning
        // unconditionally would wipe the name back to "" mid-stream.
        const QString name = function.value(QStringLiteral("name")).toString();
        if (!name.isEmpty())
            call.name = name;
        m_argumentsBuffer[index].append(function.value(QStringLiteral("arguments")).toString());
    }
    m_hasToolCalls = true;
}

void OpenAiApiBackend::finishIfToolCallsComplete() {
    if (!m_hasToolCalls || m_pendingToolCalls.isEmpty())
        return;
    // Arguments arrive as JSON fragments; parse the accumulated buffer per call.
    for (int i = 0; i < m_pendingToolCalls.size(); ++i) {
        const QString buffer = m_argumentsBuffer.value(i);
        m_pendingToolCalls[i].arguments = QJsonDocument::fromJson(buffer.toUtf8()).object();
        if (m_pendingToolCalls[i].id.isEmpty())
            m_pendingToolCalls[i].id = QStringLiteral("call_%1").arg(i);
    }
    emit toolCallsRequested(m_currentMessageId, m_pendingToolCalls);
    m_pendingToolCalls.clear();
    m_argumentsBuffer.clear();
    m_hasToolCalls = false;
    m_accumulated.clear();
}

void OpenAiApiBackend::cancel() {
    if (m_stream)
        m_stream->cancel();
}

bool OpenAiApiBackend::supportsTools() const {
    return true;
}

void OpenAiApiBackend::setAvailableTools(const QJsonArray &tools) {
    m_toolsEnabled = !tools.isEmpty();
    m_availableTools = tools;
}

} // namespace okapi
