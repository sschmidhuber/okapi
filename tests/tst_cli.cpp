#include "cli/cli.h"

#include "backends/ibackend.h"
#include "cli/terminalmarkdown.h"
#include "core/apppaths.h"
#include "core/backendconfig.h"
#include "core/backendregistry.h"
#include "core/builtinprovider.h"
#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "storage/chatdatabase.h"

#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace okapi;

namespace {

// Records what the runner passed to the backend, outliving the backend
// instance itself (which is destroyed when run() returns).
struct FakeState {
    int lastHistorySize = 0;
    QString lastModel;
    QString lastSystemPrompt;
    QVector<ImageAttachment> lastSystemImages;
    QVector<FileAttachment> lastSystemFiles;
    QString failWith;
    int failStatus = 0;
    QString reasoning;
    QString reply;
    QString toolReply;
    QVector<ToolCall> toolCalls;
    QJsonArray offeredTools;
    int sendCount = 0;
    int toolRounds = 1;
    int silentToolRound = -1;
    bool newMessagePerRound = false;
    bool contentWithoutTokens = false;
    bool suppressReply = false;
    const QString *output = nullptr;
    QString outputAtSecondRound;
    QString outputAfterFirstChunk;
    bool chunked = false;
    QStringList models = {QStringLiteral("fake-model"), QStringLiteral("fake-model-2")};
    // Optional per-backend model lists, keyed by backend id (with braces).
    QHash<QString, QStringList> modelsByBackend;
};

class FakeBackend : public IBackend {
public:
    FakeBackend(BackendConfig config, FakeState *state)
        : IBackend(std::move(config)), m_state(state) {}

    void listModels() override {
        const QStringList models =
            m_state->modelsByBackend.value(config().id.toString(), m_state->models);
        QTimer::singleShot(0, this, [this, models] { emit modelsReady(models); });
    }

    void sendMessage(ChatSession *session, const QString &model,
                     const QUuid &continueMessageId = {}) override {
        const int round = ++m_state->sendCount;
        if (round == 2 && m_state->output)
            m_state->outputAtSecondRound = *m_state->output;
        m_state->lastHistorySize = static_cast<int>(session->messages().size());
        m_state->lastModel = model;
        for (const auto &message : session->messages()) {
            if (message.role == Role::System) {
                m_state->lastSystemPrompt = message.textForModel();
                m_state->lastSystemImages = message.images;
                m_state->lastSystemFiles = message.files;
                break;
            }
        }
        QString accumulated;
        QString accumulatedReasoning;
        QUuid continuation = continueMessageId;
        if (m_state->newMessagePerRound)
            continuation = {};
        const QUuid id =
            beginAssistantMessage(session, continuation, accumulated, accumulatedReasoning);
        QTimer::singleShot(0, this, [this, id, round, session, accumulated] mutable {
            if (!m_state->failWith.isEmpty()) {
                emit failed(id, m_state->failWith, m_state->failStatus);
                return;
            }
            if (round <= m_state->toolRounds && !m_state->toolCalls.isEmpty()) {
                if (!m_state->reasoning.isEmpty())
                    emit reasoningReceived(id, m_state->reasoning);
                if (round != m_state->silentToolRound) {
                    accumulated += m_state->reply;
                    if (m_state->contentWithoutTokens)
                        session->updateMessage(id, accumulated, false);
                    else if (!m_state->reply.isEmpty())
                        emit tokenReceived(id, accumulated);
                }
                emit toolCallsRequested(id, m_state->toolCalls);
                emit finished(id);
                return;
            }
            if (!m_state->reasoning.isEmpty())
                emit reasoningReceived(id, m_state->reasoning);
            QString reply =
                m_state->reply.isEmpty() ? QStringLiteral("Hello, world") : m_state->reply;
            if (round > m_state->toolRounds && !m_state->toolReply.isEmpty())
                reply = m_state->toolReply;
            if (m_state->suppressReply) {
                emit finished(id);
                return;
            }
            if (m_state->chunked && reply.size() > 1) {
                accumulated += reply.left(reply.size() / 2);
                emit tokenReceived(id, accumulated);
                if (m_state->output)
                    m_state->outputAfterFirstChunk = *m_state->output;
                accumulated += reply.mid(reply.size() / 2);
                emit tokenReceived(id, accumulated);
            } else {
                accumulated += reply;
                emit tokenReceived(id, accumulated);
            }
            emit finished(id);
        });
    }

    void cancel() override {}

    [[nodiscard]] bool supportsTools() const override { return true; }

    void setAvailableTools(const QJsonArray &tools) override { m_state->offeredTools = tools; }

private:
    FakeState *m_state;
};

class FakeBuiltinProvider : public BuiltinToolProvider {
public:
    [[nodiscard]] QJsonArray availableTools() const override { return tools; }

    bool executeToolCall(ChatSession *session, const ToolCall &call) override {
        calls.append(call);
        Message message;
        message.role = Role::Tool;
        message.toolCallId = call.id;
        message.toolName = call.name;
        message.content = QStringLiteral("Result for %1").arg(call.id);
        session->appendMessage(message);
        emit toolResultReady(session->id(), call.name, message.content, false);
        return true;
    }

    QJsonArray tools;
    QVector<ToolCall> calls;
};

// Adds one enabled backend to an existing chat database and returns its id.
QString addBackend(const QString &dbPath, const QString &name) {
    ChatDatabase database;
    if (!database.open(dbPath))
        return {};
    BackendRegistry registry;
    registry.load(database);
    auto &config = registry.add(name, BackendKind::Ollama);
    config.baseUrl = QStringLiteral("http://127.0.0.1:1");
    config.enabled = true;
    registry.save();
    database.close();
    return config.id.toString();
}

// Creates a fresh chat database with one enabled backend and returns its id.
QString makeDatabaseWithBackend(const QString &path) {
    ChatDatabase database;
    if (!database.open(path))
        return {};
    database.close();
    return addBackend(path, QStringLiteral("Fake backend"));
}

// Sets the CLI default model (as the GUI's Settings > Models > Defaults tab
// would) so CLI runs without -m can resolve a model.
void setCliDefault(const QString &backendId, const QString &model) {
    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("defaults/cli/backend"), backendId);
    settings.setValue(QStringLiteral("defaults/cli/model"), model);
    settings.sync();
}

void clearCliDefault() {
    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    settings.remove(QStringLiteral("defaults/cli/backend"));
    settings.remove(QStringLiteral("defaults/cli/model"));
    settings.sync();
}

struct RunResult {
    int exitCode = -1;
    QString out;
    QString err;
    FakeState state;
};

RunResult runRunner(const CliOptions &options, const QString &databasePath,
                    const QString &reasoning = {}, bool terminal = false) {
    QString outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    RunResult result;
    if (!reasoning.isEmpty())
        result.state.reasoning = reasoning;
    CliRunner runner(options, databasePath, &out, &err);
    runner.terminalOutput = terminal;
    runner.colorOutput = terminal;
    runner.backendFactory = [&result](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &result.state));
    };
    result.exitCode = runner.run();
    result.out = std::move(outString);
    result.err = std::move(errString);
    return result;
}

CliOptions messageOptions(const QString &message) {
    CliOptions options;
    options.positional = {message};
    return options;
}

CliOptions jsonMessageOptions(const QString &message) {
    CliOptions options = messageOptions(message);
    options.format = QStringLiteral("json");
    return options;
}

QString firstSessionId(const QString &databasePath) {
    ChatDatabase db;
    if (!db.open(databasePath))
        return {};
    const auto sessions = db.loadSessions();
    return sessions.isEmpty() ? QString() : sessions.first().id;
}

class EnvVarRestore {
public:
    explicit EnvVarRestore(const char *name)
        : m_name(name), m_wasSet(qEnvironmentVariableIsSet(name)), m_value(qgetenv(name)) {}
    ~EnvVarRestore() {
        if (m_wasSet)
            qputenv(m_name, m_value);
        else
            qunsetenv(m_name);
    }

private:
    const char *m_name;
    bool m_wasSet;
    QByteArray m_value;
};

} // namespace

class TestCli : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void parseDefaults();
    void parseAllOptions();
    void parseLongOptions();
    void parseSessionOptionRemoved();
    void parseFormatAliases();
    void parseInvalidFormat();
    void parseUnknownOption();
    void parseChatsCommand();
    void parseChatsWithArgumentsFails();
    void parseModelsCommand();
    void parseModelsWithArgumentsFails();
    void parseSessionCommand();
    void parseSessionCommandArgumentCount();
    void parseHelpAndVersion();
    void cliApplicationChoiceMatchesToolNeeds();
    void cliGraphicsEnvironmentRespectsDisplayAndFlags();
    void helpListsCommandsBelowMessage();
    void formatTextOutput();
    void formatMarkdownOutput();
    void formatJsonOutput();
    void formatSessionListText();
    void formatSessionListJson();
    void attachmentsFromTextFile();
    void attachmentsFromImage();
    void attachmentsMissingFile();
    void runnerSendsMessageAndPersists();
    void runnerSystemPromptContainsFilePermissions();
    void runnerInjectsTopicContextWithoutPersistingIt();
    void runnerBuiltinToolRoundTrip();
    void runnerStreamsVisibleToolRoundOutput();
    void runnerMarkdownOmitsThinking();
    void runnerMarkdownOmitsUnstreamedToolRounds();
    void runnerJsonFormat();
    void runnerJsonOmitsIntermediateToolRounds();
    void runnerOmitsEmptyFinalToolRound();
    void runnerDoesNotAddNewlineForEmptyToolRounds();
    void runnerReasoningExcludedFromOutput();
    void runnerContinuesLastActiveSession();
    void runnerNewFlagStartsNewSession();
    void runnerSessionCommandActivatesSession();
    void runnerSessionCommandUnknownId();
    void runnerSessionCommandInvalidId();
    void runnerNoModelWithoutCliDefault();
    void runnerModelOptionOverridesCliDefault();
    void runnerModelOptionPicksBackendThatHasTheModel();
    void runnerUnknownModelFailsWithBackendList();
    void runnerBackendFailure();
    void runnerModelNotFoundListsAvailableModels();
    void runnerNestedJsonErrorIsUnwrapped();
    void runnerChatsCommand();
    void runnerChatsCommandJson();
    void runnerModelsCommand();
    void runnerModelsCommandJson();
    void runnerAttachesFileToMessage();
    void renderTerminalMarkdownPlain();
    void renderTerminalMarkdownColor();
    void renderTerminalMarkdownBlocks();
    void runnerMarkdownTerminalOutput();
    void runnerMarkdownAlias();
    void runnerMarkdownTerminalSkipsReasoning();
    void runnerMarkdownPipedStaysRaw();
    void runnerTextFormatStaysPlainOnTerminal();
    void runnerChatsMarkdownTerminal();
    void runnerMarkdownTerminalStreamsChunks();
    void terminalStreamHoldsIncompleteLines();
    void terminalStreamDoesNotSplitMarkup();
    void terminalStreamTable();

private:
    QTemporaryDir m_home;
};

void TestCli::initTestCase() {
    QVERIFY(m_home.isValid());
    // Redirect config and data into a per-process temp dir, like the other
    // tests, so the CLI reads an isolated okapi.conf (system prompt, CLI
    // default model, active session) and never touches the real user config.
    qputenv("XDG_CONFIG_HOME", (m_home.path() + QStringLiteral("/.config")).toUtf8());
    qputenv("XDG_DATA_HOME", (m_home.path() + QStringLiteral("/.local/share")).toUtf8());
}

void TestCli::parseDefaults() {
    CliOptions options;
    QString error;
    QVERIFY(parseCliArguments({QStringLiteral("hello world")}, options, error));
    QVERIFY(error.isEmpty());
    QCOMPARE(options.positional, QStringList{QStringLiteral("hello world")});
    QCOMPARE(options.format, QStringLiteral("text"));
    QVERIFY(options.model.isEmpty());
    QVERIFY(!options.newSession);
    QVERIFY(options.attachments.isEmpty());
    QVERIFY(!options.helpRequested);
    QVERIFY(!options.versionRequested);
}

void TestCli::parseAllOptions() {
    CliOptions options;
    QString error;
    QVERIFY(parseCliArguments({QStringLiteral("-m"), QStringLiteral("llama3"), QStringLiteral("-n"),
                               QStringLiteral("-f"), QStringLiteral("json"), QStringLiteral("-a"),
                               QStringLiteral("/tmp/a.pdf"), QStringLiteral("-a"),
                               QStringLiteral("/tmp/b.png"), QStringLiteral("hi"),
                               QStringLiteral("there")},
                              options, error));
    QCOMPARE(options.model, QStringLiteral("llama3"));
    QVERIFY(options.newSession);
    QCOMPARE(options.format, QStringLiteral("json"));
    QCOMPARE(options.attachments,
             QStringList({QStringLiteral("/tmp/a.pdf"), QStringLiteral("/tmp/b.png")}));
    QCOMPARE(options.positional, QStringList({QStringLiteral("hi"), QStringLiteral("there")}));
}

void TestCli::parseLongOptions() {
    CliOptions options;
    QString error;
    QVERIFY(parseCliArguments({QStringLiteral("--model"), QStringLiteral("m1"),
                               QStringLiteral("--new"), QStringLiteral("--format"),
                               QStringLiteral("markdown"), QStringLiteral("--attachment"),
                               QStringLiteral("/tmp/x.txt"), QStringLiteral("msg")},
                              options, error));
    QCOMPARE(options.model, QStringLiteral("m1"));
    QVERIFY(options.newSession);
    QCOMPARE(options.format, QStringLiteral("markdown"));
    QCOMPARE(options.attachments, QStringList{QStringLiteral("/tmp/x.txt")});
    QCOMPARE(options.positional, QStringList{QStringLiteral("msg")});
}

void TestCli::parseSessionOptionRemoved() {
    // -s/--session no longer exists; use "okapi session <id>" instead.
    CliOptions options;
    QString error;
    QVERIFY(!parseCliArguments({QStringLiteral("-s"), QStringLiteral("abc"), QStringLiteral("hi")},
                               options, error));
    QVERIFY(!error.isEmpty());
    QVERIFY(
        !parseCliArguments({QStringLiteral("--session"), QStringLiteral("abc")}, options, error));
    QVERIFY(!error.isEmpty());
}

// "md" is accepted as a short form of the markdown format, in any case.
void TestCli::parseFormatAliases() {
    CliFormat format = CliFormat::Text;
    QVERIFY(parseCliFormat(QStringLiteral("md"), format));
    QVERIFY(format == CliFormat::Markdown);
    QVERIFY(parseCliFormat(QStringLiteral("MD"), format));
    QVERIFY(format == CliFormat::Markdown);
    QVERIFY(parseCliFormat(QStringLiteral("Markdown"), format));
    QVERIFY(format == CliFormat::Markdown);

    CliOptions options;
    QString error;
    QVERIFY(parseCliArguments({QStringLiteral("-f"), QStringLiteral("md"), QStringLiteral("hi")},
                              options, error));
    QVERIFY(error.isEmpty());
    QCOMPARE(options.positional, QStringList{QStringLiteral("hi")});
}

void TestCli::parseInvalidFormat() {
    CliOptions options;
    QString error;
    QVERIFY(!parseCliArguments({QStringLiteral("-f"), QStringLiteral("xml"), QStringLiteral("hi")},
                               options, error));
    QVERIFY(error.contains(QStringLiteral("xml")));
}

void TestCli::parseUnknownOption() {
    CliOptions options;
    QString error;
    QVERIFY(!parseCliArguments({QStringLiteral("--nope")}, options, error));
    QVERIFY(!error.isEmpty());
}

void TestCli::parseChatsCommand() {
    CliOptions options;
    QString error;
    QVERIFY(parseCliArguments({QStringLiteral("chats")}, options, error));
    QVERIFY(isChatsCommand(options.positional));
    QVERIFY(!isChatsCommand({QStringLiteral("chats"), QStringLiteral("x")}));
    QVERIFY(!isChatsCommand({QStringLiteral("hello")}));
    // "ls" is no longer a command, just a message.
    QVERIFY(!isChatsCommand({QStringLiteral("ls")}));
}

void TestCli::parseChatsWithArgumentsFails() {
    CliOptions options;
    QString error;
    QVERIFY(!parseCliArguments({QStringLiteral("chats"), QStringLiteral("extra")}, options, error));
    QVERIFY(!error.isEmpty());
}

void TestCli::parseModelsCommand() {
    CliOptions options;
    QString error;
    QVERIFY(parseCliArguments({QStringLiteral("models")}, options, error));
    QVERIFY(isModelsCommand(options.positional));
    QVERIFY(!isModelsCommand({QStringLiteral("models"), QStringLiteral("x")}));
    QVERIFY(!isModelsCommand({QStringLiteral("chats")}));
}

void TestCli::parseModelsWithArgumentsFails() {
    CliOptions options;
    QString error;
    QVERIFY(
        !parseCliArguments({QStringLiteral("models"), QStringLiteral("extra")}, options, error));
    QVERIFY(!error.isEmpty());
}

void TestCli::parseSessionCommand() {
    CliOptions options;
    QString error;
    QVERIFY(
        parseCliArguments({QStringLiteral("session"), QStringLiteral("abc-123")}, options, error));
    QCOMPARE(options.positional,
             QStringList({QStringLiteral("session"), QStringLiteral("abc-123")}));
    QVERIFY(isSessionCommand(options.positional));
    QVERIFY(!isSessionCommand({QStringLiteral("session")}));
    QVERIFY(
        !isSessionCommand({QStringLiteral("session"), QStringLiteral("a"), QStringLiteral("b")}));
    QVERIFY(!isSessionCommand({QStringLiteral("session-ish"), QStringLiteral("a")}));
}

void TestCli::parseSessionCommandArgumentCount() {
    CliOptions options;
    QString error;
    QVERIFY(!parseCliArguments({QStringLiteral("session")}, options, error));
    QVERIFY(!error.isEmpty());
    QVERIFY(!parseCliArguments(
        {QStringLiteral("session"), QStringLiteral("a"), QStringLiteral("b")}, options, error));
    QVERIFY(!error.isEmpty());
}

void TestCli::parseHelpAndVersion() {
    CliOptions options;
    QString error;
    QVERIFY(parseCliArguments({QStringLiteral("--help")}, options, error));
    QVERIFY(options.helpRequested);
    QVERIFY(!options.versionRequested);
    QVERIFY(parseCliArguments({QStringLiteral("--version")}, options, error));
    QVERIFY(options.versionRequested);
    QVERIFY(!options.helpRequested);
}

void TestCli::cliApplicationChoiceMatchesToolNeeds() {
    BuiltinSettings settings;
    QVERIFY(settings.timeEnabled());
    CliOptions options = messageOptions(QStringLiteral("weather"));
    QVERIFY(!cliNeedsGuiApplication(options, settings));

    settings.setReadFilesEnabled(true);
    QVERIFY(cliNeedsGuiApplication(options, settings));
    settings.setReadFilesEnabled(false);
    QVERIFY(!cliNeedsGuiApplication(options, settings));
    settings.setOpenFilesEnabled(true);
    QVERIFY(cliNeedsGuiApplication(options, settings));
    settings.setOpenFilesEnabled(false);
    QVERIFY(!cliNeedsGuiApplication(options, settings));
    settings.setWriteFilesEnabled(true);
    QVERIFY(cliNeedsGuiApplication(options, settings));
    settings.setWriteFilesEnabled(false);
    QVERIFY(!cliNeedsGuiApplication(options, settings));
    settings.setDeleteFilesEnabled(true);
    QVERIFY(cliNeedsGuiApplication(options, settings));
    settings.setDeleteFilesEnabled(false);
    QVERIFY(!cliNeedsGuiApplication(options, settings));

    settings.setAssistantEnabled(true);
    QVERIFY(cliNeedsGuiApplication(options, settings));

    options.positional = {QStringLiteral("chats")};
    QVERIFY(!cliNeedsGuiApplication(options, settings));
    options = messageOptions(QStringLiteral("weather"));
    options.helpRequested = true;
    QVERIFY(!cliNeedsGuiApplication(options, settings));
    options.helpRequested = false;
    options.versionRequested = true;
    QVERIFY(!cliNeedsGuiApplication(options, settings));

    options = messageOptions(QStringLiteral("weather"));
    settings.setOpenUrlsEnabled(false);
    settings.setClickingEnabled(false);
    settings.setFormsEnabled(false);
    settings.setDownloadsEnabled(false);
    settings.setTabManagementEnabled(false);
    QVERIFY(!cliNeedsGuiApplication(options, settings));
    settings.setTabManagementEnabled(true);
    QVERIFY(cliNeedsGuiApplication(options, settings));
}

void TestCli::cliGraphicsEnvironmentRespectsDisplayAndFlags() {
    EnvVarRestore platform("QT_QPA_PLATFORM");
    EnvVarRestore display("DISPLAY");
    EnvVarRestore waylandDisplay("WAYLAND_DISPLAY");
    EnvVarRestore flags("QTWEBENGINE_CHROMIUM_FLAGS");
#ifdef Q_OS_LINUX
    EnvVarRestore softwareOpenGl("LIBGL_ALWAYS_SOFTWARE");
    EnvVarRestore galliumDriver("GALLIUM_DRIVER");
    EnvVarRestore xcbSoftwareOpenGl("QT_XCB_FORCE_SOFTWARE_OPENGL");
    EnvVarRestore vulkanIcd("VK_ICD_FILENAMES");
    EnvVarRestore vulkanDriverFiles("VK_DRIVER_FILES");
    EnvVarRestore dataHome("XDG_DATA_HOME");
    EnvVarRestore dataDirs("XDG_DATA_DIRS");
    EnvVarRestore fontconfig("FONTCONFIG_FILE");
    EnvVarRestore cacheHome("XDG_CACHE_HOME");
    QString fallbackFontconfig;
#endif

    qunsetenv("QT_QPA_PLATFORM");
    qunsetenv("DISPLAY");
    qunsetenv("WAYLAND_DISPLAY");
    qunsetenv("QTWEBENGINE_CHROMIUM_FLAGS");
#ifdef Q_OS_LINUX
    qunsetenv("LIBGL_ALWAYS_SOFTWARE");
    qunsetenv("GALLIUM_DRIVER");
    qunsetenv("QT_XCB_FORCE_SOFTWARE_OPENGL");
    qunsetenv("VK_ICD_FILENAMES");
    qunsetenv("VK_DRIVER_FILES");
    const QString icdDirectory = m_home.path() + QStringLiteral("/vulkan-data/vulkan/icd.d");
    QVERIFY(QDir().mkpath(icdDirectory));
    const QString icdPath = icdDirectory + QStringLiteral("/lvp_icd.x86_64.json");
    QFile icdFile(icdPath);
    QVERIFY(icdFile.open(QIODevice::WriteOnly));
    QVERIFY(icdFile.write("{\"ICD\":{\"library_path\":\"libvulkan_lvp.so\"}}") > 0);
    icdFile.close();
    QVERIFY(QDir().mkpath(m_home.path() + QStringLiteral("/empty-system-data")));
    qputenv("XDG_DATA_HOME", (m_home.path() + QStringLiteral("/vulkan-data")).toLocal8Bit());
    qputenv("XDG_DATA_DIRS", (m_home.path() + QStringLiteral("/empty-system-data")).toLocal8Bit());
    const QString missingFontconfig = m_home.path() + QStringLiteral("/missing/fonts.conf");
    qputenv("FONTCONFIG_FILE", missingFontconfig.toLocal8Bit());
    qputenv("XDG_CACHE_HOME", (m_home.path() + QStringLiteral("/cache")).toLocal8Bit());
#endif
    configureCliGraphicsEnvironment();
    QCOMPARE(qgetenv("QT_QPA_PLATFORM"), QByteArray("offscreen"));
    QCOMPARE(qgetenv("QTWEBENGINE_CHROMIUM_FLAGS"), QByteArray("--disable-gpu"));
#ifdef Q_OS_LINUX
    QCOMPARE(qgetenv("LIBGL_ALWAYS_SOFTWARE"), QByteArray("1"));
    QCOMPARE(qgetenv("GALLIUM_DRIVER"), QByteArray("llvmpipe"));
    QCOMPARE(qgetenv("QT_XCB_FORCE_SOFTWARE_OPENGL"), QByteArray("1"));
    QCOMPARE(qgetenv("VK_ICD_FILENAMES"), icdPath.toLocal8Bit());
    QVERIFY(qgetenv("VK_DRIVER_FILES").isEmpty());

    fallbackFontconfig = QString::fromLocal8Bit(qgetenv("FONTCONFIG_FILE"));
    QVERIFY(!fallbackFontconfig.isEmpty());
    QVERIFY(fallbackFontconfig != missingFontconfig);
    QVERIFY(fallbackFontconfig.startsWith(m_home.path()));
    QFile file(fallbackFontconfig);
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString contents = QString::fromUtf8(file.readAll());
    QVERIFY(contents.contains(QStringLiteral("<fontconfig>")));
    QVERIFY(contents.contains(QStringLiteral("<cachedir>")));
#endif

    qunsetenv("QT_QPA_PLATFORM");
    qputenv("DISPLAY", ":42");
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", "--no-sandbox");
#ifdef Q_OS_LINUX
    qunsetenv("LIBGL_ALWAYS_SOFTWARE");
    qunsetenv("GALLIUM_DRIVER");
    qunsetenv("QT_XCB_FORCE_SOFTWARE_OPENGL");
#endif
    configureCliGraphicsEnvironment();
    QVERIFY(qgetenv("QT_QPA_PLATFORM").isEmpty());
    QCOMPARE(qgetenv("QTWEBENGINE_CHROMIUM_FLAGS"),
             QByteArray("--no-sandbox --disable-gpu-compositing"));
#ifdef Q_OS_LINUX
    QVERIFY(qgetenv("LIBGL_ALWAYS_SOFTWARE").isEmpty());
    QVERIFY(qgetenv("GALLIUM_DRIVER").isEmpty());
    QVERIFY(qgetenv("QT_XCB_FORCE_SOFTWARE_OPENGL").isEmpty());
    QCOMPARE(qgetenv("FONTCONFIG_FILE"), fallbackFontconfig.toLocal8Bit());
#endif
    configureCliGraphicsEnvironment();
    QCOMPARE(qgetenv("QTWEBENGINE_CHROMIUM_FLAGS"),
             QByteArray("--no-sandbox --disable-gpu-compositing"));

    qunsetenv("DISPLAY");
    qputenv("WAYLAND_DISPLAY", "wayland-0");
    configureCliGraphicsEnvironment();
    QCOMPARE(qgetenv("QT_QPA_PLATFORM"), QByteArray("wayland"));

    qunsetenv("WAYLAND_DISPLAY");
    qputenv("QT_QPA_PLATFORM", "minimal");
#ifdef Q_OS_LINUX
    qputenv("LIBGL_ALWAYS_SOFTWARE", "0");
    qputenv("GALLIUM_DRIVER", "custom");
    qputenv("VK_ICD_FILENAMES", "/custom/vulkan.json");
#endif
    configureCliGraphicsEnvironment();
    QCOMPARE(qgetenv("QT_QPA_PLATFORM"), QByteArray("minimal"));
#ifdef Q_OS_LINUX
    QCOMPARE(qgetenv("LIBGL_ALWAYS_SOFTWARE"), QByteArray("0"));
    QCOMPARE(qgetenv("GALLIUM_DRIVER"), QByteArray("custom"));
    QCOMPARE(qgetenv("VK_ICD_FILENAMES"), QByteArray("/custom/vulkan.json"));

    qunsetenv("VK_ICD_FILENAMES");
    qputenv("VK_DRIVER_FILES", "/custom/driver.json");
    configureCliGraphicsEnvironment();
    QVERIFY(qgetenv("VK_ICD_FILENAMES").isEmpty());
    QCOMPARE(qgetenv("VK_DRIVER_FILES"), QByteArray("/custom/driver.json"));
#endif

    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", "--disable-gpu");
    configureCliGraphicsEnvironment();
    QCOMPARE(qgetenv("QTWEBENGINE_CHROMIUM_FLAGS"), QByteArray("--disable-gpu"));
}

void TestCli::formatTextOutput() {
    Message message;
    message.role = Role::Assistant;
    message.content = QStringLiteral("Answer **bold**");
    message.reasoningSegments = {QStringLiteral("thinking")};
    CliTurnInfo info;
    info.sessionId = QStringLiteral("sid");
    const QByteArray out = formatAssistantMessage(message, CliFormat::Text, info);
    QCOMPARE(out, QByteArray("Answer **bold**\n"));
}

void TestCli::formatMarkdownOutput() {
    Message message;
    message.role = Role::Assistant;
    message.content = QStringLiteral("Answer");
    message.reasoningSegments = {QStringLiteral("think hard")};
    CliTurnInfo info;
    const QByteArray out = formatAssistantMessage(message, CliFormat::Markdown, info);
    // Reasoning is excluded from the CLI output in every format.
    QCOMPARE(out, QByteArray("Answer\n"));
}

void TestCli::formatJsonOutput() {
    Message message;
    message.role = Role::Assistant;
    message.content = QStringLiteral("Answer");
    message.reasoningSegments = {QStringLiteral("think")};
    CliTurnInfo info;
    info.sessionId = QStringLiteral("sid");
    info.backendName = QStringLiteral("backend");
    info.model = QStringLiteral("m");
    const QByteArray out = formatAssistantMessage(message, CliFormat::Json, info);
    const QJsonObject object = QJsonDocument::fromJson(out).object();
    QCOMPARE(object.value(QStringLiteral("content")).toString(), QStringLiteral("Answer"));
    QVERIFY(!object.contains(QStringLiteral("reasoning")));
    QCOMPARE(object.value(QStringLiteral("sessionId")).toString(), QStringLiteral("sid"));
    QCOMPARE(object.value(QStringLiteral("backend")).toString(), QStringLiteral("backend"));
    QCOMPARE(object.value(QStringLiteral("model")).toString(), QStringLiteral("m"));
    QCOMPARE(object.value(QStringLiteral("role")).toString(), QStringLiteral("assistant"));
}

void TestCli::formatSessionListText() {
    QVector<CliSessionEntry> entries;
    CliSessionEntry entry;
    entry.session.id = QStringLiteral("id-1");
    entry.session.title = QStringLiteral("My chat");
    entry.session.model = QStringLiteral("llama3");
    entry.backendName = QStringLiteral("Ollama");
    entry.messageCount = 3;
    entry.session.lastActivityAt = QDateTime(QDate(2024, 5, 6), QTime(7, 8, 9));
    entries.push_back(entry);
    const QString out = QString::fromUtf8(formatSessionList(entries, CliFormat::Text));
    const QStringList columns = out.split(QLatin1Char('\t'));
    QCOMPARE(columns.value(0), QStringLiteral("id-1"));
    QCOMPARE(columns.value(1), QStringLiteral("My chat"));
    QCOMPARE(columns.value(2), QStringLiteral("llama3"));
    QVERIFY(columns.value(3).startsWith(QStringLiteral("2024-05-06")));

    entry.session.deletedAt = QDateTime(QDate(2024, 5, 7), QTime(1, 2, 3));
    entries.first() = entry;
    QVERIFY(QString::fromUtf8(formatSessionList(entries, CliFormat::Text))
                .contains(QStringLiteral("(deleted)")));
}

void TestCli::formatSessionListJson() {
    QVector<CliSessionEntry> entries;
    CliSessionEntry entry;
    entry.session.id = QStringLiteral("id-1");
    entry.session.title = QStringLiteral("My chat");
    entry.session.backendId = QStringLiteral("bid");
    entry.session.model = QStringLiteral("llama3");
    entry.backendName = QStringLiteral("Ollama");
    entry.messageCount = 3;
    entries.push_back(entry);
    const QJsonArray array =
        QJsonDocument::fromJson(formatSessionList(entries, CliFormat::Json)).array();
    QCOMPARE(array.size(), 1);
    const QJsonObject object = array.first().toObject();
    QCOMPARE(object.value(QStringLiteral("id")).toString(), QStringLiteral("id-1"));
    QCOMPARE(object.value(QStringLiteral("title")).toString(), QStringLiteral("My chat"));
    QCOMPARE(object.value(QStringLiteral("backend")).toString(), QStringLiteral("Ollama"));
    QCOMPARE(object.value(QStringLiteral("messageCount")).toInt(), 3);
    QCOMPARE(object.value(QStringLiteral("deleted")).toBool(), false);
}

void TestCli::attachmentsFromTextFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("notes.txt"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("attachment body text");
    file.close();

    CliAttachments attachments;
    QStringList errors;
    QVERIFY(buildCliAttachments({path}, attachments, errors));
    QVERIFY(errors.isEmpty());
    QCOMPARE(attachments.images.size(), 0);
    QCOMPARE(attachments.files.size(), 1);
    QCOMPARE(attachments.files.first().fileName, QStringLiteral("notes.txt"));
    QVERIFY(attachments.files.first().extractedText.contains(QStringLiteral("attachment body")));
}

void TestCli::attachmentsFromImage() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("img.png"));
    QImage image(8, 8, QImage::Format_RGB32);
    image.fill(Qt::red);
    QVERIFY(image.save(path));

    CliAttachments attachments;
    QStringList errors;
    QVERIFY(buildCliAttachments({path}, attachments, errors));
    QCOMPARE(attachments.images.size(), 1);
    QCOMPARE(attachments.files.size(), 0);
    QVERIFY(attachments.images.first().width > 0);
    QVERIFY(!attachments.images.first().data.isEmpty());
}

void TestCli::attachmentsMissingFile() {
    CliAttachments attachments;
    QStringList errors;
    QVERIFY(!buildCliAttachments({QStringLiteral("/does/not/exist.pdf")}, attachments, errors));
    QCOMPARE(errors.size(), 1);
    QVERIFY(errors.first().contains(QStringLiteral("/does/not/exist.pdf")));
}

void TestCli::runnerSendsMessageAndPersists() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    const RunResult result = runRunner(messageOptions(QStringLiteral("Hi there")), dbPath);
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, QStringLiteral("Hello, world\n"));
    QVERIFY(result.err.contains(QStringLiteral("new chat")));
    // No -m given: the CLI default model was used.
    QCOMPARE(result.state.lastModel, QStringLiteral("fake-model"));

    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const QVector<StoredSession> sessions = db.loadSessions();
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.first().title, QStringLiteral("Hi there"));
    QCOMPARE(sessions.first().model, QStringLiteral("fake-model"));
    // Chronological order: user message, then the assistant answer.
    const QVector<StoredMessage> messages = db.messagesForSession(sessions.first().id);
    QCOMPARE(messages.size(), 2);
    QCOMPARE(messages.at(0).role, QStringLiteral("user"));
    QCOMPARE(messages.at(0).content, QStringLiteral("Hi there"));
    QCOMPARE(messages.at(1).role, QStringLiteral("assistant"));
    QCOMPARE(messages.at(1).content, QStringLiteral("Hello, world"));
}

void TestCli::runnerSystemPromptContainsFilePermissions() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));
    const QString writeDirectory = dir.filePath(QStringLiteral("write"));
    {
        QSettings settings(defaultConfigPath(), QSettings::IniFormat);
        settings.setValue(QStringLiteral("systemPrompt/text"),
                          QStringLiteral("Permissions:\n{{file_permissions}}"));
        settings.setValue(QStringLiteral("builtin/readDirectories"), QStringList{dir.path()});
        settings.setValue(QStringLiteral("builtin/readWriteDirectories"),
                          QStringList{writeDirectory});
        settings.sync();
    }

    const RunResult result = runRunner(messageOptions(QStringLiteral("Hi")), dbPath);
    QCOMPARE(result.exitCode, 0);
    QVERIFY(result.state.lastSystemPrompt.contains(QStringLiteral("Permissions:")));
    QVERIFY(result.state.lastSystemPrompt.contains(dir.path()));
    QVERIFY(result.state.lastSystemPrompt.contains(writeDirectory));
    QVERIFY(!result.state.lastSystemPrompt.contains(QStringLiteral("{{file_permissions}}")));
}

void TestCli::runnerInjectsTopicContextWithoutPersistingIt() {
    QTemporaryDir dir;
    QTemporaryDir allowed;
    QVERIFY(dir.isValid());
    QVERIFY(allowed.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));
    {
        QSettings settings(defaultConfigPath(), QSettings::IniFormat);
        settings.setValue(QStringLiteral("systemPrompt/text"), QStringLiteral("Base prompt"));
        settings.setValue(QStringLiteral("builtin/readDirectories"), QStringList{allowed.path()});
        settings.setValue(QStringLiteral("builtin/readWriteDirectories"), QStringList{});
        settings.sync();
    }

    QString sessionId;
    {
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        QVERIFY(db.insertTopic(QStringLiteral("topic-1"), QStringLiteral("Research")));
        QVERIFY(db.setTopicContext(QStringLiteral("topic-1"), QStringLiteral("Topic context")));
        QVERIFY(db.setTopicDirectories(QStringLiteral("topic-1"),
                                       {{allowed.path(), QStringLiteral("Directory hint")}}));
        ImageAttachment image;
        image.data = QByteArrayLiteral("topic-image");
        FileAttachment file;
        file.fileName = QStringLiteral("topic.txt");
        file.extractedText = QStringLiteral("Topic file text");
        QVERIFY(db.setTopicAttachments(QStringLiteral("topic-1"), {image}, {file}));
        ChatSession session(QStringLiteral("Topic chat"), backendId);
        session.setModel(QStringLiteral("fake-model"));
        session.setTopicId(QStringLiteral("topic-1"));
        QVERIFY(db.insertSession(session));
        sessionId = session.id().toString(QUuid::WithoutBraces);
    }

    const RunResult result = runRunner(messageOptions(QStringLiteral("Hi")), dbPath);
    QCOMPARE(result.exitCode, 0);
    QVERIFY(result.state.lastSystemPrompt.contains(QStringLiteral("Base prompt")));
    QVERIFY(result.state.lastSystemPrompt.contains(QStringLiteral("Topic context")));
    QVERIFY(result.state.lastSystemPrompt.contains(QStringLiteral("Directory hint")));
    QVERIFY(result.state.lastSystemPrompt.contains(QStringLiteral("Topic file text")));
    QCOMPARE(result.state.lastSystemImages.size(), 1);
    QCOMPARE(result.state.lastSystemFiles.size(), 1);

    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    QCOMPARE(db.loadSessions().size(), 1);
    QCOMPARE(db.loadSessions().constFirst().topicId, QStringLiteral("topic-1"));
    const auto messages = db.messagesForSession(sessionId);
    QCOMPARE(messages.size(), 2);
    QCOMPARE(messages.at(0).role, QStringLiteral("user"));
    QCOMPARE(messages.at(1).role, QStringLiteral("assistant"));
}

void TestCli::runnerBuiltinToolRoundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    ToolCall first;
    first.id = QStringLiteral("call-first");
    first.name = QStringLiteral("builtin__browser_open");
    ToolCall second = first;
    second.id = QStringLiteral("call-second");
    second.name = QStringLiteral("builtin__browser_list_tabs");

    FakeState state;
    state.toolCalls = {first, second};
    state.toolReply = QStringLiteral("Built-in answer");
    state.chunked = true;
    FakeBuiltinProvider provider;
    QJsonObject function;
    function.insert(QStringLiteral("name"), QStringLiteral("builtin__browser_open"));
    QJsonObject tool;
    tool.insert(QStringLiteral("type"), QStringLiteral("function"));
    tool.insert(QStringLiteral("function"), function);
    provider.tools.append(tool);

    QString outString;
    state.output = &outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    CliRunner runner(messageOptions(QStringLiteral("Use the browser")), dbPath, &out, &err);
    runner.setBuiltinToolProvider(&provider);
    runner.backendFactory = [&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
    };

    QCOMPARE(runner.run(), 0);
    QCOMPARE(outString, QStringLiteral("Built-in answer\n"));
    QVERIFY(!state.outputAfterFirstChunk.isEmpty());
    QVERIFY(state.outputAfterFirstChunk.size() < outString.size());
    QVERIFY(outString.startsWith(state.outputAfterFirstChunk));
    QCOMPARE(state.sendCount, 2);
    QCOMPARE(state.lastHistorySize, 5);
    QCOMPARE(provider.calls.size(), 2);
    QCOMPARE(provider.calls.at(0).id, first.id);
    QCOMPARE(provider.calls.at(1).id, second.id);
    QVERIFY(state.offeredTools == provider.tools);

    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const QVector<StoredMessage> messages = db.messagesForSession(db.loadSessions().first().id);
    QCOMPARE(messages.size(), 4);
    QCOMPARE(messages.at(1).toolCalls.size(), 2);
    QCOMPARE(messages.at(1).toolCalls.at(0).status, ToolCallStatus::Done);
    QCOMPARE(messages.at(1).toolCalls.at(1).status, ToolCallStatus::Done);
    QCOMPARE(messages.at(2).role, QStringLiteral("tool"));
    QCOMPARE(messages.at(3).role, QStringLiteral("tool"));
    const Message firstResult = messageFromStored(messages.at(2));
    const Message secondResult = messageFromStored(messages.at(3));
    QCOMPARE(firstResult.toolCallId, first.id);
    QCOMPARE(firstResult.toolName, first.name);
    QCOMPARE(secondResult.toolCallId, second.id);
    QCOMPARE(secondResult.toolName, second.name);
}

void TestCli::runnerStreamsVisibleToolRoundOutput() {
    for (bool newMessagePerRound : {false, true}) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
        const QString backendId = makeDatabaseWithBackend(dbPath);
        QVERIFY(!backendId.isEmpty());
        setCliDefault(backendId, QStringLiteral("fake-model"));

        ToolCall call;
        call.id = QStringLiteral("call-new-line");
        call.name = QStringLiteral("builtin__browser_list_tabs");
        FakeState state;
        state.newMessagePerRound = newMessagePerRound;
        state.reply = QStringLiteral("First answer");
        state.toolReply = QStringLiteral("Second answer");
        state.toolCalls = {call};
        FakeBuiltinProvider provider;

        QString outString;
        state.output = &outString;
        QString errString;
        QTextStream out(&outString);
        QTextStream err(&errString);
        CliRunner runner(messageOptions(QStringLiteral("Use the browser")), dbPath, &out, &err);
        runner.setBuiltinToolProvider(&provider);
        runner.backendFactory = [&state](const BackendConfig &config) {
            return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
        };

        QCOMPARE(runner.run(), 0);
        QCOMPARE(outString, QStringLiteral("First answer\nSecond answer\n"));
        QCOMPARE(state.outputAtSecondRound, QStringLiteral("First answer\n"));
        QCOMPARE(state.sendCount, 2);
        QCOMPARE(provider.calls.size(), 1);

        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        const QVector<StoredMessage> messages = db.messagesForSession(db.loadSessions().first().id);
        if (newMessagePerRound) {
            QCOMPARE(messages.size(), 4);
            QCOMPARE(messages.at(1).content, QStringLiteral("First answer"));
            QCOMPARE(messages.at(3).content, QStringLiteral("Second answer"));
            QVERIFY(messages.at(1).id != messages.at(3).id);
        } else {
            QCOMPARE(messages.size(), 3);
            QCOMPARE(messages.at(1).content, QStringLiteral("First answerSecond answer"));
        }
    }
}

void TestCli::runnerMarkdownOmitsThinking() {
    for (bool terminal : {false, true}) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
        const QString backendId = makeDatabaseWithBackend(dbPath);
        QVERIFY(!backendId.isEmpty());
        setCliDefault(backendId, QStringLiteral("fake-model"));

        FakeState state;
        state.reasoning = QStringLiteral("Hidden thinking");
        state.suppressReply = true;
        CliOptions options = messageOptions(QStringLiteral("Think"));
        options.format = QStringLiteral("markdown");
        QString outString;
        QString errString;
        QTextStream out(&outString);
        QTextStream err(&errString);
        CliRunner runner(options, dbPath, &out, &err);
        runner.terminalOutput = terminal;
        runner.backendFactory = [&state](const BackendConfig &config) {
            return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
        };

        QCOMPARE(runner.run(), 0);
        QVERIFY2(outString.isEmpty(), qPrintable(outString));
    }
}

void TestCli::runnerMarkdownOmitsUnstreamedToolRounds() {
    for (bool terminal : {false, true}) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
        const QString backendId = makeDatabaseWithBackend(dbPath);
        QVERIFY(!backendId.isEmpty());
        setCliDefault(backendId, QStringLiteral("fake-model"));

        ToolCall call;
        call.id = QStringLiteral("call-markdown");
        call.name = QStringLiteral("builtin__browser_list_tabs");
        FakeState state;
        state.toolRounds = 3;
        state.reasoning = QStringLiteral("Hidden thinking");
        state.contentWithoutTokens = true;
        state.reply = QStringLiteral("Hidden tool call text");
        state.toolReply = QStringLiteral("Visible answer");
        state.toolCalls = {call};
        FakeBuiltinProvider provider;
        CliOptions options = messageOptions(QStringLiteral("Use the browser"));
        options.format = QStringLiteral("markdown");
        QString outString;
        QString errString;
        QTextStream out(&outString);
        QTextStream err(&errString);
        CliRunner runner(options, dbPath, &out, &err);
        runner.setBuiltinToolProvider(&provider);
        runner.terminalOutput = terminal;
        runner.colorOutput = false;
        runner.backendFactory = [&state](const BackendConfig &config) {
            return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
        };

        QCOMPARE(runner.run(), 0);
        QCOMPARE(state.sendCount, 4);
        QCOMPARE(provider.calls.size(), 3);
        QVERIFY(!outString.contains(QStringLiteral("Hidden thinking")));
        QVERIFY(!outString.contains(QStringLiteral("Hidden tool call text")));
        QVERIFY(!outString.contains(QStringLiteral("builtin__browser")));
        const QString expected = terminal ? QString::fromUtf8(renderMarkdownTerminal(
                                                QStringLiteral("Visible answer"), {.color = false}))
                                          : QStringLiteral("Visible answer\n");
        QCOMPARE(outString, expected);
    }
}

void TestCli::runnerJsonFormat() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    const RunResult result = runRunner(jsonMessageOptions(QStringLiteral("Hi")), dbPath);
    QCOMPARE(result.exitCode, 0);

    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const QString sessionId = db.loadSessions().first().id;
    db.close();

    const QJsonObject object = QJsonDocument::fromJson(result.out.toUtf8()).object();
    QCOMPARE(object.value(QStringLiteral("content")).toString(), QStringLiteral("Hello, world"));
    QCOMPARE(object.value(QStringLiteral("sessionId")).toString(), sessionId);
    QCOMPARE(object.value(QStringLiteral("model")).toString(), QStringLiteral("fake-model"));
    QCOMPARE(object.value(QStringLiteral("role")).toString(), QStringLiteral("assistant"));
}

void TestCli::runnerJsonOmitsIntermediateToolRounds() {
    for (bool newMessagePerRound : {false, true}) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
        const QString backendId = makeDatabaseWithBackend(dbPath);
        QVERIFY(!backendId.isEmpty());
        setCliDefault(backendId, QStringLiteral("fake-model"));

        ToolCall call;
        call.id = QStringLiteral("call-json");
        call.name = QStringLiteral("builtin__browser_list_tabs");
        FakeState state;
        state.newMessagePerRound = newMessagePerRound;
        state.reply = QStringLiteral("Hidden tool call text");
        state.toolReply = QStringLiteral("Visible answer");
        state.toolCalls = {call};
        FakeBuiltinProvider provider;
        QString outString;
        QString errString;
        QTextStream out(&outString);
        QTextStream err(&errString);
        CliRunner runner(jsonMessageOptions(QStringLiteral("Use the browser")), dbPath, &out, &err);
        runner.setBuiltinToolProvider(&provider);
        runner.backendFactory = [&state](const BackendConfig &config) {
            return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
        };

        QCOMPARE(runner.run(), 0);
        const QJsonObject object = QJsonDocument::fromJson(outString.toUtf8()).object();
        QCOMPARE(object.value(QStringLiteral("content")).toString(),
                 QStringLiteral("Visible answer"));
        QVERIFY(!outString.contains(QStringLiteral("Hidden tool call text")));
    }
}

void TestCli::runnerOmitsEmptyFinalToolRound() {
    for (bool newMessagePerRound : {false, true}) {
        for (bool terminal : {false, true}) {
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
            const QString backendId = makeDatabaseWithBackend(dbPath);
            QVERIFY(!backendId.isEmpty());
            setCliDefault(backendId, QStringLiteral("fake-model"));

            ToolCall call;
            call.id = QStringLiteral("call-empty");
            call.name = QStringLiteral("builtin__browser_list_tabs");
            FakeState state;
            state.newMessagePerRound = newMessagePerRound;
            state.contentWithoutTokens = true;
            state.reply = QStringLiteral("Hidden tool call text");
            state.suppressReply = true;
            state.toolCalls = {call};
            FakeBuiltinProvider provider;
            CliOptions options = messageOptions(QStringLiteral("Use the browser"));
            options.format = QStringLiteral("markdown");
            QString outString;
            QString errString;
            QTextStream out(&outString);
            QTextStream err(&errString);
            CliRunner runner(options, dbPath, &out, &err);
            runner.setBuiltinToolProvider(&provider);
            runner.terminalOutput = terminal;
            runner.backendFactory = [&state](const BackendConfig &config) {
                return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
            };

            QCOMPARE(runner.run(), 0);
            QVERIFY2(outString.isEmpty(), qPrintable(outString));
        }
    }
}

void TestCli::runnerDoesNotAddNewlineForEmptyToolRounds() {
    for (bool newMessagePerRound : {false, true}) {
        for (bool terminal : {false, true}) {
            QTemporaryDir dir;
            QVERIFY(dir.isValid());
            const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
            const QString backendId = makeDatabaseWithBackend(dbPath);
            QVERIFY(!backendId.isEmpty());
            setCliDefault(backendId, QStringLiteral("fake-model"));

            ToolCall call;
            call.id = QStringLiteral("call-empty-round");
            call.name = QStringLiteral("builtin__browser_list_tabs");
            FakeState state;
            state.newMessagePerRound = newMessagePerRound;
            state.toolRounds = 3;
            state.silentToolRound = 2;
            state.reply = QStringLiteral("Visible tool round");
            state.suppressReply = true;
            state.toolCalls = {call};
            FakeBuiltinProvider provider;
            CliOptions options = messageOptions(QStringLiteral("Use the browser"));
            options.format = QStringLiteral("markdown");
            QString outString;
            QString errString;
            QTextStream out(&outString);
            QTextStream err(&errString);
            CliRunner runner(options, dbPath, &out, &err);
            runner.setBuiltinToolProvider(&provider);
            runner.terminalOutput = terminal;
            runner.colorOutput = false;
            runner.backendFactory = [&state](const BackendConfig &config) {
                return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
            };

            QCOMPARE(runner.run(), 0);
            QCOMPARE(state.sendCount, 4);
            const QString rendered =
                QString::fromUtf8(renderMarkdownTerminal(state.reply, {.color = false}));
            const QString expected =
                terminal ? rendered + rendered
                         : state.reply + QStringLiteral("\n") + state.reply + QStringLiteral("\n");
            QCOMPARE(outString, expected);
        }
    }
}

void TestCli::runnerReasoningExcludedFromOutput() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    // Default format text: only the answer on stdout, thinking nowhere in
    // the CLI output — but still persisted with the chat (shown in the GUI).
    const RunResult result =
        runRunner(messageOptions(QStringLiteral("Hi")), dbPath, QStringLiteral("let me think"));
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, QStringLiteral("Hello, world\n"));
    QVERIFY(!result.err.contains(QStringLiteral("let me think")));
    QVERIFY(!result.out.contains(QStringLiteral("let me think")));
    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const QVector<StoredMessage> messages = db.messagesForSession(db.loadSessions().first().id);
    QCOMPARE(messages.size(), 2);
    QVERIFY(messages.at(1).reasoningSegments.contains(QStringLiteral("let me think")));
}

void TestCli::runnerContinuesLastActiveSession() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    const RunResult first = runRunner(jsonMessageOptions(QStringLiteral("first question")), dbPath);
    QCOMPARE(first.exitCode, 0);
    const QString firstSessionId = QJsonDocument::fromJson(first.out.toUtf8())
                                       .object()
                                       .value(QStringLiteral("sessionId"))
                                       .toString();

    // No -n: the second message continues the last active session.
    const RunResult second =
        runRunner(jsonMessageOptions(QStringLiteral("second question")), dbPath);
    QCOMPARE(second.exitCode, 0);
    const QString secondSessionId = QJsonDocument::fromJson(second.out.toUtf8())
                                        .object()
                                        .value(QStringLiteral("sessionId"))
                                        .toString();
    QCOMPARE(secondSessionId, firstSessionId);
    // The continued chat sends system prompt + user + assistant + new user.
    QCOMPARE(second.state.lastHistorySize, 4);

    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    QCOMPARE(db.loadSessions().size(), 1);
    const QVector<StoredMessage> messages = db.messagesForSession(firstSessionId);
    QCOMPARE(messages.size(), 4);
    QCOMPARE(messages.at(0).content, QStringLiteral("first question"));
    QCOMPARE(messages.at(1).content, QStringLiteral("Hello, world"));
    QCOMPARE(messages.at(2).content, QStringLiteral("second question"));
    QCOMPARE(messages.at(3).content, QStringLiteral("Hello, world"));
}

void TestCli::runnerNewFlagStartsNewSession() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    const RunResult first = runRunner(jsonMessageOptions(QStringLiteral("one")), dbPath);
    QCOMPARE(first.exitCode, 0);
    const QString firstId = QJsonDocument::fromJson(first.out.toUtf8())
                                .object()
                                .value(QStringLiteral("sessionId"))
                                .toString();

    CliOptions options = jsonMessageOptions(QStringLiteral("two"));
    options.newSession = true;
    const RunResult second = runRunner(options, dbPath);
    QCOMPARE(second.exitCode, 0);
    const QString secondId = QJsonDocument::fromJson(second.out.toUtf8())
                                 .object()
                                 .value(QStringLiteral("sessionId"))
                                 .toString();
    QVERIFY(secondId != firstId);

    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    QCOMPARE(db.loadSessions().size(), 2);
    // The new session starts empty (plus system prompt): history size 2.
    QCOMPARE(second.state.lastHistorySize, 2);
}

void TestCli::runnerSessionCommandActivatesSession() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    // Two separate chats via -n.
    CliOptions newA = jsonMessageOptions(QStringLiteral("chat A"));
    newA.newSession = true;
    const RunResult runA = runRunner(newA, dbPath);
    QCOMPARE(runA.exitCode, 0);
    const QString idA = QJsonDocument::fromJson(runA.out.toUtf8())
                            .object()
                            .value(QStringLiteral("sessionId"))
                            .toString();
    CliOptions newB = jsonMessageOptions(QStringLiteral("chat B"));
    newB.newSession = true;
    const RunResult runB = runRunner(newB, dbPath);
    QCOMPARE(runB.exitCode, 0);
    const QString idB = QJsonDocument::fromJson(runB.out.toUtf8())
                            .object()
                            .value(QStringLiteral("sessionId"))
                            .toString();
    QVERIFY(idA != idB);
    // Without activation, the next message would continue B (last active).

    // "okapi session <idA>" activates A again.
    CliOptions activate;
    activate.positional = {QStringLiteral("session"), idA};
    const RunResult activated = runRunner(activate, dbPath);
    QCOMPARE(activated.exitCode, 0);
    QVERIFY(activated.out.contains(idA));

    // The next message continues A, not B.
    const RunResult next = runRunner(jsonMessageOptions(QStringLiteral("back to A")), dbPath);
    QCOMPARE(next.exitCode, 0);
    QCOMPARE(QJsonDocument::fromJson(next.out.toUtf8())
                 .object()
                 .value(QStringLiteral("sessionId"))
                 .toString(),
             idA);

    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    QCOMPARE(db.loadSessions().size(), 2);
    QCOMPARE(db.messagesForSession(idA).size(), 4);
    QCOMPARE(db.messagesForSession(idB).size(), 2);
}

void TestCli::runnerSessionCommandUnknownId() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    QVERIFY(!makeDatabaseWithBackend(dbPath).isEmpty());

    CliOptions options;
    options.positional = {
        QStringLiteral("session"),
        QUuid::createUuid().toString(QUuid::WithoutBraces),
    };
    const RunResult result = runRunner(options, dbPath);
    QCOMPARE(result.exitCode, 1);
    QVERIFY(result.err.contains(QStringLiteral("no chat with session ID")));
}

void TestCli::runnerSessionCommandInvalidId() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    QVERIFY(!makeDatabaseWithBackend(dbPath).isEmpty());

    CliOptions options;
    options.positional = {QStringLiteral("session"), QStringLiteral("not-a-uuid")};
    const RunResult result = runRunner(options, dbPath);
    QCOMPARE(result.exitCode, 1);
    QVERIFY(result.err.contains(QStringLiteral("invalid session ID")));
}

void TestCli::runnerNoModelWithoutCliDefault() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));
    clearCliDefault();

    // No -m and no CLI default configured: an explicit error, no fallback.
    const RunResult result = runRunner(messageOptions(QStringLiteral("hi")), dbPath);
    QCOMPARE(result.exitCode, 1);
    QVERIFY(result.err.contains(QStringLiteral("no CLI default")));
    QVERIFY(result.err.contains(QStringLiteral("-m/--model")));

    setCliDefault(backendId, QStringLiteral("fake-model"));
}

void TestCli::runnerModelOptionOverridesCliDefault() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    CliOptions options = messageOptions(QStringLiteral("hi"));
    options.model = QStringLiteral("other-model");
    const RunResult result = runRunner(options, dbPath);
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.state.lastModel, QStringLiteral("other-model"));
}

void TestCli::runnerBackendFailure() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    QString outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    FakeState state;
    state.failWith = QStringLiteral("boom");
    CliRunner runner(messageOptions(QStringLiteral("hi")), dbPath, &out, &err);
    runner.backendFactory = [&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
    };
    QCOMPARE(runner.run(), 1);
    QVERIFY(errString.contains(QStringLiteral("boom")));

    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const QVector<StoredMessage> messages = db.messagesForSession(db.loadSessions().first().id);
    QCOMPARE(messages.size(), 2);
    QCOMPARE(messages.at(1).role, QStringLiteral("assistant"));
    QCOMPARE(messages.at(1).error, QStringLiteral("boom"));
}

void TestCli::runnerChatsCommand() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());

    {
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        ChatSession first(QStringLiteral("First chat"), backendId);
        db.insertSession(first);
        db.insertMessage(first.id().toString(QUuid::WithoutBraces),
                         QUuid::createUuid().toString(QUuid::WithoutBraces), QStringLiteral("user"),
                         QStringLiteral("q1"), QDateTime::currentDateTime());
        ChatSession second(QStringLiteral("Second chat"), backendId);
        second.setModel(QStringLiteral("llama3"));
        db.insertSession(second);
        db.close();
    }

    CliOptions options;
    options.positional = {QStringLiteral("chats")};
    const RunResult result = runRunner(options, dbPath);
    QCOMPARE(result.exitCode, 0);
    const QStringList lines = result.out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(lines.size(), 2);
    QVERIFY(result.out.contains(QStringLiteral("First chat")));
    QVERIFY(result.out.contains(QStringLiteral("Second chat")));
    QVERIFY(result.out.contains(QStringLiteral("llama3")));
    // Every line starts with the session ID.
    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    for (const auto &stored : db.loadSessions())
        QVERIFY(result.out.contains(stored.id));
}

void TestCli::runnerChatsCommandJson() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());

    {
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        ChatSession session(QStringLiteral("Json chat"), backendId);
        db.insertSession(session);
        db.insertMessage(session.id().toString(QUuid::WithoutBraces),
                         QUuid::createUuid().toString(QUuid::WithoutBraces), QStringLiteral("user"),
                         QStringLiteral("q"), QDateTime::currentDateTime());
        db.close();
    }

    CliOptions options;
    options.positional = {QStringLiteral("chats")};
    options.format = QStringLiteral("json");
    const RunResult result = runRunner(options, dbPath);
    QCOMPARE(result.exitCode, 0);
    const QJsonArray array = QJsonDocument::fromJson(result.out.toUtf8()).array();
    QCOMPARE(array.size(), 1);
    QCOMPARE(array.first().toObject().value(QStringLiteral("title")).toString(),
             QStringLiteral("Json chat"));
    QCOMPARE(array.first().toObject().value(QStringLiteral("messageCount")).toInt(), 1);
}

void TestCli::runnerModelsCommand() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());

    CliOptions options;
    options.positional = {QStringLiteral("models")};
    const RunResult result = runRunner(options, dbPath);
    QCOMPARE(result.exitCode, 0);
    const QStringList lines = result.out.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(lines.size(), 2);
    for (const QString &line : lines) {
        const QStringList columns = line.split(QLatin1Char('\t'));
        // The models output uses the WithoutBraces form of the backend id.
        QCOMPARE(columns.value(0), QUuid(backendId).toString(QUuid::WithoutBraces));
        QCOMPARE(columns.value(1), QStringLiteral("Fake backend"));
    }
    QVERIFY(result.out.contains(QStringLiteral("fake-model")));
    QVERIFY(result.out.contains(QStringLiteral("fake-model-2")));
}

void TestCli::runnerModelsCommandJson() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());

    CliOptions options;
    options.positional = {QStringLiteral("models")};
    options.format = QStringLiteral("json");
    const RunResult result = runRunner(options, dbPath);
    QCOMPARE(result.exitCode, 0);
    const QJsonArray array = QJsonDocument::fromJson(result.out.toUtf8()).array();
    QCOMPARE(array.size(), 1);
    const QJsonObject object = array.first().toObject();
    QCOMPARE(object.value(QStringLiteral("backend")).toString(), QStringLiteral("Fake backend"));
    const QJsonArray models = object.value(QStringLiteral("models")).toArray();
    QCOMPARE(models.size(), 2);
    QVERIFY(models.contains(QJsonValue(QStringLiteral("fake-model"))));
    QVERIFY(models.contains(QJsonValue(QStringLiteral("fake-model-2"))));
}

void TestCli::runnerAttachesFileToMessage() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));
    const QString filePath = dir.filePath(QStringLiteral("doc.txt"));
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("the attached document text");
    file.close();

    CliOptions options = messageOptions(QStringLiteral("summarize"));
    options.attachments = {filePath};
    const RunResult result = runRunner(options, dbPath);
    QCOMPARE(result.exitCode, 0);

    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const QVector<StoredMessage> messages = db.messagesForSession(db.loadSessions().first().id);
    QCOMPARE(messages.size(), 2);
    const StoredMessage &user = messages.at(0);
    QCOMPARE(user.role, QStringLiteral("user"));
    QCOMPARE(user.files.size(), 1);
    QCOMPARE(user.files.first().fileName, QStringLiteral("doc.txt"));
    QVERIFY(user.files.first().extractedText.contains(QStringLiteral("attached document")));
}

void TestCli::renderTerminalMarkdownPlain() {
    const QString markdown = QStringLiteral("# Title\n"
                                            "\n"
                                            "Some **bold** and *italic* and `code` and ~~gone~~.\n"
                                            "\n"
                                            "- first\n"
                                            "- second\n"
                                            "1. one\n"
                                            "2. two\n"
                                            "\n"
                                            "> quoted line\n"
                                            "\n"
                                            "| A | B |\n"
                                            "| --- | --- |\n"
                                            "| 1 | 22 |\n"
                                            "\n"
                                            "---\n"
                                            "\n"
                                            "[a link](https://example.com)\n"
                                            "\n"
                                            "```python\n"
                                            "print('hi')\n"
                                            "```\n");
    const QString text = QString::fromUtf8(renderMarkdownTerminal(markdown, {.color = false}));
    // Structure is kept, but no ANSI escape codes are emitted.
    QVERIFY(!text.contains(QLatin1Char('\x1b')));
    QVERIFY(text.contains(QStringLiteral("Title")));
    QVERIFY(!text.contains(QStringLiteral("**")));
    QVERIFY(text.contains(QStringLiteral("bold")));
    QVERIFY(text.contains(QStringLiteral("italic")));
    QVERIFY(text.contains(QStringLiteral("code")));
    QVERIFY(!text.contains(QLatin1Char('`')));
    QVERIFY(text.contains(QStringLiteral("gone")));
    QVERIFY(!text.contains(QStringLiteral("~~")));
    QVERIFY(text.contains(QStringLiteral("\u2022 first")));
    QVERIFY(text.contains(QStringLiteral("\u2022 second")));
    QVERIFY(text.contains(QStringLiteral("1. one")));
    QVERIFY(text.contains(QStringLiteral("2. two")));
    QVERIFY(text.contains(QStringLiteral("\u2502 quoted line")));
    // Table columns are padded to the widest cell, no pipe characters remain.
    QVERIFY(text.contains(QStringLiteral("A  B")));
    QVERIFY(text.contains(QStringLiteral("1  22")));
    QVERIFY(text.contains(QChar(0x2500)));
    QVERIFY(!text.contains(QLatin1Char('|')));
    QVERIFY(text.contains(QStringLiteral("a link (https://example.com)")));
    QVERIFY(text.contains(QStringLiteral("print('hi')")));
    QVERIFY(!text.contains(QStringLiteral("```")));
}

void TestCli::renderTerminalMarkdownColor() {
    const QString markdown = QStringLiteral("# Hi\n\n**bold** `x` [t](https://e.com)\n");
    const QString text = QString::fromUtf8(renderMarkdownTerminal(markdown, {.color = true}));
    QVERIFY(text.contains(QStringLiteral("\x1b[1;4;96m"))); // h1: bold + underline + bright cyan
    QVERIFY(text.contains(QStringLiteral("\x1b[1m")));      // bold
    QVERIFY(text.contains(QStringLiteral("\x1b[36m")));     // inline code cyan
    QVERIFY(text.contains(QStringLiteral("\x1b[4m")));      // link underline
    QVERIFY(text.contains(QStringLiteral("\x1b[2m")));      // link URL dim
    QVERIFY(text.contains(QStringLiteral("\x1b[0m")));      // reset
    QVERIFY(text.contains(QStringLiteral("Hi")));
    QVERIFY(text.contains(QStringLiteral("bold")));
    QVERIFY(!text.contains(QStringLiteral("**")));
}

void TestCli::renderTerminalMarkdownBlocks() {
    const QString markdown = QStringLiteral("intro\n"
                                            "\n"
                                            "> line one\n"
                                            "> line two\n"
                                            "\n"
                                            "```cpp\n"
                                            "int x = 1;\n"
                                            "```\n"
                                            "\n"
                                            "~~gone~~\n"
                                            "\n"
                                            "---\n");
    const QString colored = QString::fromUtf8(renderMarkdownTerminal(markdown, {.color = true}));
    QVERIFY(colored.contains(QStringLiteral("\x1b[90m"))); // fenced code gray
    QVERIFY(colored.contains(QStringLiteral("int x = 1;")));
    QVERIFY(!colored.contains(QStringLiteral("```")));
    QVERIFY(colored.contains(QStringLiteral("\x1b[34m"))); // blockquote bar blue
    QVERIFY(colored.contains(QChar(0x2502)));
    QVERIFY(colored.contains(QStringLiteral("line one")));
    QVERIFY(colored.contains(QStringLiteral("line two")));
    QVERIFY(colored.contains(QStringLiteral("\x1b[9m"))); // strikethrough
    QVERIFY(colored.contains(QStringLiteral("gone")));
    QVERIFY(colored.contains(QChar(0x2500))); // horizontal rule
    const QString plain = QString::fromUtf8(renderMarkdownTerminal(markdown, {.color = false}));
    QVERIFY(!plain.contains(QLatin1Char('\x1b')));
    QVERIFY(plain.contains(QStringLiteral("\u2502 line one")));
    QVERIFY(plain.contains(QStringLiteral("int x = 1;")));
}

void TestCli::runnerMarkdownTerminalOutput() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    QString outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    FakeState state;
    state.reply = QStringLiteral("# Answer\n\nSome **bold** reply\n");
    CliOptions options = messageOptions(QStringLiteral("hi"));
    options.format = QStringLiteral("markdown");
    CliRunner runner(options, dbPath, &out, &err);
    runner.terminalOutput = true;
    runner.colorOutput = true;
    runner.backendFactory = [&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
    };
    QCOMPARE(runner.run(), 0);
    // Rendered with ANSI codes, markdown markers gone.
    QVERIFY(outString.contains(QStringLiteral("\x1b[")));
    QVERIFY(outString.contains(QStringLiteral("Answer")));
    QVERIFY(outString.contains(QStringLiteral("bold")));
    QVERIFY(!outString.contains(QStringLiteral("**")));
    QVERIFY(!outString.contains(QStringLiteral("# Answer")));
}

// The short form "MD" selects the markdown format for the output as well.
void TestCli::runnerMarkdownAlias() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    QString outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    FakeState state;
    state.reply = QStringLiteral("# Answer\n\nSome **bold** reply\n");
    CliOptions options = messageOptions(QStringLiteral("hi"));
    options.format = QStringLiteral("MD");
    CliRunner runner(options, dbPath, &out, &err);
    runner.terminalOutput = true;
    runner.colorOutput = true;
    runner.backendFactory = [&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
    };
    QCOMPARE(runner.run(), 0);
    // Rendered like `markdown`: ANSI codes instead of the raw source.
    QVERIFY(outString.contains(QStringLiteral("\x1b[")));
    QVERIFY(outString.contains(QStringLiteral("Answer")));
    QVERIFY(!outString.contains(QStringLiteral("**")));
}

void TestCli::runnerMarkdownTerminalSkipsReasoning() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    CliOptions options = messageOptions(QStringLiteral("hi"));
    options.format = QStringLiteral("markdown");
    const RunResult result = runRunner(options, dbPath, QStringLiteral("let me think"), true);
    QCOMPARE(result.exitCode, 0);
    // Terminal markdown: only the rendered answer, no Thinking blockquote.
    QVERIFY(result.out.contains(QStringLiteral("Hello, world")));
    QVERIFY(!result.out.contains(QStringLiteral("Thinking")));
    QVERIFY(!result.out.contains(QStringLiteral("let me think")));
    QVERIFY(!result.out.contains(QChar(0x2502)));
    QVERIFY(!result.out.contains(QStringLiteral("<details>")));
    // But the reasoning is still persisted with the chat.
    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const QVector<StoredMessage> messages = db.messagesForSession(db.loadSessions().first().id);
    QVERIFY(messages.at(1).reasoningSegments.contains(QStringLiteral("let me think")));
}

void TestCli::runnerMarkdownPipedStaysRaw() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    // Without a terminal the markdown source is streamed raw (pipe-friendly),
    // and reasoning is excluded there too.
    CliOptions options = messageOptions(QStringLiteral("hi"));
    options.format = QStringLiteral("markdown");
    const RunResult result = runRunner(options, dbPath, QStringLiteral("thinking hard"));
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, QStringLiteral("Hello, world\n"));
    QVERIFY(!result.out.contains(QStringLiteral("<details>")));
    QVERIFY(!result.out.contains(QStringLiteral("thinking hard")));
    QVERIFY(!result.out.contains(QLatin1Char('\x1b')));
}

void TestCli::runnerTextFormatStaysPlainOnTerminal() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    // Only the markdown format is rendered; text output stays plain even on
    // a terminal.
    const RunResult result = runRunner(messageOptions(QStringLiteral("hi")), dbPath, {}, true);
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(result.out, QStringLiteral("Hello, world\n"));
}

void TestCli::runnerChatsMarkdownTerminal() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());

    {
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        ChatSession session(QStringLiteral("Chatty"), backendId);
        db.insertSession(session);
        db.close();
    }

    CliOptions options;
    options.positional = {QStringLiteral("chats")};
    options.format = QStringLiteral("markdown");
    const RunResult result = runRunner(options, dbPath, {}, true);
    QCOMPARE(result.exitCode, 0);
    // The markdown table is rendered as aligned columns, not raw pipes.
    QVERIFY(result.out.contains(QStringLiteral("\x1b[")));
    QVERIFY(result.out.contains(QStringLiteral("Session ID")));
    QVERIFY(result.out.contains(QStringLiteral("Chatty")));
    QVERIFY(!result.out.contains(QStringLiteral("| --- |")));
    QVERIFY(!result.out.contains(QLatin1Char('|')));
}

void TestCli::runnerMarkdownTerminalStreamsChunks() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    // The reply arrives in two chunks that split a "**bold**" construct; the
    // streamed rendering must still come out correct.
    QString outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    FakeState state;
    state.reply = QStringLiteral("# Answer\n\nSome **bold** and `code` reply\n");
    state.chunked = true;
    state.output = &outString;
    FakeBuiltinProvider provider;
    CliOptions options = messageOptions(QStringLiteral("hi"));
    options.format = QStringLiteral("markdown");
    CliRunner runner(options, dbPath, &out, &err);
    runner.setBuiltinToolProvider(&provider);
    runner.terminalOutput = true;
    runner.colorOutput = true;
    runner.backendFactory = [&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
    };
    QCOMPARE(runner.run(), 0);
    QVERIFY(state.outputAfterFirstChunk.contains(QStringLiteral("Answer")));
    QVERIFY(!state.outputAfterFirstChunk.contains(QStringLiteral("bold")));
    QVERIFY(outString.contains(QStringLiteral("\x1b[")));
    QVERIFY(outString.contains(QStringLiteral("Answer")));
    QVERIFY(outString.contains(QStringLiteral("bold")));
    QVERIFY(outString.contains(QStringLiteral("code")));
    QVERIFY(!outString.contains(QStringLiteral("**")));
    QVERIFY(!outString.contains(QLatin1Char('`')));
}

void TestCli::terminalStreamHoldsIncompleteLines() {
    QString out;
    TerminalMarkdownStream stream(true);
    stream.feed(QStringLiteral("# Title\nfirst line\nsecond"), out);
    // The heading is complete and rendered; the last complete line is held
    // back for lookahead, the partial line even more so.
    QVERIFY(out.contains(QStringLiteral("\x1b[1;4;96m")));
    QVERIFY(out.contains(QStringLiteral("Title")));
    QVERIFY(!out.contains(QStringLiteral("first line")));
    QVERIFY(!out.contains(QStringLiteral("second")));
    stream.feed(QStringLiteral(" line\n"), out);
    QVERIFY(out.contains(QStringLiteral("first line")));
    QVERIFY(!out.contains(QStringLiteral("second")));
    stream.finish(out);
    QVERIFY(out.contains(QStringLiteral("second line")));
    QVERIFY(out.endsWith(QStringLiteral("\n")));
}

void TestCli::terminalStreamDoesNotSplitMarkup() {
    QString out;
    TerminalMarkdownStream stream(false);
    stream.feed(QStringLiteral("a **bo"), out);
    QVERIFY(out.isEmpty());
    stream.feed(QStringLiteral("ld** c\n"), out);
    stream.finish(out);
    QVERIFY(out.contains(QStringLiteral("a bold c")));
    QVERIFY(!out.contains(QStringLiteral("**")));
    QVERIFY(!out.contains(QLatin1Char('\x1b')));
}

void TestCli::terminalStreamTable() {
    QString out;
    TerminalMarkdownStream stream(false);
    // The table rows arrive across feeds; it is rendered once complete.
    stream.feed(QStringLiteral("| A | B |\n| --- | --- |\n"), out);
    stream.feed(QStringLiteral("| 1 | 22 |\n"), out);
    stream.finish(out);
    QVERIFY(out.contains(QStringLiteral("A  B")));
    QVERIFY(out.contains(QStringLiteral("1  22")));
    QVERIFY(out.contains(QChar(0x2500)));
    QVERIFY(!out.contains(QLatin1Char('|')));
}

void TestCli::helpListsCommandsBelowMessage() {
    const QString help = cliHelpText();
    QVERIFY(help.contains(QStringLiteral("Usage:")));
    QVERIFY(help.contains(QStringLiteral("[message|command]")));
    // In the Arguments section the commands are listed below "message", each
    // with its own description.
    const QString arguments = help.section(QStringLiteral("Arguments:"), 1);
    const qsizetype messagePos = arguments.indexOf(QStringLiteral("\n  message "));
    const qsizetype chatsPos = arguments.indexOf(QStringLiteral("\n  chats "));
    const qsizetype modelsPos = arguments.indexOf(QStringLiteral("\n  models "));
    const qsizetype sessionPos = arguments.indexOf(QStringLiteral("\n  session <session-id>"));
    QVERIFY(messagePos >= 0);
    QVERIFY(messagePos < chatsPos);
    QVERIFY(chatsPos < modelsPos);
    QVERIFY(modelsPos < sessionPos);
    QVERIFY(arguments.contains(QStringLiteral("List all chats with their session IDs.")));
    QVERIFY(
        arguments.contains(QStringLiteral("List all available models of all enabled backends.")));
    QVERIFY(arguments.contains(QStringLiteral("Activate the chat with this session ID")));
}

void TestCli::runnerModelNotFoundListsAvailableModels() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    QString outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    FakeState state;
    state.failWith = QStringLiteral("{\"error\":\"model 'gemma-4-31b-it' not found\"}");
    state.failStatus = 404;
    CliRunner runner(messageOptions(QStringLiteral("hi")), dbPath, &out, &err);
    runner.backendFactory = [&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
    };
    QCOMPARE(runner.run(), 1);
    // The raw JSON body is unwrapped to a readable error...
    QVERIFY(errString.contains(QStringLiteral("model 'gemma-4-31b-it' not found")));
    QVERIFY(!errString.contains(QLatin1Char('{')));
    // ...and the backend's available models are listed.
    QVERIFY(errString.contains(QStringLiteral("available models")));
    QVERIFY(errString.contains(QStringLiteral("Fake backend")));
    QVERIFY(errString.contains(QStringLiteral("fake-model")));
    QVERIFY(errString.contains(QStringLiteral("fake-model-2")));
    QVERIFY(errString.contains(QStringLiteral("okapi models")));
    // The persisted error is the readable one, not the raw JSON.
    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const QVector<StoredMessage> messages = db.messagesForSession(db.loadSessions().first().id);
    QCOMPARE(messages.size(), 2);
    QCOMPARE(messages.at(1).error, QStringLiteral("model 'gemma-4-31b-it' not found"));
}

void TestCli::runnerNestedJsonErrorIsUnwrapped() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendId = makeDatabaseWithBackend(dbPath);
    QVERIFY(!backendId.isEmpty());
    setCliDefault(backendId, QStringLiteral("fake-model"));

    // OpenAI-compatible shape: {"error":{"message":"..."}}
    QString outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    FakeState state;
    state.failWith =
        QStringLiteral("{\"error\":{\"message\":\"model 'x' does not exist\",\"type\":\"404\"}}");
    state.failStatus = 404;
    CliRunner runner(messageOptions(QStringLiteral("hi")), dbPath, &out, &err);
    runner.backendFactory = [&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
    };
    QCOMPARE(runner.run(), 1);
    QVERIFY(errString.contains(QStringLiteral("model 'x' does not exist")));
    QVERIFY(!errString.contains(QLatin1Char('{')));
}

void TestCli::runnerModelOptionPicksBackendThatHasTheModel() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendA = makeDatabaseWithBackend(dbPath);
    const QString backendB = addBackend(dbPath, QStringLiteral("Second backend"));
    QVERIFY(!backendA.isEmpty());
    QVERIFY(!backendB.isEmpty());
    clearCliDefault();

    // "special-model" exists only on the second backend; -m must pick it.
    QString outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    FakeState state;
    state.modelsByBackend.insert(backendA, QStringList{QStringLiteral("fake-model")});
    state.modelsByBackend.insert(backendB, QStringList{QStringLiteral("special-model")});
    CliOptions options = messageOptions(QStringLiteral("hi"));
    options.model = QStringLiteral("special-model");
    CliRunner runner(options, dbPath, &out, &err);
    runner.backendFactory = [&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
    };
    QCOMPARE(runner.run(), 0);
    QCOMPARE(outString, QStringLiteral("Hello, world\n"));
    QCOMPARE(state.lastModel, QStringLiteral("special-model"));
    // The session was stored with the backend that actually has the model.
    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const QVector<StoredSession> sessions = db.loadSessions();
    QCOMPARE(sessions.size(), 1);
    QCOMPARE(sessions.first().backendId, backendB);
    QCOMPARE(sessions.first().model, QStringLiteral("special-model"));
}

void TestCli::runnerUnknownModelFailsWithBackendList() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString dbPath = dir.filePath(QStringLiteral("okapi.sqlite"));
    const QString backendA = makeDatabaseWithBackend(dbPath);
    const QString backendB = addBackend(dbPath, QStringLiteral("Second backend"));
    QVERIFY(!backendA.isEmpty());
    QVERIFY(!backendB.isEmpty());
    clearCliDefault();

    QString outString;
    QString errString;
    QTextStream out(&outString);
    QTextStream err(&errString);
    FakeState state;
    state.modelsByBackend.insert(backendA, QStringList{QStringLiteral("fake-model")});
    state.modelsByBackend.insert(backendB, QStringList{QStringLiteral("special-model")});
    CliOptions options = messageOptions(QStringLiteral("hi"));
    options.model = QStringLiteral("no-such-model");
    CliRunner runner(options, dbPath, &out, &err);
    runner.backendFactory = [&state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new FakeBackend(config, &state));
    };
    QCOMPARE(runner.run(), 1);
    QVERIFY(errString.contains(QStringLiteral("no-such-model")));
    QVERIFY(errString.contains(QStringLiteral("not available on any enabled backend")));
    // Each backend's models are listed, plus the hint at "okapi models".
    QVERIFY(errString.contains(QStringLiteral("Fake backend")));
    QVERIFY(errString.contains(QStringLiteral("fake-model")));
    QVERIFY(errString.contains(QStringLiteral("Second backend")));
    QVERIFY(errString.contains(QStringLiteral("special-model")));
    QVERIFY(errString.contains(QStringLiteral("okapi models")));
    // Nothing was persisted: the turn never started.
    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    QVERIFY(db.loadSessions().isEmpty());
}

QTEST_GUILESS_MAIN(TestCli)
#include "tst_cli.moc"
