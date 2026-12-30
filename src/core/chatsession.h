#pragma once

#include "core/message.h"

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QUuid>
#include <QVector>

#include <optional>
#include <utility>

namespace okapi {

class ChatSession : public QObject {
    Q_OBJECT

public:
    explicit ChatSession(QObject *parent = nullptr);
    ChatSession(QString title, QString backendId, QObject *parent = nullptr);
    ChatSession(const QUuid &id, QString title, QString backendId, QObject *parent = nullptr);

    [[nodiscard]] QUuid id() const { return m_id; }
    [[nodiscard]] QString title() const { return m_title; }
    void setTitle(QString title);
    // Renames the chat and marks the title as user-chosen, so the generated
    // titles (cheap default model) never overwrite it again.
    void setUserTitle(QString title);
    // True when the user renamed the chat; generated titles leave such a
    // title alone. Persisted with the session.
    [[nodiscard]] bool titleUserSet() const { return m_titleUserSet; }
    void setTitleUserSet(bool userSet) { m_titleUserSet = userSet; }

    [[nodiscard]] QString backendId() const { return m_backendId; }
    void setBackendId(QString backendId);

    [[nodiscard]] QString model() const { return m_model; }
    void setModel(QString model);

    // When the session was created and when it last received a message.
    // Used to group the chat history by time in the sidebar.
    [[nodiscard]] QDateTime createdAt() const { return m_createdAt; }
    [[nodiscard]] QDateTime lastActivityAt() const { return m_lastActivityAt; }
    void setCreatedAt(const QDateTime &createdAt);
    void setLastActivityAt(const QDateTime &lastActivityAt);

    // Unsaved composer text of this chat (per-chat draft, persisted in the
    // sessions table so it survives restarts). Never null: a null QString
    // would bind as SQL NULL and violate the column's NOT NULL constraint.
    [[nodiscard]] QString draft() const { return m_draft; }
    void setDraft(QString draft) {
        m_draft = draft.isNull() ? QStringLiteral("") : std::move(draft);
    }

    // Pinned chats are listed under the sidebar's "Pinned" section instead
    // of the date-based groups.
    [[nodiscard]] bool pinned() const { return m_pinned; }
    void setPinned(bool pinned) { m_pinned = pinned; }
    // When the chat was moved to the sidebar's "Deleted" section (an invalid
    // date means the chat is not deleted).
    [[nodiscard]] QDateTime deletedAt() const { return m_deletedAt; }
    void setDeletedAt(const QDateTime &deletedAt) { m_deletedAt = deletedAt; }
    // The topic the chat is assigned to (sidebar "Topic" section); an empty
    // id means the chat is not in a topic. Pin and topic are mutually
    // exclusive: pinning clears the topic and vice versa. Never null: a
    // null QString would bind as SQL NULL and violate the column's NOT
    // NULL constraint.
    [[nodiscard]] QString topicId() const { return m_topicId; }
    void setTopicId(QString topicId) {
        m_topicId = topicId.isNull() ? QStringLiteral("") : std::move(topicId);
    }

    [[nodiscard]] const QVector<Message> &messages() const { return m_messages; }

    Message &appendMessage(Role role, const QString &content = {}, bool streaming = false);
    Message &appendMessage(const Message &message);
    void prependMessages(const QVector<Message> &messages);
    void setSystemMessage(std::optional<Message> message);
    void updateMessage(const QUuid &id, const QString &content, bool streaming);
    // Appends reasoning tokens to a message and marks whether the reasoning
    // stream is still running; emits messageUpdated so the collapsed
    // "Thinking" element repaints with its progress indicator.
    void updateReasoning(const QUuid &id, const QString &reasoning, bool streaming);
    // Ends the reasoning phase (first answer token arrived or the stream
    // finished) so the progress indicator disappears.
    void setReasoningStreaming(const QUuid &id, bool streaming);
    void setToolCalls(const QUuid &id, const QVector<ToolCall> &toolCalls);
    // Appends newly requested tool calls to a message (one tool-call round
    // continues the same assistant message) and records their position in
    // the message's elementOrder so the chat renders thinking phases and
    // tool calls strictly in the order they happened.
    void appendToolCalls(const QUuid &id, const QVector<ToolCall> &toolCalls);
    // Updates one tool call of a message (status/result); emits
    // messageUpdated so the chat view repaints the collapsed element.
    void setToolCallStatus(const QUuid &messageId, const QString &toolCallId, ToolCallStatus status,
                           const QString &result);
    void setThroughput(const QUuid &id, double tokensPerSecond);
    void finishWorking(const QUuid &id);
    void failMessage(const QUuid &id, const QString &error);
    void clear();
    // Removes the message with the given id and everything after it (used
    // when a user message is edited and resent); returns the removed
    // message ids and emits messagesTruncated(fromId).
    QStringList truncateFrom(const QUuid &id);

signals:
    void titleChanged(const QString &title);
    void messageAdded(const okapi::Message &message);
    void messageUpdated(const okapi::Message &message);
    void messagesTruncated(const QUuid &fromId);

private:
    QUuid m_id = QUuid::createUuid();
    QString m_title;
    bool m_titleUserSet = false;
    QString m_backendId;
    QString m_model;
    QVector<Message> m_messages;
    QDateTime m_createdAt = QDateTime::currentDateTime();
    QDateTime m_lastActivityAt = m_createdAt;
    QString m_draft = QStringLiteral("");
    bool m_pinned = false;
    QDateTime m_deletedAt;
    QString m_topicId = QStringLiteral("");
};

} // namespace okapi
