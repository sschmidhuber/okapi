#include "backends/ibackend.h"
#include "core/backendconfig.h"
#include "core/chatsession.h"
#include "core/chattitlegenerator.h"
#include "core/message.h"

#include <QSignalSpy>
#include <QTimer>
#include <QtTest>

#include <memory>

using namespace okapi;

namespace {

// What the stub backend answers and what it recorded from the request.
struct StubState {
    QString answer = QStringLiteral("Qt 6 migration");
    QString failWith;
    int requests = 0;
    int cancels = 0;
    QString lastModel;
    QString lastPrompt;
};

class StubBackend : public IBackend {
public:
    StubBackend(BackendConfig config, StubState *state)
        : IBackend(std::move(config)), m_state(state) {}

    void listModels() override {}

    void sendMessage(ChatSession *session, const QString &model,
                     const QUuid &continueMessageId = {}) override {
        ++m_state->requests;
        m_state->lastModel = model;
        if (!session->messages().isEmpty())
            m_state->lastPrompt = session->messages().constFirst().content;
        QString accumulated;
        QString accumulatedReasoning;
        const QUuid id =
            beginAssistantMessage(session, continueMessageId, accumulated, accumulatedReasoning);
        QTimer::singleShot(0, this, [this, id] {
            if (!m_state->failWith.isEmpty()) {
                emit failed(id, m_state->failWith, 500);
                return;
            }
            emit tokenReceived(id, m_state->answer);
            emit finished(id);
        });
    }

    void cancel() override { ++m_state->cancels; }

private:
    StubState *m_state;
};

BackendConfig stubConfig() {
    BackendConfig config;
    config.name = QStringLiteral("Stub backend");
    config.kind = BackendKind::Ollama;
    return config;
}

QVector<Message> conversation() {
    QVector<Message> messages;
    Message user;
    user.role = Role::User;
    user.content = QStringLiteral("How do I port the app to Qt 6?");
    messages.push_back(user);
    Message assistant;
    assistant.role = Role::Assistant;
    assistant.content = QStringLiteral("Start with the build system, then the deprecated APIs.");
    messages.push_back(assistant);
    return messages;
}

} // namespace

class TestChatTitleGenerator : public QObject {
    Q_OBJECT

private slots:
    void assistantReplyCountIgnoresFailedAndEmptyReplies();
    void titleTurnsAreFirstAndThirdAnswer();
    void buildPromptListsTheConversation();
    void buildPromptSkipsEmptyConversations();
    void buildPromptTruncatesLongMessages();
    void buildPromptKeepsOnlyTheOpeningOfLongChats();
    void sanitizeTitleTakesTheFirstCleanLine();
    void sanitizeTitleKeepsMeaningfulPunctuation();
    void sanitizeTitleRejectsDecorationsOnly();
    void sanitizeTitleTruncatesLongTitles();
    void generateEmitsTheGeneratedTitle();
    void generateSendsTheConversationToTheCheapModel();
    void generateReportsBackendFailure();
    void generateReportsMissingBackend();
    void generateReportsUnusableAnswer();
    void generateAbandonsThePreviousRequest();
    void generateRejectsEmptyConversations();
};

void TestChatTitleGenerator::assistantReplyCountIgnoresFailedAndEmptyReplies() {
    QVector<Message> messages;
    Message user;
    user.role = Role::User;
    user.content = QStringLiteral("question");
    messages.push_back(user);
    Message system;
    system.role = Role::System;
    system.content = QStringLiteral("system prompt");
    messages.push_back(system);
    for (const QString &content : {QStringLiteral("first answer"), QStringLiteral("  ")}) {
        Message assistant;
        assistant.role = Role::Assistant;
        assistant.content = content;
        messages.push_back(assistant);
    }
    Message toolOnly;
    toolOnly.role = Role::Assistant;
    toolOnly.toolCalls.push_back({.id = QStringLiteral("call-1"), .name = QStringLiteral("tool")});
    messages.push_back(toolOnly);
    Message failed;
    failed.role = Role::Assistant;
    failed.content = QStringLiteral("error text");
    failed.error = QStringLiteral("boom");
    messages.push_back(failed);

    QCOMPARE(ChatTitleGenerator::assistantReplyCount(messages), 1);
}

void TestChatTitleGenerator::titleTurnsAreFirstAndThirdAnswer() {
    QVERIFY(ChatTitleGenerator::isTitleTurn(1));
    QVERIFY(!ChatTitleGenerator::isTitleTurn(0));
    QVERIFY(!ChatTitleGenerator::isTitleTurn(2));
    QVERIFY(ChatTitleGenerator::isTitleTurn(3));
    QVERIFY(!ChatTitleGenerator::isTitleTurn(4));
}

void TestChatTitleGenerator::buildPromptListsTheConversation() {
    const QString prompt = ChatTitleGenerator::buildPrompt(conversation());
    QVERIFY(prompt.contains(QStringLiteral("User: How do I port the app to Qt 6?")));
    QVERIFY(prompt.contains(
        QStringLiteral("Assistant: Start with the build system, then the deprecated APIs.")));
    // The model is told to answer with the title only.
    QVERIFY(prompt.endsWith(QStringLiteral("Title:")));
}

void TestChatTitleGenerator::buildPromptSkipsEmptyConversations() {
    QVERIFY(ChatTitleGenerator::buildPrompt({}).isEmpty());

    QVector<Message> messages;
    Message system;
    system.role = Role::System;
    system.content = QStringLiteral("system prompt");
    messages.push_back(system);
    Message blank;
    blank.role = Role::User;
    blank.content = QStringLiteral(" \n ");
    messages.push_back(blank);
    QVERIFY(ChatTitleGenerator::buildPrompt(messages).isEmpty());
}

void TestChatTitleGenerator::buildPromptTruncatesLongMessages() {
    QVector<Message> messages;
    Message user;
    user.role = Role::User;
    user.content = QStringLiteral("x").repeated(2000);
    messages.push_back(user);

    const QString prompt = ChatTitleGenerator::buildPrompt(messages);
    QVERIFY(prompt.size() < 1000);
    QVERIFY(prompt.contains(QStringLiteral("\u2026")));
}

void TestChatTitleGenerator::buildPromptKeepsOnlyTheOpeningOfLongChats() {
    QVector<Message> messages;
    for (int i = 0; i < 20; ++i) {
        Message user;
        user.role = Role::User;
        user.content = QStringLiteral("question %1").arg(i);
        messages.push_back(user);
    }

    const QString prompt = ChatTitleGenerator::buildPrompt(messages);
    QVERIFY(prompt.contains(QStringLiteral("question 0")));
    QVERIFY(prompt.contains(QStringLiteral("question 5")));
    QVERIFY(!prompt.contains(QStringLiteral("question 6")));
}

void TestChatTitleGenerator::sanitizeTitleTakesTheFirstCleanLine() {
    QCOMPARE(ChatTitleGenerator::sanitizeTitle(QStringLiteral("\"Qt 6 migration\"")),
             QStringLiteral("Qt 6 migration"));
    QCOMPARE(ChatTitleGenerator::sanitizeTitle(QStringLiteral("**Qt 6 migration**")),
             QStringLiteral("Qt 6 migration"));
    QCOMPARE(ChatTitleGenerator::sanitizeTitle(QStringLiteral("Title: Qt 6 migration.")),
             QStringLiteral("Qt 6 migration"));
    QCOMPARE(
        ChatTitleGenerator::sanitizeTitle(QStringLiteral("\n\n  Qt 6   migration  \nmore text")),
        QStringLiteral("Qt 6 migration"));
    QCOMPARE(ChatTitleGenerator::sanitizeTitle(QStringLiteral("\u201cQt 6 migration\u201d")),
             QStringLiteral("Qt 6 migration"));
}

void TestChatTitleGenerator::sanitizeTitleKeepsMeaningfulPunctuation() {
    QCOMPARE(ChatTitleGenerator::sanitizeTitle(QStringLiteral("Why is Qt 6 so fast?")),
             QStringLiteral("Why is Qt 6 so fast?"));
    QCOMPARE(ChatTitleGenerator::sanitizeTitle(QStringLiteral("Okapi (Beta)")),
             QStringLiteral("Okapi (Beta)"));
}

void TestChatTitleGenerator::sanitizeTitleRejectsDecorationsOnly() {
    QVERIFY(ChatTitleGenerator::sanitizeTitle(QString()).isEmpty());
    QVERIFY(ChatTitleGenerator::sanitizeTitle(QStringLiteral("   \n  ")).isEmpty());
    QVERIFY(ChatTitleGenerator::sanitizeTitle(QStringLiteral("\"\"")).isEmpty());
    QVERIFY(ChatTitleGenerator::sanitizeTitle(QStringLiteral("...")).isEmpty());
}

void TestChatTitleGenerator::sanitizeTitleTruncatesLongTitles() {
    const QString title = ChatTitleGenerator::sanitizeTitle(QStringLiteral("word ").repeated(40));
    QCOMPARE(title.size(), 41);
    QVERIFY(title.endsWith(QStringLiteral("\u2026")));
}

void TestChatTitleGenerator::generateEmitsTheGeneratedTitle() {
    StubState state;
    state.answer = QStringLiteral("\"Qt 6 migration\"");
    ChatTitleGenerator generator;
    generator.setBackendFactory([&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new StubBackend(config, &state));
    });
    QSignalSpy readySpy(&generator, &ChatTitleGenerator::titleReady);
    QSignalSpy failedSpy(&generator, &ChatTitleGenerator::failed);

    generator.generate(stubConfig(), QStringLiteral("cheap-model"), conversation());
    QVERIFY(readySpy.wait(5000));
    QCOMPARE(readySpy.first().at(0).toString(), QStringLiteral("Qt 6 migration"));
    QCOMPARE(failedSpy.count(), 0);
    QCOMPARE(state.lastModel, QStringLiteral("cheap-model"));
    QVERIFY(!generator.busy());
}

void TestChatTitleGenerator::generateSendsTheConversationToTheCheapModel() {
    StubState state;
    ChatTitleGenerator generator;
    generator.setBackendFactory([&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new StubBackend(config, &state));
    });
    QSignalSpy readySpy(&generator, &ChatTitleGenerator::titleReady);

    generator.generate(stubConfig(), QStringLiteral("cheap-model"), conversation());
    QVERIFY(readySpy.wait(5000));
    QCOMPARE(state.requests, 1);
    QVERIFY(state.lastPrompt.contains(QStringLiteral("How do I port the app to Qt 6?")));
}

void TestChatTitleGenerator::generateReportsBackendFailure() {
    StubState state;
    state.failWith = QStringLiteral("quota exceeded");
    ChatTitleGenerator generator;
    generator.setBackendFactory([&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new StubBackend(config, &state));
    });
    QSignalSpy readySpy(&generator, &ChatTitleGenerator::titleReady);
    QSignalSpy failedSpy(&generator, &ChatTitleGenerator::failed);

    generator.generate(stubConfig(), QStringLiteral("cheap-model"), conversation());
    QVERIFY(failedSpy.wait(5000));
    QCOMPARE(failedSpy.first().at(0).toString(), QStringLiteral("quota exceeded"));
    QCOMPARE(readySpy.count(), 0);
    QVERIFY(!generator.busy());
}

void TestChatTitleGenerator::generateReportsMissingBackend() {
    ChatTitleGenerator generator;
    generator.setBackendFactory([](const BackendConfig &) { return std::unique_ptr<IBackend>(); });
    QSignalSpy failedSpy(&generator, &ChatTitleGenerator::failed);

    generator.generate(stubConfig(), QStringLiteral("cheap-model"), conversation());
    QCOMPARE(failedSpy.count(), 1);
    QVERIFY(failedSpy.first().at(0).toString().contains(QStringLiteral("Stub backend")));
}

void TestChatTitleGenerator::generateReportsUnusableAnswer() {
    StubState state;
    state.answer = QStringLiteral("\"\"");
    ChatTitleGenerator generator;
    generator.setBackendFactory([&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new StubBackend(config, &state));
    });
    QSignalSpy readySpy(&generator, &ChatTitleGenerator::titleReady);
    QSignalSpy failedSpy(&generator, &ChatTitleGenerator::failed);

    generator.generate(stubConfig(), QStringLiteral("cheap-model"), conversation());
    QVERIFY(failedSpy.wait(5000));
    QCOMPARE(readySpy.count(), 0);
}

void TestChatTitleGenerator::generateAbandonsThePreviousRequest() {
    StubState state;
    ChatTitleGenerator generator;
    generator.setBackendFactory([&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new StubBackend(config, &state));
    });
    QSignalSpy readySpy(&generator, &ChatTitleGenerator::titleReady);

    generator.generate(stubConfig(), QStringLiteral("cheap-model"), conversation());
    generator.generate(stubConfig(), QStringLiteral("cheap-model"), conversation());
    QVERIFY(readySpy.wait(5000));
    QTest::qWait(50);
    QCOMPARE(state.requests, 2);
    // The abandoned first request was stopped, and only one title arrived.
    QCOMPARE(state.cancels, 1);
    QCOMPARE(readySpy.count(), 1);
}

void TestChatTitleGenerator::generateRejectsEmptyConversations() {
    ChatTitleGenerator generator;
    int factoryCalls = 0;
    generator.setBackendFactory([&factoryCalls](const BackendConfig &) {
        ++factoryCalls;
        return std::unique_ptr<IBackend>();
    });
    QSignalSpy failedSpy(&generator, &ChatTitleGenerator::failed);

    generator.generate(stubConfig(), QStringLiteral("cheap-model"), {});
    QCOMPARE(failedSpy.count(), 1);
    QCOMPARE(factoryCalls, 0);
    QVERIFY(!generator.busy());
}

QTEST_GUILESS_MAIN(TestChatTitleGenerator)
#include "tst_chattitlegenerator.moc"
