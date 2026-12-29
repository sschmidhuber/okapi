#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "core/searchtool.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

namespace {

void writeFixture(const QString &path, const QByteArray &content = QByteArrayLiteral("x")) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        qFatal("Could not create search tool test fixture");
    file.write(content);
}

void setModified(const QString &path, const QDateTime &modified) {
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite) ||
        !file.setFileTime(modified, QFileDevice::FileModificationTime))
        qFatal("Could not set search tool test modification time");
}

Message runTool(SearchToolProvider &provider, ChatSession &session, const QJsonObject &arguments) {
    ToolCall call;
    call.id = QStringLiteral("call-%1").arg(session.messages().size());
    call.name = QStringLiteral("builtin__search_files");
    call.arguments = arguments;
    if (!provider.executeToolCall(&session, call))
        qFatal("Search tool did not handle its own tool call");
    return session.messages().constLast();
}

QJsonObject runSearch(SearchToolProvider &provider, ChatSession &session,
                      const QJsonObject &arguments) {
    return QJsonDocument::fromJson(runTool(provider, session, arguments).content.toUtf8()).object();
}

QStringList matchPaths(const QJsonObject &result) {
    QStringList paths;
    const QJsonArray matches = result.value(QStringLiteral("matches")).toArray();
    for (const auto &value : matches)
        paths.append(value.toObject().value(QStringLiteral("path")).toString());
    return paths;
}

} // namespace

class TestSearchTool : public QObject {
    Q_OBJECT

private slots:
    void enabledByDefaultAndSchema();
    void findsFilesAndDirectories();
    void enforcesDirectoryPermissions();
    void filtersByTypeAndExtension();
    void skipsHiddenUnlessRequested();
    void filtersByDateAndAge();
    void respectsMaxResultsAndDepth();
    void sortsBeforeLimitingResults();
    void disabledAndInvalidCallsReturnErrors();
};

void TestSearchTool::enabledByDefaultAndSchema() {
    BuiltinSettings settings;
    QVERIFY(settings.searchEnabled());
    SearchToolProvider provider(&settings);
    QJsonArray tools = provider.availableTools();
    QCOMPARE(tools.size(), 1);
    const QJsonObject function =
        tools.first().toObject().value(QStringLiteral("function")).toObject();
    QCOMPARE(function.value(QStringLiteral("name")).toString(),
             QStringLiteral("builtin__search_files"));
    const QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
    QCOMPARE(parameters.value(QStringLiteral("required")).toArray().size(), 1);
    QCOMPARE(parameters.value(QStringLiteral("additionalProperties")).toBool(), false);
    const QJsonObject properties = parameters.value(QStringLiteral("properties")).toObject();
    QVERIFY(properties.contains(QStringLiteral("query")));
    QVERIFY(properties.contains(QStringLiteral("directory")));
    QVERIFY(properties.contains(QStringLiteral("maxResults")));
    QVERIFY(properties.contains(QStringLiteral("includeHidden")));
    QVERIFY(properties.contains(QStringLiteral("sortBy")));
    QVERIFY(properties.contains(QStringLiteral("sortOrder")));
    QCOMPARE(properties.value(QStringLiteral("sortBy"))
                 .toObject()
                 .value(QStringLiteral("enum"))
                 .toArray()
                 .size(),
             4);
    QCOMPARE(properties.value(QStringLiteral("sortOrder"))
                 .toObject()
                 .value(QStringLiteral("enum"))
                 .toArray()
                 .size(),
             2);

    settings.setSearchEnabled(false);
    QVERIFY(provider.availableTools().isEmpty());
}

void TestSearchTool::findsFilesAndDirectories() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    writeFixture(root.filePath(QStringLiteral("alpha.txt")));
    writeFixture(root.filePath(QStringLiteral("beta.md")));
    QVERIFY(QDir(root.path()).mkdir(QStringLiteral("subdir")));
    writeFixture(root.filePath(QStringLiteral("subdir/gamma.txt")));

    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({});
    SearchToolProvider provider(&settings);
    ChatSession session;

    // No directory argument: every granted read directory is searched.
    QJsonObject result = runSearch(provider, session,
                                   QJsonObject{{QStringLiteral("query"), QStringLiteral("alpha")}});
    QCOMPARE(matchPaths(result), QStringList{root.filePath(QStringLiteral("alpha.txt"))});
    QCOMPARE(result.value(QStringLiteral("count")).toInt(), 1);
    QVERIFY(!result.value(QStringLiteral("truncated")).toBool());

    // Recursion finds nested files and directories by name.
    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("gamma")}});
    QCOMPARE(matchPaths(result), QStringList{root.filePath(QStringLiteral("subdir/gamma.txt"))});
    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("subdir")}});
    QCOMPARE(matchPaths(result), QStringList{root.filePath(QStringLiteral("subdir"))});

    // Wildcard query and an explicit directory argument.
    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*.md")},
                                   {QStringLiteral("directory"), root.path()}});
    QCOMPARE(matchPaths(result), QStringList{root.filePath(QStringLiteral("beta.md"))});
}

void TestSearchTool::enforcesDirectoryPermissions() {
    QTemporaryDir allowed;
    QTemporaryDir outside;
    QVERIFY(allowed.isValid());
    QVERIFY(outside.isValid());
    writeFixture(allowed.filePath(QStringLiteral("allowed.txt")));
    writeFixture(outside.filePath(QStringLiteral("secret.txt")));

    BuiltinSettings settings;
    settings.setReadDirectories({allowed.path()});
    settings.setReadWriteDirectories({});
    SearchToolProvider provider(&settings);
    ChatSession session;

    // A search root outside the granted directories is refused.
    Message result = runTool(provider, session,
                             QJsonObject{{QStringLiteral("query"), QStringLiteral("secret")},
                                         {QStringLiteral("directory"), outside.path()}});
    QVERIFY(result.content.contains(QStringLiteral("Access denied")) ||
            result.content.contains(QStringLiteral("outside")));

    // The outside directory is never traversed when searching the allowed one.
    QJsonObject found = runSearch(provider, session,
                                  QJsonObject{{QStringLiteral("query"), QStringLiteral("secret")}});
    QVERIFY(matchPaths(found).isEmpty());

    // A symlink inside the allowed directory that points outside is not reported.
    const QString link = allowed.filePath(QStringLiteral("link.txt"));
    if (QFile::link(outside.filePath(QStringLiteral("secret.txt")), link)) {
        found = runSearch(provider, session,
                          QJsonObject{{QStringLiteral("query"), QStringLiteral("link")}});
        QVERIFY(!matchPaths(found).contains(link));
    }
}

void TestSearchTool::filtersByTypeAndExtension() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    writeFixture(root.filePath(QStringLiteral("a.txt")));
    writeFixture(root.filePath(QStringLiteral("b.md")));
    QVERIFY(QDir(root.path()).mkdir(QStringLiteral("docs")));
    writeFixture(root.filePath(QStringLiteral("docs/c.txt")));

    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({});
    SearchToolProvider provider(&settings);
    ChatSession session;

    QJsonObject result = runSearch(provider, session,
                                   QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                                               {QStringLiteral("type"), QStringLiteral("file")}});
    QStringList paths = matchPaths(result);
    QCOMPARE(paths.size(), 3);
    QVERIFY(!paths.contains(root.filePath(QStringLiteral("docs"))));

    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                                   {QStringLiteral("type"), QStringLiteral("directory")}});
    QCOMPARE(matchPaths(result), QStringList{root.filePath(QStringLiteral("docs"))});

    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                                   {QStringLiteral("type"), QStringLiteral("file")},
                                   {QStringLiteral("extension"), QStringLiteral("txt")}});
    paths = matchPaths(result);
    QCOMPARE(paths.size(), 2);
    QVERIFY(paths.contains(root.filePath(QStringLiteral("a.txt"))));
    QVERIFY(paths.contains(root.filePath(QStringLiteral("docs/c.txt"))));
}

void TestSearchTool::skipsHiddenUnlessRequested() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    writeFixture(root.filePath(QStringLiteral("visible.txt")));
    writeFixture(root.filePath(QStringLiteral(".hidden.txt")));
    QVERIFY(QDir(root.path()).mkdir(QStringLiteral(".hiddendir")));
    writeFixture(root.filePath(QStringLiteral(".hiddendir/inside.txt")));

    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({});
    SearchToolProvider provider(&settings);
    ChatSession session;

    QJsonObject result =
        runSearch(provider, session, QJsonObject{{QStringLiteral("query"), QStringLiteral("*")}});
    QStringList paths = matchPaths(result);
    QVERIFY(paths.contains(root.filePath(QStringLiteral("visible.txt"))));
    QVERIFY(!paths.contains(root.filePath(QStringLiteral(".hidden.txt"))));
    QVERIFY(!paths.contains(root.filePath(QStringLiteral(".hiddendir/inside.txt"))));

    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                                   {QStringLiteral("includeHidden"), true}});
    paths = matchPaths(result);
    QVERIFY(paths.contains(root.filePath(QStringLiteral(".hidden.txt"))));
    QVERIFY(paths.contains(root.filePath(QStringLiteral(".hiddendir/inside.txt"))));
}

void TestSearchTool::filtersByDateAndAge() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    writeFixture(root.filePath(QStringLiteral("recent.txt")));

    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({});
    SearchToolProvider provider(&settings);
    ChatSession session;

    // Freshly created files carry a current modification time.
    QJsonObject result = runSearch(
        provider, session,
        QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                    {QStringLiteral("modifiedAfter"), QStringLiteral("2000-01-01T00:00:00Z")}});
    QCOMPARE(matchPaths(result).size(), 1);

    result = runSearch(
        provider, session,
        QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                    {QStringLiteral("modifiedAfter"), QStringLiteral("2999-01-01T00:00:00Z")}});
    QCOMPARE(matchPaths(result).size(), 0);

    result = runSearch(
        provider, session,
        QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                    {QStringLiteral("modifiedBefore"), QStringLiteral("2000-01-01T00:00:00Z")}});
    QCOMPARE(matchPaths(result).size(), 0);

    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                                   {QStringLiteral("maxAgeDays"), 36500}});
    QCOMPARE(matchPaths(result).size(), 1);
}

void TestSearchTool::respectsMaxResultsAndDepth() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    for (int i = 0; i < 10; ++i)
        writeFixture(root.filePath(QStringLiteral("file%1.txt").arg(i)));
    QVERIFY(QDir(root.path()).mkdir(QStringLiteral("level1")));
    QVERIFY(QDir(root.filePath(QStringLiteral("level1"))).mkdir(QStringLiteral("level2")));
    writeFixture(root.filePath(QStringLiteral("level1/level2/deep.txt")));

    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({});
    SearchToolProvider provider(&settings);
    ChatSession session;

    QJsonObject result = runSearch(provider, session,
                                   QJsonObject{{QStringLiteral("query"), QStringLiteral("file*")},
                                               {QStringLiteral("maxResults"), 3}});
    QCOMPARE(matchPaths(result).size(), 3);
    QVERIFY(result.value(QStringLiteral("truncated")).toBool());

    // maxDepth limits how deep matches are reported.
    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("deep")},
                                   {QStringLiteral("maxDepth"), 1}});
    QVERIFY(matchPaths(result).isEmpty());
    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("deep")},
                                   {QStringLiteral("maxDepth"), 3}});
    QCOMPARE(matchPaths(result),
             QStringList{root.filePath(QStringLiteral("level1/level2/deep.txt"))});
}

void TestSearchTool::sortsBeforeLimitingResults() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString small = root.filePath(QStringLiteral("small.txt"));
    const QString medium = root.filePath(QStringLiteral("medium.txt"));
    const QString large = root.filePath(QStringLiteral("large.txt"));
    writeFixture(small, QByteArrayLiteral("x"));
    writeFixture(medium, QByteArrayLiteral("xxx"));
    writeFixture(large, QByteArrayLiteral("xxxxx"));
    setModified(small, QDateTime::fromString(QStringLiteral("2024-01-03T00:00:00Z"), Qt::ISODate));
    setModified(medium, QDateTime::fromString(QStringLiteral("2024-01-01T00:00:00Z"), Qt::ISODate));
    setModified(large, QDateTime::fromString(QStringLiteral("2024-01-02T00:00:00Z"), Qt::ISODate));

    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({});
    SearchToolProvider provider(&settings);
    ChatSession session;

    QJsonObject result =
        runSearch(provider, session,
                  QJsonObject{{QStringLiteral("query"), QStringLiteral("*.txt")},
                              {QStringLiteral("sortBy"), QStringLiteral("name")},
                              {QStringLiteral("sortOrder"), QStringLiteral("asc")}});
    QCOMPARE(matchPaths(result), QStringList({large, medium, small}));

    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*.txt")},
                                   {QStringLiteral("sortBy"), QStringLiteral("name")},
                                   {QStringLiteral("sortOrder"), QStringLiteral("desc")}});
    QCOMPARE(matchPaths(result), QStringList({small, medium, large}));

    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*.txt")},
                                   {QStringLiteral("sortBy"), QStringLiteral("size")},
                                   {QStringLiteral("sortOrder"), QStringLiteral("asc")},
                                   {QStringLiteral("maxResults"), 2}});
    QCOMPARE(matchPaths(result), QStringList({small, medium}));
    QVERIFY(result.value(QStringLiteral("truncated")).toBool());

    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*.txt")},
                                   {QStringLiteral("sortBy"), QStringLiteral("size")},
                                   {QStringLiteral("sortOrder"), QStringLiteral("desc")}});
    QCOMPARE(matchPaths(result), QStringList({large, medium, small}));

    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*.txt")},
                                   {QStringLiteral("sortBy"), QStringLiteral("changed")},
                                   {QStringLiteral("sortOrder"), QStringLiteral("asc")}});
    QCOMPARE(matchPaths(result), QStringList({medium, large, small}));

    result = runSearch(provider, session,
                       QJsonObject{{QStringLiteral("query"), QStringLiteral("*.txt")},
                                   {QStringLiteral("sortBy"), QStringLiteral("changed")},
                                   {QStringLiteral("sortOrder"), QStringLiteral("desc")},
                                   {QStringLiteral("maxResults"), 1}});
    QCOMPARE(matchPaths(result), QStringList{small});

    const auto created = [](const QString &path) {
        const QFileInfo info(path);
        return info.birthTime().isValid() ? info.birthTime() : info.lastModified();
    };
    for (const QString &order : {QStringLiteral("asc"), QStringLiteral("desc")}) {
        result = runSearch(provider, session,
                           QJsonObject{{QStringLiteral("query"), QStringLiteral("*.txt")},
                                       {QStringLiteral("sortBy"), QStringLiteral("created")},
                                       {QStringLiteral("sortOrder"), order}});
        const QStringList paths = matchPaths(result);
        QCOMPARE(paths.size(), 3);
        for (int i = 1; i < paths.size(); ++i) {
            if (order == QLatin1String("asc"))
                QVERIFY(created(paths.at(i - 1)) <= created(paths.at(i)));
            else
                QVERIFY(created(paths.at(i - 1)) >= created(paths.at(i)));
        }
    }
}

void TestSearchTool::disabledAndInvalidCallsReturnErrors() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    writeFixture(root.filePath(QStringLiteral("a.txt")));

    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({});
    settings.setSearchEnabled(false);
    SearchToolProvider provider(&settings);
    ChatSession session;

    Message result =
        runTool(provider, session, QJsonObject{{QStringLiteral("query"), QStringLiteral("*")}});
    QVERIFY(result.content.contains(QStringLiteral("disabled")));

    settings.setSearchEnabled(true);
    result = runTool(provider, session, QJsonObject{});
    QVERIFY(result.content.contains(QStringLiteral("query")));

    result = runTool(provider, session,
                     QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                                 {QStringLiteral("modifiedAfter"), QStringLiteral("not-a-date")}});
    QVERIFY(result.content.contains(QStringLiteral("ISO")));

    result = runTool(provider, session,
                     QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                                 {QStringLiteral("type"), QStringLiteral("bogus")}});
    QVERIFY(result.content.contains(QStringLiteral("type")));

    result = runTool(provider, session,
                     QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                                 {QStringLiteral("sortBy"), QStringLiteral("bogus")}});
    QVERIFY(result.content.contains(QStringLiteral("sortBy")));

    result = runTool(provider, session,
                     QJsonObject{{QStringLiteral("query"), QStringLiteral("*")},
                                 {QStringLiteral("sortBy"), QStringLiteral("name")},
                                 {QStringLiteral("sortOrder"), QStringLiteral("sideways")}});
    QVERIFY(result.content.contains(QStringLiteral("sortOrder")));
}

QTEST_GUILESS_MAIN(TestSearchTool)

#include "tst_searchtool.moc"
