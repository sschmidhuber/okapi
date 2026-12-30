#include "core/builtinsettings.h"

#include <QDir>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

class TestBuiltinSettings : public QObject {
    Q_OBJECT

private slots:
    void defaults();
    void roundtrip();
    void directoryListsNormalizeAndAllowEmpty();
    void changesAreEmittedAndPersisted();
};

void TestBuiltinSettings::defaults() {
    BuiltinSettings settings;
    QVERIFY(!settings.assistantEnabled());
    QVERIFY(settings.timeEnabled());
    QVERIFY(settings.followUpEnabled());
    QVERIFY(!settings.readFilesEnabled());
    QVERIFY(!settings.openFilesEnabled());
    QVERIFY(!settings.writeFilesEnabled());
    QVERIFY(!settings.deleteFilesEnabled());
    QCOMPARE(settings.readDirectories(), QStringList{QDir::homePath()});
    QVERIFY(!settings.readWriteDirectories().isEmpty());
    QVERIFY(settings.readWriteDirectories().constFirst().endsWith(QStringLiteral("/files")));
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
    settings.setReadFilesEnabled(true);
    settings.setOpenFilesEnabled(true);
    settings.setWriteFilesEnabled(true);
    settings.setDeleteFilesEnabled(true);
    settings.setReadDirectories({dir.path(), dir.filePath(QStringLiteral("readable"))});
    settings.setReadWriteDirectories({dir.filePath(QStringLiteral("writable"))});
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
    QVERIFY(loaded.readFilesEnabled());
    QVERIFY(loaded.openFilesEnabled());
    QVERIFY(loaded.writeFilesEnabled());
    QVERIFY(loaded.deleteFilesEnabled());
    QCOMPARE(loaded.readDirectories(),
             QStringList({dir.path(), dir.filePath(QStringLiteral("readable"))}));
    QCOMPARE(loaded.readWriteDirectories(), QStringList{dir.filePath(QStringLiteral("writable"))});
    QVERIFY(!loaded.openUrlsEnabled());
    QVERIFY(!loaded.clickingEnabled());
    QVERIFY(!loaded.formsEnabled());
    QVERIFY(!loaded.downloadsEnabled());
    QVERIFY(!loaded.tabManagementEnabled());
    QVERIFY(!loaded.showBrowserEnabled());
    QCOMPARE(loaded.downloadDirectory(), dir.filePath(QStringLiteral("files")));
}

void TestBuiltinSettings::directoryListsNormalizeAndAllowEmpty() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configPath = dir.filePath(QStringLiteral("okapi.conf"));
    BuiltinSettings settings;
    {
        QSettings file(configPath, QSettings::IniFormat);
        settings.load(file);
    }
    const QString nested = dir.filePath(QStringLiteral("nested/../files"));
    settings.setReadDirectories({nested, nested, QStringLiteral("relative"), dir.path()});
    QCOMPARE(settings.readDirectories(),
             QStringList({dir.filePath(QStringLiteral("files")), dir.path()}));
    settings.setReadDirectories({});
    QVERIFY(settings.readDirectories().isEmpty());
    settings.setReadWriteDirectories({});
    QVERIFY(settings.readWriteDirectories().isEmpty());

    BuiltinSettings loaded;
    QSettings file(configPath, QSettings::IniFormat);
    loaded.load(file);
    QVERIFY(loaded.readDirectories().isEmpty());
    QVERIFY(loaded.readWriteDirectories().isEmpty());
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
