#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "core/filetool.h"
#include "core/textextractor.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

#include <utility>

using namespace okapi;

namespace {

void writeFixture(const QString &path, const QByteArray &content) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        qFatal("Could not create file tool test fixture");
    file.write(content);
}

QByteArray readFixture(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Could not read file tool test fixture");
    return file.readAll();
}

Message runTool(FileToolProvider &provider, ChatSession &session, const QString &name,
                const QJsonObject &arguments) {
    ToolCall call;
    call.id = QStringLiteral("call-%1").arg(session.messages().size());
    call.name = name;
    call.arguments = arguments;
    if (!provider.executeToolCall(&session, call))
        qFatal("File tool did not handle its own tool call");
    return session.messages().constLast();
}

QJsonObject readResult(const Message &message) {
    return QJsonDocument::fromJson(message.content.toUtf8()).object();
}

class EnvVarRestore {
public:
    explicit EnvVarRestore(const char *name)
        : m_name(name), m_value(qgetenv(name)), m_wasSet(qEnvironmentVariableIsSet(name)) {}
    ~EnvVarRestore() {
        if (m_wasSet)
            qputenv(m_name, m_value);
        else
            qunsetenv(m_name);
    }

private:
    const char *m_name;
    QByteArray m_value;
    bool m_wasSet;
};

} // namespace

class TestFileTool : public QObject {
    Q_OBJECT

private slots:
    void schemasAndDisabledDefaults();
    void readReturnsExtractedText();
    void readUsesAvailableDocumentExtractors();
    void readReturnsVisionImageWithoutOcr();
    void readEnforcesDirectoryPermissions();
    void openUsesDefaultApplicationWithoutReturningContent();
    void openEnforcesReadPermissions();
    void writeCreatesAppendsAndReplacesText();
    void writeEnforcesPermissionsAndTextOnly();
    void deleteMovesRegularFilesToTrash();
    void deleteEnforcesWritePermissions();
    void deleteUsesPortalResult();
    void deleteReportsPortalFailureWithoutFallback();
    void invalidAndDisabledCallsDoNotWrite();
};

void TestFileTool::schemasAndDisabledDefaults() {
    BuiltinSettings settings;
    FileToolProvider provider(&settings);
    QVERIFY(provider.availableTools().isEmpty());

    settings.setReadFilesEnabled(true);
    QJsonArray tools = provider.availableTools();
    QCOMPARE(tools.size(), 1);
    QJsonObject function = tools.first().toObject().value(QStringLiteral("function")).toObject();
    QCOMPARE(function.value(QStringLiteral("name")).toString(),
             QStringLiteral("builtin__read_file"));
    QCOMPARE(function.value(QStringLiteral("parameters"))
                 .toObject()
                 .value(QStringLiteral("required"))
                 .toArray()
                 .size(),
             1);

    settings.setWriteFilesEnabled(true);
    tools = provider.availableTools();
    QCOMPARE(tools.size(), 2);
    function = tools.last().toObject().value(QStringLiteral("function")).toObject();
    QCOMPARE(function.value(QStringLiteral("name")).toString(),
             QStringLiteral("builtin__write_file"));
    const QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
    QCOMPARE(parameters.value(QStringLiteral("required")).toArray().size(), 3);
    QCOMPARE(parameters.value(QStringLiteral("additionalProperties")).toBool(), false);
    const QJsonObject properties = parameters.value(QStringLiteral("properties")).toObject();
    QCOMPARE(properties.value(QStringLiteral("mode"))
                 .toObject()
                 .value(QStringLiteral("enum"))
                 .toArray()
                 .size(),
             3);

    settings.setDeleteFilesEnabled(true);
    tools = provider.availableTools();
    QCOMPARE(tools.size(), 3);
    function = tools.last().toObject().value(QStringLiteral("function")).toObject();
    QCOMPARE(function.value(QStringLiteral("name")).toString(),
             QStringLiteral("builtin__delete_file"));
    const QJsonObject deleteParameters = function.value(QStringLiteral("parameters")).toObject();
    QCOMPARE(deleteParameters.value(QStringLiteral("required")).toArray().size(), 1);
    QCOMPARE(deleteParameters.value(QStringLiteral("additionalProperties")).toBool(), false);

    settings.setOpenFilesEnabled(true);
    tools = provider.availableTools();
    QCOMPARE(tools.size(), 4);
    function = tools.at(1).toObject().value(QStringLiteral("function")).toObject();
    QCOMPARE(function.value(QStringLiteral("name")).toString(),
             QStringLiteral("builtin__open_file"));
    const QJsonObject openParameters = function.value(QStringLiteral("parameters")).toObject();
    QCOMPARE(openParameters.value(QStringLiteral("required")).toArray().size(), 1);
    QCOMPARE(openParameters.value(QStringLiteral("additionalProperties")).toBool(), false);
}

void TestFileTool::readReturnsExtractedText() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString markdown = dir.filePath(QStringLiteral("note.md"));
    writeFixture(markdown, QByteArrayLiteral("# Title\nBody text"));
    const QString html = dir.filePath(QStringLiteral("page.html"));
    writeFixture(html, QByteArrayLiteral("<html><style>hidden</style><body><h1>Visible</h1>"
                                         "<script>alsoHidden()</script><p>Text</p></body></html>"));

    BuiltinSettings settings;
    settings.setReadDirectories({dir.path()});
    settings.setReadWriteDirectories({});
    settings.setReadFilesEnabled(true);
    FileToolProvider provider(&settings);
    ChatSession session;

    Message result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                             QJsonObject{{QStringLiteral("path"), markdown}});
    QJsonObject json = readResult(result);
    QCOMPARE(json.value(QStringLiteral("path")).toString(),
             QFileInfo(markdown).canonicalFilePath());
    QVERIFY(json.value(QStringLiteral("text")).toString().contains(QStringLiteral("Body text")));

    result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                     QJsonObject{{QStringLiteral("path"), html}});
    json = readResult(result);
    const QString text = json.value(QStringLiteral("text")).toString();
    QVERIFY(text.contains(QStringLiteral("Visible")));
    QVERIFY(text.contains(QStringLiteral("Text")));
    QVERIFY(!text.contains(QStringLiteral("alsoHidden")));
    QVERIFY(!text.contains(QStringLiteral("hidden")));
}

void TestFileTool::readUsesAvailableDocumentExtractors() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    BuiltinSettings settings;
    settings.setReadDirectories({dir.path()});
    settings.setReadWriteDirectories({});
    settings.setReadFilesEnabled(true);
    FileToolProvider provider(&settings);
    ChatSession session;

    if (TextExtractor::hasPoppler()) {
        const QString source = QFINDTESTDATA("fixtures/EU AI Act.pdf");
        const QString target = dir.filePath(QStringLiteral("document.pdf"));
        QVERIFY(QFile::copy(source, target));
        const Message result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                                       QJsonObject{{QStringLiteral("path"), target}});
        QVERIFY2(!readResult(result).value(QStringLiteral("text")).toString().isEmpty(),
                 qPrintable(result.content));
    }
    if (TextExtractor::hasLibArchive()) {
        const QStringList fixtures{QStringLiteral("der-letzte-bahnhof.docx"),
                                   QStringLiteral("das-alte-buch.odt")};
        for (const QString &fixture : fixtures) {
            const QString source = QFINDTESTDATA(QStringLiteral("fixtures/") + fixture);
            const QString target = dir.filePath(fixture);
            QVERIFY(QFile::copy(source, target));
            const Message result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                                           QJsonObject{{QStringLiteral("path"), target}});
            QVERIFY2(!readResult(result).value(QStringLiteral("text")).toString().isEmpty(),
                     qPrintable(result.content));
        }
    }
}

void TestFileTool::readReturnsVisionImageWithoutOcr() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("large.png"));
    QImage image(2000, 1000, QImage::Format_RGB32);
    image.fill(Qt::blue);
    QVERIFY(image.save(path, "PNG"));

    BuiltinSettings settings;
    settings.setReadDirectories({dir.path()});
    settings.setReadWriteDirectories({});
    settings.setReadFilesEnabled(true);
    FileToolProvider provider(&settings);
    ChatSession session;

    Message result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                             QJsonObject{{QStringLiteral("path"), path}});
    QCOMPARE(result.role, Role::Tool);
    QCOMPARE(result.images.size(), 1);
    QCOMPARE(result.images.constFirst().mimeType, QStringLiteral("image/png"));
    QCOMPARE(result.images.constFirst().width, ImagePreprocessor::maxDimension());
    QCOMPARE(result.images.constFirst().height, 768);
    QVERIFY(result.images.constFirst().resized);
    QVERIFY(!result.images.constFirst().data.isEmpty());
    const QJsonObject json = readResult(result);
    QCOMPARE(json.value(QStringLiteral("type")).toString(), QStringLiteral("image"));
    QCOMPARE(json.value(QStringLiteral("mimeType")).toString(), QStringLiteral("image/png"));
    QVERIFY(!json.contains(QStringLiteral("text")));

    const QString corrupt = dir.filePath(QStringLiteral("broken.png"));
    writeFixture(corrupt, QByteArrayLiteral("not an image"));
    result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                     QJsonObject{{QStringLiteral("path"), corrupt}});
    QVERIFY(result.images.isEmpty());
    QVERIFY(result.content.contains(QStringLiteral("image"), Qt::CaseInsensitive));
}

void TestFileTool::openUsesDefaultApplicationWithoutReturningContent() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("document.txt"));
    writeFixture(path, QByteArrayLiteral("must not enter the model context"));
    BuiltinSettings settings;
    settings.setReadDirectories({dir.path()});
    settings.setReadWriteDirectories({});
    settings.setOpenFilesEnabled(true);
    QString openedPath;
    int openCalls = 0;
    bool failOpen = false;
    FileToolProvider provider(&settings, nullptr, {}, [&](const QString &opened, QString *error) {
        ++openCalls;
        openedPath = opened;
        if (failOpen) {
            *error = QStringLiteral("open portal unavailable");
            return false;
        }
        return true;
    });
    ChatSession session;

    Message result = runTool(provider, session, QStringLiteral("builtin__open_file"),
                             QJsonObject{{QStringLiteral("path"), path}});
    const QJsonObject json = readResult(result);
    QCOMPARE(openCalls, 1);
    QCOMPARE(openedPath, QFileInfo(path).canonicalFilePath());
    QCOMPARE(json.size(), 2);
    QCOMPARE(json.value(QStringLiteral("path")).toString(), openedPath);
    QVERIFY(json.value(QStringLiteral("opened")).toBool());
    QVERIFY(result.images.isEmpty());
    QVERIFY(!result.content.contains(QStringLiteral("must not enter")));
    QVERIFY(QFileInfo::exists(path));

    failOpen = true;
    result = runTool(provider, session, QStringLiteral("builtin__open_file"),
                     QJsonObject{{QStringLiteral("path"), path}});
    QVERIFY(result.content.contains(QStringLiteral("open portal unavailable")));
}

void TestFileTool::openEnforcesReadPermissions() {
    QTemporaryDir allowed;
    QTemporaryDir outside;
    QVERIFY(allowed.isValid());
    QVERIFY(outside.isValid());
    const QString outsideFile = outside.filePath(QStringLiteral("secret.txt"));
    writeFixture(outsideFile, QByteArrayLiteral("secret"));
    BuiltinSettings settings;
    settings.setReadDirectories({allowed.path()});
    settings.setReadWriteDirectories({});
    int openCalls = 0;
    FileToolProvider provider(&settings, nullptr, {}, [&](const QString &, QString *) {
        ++openCalls;
        return true;
    });
    ChatSession session;

    Message result = runTool(provider, session, QStringLiteral("builtin__open_file"),
                             QJsonObject{{QStringLiteral("path"), outsideFile}});
    QVERIFY(result.content.contains(QStringLiteral("disabled")));
    QCOMPARE(openCalls, 0);

    settings.setOpenFilesEnabled(true);
    result = runTool(provider, session, QStringLiteral("builtin__open_file"),
                     QJsonObject{{QStringLiteral("path"), outsideFile}});
    QVERIFY(result.content.contains(QStringLiteral("Access denied")));
    QCOMPARE(openCalls, 0);

    result = runTool(provider, session, QStringLiteral("builtin__open_file"),
                     QJsonObject{{QStringLiteral("path"), allowed.path()}});
    QVERIFY(result.content.contains(QStringLiteral("not a regular file")));
    QCOMPARE(openCalls, 0);
}

void TestFileTool::readEnforcesDirectoryPermissions() {
    QTemporaryDir allowed;
    QTemporaryDir outside;
    QVERIFY(allowed.isValid());
    QVERIFY(outside.isValid());
    const QString secret = outside.filePath(QStringLiteral("secret.txt"));
    writeFixture(secret, QByteArrayLiteral("secret"));
    writeFixture(allowed.filePath(QStringLiteral("allowed.txt")), QByteArrayLiteral("allowed"));

    BuiltinSettings settings;
    settings.setReadDirectories({allowed.path()});
    settings.setReadWriteDirectories({});
    settings.setReadFilesEnabled(true);
    FileToolProvider provider(&settings);
    ChatSession session;

    Message result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                             QJsonObject{{QStringLiteral("path"), secret}});
    QVERIFY(result.content.contains(QStringLiteral("Access denied")));
    result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                     QJsonObject{{QStringLiteral("path"), QStringLiteral("relative.txt")}});
    QVERIFY(result.content.contains(QStringLiteral("absolute")));
    result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                     QJsonObject{{QStringLiteral("path"), allowed.path()}});
    QVERIFY(result.content.contains(QStringLiteral("not a regular file")));

    const QString link = allowed.filePath(QStringLiteral("link.txt"));
    if (QFile::link(secret, link)) {
        result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                         QJsonObject{{QStringLiteral("path"), link}});
        QVERIFY(result.content.contains(QStringLiteral("Access denied")));
    }
}

void TestFileTool::writeCreatesAppendsAndReplacesText() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    BuiltinSettings settings;
    settings.setReadDirectories({});
    settings.setReadWriteDirectories({dir.path()});
    settings.setReadFilesEnabled(true);
    settings.setWriteFilesEnabled(true);
    FileToolProvider provider(&settings);
    ChatSession session;
    const QString path = dir.filePath(QStringLiteral("new/nested/note.txt"));

    Message result =
        runTool(provider, session, QStringLiteral("builtin__write_file"),
                QJsonObject{{QStringLiteral("path"), path},
                            {QStringLiteral("content"), QString::fromUtf8("First \u00e4\n")},
                            {QStringLiteral("mode"), QStringLiteral("create")}});
    QVERIFY2(result.content.contains(QStringLiteral("create succeeded")),
             qPrintable(result.content));
    QCOMPARE(readFixture(path), QByteArray("First \xC3\xA4\n"));

    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), path},
                                 {QStringLiteral("content"), QStringLiteral("replacement")},
                                 {QStringLiteral("mode"), QStringLiteral("create")}});
    QVERIFY(result.content.contains(QStringLiteral("already exists")));
    QCOMPARE(readFixture(path), QByteArray("First \xC3\xA4\n"));

    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), path},
                                 {QStringLiteral("content"), QStringLiteral("Second\n")},
                                 {QStringLiteral("mode"), QStringLiteral("append")}});
    QVERIFY(result.content.contains(QStringLiteral("append succeeded")));
    QCOMPARE(readFixture(path), QByteArray("First \xC3\xA4\nSecond\n"));

    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), path},
                                 {QStringLiteral("content"), QStringLiteral("Replacement")},
                                 {QStringLiteral("mode"), QStringLiteral("replace")}});
    QVERIFY(result.content.contains(QStringLiteral("replace succeeded")));
    QCOMPARE(readFixture(path), QByteArrayLiteral("Replacement"));

    result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                     QJsonObject{{QStringLiteral("path"), path}});
    QCOMPARE(readResult(result).value(QStringLiteral("text")).toString(),
             QStringLiteral("Replacement"));

    const QString appendedNewFile = dir.filePath(QStringLiteral("append-new.json"));
    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), appendedNewFile},
                                 {QStringLiteral("content"), QStringLiteral("{}")},
                                 {QStringLiteral("mode"), QStringLiteral("append")}});
    QVERIFY(result.content.contains(QStringLiteral("append succeeded")));
    QCOMPARE(readFixture(appendedNewFile), QByteArrayLiteral("{}"));
}

void TestFileTool::writeEnforcesPermissionsAndTextOnly() {
    QTemporaryDir allowed;
    QTemporaryDir outside;
    QVERIFY(allowed.isValid());
    QVERIFY(outside.isValid());
    BuiltinSettings settings;
    settings.setReadDirectories({allowed.path()});
    settings.setReadWriteDirectories({});
    settings.setWriteFilesEnabled(true);
    FileToolProvider provider(&settings);
    ChatSession session;

    const QString denied = outside.filePath(QStringLiteral("denied.txt"));
    Message result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                             QJsonObject{{QStringLiteral("path"), denied},
                                         {QStringLiteral("content"), QStringLiteral("no")},
                                         {QStringLiteral("mode"), QStringLiteral("create")}});
    QVERIFY(result.content.contains(QStringLiteral("Access denied")));
    QVERIFY(!QFileInfo::exists(denied));
    const QString readOnly = allowed.filePath(QStringLiteral("read-only.txt"));
    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), readOnly},
                                 {QStringLiteral("content"), QStringLiteral("no")},
                                 {QStringLiteral("mode"), QStringLiteral("create")}});
    QVERIFY(result.content.contains(QStringLiteral("Access denied")));
    QVERIFY(!QFileInfo::exists(readOnly));

    settings.setReadWriteDirectories({allowed.path()});
    const QString binary = allowed.filePath(QStringLiteral("binary.dat"));
    writeFixture(binary, QByteArray("\0\x01\x02\xff", 4));
    for (const QString &mode : {QStringLiteral("replace"), QStringLiteral("append")}) {
        result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                         QJsonObject{{QStringLiteral("path"), binary},
                                     {QStringLiteral("content"), QStringLiteral("no")},
                                     {QStringLiteral("mode"), mode}});
        QVERIFY(result.content.contains(QStringLiteral("binary or non-text")));
        QCOMPARE(readFixture(binary), QByteArray("\0\x01\x02\xff", 4));
    }

    const QString external = outside.filePath(QStringLiteral("external.txt"));
    writeFixture(external, QByteArrayLiteral("external"));
    const QString link = allowed.filePath(QStringLiteral("link.txt"));
    if (QFile::link(external, link)) {
        result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                         QJsonObject{{QStringLiteral("path"), link},
                                     {QStringLiteral("content"), QStringLiteral("no")},
                                     {QStringLiteral("mode"), QStringLiteral("replace")}});
        QVERIFY(!result.content.contains(QStringLiteral("succeeded")));
        QCOMPARE(readFixture(external), QByteArrayLiteral("external"));
    }
}

void TestFileTool::deleteMovesRegularFilesToTrash() {
    QTemporaryDir dir;
    QTemporaryDir trash;
    QVERIFY(dir.isValid());
    QVERIFY(trash.isValid());
    EnvVarRestore dataHome("XDG_DATA_HOME");
    qputenv("XDG_DATA_HOME", trash.path().toUtf8());
    BuiltinSettings settings;
    settings.setReadDirectories({});
    settings.setReadWriteDirectories({dir.path()});
    FileToolProvider provider(&settings);
    ChatSession session;
    const QString text = dir.filePath(QStringLiteral("note.txt"));
    const QString binary = dir.filePath(QStringLiteral("binary.dat"));
    writeFixture(text, QByteArrayLiteral("delete me"));
    writeFixture(binary, QByteArray("\0\x01\x02\xff", 4));

    Message result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                             QJsonObject{{QStringLiteral("path"), text}});
    QVERIFY(result.content.contains(QStringLiteral("disabled")));
    QVERIFY(QFileInfo::exists(text));

    settings.setDeleteFilesEnabled(true);
    result =
        runTool(provider, session, QStringLiteral("builtin__delete_file"),
                QJsonObject{{QStringLiteral("path"), text}, {QStringLiteral("unknown"), true}});
    QVERIFY(result.content.contains(QStringLiteral("Unknown argument")));
    QVERIFY(QFileInfo::exists(text));

    const QString canonicalText = QFileInfo(text).canonicalFilePath();
    result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                     QJsonObject{{QStringLiteral("path"), text}});
    const QJsonObject json = readResult(result);
    QVERIFY(json.value(QStringLiteral("deleted")).toBool());
    QCOMPARE(json.value(QStringLiteral("path")).toString(), canonicalText);
    const QString trashPath = json.value(QStringLiteral("trashPath")).toString();
    QVERIFY(!trashPath.isEmpty());
    QVERIFY(trashPath.startsWith(trash.path() + QDir::separator()));
    QVERIFY(QFileInfo::exists(trashPath));
    QCOMPARE(readFixture(trashPath), QByteArrayLiteral("delete me"));
    QVERIFY(!QFileInfo::exists(text));
    QVERIFY(QFileInfo::exists(binary));

    result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                     QJsonObject{{QStringLiteral("path"), binary}});
    const QJsonObject binaryJson = readResult(result);
    QVERIFY(binaryJson.value(QStringLiteral("deleted")).toBool());
    const QString binaryTrashPath = binaryJson.value(QStringLiteral("trashPath")).toString();
    QVERIFY(QFileInfo::exists(binaryTrashPath));
    QCOMPARE(readFixture(binaryTrashPath), QByteArray("\0\x01\x02\xff", 4));
    QVERIFY(!QFileInfo::exists(binary));

    result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                     QJsonObject{{QStringLiteral("path"), text}});
    QVERIFY(result.content.contains(QStringLiteral("does not exist")));

    const QString directory = dir.filePath(QStringLiteral("folder"));
    const QString nested = dir.filePath(QStringLiteral("folder/keep.txt"));
    QVERIFY(QDir().mkpath(directory));
    writeFixture(nested, QByteArrayLiteral("keep"));
    result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                     QJsonObject{{QStringLiteral("path"), directory}});
    QVERIFY(result.content.contains(QStringLiteral("not a regular file")));
    QVERIFY(QFileInfo::exists(directory));
    QVERIFY(QFileInfo::exists(nested));
}

void TestFileTool::deleteEnforcesWritePermissions() {
    QTemporaryDir readOnly;
    QTemporaryDir writable;
    QTemporaryDir outside;
    QTemporaryDir trash;
    QVERIFY(readOnly.isValid());
    QVERIFY(writable.isValid());
    QVERIFY(outside.isValid());
    QVERIFY(trash.isValid());
    EnvVarRestore dataHome("XDG_DATA_HOME");
    qputenv("XDG_DATA_HOME", trash.path().toUtf8());
    const QString readOnlyFile = readOnly.filePath(QStringLiteral("read-only.txt"));
    const QString writableFile = writable.filePath(QStringLiteral("writable.txt"));
    const QString outsideFile = outside.filePath(QStringLiteral("outside.txt"));
    writeFixture(readOnlyFile, QByteArrayLiteral("read only"));
    writeFixture(writableFile, QByteArrayLiteral("writable"));
    writeFixture(outsideFile, QByteArrayLiteral("outside"));

    BuiltinSettings settings;
    settings.setReadDirectories({readOnly.path()});
    settings.setReadWriteDirectories({writable.path()});
    settings.setReadFilesEnabled(true);
    settings.setDeleteFilesEnabled(true);
    FileToolProvider provider(&settings);
    ChatSession session;

    Message result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                             QJsonObject{{QStringLiteral("path"), readOnlyFile}});
    QVERIFY(result.content.contains(QStringLiteral("Access denied")));
    QVERIFY(QFileInfo::exists(readOnlyFile));

    result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                     QJsonObject{{QStringLiteral("path"), outsideFile}});
    QVERIFY(result.content.contains(QStringLiteral("Access denied")));
    QVERIFY(QFileInfo::exists(outsideFile));

    result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                     QJsonObject{{QStringLiteral("path"), writableFile}});
    const QJsonObject writableJson = readResult(result);
    QVERIFY(writableJson.value(QStringLiteral("deleted")).toBool());
    const QString writableTrashPath = writableJson.value(QStringLiteral("trashPath")).toString();
    QVERIFY(writableTrashPath.startsWith(trash.path() + QDir::separator()));
    QVERIFY(QFileInfo::exists(writableTrashPath));
    QVERIFY(!QFileInfo::exists(writableFile));

    const QString link = writable.filePath(QStringLiteral("link.txt"));
    if (QFile::link(outsideFile, link)) {
        result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                         QJsonObject{{QStringLiteral("path"), link}});
        QVERIFY(result.content.contains(QStringLiteral("symbolic link")) ||
                result.content.contains(QStringLiteral("Access denied")));
        QVERIFY(QFileInfo::exists(outsideFile));
        QVERIFY(QFileInfo::exists(link));
    }
}

void TestFileTool::deleteUsesPortalResult() {
    QTemporaryDir dir;
    QTemporaryDir portalTrash;
    QVERIFY(dir.isValid());
    QVERIFY(portalTrash.isValid());
    const QString path = dir.filePath(QStringLiteral("portal.txt"));
    const QString destination = portalTrash.filePath(QStringLiteral("portal.txt"));
    writeFixture(path, QByteArrayLiteral("portal content"));
    BuiltinSettings settings;
    settings.setReadDirectories({});
    settings.setReadWriteDirectories({dir.path()});
    settings.setDeleteFilesEnabled(true);
    int nativeCalls = 0;
    FileTrash fileTrash(
        true,
        [&](const QString &source) {
            if (!QFile::rename(source, destination))
                return TrashResult{.error = QStringLiteral("portal rename failed")};
            return TrashResult{.success = true};
        },
        [&](const QString &) {
            ++nativeCalls;
            return TrashResult{.success = true};
        });
    FileToolProvider provider(&settings, nullptr, std::move(fileTrash));
    ChatSession session;

    const Message result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                                   QJsonObject{{QStringLiteral("path"), path}});
    const QJsonObject json = readResult(result);
    QVERIFY(json.value(QStringLiteral("deleted")).toBool());
    QVERIFY(json.value(QStringLiteral("trashPath")).toString().isEmpty());
    QVERIFY(!QFileInfo::exists(path));
    QCOMPARE(readFixture(destination), QByteArrayLiteral("portal content"));
    QCOMPARE(nativeCalls, 0);
}

void TestFileTool::deleteReportsPortalFailureWithoutFallback() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("keep.txt"));
    writeFixture(path, QByteArrayLiteral("keep me"));
    BuiltinSettings settings;
    settings.setReadDirectories({});
    settings.setReadWriteDirectories({dir.path()});
    settings.setDeleteFilesEnabled(true);
    int nativeCalls = 0;
    FileTrash fileTrash(
        true,
        [](const QString &) { return TrashResult{.error = QStringLiteral("portal unavailable")}; },
        [&](const QString &) {
            ++nativeCalls;
            return TrashResult{.success = true};
        });
    FileToolProvider provider(&settings, nullptr, std::move(fileTrash));
    ChatSession session;

    const Message result = runTool(provider, session, QStringLiteral("builtin__delete_file"),
                                   QJsonObject{{QStringLiteral("path"), path}});
    QVERIFY(result.content.contains(QStringLiteral("portal unavailable")));
    QVERIFY(QFileInfo::exists(path));
    QCOMPARE(readFixture(path), QByteArrayLiteral("keep me"));
    QCOMPARE(nativeCalls, 0);
}

void TestFileTool::invalidAndDisabledCallsDoNotWrite() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    BuiltinSettings settings;
    settings.setReadDirectories({dir.path()});
    settings.setReadWriteDirectories({dir.path()});
    FileToolProvider provider(&settings);
    ChatSession session;
    const QString path = dir.filePath(QStringLiteral("file.txt"));

    Message result = runTool(provider, session, QStringLiteral("builtin__read_file"),
                             QJsonObject{{QStringLiteral("path"), path}});
    QVERIFY(result.content.contains(QStringLiteral("disabled")));
    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), path},
                                 {QStringLiteral("content"), QStringLiteral("text")},
                                 {QStringLiteral("mode"), QStringLiteral("create")}});
    QVERIFY(result.content.contains(QStringLiteral("disabled")));
    QVERIFY(!QFileInfo::exists(path));

    settings.setWriteFilesEnabled(true);
    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), path},
                                 {QStringLiteral("content"), QStringLiteral("text")},
                                 {QStringLiteral("mode"), QStringLiteral("invalid")}});
    QVERIFY(result.content.contains(QStringLiteral("create, replace, or append")));
    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), path},
                                 {QStringLiteral("mode"), QStringLiteral("create")}});
    QVERIFY(result.content.contains(QStringLiteral("content")));
    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), path},
                                 {QStringLiteral("content"), QStringLiteral("text")},
                                 {QStringLiteral("mode"), QStringLiteral("create")},
                                 {QStringLiteral("unknown"), true}});
    QVERIFY(result.content.contains(QStringLiteral("Unknown argument")));
    QVERIFY(!QFileInfo::exists(path));

    result = runTool(provider, session, QStringLiteral("builtin__write_file"),
                     QJsonObject{{QStringLiteral("path"), path},
                                 {QStringLiteral("content"), QString()},
                                 {QStringLiteral("mode"), QStringLiteral("create")}});
    QVERIFY(result.content.contains(QStringLiteral("create succeeded")));
    QVERIFY(QFileInfo::exists(path));
    QCOMPARE(QFileInfo(path).size(), 0);
}

QTEST_GUILESS_MAIN(TestFileTool)

#include "tst_filetool.moc"
