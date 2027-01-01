#include "ui/topicspage.h"

#include "storage/chatdatabase.h"

#include <QApplication>
#include <QBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QSignalSpy>
#include <QtTest>

using namespace okapi;

namespace {

StoredTopic makeTopic(const QString &id, const QString &name) {
    return StoredTopic{.id = id, .name = name};
}

} // namespace

class TestTopicsPage : public QObject {
    Q_OBJECT

private slots:
    void listsAllTopicsAndEmitsManagementActions();
    void selectionAndLayoutSurviveChanges();
};

void TestTopicsPage::listsAllTopicsAndEmitsManagementActions() {
    TopicsPage page;
    auto *list = page.findChild<QListWidget *>(QStringLiteral("topicsList"));
    auto *empty = page.findChild<QLabel *>(QStringLiteral("topicsEmptyLabel"));
    auto *open = page.findChild<QPushButton *>(QStringLiteral("topicsOpenButton"));
    auto *create = page.findChild<QPushButton *>(QStringLiteral("topicsNewButton"));
    auto *remove = page.findChild<QPushButton *>(QStringLiteral("topicsDeleteButton"));
    QVERIFY(list);
    QVERIFY(empty);
    QVERIFY(open);
    QVERIFY(create);
    QVERIFY(remove);

    page.setTopics({makeTopic(QStringLiteral("t1"), QStringLiteral("Research")),
                    makeTopic(QStringLiteral("t2"), QStringLiteral("Work"))});
    QCOMPARE(list->count(), 2);
    QCOMPARE(list->item(0)->text(), QStringLiteral("Research"));
    QCOMPARE(list->item(1)->text(), QStringLiteral("Work"));
    QCOMPARE(page.selectedTopicId(), QStringLiteral("t1"));
    QVERIFY(!list->isHidden());
    QVERIFY(empty->isHidden());
    QVERIFY(open->isEnabled());
    QVERIFY(create->isEnabled());
    QVERIFY(remove->isEnabled());

    list->setCurrentRow(1);
    QSignalSpy openSpy(&page, &TopicsPage::topicOpenRequested);
    open->click();
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.takeFirst().at(0).toString(), QStringLiteral("t2"));
    emit list->itemActivated(list->item(0));
    QCOMPARE(openSpy.count(), 1);
    QCOMPARE(openSpy.takeFirst().at(0).toString(), QStringLiteral("t1"));

    QSignalSpy createSpy(&page, &TopicsPage::topicCreateRequested);
    create->click();
    QCOMPARE(createSpy.count(), 1);
    QSignalSpy deleteSpy(&page, &TopicsPage::topicDeleteRequested);
    list->setCurrentRow(1);
    remove->click();
    QCOMPARE(deleteSpy.count(), 1);
    QCOMPARE(deleteSpy.takeFirst().at(0).toString(), QStringLiteral("t2"));

    page.setTopics({});
    QCOMPARE(list->count(), 0);
    QVERIFY(page.selectedTopicId().isEmpty());
    QVERIFY(list->isHidden());
    QVERIFY(!empty->isHidden());
    QVERIFY(!open->isEnabled());
    QVERIFY(!remove->isEnabled());
    QVERIFY(create->isEnabled());
}

void TestTopicsPage::selectionAndLayoutSurviveChanges() {
    TopicsPage page;
    auto *list = page.findChild<QListWidget *>(QStringLiteral("topicsList"));
    auto *buttons = page.findChild<QBoxLayout *>(QStringLiteral("topicsButtonLayout"));
    QVERIFY(list);
    QVERIFY(buttons);
    page.setTopics({makeTopic(QStringLiteral("t1"), QStringLiteral("Research")),
                    makeTopic(QStringLiteral("t2"), QStringLiteral("Work"))});
    list->setCurrentRow(1);
    page.setTopics({makeTopic(QStringLiteral("t1"), QStringLiteral("Research")),
                    makeTopic(QStringLiteral("t2"), QStringLiteral("Work")),
                    makeTopic(QStringLiteral("t3"), QStringLiteral("Personal"))});
    QCOMPARE(page.selectedTopicId(), QStringLiteral("t2"));
    QCOMPARE(list->count(), 3);

    page.setTopics({makeTopic(QStringLiteral("t1"), QStringLiteral("Research")),
                    makeTopic(QStringLiteral("t3"), QStringLiteral("Personal"))});
    QCOMPARE(page.selectedTopicId(), QStringLiteral("t1"));
    QCOMPARE(list->count(), 2);

    page.resize(900, 600);
    page.show();
    QVERIFY(QTest::qWaitForWindowExposed(&page));
    QCOMPARE(buttons->direction(), QBoxLayout::LeftToRight);
    page.resize(360, 640);
    QVERIFY(QTest::qWaitFor([buttons]() { return buttons->direction() == QBoxLayout::TopToBottom; },
                            1000));
    QVERIFY(list->width() <= page.width());
    page.resize(900, 600);
    QVERIFY(QTest::qWaitFor([buttons]() { return buttons->direction() == QBoxLayout::LeftToRight; },
                            1000));
}

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestTopicsPage test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_topicspage.moc"
