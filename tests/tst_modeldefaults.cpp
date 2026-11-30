#include "core/modeldefaults.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

class TestModelDefaults : public QObject {
    Q_OBJECT

private slots:
    void emptyByDefault();
    void roundTrip();
    void roundTripPreservesUnsetEntries();
    void isSetOnlyWhenModelNonEmpty();

private:
    QTemporaryDir m_tempDir;
};

void TestModelDefaults::emptyByDefault() {
    QSettings settings(m_tempDir.filePath(QStringLiteral("okapi.conf")), QSettings::IniFormat);
    ModelDefaults defaults;
    defaults.load(settings);
    QVERIFY(!defaults.defaultModel().isSet());
    QVERIFY(!defaults.cliDefault().isSet());
    QVERIFY(!defaults.cheapDefault().isSet());
    QVERIFY(defaults.cliDefault().backendId.isEmpty());
    QVERIFY(defaults.cliDefault().model.isEmpty());
}

void TestModelDefaults::roundTrip() {
    const QString path = m_tempDir.filePath(QStringLiteral("okapi.conf"));
    {
        QSettings settings(path, QSettings::IniFormat);
        ModelDefaults defaults;
        defaults.setDefaultModel(
            {.backendId = QStringLiteral("{backend-a}"), .model = QStringLiteral("model-a")});
        defaults.setCliDefault(
            {.backendId = QStringLiteral("{backend-b}"), .model = QStringLiteral("cli-model")});
        defaults.setCheapDefault(
            {.backendId = QStringLiteral("{backend-c}"), .model = QStringLiteral("cheap-model")});
        defaults.save(settings);
        settings.sync();
    }
    QSettings settings(path, QSettings::IniFormat);
    ModelDefaults loaded;
    loaded.load(settings);
    QCOMPARE(loaded.defaultModel().backendId, QStringLiteral("{backend-a}"));
    QCOMPARE(loaded.defaultModel().model, QStringLiteral("model-a"));
    QCOMPARE(loaded.cliDefault().backendId, QStringLiteral("{backend-b}"));
    QCOMPARE(loaded.cliDefault().model, QStringLiteral("cli-model"));
    QCOMPARE(loaded.cheapDefault().backendId, QStringLiteral("{backend-c}"));
    QCOMPARE(loaded.cheapDefault().model, QStringLiteral("cheap-model"));
    QVERIFY(loaded.defaultModel().isSet());
    QVERIFY(loaded.cliDefault().isSet());
    QVERIFY(loaded.cheapDefault().isSet());
}

void TestModelDefaults::roundTripPreservesUnsetEntries() {
    const QString path = m_tempDir.filePath(QStringLiteral("okapi2.conf"));
    {
        QSettings settings(path, QSettings::IniFormat);
        ModelDefaults defaults;
        defaults.setCliDefault(
            {.backendId = QStringLiteral("{backend-b}"), .model = QStringLiteral("cli-model")});
        defaults.save(settings);
        settings.sync();
    }
    QSettings settings(path, QSettings::IniFormat);
    ModelDefaults loaded;
    loaded.load(settings);
    QVERIFY(!loaded.defaultModel().isSet());
    QVERIFY(!loaded.cheapDefault().isSet());
    QVERIFY(loaded.cliDefault().isSet());
    QCOMPARE(loaded.cliDefault().model, QStringLiteral("cli-model"));
}

void TestModelDefaults::isSetOnlyWhenModelNonEmpty() {
    ModelDefault unset;
    QVERIFY(!unset.isSet());
    unset.model = QStringLiteral("   ");
    QVERIFY(!unset.isSet());
    unset.model = QStringLiteral("llama3");
    QVERIFY(unset.isSet());
}

QTEST_GUILESS_MAIN(TestModelDefaults)
#include "tst_modeldefaults.moc"
