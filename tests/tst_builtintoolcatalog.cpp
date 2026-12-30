#include "core/builtintoolcatalog.h"

#include "core/builtinsettings.h"
#include "core/filetool.h"
#include "core/followuptool.h"
#include "core/mathtool.h"
#include "core/searchtool.h"
#include "core/timetool.h"

#include <QSet>
#include <QtTest>

using namespace okapi;

class TestBuiltinToolCatalog : public QObject {
    Q_OBJECT

private slots:
    void schemasAreCompleteAndUnique();
    void providersUseCatalogSchemas();
    void fixedPromptsComeFromCatalog();
};

void TestBuiltinToolCatalog::schemasAreCompleteAndUnique() {
    const QJsonArray tools = BuiltinToolCatalog::all();
    QCOMPARE(tools.size(), 21);
    QSet<QString> names;
    for (const auto &value : tools) {
        const QJsonObject tool = value.toObject();
        QCOMPARE(tool.value(QStringLiteral("type")).toString(), QStringLiteral("function"));
        const QJsonObject function = tool.value(QStringLiteral("function")).toObject();
        const QString name = function.value(QStringLiteral("name")).toString();
        QVERIFY(name.startsWith(QStringLiteral("builtin__")));
        QVERIFY(!names.contains(name));
        names.insert(name);
        QVERIFY(!function.value(QStringLiteral("description")).toString().isEmpty());
        const QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
        QCOMPARE(parameters.value(QStringLiteral("type")).toString(), QStringLiteral("object"));
        QVERIFY(parameters.value(QStringLiteral("properties")).isObject());
        QVERIFY(parameters.value(QStringLiteral("required")).isArray());
        QCOMPARE(parameters.value(QStringLiteral("additionalProperties")).toBool(), false);
        QVERIFY(BuiltinToolCatalog::tool(name) == tool);
    }
    QVERIFY(BuiltinToolCatalog::tool(QStringLiteral("builtin__unknown")).isEmpty());
}

void TestBuiltinToolCatalog::providersUseCatalogSchemas() {
    BuiltinSettings settings;
    settings.setTimeEnabled(true);
    settings.setFollowUpEnabled(true);
    settings.setReadFilesEnabled(true);
    settings.setOpenFilesEnabled(true);
    settings.setWriteFilesEnabled(true);
    settings.setDeleteFilesEnabled(true);

    TimeToolProvider time(&settings);
    const QJsonArray timeTools = time.availableTools();
    QCOMPARE(timeTools.size(), 1);
    QVERIFY(timeTools.first().toObject() ==
            BuiltinToolCatalog::tool(QStringLiteral("builtin__time")));

    FollowUpToolProvider followUp(&settings);
    const QJsonArray followUpTools = followUp.availableTools();
    QCOMPARE(followUpTools.size(), 1);
    QVERIFY(followUpTools.first().toObject() ==
            BuiltinToolCatalog::tool(QStringLiteral("builtin__follow_up")));

    FileToolProvider files(&settings);
    const QJsonArray fileTools = files.availableTools();
    QCOMPARE(fileTools.size(), 4);
    QVERIFY(fileTools.at(0).toObject() ==
            BuiltinToolCatalog::tool(QStringLiteral("builtin__read_file")));
    QVERIFY(fileTools.at(1).toObject() ==
            BuiltinToolCatalog::tool(QStringLiteral("builtin__open_file")));
    QVERIFY(fileTools.at(2).toObject() ==
            BuiltinToolCatalog::tool(QStringLiteral("builtin__write_file")));
    QVERIFY(fileTools.at(3).toObject() ==
            BuiltinToolCatalog::tool(QStringLiteral("builtin__delete_file")));
    settings.setDeleteFilesEnabled(false);
    QCOMPARE(files.availableTools().size(), 3);
    settings.setOpenFilesEnabled(false);
    QCOMPARE(files.availableTools().size(), 2);

    MathToolProvider math(&settings);
    const QJsonArray mathTools = math.availableTools();
    if (MathToolProvider::isAvailable()) {
        QCOMPARE(mathTools.size(), 5);
        QVERIFY(mathTools.at(0).toObject() ==
                BuiltinToolCatalog::tool(QStringLiteral("builtin__math_calculate")));
        QVERIFY(mathTools.at(4).toObject() ==
                BuiltinToolCatalog::tool(QStringLiteral("builtin__math_solve")));
    } else {
        QVERIFY(mathTools.isEmpty());
    }

    SearchToolProvider search(&settings);
    const QJsonArray searchTools = search.availableTools();
    QCOMPARE(searchTools.size(), 1);
    QVERIFY(searchTools.first().toObject() ==
            BuiltinToolCatalog::tool(QStringLiteral("builtin__search_files")));
    settings.setSearchEnabled(false);
    QVERIFY(search.availableTools().isEmpty());
    settings.setSearchEnabled(true);
}

void TestBuiltinToolCatalog::fixedPromptsComeFromCatalog() {
    const QString accepted = BuiltinToolCatalog::prompt(QStringLiteral("builtin__follow_up"),
                                                        QStringLiteral("accepted"));
    QVERIFY(accepted.contains(QStringLiteral("Wait for the user's next message")));
    QVERIFY(
        BuiltinToolCatalog::prompt(QStringLiteral("builtin__follow_up"), QStringLiteral("unknown"))
            .isEmpty());
}

QTEST_GUILESS_MAIN(TestBuiltinToolCatalog)

#include "tst_builtintoolcatalog.moc"
