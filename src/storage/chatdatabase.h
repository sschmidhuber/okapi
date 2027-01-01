#pragma once

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QSqlDatabase>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <QVector>

#include <optional>

#include "core/backendconfig.h"
#include "core/imagemessage.h"
#include "core/mcpserverconfig.h"
#include "core/message.h"

namespace okapi {

class ChatSession;

// One chat session row with its timestamps, for time-based grouping.
struct StoredSession {
    QString id;
    QString title;
    // True when the user renamed the chat itself; generated titles must not
    // overwrite such a title.
    bool titleUserSet = false;
    QString backendId;
    QString model;
    QDateTime createdAt;
    QDateTime lastActivityAt;
    // Unsaved composer text of the chat (persisted so it survives restarts).
    QString draft;
    // Pinned chats live under the sidebar's "Pinned" section instead of
    // the date-based groups.
    bool pinned = false;
    // When the chat was moved to the "Deleted" section (invalid = not
    // deleted). Deleted chats are purged permanently after 30 days.
    QDateTime deletedAt;
    // The topic the chat is assigned to (empty = not in a topic). Chats in
    // a topic are listed under that topic in the sidebar's "Topic" section.
    QString topicId;
};

struct StoredModelUsage {
    QString backendId;
    QString model;
    int chatCount = 0;
    QDateTime lastActivityAt;
};

struct TopicDirectory {
    QString path;
    QString hint;
};

// One user-created topic row (sidebar "Topic" section).
struct StoredTopic {
    QString id;
    QString name;
    QString context;
    QVector<ImageAttachment> images;
    QVector<FileAttachment> files;
    QVector<TopicDirectory> directories;
};

struct StoredMessage {
    QString id;
    QString role;
    QString content;
    QStringList reasoningSegments; // one entry per thinking phase
    QStringList elementOrder;      // "thinking:<i>" / "tool:<i>" tokens in display order
    QString error;
    QDateTime timestamp;
    bool streaming = false;
    double tokensPerSecond = -1.0;
    qint64 workingDurationMs = -1;
    QVector<ImageAttachment> images;
    QVector<FileAttachment> files;
    QVector<ToolCall> toolCalls;
    QString toolCallId;
    QString toolName;
};

// Snapshot of one finished (or failed) assistant stream. Only completed
// streams are persisted; intermediate token states stay in memory.
struct StreamResult {
    QString messageId;
    QString content;
    QString error; // non-empty when the stream failed
    QStringList reasoningSegments;
    QStringList elementOrder;
    double tokensPerSecond = -1.0; // negative when unknown
    qint64 workingDurationMs = -1;
};

// Converts a stored message row back into a live Message (chat history load
// in the GUI and the CLI).
[[nodiscard]] Message messageFromStored(const StoredMessage &stored);

class ChatDatabase {
public:
    ChatDatabase();
    ~ChatDatabase();

    ChatDatabase(const ChatDatabase &) = delete;
    ChatDatabase &operator=(const ChatDatabase &) = delete;
    ChatDatabase(ChatDatabase &&) = delete;
    ChatDatabase &operator=(ChatDatabase &&) = delete;

    [[nodiscard]] bool open(const QString &filePath);
    [[nodiscard]] bool isOpen() const { return m_database.isOpen(); }
    // The file this connection was opened on; lets long-lived components
    // persist by reopening a fresh connection from the path instead of
    // retaining a pointer to this object (which they could outlive).
    [[nodiscard]] QString filePath() const { return m_database.databaseName(); }
    void close();
    [[nodiscard]] QString lastError() const { return m_lastError; }

    [[nodiscard]] bool setValue(const QString &key, const QString &value);
    [[nodiscard]] QString value(const QString &key, const QString &defaultValue = {}) const;

    void insertBackend(const BackendConfig &config);
    void updateBackend(const BackendConfig &config);
    void deleteBackend(const QString &backendId);
    [[nodiscard]] QVector<BackendConfig> loadBackends() const;

    void insertMcpServer(const McpServerConfig &config);
    void deleteMcpServer(const QString &serverId);
    [[nodiscard]] QVector<McpServerConfig> loadMcpServers() const;

    [[nodiscard]] QStringList sessionIds() const;
    // Sessions ordered by last activity, newest first. With limit >= 0 only
    // that many rows starting at offset are returned (paginated loading);
    // the default loads all sessions.
    [[nodiscard]] QVector<StoredSession> loadSessions(int limit = -1, int offset = 0) const;
    // Sessions whose last activity is at or after the given timestamp
    // (seconds since epoch), newest first. Used to load only the current
    // day's chats synchronously at startup.
    [[nodiscard]] QVector<StoredSession> loadSessionsActiveSince(qint64 timestamp) const;
    // Total number of rows in the sessions table (for paginated loading).
    [[nodiscard]] int sessionCount() const;
    [[nodiscard]] QVector<StoredModelUsage> frequentlyUsedModels() const;
    bool insertSession(const ChatSession &session);
    bool updateSession(const ChatSession &session);
    // Persists only the unsent composer draft of a session (lightweight
    // update for the debounced composer-text writes).
    bool setSessionDraft(const QString &sessionId, const QString &draft);
    // Marks a session pinned/unpinned (sidebar "Pinned" section).
    bool setSessionPinned(const QString &sessionId, bool pinned);
    // Marks a session as deleted (moved to the sidebar's "Deleted" section)
    // or restores it (invalid date clears the marker).
    bool setSessionDeletedAt(const QString &sessionId, const QDateTime &deletedAt);
    // Assigns a session to a topic (empty topicId removes it from its topic).
    bool setSessionTopic(const QString &sessionId, const QString &topicId);
    // Topics (sidebar "Topic" section), ordered by creation.
    [[nodiscard]] QVector<StoredTopic> loadTopics() const;
    [[nodiscard]] std::optional<StoredTopic> loadTopic(const QString &topicId) const;
    bool setTopicContext(const QString &topicId, const QString &context);
    bool setTopicDirectories(const QString &topicId, const QVector<TopicDirectory> &directories);
    bool setTopicAttachments(const QString &topicId, const QVector<ImageAttachment> &images,
                             const QVector<FileAttachment> &files);
    bool insertTopic(const QString &topicId, const QString &name);
    bool renameTopic(const QString &topicId, const QString &name);
    // Deletes a topic; chats that were in it lose their topic assignment.
    bool deleteTopic(const QString &topicId);
    // Permanently removes all sessions deleted before the cutoff; returns
    // the number of removed rows.
    int deleteSessionsDeletedBefore(const QDateTime &cutoff);
    bool deleteSession(const QString &sessionId);
    // Deletes the given messages of a session (attachments first); used when
    // a user message is edited and the tail of the history is resent.
    bool deleteMessagesFrom(const QString &sessionId, const QStringList &messageIds);
    bool insertMessage(const QString &sessionId, const QString &messageId, const QString &role,
                       const QString &content, const QDateTime &timestamp,
                       const QVector<ImageAttachment> &images = {},
                       const QVector<FileAttachment> &files = {},
                       const QVector<ToolCall> &toolCalls = {},
                       const QStringList &reasoningSegments = {},
                       const QStringList &elementOrder = {}, qint64 workingDurationMs = -1,
                       const QString &toolCallId = {}, const QString &toolName = {});
    bool updateMessage(const QString &messageId, const QString &content, bool streaming);
    // Stores the message's thinking phases without touching the visible
    // content (the reasoning stream runs before the answer). Segments are
    // persisted as a JSON array in the reasoning column.
    bool setReasoning(const QString &messageId, const QStringList &reasoningSegments);
    // Stores the message's element order (thinking/tool tokens) without
    // touching the reasoning text or visible content.
    bool setElementOrder(const QString &messageId, const QStringList &elementOrder);
    // Marks one tool call of an assistant message finished and stores its
    // result text (empty for still-running calls).
    bool updateToolCallStatus(const QString &messageId, const QString &toolCallId,
                              ToolCallStatus status, const QString &result);
    bool setThroughput(const QString &messageId, double tokensPerSecond);
    bool setWorkingDuration(const QString &messageId, qint64 durationMs);
    bool failMessage(const QString &messageId, const QString &error);

    [[nodiscard]] QString sessionTitle(const QString &sessionId) const;
    [[nodiscard]] QString sessionBackendId(const QString &sessionId) const;
    [[nodiscard]] QString sessionModel(const QString &sessionId) const;
    [[nodiscard]] QVector<StoredMessage> messagesForSession(const QString &sessionId,
                                                            int limit = -1, int offset = 0) const;
    [[nodiscard]] int messageCount(const QString &sessionId) const;

    // Full-text search for the sidebar's chat search: the query is split
    // into whitespace-separated terms and a session matches when every term
    // occurs (case-insensitively) in its title or in any of its message
    // contents. LIKE wildcards in the terms are matched literally. Returns
    // the matching session ids; an empty query matches nothing.
    [[nodiscard]] QSet<QString> searchSessions(const QString &query) const;

    // Persists a finished stream from a thread-pool thread using its own
    // connection to the same file, so the caller's (UI) thread is never
    // blocked by the write. With WAL enabled, the concurrent write does not
    // stall readers on the main connection.
    static void persistStreamResultAsync(const QString &filePath, const StreamResult &result);

    // Runs a raw SQL statement on the database connection (for tests and
    // schema fixes that do not fit the typed API).
    bool executeRaw(const QString &query);
    // Runs a raw SQL query and returns the first column of the first row
    // (for tests and diagnostics, e.g. reading back PRAGMA values).
    [[nodiscard]] QVariant queryScalar(const QString &query) const;

private:
    bool execute(const QString &query, const QVariantList &bindings);
    bool insertImage(const QString &messageId, const ImageAttachment &image);
    bool insertFile(const QString &messageId, const FileAttachment &file);
    void loadAttachmentsFor(QVector<StoredMessage> &messages) const;
    bool loadImageAttachmentsFor(const QStringList &messageIds,
                                 const QHash<QString, StoredMessage *> &byId) const;
    bool loadFileAttachmentsFor(const QStringList &messageIds,
                                const QHash<QString, StoredMessage *> &byId) const;

    QString m_connectionName;
    QSqlDatabase m_database;
    mutable QString m_lastError;
};

} // namespace okapi
