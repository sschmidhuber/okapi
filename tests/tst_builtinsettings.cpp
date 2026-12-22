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
    QVERIFY(settings.timeEnabled());
    QVERIFY(settings.followUpEnabled());
    QVERIFY(settings.openUrlsEnabled());
    QVERIFY(settings.clickingEnabled());
    QVERIFY(settings.formsEnabled());
    QVERIFY(settings.downloadsEnabled());
    QVERIFY(settings.tabManagementEnabled());
    QVERIFY(settings.showBrowserEnabled());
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
        QVERIFY(settings.timeEnabled());
    }
    settings.setAssistantEnabled(true);
    settings.setTimeEnabled(false);
    settings.setFollowUpEnabled(false);
    settings.setOpenUrlsEnabled(false);
    settings.setClickingEnabled(false);
    settings.setFormsEnabled(false);
    settings.setDownloadsEnabled(false);
    settings.setTabManagementEnabled(false);
    settings.setShowBrowserEnabled(false);
    settings.setDownloadDirectory(dir.filePath(QStringLiteral("files")));

    BuiltinSettings loaded;
    QSettings file(path, QSettings::IniFormat);
    loaded.load(file);
    QVERIFY(loaded.assistantEnabled());
    QVERIFY(!loaded.timeEnabled());
    QVERIFY(!loaded.followUpEnabled());
    QVERIFY(!loaded.openUrlsEnabled());
    QVERIFY(!loaded.clickingEnabled());
    QVERIFY(!loaded.formsEnabled());
    QVERIFY(!loaded.downloadsEnabled());
    QVERIFY(!loaded.tabManagementEnabled());
    QVERIFY(!loaded.showBrowserEnabled());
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
