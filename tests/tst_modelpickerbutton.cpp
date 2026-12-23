#include "ui/modelpickerbutton.h"

#include <QApplication>
#include <QMenu>
#include <QSignalSpy>
#include <QtTest>

using namespace okapi;

namespace {

QMenu *frequentlyUsedMenu(ModelPickerButton &picker) {
    for (QAction *action : picker.menu()->actions()) {
        if (action->text() == QStringLiteral("Frequently Used"))
            return action->menu();
    }
    return nullptr;
}

} // namespace

class TestModelPickerButton : public QObject {
    Q_OBJECT

private slots:
    void frequentlyUsedSectionIsFirstAndSelectsModel();
    void frequentlyUsedSectionCapsEntriesAndShowsPlaceholder();
};

void TestModelPickerButton::frequentlyUsedSectionIsFirstAndSelectsModel() {
    ModelPickerButton picker;
    const QString idA = QUuid::createUuid().toString();
    const QString idB = QUuid::createUuid().toString();
    picker.setBackends(
        {qMakePair(QStringLiteral("Backend A"), idA), qMakePair(QStringLiteral("Backend B"), idB)},
        {{idA, {QStringLiteral("a1")}}, {idB, {QStringLiteral("b1")}}});
    QVERIFY(picker.menu());
    QVERIFY(!frequentlyUsedMenu(picker));

    picker.setFrequentlyUsedModels(
        {qMakePair(idB, QStringLiteral("b1")), qMakePair(idA, QStringLiteral("a1"))});
    picker.setBackendAndModel(QStringLiteral("Backend A"), idA, QStringLiteral("a1"));
    const QList<QAction *> actions = picker.menu()->actions();
    QCOMPARE(actions.size(), 4);
    QCOMPARE(actions.at(0)->text(), QStringLiteral("Frequently Used"));
    QVERIFY(actions.at(1)->isSeparator());
    QMenu *section = frequentlyUsedMenu(picker);
    QVERIFY(section);
    QCOMPARE(section->actions().size(), 2);
    QCOMPARE(section->actions().at(0)->text(), QStringLiteral("Backend B | b1"));
    QCOMPARE(section->actions().at(1)->text(), QStringLiteral("Backend A | a1"));
    QVERIFY(!section->actions().at(0)->isChecked());
    QVERIFY(section->actions().at(1)->isChecked());

    QSignalSpy selected(&picker, &ModelPickerButton::modelSelected);
    section->actions().at(0)->trigger();
    QCOMPARE(selected.size(), 1);
    QCOMPARE(selected.constFirst().at(0).toString(), idB);
    QCOMPARE(selected.constFirst().at(1).toString(), QStringLiteral("b1"));
    QCOMPARE(picker.currentBackendId(), idB);
    QCOMPARE(picker.currentModel(), QStringLiteral("b1"));
}

void TestModelPickerButton::frequentlyUsedSectionCapsEntriesAndShowsPlaceholder() {
    ModelPickerButton picker;
    const QString id = QUuid::createUuid().toString();
    picker.setBackends({qMakePair(QStringLiteral("Backend"), id)}, {{id, {}}});
    QVector<QPair<QString, QString>> models;
    for (int i = 0; i < 6; ++i)
        models.push_back(qMakePair(id, QStringLiteral("model-%1").arg(i)));
    picker.setFrequentlyUsedModels(models);
    QCOMPARE(picker.frequentlyUsedModels().size(), 5);
    QMenu *section = frequentlyUsedMenu(picker);
    QVERIFY(section);
    QCOMPARE(section->actions().size(), 5);
    for (int i = 0; i < 5; ++i)
        QCOMPARE(section->actions().at(i)->text(), QStringLiteral("Backend | model-%1").arg(i));

    picker.setFrequentlyUsedModels({});
    section = frequentlyUsedMenu(picker);
    QVERIFY(section);
    QCOMPARE(section->actions().size(), 1);
    QCOMPARE(section->actions().constFirst()->text(), QStringLiteral("No recently used models"));
    QVERIFY(!section->actions().constFirst()->isEnabled());
}

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestModelPickerButton test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_modelpickerbutton.moc"
