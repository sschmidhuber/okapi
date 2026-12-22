#include "ui/followuppanel.h"

#include <QApplication>
#include <QCommandLinkButton>
#include <QLabel>
#include <QSignalSpy>
#include <QtTest>

using namespace okapi;

class TestFollowUpPanel : public QObject {
    Q_OBJECT

private slots:
    void rendersQuestionAndNativeOptions();
    void rendersSuggestionsWithoutQuestion();
    void clearHidesAndRemovesOptions();
};

void TestFollowUpPanel::rendersQuestionAndNativeOptions() {
    FollowUpPanel panel;
    FollowUpRequest request;
    request.question = QStringLiteral("Which step should run next?");
    request.options = {
        {.heading = QStringLiteral("Build"), .text = QStringLiteral("Build the project")},
        {.text = QStringLiteral("Run the tests")},
    };
    panel.setRequest(request);
    panel.show();

    QVERIFY(panel.isVisible());
    auto *question = panel.findChild<QLabel *>(QStringLiteral("followUpQuestion"));
    QVERIFY(question);
    QCOMPARE(question->text(), request.question);
    QVERIFY(question->wordWrap());
    auto *first = panel.findChild<QCommandLinkButton *>(QStringLiteral("followUpOption0"));
    auto *second = panel.findChild<QCommandLinkButton *>(QStringLiteral("followUpOption1"));
    QVERIFY(first);
    QVERIFY(second);
    QCOMPARE(first->text(), QStringLiteral("Build"));
    QCOMPARE(first->description(), QStringLiteral("Build the project"));
    QCOMPARE(second->text(), QStringLiteral("Answer 2"));
    QCOMPARE(second->description(), QStringLiteral("Run the tests"));

    QSignalSpy selectedSpy(&panel, &FollowUpPanel::optionSelected);
    second->click();
    QCOMPARE(selectedSpy.count(), 1);
    QCOMPARE(selectedSpy.first().first().toString(), QStringLiteral("Run the tests"));
}

void TestFollowUpPanel::rendersSuggestionsWithoutQuestion() {
    FollowUpPanel panel;
    FollowUpRequest request;
    request.options = {
        {.text = QStringLiteral("One")},
        {.text = QStringLiteral("Two")},
        {.text = QStringLiteral("Three")},
    };
    panel.setRequest(request);
    panel.show();

    auto *question = panel.findChild<QLabel *>(QStringLiteral("followUpQuestion"));
    QVERIFY(question);
    QVERIFY(question->isHidden());
    QCOMPARE(panel.findChildren<QCommandLinkButton *>().size(), 3);
    auto *first = panel.findChild<QCommandLinkButton *>(QStringLiteral("followUpOption0"));
    QVERIFY(first);
    QCOMPARE(first->text(), QStringLiteral("Suggestion 1"));
}

void TestFollowUpPanel::clearHidesAndRemovesOptions() {
    FollowUpPanel panel;
    FollowUpRequest request;
    request.options = {
        {.text = QStringLiteral("One")},
        {.text = QStringLiteral("Two")},
    };
    panel.setRequest(request);
    panel.show();
    QVERIFY(panel.isVisible());

    panel.clear();
    QVERIFY(panel.isHidden());
    QTest::qWait(0);
    QCOMPARE(panel.findChildren<QCommandLinkButton *>().size(), 0);
}

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestFollowUpPanel test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_followuppanel.moc"
