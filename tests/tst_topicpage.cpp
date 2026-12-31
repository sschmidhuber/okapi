#include "ui/topicpage.h"

#include "core/builtinsettings.h"
#include "core/chatsession.h"

#include <QApplication>
#include <QBoxLayout>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSignalSpy>
#include <QTabWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

namespace {

void writeFile(const QString &path, const QByteArray &content) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        qFatal("Could not create topic page test fixture");
    file.write(content);
}

} // namespace

class TestTopicPage : public QObject {
    Q_OBJECT

private slots:
    void init();
    void contextAndDirectoriesAreEditedAndPersisted();
    void filesAreSnapshotsAndPermissionsAreEnforced();
    void draftKeepsChangesInMemory();
    void directoryPermissionsAreReadOnlyAndUpdate();
    void tabsOrganizeContextFilesAndChats();
    void layoutAdaptsToAvailableSize();
    void switchingTopicsSavesContextAndReloadsAttachments();

private:
    QTemporaryDir m_tempDir;
    ChatDatabase m_database;
    BuiltinSettings m_settings;
};

void TestTopicPage::init() {
    m_database.close();
    static int counter = 0;
    QVERIFY(m_tempDir.isValid());
    const QString path = m_tempDir.filePath(QStringLiteral("topic-page-%1.sqlite").arg(counter++));
    QVERIFY2(m_database.open(path), m_database.lastError().toUtf8().constData());
    m_settings.setReadDirectories({});
    m_settings.setReadWriteDirectories({});
}

void TestTopicPage::contextAndDirectoriesAreEditedAndPersisted() {
    QTemporaryDir allowed;
    QTemporaryDir outside;
    QVERIFY(allowed.isValid());
    QVERIFY(outside.isValid());
    m_settings.setReadDirectories({allowed.path()});
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-1"), QStringLiteral("Research")));
    TopicPage page(&m_database, &m_settings);
    QVERIFY(page.setTopic(QStringLiteral("topic-1")));
    page.setTopicName(QStringLiteral("Renamed"));
    QCOMPARE(page.findChild<QLabel *>(QStringLiteral("topicTitleLabel"))->text(),
             QStringLiteral("Renamed"));

    auto *context = page.findChild<QPlainTextEdit *>(QStringLiteral("topicContextEdit"));
    QVERIFY(context);
    context->setPlainText(QStringLiteral("Use primary sources"));
    page.findChild<QPushButton *>(QStringLiteral("topicSaveContextButton"))->click();
    QCOMPARE(m_database.loadTopic(QStringLiteral("topic-1"))->context,
             QStringLiteral("Use primary sources"));

    QString error;
    QVERIFY(page.addDirectory(allowed.path(), QStringLiteral("Initial hint"), &error));
    QVERIFY(!page.addDirectory(outside.path(), QStringLiteral("Secret"), &error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!page.addDirectory(allowed.path(), QString(), &error));
    auto *table = page.findChild<QTableWidget *>(QStringLiteral("topicDirectoriesTable"));
    QVERIFY(table);
    QCOMPARE(table->rowCount(), 1);
    table->item(0, 1)->setText(QStringLiteral("Updated hint"));
    QCOMPARE(m_database.loadTopic(QStringLiteral("topic-1"))->directories.at(0).hint,
             QStringLiteral("Updated hint"));

    table->selectRow(0);
    page.findChild<QPushButton *>(QStringLiteral("topicRemoveDirectoriesButton"))->click();
    QVERIFY(m_database.loadTopic(QStringLiteral("topic-1"))->directories.isEmpty());
    QVERIFY(page.addDirectory(allowed.path(), QStringLiteral("Hint"), &error));
    QVERIFY(page.removeDirectory(allowed.path(), &error));
    QVERIFY(page.directories().isEmpty());
}

void TestTopicPage::filesAreSnapshotsAndPermissionsAreEnforced() {
    QTemporaryDir allowed;
    QTemporaryDir outside;
    QVERIFY(allowed.isValid());
    QVERIFY(outside.isValid());
    m_settings.setReadDirectories({allowed.path()});
    const QString textPath = allowed.filePath(QStringLiteral("notes.txt"));
    const QString imagePath = allowed.filePath(QStringLiteral("image.png"));
    const QString secretPath = outside.filePath(QStringLiteral("secret.txt"));
    writeFile(textPath, QByteArrayLiteral("Topic file text"));
    writeFile(secretPath, QByteArrayLiteral("Secret"));
    QImage image(3, 2, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(imagePath, "PNG"));
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-1"), QStringLiteral("Research")));
    TopicPage page(&m_database, &m_settings);
    QVERIFY(page.setTopic(QStringLiteral("topic-1")));

    QString error;
    QVERIFY(!page.addFile(secretPath, &error));
    QVERIFY(m_database.loadTopic(QStringLiteral("topic-1"))->files.isEmpty());
    QVERIFY(page.addFile(textPath, &error));
    QVERIFY(page.addFile(imagePath, &error));
    QVERIFY(!page.addFile(textPath, &error));

    auto stored = m_database.loadTopic(QStringLiteral("topic-1"));
    QCOMPARE(stored->files.size(), 1);
    QCOMPARE(stored->images.size(), 1);
    QCOMPARE(stored->files.at(0).extractedText, QStringLiteral("Topic file text"));
    QCOMPARE(stored->files.at(0).sourcePath, QFileInfo(textPath).canonicalFilePath());
    QCOMPARE(stored->images.at(0).sourcePath, QFileInfo(imagePath).canonicalFilePath());
    QVERIFY(!stored->images.at(0).decode().isNull());
    auto *list = page.findChild<QListWidget *>(QStringLiteral("topicFilesList"));
    QCOMPARE(list->count(), 2);

    list->setCurrentRow(0);
    page.findChild<QPushButton *>(QStringLiteral("topicRemoveFilesButton"))->click();
    stored = m_database.loadTopic(QStringLiteral("topic-1"));
    QVERIFY(stored->images.isEmpty());
    QCOMPARE(stored->files.size(), 1);
    QVERIFY(page.removeFile(stored->files.at(0).id, &error));
    QVERIFY(m_database.loadTopic(QStringLiteral("topic-1"))->files.isEmpty());

    m_settings.setReadDirectories({});
    QVERIFY(!page.addFile(textPath, &error));
}

void TestTopicPage::draftKeepsChangesInMemory() {
    QTemporaryDir allowed;
    QVERIFY(allowed.isValid());
    m_settings.setReadDirectories({allowed.path()});
    const QString filePath = allowed.filePath(QStringLiteral("draft.txt"));
    writeFile(filePath, QByteArrayLiteral("Draft file"));

    TopicPage page(&m_database, &m_settings);
    page.startDraft();
    QVERIFY(page.isEnabled());
    QVERIFY(page.topicId().isEmpty());
    page.findChild<QPlainTextEdit *>(QStringLiteral("topicContextEdit"))
        ->setPlainText(QStringLiteral("Draft context"));
    QString error;
    QVERIFY2(page.addFile(filePath, &error), qPrintable(error));
    QVERIFY2(page.addDirectory(allowed.path(), QStringLiteral("Draft hint"), &error),
             qPrintable(error));

    QCOMPARE(page.context(), QStringLiteral("Draft context"));
    QCOMPARE(page.files().size(), 1);
    QCOMPARE(page.directories().size(), 1);
    QVERIFY(page.saveContext(&error));
    QCOMPARE(m_database.queryScalar(QStringLiteral("SELECT COUNT(*) FROM topics")).toInt(), 0);
}

void TestTopicPage::directoryPermissionsAreReadOnlyAndUpdate() {
    QTemporaryDir readOnly;
    QTemporaryDir readWrite;
    QVERIFY(readOnly.isValid());
    QVERIFY(readWrite.isValid());
    m_settings.setReadDirectories({readOnly.path()});
    m_settings.setReadWriteDirectories({readWrite.path()});
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-1"), QStringLiteral("Research")));
    TopicPage page(&m_database, &m_settings);
    QVERIFY(page.setTopic(QStringLiteral("topic-1")));
    QString error;
    QVERIFY2(page.addDirectory(readOnly.path(), QString(), &error), qPrintable(error));
    QVERIFY2(page.addDirectory(readWrite.path(), QString(), &error), qPrintable(error));

    auto *table = page.findChild<QTableWidget *>(QStringLiteral("topicDirectoriesTable"));
    QVERIFY(table);
    QCOMPARE(table->columnCount(), 3);
    QCOMPARE(table->horizontalHeaderItem(2)->text(), QStringLiteral("Permissions"));
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Read-only"));
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("Read/write"));
    QVERIFY(!table->item(0, 2)->flags().testFlag(Qt::ItemIsEditable));
    QVERIFY(!table->item(1, 2)->flags().testFlag(Qt::ItemIsEditable));

    m_settings.setReadDirectories({});
    m_settings.setReadWriteDirectories({readOnly.path()});
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("Read/write"));
    QCOMPARE(table->item(1, 2)->text(), QStringLiteral("No access"));
    m_settings.setReadWriteDirectories({});
    QCOMPARE(table->item(0, 2)->text(), QStringLiteral("No access"));
}

void TestTopicPage::tabsOrganizeContextFilesAndChats() {
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-1"), QStringLiteral("First topic")));
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-2"), QStringLiteral("Second topic")));
    const QDateTime now = QDateTime::currentDateTime();
    ChatSession first(QStringLiteral("First chat"), QStringLiteral("backend"));
    ChatSession second(QStringLiteral("Second chat"), QStringLiteral("backend"));
    ChatSession other(QStringLiteral("Other chat"), QStringLiteral("backend"));
    ChatSession deleted(QStringLiteral("Deleted chat"), QStringLiteral("backend"));
    first.setTopicId(QStringLiteral("topic-1"));
    second.setTopicId(QStringLiteral("topic-1"));
    other.setTopicId(QStringLiteral("topic-2"));
    deleted.setTopicId(QStringLiteral("topic-1"));
    first.setLastActivityAt(now.addSecs(-60));
    second.setLastActivityAt(now);
    other.setLastActivityAt(now.addSecs(120));
    deleted.setLastActivityAt(now.addSecs(60));
    deleted.setDeletedAt(now);

    TopicPage page(&m_database, &m_settings);
    page.setSessions({&first, &second, &other, &deleted});
    QVERIFY(page.setTopic(QStringLiteral("topic-1")));
    auto *tabs = page.findChild<QTabWidget *>(QStringLiteral("topicTabs"));
    QVERIFY(tabs);
    QCOMPARE(tabs->count(), 3);
    QCOMPARE(tabs->tabText(0), QStringLiteral("Context"));
    QCOMPARE(tabs->tabText(1), QStringLiteral("Files and Directories"));
    QCOMPARE(tabs->tabText(2), QStringLiteral("Chats"));
    QCOMPARE(tabs->widget(0)->objectName(), QStringLiteral("topicContextTab"));
    QCOMPARE(tabs->widget(1)->objectName(), QStringLiteral("topicFilesDirectoriesTab"));
    QCOMPARE(tabs->widget(2)->objectName(), QStringLiteral("topicChatsTab"));

    auto *chats = page.findChild<QListWidget *>(QStringLiteral("topicChatsList"));
    auto *empty = page.findChild<QLabel *>(QStringLiteral("topicChatsEmptyLabel"));
    auto *open = page.findChild<QPushButton *>(QStringLiteral("topicOpenChatButton"));
    auto *newChat = page.findChild<QPushButton *>(QStringLiteral("topicNewChatButton"));
    QVERIFY(chats);
    QVERIFY(empty);
    QVERIFY(open);
    QVERIFY(newChat);
    QCOMPARE(chats->count(), 2);
    QCOMPARE(chats->item(0)->text(), QStringLiteral("Second chat"));
    QCOMPARE(chats->item(1)->text(), QStringLiteral("First chat"));
    QVERIFY(empty->isHidden());
    QVERIFY(!chats->isHidden());
    QVERIFY(newChat->isEnabled());

    tabs->setCurrentIndex(2);
    chats->setCurrentRow(1);
    QVERIFY(open->isEnabled());
    QSignalSpy openSpy(&page, &TopicPage::chatOpenRequested);
    open->click();
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.takeFirst().at(0).value<QUuid>(), first.id());
    QSignalSpy newChatSpy(&page, &TopicPage::newChatRequested);
    newChat->click();
    QCOMPARE(newChatSpy.count(), 1);
    QCOMPARE(newChatSpy.takeFirst().at(0).toString(), QStringLiteral("topic-1"));

    page.startDraft();
    QVERIFY(!tabs->isTabEnabled(2));
    QVERIFY(!newChat->isEnabled());
    QCOMPARE(chats->count(), 0);
    QVERIFY(!empty->isHidden());
    QCOMPARE(tabs->currentIndex(), 0);
    QVERIFY(page.setTopic(QStringLiteral("topic-1")));
    QVERIFY(tabs->isTabEnabled(2));
    QCOMPARE(chats->count(), 2);
    page.focusContext();
    QCOMPARE(tabs->currentIndex(), 0);
}

void TestTopicPage::layoutAdaptsToAvailableSize() {
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-1"), QStringLiteral("Research")));
    TopicPage page(&m_database, &m_settings);
    QVERIFY(page.setTopic(QStringLiteral("topic-1")));
    auto *scrollArea = page.findChild<QScrollArea *>(QStringLiteral("topicScrollArea"));
    auto *content = page.findChild<QWidget *>(QStringLiteral("topicContent"));
    auto *tabs = page.findChild<QTabWidget *>(QStringLiteral("topicTabs"));
    auto *context = page.findChild<QPlainTextEdit *>(QStringLiteral("topicContextEdit"));
    auto *files = page.findChild<QListWidget *>(QStringLiteral("topicFilesList"));
    auto *directories = page.findChild<QTableWidget *>(QStringLiteral("topicDirectoriesTable"));
    auto *fileButtons = page.findChild<QBoxLayout *>(QStringLiteral("topicFileButtonsLayout"));
    auto *directoryButtons =
        page.findChild<QBoxLayout *>(QStringLiteral("topicDirectoryButtonsLayout"));
    auto *chatButtons = page.findChild<QBoxLayout *>(QStringLiteral("topicChatButtonsLayout"));
    QVERIFY(scrollArea);
    QVERIFY(content);
    QVERIFY(tabs);
    QVERIFY(context);
    QVERIFY(files);
    QVERIFY(directories);
    QVERIFY(fileButtons);
    QVERIFY(directoryButtons);
    QVERIFY(chatButtons);
    QCOMPARE(scrollArea->horizontalScrollBarPolicy(), Qt::ScrollBarAlwaysOff);
    QCOMPARE(context->maximumHeight(), QWIDGETSIZE_MAX);
    QCOMPARE(files->maximumHeight(), QWIDGETSIZE_MAX);
    QCOMPARE(directories->maximumHeight(), QWIDGETSIZE_MAX);

    page.resize(900, 700);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QCOMPARE(fileButtons->direction(), QBoxLayout::LeftToRight);
    QCOMPARE(directoryButtons->direction(), QBoxLayout::LeftToRight);
    QCOMPARE(chatButtons->direction(), QBoxLayout::LeftToRight);
    const int initialContextHeight = context->height();
    page.resize(900, 950);
    QVERIFY(QTest::qWaitFor(
        [context, initialContextHeight]() { return context->height() > initialContextHeight; },
        1000));

    tabs->setCurrentIndex(1);
    QTest::qWait(0);
    const int initialFilesHeight = files->height();
    const int initialDirectoriesHeight = directories->height();
    page.resize(900, 1100);
    QVERIFY(QTest::qWaitFor(
        [files, directories, initialFilesHeight, initialDirectoriesHeight]() {
            return files->height() > initialFilesHeight &&
                   directories->height() > initialDirectoriesHeight;
        },
        1000));

    page.resize(360, 640);
    QVERIFY(QTest::qWaitFor(
        [fileButtons, directoryButtons, chatButtons]() {
            return fileButtons->direction() == QBoxLayout::TopToBottom &&
                   directoryButtons->direction() == QBoxLayout::TopToBottom &&
                   chatButtons->direction() == QBoxLayout::TopToBottom;
        },
        1000));
    QTest::qWait(0);
    QVERIFY(content->width() <= scrollArea->viewport()->width());

    page.resize(900, 700);
    QVERIFY(QTest::qWaitFor(
        [fileButtons, directoryButtons, chatButtons]() {
            return fileButtons->direction() == QBoxLayout::LeftToRight &&
                   directoryButtons->direction() == QBoxLayout::LeftToRight &&
                   chatButtons->direction() == QBoxLayout::LeftToRight;
        },
        1000));
}

void TestTopicPage::switchingTopicsSavesContextAndReloadsAttachments() {
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-1"), QStringLiteral("First")));
    QVERIFY(m_database.insertTopic(QStringLiteral("topic-2"), QStringLiteral("Second")));
    ImageAttachment image;
    image.fileName = QStringLiteral("second.png");
    image.data = QByteArrayLiteral("image");
    FileAttachment file;
    file.fileName = QStringLiteral("second.txt");
    file.extractedText = QStringLiteral("Second file");
    QVERIFY(m_database.setTopicAttachments(QStringLiteral("topic-2"), {image}, {file}));

    TopicPage page(&m_database, &m_settings);
    QVERIFY(page.setTopic(QStringLiteral("topic-1")));
    page.findChild<QPlainTextEdit *>(QStringLiteral("topicContextEdit"))
        ->setPlainText(QStringLiteral("Unsaved context"));
    QVERIFY(page.setTopic(QStringLiteral("topic-2")));
    QCOMPARE(m_database.loadTopic(QStringLiteral("topic-1"))->context,
             QStringLiteral("Unsaved context"));
    QCOMPARE(page.images().size(), 1);
    QCOMPARE(page.files().size(), 1);
    QCOMPARE(page.findChild<QListWidget *>(QStringLiteral("topicFilesList"))->count(), 2);

    QString error;
    QVERIFY(!page.setTopic(QStringLiteral("missing"), &error));
    QCOMPARE(page.topicId(), QStringLiteral("topic-2"));
    QVERIFY(page.setTopic(QString(), &error));
    QVERIFY(page.topicId().isEmpty());
    QVERIFY(!page.isEnabled());
}

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestTopicPage test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_topicpage.moc"
