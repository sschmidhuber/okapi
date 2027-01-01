#include "core/chatsession.h"

#include <algorithm>

namespace okapi {

namespace {

void updateWorkingDuration(Message &message, bool forceFinish = false) {
    if (!message.hasReasoning() && !message.hasToolCalls())
        return;
    const bool runningTools = std::ranges::any_of(message.toolCalls, [](const ToolCall &call) {
        return call.status == ToolCallStatus::Running;
    });
    if (!forceFinish && (message.reasoningStreaming || runningTools)) {
        message.workingDurationMs = -1;
        return;
    }
    if (message.workingDurationMs >= 0)
        return;
    message.workingDurationMs =
        message.timestamp.isValid()
            ? qMax<qint64>(0, message.timestamp.msecsTo(QDateTime::currentDateTime()))
            : 0;
}

} // namespace

ChatSession::ChatSession(QObject *parent) : QObject(parent), m_title(tr("New chat")) {}

ChatSession::ChatSession(QString title, QString backendId, QObject *parent)
    : QObject(parent), m_title(std::move(title)), m_backendId(std::move(backendId)) {}

ChatSession::ChatSession(const QUuid &id, QString title, QString backendId, QObject *parent)
    : QObject(parent), m_id(id), m_title(std::move(title)), m_backendId(std::move(backendId)) {}

void ChatSession::setUserTitle(QString title) {
    m_titleUserSet = true;
    setTitle(std::move(title));
}

void ChatSession::setTitle(QString title) {
    if (m_title == title)
        return;
    m_title = std::move(title);
    emit titleChanged(m_title);
}

void ChatSession::setBackendId(QString backendId) {
    m_backendId = std::move(backendId);
}

void ChatSession::setModel(QString model) {
    m_model = std::move(model);
}

void ChatSession::setCreatedAt(const QDateTime &createdAt) {
    if (createdAt.isValid())
        m_createdAt = createdAt;
}

void ChatSession::setLastActivityAt(const QDateTime &lastActivityAt) {
    if (lastActivityAt.isValid())
        m_lastActivityAt = lastActivityAt;
}

Message &ChatSession::appendMessage(Role role, const QString &content, bool streaming) {
    Message message;
    message.role = role;
    message.content = content;
    message.streaming = streaming;
    m_messages.push_back(message);
    m_lastActivityAt =
        message.timestamp.isValid() ? message.timestamp : QDateTime::currentDateTime();
    emit messageAdded(m_messages.constLast());
    return m_messages.last();
}

Message &ChatSession::appendMessage(const Message &message) {
    m_messages.push_back(message);
    m_lastActivityAt =
        message.timestamp.isValid() ? message.timestamp : QDateTime::currentDateTime();
    emit messageAdded(m_messages.constLast());
    return m_messages.last();
}

void ChatSession::prependMessages(const QVector<Message> &messages) {
    if (messages.isEmpty())
        return;
    // Keep any live (streaming) tail intact while splicing in older history.
    m_messages = messages + m_messages;
}

void ChatSession::setSystemMessage(std::optional<Message> message) {
    if (message) {
        message->role = Role::System;
        message->streaming = false;
    }
    if (!m_messages.isEmpty() && m_messages.constFirst().role == Role::System) {
        if (message)
            m_messages.first() = std::move(*message);
        else
            m_messages.removeFirst();
        return;
    }
    if (message)
        m_messages.prepend(std::move(*message));
}

void ChatSession::updateMessage(const QUuid &id, const QString &content, bool streaming) {
    for (auto &message : m_messages) {
        if (message.id == id) {
            // Record where the answer text sits relative to thinking phases
            // and tool calls: the first non-empty content appends the "text"
            // token.
            if (!content.isEmpty() && !message.elementOrder.contains(QStringLiteral("text")))
                message.elementOrder.append(QStringLiteral("text"));
            message.content = content;
            message.streaming = streaming;
            message.error.clear();
            updateWorkingDuration(message);
            emit messageUpdated(message);
            return;
        }
    }
}

void ChatSession::updateReasoning(const QUuid &id, const QString &reasoning, bool streaming) {
    for (auto &message : m_messages) {
        if (message.id == id) {
            // The backend always sends the full accumulated reasoning of the
            // current round, and a tool-call round clears that accumulation,
            // so a new thinking phase starts exactly when the incoming text
            // does not extend the last segment. Keying on reasoningStreaming
            // instead misfires when the model interleaves thinking and answer
            // chunks in one round (the first answer token ends the flag) and
            // would append the whole accumulated phase again as a duplicate.
            if (streaming && !message.reasoningSegments.isEmpty() &&
                !reasoning.startsWith(message.reasoningSegments.constLast())) {
                message.reasoningSegments.append(QString());
                message.elementOrder.append(
                    QStringLiteral("thinking:%1")
                        .arg(static_cast<int>(message.reasoningSegments.size() - 1)));
            }
            if (!message.reasoningSegments.isEmpty() &&
                message.reasoningSegments.constLast() == reasoning &&
                message.reasoningStreaming == streaming)
                return;
            if (message.reasoningSegments.isEmpty()) {
                message.reasoningSegments.append(reasoning);
                message.elementOrder.append(QStringLiteral("thinking:0"));
            } else {
                message.reasoningSegments.last() = reasoning;
            }
            message.reasoningStreaming = streaming;
            message.error.clear();
            updateWorkingDuration(message);
            emit messageUpdated(message);
            return;
        }
    }
}

void ChatSession::setReasoningStreaming(const QUuid &id, bool streaming) {
    for (auto &message : m_messages) {
        if (message.id == id) {
            if (message.reasoningStreaming == streaming)
                return;
            message.reasoningStreaming = streaming;
            updateWorkingDuration(message);
            emit messageUpdated(message);
            return;
        }
    }
}

void ChatSession::setToolCalls(const QUuid &id, const QVector<ToolCall> &toolCalls) {
    for (auto &message : m_messages) {
        if (message.id == id) {
            if (message.toolCalls == toolCalls)
                return;
            message.toolCalls = toolCalls;
            message.streaming = false;
            updateWorkingDuration(message);
            emit messageUpdated(message);
            return;
        }
    }
}

void ChatSession::appendToolCalls(const QUuid &id, const QVector<ToolCall> &toolCalls) {
    for (auto &message : m_messages) {
        if (message.id == id) {
            if (toolCalls.isEmpty())
                return;
            const int firstNew = static_cast<int>(message.toolCalls.size());
            message.toolCalls += toolCalls;
            for (int i = 0; i < toolCalls.size(); ++i)
                message.elementOrder.append(QStringLiteral("tool:%1").arg(firstNew + i));
            message.streaming = false;
            updateWorkingDuration(message);
            emit messageUpdated(message);
            return;
        }
    }
}

void ChatSession::setToolCallStatus(const QUuid &messageId, const QString &toolCallId,
                                    ToolCallStatus status, const QString &result) {
    for (auto &message : m_messages) {
        if (message.id != messageId)
            continue;
        for (auto &call : message.toolCalls) {
            if (call.id != toolCallId)
                continue;
            if (call.status == status && call.result == result)
                return;
            call.status = status;
            call.result = result;
            updateWorkingDuration(message);
            emit messageUpdated(message);
            return;
        }
        return;
    }
}

void ChatSession::setThroughput(const QUuid &id, double tokensPerSecond) {
    for (auto &message : m_messages) {
        if (message.id == id) {
            if (message.tokensPerSecond == tokensPerSecond)
                return;
            message.tokensPerSecond = tokensPerSecond;
            emit messageUpdated(message);
            return;
        }
    }
}

QStringList ChatSession::truncateFrom(const QUuid &id) {
    QStringList removed;
    int index = -1;
    for (int i = 0; i < m_messages.size(); ++i) {
        if (m_messages.at(i).id == id) {
            index = i;
            break;
        }
    }
    if (index < 0)
        return removed;
    for (int i = index; i < m_messages.size(); ++i)
        removed.append(m_messages.at(i).id.toString(QUuid::WithoutBraces));
    m_messages.erase(m_messages.begin() + index, m_messages.end());
    emit messagesTruncated(id);
    return removed;
}

void ChatSession::finishWorking(const QUuid &id) {
    for (auto &message : m_messages) {
        if (message.id != id || message.workingDurationMs >= 0)
            continue;
        const qint64 previousDuration = message.workingDurationMs;
        updateWorkingDuration(message, true);
        if (message.workingDurationMs != previousDuration)
            emit messageUpdated(message);
        return;
    }
}

void ChatSession::failMessage(const QUuid &id, const QString &error) {
    for (auto &message : m_messages) {
        if (message.id == id) {
            message.streaming = false;
            message.reasoningStreaming = false;
            message.error = error;
            updateWorkingDuration(message, true);
            emit messageUpdated(message);
            return;
        }
    }
}

void ChatSession::clear() {
    m_messages.clear();
}

} // namespace okapi
