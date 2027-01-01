#include "ui/topicdialog.h"

#include "core/builtinsettings.h"
#include "ui/topicpage.h"

#include <QApplication>
#include <QBoxLayout>
#include <QDialogButtonBox>
#include <QFile>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

class TestTopicDialog : public QObject {
    Q_OBJECT

private slots:
    void init();
    void collectsCompleteDraftWithoutPersisting();
    void layoutAdaptsToDialogWidth();

private:
    QTemporaryDir m_tempDir;
    ChatDatabase m_database;
    BuiltinSettings m_settings;
};

void TestTopicDialog::init() {
    m_database.close();
    static int counter = 0;
    QVERIFY(m_tempDir.isValid());
    const QString path =
        m_tempDir.filePath(QStringLiteral("topic-dialog-%1.sqlite").arg(counter++));
    QVERIFY2(m_database.open(path), m_database.lastError().toUtf8().constData());
    m_settings.setReadDirectories({});
    m_settings.setReadWriteDirectories({});
}

void TestTopicDialog::collectsCompleteDraftWithoutPersisting() {
    QTemporaryDir allowed;
    QVERIFY(allowed.isValid());
    m_settings.setReadDirectories({allowed.path()});
    const QString filePath = allowed.filePath(QStringLiteral("notes.txt"));
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QVERIFY(file.write(QByteArrayLiteral("Dialog file")) > 0);
    file.close();

    TopicDialog dialog(&m_database, &m_settings);
    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("topicNameEdit"));
    auto *page = dialog.findChild<TopicPage *>();
    QVERIFY(name);
    QVERIFY(page);
    QVERIFY(page->isEnabled());
    QVERIFY(page->topicId().isEmpty());
    auto *tabs = dialog.findChild<QTabWidget *>(QStringLiteral("topicTabs"));
    auto *newChat = dialog.findChild<QPushButton *>(QStringLiteral("topicNewChatButton"));
    QVERIFY(tabs);
    QVERIFY(newChat);
    QCOMPARE(tabs->count(), 3);
    QVERIFY(!tabs->isTabEnabled(2));
    QVERIFY(!newChat->isEnabled());
    name->setText(QStringLiteral("  Research  "));
    dialog.findChild<QPlainTextEdit *>(QStringLiteral("topicContextEdit"))
        ->setPlainText(QStringLiteral("Dialog context"));
    QString error;
    QVERIFY2(page->addFile(filePath, &error), qPrintable(error));
    QVERIFY2(page->addDirectory(allowed.path(), QStringLiteral("Dialog hint"), &error),
             qPrintable(error));

    QCOMPARE(dialog.topicName(), QStringLiteral("Research"));
    QCOMPARE(dialog.context(), QStringLiteral("Dialog context"));
    QCOMPARE(dialog.files().size(), 1);
    QCOMPARE(dialog.directories().size(), 1);
    QCOMPARE(dialog.directories().constFirst().hint, QStringLiteral("Dialog hint"));
    QCOMPARE(m_database.queryScalar(QStringLiteral("SELECT COUNT(*) FROM topics")).toInt(), 0);

    auto *create = dialog.findChild<QPushButton *>(QStringLiteral("topicCreateButton"));
    QVERIFY(create);
    create->click();
    QCOMPARE(dialog.result(), QDialog::Accepted);
    QCOMPARE(m_database.queryScalar(QStringLiteral("SELECT COUNT(*) FROM topics")).toInt(), 0);

    TopicDialog cancelled(&m_database, &m_settings);
    cancelled.findChild<QLineEdit *>(QStringLiteral("topicNameEdit"))
        ->setText(QStringLiteral("Discard"));
    cancelled.findChild<QPlainTextEdit *>(QStringLiteral("topicContextEdit"))
        ->setPlainText(QStringLiteral("Discard"));
    auto *buttons = cancelled.findChild<QDialogButtonBox *>(QStringLiteral("topicDialogButtons"));
    QVERIFY(buttons);
    buttons->button(QDialogButtonBox::Cancel)->click();
    QCOMPARE(cancelled.result(), QDialog::Rejected);
    QCOMPARE(m_database.queryScalar(QStringLiteral("SELECT COUNT(*) FROM topics")).toInt(), 0);
}

void TestTopicDialog::layoutAdaptsToDialogWidth() {
    TopicDialog dialog(&m_database, &m_settings);
    auto *nameLayout = dialog.findChild<QBoxLayout *>(QStringLiteral("topicNameLayout"));
    auto *buttons = dialog.findChild<QDialogButtonBox *>(QStringLiteral("topicDialogButtons"));
    QVERIFY(nameLayout);
    QVERIFY(buttons);

    dialog.resize(820, 780);
    dialog.show();
    QVERIFY(QTest::qWaitForWindowExposed(&dialog));
    QCOMPARE(nameLayout->direction(), QBoxLayout::LeftToRight);
    QCOMPARE(buttons->orientation(), Qt::Horizontal);

    dialog.resize(360, 700);
    QVERIFY(QTest::qWaitFor(
        [nameLayout, buttons]() {
            return nameLayout->direction() == QBoxLayout::TopToBottom &&
                   buttons->orientation() == Qt::Vertical;
        },
        1000));

    dialog.resize(820, 780);
    QVERIFY(QTest::qWaitFor(
        [nameLayout, buttons]() {
            return nameLayout->direction() == QBoxLayout::LeftToRight &&
                   buttons->orientation() == Qt::Horizontal;
        },
        1000));
}

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestTopicDialog test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_topicdialog.moc"
