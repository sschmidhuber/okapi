#include "storage/chatdatabase.h"

#include "core/chatsession.h"

#include <algorithm>

#include <QAtomicInt>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSqlError>
#include <QSqlQuery>
#include <QThreadPool>
#include <QVariant>

namespace okapi {

namespace {

constexpr auto kConnectionName = "okapi_chat";
constexpr int kFrequentlyUsedChatLimit = 50;
constexpr int kFrequentlyUsedModelLimit = 5;

QVector<ToolCall> toolCallsFromJson(const QString &json);

int nextConnectionCounter() {
    static QAtomicInt counter = 0;
    return counter.fetchAndAddRelaxed(1);
}

QString inPlaceholders(qsizetype count) {
    QString placeholders;
    for (qsizetype i = 0; i < count; ++i) {
        if (i > 0)
            placeholders += QLatin1Char(',');
        placeholders += QLatin1Char('?');
    }
    return placeholders;
}

// Adds the columns the sessions table gained after its first release; the
// migrations are additive and idempotent, so \p database can be any version.
void migrateSessionColumns(QSqlDatabase &database) {
    QSqlQuery sessionColumns(database);
    if (!sessionColumns.exec(QStringLiteral("PRAGMA table_info(sessions)")))
        return;
    bool hasDraft = false;
    bool hasPinned = false;
    bool hasDeletedAt = false;
    bool hasTopicId = false;
    bool hasTitleUserSet = false;
    while (sessionColumns.next()) {
        const QString column = sessionColumns.value(1).toString();
        if (column == QLatin1String("draft"))
            hasDraft = true;
        else if (column == QLatin1String("pinned"))
            hasPinned = true;
        else if (column == QLatin1String("deleted_at"))
            hasDeletedAt = true;
        else if (column == QLatin1String("topic_id"))
            hasTopicId = true;
        else if (column == QLatin1String("title_user_set"))
            hasTitleUserSet = true;
    }
    if (!hasDraft)
        sessionColumns.exec(QStringLiteral("ALTER TABLE sessions ADD COLUMN draft TEXT NOT "
                                           "NULL DEFAULT ''"));
    if (!hasPinned)
        sessionColumns.exec(QStringLiteral("ALTER TABLE sessions ADD COLUMN pinned INTEGER "
                                           "NOT NULL DEFAULT 0"));
    if (!hasDeletedAt)
        sessionColumns.exec(QStringLiteral("ALTER TABLE sessions ADD COLUMN deleted_at INTEGER "
                                           "NOT NULL DEFAULT 0"));
    if (!hasTopicId)
        sessionColumns.exec(QStringLiteral("ALTER TABLE sessions ADD COLUMN topic_id TEXT NOT "
                                           "NULL DEFAULT ''"));
    if (!hasTitleUserSet)
        sessionColumns.exec(QStringLiteral("ALTER TABLE sessions ADD COLUMN title_user_set "
                                           "INTEGER NOT NULL DEFAULT 0"));
}

void migrateTopicColumns(QSqlDatabase &database) {
    QSqlQuery columns(database);
    if (!columns.exec(QStringLiteral("PRAGMA table_info(topics)")))
        return;
    bool hasContext = false;
    while (columns.next()) {
        if (columns.value(1).toString() == QLatin1String("context"))
            hasContext = true;
    }
    if (!hasContext)
        columns.exec(QStringLiteral("ALTER TABLE topics ADD COLUMN context TEXT NOT NULL "
                                    "DEFAULT ''"));
}

qsizetype findPendingToolCall(const QVector<ToolCall> &calls, const QSet<QString> &assignedCallIds,
                              const QString &result) {
    qsizetype fallback = -1;
    for (qsizetype i = 0; i < calls.size(); ++i) {
        const auto &call = calls.at(i);
        if (call.id.isEmpty() || assignedCallIds.contains(call.id))
            continue;
        if (fallback < 0)
            fallback = i;
        if (call.result == result)
            return i;
    }
    return fallback;
}

void backfillToolResultMetadata(QSqlDatabase &database) {
    struct Row {
        QString id;
        QString sessionId;
        QString role;
        QString content;
        QString toolCalls;
        QString toolCallId;
    };

    QSqlQuery query(database);
    if (!query.exec(QStringLiteral("SELECT id, session_id, role, content, tool_calls, tool_call_id "
                                   "FROM messages ORDER BY session_id, position ASC")))
        return;
    QVector<Row> rows;
    while (query.next()) {
        rows.push_back({.id = query.value(0).toString(),
                        .sessionId = query.value(1).toString(),
                        .role = query.value(2).toString(),
                        .content = query.value(3).toString(),
                        .toolCalls = query.value(4).toString(),
                        .toolCallId = query.value(5).toString()});
    }
    query.finish();

    QSqlQuery update(database);
    if (!update.prepare(QStringLiteral("UPDATE messages SET tool_call_id = ?, tool_name = ? "
                                       "WHERE id = ? AND tool_call_id = ''")))
        return;
    QString sessionId;
    QVector<ToolCall> pendingCalls;
    QSet<QString> assignedCallIds;
    for (const auto &row : rows) {
        if (row.sessionId != sessionId) {
            sessionId = row.sessionId;
            pendingCalls.clear();
            assignedCallIds.clear();
        }
        if (row.role == QLatin1String("assistant")) {
            pendingCalls = toolCallsFromJson(row.toolCalls);
            assignedCallIds.clear();
            continue;
        }
        if (row.role != QLatin1String("tool")) {
            pendingCalls.clear();
            assignedCallIds.clear();
            continue;
        }
        if (!row.toolCallId.isEmpty()) {
            assignedCallIds.insert(row.toolCallId);
            continue;
        }

        const qsizetype match = findPendingToolCall(pendingCalls, assignedCallIds, row.content);
        if (match < 0)
            continue;
        const auto &call = pendingCalls.at(match);
        assignedCallIds.insert(call.id);
        update.bindValue(0, call.id);
        update.bindValue(1, call.name);
        update.bindValue(2, row.id);
        update.exec();
    }
}

void migrateMessageColumns(QSqlDatabase &database) {
    QSqlQuery columns(database);
    if (!columns.exec(QStringLiteral("PRAGMA table_info(messages)")))
        return;
    bool hasWorkingDuration = false;
    bool hasToolCallId = false;
    bool hasToolName = false;
    while (columns.next()) {
        const QString column = columns.value(1).toString();
        if (column == QLatin1String("working_duration_ms"))
            hasWorkingDuration = true;
        else if (column == QLatin1String("tool_call_id"))
            hasToolCallId = true;
        else if (column == QLatin1String("tool_name"))
            hasToolName = true;
    }
    if (!hasWorkingDuration)
        columns.exec(QStringLiteral("ALTER TABLE messages ADD COLUMN working_duration_ms INTEGER "
                                    "NOT NULL DEFAULT -1"));
    if (!hasToolCallId)
        columns.exec(QStringLiteral("ALTER TABLE messages ADD COLUMN tool_call_id TEXT NOT NULL "
                                    "DEFAULT ''"));
    if (!hasToolName)
        columns.exec(QStringLiteral("ALTER TABLE messages ADD COLUMN tool_name TEXT NOT NULL "
                                    "DEFAULT ''"));
    if (!hasToolCallId || !hasToolName)
        backfillToolResultMetadata(database);
}

void createTables(QSqlDatabase &database) {
    QSqlQuery query(database);
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS backends ("
                              "id TEXT PRIMARY KEY NOT NULL, "
                              "name TEXT NOT NULL, "
                              "kind TEXT NOT NULL, "
                              "base_url TEXT NOT NULL DEFAULT '', "
                              "api_key TEXT NOT NULL DEFAULT '', "
                              "default_model TEXT NOT NULL DEFAULT '', "
                              "enabled INTEGER NOT NULL DEFAULT 1, "
                              "context_window INTEGER NOT NULL DEFAULT 8192)"));
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS settings ("
                              "key TEXT PRIMARY KEY NOT NULL, value TEXT NOT NULL)"));
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS sessions ("
                              "id TEXT PRIMARY KEY NOT NULL, "
                              "title TEXT NOT NULL, "
                              "backend_id TEXT NOT NULL, "
                              "model TEXT, "
                              "created_at INTEGER NOT NULL, "
                              "last_activity_at INTEGER NOT NULL DEFAULT 0, "
                              "draft TEXT NOT NULL DEFAULT '', "
                              "pinned INTEGER NOT NULL DEFAULT 0, "
                              "deleted_at INTEGER NOT NULL DEFAULT 0, "
                              "topic_id TEXT NOT NULL DEFAULT '', "
                              "title_user_set INTEGER NOT NULL DEFAULT 0)"));
    migrateSessionColumns(database);
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS topics ("
                              "id TEXT PRIMARY KEY NOT NULL, "
                              "name TEXT NOT NULL, "
                              "position INTEGER NOT NULL DEFAULT 0, "
                              "context TEXT NOT NULL DEFAULT '')"));
    migrateTopicColumns(database);
    query.exec(
        QStringLiteral("CREATE TABLE IF NOT EXISTS messages ("
                       "id TEXT PRIMARY KEY NOT NULL, "
                       "session_id TEXT NOT NULL, "
                       "role TEXT NOT NULL, "
                       "content TEXT NOT NULL, "
                       "streaming INTEGER NOT NULL DEFAULT 0, "
                       "tokens_per_second REAL NOT NULL DEFAULT -1, "
                       "error TEXT NOT NULL DEFAULT '', "
                       "timestamp INTEGER NOT NULL, "
                       "position INTEGER NOT NULL, "
                       "tool_calls TEXT NOT NULL DEFAULT '[]', "
                       "reasoning TEXT NOT NULL DEFAULT '', "
                       "element_order TEXT NOT NULL DEFAULT '', "
                       "working_duration_ms INTEGER NOT NULL DEFAULT -1, "
                       "tool_call_id TEXT NOT NULL DEFAULT '', "
                       "tool_name TEXT NOT NULL DEFAULT '', "
                       "FOREIGN KEY (session_id) REFERENCES sessions (id) ON DELETE CASCADE)"));
    migrateMessageColumns(database);
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS mcp_servers ("
                              "id TEXT PRIMARY KEY NOT NULL, "
                              "name TEXT NOT NULL, "
                              "transport TEXT NOT NULL DEFAULT 'http', "
                              "url TEXT NOT NULL DEFAULT '', "
                              "command TEXT NOT NULL DEFAULT '', "
                              "arguments TEXT NOT NULL DEFAULT '', "
                              "environment TEXT NOT NULL DEFAULT '', "
                              "headers TEXT NOT NULL DEFAULT '', "
                              "api_key TEXT NOT NULL DEFAULT '', "
                              "default_permission TEXT NOT NULL DEFAULT 'ask', "
                              "tool_permissions TEXT NOT NULL DEFAULT '{}', "
                              "enabled INTEGER NOT NULL DEFAULT 1)"));
    // Migration for databases created before the api_key column existed.
    QSqlQuery columns(database);
    if (columns.exec(QStringLiteral("PRAGMA table_info(mcp_servers)"))) {
        bool hasApiKey = false;
        while (columns.next()) {
            if (columns.value(1).toString() == QLatin1String("api_key"))
                hasApiKey = true;
        }
        if (!hasApiKey)
            columns.exec(QStringLiteral("ALTER TABLE mcp_servers ADD COLUMN api_key TEXT NOT NULL "
                                        "DEFAULT ''"));
    }
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS message_images ("
                              "id TEXT PRIMARY KEY NOT NULL, "
                              "message_id TEXT NOT NULL, "
                              "mime_type TEXT NOT NULL, "
                              "file_name TEXT NOT NULL DEFAULT '', "
                              "source_path TEXT NOT NULL DEFAULT '', "
                              "width INTEGER NOT NULL DEFAULT 0, "
                              "height INTEGER NOT NULL DEFAULT 0, "
                              "resized INTEGER NOT NULL DEFAULT 0, "
                              "data BLOB NOT NULL, "
                              "position INTEGER NOT NULL DEFAULT 0, "
                              "FOREIGN KEY (message_id) REFERENCES messages (id) "
                              "ON DELETE CASCADE)"));
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS message_files ("
                              "id TEXT PRIMARY KEY NOT NULL, "
                              "message_id TEXT NOT NULL, "
                              "file_name TEXT NOT NULL, "
                              "mime_type TEXT NOT NULL DEFAULT '', "
                              "source_path TEXT NOT NULL DEFAULT '', "
                              "thumbnail BLOB, "
                              "extracted_text TEXT NOT NULL DEFAULT '', "
                              "position INTEGER NOT NULL DEFAULT 0, "
                              "FOREIGN KEY (message_id) REFERENCES messages (id) "
                              "ON DELETE CASCADE)"));
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS topic_directories ("
                              "topic_id TEXT NOT NULL, "
                              "path TEXT NOT NULL, "
                              "hint TEXT NOT NULL DEFAULT '', "
                              "position INTEGER NOT NULL DEFAULT 0, "
                              "PRIMARY KEY (topic_id, path), "
                              "FOREIGN KEY (topic_id) REFERENCES topics (id) "
                              "ON DELETE CASCADE)"));
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS topic_images ("
                              "id TEXT PRIMARY KEY NOT NULL, "
                              "topic_id TEXT NOT NULL, "
                              "mime_type TEXT NOT NULL, "
                              "file_name TEXT NOT NULL DEFAULT '', "
                              "source_path TEXT NOT NULL DEFAULT '', "
                              "width INTEGER NOT NULL DEFAULT 0, "
                              "height INTEGER NOT NULL DEFAULT 0, "
                              "resized INTEGER NOT NULL DEFAULT 0, "
                              "data BLOB NOT NULL, "
                              "position INTEGER NOT NULL DEFAULT 0, "
                              "FOREIGN KEY (topic_id) REFERENCES topics (id) "
                              "ON DELETE CASCADE)"));
    query.exec(QStringLiteral("CREATE TABLE IF NOT EXISTS topic_files ("
                              "id TEXT PRIMARY KEY NOT NULL, "
                              "topic_id TEXT NOT NULL, "
                              "file_name TEXT NOT NULL, "
                              "mime_type TEXT NOT NULL DEFAULT '', "
                              "source_path TEXT NOT NULL DEFAULT '', "
                              "thumbnail BLOB, "
                              "extracted_text TEXT NOT NULL DEFAULT '', "
                              "position INTEGER NOT NULL DEFAULT 0, "
                              "FOREIGN KEY (topic_id) REFERENCES topics (id) "
                              "ON DELETE CASCADE)"));
    // Indexes for the queries issued during startup and chat browsing. Without
    // these every list/load does a full table scan, which becomes noticeable
    // once the database holds many sessions or messages.
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_messages_session_position "
                              "ON messages (session_id, position)"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_sessions_last_activity "
                              "ON sessions (last_activity_at DESC, created_at DESC)"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_sessions_deleted_at "
                              "ON sessions (deleted_at)"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_message_images_message_position "
                              "ON message_images (message_id, position)"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_message_files_message_position "
                              "ON message_files (message_id, position)"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_topic_directories_position "
                              "ON topic_directories (topic_id, position)"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_topic_images_position "
                              "ON topic_images (topic_id, position)"));
    query.exec(QStringLiteral("CREATE INDEX IF NOT EXISTS idx_topic_files_position "
                              "ON topic_files (topic_id, position)"));
}

} // namespace

ChatDatabase::ChatDatabase()
    : m_connectionName(QString::fromLatin1(kConnectionName) + QLatin1Char('-') +
                       QString::number(nextConnectionCounter())) {}

ChatDatabase::~ChatDatabase() {
    close();
}

bool ChatDatabase::open(const QString &filePath) {
    close();
    if (QSqlDatabase::contains(m_connectionName))
        QSqlDatabase::removeDatabase(m_connectionName);
    m_database = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), m_connectionName);
    m_database.setDatabaseName(filePath);
    if (!m_database.open()) {
        m_lastError = m_database.lastError().text();
        return false;
    }
    QSqlQuery pragma(m_database);
    pragma.exec(QStringLiteral("PRAGMA foreign_keys = ON"));
    pragma.exec(QStringLiteral("PRAGMA journal_mode = WAL"));
    pragma.exec(QStringLiteral("PRAGMA synchronous = NORMAL"));
    createTables(m_database);
    return true;
}

void ChatDatabase::close() {
    if (!m_database.isValid())
        return;
    if (m_database.isOpen())
        m_database.close();
    m_lastError.clear();
    const QString name = m_connectionName;
    m_database = QSqlDatabase();
    QSqlDatabase::removeDatabase(name);
}

namespace {

Role roleFromName(const QString &name) {
    if (name == QLatin1String("system"))
        return Role::System;
    if (name == QLatin1String("assistant"))
        return Role::Assistant;
    if (name == QLatin1String("tool"))
        return Role::Tool;
    return Role::User;
}

} // namespace

Message messageFromStored(const StoredMessage &stored) {
    Message message;
    message.id = QUuid(stored.id);
    message.role = roleFromName(stored.role);
    message.content = stored.content;
    message.reasoningSegments = stored.reasoningSegments;
    message.elementOrder = stored.elementOrder;
    message.timestamp = stored.timestamp;
    message.streaming = false;
    message.error = stored.error;
    message.tokensPerSecond = stored.tokensPerSecond;
    message.workingDurationMs = stored.workingDurationMs;
    message.images = stored.images;
    message.files = stored.files;
    message.toolCalls = stored.toolCalls;
    message.toolCallId = stored.toolCallId;
    message.toolName = stored.toolName;
    return message;
}

void ChatDatabase::persistStreamResultAsync(const QString &filePath, const StreamResult &result) {
    QThreadPool::globalInstance()->start([filePath, result]() {
        ChatDatabase db;
        if (!db.open(filePath))
            return;
        if (!result.error.isEmpty()) {
            db.failMessage(result.messageId, result.error);
            if (result.workingDurationMs >= 0)
                db.setWorkingDuration(result.messageId, result.workingDurationMs);
            return;
        }
        db.updateMessage(result.messageId, result.content, false);
        if (!result.reasoningSegments.isEmpty())
            db.setReasoning(result.messageId, result.reasoningSegments);
        if (!result.elementOrder.isEmpty())
            db.setElementOrder(result.messageId, result.elementOrder);
        if (result.tokensPerSecond > 0.0)
            db.setThroughput(result.messageId, result.tokensPerSecond);
        if (result.workingDurationMs >= 0)
            db.setWorkingDuration(result.messageId, result.workingDurationMs);
    });
}

bool ChatDatabase::executeRaw(const QString &query) {
    QSqlQuery statement(m_database);
    if (!statement.exec(query)) {
        m_lastError = statement.lastError().text();
        return false;
    }
    return true;
}

QVariant ChatDatabase::queryScalar(const QString &query) const {
    QSqlQuery statement(m_database);
    if (!statement.exec(query) || !statement.next()) {
        m_lastError = statement.lastError().text();
        return {};
    }
    return statement.value(0);
}

bool ChatDatabase::execute(const QString &query, const QVariantList &bindings) {
    QSqlQuery statement(m_database);
    statement.prepare(query);
    for (const auto &binding : bindings)
        statement.addBindValue(binding);
    if (!statement.exec()) {
        m_lastError = statement.lastError().text();
        return false;
    }
    return true;
}

bool ChatDatabase::setValue(const QString &key, const QString &value) {
    return execute(QStringLiteral("INSERT INTO settings (key, value) VALUES (?, ?) "
                                  "ON CONFLICT (key) DO UPDATE SET value = excluded.value"),
                   {key, value});
}

QString ChatDatabase::value(const QString &key, const QString &defaultValue) const {
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT value FROM settings WHERE key = ?"));
    query.addBindValue(key);
    if (!query.exec() || !query.next())
        return defaultValue;
    return query.value(0).toString();
}

namespace {

QVariant nullToEmpty(const QString &value) {
    return value.isEmpty() ? QVariant(QStringLiteral("")) : QVariant(value);
}

QString toolCallStatusToString(ToolCallStatus status) {
    switch (status) {
    case ToolCallStatus::Running:
        return QStringLiteral("running");
    case ToolCallStatus::Done:
        return QStringLiteral("done");
    case ToolCallStatus::Failed:
        return QStringLiteral("failed");
    }
    return QStringLiteral("running");
}

ToolCallStatus toolCallStatusFromString(const QString &text) {
    if (text == QLatin1String("done"))
        return ToolCallStatus::Done;
    if (text == QLatin1String("failed"))
        return ToolCallStatus::Failed;
    return ToolCallStatus::Running;
}

QJsonArray toolCallsToJson(const QVector<ToolCall> &toolCalls) {
    QJsonArray array;
    for (const auto &call : toolCalls) {
        array.append(QJsonObject{
            {QStringLiteral("id"), call.id},
            {QStringLiteral("name"), call.name},
            {QStringLiteral("arguments"), call.arguments},
            {QStringLiteral("status"), toolCallStatusToString(call.status)},
            {QStringLiteral("result"), call.result},
        });
    }
    return array;
}

QVector<ToolCall> toolCallsFromJson(const QString &json) {
    QVector<ToolCall> toolCalls;
    const QJsonArray array = QJsonDocument::fromJson(json.toUtf8()).array();
    toolCalls.reserve(array.size());
    for (const auto &value : array) {
        const QJsonObject object = value.toObject();
        ToolCall call;
        call.id = object.value(QStringLiteral("id")).toString();
        call.name = object.value(QStringLiteral("name")).toString();
        call.arguments = object.value(QStringLiteral("arguments")).toObject();
        call.status = toolCallStatusFromString(object.value(QStringLiteral("status")).toString());
        call.result = object.value(QStringLiteral("result")).toString();
        toolCalls.push_back(std::move(call));
    }
    return toolCalls;
}

StoredMessage storedMessageFrom(const QSqlQuery &query) {
    StoredMessage message;
    message.id = query.value(0).toString();
    message.role = query.value(1).toString();
    message.content = query.value(2).toString();
    message.streaming = query.value(3).toInt() != 0;
    message.error = query.value(4).toString();
    message.timestamp = QDateTime::fromSecsSinceEpoch(query.value(5).toLongLong());
    message.tokensPerSecond = query.value(6).toDouble();
    message.toolCalls = toolCallsFromJson(query.value(7).toString());
    const QString rawReasoning = query.value(8).toString();
    if (rawReasoning.startsWith(QLatin1Char('['))) {
        const QJsonArray arr = QJsonDocument::fromJson(rawReasoning.toUtf8()).array();
        for (const auto &value : arr)
            message.reasoningSegments.append(value.toString());
    } else if (!rawReasoning.isEmpty()) {
        message.reasoningSegments.append(rawReasoning); // legacy single string
    }
    const QString rawOrder = query.value(9).toString();
    if (rawOrder.startsWith(QLatin1Char('['))) {
        const QJsonArray orderArr = QJsonDocument::fromJson(rawOrder.toUtf8()).array();
        for (const auto &value : orderArr)
            message.elementOrder.append(value.toString());
    }
    message.workingDurationMs = query.value(10).toLongLong();
    message.toolCallId = query.value(11).toString();
    message.toolName = query.value(12).toString();
    return message;
}

ImageAttachment imageFrom(const QSqlQuery &query) {
    ImageAttachment image;
    image.id = QUuid(query.value(1).toString());
    image.mimeType = query.value(2).toString();
    image.fileName = query.value(3).toString();
    image.sourcePath = query.value(4).toString();
    image.width = query.value(5).toInt();
    image.height = query.value(6).toInt();
    image.resized = query.value(7).toInt() != 0;
    image.data = query.value(8).toByteArray();
    return image;
}

FileAttachment fileFrom(const QSqlQuery &query) {
    FileAttachment file;
    file.id = QUuid(query.value(1).toString());
    file.fileName = query.value(2).toString();
    file.mimeType = query.value(3).toString();
    file.sourcePath = query.value(4).toString();
    file.thumbnail = query.value(5).toByteArray();
    file.extractedText = query.value(6).toString();
    return file;
}

StoredSession storedSessionFrom(const QSqlQuery &query) {
    StoredSession session;
    session.id = query.value(0).toString();
    session.title = query.value(1).toString();
    session.backendId = query.value(2).toString();
    session.model = query.value(3).toString();
    session.createdAt = QDateTime::fromSecsSinceEpoch(query.value(4).toLongLong());
    const qint64 lastActivity = query.value(5).toLongLong();
    session.lastActivityAt =
        lastActivity > 0 ? QDateTime::fromSecsSinceEpoch(lastActivity) : session.createdAt;
    session.draft = query.value(6).toString();
    session.pinned = query.value(7).toInt() != 0;
    const qint64 deletedAt = query.value(8).toLongLong();
    if (deletedAt > 0)
        session.deletedAt = QDateTime::fromSecsSinceEpoch(deletedAt);
    session.topicId = query.value(9).toString();
    session.titleUserSet = query.value(10).toInt() != 0;
    return session;
}

} // namespace

QStringList ChatDatabase::sessionIds() const {
    QStringList ids;
    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral("SELECT id FROM sessions ORDER BY created_at ASC"))) {
        m_lastError = query.lastError().text();
        return ids;
    }
    while (query.next())
        ids.push_back(query.value(0).toString());
    return ids;
}

int ChatDatabase::sessionCount() const {
    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral("SELECT COUNT(*) FROM sessions"))) {
        m_lastError = query.lastError().text();
        return 0;
    }
    return query.next() ? query.value(0).toInt() : 0;
}

QVector<StoredSession> ChatDatabase::loadSessions(int limit, int offset) const {
    QVector<StoredSession> result;
    QSqlQuery query(m_database);
    bool executed = false;
    if (limit >= 0) {
        query.prepare(QStringLiteral("SELECT id, title, backend_id, model, created_at, "
                                     "last_activity_at, draft, pinned, deleted_at, topic_id, "
                                     "title_user_set FROM sessions "
                                     "ORDER BY last_activity_at DESC, created_at DESC "
                                     "LIMIT ? OFFSET ?"));
        query.addBindValue(limit);
        query.addBindValue(offset);
        executed = query.exec();
    } else {
        executed = query.exec(QStringLiteral("SELECT id, title, backend_id, model, created_at, "
                                             "last_activity_at, draft, pinned, deleted_at, "
                                             "topic_id, title_user_set FROM sessions "
                                             "ORDER BY last_activity_at DESC, created_at DESC"));
    }
    if (!executed) {
        m_lastError = query.lastError().text();
        return result;
    }
    while (query.next())
        result.push_back(storedSessionFrom(query));
    return result;
}

QVector<StoredSession> ChatDatabase::loadSessionsActiveSince(qint64 timestamp) const {
    QVector<StoredSession> result;
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT id, title, backend_id, model, created_at, "
                                 "last_activity_at, draft, pinned, deleted_at, topic_id, "
                                 "title_user_set FROM sessions "
                                 "WHERE last_activity_at >= ? "
                                 "ORDER BY last_activity_at DESC, created_at DESC"));
    query.addBindValue(timestamp);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return result;
    }
    while (query.next())
        result.push_back(storedSessionFrom(query));
    return result;
}

QVector<StoredModelUsage> ChatDatabase::frequentlyUsedModels() const {
    QVector<StoredModelUsage> result;
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral(
        "WITH recent_sessions AS ("
        "SELECT TRIM(backend_id, '{}') AS backend_id, model, "
        "COALESCE(NULLIF(last_activity_at, 0), created_at) AS activity_at, created_at, id "
        "FROM sessions WHERE deleted_at = 0 "
        "ORDER BY activity_at DESC, created_at DESC, id DESC LIMIT ?"
        ") "
        "SELECT recent_sessions.backend_id, TRIM(recent_sessions.model), "
        "COUNT(*) AS chat_count, MAX(recent_sessions.activity_at) AS last_activity "
        "FROM recent_sessions "
        "JOIN backends ON TRIM(backends.id, '{}') = recent_sessions.backend_id "
        "WHERE recent_sessions.model IS NOT NULL AND TRIM(recent_sessions.model) <> '' "
        "GROUP BY recent_sessions.backend_id, TRIM(recent_sessions.model) "
        "ORDER BY chat_count DESC, last_activity DESC, "
        "TRIM(recent_sessions.model) COLLATE NOCASE ASC, recent_sessions.backend_id ASC "
        "LIMIT ?"));
    query.addBindValue(kFrequentlyUsedChatLimit);
    query.addBindValue(kFrequentlyUsedModelLimit);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return result;
    }
    while (query.next()) {
        StoredModelUsage usage;
        usage.backendId = query.value(0).toString();
        usage.model = query.value(1).toString();
        usage.chatCount = query.value(2).toInt();
        usage.lastActivityAt = QDateTime::fromSecsSinceEpoch(query.value(3).toLongLong());
        result.push_back(std::move(usage));
    }
    return result;
}

bool ChatDatabase::insertSession(const ChatSession &session) {
    const qint64 createdAt = session.createdAt().isValid()
                                 ? session.createdAt().toSecsSinceEpoch()
                                 : QDateTime::currentDateTime().toSecsSinceEpoch();
    const qint64 lastActivity = session.lastActivityAt().isValid()
                                    ? session.lastActivityAt().toSecsSinceEpoch()
                                    : createdAt;
    return execute(QStringLiteral("INSERT INTO sessions (id, title, backend_id, model, "
                                  "created_at, last_activity_at, draft, pinned, deleted_at, "
                                  "topic_id, title_user_set) "
                                  "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
                                  "ON CONFLICT (id) DO UPDATE SET title = excluded.title, "
                                  "backend_id = excluded.backend_id, model = excluded.model, "
                                  "created_at = excluded.created_at, "
                                  "last_activity_at = excluded.last_activity_at, "
                                  "draft = excluded.draft, pinned = excluded.pinned, "
                                  "deleted_at = excluded.deleted_at, "
                                  "topic_id = excluded.topic_id, "
                                  "title_user_set = excluded.title_user_set"),
                   {
                       session.id().toString(QUuid::WithoutBraces),
                       session.title(),
                       session.backendId(),
                       session.model(),
                       createdAt,
                       lastActivity,
                       session.draft(),
                       session.pinned() ? 1 : 0,
                       session.deletedAt().isValid() ? session.deletedAt().toSecsSinceEpoch() : 0,
                       session.topicId(),
                       session.titleUserSet() ? 1 : 0,
                   });
}

bool ChatDatabase::updateSession(const ChatSession &session) {
    return execute(QStringLiteral("UPDATE sessions SET title = ?, backend_id = ?, model = ?, "
                                  "last_activity_at = ?, draft = ?, pinned = ?, deleted_at = ?, "
                                  "topic_id = ?, title_user_set = ? "
                                  "WHERE id = ?"),
                   {
                       session.title(),
                       session.backendId(),
                       session.model(),
                       session.lastActivityAt().isValid()
                           ? session.lastActivityAt().toSecsSinceEpoch()
                           : QDateTime::currentDateTime().toSecsSinceEpoch(),
                       session.draft(),
                       session.pinned() ? 1 : 0,
                       session.deletedAt().isValid() ? session.deletedAt().toSecsSinceEpoch() : 0,
                       session.topicId(),
                       session.titleUserSet() ? 1 : 0,
                       session.id().toString(QUuid::WithoutBraces),
                   });
}

bool ChatDatabase::setSessionPinned(const QString &sessionId, bool pinned) {
    return execute(QStringLiteral("UPDATE sessions SET pinned = ? WHERE id = ?"),
                   {pinned ? 1 : 0, sessionId});
}

bool ChatDatabase::setSessionDeletedAt(const QString &sessionId, const QDateTime &deletedAt) {
    return execute(QStringLiteral("UPDATE sessions SET deleted_at = ? WHERE id = ?"),
                   {deletedAt.isValid() ? deletedAt.toSecsSinceEpoch() : 0, sessionId});
}

bool ChatDatabase::setSessionTopic(const QString &sessionId, const QString &topicId) {
    // A null QString would bind as SQL NULL and violate NOT NULL.
    return execute(QStringLiteral("UPDATE sessions SET topic_id = ? WHERE id = ?"),
                   {topicId.isNull() ? QStringLiteral("") : topicId, sessionId});
}

QVector<StoredTopic> ChatDatabase::loadTopics() const {
    QVector<StoredTopic> result;
    QSqlQuery query(m_database);
    if (!query.exec(
            QStringLiteral("SELECT id, name FROM topics ORDER BY position ASC, rowid ASC"))) {
        m_lastError = query.lastError().text();
        return result;
    }
    while (query.next()) {
        StoredTopic topic;
        topic.id = query.value(0).toString();
        topic.name = query.value(1).toString();
        result.push_back(std::move(topic));
    }
    return result;
}

std::optional<StoredTopic> ChatDatabase::loadTopic(const QString &topicId) const {
    QSqlQuery query(m_database);
    if (!query.prepare(QStringLiteral("SELECT id, name, context FROM topics WHERE id = ?"))) {
        m_lastError = query.lastError().text();
        return std::nullopt;
    }
    query.addBindValue(topicId);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return std::nullopt;
    }
    if (!query.next())
        return std::nullopt;
    StoredTopic topic;
    topic.id = query.value(0).toString();
    topic.name = query.value(1).toString();
    topic.context = query.value(2).toString();
    query.finish();

    if (!query.prepare(QStringLiteral("SELECT path, hint FROM topic_directories "
                                      "WHERE topic_id = ? ORDER BY position ASC"))) {
        m_lastError = query.lastError().text();
        return std::nullopt;
    }
    query.addBindValue(topicId);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return std::nullopt;
    }
    while (query.next())
        topic.directories.push_back(
            {.path = query.value(0).toString(), .hint = query.value(1).toString()});
    query.finish();

    if (!query.prepare(QStringLiteral("SELECT topic_id, id, mime_type, file_name, source_path, "
                                      "width, height, resized, data FROM topic_images "
                                      "WHERE topic_id = ? ORDER BY position ASC"))) {
        m_lastError = query.lastError().text();
        return std::nullopt;
    }
    query.addBindValue(topicId);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return std::nullopt;
    }
    while (query.next())
        topic.images.push_back(imageFrom(query));
    query.finish();

    if (!query.prepare(QStringLiteral("SELECT topic_id, id, file_name, mime_type, source_path, "
                                      "thumbnail, extracted_text FROM topic_files "
                                      "WHERE topic_id = ? ORDER BY position ASC"))) {
        m_lastError = query.lastError().text();
        return std::nullopt;
    }
    query.addBindValue(topicId);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return std::nullopt;
    }
    while (query.next())
        topic.files.push_back(fileFrom(query));
    return topic;
}

bool ChatDatabase::setTopicContext(const QString &topicId, const QString &context) {
    return execute(QStringLiteral("UPDATE topics SET context = ? WHERE id = ?"),
                   {nullToEmpty(context), topicId});
}

bool ChatDatabase::setTopicDirectories(const QString &topicId,
                                       const QVector<TopicDirectory> &directories) {
    if (!m_database.transaction()) {
        m_lastError = m_database.lastError().text();
        return false;
    }
    if (!execute(QStringLiteral("DELETE FROM topic_directories WHERE topic_id = ?"), {topicId})) {
        m_database.rollback();
        return false;
    }
    QSqlQuery query(m_database);
    if (!query.prepare(QStringLiteral("INSERT INTO topic_directories "
                                      "(topic_id, path, hint, position) VALUES (?, ?, ?, ?)"))) {
        m_lastError = query.lastError().text();
        m_database.rollback();
        return false;
    }
    for (qsizetype i = 0; i < directories.size(); ++i) {
        query.bindValue(0, topicId);
        query.bindValue(1, nullToEmpty(directories.at(i).path));
        query.bindValue(2, nullToEmpty(directories.at(i).hint));
        query.bindValue(3, static_cast<int>(i));
        if (!query.exec()) {
            m_lastError = query.lastError().text();
            m_database.rollback();
            return false;
        }
    }
    if (!m_database.commit()) {
        m_lastError = m_database.lastError().text();
        m_database.rollback();
        return false;
    }
    return true;
}

bool ChatDatabase::setTopicAttachments(const QString &topicId,
                                       const QVector<ImageAttachment> &images,
                                       const QVector<FileAttachment> &files) {
    if (!m_database.transaction()) {
        m_lastError = m_database.lastError().text();
        return false;
    }
    if (!execute(QStringLiteral("DELETE FROM topic_images WHERE topic_id = ?"), {topicId}) ||
        !execute(QStringLiteral("DELETE FROM topic_files WHERE topic_id = ?"), {topicId})) {
        m_database.rollback();
        return false;
    }

    QSqlQuery imageQuery(m_database);
    if (!imageQuery.prepare(QStringLiteral(
            "INSERT INTO topic_images (id, topic_id, mime_type, file_name, source_path, "
            "width, height, resized, data, position) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)"))) {
        m_lastError = imageQuery.lastError().text();
        m_database.rollback();
        return false;
    }
    for (qsizetype i = 0; i < images.size(); ++i) {
        const ImageAttachment &image = images.at(i);
        imageQuery.bindValue(0, image.id.toString(QUuid::WithoutBraces));
        imageQuery.bindValue(1, topicId);
        imageQuery.bindValue(2, nullToEmpty(image.mimeType));
        imageQuery.bindValue(3, nullToEmpty(image.fileName));
        imageQuery.bindValue(4, nullToEmpty(image.sourcePath));
        imageQuery.bindValue(5, image.width);
        imageQuery.bindValue(6, image.height);
        imageQuery.bindValue(7, image.resized ? 1 : 0);
        imageQuery.bindValue(8, image.data);
        imageQuery.bindValue(9, static_cast<int>(i));
        if (!imageQuery.exec()) {
            m_lastError = imageQuery.lastError().text();
            m_database.rollback();
            return false;
        }
    }

    QSqlQuery fileQuery(m_database);
    if (!fileQuery.prepare(QStringLiteral(
            "INSERT INTO topic_files (id, topic_id, file_name, mime_type, source_path, "
            "thumbnail, extracted_text, position) VALUES (?, ?, ?, ?, ?, ?, ?, ?)"))) {
        m_lastError = fileQuery.lastError().text();
        m_database.rollback();
        return false;
    }
    for (qsizetype i = 0; i < files.size(); ++i) {
        const FileAttachment &file = files.at(i);
        fileQuery.bindValue(0, file.id.toString(QUuid::WithoutBraces));
        fileQuery.bindValue(1, topicId);
        fileQuery.bindValue(2, nullToEmpty(file.fileName));
        fileQuery.bindValue(3, nullToEmpty(file.mimeType));
        fileQuery.bindValue(4, nullToEmpty(file.sourcePath));
        fileQuery.bindValue(5, file.thumbnail);
        fileQuery.bindValue(6, nullToEmpty(file.extractedText));
        fileQuery.bindValue(7, static_cast<int>(i));
        if (!fileQuery.exec()) {
            m_lastError = fileQuery.lastError().text();
            m_database.rollback();
            return false;
        }
    }
    if (!m_database.commit()) {
        m_lastError = m_database.lastError().text();
        m_database.rollback();
        return false;
    }
    return true;
}

bool ChatDatabase::insertTopic(const QString &topicId, const QString &name) {
    QSqlQuery query(m_database);
    if (!query.prepare(QStringLiteral("INSERT INTO topics (id, name, position) "
                                      "VALUES (?, ?, (SELECT COALESCE(MAX(position), -1) + 1 FROM "
                                      "topics))"))) {
        m_lastError = query.lastError().text();
        return false;
    }
    query.addBindValue(topicId);
    query.addBindValue(name);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return false;
    }
    return true;
}

bool ChatDatabase::renameTopic(const QString &topicId, const QString &name) {
    return execute(QStringLiteral("UPDATE topics SET name = ? WHERE id = ?"), {name, topicId});
}

bool ChatDatabase::deleteTopic(const QString &topicId) {
    // Chats that were in the topic lose their assignment (they go back to
    // the date-based groups / "Pinned").
    execute(QStringLiteral("UPDATE sessions SET topic_id = '' WHERE topic_id = ?"), {topicId});
    return execute(QStringLiteral("DELETE FROM topics WHERE id = ?"), {topicId});
}

int ChatDatabase::deleteSessionsDeletedBefore(const QDateTime &cutoff) {
    QSqlQuery query(m_database);
    if (!query.prepare(QStringLiteral("SELECT id FROM sessions "
                                      "WHERE deleted_at > 0 AND deleted_at < ?")))
        return 0;
    query.addBindValue(cutoff.toSecsSinceEpoch());
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return 0;
    }
    QStringList ids;
    while (query.next())
        ids.push_back(query.value(0).toString());
    int removed = 0;
    for (const QString &id : ids) {
        if (deleteSession(id))
            ++removed;
    }
    return removed;
}

bool ChatDatabase::setSessionDraft(const QString &sessionId, const QString &draft) {
    // A null QString would bind as SQL NULL and violate NOT NULL.
    return execute(QStringLiteral("UPDATE sessions SET draft = ? WHERE id = ?"),
                   {draft.isNull() ? QStringLiteral("") : draft, sessionId});
}

bool ChatDatabase::deleteSession(const QString &sessionId) {
    execute(QStringLiteral("DELETE FROM message_images WHERE message_id IN "
                           "(SELECT id FROM messages WHERE session_id = ?)"),
            {sessionId});
    execute(QStringLiteral("DELETE FROM message_files WHERE message_id IN "
                           "(SELECT id FROM messages WHERE session_id = ?)"),
            {sessionId});
    execute(QStringLiteral("DELETE FROM messages WHERE session_id = ?"), {sessionId});
    return execute(QStringLiteral("DELETE FROM sessions WHERE id = ?"), {sessionId});
}

bool ChatDatabase::deleteMessagesFrom(const QString &sessionId, const QStringList &messageIds) {
    if (messageIds.isEmpty())
        return true;
    QString placeholders;
    for (int i = 0; i < messageIds.size(); ++i)
        placeholders += (i > 0 ? QStringLiteral(",?") : QStringLiteral("?"));
    const QString where = QStringLiteral("session_id = ? AND id IN (%1)").arg(placeholders);
    QVariantList bindings;
    bindings << sessionId;
    for (const auto &id : messageIds)
        bindings << id;
    // Attachments reference the messages; delete them first.
    execute(QStringLiteral("DELETE FROM message_images WHERE message_id IN "
                           "(SELECT id FROM messages WHERE %1)")
                .arg(where),
            bindings);
    execute(QStringLiteral("DELETE FROM message_files WHERE message_id IN "
                           "(SELECT id FROM messages WHERE %1)")
                .arg(where),
            bindings);
    return execute(QStringLiteral("DELETE FROM messages WHERE %1").arg(where), bindings);
}

int ChatDatabase::messageCount(const QString &sessionId) const {
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT COUNT(*) FROM messages WHERE session_id = ?"));
    query.addBindValue(sessionId);
    if (!query.exec() || !query.next()) {
        m_lastError = query.lastError().text();
        return 0;
    }
    return query.value(0).toInt();
}

QSet<QString> ChatDatabase::searchSessions(const QString &query) const {
    QSet<QString> result;
    const QStringList terms = query.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (terms.isEmpty())
        return result;
    // Escape LIKE wildcards so the terms match literally; lower() on both
    // sides makes the match case-insensitive (ASCII).
    const auto likePattern = [](const QString &term) {
        QString escaped = term;
        escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"))
            .replace(QLatin1Char('%'), QStringLiteral("\\%"))
            .replace(QLatin1Char('_'), QStringLiteral("\\_"));
        return QStringLiteral("%") + escaped + QStringLiteral("%");
    };
    QStringList conditions;
    QVariantList bindings;
    for (const QString &term : terms) {
        const QString pattern = likePattern(term);
        conditions.append(QStringLiteral("(lower(title) LIKE lower(?) ESCAPE '\\' OR EXISTS "
                                         "(SELECT 1 FROM messages m WHERE m.session_id = "
                                         "sessions.id AND lower(m.content) LIKE lower(?) ESCAPE "
                                         "'\\'))"));
        bindings.append(pattern);
        bindings.append(pattern);
    }
    QSqlQuery statement(m_database);
    statement.prepare(QStringLiteral("SELECT id FROM sessions WHERE ") +
                      conditions.join(QStringLiteral(" AND ")));
    for (const QVariant &binding : bindings)
        statement.addBindValue(binding);
    if (!statement.exec()) {
        m_lastError = statement.lastError().text();
        return result;
    }
    while (statement.next())
        result.insert(statement.value(0).toString());
    return result;
}

void ChatDatabase::insertBackend(const BackendConfig &config) {
    execute(QStringLiteral("INSERT INTO backends (id, name, kind, base_url, api_key, "
                           "default_model, enabled, context_window) "
                           "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
                           "ON CONFLICT (id) DO UPDATE SET name = excluded.name, "
                           "kind = excluded.kind, base_url = excluded.base_url, "
                           "api_key = excluded.api_key, "
                           "default_model = excluded.default_model, "
                           "enabled = excluded.enabled, "
                           "context_window = excluded.context_window"),
            {
                config.id.toString(QUuid::WithoutBraces),
                nullToEmpty(config.name),
                BackendConfig::kindKey(config.kind),
                nullToEmpty(config.baseUrl),
                nullToEmpty(config.apiKey),
                nullToEmpty(config.defaultModel),
                config.enabled ? 1 : 0,
                config.contextWindow,
            });
}

void ChatDatabase::updateBackend(const BackendConfig &config) {
    insertBackend(config);
}

void ChatDatabase::deleteBackend(const QString &backendId) {
    execute(QStringLiteral("DELETE FROM backends WHERE id = ?"), {backendId});
}

QVector<BackendConfig> ChatDatabase::loadBackends() const {
    QVector<BackendConfig> result;
    QSqlQuery query(m_database);
    if (!query.exec(QStringLiteral("SELECT id, name, kind, base_url, api_key, default_model, "
                                   "enabled, context_window FROM backends ORDER BY rowid ASC"))) {
        m_lastError = query.lastError().text();
        return result;
    }
    while (query.next()) {
        BackendConfig config;
        config.id = QUuid(query.value(0).toString());
        if (config.id.isNull())
            config.id = QUuid::createUuid();
        config.name = query.value(1).toString();
        config.kind = BackendConfig::kindFromString(query.value(2).toString());
        config.baseUrl = query.value(3).toString();
        if (config.baseUrl.isEmpty())
            config.baseUrl = BackendConfig::defaultBaseUrl(config.kind);
        config.apiKey = query.value(4).toString();
        config.defaultModel = query.value(5).toString();
        config.enabled = query.value(6).toInt() != 0;
        config.contextWindow = qMax(0, query.value(7).toInt());
        result.push_back(std::move(config));
    }
    return result;
}

void ChatDatabase::insertMcpServer(const McpServerConfig &config) {
    execute(
        QStringLiteral("INSERT INTO mcp_servers (id, name, transport, url, command, arguments, "
                       "environment, headers, api_key, default_permission, tool_permissions, "
                       "enabled) "
                       "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
                       "ON CONFLICT (id) DO UPDATE SET name = excluded.name, "
                       "transport = excluded.transport, url = excluded.url, "
                       "command = excluded.command, arguments = excluded.arguments, "
                       "environment = excluded.environment, headers = excluded.headers, "
                       "api_key = excluded.api_key, "
                       "default_permission = excluded.default_permission, "
                       "tool_permissions = excluded.tool_permissions, "
                       "enabled = excluded.enabled"),
        {
            config.id.toString(QUuid::WithoutBraces),
            nullToEmpty(config.name),
            McpServerConfig::transportKey(config.transport),
            nullToEmpty(config.url),
            nullToEmpty(config.command),
            nullToEmpty(config.arguments.join(QLatin1Char('\n'))),
            nullToEmpty(config.environment.join(QLatin1Char('\n'))),
            nullToEmpty(config.headers.join(QLatin1Char('\n'))),
            nullToEmpty(config.apiKey),
            McpServerConfig::permissionKey(config.defaultPermission),
            QString::fromUtf8(QJsonDocument(config.toolPermissions).toJson(QJsonDocument::Compact)),
            config.enabled ? 1 : 0,
        });
}

void ChatDatabase::deleteMcpServer(const QString &serverId) {
    execute(QStringLiteral("DELETE FROM mcp_servers WHERE id = ?"), {serverId});
}

QVector<McpServerConfig> ChatDatabase::loadMcpServers() const {
    QVector<McpServerConfig> result;
    QSqlQuery query(m_database);
    if (!query.exec(
            QStringLiteral("SELECT id, name, transport, url, command, arguments, "
                           "environment, headers, api_key, default_permission, "
                           "tool_permissions, enabled FROM mcp_servers ORDER BY rowid ASC"))) {
        m_lastError = query.lastError().text();
        return result;
    }
    while (query.next()) {
        McpServerConfig config;
        config.id = QUuid(query.value(0).toString());
        if (config.id.isNull())
            config.id = QUuid::createUuid();
        config.name = query.value(1).toString();
        config.transport = McpServerConfig::transportFromString(query.value(2).toString());
        config.url = query.value(3).toString();
        config.command = query.value(4).toString();
        const auto splitLines = [](const QString &joined) {
            QStringList lines = joined.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            for (auto &line : lines)
                line = line.trimmed();
            lines.removeAll(QString());
            return lines;
        };
        config.arguments = splitLines(query.value(5).toString());
        config.environment = splitLines(query.value(6).toString());
        config.headers = splitLines(query.value(7).toString());
        config.apiKey = query.value(8).toString();
        config.defaultPermission = McpServerConfig::permissionFromString(query.value(9).toString());
        config.toolPermissions = QJsonDocument::fromJson(query.value(10).toByteArray()).object();
        config.enabled = query.value(11).toInt() != 0;
        result.push_back(std::move(config));
    }
    return result;
}

QVector<StoredMessage> ChatDatabase::messagesForSession(const QString &sessionId, int limit,
                                                        int offset) const {
    QVector<StoredMessage> result;
    QSqlQuery query(m_database);
    if (limit >= 0) {
        query.prepare(QStringLiteral("SELECT id, role, content, streaming, error, timestamp, "
                                     "tokens_per_second, tool_calls, reasoning, element_order, "
                                     "working_duration_ms, tool_call_id, tool_name "
                                     "FROM messages "
                                     "WHERE session_id = ? "
                                     "ORDER BY position DESC LIMIT ? OFFSET ?"));
        query.addBindValue(sessionId);
        query.addBindValue(limit);
        query.addBindValue(offset);
        if (!query.exec()) {
            m_lastError = query.lastError().text();
            return result;
        }
        while (query.next())
            result.push_back(storedMessageFrom(query));
        std::ranges::reverse(result);
        loadAttachmentsFor(result);
        return result;
    }
    query.prepare(
        QStringLiteral("SELECT id, role, content, streaming, error, timestamp, tokens_per_second, "
                       "tool_calls, reasoning, element_order, working_duration_ms, tool_call_id, "
                       "tool_name FROM messages WHERE session_id = ? "
                       "ORDER BY position ASC"));
    query.addBindValue(sessionId);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return result;
    }
    while (query.next())
        result.push_back(storedMessageFrom(query));
    loadAttachmentsFor(result);
    return result;
}

void ChatDatabase::loadAttachmentsFor(QVector<StoredMessage> &messages) const {
    if (messages.isEmpty())
        return;
    QHash<QString, StoredMessage *> byId;
    for (auto &message : messages)
        byId.insert(message.id, &message);
    QStringList ids;
    ids.reserve(messages.size());
    for (const auto &message : messages)
        ids.append(message.id);
    constexpr qsizetype kIdChunkSize = 500;
    for (qsizetype offset = 0; offset < ids.size(); offset += kIdChunkSize) {
        const QStringList chunk = ids.mid(offset, kIdChunkSize);
        if (!loadImageAttachmentsFor(chunk, byId) || !loadFileAttachmentsFor(chunk, byId))
            return;
    }
}

bool ChatDatabase::loadImageAttachmentsFor(const QStringList &messageIds,
                                           const QHash<QString, StoredMessage *> &byId) const {
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT message_id, id, mime_type, file_name, source_path, "
                                 "width, height, resized, data FROM message_images "
                                 "WHERE message_id IN (%1) ORDER BY position ASC")
                      .arg(inPlaceholders(messageIds.size())));
    for (const auto &id : messageIds)
        query.addBindValue(id);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return false;
    }
    while (query.next()) {
        const auto it = byId.constFind(query.value(0).toString());
        if (it != byId.constEnd())
            it.value()->images.push_back(imageFrom(query));
    }
    return true;
}

bool ChatDatabase::loadFileAttachmentsFor(const QStringList &messageIds,
                                          const QHash<QString, StoredMessage *> &byId) const {
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT message_id, id, file_name, mime_type, source_path, "
                                 "thumbnail, extracted_text FROM message_files "
                                 "WHERE message_id IN (%1) ORDER BY position ASC")
                      .arg(inPlaceholders(messageIds.size())));
    for (const auto &id : messageIds)
        query.addBindValue(id);
    if (!query.exec()) {
        m_lastError = query.lastError().text();
        return false;
    }
    while (query.next()) {
        const auto it = byId.constFind(query.value(0).toString());
        if (it != byId.constEnd())
            it.value()->files.push_back(fileFrom(query));
    }
    return true;
}

bool ChatDatabase::insertMessage(const QString &sessionId, const QString &messageId,
                                 const QString &role, const QString &content,
                                 const QDateTime &timestamp, const QVector<ImageAttachment> &images,
                                 const QVector<FileAttachment> &files,
                                 const QVector<ToolCall> &toolCalls,
                                 const QStringList &reasoningSegments,
                                 const QStringList &elementOrder, qint64 workingDurationMs,
                                 const QString &toolCallId, const QString &toolName) {
    QSqlQuery position(m_database);
    position.prepare(QStringLiteral("SELECT COALESCE(MAX(position) + 1, 0) FROM messages "
                                    "WHERE session_id = ?"));
    position.addBindValue(sessionId);
    if (!position.exec() || !position.next()) {
        m_lastError = position.lastError().text();
        return false;
    }
    const QByteArray toolCallsJson =
        QJsonDocument(toolCallsToJson(toolCalls)).toJson(QJsonDocument::Compact);
    QJsonArray reasoningJson;
    for (const auto &segment : reasoningSegments)
        reasoningJson.append(segment);
    const QByteArray reasoningJsonBytes =
        QJsonDocument(reasoningJson).toJson(QJsonDocument::Compact);
    QJsonArray orderJson;
    for (const auto &token : elementOrder)
        orderJson.append(token);
    const QByteArray orderJsonBytes = QJsonDocument(orderJson).toJson(QJsonDocument::Compact);
    const bool stored =
        execute(QStringLiteral("INSERT INTO messages (id, session_id, role, "
                               "content, streaming, error, timestamp, position, tool_calls, "
                               "reasoning, element_order, working_duration_ms, tool_call_id, "
                               "tool_name) VALUES (?, ?, ?, ?, 0, '', ?, ?, ?, ?, ?, ?, ?, ?) "
                               // The row usually exists already (it is inserted when
                               // the message is appended, before tool calls arrive), so
                               // the upsert must also refresh the element columns;
                               // otherwise tool calls, reasoning and element order are
                               // lost on reload.
                               "ON CONFLICT (id) DO UPDATE SET role = "
                               "excluded.role, content = excluded.content, tool_calls = "
                               "excluded.tool_calls, reasoning = excluded.reasoning, "
                               "element_order = excluded.element_order, "
                               "working_duration_ms = excluded.working_duration_ms, "
                               "tool_call_id = excluded.tool_call_id, "
                               "tool_name = excluded.tool_name"),
                {
                    messageId,
                    sessionId,
                    role,
                    nullToEmpty(content),
                    timestamp.isValid() ? timestamp.toSecsSinceEpoch() : 0,
                    position.value(0),
                    toolCallsJson,
                    reasoningJsonBytes.isEmpty() ? QByteArray("[]") : reasoningJsonBytes,
                    orderJsonBytes.isEmpty() ? QByteArray("[]") : orderJsonBytes,
                    workingDurationMs,
                    nullToEmpty(toolCallId),
                    nullToEmpty(toolName),
                });
    if (!stored)
        return false;
    if (!images.isEmpty()) {
        const bool inserted = execute(QStringLiteral("DELETE FROM message_images WHERE "
                                                     "message_id = ?"),
                                      {messageId});
        if (!inserted)
            return false;
        for (const auto &image : images) {
            if (!insertImage(messageId, image))
                return false;
        }
    }
    if (!files.isEmpty()) {
        const bool inserted =
            execute(QStringLiteral("DELETE FROM message_files WHERE message_id = ?"), {messageId});
        if (!inserted)
            return false;
        for (const auto &file : files) {
            if (!insertFile(messageId, file))
                return false;
        }
    }
    return true;
}

bool ChatDatabase::insertFile(const QString &messageId, const FileAttachment &file) {
    QSqlQuery position(m_database);
    position.prepare(QStringLiteral("SELECT COALESCE(MAX(position) + 1, 0) FROM "
                                    "message_files WHERE message_id = ?"));
    position.addBindValue(messageId);
    if (!position.exec() || !position.next()) {
        m_lastError = position.lastError().text();
        return false;
    }
    return execute(QStringLiteral("INSERT INTO message_files (id, message_id, file_name, "
                                  "mime_type, source_path, thumbnail, extracted_text, position) "
                                  "VALUES (?, ?, ?, ?, ?, ?, ?, ?) "
                                  "ON CONFLICT (id) DO UPDATE SET file_name = "
                                  "excluded.file_name, thumbnail = excluded.thumbnail, "
                                  "extracted_text = excluded.extracted_text"),
                   {
                       file.id.toString(QUuid::WithoutBraces),
                       messageId,
                       nullToEmpty(file.fileName),
                       nullToEmpty(file.mimeType),
                       nullToEmpty(file.sourcePath),
                       file.thumbnail,
                       nullToEmpty(file.extractedText),
                       position.value(0),
                   });
}

bool ChatDatabase::insertImage(const QString &messageId, const ImageAttachment &image) {
    QSqlQuery position(m_database);
    position.prepare(QStringLiteral("SELECT COALESCE(MAX(position) + 1, 0) FROM "
                                    "message_images WHERE message_id = ?"));
    position.addBindValue(messageId);
    if (!position.exec() || !position.next()) {
        m_lastError = position.lastError().text();
        return false;
    }
    return execute(QStringLiteral("INSERT INTO message_images (id, message_id, mime_type, "
                                  "file_name, source_path, width, height, resized, data, "
                                  "position) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
                                  "ON CONFLICT (id) DO UPDATE SET mime_type = "
                                  "excluded.mime_type, data = excluded.data"),
                   {
                       image.id.toString(QUuid::WithoutBraces),
                       messageId,
                       nullToEmpty(image.mimeType),
                       nullToEmpty(image.fileName),
                       nullToEmpty(image.sourcePath),
                       image.width,
                       image.height,
                       image.resized ? 1 : 0,
                       image.data,
                       position.value(0),
                   });
}

bool ChatDatabase::updateMessage(const QString &messageId, const QString &content, bool streaming) {
    return execute(QStringLiteral("UPDATE messages SET content = ?, streaming = ?, "
                                  "error = '' WHERE id = ?"),
                   {content, streaming ? 1 : 0, messageId});
}

bool ChatDatabase::setReasoning(const QString &messageId, const QStringList &reasoningSegments) {
    QJsonArray arr;
    for (const auto &segment : reasoningSegments)
        arr.append(segment);
    return execute(
        QStringLiteral("UPDATE messages SET reasoning = ? WHERE id = ?"),
        {QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)), messageId});
}

bool ChatDatabase::setElementOrder(const QString &messageId, const QStringList &elementOrder) {
    QJsonArray arr;
    for (const auto &token : elementOrder)
        arr.append(token);
    return execute(
        QStringLiteral("UPDATE messages SET element_order = ? WHERE id = ?"),
        {QString::fromUtf8(QJsonDocument(arr).toJson(QJsonDocument::Compact)), messageId});
}

bool ChatDatabase::updateToolCallStatus(const QString &messageId, const QString &toolCallId,
                                        ToolCallStatus status, const QString &result) {
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT tool_calls FROM messages WHERE id = ?"));
    query.addBindValue(messageId);
    if (!query.exec() || !query.next()) {
        m_lastError = query.lastError().text();
        return false;
    }
    QVector<ToolCall> toolCalls = toolCallsFromJson(query.value(0).toString());
    bool found = false;
    for (auto &call : toolCalls) {
        if (call.id == toolCallId) {
            call.status = status;
            call.result = result;
            found = true;
            break;
        }
    }
    if (!found)
        return false;
    const QByteArray json =
        QJsonDocument(toolCallsToJson(toolCalls)).toJson(QJsonDocument::Compact);
    return execute(QStringLiteral("UPDATE messages SET tool_calls = ? WHERE id = ?"),
                   {json, messageId});
}

bool ChatDatabase::setThroughput(const QString &messageId, double tokensPerSecond) {
    return execute(QStringLiteral("UPDATE messages SET tokens_per_second = ? WHERE id = ?"),
                   {tokensPerSecond, messageId});
}

bool ChatDatabase::setWorkingDuration(const QString &messageId, qint64 durationMs) {
    return execute(QStringLiteral("UPDATE messages SET working_duration_ms = ? WHERE id = ?"),
                   {durationMs, messageId});
}

bool ChatDatabase::failMessage(const QString &messageId, const QString &error) {
    return execute(QStringLiteral("UPDATE messages SET streaming = 0, error = ? WHERE id = ?"),
                   {error, messageId});
}

QString ChatDatabase::sessionTitle(const QString &sessionId) const {
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT title FROM sessions WHERE id = ?"));
    query.addBindValue(sessionId);
    if (!query.exec() || !query.next()) {
        m_lastError = query.lastError().text();
        return {};
    }
    return query.value(0).toString();
}

QString ChatDatabase::sessionBackendId(const QString &sessionId) const {
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT backend_id FROM sessions WHERE id = ?"));
    query.addBindValue(sessionId);
    if (!query.exec() || !query.next()) {
        m_lastError = query.lastError().text();
        return {};
    }
    return query.value(0).toString();
}

QString ChatDatabase::sessionModel(const QString &sessionId) const {
    QSqlQuery query(m_database);
    query.prepare(QStringLiteral("SELECT model FROM sessions WHERE id = ?"));
    query.addBindValue(sessionId);
    if (!query.exec() || !query.next()) {
        m_lastError = query.lastError().text();
        return {};
    }
    return query.value(0).toString();
}

} // namespace okapi
