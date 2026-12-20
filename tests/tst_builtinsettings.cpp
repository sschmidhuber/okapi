#include "core/builtinsettings.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

class TestBuiltinSettings : public QObject {
    Q_OBJECT

private slots:
    void defaults();
    void roundtrip();
    void changesAreEmittedAndPersisted();
};

void TestBuiltinSettings::defaults() {
    BuiltinSettings settings;
    QVERIFY(!settings.assistantEnabled());
    QVERIFY(!settings.browserVisible());
    QVERIFY(settings.openUrlsEnabled());
    QVERIFY(settings.clickingEnabled());
    QVERIFY(settings.formsEnabled());
    QVERIFY(settings.downloadsEnabled());
    QVERIFY(!settings.downloadDirectory().isEmpty());
}

void TestBuiltinSettings::roundtrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("okapi.conf"));
    BuiltinSettings settings;
    {
        QSettings file(path, QSettings::IniFormat);
        settings.load(file);
    }
    settings.setAssistantEnabled(true);
    settings.setBrowserVisible(true);
    settings.setOpenUrlsEnabled(false);
    settings.setClickingEnabled(false);
    settings.setFormsEnabled(false);
    settings.setDownloadsEnabled(false);
    settings.setDownloadDirectory(dir.filePath(QStringLiteral("files")));

    BuiltinSettings loaded;
    QSettings file(path, QSettings::IniFormat);
    loaded.load(file);
    QVERIFY(loaded.assistantEnabled());
    QVERIFY(loaded.browserVisible());
    QVERIFY(!loaded.openUrlsEnabled());
    QVERIFY(!loaded.clickingEnabled());
    QVERIFY(!loaded.formsEnabled());
    QVERIFY(!loaded.downloadsEnabled());
    QCOMPARE(loaded.downloadDirectory(), dir.filePath(QStringLiteral("files")));
}

void TestBuiltinSettings::changesAreEmittedAndPersisted() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("okapi.conf"));
    BuiltinSettings settings;
    {
        QSettings file(path, QSettings::IniFormat);
        settings.load(file);
    }
    QSignalSpy spy(&settings, &BuiltinSettings::changed);
    settings.setAssistantEnabled(false);
    QCOMPARE(spy.count(), 0);
    settings.setAssistantEnabled(true);
    QCOMPARE(spy.count(), 1);
    settings.setAssistantEnabled(true);
    QCOMPARE(spy.count(), 1);

    BuiltinSettings loaded;
    QSettings file(path, QSettings::IniFormat);
    loaded.load(file);
    QVERIFY(loaded.assistantEnabled());
}

QTEST_GUILESS_MAIN(TestBuiltinSettings)

#include "tst_builtinsettings.moc"
