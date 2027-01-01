#include "backends/geminibackend.h"
#include "backends/sseclient.h"
#include "core/chatsession.h"
#include "core/debuglog.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>
#include <QUrlQuery>

namespace okapi {

namespace {

// OKAPI_DEBUG_SSE enables stderr stream logging.
bool sseDebugOn() {
    return qEnvironmentVariableIsSet("OKAPI_DEBUG_SSE");
}

QString geminiRole(Role role) {
    switch (role) {
    case Role::Assistant:
        return QStringLiteral("model");
    case Role::System:
    case Role::Tool:
    case Role::User:
    default:
        return QStringLiteral("user");
    }
}

QJsonArray imagePartsForMessage(const Message &message) {
    QJsonArray parts;
    for (const auto &image : message.images) {
        parts.append(QJsonObject{
            {QStringLiteral("inlineData"),
             QJsonObject{
                 {QStringLiteral("mimeType"), image.mimeType},
                 {QStringLiteral("data"), image.base64Data()},
             }},
        });
    }
    return parts;
}

QJsonArray partsForMessage(const Message &message) {
    QJsonArray parts;
    const QString text = message.textForModel();
    if (!text.isEmpty())
        parts.append(QJsonObject{{QStringLiteral("text"), text}});
    for (const auto &part : imagePartsForMessage(message))
        parts.append(part);
    return parts;
}

struct ConversationData {
    QString systemPrompt;
    QJsonArray contents;
};

ConversationData buildConversation(const QVector<Message> &messages,
                                   const QUuid &currentMessageId) {
    ConversationData result;
    QJsonArray pendingSystemImageParts;
    for (const auto &message : messages) {
        // Skip the assistant message currently being generated only while it is
        // still empty (initial send); once it carries tool calls it must be
        // part of the conversation, and tool-result messages appended after
        // it must stay in the conversation as well.
        if (message.id == currentMessageId && message.content.isEmpty() && !message.hasToolCalls())
            continue;
        if (!message.error.isEmpty())
            continue;
        if (message.role == Role::System) {
            result.systemPrompt.append(message.textForModel()).append(QLatin1Char('\n'));
            for (const auto &part : imagePartsForMessage(message))
                pendingSystemImageParts.append(part);
            continue;
        }
        if (!pendingSystemImageParts.isEmpty() && message.role != Role::User) {
            result.contents.append(QJsonObject{
                {QStringLiteral("role"), QStringLiteral("user")},
                {QStringLiteral("parts"), pendingSystemImageParts},
            });
            pendingSystemImageParts = QJsonArray();
        }
        QJsonArray parts = partsForMessage(message);
        for (const auto &part : pendingSystemImageParts)
            parts.append(part);
        pendingSystemImageParts = QJsonArray();
        if (parts.isEmpty())
            continue;
        result.contents.append(QJsonObject{
            {QStringLiteral("role"), geminiRole(message.role)},
            {QStringLiteral("parts"), parts},
        });
    }
    if (!pendingSystemImageParts.isEmpty()) {
        result.contents.append(QJsonObject{
            {QStringLiteral("role"), QStringLiteral("user")},
            {QStringLiteral("parts"), pendingSystemImageParts},
        });
    }
    result.systemPrompt = result.systemPrompt.trimmed();
    return result;
}

} // namespace

QStringList fallbackModels() {
    return {
        QStringLiteral("gemini-2.5-pro"),
        QStringLiteral("gemini-2.5-flash"),
        QStringLiteral("gemini-2.0-flash"),
    };
}

GeminiBackend::GeminiBackend(BackendConfig config, QObject *parent)
    : IBackend(std::move(config), parent), m_nam(new QNetworkAccessManager(this)) {}

GeminiBackend::~GeminiBackend() = default;

void GeminiBackend::listModels() {
    if (m_modelsReply) {
        m_modelsReply->disconnect(this);
        m_modelsReply->deleteLater();
    }
    QUrl url(m_config.effectiveBaseUrl() + QStringLiteral("/models"));
    if (!m_config.apiKey.isEmpty())
        url.setQuery(QUrlQuery({{QStringLiteral("key"), m_config.apiKey}}));
    m_modelsReply = m_nam->get(QNetworkRequest(url));
    connect(m_modelsReply, &QNetworkReply::finished, this, [this]() {
        auto *reply = m_modelsReply;
        m_modelsReply = nullptr;
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            // Fall back to the well-known models when listing is unavailable
            // (invalid key, restricted access or network issues).
            emit modelsReady(fallbackModels());
            return;
        }
        const auto models = QJsonDocument::fromJson(reply->readAll())
                                .object()
                                .value(QStringLiteral("models"))
                                .toArray();
        QStringList names;
        names.reserve(models.size());
        for (const auto &value : models) {
            // Model ids look like "models/gemini-2.0-flash"; strip the prefix.
            QString name = value.toObject().value(QStringLiteral("name")).toString();
            if (name.startsWith(QStringLiteral("models/")))
                name.remove(0, 7);
            names.append(name);
        }
        if (names.isEmpty())
            names = fallbackModels();
        emit modelsReady(names);
    });
}

void GeminiBackend::sendMessage(ChatSession *session, const QString &model,
                                const QUuid &continueMessageId) {
    cancel();
    // The assistant message is streaming from the moment it exists: the
    // reply is being generated even before the first token arrives (reasoning
    // models can think for a long time), and the chat must not yet show the
    // copy button that belongs to a finished message.
    m_currentMessageId =
        beginAssistantMessage(session, continueMessageId, m_accumulated, m_accumulatedReasoning);

    const ConversationData conversation =
        buildConversation(session->messages(), m_currentMessageId);

    debugLogRequest(QStringLiteral("GeminiBackend"), conversation.contents);
    QJsonObject payload{
        {QStringLiteral("contents"), conversation.contents},
    };
    if (!conversation.systemPrompt.isEmpty()) {
        payload.insert(
            QStringLiteral("systemInstruction"),
            QJsonObject{
                {QStringLiteral("parts"), QJsonArray{QJsonObject{
                                              {QStringLiteral("text"), conversation.systemPrompt},
                                          }}},
            });
    }

    QUrl url(m_config.effectiveBaseUrl() + QStringLiteral("/models/") + model +
             QStringLiteral(":streamGenerateContent"));
    // alt=sse must stay in the query: without it the API answers with a
    // single non-streamed JSON body, which the SSE client never parses, so
    // the chat would silently end with an empty answer. Building the query
    // item by item also keeps the API key when the URL already had one.
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("alt"), QStringLiteral("sse"));
    if (!m_config.apiKey.isEmpty())
        query.addQueryItem(QStringLiteral("key"), m_config.apiKey);
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Accept", "text/event-stream");

    m_stream = std::make_unique<SseClient>(m_nam, this);
    connect(m_stream.get(), &SseClient::eventReceived, this,
            [this](const QByteArray &, const QByteArray &data) { onStreamEvent(data); });
    connect(m_stream.get(), &SseClient::httpError, this,
            [this](int status, const QByteArray &body) {
                if (sseDebugOn())
                    qWarning().noquote()
                        << "[okapi sse] gemini httpError" << status
                        << "body:" << debugSanitize::clip(debugSanitize::redact(body), 500);
                const auto message = QJsonDocument::fromJson(body)
                                         .object()
                                         .value(QStringLiteral("error"))
                                         .toObject()
                                         .value(QStringLiteral("message"))
                                         .toString();
                emit failed(m_currentMessageId,
                            message.isEmpty() ? QString::fromUtf8(body) : message, status);
            });
    connect(m_stream.get(), &SseClient::networkError, this, [this](const QString &error) {
        if (sseDebugOn())
            qWarning().noquote() << "[okapi sse] gemini networkError:" << error;
        emit failed(m_currentMessageId, error);
    });
    connect(m_stream.get(), &SseClient::finished, this, [this]() {
        if (sseDebugOn())
            qWarning().noquote() << "[okapi sse] gemini stream finished, accumulated"
                                 << m_accumulated.size() << "chars";
        emit finished(m_currentMessageId);
    });

    m_stream->post(request, QJsonDocument(payload).toJson(QJsonDocument::Compact));
}

void GeminiBackend::onStreamEvent(const QByteArray &data) {
    const auto candidates =
        QJsonDocument::fromJson(data).object().value(QStringLiteral("candidates")).toArray();
    if (sseDebugOn())
        qWarning().noquote() << "[okapi sse] gemini event, candidates=" << candidates.size()
                             << "data=" << debugSanitize::clip(debugSanitize::redact(data), 400);
    if (candidates.isEmpty())
        return;
    const auto parts = candidates.first()
                           .toObject()
                           .value(QStringLiteral("content"))
                           .toObject()
                           .value(QStringLiteral("parts"))
                           .toArray();
    for (const auto &part : parts) {
        const QJsonObject partObject = part.toObject();
        // Thinking models mark their reasoning parts with
        // "thought": true (Gemini 2.5 stream/body style).
        if (partObject.value(QStringLiteral("thought")).toBool()) {
            m_accumulatedReasoning.append(partObject.value(QStringLiteral("text")).toString());
            emit reasoningReceived(m_currentMessageId, m_accumulatedReasoning);
            continue;
        }
        const QString token = partObject.value(QStringLiteral("text")).toString();
        m_accumulated.append(token);
    }
    emit tokenReceived(m_currentMessageId, m_accumulated);
    const bool done =
        !candidates.first().toObject().value(QStringLiteral("finishReason")).toString().isEmpty();
    if (done)
        emit finished(m_currentMessageId);
}

void GeminiBackend::cancel() {
    if (m_stream)
        m_stream->cancel();
}

} // namespace okapi
