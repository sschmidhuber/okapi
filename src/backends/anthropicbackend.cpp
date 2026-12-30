#include "backends/anthropicbackend.h"
#include "backends/sseclient.h"
#include "core/chatsession.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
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

QStringList fallbackModels() {
    return {
        QStringLiteral("claude-sonnet-4-5"),
        QStringLiteral("claude-opus-4-1"),
        QStringLiteral("claude-haiku-4-5"),
    };
}

QNetworkRequest makeRequest(const QUrl &url, const QString &apiKey) {
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("x-api-key", apiKey.toUtf8());
    request.setRawHeader("anthropic-version", "2023-06-01");
    return request;
}

QJsonArray imagePartsForMessage(const Message &message) {
    QJsonArray parts;
    for (const auto &image : message.images) {
        parts.append(QJsonObject{
            {QStringLiteral("type"), QStringLiteral("image")},
            {QStringLiteral("source"),
             QJsonObject{
                 {QStringLiteral("type"), QStringLiteral("base64")},
                 {QStringLiteral("media_type"), image.mimeType},
                 {QStringLiteral("data"), image.base64Data()},
             }},
        });
    }
    return parts;
}

QJsonArray contentPartsForMessage(const Message &message) {
    QJsonArray parts;
    const QString text = message.textForModel();
    if (!text.isEmpty())
        parts.append(QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                 {QStringLiteral("text"), text}});
    for (const auto &part : imagePartsForMessage(message))
        parts.append(part);
    return parts;
}

} // namespace

AnthropicBackend::AnthropicBackend(BackendConfig config, QObject *parent)
    : IBackend(std::move(config), parent), m_nam(new QNetworkAccessManager(this)) {}

AnthropicBackend::~AnthropicBackend() = default;

void AnthropicBackend::listModels() {
    if (m_modelsReply) {
        m_modelsReply->disconnect(this);
        m_modelsReply->deleteLater();
    }
    m_modelsReply =
        m_nam->get(makeRequest(endpoint(m_config, QStringLiteral("models")), m_config.apiKey));
    connect(m_modelsReply, &QNetworkReply::finished, this, [this]() {
        auto *reply = m_modelsReply;
        m_modelsReply = nullptr;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            // Fall back to the well-known models when listing is unavailable
            // (older API versions, restricted keys or network issues).
            emit modelsReady(fallbackModels());
            return;
        }
        const auto data = QJsonDocument::fromJson(reply->readAll())
                              .object()
                              .value(QStringLiteral("data"))
                              .toArray();
        QStringList names;
        names.reserve(data.size());
        for (const auto &value : data)
            names.append(value.toObject().value(QStringLiteral("id")).toString());
        if (names.isEmpty())
            names = fallbackModels();
        emit modelsReady(names);
    });
}

void AnthropicBackend::sendMessage(ChatSession *session, const QString &model,
                                   const QUuid &continueMessageId) {
    cancel();
    // The assistant message is streaming from the moment it exists: the
    // reply is being generated even before the first token arrives (reasoning
    // models can think for a long time), and the chat must not yet show the
    // copy button that belongs to a finished message.
    m_currentMessageId =
        beginAssistantMessage(session, continueMessageId, m_accumulated, m_accumulatedReasoning);

    QString systemPrompt;
    QJsonArray messages;
    QJsonArray pendingSystemImageParts;
    for (const auto &message : session->messages()) {
        // Skip the assistant message currently being generated only while it is
        // still empty (initial send); once it carries tool calls it must be
        // part of the conversation, and tool-result messages appended after
        // it must stay in the conversation as well.
        if (message.id == m_currentMessageId && message.content.isEmpty() &&
            !message.hasToolCalls())
            continue;
        if (!message.error.isEmpty())
            continue;
        if (message.role == Role::System) {
            systemPrompt.append(message.textForModel()).append(QLatin1Char('\n'));
            for (const auto &part : imagePartsForMessage(message))
                pendingSystemImageParts.append(part);
            continue;
        }
        if (!pendingSystemImageParts.isEmpty() && message.role != Role::User) {
            messages.append(QJsonObject{
                {QStringLiteral("role"), QStringLiteral("user")},
                {QStringLiteral("content"), pendingSystemImageParts},
            });
            pendingSystemImageParts = QJsonArray();
        }
        QJsonArray contentParts = contentPartsForMessage(message);
        for (const auto &part : pendingSystemImageParts)
            contentParts.append(part);
        pendingSystemImageParts = QJsonArray();
        if (contentParts.isEmpty())
            continue;
        messages.append(QJsonObject{
            {QStringLiteral("role"), message.role == Role::Assistant ? QStringLiteral("assistant")
                                                                     : QStringLiteral("user")},
            {QStringLiteral("content"), contentParts},
        });
    }
    if (!pendingSystemImageParts.isEmpty()) {
        messages.append(QJsonObject{
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("content"), pendingSystemImageParts},
        });
    }
    systemPrompt = systemPrompt.trimmed();

    debugLogRequest(QStringLiteral("AnthropicBackend"), messages);
    QJsonObject payload{
        {QStringLiteral("model"), model},
        {QStringLiteral("messages"), messages},
        {QStringLiteral("max_tokens"), 4096},
        {QStringLiteral("stream"), true},
    };
    if (!systemPrompt.isEmpty())
        payload.insert(QStringLiteral("system"), systemPrompt);

    m_stream = std::make_unique<SseClient>(m_nam, this);
    connect(m_stream.get(), &SseClient::eventReceived, this,
            [this](const QByteArray &event, const QByteArray &data) {
                onStreamEvent(QString::fromUtf8(event), data);
            });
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

    m_stream->post(makeRequest(endpoint(m_config, QStringLiteral("messages")), m_config.apiKey),
                   QJsonDocument(payload).toJson(QJsonDocument::Compact));
}

void AnthropicBackend::onStreamEvent(const QString &eventName, const QByteArray &data) {
    const auto object = QJsonDocument::fromJson(data).object();
    if (eventName == QStringLiteral("content_block_delta")) {
        const QJsonObject delta = object.value(QStringLiteral("delta")).toObject();
        // Extended-thinking models stream their reasoning as
        // thinking_delta events before the answer text arrives.
        const QString thinking = delta.value(QStringLiteral("thinking")).toString();
        if (!thinking.isEmpty()) {
            m_accumulatedReasoning.append(thinking);
            emit reasoningReceived(m_currentMessageId, m_accumulatedReasoning);
        }
        const QString token = delta.value(QStringLiteral("text")).toString();
        m_accumulated.append(token);
        if (!token.isEmpty())
            emit tokenReceived(m_currentMessageId, m_accumulated);
    } else if (eventName == QStringLiteral("message_stop")) {
        emit finished(m_currentMessageId);
    } else if (eventName == QStringLiteral("error")) {
        emit failed(m_currentMessageId, object.value(QStringLiteral("message")).toString());
    }
}

void AnthropicBackend::cancel() {
    if (m_stream)
        m_stream->cancel();
}

} // namespace okapi
