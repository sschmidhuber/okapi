#include "storage/chatdatabase.h"

#include "core/chatsession.h"
#include <QDateTime>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

class TestChatDatabase : public QObject {
    Q_OBJECT

private slots:
    void init();
    void openCreatesTables();
    void settingsRoundTrip();
    void settingsOverwriteExistingKey();
    void settingsMissingKeyReturnsDefault();
    void insertAndListSessions();
    void sessionMetadataRoundTrip();
    void loadSessionsReturnsTimestampsOrderedByActivity();
    void lastActivityColumnDefaultsToCreatedAt();
    void frequentlyUsedModelsRanksTopFiveFromLastFiftyChats();
    void frequentlyUsedModelsSeparatesBackendsAndSkipsUnavailableChats();
    void insertAndLoadMessages();
    void reasoningRoundTrip();
    void elementOrderRoundTrip();
    void elementOrderDefaultsToEmpty();
    void workingDurationRoundTrip();
    void messageUpdateClearsError();
    void failMessagePersistsError();
    void deleteSessionRemovesMessages();
    void updateSessionChangesMetadata();
    void sessionDraftRoundTrip();
    void sessionTitleUserSetRoundTrip();
    void setSessionDraftUpdatesDraftOnly();
    void updateSessionPersistsDraft();
    void migratesLegacySchemaWithoutDraft();
    void migratesLegacyToolResultMetadata();
    void sessionPinnedRoundTrip();
    void sessionDeletedAtRoundTrip();
    void sessionTopicRoundTrip();
    void topicsCrud();
    void topicContextAndDirectoriesRoundTrip();
    void topicAttachmentsRoundTrip();
    void loadTopicsStaysMetadataOnly();
    void migratesLegacyTopicSchema();
    void deleteTopicClearsSessionAssignment();
    void deleteTopicRemovesOwnedContent();
    void deleteSessionsDeletedBeforePurgesOnlyOldDeleted();
    void backendRoundTrip();
    void backendUpdateOverwritesEntry();
    void backendDeleteRemovesEntry();
    void messagePaginationReturnsLastPage();
    void messagePaginationSecondPageIsOlderMessages();
    void messagePaginationBeyondEndIsEmpty();
    void messageCountMatchesStoredMessages();
    void throughputRoundTrip();
    void imageAttachmentsRoundTrip();
    void deleteSessionRemovesImages();
    void fileAttachmentsRoundTrip();
    void deleteSessionRemovesFiles();
    void fileThumbnailSurvivesRoundTrip();
    void attachmentsLoadedOnlyForRequestedMessages();
    void toolResultMetadataRoundTrip();
    void toolCallsRoundTrip();
    void toolCallsSurviveReinsertUpsert();
    void toolCallStatusUpdatePersists();
    void toolCallStatusUpdateFailsForUnknownCall();
    void toolCallsColumnDefaultsToEmpty();
    void openUsesWalAndNormalSync();
    void persistStreamResultAsyncPersistsFinishedStream();
    void persistStreamResultAsyncPersistsFailure();
    void searchSessionsFindsTitleAndContentMatches();
    void searchSessionsRequiresAllTerms();
    void searchSessionsIsCaseInsensitiveAndEscapesWildcards();
    void searchSessionsEmptyQueryMatchesNothing();
    void searchSessionsIncludesDeletedSessions();

private:
    ChatDatabase &db() { return m_database; }
    QTemporaryDir m_tempDir;
    ChatDatabase m_database;
    QString m_filePath;
};

void TestChatDatabase::init() {
    m_database.close();
    static int counter = 0;
    m_filePath = m_tempDir.filePath(QStringLiteral("okapi-%1.sqlite").arg(counter++));
    QVERIFY(m_tempDir.isValid());
    QVERIFY2(db().open(m_filePath), db().lastError().toUtf8().constData());
}

void TestChatDatabase::openCreatesTables() {
    QVERIFY(db().isOpen());
    QVERIFY(QFile::exists(m_filePath));
}

void TestChatDatabase::settingsRoundTrip() {
    QVERIFY(db().setValue(QStringLiteral("ui/theme"), QStringLiteral("breeze")));
    QCOMPARE(db().value(QStringLiteral("ui/theme")), QStringLiteral("breeze"));
}

void TestChatDatabase::settingsOverwriteExistingKey() {
    QVERIFY(db().setValue(QStringLiteral("key"), QStringLiteral("a")));
    QVERIFY(db().setValue(QStringLiteral("key"), QStringLiteral("b")));
    QCOMPARE(db().value(QStringLiteral("key")), QStringLiteral("b"));
}

void TestChatDatabase::settingsMissingKeyReturnsDefault() {
    QCOMPARE(db().value(QStringLiteral("missing"), QStringLiteral("fallback")),
             QStringLiteral("fallback"));
}

void TestChatDatabase::insertAndListSessions() {
    ChatSession first(QStringLiteral("First"), QStringLiteral("backend-1"));
    ChatSession second(QStringLiteral("Second"), QStringLiteral("backend-2"));
    QVERIFY(db().insertSession(first));
    QVERIFY(db().insertSession(second));
    const auto ids = db().sessionIds();
    QCOMPARE(ids.size(), 2);
    QVERIFY(ids.contains(first.id().toString(QUuid::WithoutBraces)));
    QVERIFY(ids.contains(second.id().toString(QUuid::WithoutBraces)));
}

void TestChatDatabase::sessionMetadataRoundTrip() {
    ChatSession session(QStringLiteral("My chat"), QStringLiteral("backend-1"));
    session.setModel(QStringLiteral("llama3"));
    QVERIFY(db().insertSession(session));
    const auto id = session.id().toString(QUuid::WithoutBraces);
    QCOMPARE(db().sessionTitle(id), QStringLiteral("My chat"));
    QCOMPARE(db().sessionBackendId(id), QStringLiteral("backend-1"));
    QCOMPARE(db().sessionModel(id), QStringLiteral("llama3"));
}

void TestChatDatabase::insertAndLoadMessages() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto userMsg = session.appendMessage(Role::User, QStringLiteral("hello"));
    const auto assistantMsg = session.appendMessage(Role::Assistant, QStringLiteral("hi"));
    QVERIFY(db().insertMessage(sessionId, userMsg.id.toString(QUuid::WithoutBraces),
                               userMsg.roleName(), userMsg.content, userMsg.timestamp));
    QVERIFY(db().insertMessage(sessionId, assistantMsg.id.toString(QUuid::WithoutBraces),
                               assistantMsg.roleName(), assistantMsg.content,
                               assistantMsg.timestamp));
    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 2);
    QCOMPARE(stored.at(0).role, QStringLiteral("user"));
    QCOMPARE(stored.at(0).content, QStringLiteral("hello"));
    QCOMPARE(stored.at(1).role, QStringLiteral("assistant"));
    QCOMPARE(stored.at(1).content, QStringLiteral("hi"));
}

void TestChatDatabase::reasoningRoundTrip() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto assistantMsg = session.appendMessage(Role::Assistant, QStringLiteral("answer"));
    const auto messageId = assistantMsg.id.toString(QUuid::WithoutBraces);
    QVERIFY(db().insertMessage(sessionId, messageId, assistantMsg.roleName(), assistantMsg.content,
                               assistantMsg.timestamp, {}, {}, {},
                               QStringList{QStringLiteral("chain of thought")}));

    // Streaming reasoning updates arrive incrementally; a second thinking
    // phase is stored as its own segment.
    QVERIFY(db().setReasoning(messageId, QStringList({QStringLiteral("chain of thought, refined"),
                                                      QStringLiteral("second phase")})));
    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(
        stored.at(0).reasoningSegments,
        QStringList({QStringLiteral("chain of thought, refined"), QStringLiteral("second phase")}));
}

void TestChatDatabase::elementOrderRoundTrip() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto assistantMsg = session.appendMessage(Role::Assistant, QStringLiteral("answer"));
    const auto messageId = assistantMsg.id.toString(QUuid::WithoutBraces);
    const QStringList order{QStringLiteral("thinking:0"), QStringLiteral("tool:0"),
                            QStringLiteral("thinking:1"), QStringLiteral("tool:1")};
    QVERIFY(db().insertMessage(
        sessionId, messageId, assistantMsg.roleName(), assistantMsg.content, assistantMsg.timestamp,
        {}, {}, {}, QStringList{QStringLiteral("phase one"), QStringLiteral("phase two")}, order));

    // Streaming updates rewrite the order (a new thinking phase is appended).
    QVERIFY(db().setElementOrder(messageId, order));
    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).elementOrder, order);
    QCOMPARE(stored.at(0).reasoningSegments.size(), 2);
}

void TestChatDatabase::elementOrderDefaultsToEmpty() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto msg = session.appendMessage(Role::Assistant, QStringLiteral("answer"));
    QVERIFY(db().insertMessage(sessionId, msg.id.toString(QUuid::WithoutBraces), msg.roleName(),
                               msg.content, msg.timestamp));
    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QVERIFY(stored.at(0).elementOrder.isEmpty());
}

void TestChatDatabase::workingDurationRoundTrip() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto msg = session.appendMessage(Role::Assistant, QStringLiteral("answer"));
    const auto messageId = msg.id.toString(QUuid::WithoutBraces);
    QVERIFY(db().insertMessage(sessionId, messageId, msg.roleName(), msg.content, msg.timestamp, {},
                               {}, {}, {}, {}, 65000));

    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).workingDurationMs, 65000);
    QCOMPARE(messageFromStored(stored.at(0)).workingDurationMs, 65000);
}

void TestChatDatabase::messageUpdateClearsError() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto message = session.appendMessage(Role::Assistant, QStringLiteral("partial"));
    const auto messageId = message.id.toString(QUuid::WithoutBraces);
    QVERIFY2(db().insertMessage(sessionId, messageId, message.roleName(), message.content,
                                message.timestamp),
             db().lastError().toUtf8().constData());
    QVERIFY(db().failMessage(messageId, QStringLiteral("boom")));
    QVERIFY(db().updateMessage(messageId, QStringLiteral("full text"), false));
    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).content, QStringLiteral("full text"));
    QVERIFY(!stored.at(0).streaming);
    QVERIFY(stored.at(0).error.isEmpty());
}

void TestChatDatabase::failMessagePersistsError() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto message = session.appendMessage(Role::Assistant, QStringLiteral("..."));
    const auto messageId = message.id.toString(QUuid::WithoutBraces);
    QVERIFY2(db().insertMessage(sessionId, messageId, message.roleName(), message.content,
                                message.timestamp),
             db().lastError().toUtf8().constData());
    QVERIFY(db().failMessage(messageId, QStringLiteral("connection refused")));
    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.at(0).error, QStringLiteral("connection refused"));
    QVERIFY(!stored.at(0).streaming);
}

void TestChatDatabase::deleteSessionRemovesMessages() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    const auto message = session.appendMessage(Role::User, QStringLiteral("hi"));
    QVERIFY(db().insertSession(session));
    QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                               message.roleName(), message.content, message.timestamp));
    QVERIFY(db().deleteSession(sessionId));
    QVERIFY(db().sessionIds().isEmpty());
    QVERIFY(db().messagesForSession(sessionId).isEmpty());
}

void TestChatDatabase::updateSessionChangesMetadata() {
    ChatSession session(QStringLiteral("Old title"), QStringLiteral("backend-1"));
    QVERIFY(db().insertSession(session));
    session.setTitle(QStringLiteral("New title"));
    session.setModel(QStringLiteral("mistral"));
    QVERIFY(db().updateSession(session));
    const auto id = session.id().toString(QUuid::WithoutBraces);
    QCOMPARE(db().sessionTitle(id), QStringLiteral("New title"));
    QCOMPARE(db().sessionModel(id), QStringLiteral("mistral"));
}

void TestChatDatabase::sessionDraftRoundTrip() {
    ChatSession session(QStringLiteral("Draft chat"), QStringLiteral("backend-1"));
    session.setDraft(QStringLiteral("unsent text\nwith newline"));
    QVERIFY(db().insertSession(session));
    const auto loaded = db().loadSessions();
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.first().draft, QStringLiteral("unsent text\nwith newline"));
}

void TestChatDatabase::sessionTitleUserSetRoundTrip() {
    ChatSession generated(QStringLiteral("Generated title"), QStringLiteral("backend-1"));
    QVERIFY(db().insertSession(generated));
    QCOMPARE(db().loadSessions().size(), 1);
    // A title nobody typed is not marked as user-set.
    QVERIFY(!db().loadSessions().first().titleUserSet);

    // Renaming by the user marks the title; a later generated title must keep
    // the flag so it is not overwritten again.
    generated.setUserTitle(QStringLiteral("My own title"));
    QVERIFY(db().updateSession(generated));
    auto loaded = db().loadSessions().first();
    QCOMPARE(loaded.title, QStringLiteral("My own title"));
    QVERIFY(loaded.titleUserSet);

    generated.setTitle(QStringLiteral("Another title"));
    QVERIFY(db().updateSession(generated));
    loaded = db().loadSessions().first();
    QCOMPARE(loaded.title, QStringLiteral("Another title"));
    QVERIFY(loaded.titleUserSet);
}

void TestChatDatabase::setSessionDraftUpdatesDraftOnly() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    session.setModel(QStringLiteral("llama3"));
    QVERIFY(db().insertSession(session));
    const auto id = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().setSessionDraft(id, QStringLiteral("draft v1")));
    auto loaded = db().loadSessions();
    QCOMPARE(loaded.first().draft, QStringLiteral("draft v1"));
    // The other columns are untouched.
    QCOMPARE(db().sessionTitle(id), QStringLiteral("Chat"));
    QCOMPARE(db().sessionModel(id), QStringLiteral("llama3"));
    QVERIFY(db().setSessionDraft(id, QString()));
    loaded = db().loadSessions();
    QCOMPARE(loaded.first().draft, QString());
}

void TestChatDatabase::updateSessionPersistsDraft() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    QVERIFY(db().insertSession(session));
    session.setDraft(QStringLiteral("typed but not sent"));
    QVERIFY(db().updateSession(session));
    const auto loaded = db().loadSessions();
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.first().draft, QStringLiteral("typed but not sent"));
}

void TestChatDatabase::migratesLegacySchemaWithoutDraft() {
    db().close();
    // Build a database with the pre-draft sessions schema.
    const QString legacyPath = m_tempDir.filePath(QStringLiteral("legacy-sessions.sqlite"));
    {
        QSqlDatabase raw =
            QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("legacy-sessions"));
        raw.setDatabaseName(legacyPath);
        QVERIFY(raw.open());
        {
            QSqlQuery q(raw);
            QVERIFY(q.exec(QStringLiteral(
                "CREATE TABLE sessions ("
                "id TEXT PRIMARY KEY NOT NULL, title TEXT NOT NULL, backend_id TEXT NOT NULL, "
                "model TEXT, created_at INTEGER NOT NULL, "
                "last_activity_at INTEGER NOT NULL DEFAULT 0)")));
            QVERIFY(q.exec(
                QStringLiteral("INSERT INTO sessions (id, title, backend_id, model, created_at) "
                               "VALUES ('legacy-1', 'legacy chat', 'backend-1', 'm', 1000)")));
        }
        raw.close();
        QSqlDatabase::removeDatabase(QStringLiteral("legacy-sessions"));
    }
    // Opening through ChatDatabase runs the migration.
    QVERIFY2(db().open(legacyPath), db().lastError().toUtf8().constData());
    const auto loaded = db().loadSessions();
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.first().title, QStringLiteral("legacy chat"));
    QCOMPARE(loaded.first().draft, QString());
    QCOMPARE(loaded.first().topicId, QString());
    // The added columns default to "not set by the user".
    QVERIFY(!loaded.first().titleUserSet);
    // Writes after the migration persist the draft.
    QVERIFY(db().setSessionDraft(QStringLiteral("legacy-1"), QStringLiteral("hello")));
    QCOMPARE(db().loadSessions().first().draft, QStringLiteral("hello"));
    // ... and the topic assignment.
    QVERIFY(db().setSessionTopic(QStringLiteral("legacy-1"), QStringLiteral("topic-1")));
    QCOMPARE(db().loadSessions().first().topicId, QStringLiteral("topic-1"));
}

void TestChatDatabase::migratesLegacyToolResultMetadata() {
    db().close();
    const QString legacyPath = m_tempDir.filePath(QStringLiteral("legacy-tool-results.sqlite"));
    {
        QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"),
                                                     QStringLiteral("legacy-tool-results"));
        raw.setDatabaseName(legacyPath);
        QVERIFY(raw.open());
        {
            QSqlQuery query(raw);
            QVERIFY(query.exec(QStringLiteral(
                "CREATE TABLE sessions ("
                "id TEXT PRIMARY KEY NOT NULL, title TEXT NOT NULL, backend_id TEXT NOT NULL, "
                "model TEXT, created_at INTEGER NOT NULL, "
                "last_activity_at INTEGER NOT NULL DEFAULT 0)")));
            QVERIFY(query.exec(QStringLiteral(
                "CREATE TABLE messages ("
                "id TEXT PRIMARY KEY NOT NULL, session_id TEXT NOT NULL, role TEXT NOT NULL, "
                "content TEXT NOT NULL, streaming INTEGER NOT NULL DEFAULT 0, "
                "tokens_per_second REAL NOT NULL DEFAULT -1, error TEXT NOT NULL DEFAULT '', "
                "timestamp INTEGER NOT NULL, position INTEGER NOT NULL, "
                "tool_calls TEXT NOT NULL DEFAULT '[]', reasoning TEXT NOT NULL DEFAULT '', "
                "element_order TEXT NOT NULL DEFAULT '', "
                "working_duration_ms INTEGER NOT NULL DEFAULT -1)")));
            QVERIFY(query.exec(
                QStringLiteral("INSERT INTO sessions (id, title, backend_id, model, created_at) "
                               "VALUES ('legacy-1', 'legacy chat', 'backend-1', 'm', 1000)")));

            const QString calls = QStringLiteral(
                R"json([{"id":"call-first","name":"srv__first","arguments":{},"status":"done","result":"first result"},{"id":"call-second","name":"srv__second","arguments":{},"status":"done","result":"second result"}])json");
            query.prepare(QStringLiteral("INSERT INTO messages (id, session_id, role, content, "
                                         "timestamp, position, tool_calls) "
                                         "VALUES (?, 'legacy-1', ?, ?, ?, ?, ?)"));
            const auto insert = [&](const QString &id, const QString &role, const QString &content,
                                    int position, const QString &toolCalls = QStringLiteral("[]")) {
                query.bindValue(0, id);
                query.bindValue(1, role);
                query.bindValue(2, content);
                query.bindValue(3, 1000 + position);
                query.bindValue(4, position);
                query.bindValue(5, toolCalls);
                QVERIFY2(query.exec(), qPrintable(query.lastError().text()));
            };
            insert(QStringLiteral("assistant-1"), QStringLiteral("assistant"), QStringLiteral(""),
                   0, calls);
            insert(QStringLiteral("tool-1"), QStringLiteral("tool"),
                   QStringLiteral("second result"), 1);
            insert(QStringLiteral("tool-2"), QStringLiteral("tool"), QStringLiteral("first result"),
                   2);
            query.finish();
        }
        raw.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("legacy-tool-results"));

    QVERIFY2(db().open(legacyPath), db().lastError().toUtf8().constData());
    const auto stored = db().messagesForSession(QStringLiteral("legacy-1"));
    QCOMPARE(stored.size(), 3);
    const Message secondResult = messageFromStored(stored.at(1));
    const Message firstResult = messageFromStored(stored.at(2));
    QCOMPARE(secondResult.toolCallId, QStringLiteral("call-second"));
    QCOMPARE(secondResult.toolName, QStringLiteral("srv__second"));
    QCOMPARE(firstResult.toolCallId, QStringLiteral("call-first"));
    QCOMPARE(firstResult.toolName, QStringLiteral("srv__first"));
}

void TestChatDatabase::sessionPinnedRoundTrip() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    QVERIFY(db().insertSession(session));
    auto loaded = db().loadSessions();
    QCOMPARE(loaded.size(), 1);
    QVERIFY(!loaded.first().pinned);
    QVERIFY(db().setSessionPinned(session.id().toString(QUuid::WithoutBraces), true));
    loaded = db().loadSessions();
    QVERIFY(loaded.first().pinned);
    // updateSession carries the flag as well.
    session.setPinned(false);
    QVERIFY(db().updateSession(session));
    QVERIFY(!db().loadSessions().first().pinned);
}

void TestChatDatabase::sessionDeletedAtRoundTrip() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    QVERIFY(db().insertSession(session));
    const auto id = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(!db().loadSessions().first().deletedAt.isValid());
    const QDateTime deleted = QDateTime::currentDateTime().addDays(-3);
    QVERIFY(db().setSessionDeletedAt(id, deleted));
    auto loaded = db().loadSessions();
    QVERIFY(loaded.first().deletedAt.isValid());
    QCOMPARE(loaded.first().deletedAt.toSecsSinceEpoch(), deleted.toSecsSinceEpoch());
    // Restoring clears the marker again.
    QVERIFY(db().setSessionDeletedAt(id, QDateTime()));
    QVERIFY(!db().loadSessions().first().deletedAt.isValid());
}

void TestChatDatabase::sessionTopicRoundTrip() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    QVERIFY(db().insertSession(session));
    const auto id = session.id().toString(QUuid::WithoutBraces);
    QCOMPARE(db().loadSessions().first().topicId, QString());
    QVERIFY(db().setSessionTopic(id, QStringLiteral("topic-1")));
    QCOMPARE(db().loadSessions().first().topicId, QStringLiteral("topic-1"));
    // updateSession carries the topic as well.
    session.setTopicId(QStringLiteral("topic-2"));
    QVERIFY(db().updateSession(session));
    QCOMPARE(db().loadSessions().first().topicId, QStringLiteral("topic-2"));
    // Clearing (null or empty) removes the assignment.
    QVERIFY(db().setSessionTopic(id, QString()));
    QCOMPARE(db().loadSessions().first().topicId, QString());
}

void TestChatDatabase::topicsCrud() {
    QVERIFY(db().loadTopics().isEmpty());
    QVERIFY(db().insertTopic(QStringLiteral("t1"), QStringLiteral("Research")));
    QVERIFY(db().insertTopic(QStringLiteral("t2"), QStringLiteral("Work")));
    auto topics = db().loadTopics();
    QCOMPARE(topics.size(), 2);
    // Topics come back in creation order.
    QCOMPARE(topics.at(0).id, QStringLiteral("t1"));
    QCOMPARE(topics.at(0).name, QStringLiteral("Research"));
    QCOMPARE(topics.at(1).id, QStringLiteral("t2"));
    QCOMPARE(topics.at(1).name, QStringLiteral("Work"));
    QVERIFY(db().renameTopic(QStringLiteral("t1"), QStringLiteral("Science")));
    topics = db().loadTopics();
    QCOMPARE(topics.size(), 2);
    QCOMPARE(topics.at(0).name, QStringLiteral("Science"));
    QVERIFY(db().deleteTopic(QStringLiteral("t1")));
    topics = db().loadTopics();
    QCOMPARE(topics.size(), 1);
    QCOMPARE(topics.at(0).id, QStringLiteral("t2"));
}

void TestChatDatabase::topicContextAndDirectoriesRoundTrip() {
    QVERIFY(db().insertTopic(QStringLiteral("t1"), QStringLiteral("Research")));
    QVERIFY(db().setTopicContext(QStringLiteral("t1"), QStringLiteral("Use German sources")));
    QVERIFY(db().setTopicDirectories(
        QStringLiteral("t1"), {{QStringLiteral("/tmp/one"), QStringLiteral("Primary sources")},
                               {QStringLiteral("/tmp/two"), QStringLiteral("Background")}}));

    auto topic = db().loadTopic(QStringLiteral("t1"));
    QVERIFY(topic.has_value());
    QCOMPARE(topic->context, QStringLiteral("Use German sources"));
    QCOMPARE(topic->directories.size(), 2);
    QCOMPARE(topic->directories.at(0).path, QStringLiteral("/tmp/one"));
    QCOMPARE(topic->directories.at(0).hint, QStringLiteral("Primary sources"));
    QCOMPARE(topic->directories.at(1).path, QStringLiteral("/tmp/two"));

    QVERIFY(db().setTopicDirectories(QStringLiteral("t1"),
                                     {{QStringLiteral("/tmp/three"), QString()}}));
    topic = db().loadTopic(QStringLiteral("t1"));
    QVERIFY(topic.has_value());
    QCOMPARE(topic->directories.size(), 1);
    QCOMPARE(topic->directories.at(0).path, QStringLiteral("/tmp/three"));
    QVERIFY(!db().loadTopic(QStringLiteral("missing")).has_value());
}

void TestChatDatabase::topicAttachmentsRoundTrip() {
    QVERIFY(db().insertTopic(QStringLiteral("t1"), QStringLiteral("Research")));
    ImageAttachment firstImage;
    firstImage.mimeType = QStringLiteral("image/png");
    firstImage.fileName = QStringLiteral("first.png");
    firstImage.sourcePath = QStringLiteral("/tmp/first.png");
    firstImage.width = 640;
    firstImage.height = 480;
    firstImage.resized = true;
    firstImage.data = QByteArrayLiteral("first-image");
    ImageAttachment secondImage;
    secondImage.mimeType = QStringLiteral("image/jpeg");
    secondImage.data = QByteArrayLiteral("second-image");
    FileAttachment file;
    file.fileName = QStringLiteral("notes.txt");
    file.mimeType = QStringLiteral("text/plain");
    file.sourcePath = QStringLiteral("/tmp/notes.txt");
    file.thumbnail = QByteArrayLiteral("thumbnail");
    file.extractedText = QStringLiteral("Topic notes");

    QVERIFY2(db().setTopicAttachments(QStringLiteral("t1"), {firstImage, secondImage}, {file}),
             db().lastError().toUtf8().constData());
    auto topic = db().loadTopic(QStringLiteral("t1"));
    QVERIFY(topic.has_value());
    QCOMPARE(topic->images.size(), 2);
    QCOMPARE(topic->images.at(0).id, firstImage.id);
    QCOMPARE(topic->images.at(0).sourcePath, QStringLiteral("/tmp/first.png"));
    QCOMPARE(topic->images.at(0).width, 640);
    QCOMPARE(topic->images.at(0).height, 480);
    QVERIFY(topic->images.at(0).resized);
    QCOMPARE(topic->images.at(0).data, QByteArrayLiteral("first-image"));
    QCOMPARE(topic->images.at(1).id, secondImage.id);
    QCOMPARE(topic->files.size(), 1);
    QCOMPARE(topic->files.at(0).id, file.id);
    QCOMPARE(topic->files.at(0).thumbnail, QByteArrayLiteral("thumbnail"));
    QCOMPARE(topic->files.at(0).extractedText, QStringLiteral("Topic notes"));

    QVERIFY(db().setTopicAttachments(QStringLiteral("t1"), {secondImage}, {}));
    topic = db().loadTopic(QStringLiteral("t1"));
    QVERIFY(topic.has_value());
    QCOMPARE(topic->images.size(), 1);
    QCOMPARE(topic->images.at(0).id, secondImage.id);
    QVERIFY(topic->files.isEmpty());
}

void TestChatDatabase::loadTopicsStaysMetadataOnly() {
    QVERIFY(db().insertTopic(QStringLiteral("t1"), QStringLiteral("Research")));
    QVERIFY(db().setTopicContext(QStringLiteral("t1"), QStringLiteral("Context")));
    QVERIFY(db().setTopicDirectories(QStringLiteral("t1"),
                                     {{QStringLiteral("/tmp"), QStringLiteral("Hint")}}));
    ImageAttachment image;
    image.data = QByteArrayLiteral("large-image-data");
    FileAttachment file;
    file.extractedText = QStringLiteral("large extracted text");
    QVERIFY(db().setTopicAttachments(QStringLiteral("t1"), {image}, {file}));

    const auto topics = db().loadTopics();
    QCOMPARE(topics.size(), 1);
    QVERIFY(topics.at(0).context.isEmpty());
    QVERIFY(topics.at(0).directories.isEmpty());
    QVERIFY(topics.at(0).images.isEmpty());
    QVERIFY(topics.at(0).files.isEmpty());
    QCOMPARE(db().loadTopic(QStringLiteral("t1"))->images.at(0).data, image.data);
}

void TestChatDatabase::migratesLegacyTopicSchema() {
    db().close();
    const QString legacyPath = m_tempDir.filePath(QStringLiteral("legacy-topics.sqlite"));
    const QString connectionName = QStringLiteral("legacy-topics");
    {
        QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), connectionName);
        raw.setDatabaseName(legacyPath);
        QVERIFY(raw.open());
        {
            QSqlQuery query(raw);
            QVERIFY(query.exec(QStringLiteral(
                "CREATE TABLE topics (id TEXT PRIMARY KEY NOT NULL, name TEXT NOT NULL, "
                "position INTEGER NOT NULL DEFAULT 0)")));
            QVERIFY(query.exec(QStringLiteral(
                "INSERT INTO topics (id, name, position) VALUES ('legacy', 'Legacy', 4)")));
        }
        raw.close();
    }
    QSqlDatabase::removeDatabase(connectionName);

    QVERIFY2(db().open(legacyPath), db().lastError().toUtf8().constData());
    auto topic = db().loadTopic(QStringLiteral("legacy"));
    QVERIFY(topic.has_value());
    QCOMPARE(topic->name, QStringLiteral("Legacy"));
    QVERIFY(topic->context.isEmpty());
    QVERIFY(db().setTopicContext(QStringLiteral("legacy"), QStringLiteral("Migrated")));
    QCOMPARE(db().loadTopic(QStringLiteral("legacy"))->context, QStringLiteral("Migrated"));
}

void TestChatDatabase::deleteTopicClearsSessionAssignment() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    QVERIFY(db().insertSession(session));
    const auto id = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertTopic(QStringLiteral("t1"), QStringLiteral("Research")));
    QVERIFY(db().setSessionTopic(id, QStringLiteral("t1")));
    QCOMPARE(db().loadSessions().first().topicId, QStringLiteral("t1"));
    // Deleting the topic keeps the chat but removes its topic assignment.
    QVERIFY(db().deleteTopic(QStringLiteral("t1")));
    QVERIFY(db().loadTopics().isEmpty());
    QCOMPARE(db().loadSessions().first().topicId, QString());
    QVERIFY(db().sessionIds().contains(id));
}

void TestChatDatabase::deleteTopicRemovesOwnedContent() {
    QVERIFY(db().insertTopic(QStringLiteral("t1"), QStringLiteral("Research")));
    QVERIFY(db().insertTopic(QStringLiteral("t2"), QStringLiteral("Other")));
    QVERIFY(db().setTopicDirectories(QStringLiteral("t1"),
                                     {{QStringLiteral("/tmp/one"), QStringLiteral("Hint")}}));
    QVERIFY(db().setTopicDirectories(QStringLiteral("t2"),
                                     {{QStringLiteral("/tmp/two"), QStringLiteral("Keep")}}));
    ImageAttachment image;
    image.data = QByteArrayLiteral("image");
    FileAttachment file;
    file.extractedText = QStringLiteral("text");
    QVERIFY(db().setTopicAttachments(QStringLiteral("t1"), {image}, {file}));

    QVERIFY(db().deleteTopic(QStringLiteral("t1")));
    QVERIFY(!db().loadTopic(QStringLiteral("t1")).has_value());
    QCOMPARE(db().queryScalar(QStringLiteral("SELECT COUNT(*) FROM topic_directories")).toInt(), 1);
    QCOMPARE(db().queryScalar(QStringLiteral("SELECT COUNT(*) FROM topic_images")).toInt(), 0);
    QCOMPARE(db().queryScalar(QStringLiteral("SELECT COUNT(*) FROM topic_files")).toInt(), 0);
    QCOMPARE(db().loadTopic(QStringLiteral("t2"))->directories.at(0).path,
             QStringLiteral("/tmp/two"));
}

void TestChatDatabase::deleteSessionsDeletedBeforePurgesOnlyOldDeleted() {
    ChatSession recent(QStringLiteral("recently deleted"), QStringLiteral("b"));
    ChatSession old(QStringLiteral("long deleted"), QStringLiteral("b"));
    ChatSession active(QStringLiteral("active"), QStringLiteral("b"));
    QVERIFY(db().insertSession(recent));
    QVERIFY(db().insertSession(old));
    QVERIFY(db().insertSession(active));
    const QDateTime now = QDateTime::currentDateTime();
    QVERIFY(db().setSessionDeletedAt(recent.id().toString(QUuid::WithoutBraces), now.addDays(-5)));
    QVERIFY(db().setSessionDeletedAt(old.id().toString(QUuid::WithoutBraces), now.addDays(-40)));
    const int removed = db().deleteSessionsDeletedBefore(now.addDays(-30));
    QCOMPARE(removed, 1);
    const auto ids = db().sessionIds();
    QCOMPARE(ids.size(), 2);
    QVERIFY(!ids.contains(old.id().toString(QUuid::WithoutBraces)));
    QVERIFY(ids.contains(recent.id().toString(QUuid::WithoutBraces)));
    QVERIFY(ids.contains(active.id().toString(QUuid::WithoutBraces)));
}

void TestChatDatabase::backendRoundTrip() {
    BackendConfig config;
    config.name = QStringLiteral("Ollama local");
    config.kind = BackendKind::Ollama;
    config.baseUrl = QStringLiteral("http://192.168.1.10:11434");
    config.apiKey = QStringLiteral("secret");
    config.defaultModel = QStringLiteral("llama3.2");
    config.enabled = false;
    config.contextWindow = 16384;
    db().insertBackend(config);
    QVERIFY(!db().loadBackends().isEmpty());
    const auto loaded = db().loadBackends();
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.at(0).name, QStringLiteral("Ollama local"));
    QCOMPARE(loaded.at(0).kind, BackendKind::Ollama);
    QCOMPARE(loaded.at(0).baseUrl, QStringLiteral("http://192.168.1.10:11434"));
    QCOMPARE(loaded.at(0).apiKey, QStringLiteral("secret"));
    QCOMPARE(loaded.at(0).defaultModel, QStringLiteral("llama3.2"));
    QVERIFY(!loaded.at(0).enabled);
    QCOMPARE(loaded.at(0).contextWindow, 16384);
}

void TestChatDatabase::backendUpdateOverwritesEntry() {
    BackendConfig config;
    config.name = QStringLiteral("before");
    config.kind = BackendKind::OpenAi;
    db().insertBackend(config);
    config.name = QStringLiteral("after");
    config.kind = BackendKind::Groq;
    config.enabled = false;
    config.contextWindow = 0;
    db().updateBackend(config);
    const auto loaded = db().loadBackends();
    QCOMPARE(loaded.size(), 1);
    QCOMPARE(loaded.at(0).name, QStringLiteral("after"));
    QCOMPARE(loaded.at(0).kind, BackendKind::Groq);
    QVERIFY(!loaded.at(0).enabled);
    QCOMPARE(loaded.at(0).contextWindow, 0);
}

void TestChatDatabase::backendDeleteRemovesEntry() {
    BackendConfig config;
    config.name = QStringLiteral("doomed");
    db().insertBackend(config);
    QVERIFY(!db().loadBackends().isEmpty());
    db().deleteBackend(config.id.toString(QUuid::WithoutBraces));
    QVERIFY(db().loadBackends().isEmpty());
    QVERIFY(db().loadBackends().isEmpty());
}

void TestChatDatabase::messagePaginationReturnsLastPage() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    for (int i = 0; i < 5; ++i) {
        const auto &message = session.appendMessage(Role::User, QStringLiteral("m%1").arg(i));
        QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                                   message.roleName(), message.content, message.timestamp));
    }
    const auto page = db().messagesForSession(sessionId, 2, 0);
    QCOMPARE(page.size(), 2);
    QCOMPARE(page.at(0).content, QStringLiteral("m3"));
    QCOMPARE(page.at(1).content, QStringLiteral("m4"));
}

void TestChatDatabase::messagePaginationSecondPageIsOlderMessages() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    for (int i = 0; i < 5; ++i) {
        const auto &message = session.appendMessage(Role::User, QStringLiteral("m%1").arg(i));
        QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                                   message.roleName(), message.content, message.timestamp));
    }
    const auto page = db().messagesForSession(sessionId, 2, 2);
    QCOMPARE(page.size(), 2);
    QCOMPARE(page.at(0).content, QStringLiteral("m1"));
    QCOMPARE(page.at(1).content, QStringLiteral("m2"));
}

void TestChatDatabase::messagePaginationBeyondEndIsEmpty() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto &message = session.appendMessage(Role::User, QStringLiteral("only"));
    QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                               message.roleName(), message.content, message.timestamp));
    QVERIFY(db().messagesForSession(sessionId, 10, 5).isEmpty());
}

void TestChatDatabase::messageCountMatchesStoredMessages() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    QCOMPARE(db().messageCount(sessionId), 0);
    for (int i = 0; i < 3; ++i) {
        const auto &message = session.appendMessage(Role::User, QStringLiteral("m%1").arg(i));
        QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                                   message.roleName(), message.content, message.timestamp));
    }
    QCOMPARE(db().messageCount(sessionId), 3);
}

void TestChatDatabase::throughputRoundTrip() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto &message = session.appendMessage(Role::Assistant, QStringLiteral("hi"));
    const auto messageId = message.id.toString(QUuid::WithoutBraces);
    QVERIFY(db().insertMessage(sessionId, messageId, message.roleName(), message.content,
                               message.timestamp));
    QVERIFY(db().setThroughput(messageId, 37.4));
    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).tokensPerSecond, 37.4);
}

void TestChatDatabase::imageAttachmentsRoundTrip() {
    ChatSession session(QStringLiteral("Images"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));

    Message message;
    message.role = Role::User;
    message.content = QStringLiteral("look at this");
    ImageAttachment image;
    image.mimeType = QStringLiteral("image/png");
    image.fileName = QStringLiteral("cat.png");
    image.width = 32;
    image.height = 16;
    image.resized = true;
    image.data = QByteArrayLiteral("\x89PNG\r\n\x1a\nfakebytes");
    message.images.push_back(image);
    session.appendMessage(message);

    QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                               message.roleName(), message.content, message.timestamp,
                               message.images));

    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).images.size(), 1);
    const auto &storedImage = stored.at(0).images.at(0);
    QCOMPARE(storedImage.mimeType, QStringLiteral("image/png"));
    QCOMPARE(storedImage.fileName, QStringLiteral("cat.png"));
    QCOMPARE(storedImage.width, 32);
    QCOMPARE(storedImage.height, 16);
    QVERIFY(storedImage.resized);
    QCOMPARE(storedImage.data, QByteArrayLiteral("\x89PNG\r\n\x1a\nfakebytes"));
}

void TestChatDatabase::deleteSessionRemovesImages() {
    ChatSession session(QStringLiteral("Images"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    Message message;
    message.role = Role::User;
    ImageAttachment image;
    image.mimeType = QStringLiteral("image/png");
    image.data = QByteArrayLiteral("fake");
    message.images.push_back(image);
    session.appendMessage(message);
    QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                               message.roleName(), message.content, message.timestamp,
                               message.images));
    QVERIFY(db().deleteSession(sessionId));
    QCOMPARE(db().messageCount(sessionId), 0);
    QCOMPARE(db().messagesForSession(sessionId).size(), 0);
}

void TestChatDatabase::fileAttachmentsRoundTrip() {
    ChatSession session(QStringLiteral("Files"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));

    Message message;
    message.role = Role::User;
    message.content = QStringLiteral("see attached");
    FileAttachment file;
    file.fileName = QStringLiteral("report.pdf");
    file.mimeType = QStringLiteral("application/pdf");
    file.sourcePath = QStringLiteral("/tmp/report.pdf");
    file.thumbnail = QByteArrayLiteral("\x89PNG\r\n\x1a\nthumbbytes");
    file.extractedText = QStringLiteral("extracted text");
    message.files.push_back(file);
    session.appendMessage(message);

    QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                               message.roleName(), message.content, message.timestamp,
                               message.images, message.files));

    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).files.size(), 1);
    const auto &storedFile = stored.at(0).files.at(0);
    QCOMPARE(storedFile.id, file.id);
    QCOMPARE(storedFile.fileName, QStringLiteral("report.pdf"));
    QCOMPARE(storedFile.mimeType, QStringLiteral("application/pdf"));
    QCOMPARE(storedFile.sourcePath, QStringLiteral("/tmp/report.pdf"));
    QCOMPARE(storedFile.thumbnail, QByteArrayLiteral("\x89PNG\r\n\x1a\nthumbbytes"));
    // The extracted text travels with the file row; the message content
    // keeps only what the user typed.
    QCOMPARE(storedFile.extractedText, QStringLiteral("extracted text"));
    QCOMPARE(stored.at(0).content, QStringLiteral("see attached"));
}

void TestChatDatabase::deleteSessionRemovesFiles() {
    ChatSession session(QStringLiteral("Files"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    Message message;
    message.role = Role::User;
    FileAttachment file;
    file.fileName = QStringLiteral("notes.txt");
    message.files.push_back(file);
    session.appendMessage(message);
    QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                               message.roleName(), message.content, message.timestamp,
                               message.images, message.files));
    QVERIFY(db().deleteSession(sessionId));
    QCOMPARE(db().messageCount(sessionId), 0);
    QCOMPARE(db().messagesForSession(sessionId).size(), 0);
}

void TestChatDatabase::fileThumbnailSurvivesRoundTrip() {
    ChatSession session(QStringLiteral("Thumbs"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));

    // A real PNG thumbnail blob (1x1 transparent pixel).
    QImage image(1, 1, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QByteArray png;
    QBuffer buffer(&png);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(image.save(&buffer, "PNG"));

    Message message;
    message.role = Role::User;
    FileAttachment file;
    file.fileName = QStringLiteral("doc.pdf");
    file.thumbnail = png;
    message.files.push_back(file);
    session.appendMessage(message);

    QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                               message.roleName(), message.content, message.timestamp,
                               message.images, message.files));

    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).files.size(), 1);
    QCOMPARE(stored.at(0).files.at(0).thumbnail, png);
    QVERIFY(!stored.at(0).files.at(0).decodeThumbnail().isNull());
}

void TestChatDatabase::toolResultMetadataRoundTrip() {
    ChatSession session(QStringLiteral("Tools"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));

    Message message;
    message.role = Role::Tool;
    message.content = QStringLiteral("echo: hi");
    message.toolCallId = QStringLiteral("call-1");
    message.toolName = QStringLiteral("srv__echo");
    QVERIFY2(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                                message.roleName(), message.content, message.timestamp, {}, {}, {},
                                {}, {}, -1, message.toolCallId, message.toolName),
             db().lastError().toUtf8().constData());

    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    const Message reloaded = messageFromStored(stored.first());
    QCOMPARE(reloaded.toolCallId, message.toolCallId);
    QCOMPARE(reloaded.toolName, message.toolName);
}

void TestChatDatabase::toolCallsRoundTrip() {
    ChatSession session(QStringLiteral("Tools"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));

    Message message;
    message.role = Role::Assistant;
    ToolCall call;
    call.id = QStringLiteral("call-1");
    call.name = QStringLiteral("srv__echo");
    call.arguments = QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")}};
    message.toolCalls.push_back(call);
    session.appendMessage(message);

    QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                               message.roleName(), message.content, message.timestamp, {}, {},
                               message.toolCalls));

    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).toolCalls.size(), 1);
    QCOMPARE(stored.at(0).toolCalls.at(0).id, QStringLiteral("call-1"));
    QCOMPARE(stored.at(0).toolCalls.at(0).name, QStringLiteral("srv__echo"));
    QCOMPARE(stored.at(0).toolCalls.at(0).arguments,
             QJsonObject({{QStringLiteral("text"), QStringLiteral("hi")}}));
    // Calls are stored as running until a result arrives.
    QCOMPARE(stored.at(0).toolCalls.at(0).status, ToolCallStatus::Running);
    QVERIFY(stored.at(0).toolCalls.at(0).result.isEmpty());
}

void TestChatDatabase::toolCallsSurviveReinsertUpsert() {
    // Real flow: the message row is inserted when the message is appended
    // (no tool calls yet), and persistToolCalls re-inserts the same id once
    // the model requested calls. The upsert must keep the tool calls (and
    // element order), otherwise they are gone after a reload.
    ChatSession session(QStringLiteral("Tools"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));

    Message message;
    message.role = Role::Assistant;
    session.appendMessage(message);
    const auto messageId = message.id.toString(QUuid::WithoutBraces);
    QVERIFY(db().insertMessage(sessionId, messageId, message.roleName(), message.content,
                               message.timestamp));

    ToolCall call;
    call.id = QStringLiteral("call-1");
    call.name = QStringLiteral("srv__echo");
    call.arguments = QJsonObject{{QStringLiteral("text"), QStringLiteral("hi")}};
    message.toolCalls.push_back(call);
    message.elementOrder = QStringList{QStringLiteral("tool:0")};
    QVERIFY(db().insertMessage(sessionId, messageId, message.roleName(), message.content,
                               message.timestamp, {}, {}, message.toolCalls, {},
                               message.elementOrder));

    // The tool result then arrives and updates the persisted call.
    QVERIFY(db().updateToolCallStatus(messageId, QStringLiteral("call-1"), ToolCallStatus::Done,
                                      QStringLiteral("echo: hi")));
    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QCOMPARE(stored.at(0).toolCalls.size(), 1);
    QCOMPARE(stored.at(0).toolCalls.at(0).id, QStringLiteral("call-1"));
    QCOMPARE(stored.at(0).toolCalls.at(0).status, ToolCallStatus::Done);
    QCOMPARE(stored.at(0).toolCalls.at(0).result, QStringLiteral("echo: hi"));
    QCOMPARE(stored.at(0).elementOrder, QStringList{QStringLiteral("tool:0")});
}

void TestChatDatabase::toolCallStatusUpdatePersists() {
    ChatSession session(QStringLiteral("Tools"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));

    Message message;
    message.role = Role::Assistant;
    ToolCall call;
    call.id = QStringLiteral("call-1");
    call.name = QStringLiteral("srv__echo");
    message.toolCalls.push_back(call);
    session.appendMessage(message);
    const auto messageId = message.id.toString(QUuid::WithoutBraces);
    QVERIFY(db().insertMessage(sessionId, messageId, message.roleName(), message.content,
                               message.timestamp, {}, {}, message.toolCalls));

    QVERIFY(db().updateToolCallStatus(messageId, QStringLiteral("call-1"), ToolCallStatus::Done,
                                      QStringLiteral("echo: hi")));
    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.at(0).toolCalls.at(0).status, ToolCallStatus::Done);
    QCOMPARE(stored.at(0).toolCalls.at(0).result, QStringLiteral("echo: hi"));

    QVERIFY(db().updateToolCallStatus(messageId, QStringLiteral("call-1"), ToolCallStatus::Failed,
                                      QStringLiteral("boom")));
    const auto storedAgain = db().messagesForSession(sessionId);
    QCOMPARE(storedAgain.at(0).toolCalls.at(0).status, ToolCallStatus::Failed);
    QCOMPARE(storedAgain.at(0).toolCalls.at(0).result, QStringLiteral("boom"));
}

void TestChatDatabase::toolCallStatusUpdateFailsForUnknownCall() {
    ChatSession session(QStringLiteral("Tools"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));

    Message message;
    message.role = Role::Assistant;
    ToolCall call;
    call.id = QStringLiteral("call-1");
    call.name = QStringLiteral("srv__echo");
    message.toolCalls.push_back(call);
    session.appendMessage(message);
    const auto messageId = message.id.toString(QUuid::WithoutBraces);
    QVERIFY(db().insertMessage(sessionId, messageId, message.roleName(), message.content,
                               message.timestamp, {}, {}, message.toolCalls));

    QVERIFY(!db().updateToolCallStatus(messageId, QStringLiteral("no-such-call"),
                                       ToolCallStatus::Done, QStringLiteral("x")));
    QVERIFY(!db().updateToolCallStatus(QUuid::createUuid().toString(QUuid::WithoutBraces),
                                       QStringLiteral("call-1"), ToolCallStatus::Done,
                                       QStringLiteral("x")));
}

void TestChatDatabase::toolCallsColumnDefaultsToEmpty() {
    // Simulate an older database row without tool-call state.
    ChatSession session(QStringLiteral("Legacy"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto message = session.appendMessage(Role::Assistant, QStringLiteral("hi"));
    QVERIFY(db().insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                               message.roleName(), message.content, message.timestamp));
    QVERIFY(db().executeRaw(QStringLiteral("UPDATE messages SET tool_calls = ''")));

    const auto stored = db().messagesForSession(sessionId);
    QCOMPARE(stored.size(), 1);
    QVERIFY(stored.at(0).toolCalls.isEmpty());
}

void TestChatDatabase::loadSessionsReturnsTimestampsOrderedByActivity() {
    ChatSession older(QStringLiteral("Older"), QStringLiteral("backend-1"));
    older.setCreatedAt(QDateTime(QDate(2024, 1, 1), QTime(10, 0)));
    older.setLastActivityAt(QDateTime(QDate(2024, 1, 2), QTime(10, 0)));
    ChatSession newer(QStringLiteral("Newer"), QStringLiteral("backend-1"));
    newer.setCreatedAt(QDateTime(QDate(2026, 10, 20), QTime(10, 0)));
    newer.setLastActivityAt(QDateTime(QDate(2026, 10, 23), QTime(10, 0)));
    QVERIFY(db().insertSession(older));
    QVERIFY(db().insertSession(newer));

    const auto sessions = db().loadSessions();
    QCOMPARE(sessions.size(), 2);
    // Newest activity first.
    QCOMPARE(sessions.at(0).id, newer.id().toString(QUuid::WithoutBraces));
    QCOMPARE(sessions.at(1).id, older.id().toString(QUuid::WithoutBraces));
    QCOMPARE(sessions.at(0).title, QStringLiteral("Newer"));
    QCOMPARE(sessions.at(0).lastActivityAt, newer.lastActivityAt());
    QCOMPARE(sessions.at(0).createdAt, newer.createdAt());
}

void TestChatDatabase::lastActivityColumnDefaultsToCreatedAt() {
    // Simulate an older database row that has last_activity_at = 0.
    ChatSession session(QStringLiteral("Legacy"), QStringLiteral("backend-1"));
    session.setCreatedAt(QDateTime(QDate(2024, 6, 1), QTime(10, 0)));
    QVERIFY(db().insertSession(session));
    QVERIFY(db().executeRaw(QStringLiteral("UPDATE sessions SET last_activity_at = 0")));

    const auto sessions = db().loadSessions();
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.at(0).lastActivityAt, sessions.at(0).createdAt);
}

void TestChatDatabase::frequentlyUsedModelsRanksTopFiveFromLastFiftyChats() {
    BackendConfig backend;
    backend.name = QStringLiteral("Backend");
    db().insertBackend(backend);
    const QString backendId = backend.id.toString(QUuid::WithoutBraces);
    const QStringList models{
        QStringLiteral("model-a"), QStringLiteral("model-b"), QStringLiteral("model-c"),
        QStringLiteral("model-d"), QStringLiteral("model-e"), QStringLiteral("model-f"),
    };
    const QVector<int> counts{6, 5, 4, 3, 2, 1};
    qint64 timestamp = 1000;
    for (qsizetype i = 0; i < models.size(); ++i) {
        for (int j = 0; j < counts.at(i); ++j) {
            ChatSession session(QStringLiteral("Chat"), backendId);
            session.setModel(models.at(i));
            const QDateTime activity = QDateTime::fromSecsSinceEpoch(timestamp++);
            session.setCreatedAt(activity);
            session.setLastActivityAt(activity);
            QVERIFY(db().insertSession(session));
        }
    }
    for (int i = 0; i < 29; ++i) {
        ChatSession session(QStringLiteral("Empty model"), backendId);
        const QDateTime activity = QDateTime::fromSecsSinceEpoch(timestamp++);
        session.setCreatedAt(activity);
        session.setLastActivityAt(activity);
        QVERIFY(db().insertSession(session));
    }
    for (int i = 0; i < 5; ++i) {
        ChatSession session(QStringLiteral("Old chat"), backendId);
        session.setModel(QStringLiteral("old-model"));
        const QDateTime activity = QDateTime::fromSecsSinceEpoch(i + 1);
        session.setCreatedAt(activity);
        session.setLastActivityAt(activity);
        QVERIFY(db().insertSession(session));
    }

    const QVector<StoredModelUsage> usage = db().frequentlyUsedModels();
    QCOMPARE(usage.size(), 5);
    for (int i = 0; i < usage.size(); ++i) {
        QCOMPARE(usage.at(i).backendId, backendId);
        QCOMPARE(usage.at(i).model, models.at(i));
        QCOMPARE(usage.at(i).chatCount, counts.at(i));
        QVERIFY(usage.at(i).lastActivityAt.isValid());
    }
}

void TestChatDatabase::frequentlyUsedModelsSeparatesBackendsAndSkipsUnavailableChats() {
    BackendConfig backendA;
    backendA.name = QStringLiteral("A");
    BackendConfig backendB;
    backendB.name = QStringLiteral("B");
    db().insertBackend(backendA);
    db().insertBackend(backendB);
    const QString idA = backendA.id.toString(QUuid::WithoutBraces);
    const QString idB = backendB.id.toString(QUuid::WithoutBraces);
    const auto insert = [this](const QString &backendId, const QString &model, qint64 timestamp) {
        ChatSession session(QStringLiteral("Chat"), backendId);
        session.setModel(model);
        const QDateTime activity = QDateTime::fromSecsSinceEpoch(timestamp);
        session.setCreatedAt(activity);
        session.setLastActivityAt(activity);
        QVERIFY(db().insertSession(session));
    };

    insert(idA, QStringLiteral("shared"), 100);
    insert(backendA.id.toString(), QStringLiteral("shared"), 200);
    insert(idB, QStringLiteral("shared"), 300);
    insert(idA, QStringLiteral("beta"), 400);
    insert(idA, QStringLiteral("alpha"), 100);
    insert(QStringLiteral("unknown"), QStringLiteral("unknown-model"), 600);
    insert(idA, QString(), 700);
    insert(idA, QStringLiteral("   "), 800);

    ChatSession deleted(QStringLiteral("Deleted"), idA);
    deleted.setModel(QStringLiteral("deleted-model"));
    const QDateTime deletedActivity = QDateTime::fromSecsSinceEpoch(500);
    deleted.setCreatedAt(deletedActivity);
    deleted.setLastActivityAt(deletedActivity);
    QVERIFY(db().insertSession(deleted));
    QVERIFY(db().setSessionDeletedAt(deleted.id().toString(QUuid::WithoutBraces), deletedActivity));

    const QVector<StoredModelUsage> usage = db().frequentlyUsedModels();
    QCOMPARE(usage.size(), 4);
    QCOMPARE(usage.at(0).backendId, idA);
    QCOMPARE(usage.at(0).model, QStringLiteral("shared"));
    QCOMPARE(usage.at(0).chatCount, 2);
    QCOMPARE(usage.at(1).backendId, idA);
    QCOMPARE(usage.at(1).model, QStringLiteral("beta"));
    QCOMPARE(usage.at(1).chatCount, 1);
    QCOMPARE(usage.at(2).backendId, idB);
    QCOMPARE(usage.at(2).model, QStringLiteral("shared"));
    QCOMPARE(usage.at(2).chatCount, 1);
    QCOMPARE(usage.at(3).backendId, idA);
    QCOMPARE(usage.at(3).model, QStringLiteral("alpha"));
    QCOMPARE(usage.at(3).chatCount, 1);
}

void TestChatDatabase::openUsesWalAndNormalSync() {
    QCOMPARE(db().queryScalar(QStringLiteral("PRAGMA journal_mode")).toString().toLower(),
             QStringLiteral("wal"));
    QCOMPARE(db().queryScalar(QStringLiteral("PRAGMA synchronous")).toInt(), 1);
}

void TestChatDatabase::persistStreamResultAsyncPersistsFinishedStream() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto message = session.appendMessage(Role::Assistant, QString());
    const auto messageId = message.id.toString(QUuid::WithoutBraces);
    QVERIFY(db().insertMessage(sessionId, messageId, message.roleName(), message.content,
                               message.timestamp));

    StreamResult result;
    result.messageId = messageId;
    result.content = QStringLiteral("full answer");
    result.reasoningSegments = QStringList{QStringLiteral("thinking hard")};
    result.elementOrder = QStringList{QStringLiteral("thinking:0"), QStringLiteral("text")};
    result.tokensPerSecond = 42.5;
    result.workingDurationMs = 4200;
    ChatDatabase::persistStreamResultAsync(m_filePath, result);

    QTRY_COMPARE_WITH_TIMEOUT(db().messagesForSession(sessionId).at(0).content,
                              QStringLiteral("full answer"), 5000);
    const auto stored = db().messagesForSession(sessionId);
    QVERIFY(!stored.at(0).streaming);
    QCOMPARE(stored.at(0).reasoningSegments, QStringList{QStringLiteral("thinking hard")});
    QCOMPARE(stored.at(0).elementOrder,
             QStringList({QStringLiteral("thinking:0"), QStringLiteral("text")}));
    QCOMPARE(stored.at(0).tokensPerSecond, 42.5);
    QTRY_COMPARE_WITH_TIMEOUT(db().messagesForSession(sessionId).at(0).workingDurationMs, 4200,
                              5000);
}

void TestChatDatabase::persistStreamResultAsyncPersistsFailure() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("backend-1"));
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(session));
    const auto message = session.appendMessage(Role::Assistant, QString());
    const auto messageId = message.id.toString(QUuid::WithoutBraces);
    QVERIFY(db().insertMessage(sessionId, messageId, message.roleName(), message.content,
                               message.timestamp));

    StreamResult result;
    result.messageId = messageId;
    result.error = QStringLiteral("connection refused");
    result.workingDurationMs = 1500;
    ChatDatabase::persistStreamResultAsync(m_filePath, result);

    QTRY_COMPARE_WITH_TIMEOUT(db().messagesForSession(sessionId).at(0).error,
                              QStringLiteral("connection refused"), 5000);
    const auto stored = db().messagesForSession(sessionId);
    QVERIFY(!stored.at(0).streaming);
    QTRY_COMPARE_WITH_TIMEOUT(db().messagesForSession(sessionId).at(0).workingDurationMs, 1500,
                              5000);
}

void TestChatDatabase::attachmentsLoadedOnlyForRequestedMessages() {
    ChatSession sessionA(QStringLiteral("A"), QStringLiteral("backend-1"));
    ChatSession sessionB(QStringLiteral("B"), QStringLiteral("backend-1"));
    const auto idA = sessionA.id().toString(QUuid::WithoutBraces);
    const auto idB = sessionB.id().toString(QUuid::WithoutBraces);
    QVERIFY(db().insertSession(sessionA));
    QVERIFY(db().insertSession(sessionB));

    Message first;
    first.role = Role::User;
    first.content = QStringLiteral("with image");
    ImageAttachment imageA;
    imageA.mimeType = QStringLiteral("image/png");
    imageA.fileName = QStringLiteral("a.png");
    imageA.data = QByteArrayLiteral("image-of-A");
    first.images.push_back(imageA);
    QVERIFY(db().insertMessage(idA, first.id.toString(QUuid::WithoutBraces), first.roleName(),
                               first.content, first.timestamp, first.images));

    Message second;
    second.role = Role::Assistant;
    second.content = QStringLiteral("with file");
    FileAttachment fileA;
    fileA.fileName = QStringLiteral("a.pdf");
    fileA.thumbnail = QByteArrayLiteral("thumb-of-A");
    second.files.push_back(fileA);
    QVERIFY(db().insertMessage(idA, second.id.toString(QUuid::WithoutBraces), second.roleName(),
                               second.content, second.timestamp, second.images, second.files));

    Message other;
    other.role = Role::User;
    other.content = QStringLiteral("other session");
    ImageAttachment imageB;
    imageB.mimeType = QStringLiteral("image/png");
    imageB.data = QByteArrayLiteral("image-of-B");
    other.images.push_back(imageB);
    QVERIFY(db().insertMessage(idB, other.id.toString(QUuid::WithoutBraces), other.roleName(),
                               other.content, other.timestamp, other.images));

    const auto all = db().messagesForSession(idA);
    QCOMPARE(all.size(), 2);
    QCOMPARE(all.at(0).images.size(), 1);
    QCOMPARE(all.at(0).images.at(0).data, QByteArrayLiteral("image-of-A"));
    QCOMPARE(all.at(0).files.size(), 0);
    QCOMPARE(all.at(1).images.size(), 0);
    QCOMPARE(all.at(1).files.size(), 1);
    QCOMPARE(all.at(1).files.at(0).fileName, QStringLiteral("a.pdf"));

    const auto page = db().messagesForSession(idA, 1, 0);
    QCOMPARE(page.size(), 1);
    QCOMPARE(page.at(0).content, QStringLiteral("with file"));
    QCOMPARE(page.at(0).files.size(), 1);
    QCOMPARE(page.at(0).images.size(), 0);

    const auto otherSession = db().messagesForSession(idB);
    QCOMPARE(otherSession.size(), 1);
    QCOMPARE(otherSession.at(0).images.size(), 1);
    QCOMPARE(otherSession.at(0).images.at(0).data, QByteArrayLiteral("image-of-B"));
}

// Seeds a session with one user and one assistant message; on success
// stores the session id string in idOut.
static void seedSessionWithMessages(ChatDatabase &db, ChatSession &session, QString &idOut,
                                    const QString &userText, const QString &assistantText) {
    const auto sessionId = session.id().toString(QUuid::WithoutBraces);
    QVERIFY(db.insertSession(session));
    const auto userMsg = session.appendMessage(Role::User, userText);
    QVERIFY(db.insertMessage(sessionId, userMsg.id.toString(QUuid::WithoutBraces),
                             userMsg.roleName(), userMsg.content, userMsg.timestamp));
    const auto assistantMsg = session.appendMessage(Role::Assistant, assistantText);
    QVERIFY(db.insertMessage(sessionId, assistantMsg.id.toString(QUuid::WithoutBraces),
                             assistantMsg.roleName(), assistantMsg.content,
                             assistantMsg.timestamp));
    idOut = sessionId;
}

void TestChatDatabase::searchSessionsFindsTitleAndContentMatches() {
    ChatSession byTitle(QStringLiteral("Kubernetes cluster setup"), QStringLiteral("b"));
    QString titleId;
    seedSessionWithMessages(db(), byTitle, titleId, QStringLiteral("hi"),
                            QStringLiteral("hello there"));
    ChatSession byContent(QStringLiteral("Random chat"), QStringLiteral("b"));
    QString contentId;
    seedSessionWithMessages(db(), byContent, contentId, QStringLiteral("how do I configure nginx?"),
                            QStringLiteral("edit the server block"));
    ChatSession noMatch(QStringLiteral("Cooking"), QStringLiteral("b"));
    QString otherId;
    seedSessionWithMessages(db(), noMatch, otherId, QStringLiteral("pasta"),
                            QStringLiteral("boil water"));

    // Title match.
    QCOMPARE(db().searchSessions(QStringLiteral("kubernetes")), QSet<QString>{titleId});
    // Content match (in a user message and in an assistant message).
    QCOMPARE(db().searchSessions(QStringLiteral("nginx")), QSet<QString>{contentId});
    QCOMPARE(db().searchSessions(QStringLiteral("server block")), QSet<QString>{contentId});
    // No match anywhere.
    QCOMPARE(db().searchSessions(QStringLiteral("zebra")), QSet<QString>{});
    QVERIFY(!db().searchSessions(QStringLiteral("kubernetes")).contains(otherId));
}

void TestChatDatabase::searchSessionsRequiresAllTerms() {
    ChatSession session(QStringLiteral("Deploy notes"), QStringLiteral("b"));
    QString id;
    seedSessionWithMessages(db(), session, id, QStringLiteral("docker compose up"),
                            QStringLiteral("use kubectl apply"));
    // Both terms occur (title + content) -> match.
    QCOMPARE(db().searchSessions(QStringLiteral("deploy kubectl")), QSet<QString>{id});
    // One term missing -> no match.
    QCOMPARE(db().searchSessions(QStringLiteral("deploy zebra")), QSet<QString>{});
    // Extra whitespace between terms is fine.
    QCOMPARE(db().searchSessions(QStringLiteral("  docker   compose  ")), QSet<QString>{id});
}

void TestChatDatabase::searchSessionsIsCaseInsensitiveAndEscapesWildcards() {
    ChatSession session(QStringLiteral("MiXeD Case Title"), QStringLiteral("b"));
    QString id;
    seedSessionWithMessages(db(), session, id, QStringLiteral("Hello World"),
                            QStringLiteral("plain answer"));
    // Case-insensitive on title and content.
    QCOMPARE(db().searchSessions(QStringLiteral("mixed case")), QSet<QString>{id});
    QCOMPARE(db().searchSessions(QStringLiteral("HELLO")), QSet<QString>{id});
    // LIKE wildcards in the query match literally, not as patterns.
    QCOMPARE(db().searchSessions(QStringLiteral("100%")), QSet<QString>{});
    ChatSession pct(QStringLiteral("Discounts"), QStringLiteral("b"));
    QString pctId;
    seedSessionWithMessages(db(), pct, pctId, QStringLiteral("100% off today"),
                            QStringLiteral("nice"));
    QCOMPARE(db().searchSessions(QStringLiteral("100%")), QSet<QString>{pctId});
    QCOMPARE(db().searchSessions(QStringLiteral("100_")), QSet<QString>{});
}

void TestChatDatabase::searchSessionsEmptyQueryMatchesNothing() {
    ChatSession session(QStringLiteral("Chat"), QStringLiteral("b"));
    QString id;
    seedSessionWithMessages(db(), session, id, QStringLiteral("hello"), QStringLiteral("hi"));
    QVERIFY(db().searchSessions(QStringLiteral("")).isEmpty());
    QVERIFY(db().searchSessions(QStringLiteral("   ")).isEmpty());
}

void TestChatDatabase::searchSessionsIncludesDeletedSessions() {
    ChatSession session(QStringLiteral("Deleted chat"), QStringLiteral("b"));
    QString id;
    seedSessionWithMessages(db(), session, id, QStringLiteral("needle in hay"),
                            QStringLiteral("answer"));
    QVERIFY(db().setSessionDeletedAt(id, QDateTime::currentDateTime()));
    QCOMPARE(db().searchSessions(QStringLiteral("needle")), QSet<QString>{id});
}

QTEST_GUILESS_MAIN(TestChatDatabase)
#include "tst_chatdatabase.moc"
