#include "ui/followuppanel.h"

#include <QApplication>
#include <QCommandLinkButton>
#include <QGridLayout>
#include <QLabel>
#include <QScrollArea>
#include <QSignalSpy>
#include <QToolButton>
#include <QtTest>

using namespace okapi;

namespace {

FollowUpRequest makeRequest(int count) {
    FollowUpRequest request;
    for (int i = 0; i < count; ++i) {
        FollowUpOption option;
        option.text = QStringLiteral("Option %1").arg(i + 1);
        request.options.append(option);
    }
    return request;
}

QGridLayout *optionsLayout(FollowUpPanel &panel) {
    auto *widget = panel.findChild<QWidget *>(QStringLiteral("followUpOptions"));
    return widget ? qobject_cast<QGridLayout *>(widget->layout()) : nullptr;
}

void expectPosition(QGridLayout *layout, FollowUpPanel &panel, int index, int expectedRow,
                    int expectedColumn) {
    auto *button =
        panel.findChild<QCommandLinkButton *>(QStringLiteral("followUpOption%1").arg(index));
    QVERIFY(button);
    int row = -1;
    int column = -1;
    int rowSpan = 0;
    int columnSpan = 0;
    layout->getItemPosition(layout->indexOf(button), &row, &column, &rowSpan, &columnSpan);
    QCOMPARE(row, expectedRow);
    QCOMPARE(column, expectedColumn);
}

} // namespace

class TestFollowUpPanel : public QObject {
    Q_OBJECT

private slots:
    void rendersQuestionAndNativeOptions();
    void keyboardShortcutsSelectOptions();
    void closeButtonHidesAndEmitsCloseRequested();
    void columnsFollowOptionCountWhenSpaceAllows_data();
    void columnsFollowOptionCountWhenSpaceAllows();
    void columnsWrapOnNarrowWidths();
    void clearHidesAndRemovesOptions();
};

void TestFollowUpPanel::rendersQuestionAndNativeOptions() {
    FollowUpPanel panel;
    panel.resize(900, 400);
    FollowUpRequest request;
    request.question = QStringLiteral("Which step should run next?");
    request.options = {
        {.heading = QStringLiteral("Build"), .text = QStringLiteral("Build the project")},
        {.text = QStringLiteral("Run the tests")},
    };
    panel.setRequest(request);
    panel.show();
    QTest::qWait(0);

    QVERIFY(panel.isVisible());
    auto *question = panel.findChild<QLabel *>(QStringLiteral("followUpQuestion"));
    QVERIFY(question);
    QCOMPARE(question->text(), request.question);
    QVERIFY(question->wordWrap());
    auto *first = panel.findChild<QCommandLinkButton *>(QStringLiteral("followUpOption0"));
    auto *second = panel.findChild<QCommandLinkButton *>(QStringLiteral("followUpOption1"));
    QVERIFY(first);
    QVERIFY(second);
    QCOMPARE(first->text(), QStringLiteral("Ctrl + 1  ·  Build"));
    QCOMPARE(first->description(), QStringLiteral("Build the project"));
    QCOMPARE(second->text(), QStringLiteral("Ctrl + 2  ·  Answer 2"));
    QCOMPARE(second->description(), QStringLiteral("Run the tests"));
    auto *close = panel.findChild<QToolButton *>(QStringLiteral("followUpCloseButton"));
    QVERIFY(close);
    QVERIFY(close->x() > panel.width() / 2);

    QSignalSpy selectedSpy(&panel, &FollowUpPanel::optionSelected);
    second->click();
    QCOMPARE(selectedSpy.count(), 1);
    QCOMPARE(selectedSpy.first().first().toString(), QStringLiteral("Run the tests"));
}

void TestFollowUpPanel::keyboardShortcutsSelectOptions() {
    FollowUpPanel panel;
    panel.setRequest(makeRequest(3));
    panel.show();
    QVERIFY(QTest::qWaitForWindowExposed(&panel));
    panel.activateWindow();
    QSignalSpy selectedSpy(&panel, &FollowUpPanel::optionSelected);

    QTest::keyClick(&panel, Qt::Key_2, Qt::ControlModifier);
    QCOMPARE(selectedSpy.count(), 1);
    QCOMPARE(selectedSpy.first().first().toString(), QStringLiteral("Option 2"));

    panel.clear();
    QTest::keyClick(&panel, Qt::Key_1, Qt::ControlModifier);
    QCOMPARE(selectedSpy.count(), 1);
}

void TestFollowUpPanel::closeButtonHidesAndEmitsCloseRequested() {
    FollowUpPanel panel;
    panel.resize(600, 300);
    panel.setRequest(makeRequest(2));
    panel.show();
    QTest::qWait(0);
    auto *close = panel.findChild<QToolButton *>(QStringLiteral("followUpCloseButton"));
    QVERIFY(close);
    QVERIFY(close->x() > panel.width() / 2);
    QSignalSpy closeSpy(&panel, &FollowUpPanel::closeRequested);
    QSignalSpy selectedSpy(&panel, &FollowUpPanel::optionSelected);

    close->click();
    QVERIFY(panel.isHidden());
    QCOMPARE(closeSpy.count(), 1);
    QCOMPARE(selectedSpy.count(), 0);
}

void TestFollowUpPanel::columnsFollowOptionCountWhenSpaceAllows_data() {
    QTest::addColumn<int>("optionCount");
    QTest::newRow("one") << 1;
    QTest::newRow("two") << 2;
    QTest::newRow("three") << 3;
    QTest::newRow("four") << 4;
}

void TestFollowUpPanel::columnsFollowOptionCountWhenSpaceAllows() {
    QFETCH(int, optionCount);
    FollowUpPanel panel;
    panel.resize(1200, 400);
    panel.setRequest(makeRequest(optionCount));
    panel.show();
    QTest::qWait(0);

    auto *layout = optionsLayout(panel);
    QVERIFY(layout);
    for (int i = 0; i < optionCount; ++i)
        expectPosition(layout, panel, i, 0, i);
}

void TestFollowUpPanel::columnsWrapOnNarrowWidths() {
    FollowUpPanel panel;
    panel.resize(1200, 400);
    panel.setRequest(makeRequest(4));
    panel.show();
    QTest::qWait(0);
    auto *layout = optionsLayout(panel);
    QVERIFY(layout);
    for (int i = 0; i < 4; ++i)
        expectPosition(layout, panel, i, 0, i);

    panel.resize(520, 400);
    QTest::qWait(50);
    for (int i = 0; i < 4; ++i)
        expectPosition(layout, panel, i, i / 2, i % 2);
    auto *scrollArea = panel.findChild<QScrollArea *>(QStringLiteral("followUpScrollArea"));
    auto *options = panel.findChild<QWidget *>(QStringLiteral("followUpOptions"));
    QVERIFY(scrollArea && options);
    QVERIFY(options->width() <= scrollArea->viewport()->width());

    panel.resize(260, 400);
    QTest::qWait(50);
    for (int i = 0; i < 4; ++i)
        expectPosition(layout, panel, i, i, 0);
    QVERIFY(options->width() <= scrollArea->viewport()->width());
}

void TestFollowUpPanel::clearHidesAndRemovesOptions() {
    FollowUpPanel panel;
    panel.setRequest(makeRequest(2));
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
