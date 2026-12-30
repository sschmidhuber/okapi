#include "core/topiccontext.h"

#include "core/builtinsettings.h"
#include "storage/chatdatabase.h"

#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

class TestTopicContext : public QObject {
    Q_OBJECT

private slots:
    void init();
    void basePromptWorksWithoutTopicContent();
    void topicContentAndAttachmentsAreCombined();
    void directoriesAreFilteredAgainAtInjectionTime();
    void emptyTopicDoesNotCreateSystemMessage();

private:
    QTemporaryDir m_tempDir;
    ChatDatabase m_database;
    BuiltinSettings m_settings;
};

void TestTopicContext::init() {
    m_database.close();
    static int counter = 0;
    QVERIFY(m_tempDir.isValid());
    const QString path =
        m_tempDir.filePath(QStringLiteral("topic-context-%1.sqlite").arg(counter++));
    QVERIFY2(m_database.open(path), m_database.lastError().toUtf8().constData());
    m_settings.setReadDirectories({});
    m_settings.setReadWriteDirectories({});
}

void TestTopicContext::basePromptWorksWithoutTopicContent() {
    auto message = TopicContext::buildMessage(QStringLiteral("Base prompt"), QString(), m_database,
                                              m_settings);
    QVERIFY(message.has_value());
    QCOMPARE(message->role, Role::System);
    QCOMPARE(message->content, QStringLiteral("Base prompt"));
    QVERIFY(message->images.isEmpty());
    QVERIFY(message->files.isEmpty());

    QVERIFY(!TopicContext::buildMessage(QString(), QString(), m_database, m_settings).has_value());
    QVERIFY(
        !TopicContext::buildMessage(QString(), QStringLiteral("missing"), m_database, m_settings)
             .has_value());
    message = TopicContext::buildMessage(QStringLiteral("Base prompt"), QStringLiteral("missing"),
                                         m_database, m_settings);
    QVERIFY(message.has_value());
    QCOMPARE(message->content, QStringLiteral("Base prompt"));
}

void TestTopicContext::topicContentAndAttachmentsAreCombined() {
    QTemporaryDir allowed;
    QTemporaryDir outside;
    QVERIFY(allowed.isValid());
    QVERIFY(outside.isValid());
    m_settings.setReadDirectories({allowed.path()});
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-1"), QStringLiteral("Research")));
    QVERIFY(m_database.setTopicContext(QStringLiteral("topic-1"),
                                       QStringLiteral("Prefer primary sources")));
    QVERIFY(m_database.setTopicDirectories(QStringLiteral("topic-1"),
                                           {{allowed.path(), QStringLiteral("Allowed hint")},
                                            {outside.path(), QStringLiteral("Secret hint")}}));
    ImageAttachment image;
    image.mimeType = QStringLiteral("image/png");
    image.fileName = QStringLiteral("chart.png");
    image.data = QByteArrayLiteral("image-data");
    FileAttachment file;
    file.fileName = QStringLiteral("notes.txt");
    file.extractedText = QStringLiteral("Extracted topic notes");
    QVERIFY(m_database.setTopicAttachments(QStringLiteral("topic-1"), {image}, {file}));

    auto message = TopicContext::buildMessage(QStringLiteral("Base prompt"),
                                              QStringLiteral("topic-1"), m_database, m_settings);
    QVERIFY(message.has_value());
    QCOMPARE(message->role, Role::System);
    QVERIFY(message->content.contains(QStringLiteral("Base prompt")));
    QVERIFY(message->content.contains(QStringLiteral("Topic: Research")));
    QVERIFY(message->content.contains(QStringLiteral("Prefer primary sources")));
    QVERIFY(message->content.contains(QFileInfo(allowed.path()).canonicalFilePath()));
    QVERIFY(message->content.contains(QStringLiteral("Allowed hint")));
    QVERIFY(!message->content.contains(outside.path()));
    QVERIFY(!message->content.contains(QStringLiteral("Secret hint")));
    QCOMPARE(message->images.size(), 1);
    QCOMPARE(message->images.at(0).data, QByteArrayLiteral("image-data"));
    QCOMPARE(message->files.size(), 1);
    QVERIFY(message->textForModel().contains(QStringLiteral("[Attached file: notes.txt]")));
    QVERIFY(message->textForModel().contains(QStringLiteral("Extracted topic notes")));

    message =
        TopicContext::buildMessage(QString(), QStringLiteral("topic-1"), m_database, m_settings);
    QVERIFY(message.has_value());
    QVERIFY(message->content.contains(QStringLiteral("Topic: Research")));
}

void TestTopicContext::directoriesAreFilteredAgainAtInjectionTime() {
    QTemporaryDir allowed;
    QVERIFY(allowed.isValid());
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-1"), QStringLiteral("Research")));
    QVERIFY(m_database.setTopicDirectories(QStringLiteral("topic-1"),
                                           {{allowed.path(), QStringLiteral("Hint")}}));
    m_settings.setReadDirectories({allowed.path()});
    auto message =
        TopicContext::buildMessage(QString(), QStringLiteral("topic-1"), m_database, m_settings);
    QVERIFY(message.has_value());
    QVERIFY(message->content.contains(QFileInfo(allowed.path()).canonicalFilePath()));

    m_settings.setReadDirectories({});
    message =
        TopicContext::buildMessage(QString(), QStringLiteral("topic-1"), m_database, m_settings);
    QVERIFY(!message.has_value());

    m_settings.setReadWriteDirectories({allowed.path()});
    message =
        TopicContext::buildMessage(QString(), QStringLiteral("topic-1"), m_database, m_settings);
    QVERIFY(message.has_value());
    QVERIFY(message->content.contains(QStringLiteral("Hint")));

    m_settings.setReadWriteDirectories({});
    QVERIFY(
        !TopicContext::buildMessage(QString(), QStringLiteral("topic-1"), m_database, m_settings)
             .has_value());
}

void TestTopicContext::emptyTopicDoesNotCreateSystemMessage() {
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-1"), QStringLiteral("Empty")));
    QVERIFY(
        !TopicContext::buildMessage(QString(), QStringLiteral("topic-1"), m_database, m_settings)
             .has_value());
    const auto message = TopicContext::buildMessage(
        QStringLiteral("Base"), QStringLiteral("topic-1"), m_database, m_settings);
    QVERIFY(message.has_value());
    QCOMPARE(message->content, QStringLiteral("Base"));
}

QTEST_GUILESS_MAIN(TestTopicContext)
#include "tst_topiccontext.moc"
