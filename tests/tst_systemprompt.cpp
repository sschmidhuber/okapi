#include "core/systemprompt.h"

#include "core/builtinsettings.h"

#include <QLocale>
#include <QSettings>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

class TestSystemPrompt : public QObject {
    Q_OBJECT

private slots:
    void defaultTemplateContainsSupportedFields();
    void substituteReplacesSupportedFields();
    void substituteLeavesUnknownFieldsIntact();
    void substituteLeavesTimeFieldIntact();
    void substituteIsCaseInsensitive();
    void substituteReplacesFilePermissions();
    void substitutedUsesCurrentFilePermissions();
    void loadSaveRoundtrip();
    void loadFallsBackToDefault();
};

void TestSystemPrompt::defaultTemplateContainsSupportedFields() {
    const QString templ = SystemPrompt::defaultTemplate();
    QVERIFY(templ.contains(QStringLiteral("{{date}}")));
    QVERIFY(!templ.contains(QStringLiteral("{{time}}")));
    QVERIFY(templ.contains(QStringLiteral("{{language}}")));
    QVERIFY(templ.contains(QStringLiteral("{{os}}")));
    QVERIFY(templ.contains(QStringLiteral("{{file_permissions}}")));
    QVERIFY(templ.contains(QStringLiteral("Time tool")));
}

void TestSystemPrompt::substituteReplacesSupportedFields() {
    const QDateTime now(QDate(2026, 11, 5), QTime(14, 30, 0));
    const QString templ = QStringLiteral("date={{date}} lang={{language}} os={{os}}");
    const QString out = SystemPrompt::substitute(templ, now);
    const QLocale locale = QLocale::system();
    QVERIFY(!out.contains(QStringLiteral("{{")));
    const QString expectedDate = QStringLiteral("%1, %2").arg(
        locale.dayName(now.date().dayOfWeek()), locale.toString(now.date(), QLocale::ShortFormat));
    QVERIFY(out.contains(QStringLiteral("date=%1 lang=").arg(expectedDate)));
    QVERIFY(out.contains(locale.name()));
    QVERIFY(out.contains(QSysInfo::prettyProductName()));
}

void TestSystemPrompt::substituteLeavesUnknownFieldsIntact() {
    const QString out = SystemPrompt::substitute(QStringLiteral("keep {{unknown}} and {{date}}"),
                                                 QDateTime(QDate(2026, 1, 1), QTime(0, 0)));
    QVERIFY(out.contains(QStringLiteral("{{unknown}}")));
    QVERIFY(!out.contains(QStringLiteral("{{date}}")));
}

void TestSystemPrompt::substituteLeavesTimeFieldIntact() {
    const QString out = SystemPrompt::substitute(QStringLiteral("{{time}} {{TIME}} {{date}}"),
                                                 QDateTime(QDate(2026, 1, 1), QTime(0, 0)));
    QVERIFY(out.contains(QStringLiteral("{{time}}")));
    QVERIFY(out.contains(QStringLiteral("{{TIME}}")));
    QVERIFY(!out.contains(QStringLiteral("{{date}}")));
}

void TestSystemPrompt::substituteIsCaseInsensitive() {
    const QString out =
        SystemPrompt::substitute(QStringLiteral("{{DATE}} {{Os}} {{FILE_PERMISSIONS}}"),
                                 QDateTime(QDate(2026, 1, 1), QTime(0, 0)));
    QVERIFY(!out.contains(QStringLiteral("{{")));
    QVERIFY(out.contains(QStringLiteral("No file permission information")));
}

void TestSystemPrompt::substituteReplacesFilePermissions() {
    BuiltinSettings settings;
    settings.setReadDirectories({QStringLiteral("/read"), QStringLiteral("/shared")});
    settings.setReadWriteDirectories({QStringLiteral("/write")});
    const QDateTime now(QDate(2026, 1, 1), QTime(0, 0));
    QString out = SystemPrompt::substitute(QStringLiteral("{{file_permissions}}"), now, &settings);
    QVERIFY(out.contains(QStringLiteral("Read directories: /read, /shared")));
    QVERIFY(out.contains(QStringLiteral("Read/write directories: /write")));
    QVERIFY(out.contains(QStringLiteral("Read/write directories are also readable")));
    QVERIFY(!out.contains(QStringLiteral("{{")));

    settings.setReadDirectories({});
    settings.setReadWriteDirectories({});
    out = SystemPrompt::substitute(QStringLiteral("{{FILE_PERMISSIONS}}"), now, &settings);
    QVERIFY(out.contains(QStringLiteral("Read directories: none")));
    QVERIFY(out.contains(QStringLiteral("Read/write directories: none")));
}

void TestSystemPrompt::substitutedUsesCurrentFilePermissions() {
    BuiltinSettings settings;
    settings.setReadDirectories({QStringLiteral("/first")});
    SystemPrompt prompt;
    prompt.setBuiltinSettings(&settings);
    prompt.setText(QStringLiteral("{{file_permissions}}"));
    QVERIFY(prompt.substituted().contains(QStringLiteral("/first")));

    settings.setReadDirectories({QStringLiteral("/second")});
    settings.setReadWriteDirectories({QStringLiteral("/write")});
    const QString out = prompt.substituted();
    QVERIFY(out.contains(QStringLiteral("/second")));
    QVERIFY(out.contains(QStringLiteral("/write")));
    QVERIFY(!out.contains(QStringLiteral("/first")));
}

void TestSystemPrompt::loadSaveRoundtrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.path() + QStringLiteral("/okapi.conf");
    {
        QSettings settings(path, QSettings::IniFormat);
        SystemPrompt prompt;
        prompt.setText(QStringLiteral("Custom prompt with {{date}}"));
        prompt.save(settings);
    }
    {
        QSettings settings(path, QSettings::IniFormat);
        SystemPrompt prompt;
        prompt.load(settings);
        QCOMPARE(prompt.text(), QStringLiteral("Custom prompt with {{date}}"));
    }
}

void TestSystemPrompt::loadFallsBackToDefault() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QSettings settings(dir.path() + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    SystemPrompt prompt;
    prompt.load(settings);
    QCOMPARE(prompt.text(), SystemPrompt::defaultTemplate());
}

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    TestSystemPrompt test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_systemprompt.moc"
