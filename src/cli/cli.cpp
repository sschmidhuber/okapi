#include "cli/cli.h"

#include "backends/backendfactory.h"
#include "backends/ibackend.h"
#include "cli/terminalmarkdown.h"
#include "core/apppaths.h"
#include "core/backendregistry.h"
#include "core/builtinprovider.h"
#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "core/modeldefaults.h"
#include "core/systemprompt.h"
#include "core/textextractor.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUuid>
#include <QtEnvironmentVariables>

#include <algorithm>
#include <cstdio>
#include <vector>

#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

namespace okapi {

namespace {

constexpr int kMaxAttachments = 50;
// Upper bound for the "models" command to wait for all backends' listModels().
constexpr int kModelsCommandTimeoutMs = 20000;
// Upper bound for the extra listModels() call after a "model not found" error.
constexpr int kModelListTimeoutMs = 10000;

// Backends often report errors as a JSON body like {"error":"..."} (Ollama)
// or {"error":{"message":"..."}} (OpenAI-compatible); unwrap that to a
// readable message. Anything that is not such JSON is returned unchanged.
QString readableBackendError(const QString &error) {
    const QString trimmed = error.trimmed();
    if (!trimmed.startsWith(QLatin1Char('{')))
        return error;
    const QJsonValue errorValue =
        QJsonDocument::fromJson(trimmed.toUtf8()).object().value(QStringLiteral("error"));
    QString inner;
    if (errorValue.isString())
        inner = errorValue.toString();
    else if (errorValue.isObject())
        inner = errorValue.toObject().value(QStringLiteral("message")).toString();
    return inner.isEmpty() ? error : inner;
}

// True when the failure looks like "the requested model does not exist on
// this backend" (Ollama answers 404, or an error mentioning model+not found).
bool isModelNotFoundError(const QString &error, int httpStatus) {
    if (httpStatus == 404)
        return true;
    const QString lower = error.toLower();
    return lower.contains(QStringLiteral("model")) && lower.contains(QStringLiteral("not found"));
}

bool stdoutIsTerminal() {
#ifdef Q_OS_WIN
    return _isatty(_fileno(stdout)) != 0;
#else
    return isatty(fileno(stdout)) != 0;
#endif
}

void setupCliParser(QCommandLineParser &parser) {
    parser.setApplicationDescription(
        QStringLiteral("Command line interface to the okapi chat client.\n"
                       "Without arguments the graphical interface starts.\n"
                       "A user message continues the last active chat unless -n is given."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOption({{QStringLiteral("m"), QStringLiteral("model")},
                      QObject::tr("Model to use (default: the CLI default model from "
                                  "Settings - Models - Defaults)."),
                      QStringLiteral("model")});
    parser.addOption({{QStringLiteral("n"), QStringLiteral("new")},
                      QObject::tr("Start a new chat instead of continuing the last active one.")});
    parser.addOption({{QStringLiteral("f"), QStringLiteral("format")},
                      QObject::tr("Output format: text, markdown (md), json (default: text)."),
                      QStringLiteral("format")});
    parser.addOption({{QStringLiteral("a"), QStringLiteral("attachment")},
                      QObject::tr("Attach a file (image, PDF, office document, text, ...); "
                                  "may be given multiple times."),
                      QStringLiteral("path")});
    parser.addPositionalArgument(
        QStringLiteral("message"),
        QObject::tr("User message to send; continues the last active chat unless -n is given."),
        QStringLiteral("[message|command]"));
    // The commands are listed as their own arguments below "message".
    parser.addPositionalArgument(QStringLiteral("chats"),
                                 QObject::tr("List all chats with their session IDs."));
    parser.addPositionalArgument(QStringLiteral("models"),
                                 QObject::tr("List all available models of all enabled backends."));
    parser.addPositionalArgument(
        QStringLiteral("session <session-id>"),
        QObject::tr("Activate the chat with this session ID, so the next message continues it "
                    "(run \"chats\" to list all chats)."));
}

void saveLastModelForBackend(const QString &backendId, const QString &model) {
    if (backendId.isEmpty() || model.isEmpty())
        return;
    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    settings.setValue(QStringLiteral("models/last/%1").arg(backendId), model);
}

// okapi.conf key remembering which chat the CLI activated last
// ("okapi session <id>"); wins ties when picking the last active session,
// because activation also bumps the session's last-activity timestamp.
constexpr auto kActiveSessionKey = "cli/lastActiveSession";

QString activeSessionId(const QSettings &settings) {
    return settings.value(QString::fromLatin1(kActiveSessionKey)).toString();
}

void setActiveSessionId(const QString &sessionId) {
    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    settings.setValue(QString::fromLatin1(kActiveSessionKey), sessionId);
}

// Picks the last active (non-deleted) session: the one with the newest
// last-activity timestamp. The session activated via "okapi session <id>"
// wins ties (activation bumps its timestamp to now); a chat used later
// (e.g. in the GUI) takes over when it is strictly newer.
const StoredSession *pickLastActiveSession(const QVector<StoredSession> &storedSessions,
                                           const QString &activeId) {
    QDateTime maxActivity;
    const StoredSession *chosen = nullptr;
    for (const auto &stored : storedSessions) {
        if (stored.deletedAt.isValid())
            continue;
        if (!maxActivity.isValid() || stored.lastActivityAt > maxActivity)
            maxActivity = stored.lastActivityAt;
        if (!chosen || stored.lastActivityAt > chosen->lastActivityAt)
            chosen = &stored;
    }
    if (activeId.isEmpty() || !maxActivity.isValid())
        return chosen;
    for (const auto &stored : storedSessions) {
        if (stored.deletedAt.isValid() || stored.id != activeId)
            continue;
        if (stored.lastActivityAt >= maxActivity)
            chosen = &stored;
        break;
    }
    return chosen;
}

// Rebuilds a live session object from its stored row (metadata only).
std::unique_ptr<ChatSession> sessionFromStored(const StoredSession &stored) {
    auto session = std::make_unique<ChatSession>(QUuid(stored.id), stored.title, stored.backendId);
    session->setModel(stored.model);
    session->setCreatedAt(stored.createdAt);
    session->setLastActivityAt(stored.lastActivityAt);
    session->setDraft(stored.draft);
    session->setPinned(stored.pinned);
    session->setDeletedAt(stored.deletedAt);
    session->setTopicId(stored.topicId);
    session->setTitleUserSet(stored.titleUserSet);
    return session;
}

QString markdownEscape(QString text) {
    return text.replace(QLatin1Char('|'), QStringLiteral("\\|"))
        .replace(QLatin1Char('\n'), QStringLiteral(" "));
}

#ifdef Q_OS_LINUX
void configureCliFontconfig() {
    const QString configured = QString::fromLocal8Bit(qgetenv("FONTCONFIG_FILE"));
    if (!configured.isEmpty()) {
        if (QFileInfo::exists(configured))
            return;
    } else if (QFileInfo::exists(QStringLiteral("/etc/fonts/fonts.conf"))) {
        return;
    }

    const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheDir.isEmpty() || !QDir().mkpath(cacheDir))
        return;
    const QString fileName = cacheDir + QStringLiteral("/fonts.conf");
    QSaveFile file(fileName);
    if (!file.open(QIODevice::WriteOnly))
        return;
    const QString document = QStringLiteral(R"XML(<?xml version="1.0"?>
<!DOCTYPE fontconfig SYSTEM "urn:fontconfig:fonts.dtd">
<fontconfig>
  <dir>/usr/share/fonts</dir>
  <dir>/usr/local/share/fonts</dir>
  <dir prefix="xdg">fonts</dir>
  <include ignore_missing="yes">/etc/fonts/conf.d</include>
  <cachedir>%1</cachedir>
</fontconfig>
)XML")
                                 .arg(cacheDir.toHtmlEscaped());
    const QByteArray xml = document.toUtf8();
    if (file.write(xml) != xml.size()) {
        file.cancelWriting();
        return;
    }
    if (!file.commit())
        return;
    qputenv("FONTCONFIG_FILE", fileName.toLocal8Bit());
}

QString findLavapipeIcd() {
    QStringList directories;
    const QStringList dataLocations =
        QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);
    for (const QString &location : dataLocations)
        directories.append(location + QStringLiteral("/vulkan/icd.d"));
    directories.append(QStringLiteral("/etc/vulkan/icd.d"));

    for (const QString &directory : directories) {
        const QDir dir(directory);
        const QStringList matches = dir.entryList({QStringLiteral("lvp_icd*.json")},
                                                  QDir::Files | QDir::Readable, QDir::Name);
        if (!matches.isEmpty())
            return dir.absoluteFilePath(matches.first());
    }
    return {};
}

void configureCliVulkan() {
    if (!qEnvironmentVariableIsEmpty("VK_ICD_FILENAMES") ||
        !qEnvironmentVariableIsEmpty("VK_DRIVER_FILES"))
        return;
    const QString icd = findLavapipeIcd();
    if (!icd.isEmpty())
        qputenv("VK_ICD_FILENAMES", icd.toLocal8Bit());
}
#endif

} // namespace

QString cliHelpText() {
    QCommandLineParser parser;
    setupCliParser(parser);
    return parser.helpText();
}

bool parseCliFormat(const QString &name, CliFormat &format) {
    const QString lower = name.trimmed().toLower();
    if (lower == QLatin1String("text"))
        format = CliFormat::Text;
    else if (lower == QLatin1String("markdown") || lower == QLatin1String("md"))
        format = CliFormat::Markdown;
    else if (lower == QLatin1String("json"))
        format = CliFormat::Json;
    else
        return false;
    return true;
}

bool isChatsCommand(const QStringList &positional) {
    return positional.size() == 1 && positional.first() == QLatin1String("chats");
}

bool isModelsCommand(const QStringList &positional) {
    return positional.size() == 1 && positional.first() == QLatin1String("models");
}

bool isSessionCommand(const QStringList &positional) {
    return positional.size() == 2 && positional.first() == QLatin1String("session");
}

bool parseCliArguments(const QStringList &arguments, CliOptions &options, QString &error) {
    QCommandLineParser parser;
    setupCliParser(parser);
    // parse() expects the application name as the first element (like
    // QCoreApplication::arguments()) and skips it; prepend a placeholder.
    QStringList args;
    args.reserve(arguments.size() + 1);
    args << QStringLiteral("okapi") << arguments;
    if (!parser.parse(args)) {
        error = parser.errorText();
        return false;
    }
    options.helpRequested = parser.isSet(QStringLiteral("help"));
    options.versionRequested = parser.isSet(QStringLiteral("version"));
    options.model = parser.value(QStringLiteral("model"));
    options.newSession = parser.isSet(QStringLiteral("new"));
    options.format = parser.value(QStringLiteral("format"));
    if (options.format.isEmpty())
        options.format = QStringLiteral("text");
    CliFormat format = CliFormat::Text;
    if (!parseCliFormat(options.format, format)) {
        error = QObject::tr("invalid format \"%1\" (expected text, markdown, md or json)")
                    .arg(options.format);
        return false;
    }
    options.attachments = parser.values(QStringLiteral("attachment"));
    options.positional = parser.positionalArguments();
    if (!options.positional.isEmpty() && options.positional.first() == QLatin1String("chats") &&
        options.positional.size() > 1) {
        error = QObject::tr("the \"chats\" command takes no arguments");
        return false;
    }
    if (!options.positional.isEmpty() && options.positional.first() == QLatin1String("models") &&
        options.positional.size() > 1) {
        error = QObject::tr("the \"models\" command takes no arguments");
        return false;
    }
    if (!options.positional.isEmpty() && options.positional.first() == QLatin1String("session") &&
        options.positional.size() != 2) {
        error = QObject::tr("the \"session\" command takes exactly one session ID "
                            "(run \"okapi chats\" to list all chats)");
        return false;
    }
    return true;
}

bool cliNeedsGuiApplication(const CliOptions &options, const BuiltinSettings &settings) {
    if (options.helpRequested || options.versionRequested || options.positional.isEmpty() ||
        isChatsCommand(options.positional) || isModelsCommand(options.positional) ||
        isSessionCommand(options.positional))
        return false;
    if (settings.readFilesEnabled() || settings.openFilesEnabled() ||
        settings.writeFilesEnabled() || settings.deleteFilesEnabled())
        return true;
    if (!settings.assistantEnabled())
        return false;
    return settings.openUrlsEnabled() || settings.clickingEnabled() || settings.formsEnabled() ||
           settings.downloadsEnabled() || settings.tabManagementEnabled();
}

void configureCliGraphicsEnvironment() {
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM") && qEnvironmentVariableIsEmpty("DISPLAY")) {
        if (qEnvironmentVariableIsEmpty("WAYLAND_DISPLAY"))
            qputenv("QT_QPA_PLATFORM", "offscreen");
        else
            qputenv("QT_QPA_PLATFORM", "wayland");
    }
    const bool offscreen = qgetenv("QT_QPA_PLATFORM") == "offscreen";

#ifdef Q_OS_LINUX
    if (offscreen) {
        if (qEnvironmentVariableIsEmpty("LIBGL_ALWAYS_SOFTWARE"))
            qputenv("LIBGL_ALWAYS_SOFTWARE", "1");
        if (qEnvironmentVariableIsEmpty("GALLIUM_DRIVER"))
            qputenv("GALLIUM_DRIVER", "llvmpipe");
        if (qEnvironmentVariableIsEmpty("QT_XCB_FORCE_SOFTWARE_OPENGL"))
            qputenv("QT_XCB_FORCE_SOFTWARE_OPENGL", "1");
    }
    configureCliVulkan();
#endif

    QByteArray flags = qgetenv("QTWEBENGINE_CHROMIUM_FLAGS");
    const QList<QByteArray> flagList = flags.simplified().split(' ');
    if (!flagList.contains("--disable-gpu") && !flagList.contains("--disable-gpu-compositing")) {
        if (!flags.trimmed().isEmpty())
            flags.append(' ');
        flags.append(offscreen ? "--disable-gpu" : "--disable-gpu-compositing");
        qputenv("QTWEBENGINE_CHROMIUM_FLAGS", flags);
    }

#ifdef Q_OS_LINUX
    configureCliFontconfig();
#endif
}

QByteArray formatSessionList(const QVector<CliSessionEntry> &entries, CliFormat format) {
    switch (format) {
    case CliFormat::Text: {
        QString out;
        for (const auto &entry : entries) {
            const StoredSession &s = entry.session;
            out += s.id + QLatin1Char('\t') + s.title + QLatin1Char('\t') + s.model +
                   QLatin1Char('\t') + s.lastActivityAt.toString(Qt::ISODate);
            if (s.deletedAt.isValid())
                out += QStringLiteral("\t(deleted)");
            out += QLatin1Char('\n');
        }
        return out.toUtf8();
    }
    case CliFormat::Markdown: {
        QString out = QStringLiteral("| Session ID | Title | Backend | Model | Last activity |\n"
                                     "| --- | --- | --- | --- | --- |\n");
        for (const auto &entry : entries) {
            const StoredSession &s = entry.session;
            out += QStringLiteral("| %1 | %2 | %3 | %4 | %5 |\n")
                       .arg(s.id, markdownEscape(s.title),
                            entry.backendName.isEmpty() ? QStringLiteral("-")
                                                        : markdownEscape(entry.backendName),
                            markdownEscape(s.model), s.lastActivityAt.toString(Qt::ISODate));
        }
        return out.toUtf8();
    }
    case CliFormat::Json: {
        QJsonArray array;
        for (const auto &entry : entries) {
            const StoredSession &s = entry.session;
            const QUuid backendUuid(s.backendId);
            QJsonObject object;
            object.insert(QStringLiteral("id"), s.id);
            object.insert(QStringLiteral("title"), s.title);
            object.insert(QStringLiteral("backendId"),
                          backendUuid.isNull() ? s.backendId
                                               : backendUuid.toString(QUuid::WithoutBraces));
            object.insert(QStringLiteral("backend"), entry.backendName);
            object.insert(QStringLiteral("model"), s.model);
            object.insert(QStringLiteral("createdAt"), s.createdAt.toString(Qt::ISODate));
            object.insert(QStringLiteral("lastActivityAt"), s.lastActivityAt.toString(Qt::ISODate));
            object.insert(QStringLiteral("pinned"), s.pinned);
            object.insert(QStringLiteral("deleted"), s.deletedAt.isValid());
            object.insert(QStringLiteral("messageCount"), entry.messageCount);
            array.append(object);
        }
        return QJsonDocument(array).toJson(QJsonDocument::Indented);
    }
    }
    return {};
}

QByteArray formatModelList(const QVector<CliModelEntry> &entries, CliFormat format) {
    switch (format) {
    case CliFormat::Text: {
        QString out;
        for (const auto &entry : entries) {
            for (const QString &model : entry.models)
                out += entry.backendId + QLatin1Char('\t') + entry.backendName + QLatin1Char('\t') +
                       model + QLatin1Char('\n');
        }
        return out.toUtf8();
    }
    case CliFormat::Markdown: {
        QString out = QStringLiteral("| Backend ID | Backend | Model |\n| --- | --- | --- |\n");
        for (const auto &entry : entries) {
            for (const QString &model : entry.models)
                out += QStringLiteral("| %1 | %2 | %3 |\n")
                           .arg(entry.backendId, markdownEscape(entry.backendName),
                                markdownEscape(model));
        }
        return out.toUtf8();
    }
    case CliFormat::Json: {
        QJsonArray array;
        for (const auto &entry : entries) {
            QJsonObject object;
            const QUuid backendUuid(entry.backendId);
            object.insert(QStringLiteral("backendId"),
                          backendUuid.isNull() ? entry.backendId
                                               : backendUuid.toString(QUuid::WithoutBraces));
            object.insert(QStringLiteral("backend"), entry.backendName);
            QJsonArray models;
            for (const QString &model : entry.models)
                models.append(model);
            object.insert(QStringLiteral("models"), models);
            array.append(object);
        }
        return QJsonDocument(array).toJson(QJsonDocument::Indented);
    }
    }
    return {};
}

QByteArray formatAssistantMessage(const Message &message, CliFormat format,
                                  const CliTurnInfo &info) {
    switch (format) {
    case CliFormat::Text: {
        QString out = message.content;
        if (!out.endsWith(QLatin1Char('\n')))
            out += QLatin1Char('\n');
        return out.toUtf8();
    }
    case CliFormat::Markdown: {
        // Reasoning is never part of the CLI output (any format); it is only
        // persisted with the chat and shown in the GUI.
        QString out = message.content;
        if (!out.endsWith(QLatin1Char('\n')))
            out += QLatin1Char('\n');
        return out.toUtf8();
    }
    case CliFormat::Json: {
        QJsonObject object;
        object.insert(QStringLiteral("sessionId"), info.sessionId);
        object.insert(QStringLiteral("messageId"), message.id.toString(QUuid::WithoutBraces));
        object.insert(QStringLiteral("role"), message.roleName());
        object.insert(QStringLiteral("backend"), info.backendName);
        object.insert(QStringLiteral("model"), info.model);
        object.insert(QStringLiteral("content"), message.content);
        object.insert(QStringLiteral("tokensPerSecond"), message.tokensPerSecond);
        if (!message.error.isEmpty())
            object.insert(QStringLiteral("error"), message.error);
        QByteArray out = QJsonDocument(object).toJson(QJsonDocument::Indented);
        out += '\n';
        return out;
    }
    }
    return {};
}

bool buildCliAttachments(const QStringList &paths, CliAttachments &result, QStringList &errors) {
    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (!info.exists() || !info.isFile()) {
            errors << QObject::tr("file not found: %1").arg(path);
            continue;
        }
        if (result.images.size() + result.files.size() >= kMaxAttachments) {
            errors << QObject::tr("at most %1 attachments per message").arg(kMaxAttachments);
            break;
        }
        if (ImagePreprocessor::supportedSuffixes().contains(info.suffix().toLower())) {
            QString imageError;
            const auto image = ImagePreprocessor::processFile(path, &imageError);
            if (image)
                result.images.push_back(*image);
            else
                errors << (imageError.isEmpty() ? QObject::tr("cannot read image: %1").arg(path)
                                                : imageError);
            continue;
        }
        QString extractError;
        const QString text = TextExtractor::extractFromFile(path, &extractError);
        if (text.trimmed().isEmpty()) {
            errors << (extractError.isEmpty()
                           ? QObject::tr("no text could be extracted from %1").arg(path)
                           : extractError);
            continue;
        }
        FileAttachment file;
        file.fileName = info.fileName();
        file.mimeType = QStringLiteral("application/octet-stream");
        file.sourcePath = path;
        file.extractedText = text.trimmed();
        result.files.push_back(file);
    }
    return errors.isEmpty();
}

CliRunner::CliRunner(CliOptions options, QString databasePath, QTextStream *out, QTextStream *err,
                     QObject *parent)
    : QObject(parent), m_options(std::move(options)), m_databasePath(std::move(databasePath)),
      m_out(out), m_err(err) {
    if (!parseCliFormat(m_options.format, m_format))
        m_format = CliFormat::Text;
    terminalOutput = stdoutIsTerminal();
    colorOutput = terminalOutput && !qEnvironmentVariableIsSet("NO_COLOR");
}

void CliRunner::setBuiltinToolProvider(BuiltinToolProvider *provider) {
    m_builtinTools = provider;
    if (m_builtinTools) {
        connect(m_builtinTools, &BuiltinToolProvider::toolResultReady, this,
                &CliRunner::onBuiltinToolResultReady);
    }
}

int CliRunner::run() {
    if (isChatsCommand(m_options.positional))
        return runChats();
    if (isModelsCommand(m_options.positional))
        return runModels();
    if (isSessionCommand(m_options.positional))
        return runActivateSession(m_options.positional.at(1));
    return runMessage(m_options.positional.join(QLatin1Char(' ')));
}

bool CliRunner::openDatabase(ChatDatabase &database) {
    if (database.open(m_databasePath))
        return true;
    *m_err << QStringLiteral("okapi: cannot open chat database %1: %2\n")
                  .arg(m_databasePath, database.lastError());
    return false;
}

int CliRunner::runChats() {
    ChatDatabase database;
    if (!openDatabase(database))
        return 1;
    BackendRegistry registry;
    registry.load(database);
    QHash<QString, QString> backendNames;
    for (const auto &config : registry.backends()) {
        backendNames.insert(config.id.toString(), config.name);
        backendNames.insert(config.id.toString(QUuid::WithoutBraces), config.name);
    }
    QVector<CliSessionEntry> entries;
    for (const auto &stored : database.loadSessions()) {
        CliSessionEntry entry;
        entry.session = stored;
        entry.backendName = backendNames.value(stored.backendId);
        entry.messageCount = database.messageCount(stored.id);
        entries.push_back(std::move(entry));
    }
    printDocument(formatSessionList(entries, m_format));
    return 0;
}

int CliRunner::runModels() {
    ChatDatabase database;
    if (!openDatabase(database))
        return 1;
    BackendRegistry registry;
    registry.load(database);
    const QVector<BackendConfig> enabled = registry.enabled();
    if (enabled.isEmpty()) {
        *m_err << QObject::tr("okapi: no backend configured; add one in the GUI under "
                              "\"Settings - Models - LLM\" first")
               << '\n';
        return 1;
    }
    // Query every enabled backend's model list (listModels is async); print
    // what answered once all are done or the timeout hits.
    QVector<CliModelEntry> entries;
    std::vector<std::unique_ptr<IBackend>> backends;
    int pending = 0;
    QEventLoop loop;
    for (const auto &config : enabled) {
        auto backend = backendFactory ? backendFactory(config) : createBackend(config);
        if (!backend) {
            *m_err << QObject::tr("okapi: cannot create backend \"%1\"").arg(config.name) << '\n';
            continue;
        }
        const int index = static_cast<int>(entries.size());
        entries.append({
            .backendId = config.id.toString(QUuid::WithoutBraces),
            .backendName = config.name,
            .models = {},
        });
        ++pending;
        connect(backend.get(), &IBackend::modelsReady, this,
                [this, &entries, index, &pending, &loop](const QStringList &models) {
                    entries[index].models = models;
                    --pending;
                    if (pending == 0)
                        loop.quit();
                });
        connect(backend.get(), &IBackend::modelsFailed, this,
                [this, &entries, &pending, &loop, name = config.name](const QString &error) {
                    *m_err << QObject::tr("okapi: backend \"%1\": %2").arg(name, error) << '\n';
                    --pending;
                    if (pending == 0)
                        loop.quit();
                });
        backend->listModels();
        backends.push_back(std::move(backend));
    }
    QTimer::singleShot(kModelsCommandTimeoutMs, &loop, &QEventLoop::quit);
    if (pending > 0)
        loop.exec();
    for (auto &entry : entries)
        std::ranges::sort(entry.models);
    printDocument(formatModelList(entries, m_format));
    return 0;
}

int CliRunner::runActivateSession(const QString &sessionIdArg) {
    ChatDatabase database;
    if (!openDatabase(database))
        return 1;
    const QUuid id(sessionIdArg);
    if (id.isNull()) {
        *m_err << QObject::tr("okapi: invalid session ID \"%1\"").arg(sessionIdArg) << '\n';
        return 1;
    }
    const QString idString = id.toString(QUuid::WithoutBraces);
    StoredSession stored;
    bool found = false;
    for (const auto &candidate : database.loadSessions()) {
        if (candidate.id == idString) {
            stored = candidate;
            found = true;
            break;
        }
    }
    if (!found) {
        *m_err << QObject::tr("okapi: no chat with session ID %1 (run \"okapi chats\" to list "
                              "all chats)")
                      .arg(idString)
               << '\n';
        return 1;
    }
    if (stored.deletedAt.isValid()) {
        *m_err << QObject::tr("okapi: chat %1 is deleted and cannot be activated").arg(idString)
               << '\n';
        return 1;
    }
    // Activating a chat makes it the last active one: bump its last-activity
    // timestamp (so it also moves to the top of the GUI sidebar) and remember
    // it as the CLI's active chat so the next message (without -n) continues
    // it even when another chat was active within the same second.
    auto session = sessionFromStored(stored);
    session->setLastActivityAt(QDateTime::currentDateTime());
    database.updateSession(*session);
    setActiveSessionId(idString);

    BackendRegistry registry;
    registry.load(database);
    QHash<QString, QString> backendNames;
    for (const auto &config : registry.backends()) {
        backendNames.insert(config.id.toString(), config.name);
        backendNames.insert(config.id.toString(QUuid::WithoutBraces), config.name);
    }
    CliSessionEntry entry;
    entry.session = stored;
    entry.session.lastActivityAt = session->lastActivityAt();
    entry.backendName = backendNames.value(stored.backendId);
    entry.messageCount = database.messageCount(stored.id);
    printDocument(formatSessionList({entry}, m_format));
    return 0;
}

int CliRunner::runMessage(const QString &text) {
    ChatDatabase database;
    if (!openDatabase(database))
        return 1;
    m_db = &database;
    BackendRegistry registry;
    registry.load(database);

    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    ModelDefaults modelDefaults;
    modelDefaults.load(settings);
    m_cliDefault = modelDefaults.cliDefault();

    resolveSession(database, settings);
    if (!resolveBackendAndModel(registry))
        return 1;
    if (!collectAttachments())
        return 1;
    startMessageTurn(text);
    injectSystemPrompt(settings);
    return streamTurn();
}

void CliRunner::resolveSession(ChatDatabase &database, const QSettings &settings) {
    // A user message continues the last active (non-deleted) session, unless
    // -n/--new was given; with no existing chat a new one is started.
    m_isNewSession = m_options.newSession;
    m_sessionOwner = nullptr;
    if (!m_isNewSession) {
        const QVector<StoredSession> storedSessions = database.loadSessions();
        if (const StoredSession *chosen =
                pickLastActiveSession(storedSessions, activeSessionId(settings))) {
            m_sessionOwner = sessionFromStored(*chosen);
            m_session = m_sessionOwner.get();
            loadHistory(database, *chosen);
        }
    }
    if (!m_sessionOwner) {
        m_sessionOwner = std::make_unique<ChatSession>(QObject::tr("New chat"), QString());
        m_session = m_sessionOwner.get();
        m_isNewSession = true;
    }
    setActiveSessionId(m_session->id().toString(QUuid::WithoutBraces));
}

void CliRunner::loadHistory(ChatDatabase &database, const StoredSession &stored) {
    // messagesForSession() returns the history in chronological order.
    for (const auto &storedMessage : database.messagesForSession(stored.id)) {
        const Message message = messageFromStored(storedMessage);
        if (!message.id.isNull())
            m_session->appendMessage(message);
    }
}

bool CliRunner::resolveBackendAndModel(BackendRegistry &registry) {
    QString model = m_options.model.trimmed();
    const bool modelFromOption = !model.isEmpty();
    if (model.isEmpty() && m_cliDefault.isSet()) {
        // No -m/--model: use the CLI default (backend + model) from
        // Settings > Models > Defaults.
        model = m_cliDefault.model;
    }
    // Backend candidates in priority order: with -m the session's backend
    // first, without -m the CLI default's backend first; then the first
    // enabled backend as a fallback.
    QStringList candidateIds;
    if ((modelFromOption || !m_cliDefault.isSet()) && !m_session->backendId().isEmpty())
        candidateIds << m_session->backendId();
    if (m_cliDefault.isSet() && !m_cliDefault.backendId.isEmpty())
        candidateIds << m_cliDefault.backendId;
    const QVector<BackendConfig> enabled = registry.enabled();
    if (!enabled.isEmpty())
        candidateIds << enabled.first().id.toString();
    BackendConfig config;
    bool haveConfig = false;
    for (const QString &id : candidateIds) {
        if (BackendConfig *found = registry.find(id)) {
            config = *found;
            haveConfig = true;
            break;
        }
    }
    if (!haveConfig) {
        *m_err << QObject::tr("okapi: no backend configured; add one in the GUI under "
                              "\"Settings - Models - LLM\" first")
               << '\n';
        return false;
    }
    if (!config.enabled) {
        *m_err << QObject::tr("okapi: the backend \"%1\" is disabled").arg(config.name) << '\n';
        return false;
    }
    if (model.isEmpty()) {
        *m_err << QObject::tr("okapi: no model given and no CLI default model configured; pass "
                              "-m/--model or set the CLI default in \"Settings - Models - "
                              "Defaults\"")
               << '\n';
        return false;
    }
    if (modelFromOption) {
        // A -m/--model may live on a different backend than the session's:
        // ask the enabled backends which one provides the model.
        BackendConfig resolved;
        QVector<CliModelEntry> available;
        switch (resolveBackendForModel(registry, model, config, resolved, available)) {
        case CliModelResolve::Resolved:
            config = std::move(resolved);
            break;
        case CliModelResolve::NotFound:
            *m_err << QObject::tr("okapi: model \"%1\" is not available on any enabled backend:\n")
                          .arg(model);
            for (const CliModelEntry &entry : available) {
                if (entry.models.isEmpty())
                    continue;
                QStringList sorted = entry.models;
                std::ranges::sort(sorted);
                *m_err << QStringLiteral("  %1: %2\n")
                              .arg(entry.backendName, sorted.join(QStringLiteral(", ")));
            }
            *m_err << QObject::tr(
                "okapi: run \"okapi models\" to list the models of all backends\n");
            return false;
        case CliModelResolve::Unknown:
            // No backend answered listModels (e.g. server down); proceed with
            // the preferred backend and let the turn fail with the real error.
            break;
        }
    }
    m_backendConfig = config;
    m_model = model;
    m_session->setBackendId(config.id.toString());
    m_session->setModel(model);
    return true;
}

CliModelResolve CliRunner::resolveBackendForModel(BackendRegistry &registry, const QString &model,
                                                  const BackendConfig &preferred,
                                                  BackendConfig &resolved,
                                                  QVector<CliModelEntry> &available) {
    // Candidate order: the preferred backend first, then the remaining
    // enabled backends.
    QVector<BackendConfig> candidates;
    if (preferred.enabled)
        candidates.push_back(preferred);
    for (const BackendConfig &config : registry.enabled()) {
        if (config.id != preferred.id)
            candidates.push_back(config);
    }
    // With a single candidate there is nothing to choose; let the turn fail
    // with the backend's own error if the model is wrong.
    if (candidates.size() <= 1)
        return CliModelResolve::Unknown;
    QEventLoop loop;
    QVector<CliModelEntry> entries;
    QVector<bool> answered;
    QVector<bool> hasModel;
    std::vector<std::unique_ptr<IBackend>> backends;
    int pending = 0;
    const auto onModelsReady = [&entries, &answered, &hasModel, &pending, &loop,
                                model](qsizetype index, const QStringList &models) {
        entries[index].models = models;
        answered[index] = true;
        hasModel[index] = models.contains(model);
        --pending;
        if (pending == 0)
            loop.quit();
    };
    const auto onModelsFailed = [&answered, &pending, &loop](qsizetype index) {
        answered[index] = true;
        --pending;
        if (pending == 0)
            loop.quit();
    };
    for (const BackendConfig &config : candidates) {
        auto backend = backendFactory ? backendFactory(config) : createBackend(config);
        if (!backend)
            continue;
        const qsizetype index = entries.size();
        entries.append({
            .backendId = config.id.toString(QUuid::WithoutBraces),
            .backendName = config.name,
            .models = {},
        });
        answered.append(false);
        hasModel.append(false);
        ++pending;
        connect(
            backend.get(), &IBackend::modelsReady, this,
            [onModelsReady, index](const QStringList &models) { onModelsReady(index, models); });
        connect(backend.get(), &IBackend::modelsFailed, this,
                [onModelsFailed, index](const QString &) { onModelsFailed(index); });
        backend->listModels();
        backends.push_back(std::move(backend));
    }
    QTimer::singleShot(kModelListTimeoutMs, &loop, &QEventLoop::quit);
    if (pending > 0)
        loop.exec();
    bool anyAnswered = false;
    for (qsizetype i = 0; i < entries.size(); ++i) {
        if (!answered.at(i))
            continue;
        anyAnswered = true;
        if (hasModel.at(i)) {
            resolved = candidates.at(i);
            return CliModelResolve::Resolved;
        }
    }
    if (!anyAnswered)
        return CliModelResolve::Unknown;
    for (qsizetype i = 0; i < entries.size(); ++i) {
        if (answered.at(i))
            available.push_back(entries.at(i));
    }
    return CliModelResolve::NotFound;
}

bool CliRunner::collectAttachments() {
    QStringList errors;
    if (buildCliAttachments(m_options.attachments, m_attachments, errors))
        return true;
    for (const QString &error : errors)
        *m_err << QStringLiteral("okapi: %1\n").arg(error);
    return false;
}

void CliRunner::persistMessage(const Message &message) {
    if (!m_sessionPersisted) {
        m_db->insertSession(*m_session);
        m_sessionPersisted = true;
    }
    m_db->insertMessage(m_session->id().toString(QUuid::WithoutBraces),
                        message.id.toString(QUuid::WithoutBraces), message.roleName(),
                        message.content, message.timestamp, message.images, message.files,
                        message.toolCalls, message.reasoningSegments, message.elementOrder,
                        message.workingDurationMs, message.toolCallId, message.toolName);
    m_session->setLastActivityAt(message.timestamp.isValid() ? message.timestamp
                                                             : QDateTime::currentDateTime());
    m_db->updateSession(*m_session);
}

void CliRunner::persistToolCalls(const QUuid &messageId) {
    for (const auto &message : m_session->messages()) {
        if (message.id == messageId) {
            persistMessage(message);
            return;
        }
    }
}

void CliRunner::startMessageTurn(const QString &text) {
    // Auto-generate the title from the first user message of a new chat, like
    // the GUI does.
    if (m_isNewSession) {
        QString title = text;
        title.replace(QLatin1Char('\n'), QLatin1Char(' '));
        if (title.size() > 40)
            title = title.left(40) + QStringLiteral("\u2026");
        m_session->setTitle(title.isEmpty() ? QObject::tr("New chat") : title);
    }

    // Persist every message as it is added (the backend appends the assistant
    // message inside sendMessage()), like the GUI's persistMessageForSession.
    connect(m_session, &ChatSession::messageAdded, this,
            [this](const Message &message) { persistMessage(message); });

    Message userMessage;
    userMessage.role = Role::User;
    userMessage.content = text;
    userMessage.images = m_attachments.images;
    userMessage.files = m_attachments.files;
    m_session->appendMessage(userMessage);

    if (m_isNewSession)
        *m_err
            << QObject::tr("okapi: new chat %1").arg(m_session->id().toString(QUuid::WithoutBraces))
            << '\n';
}

void CliRunner::injectSystemPrompt(QSettings &settings) {
    // Inject the system prompt as the first message, exactly like the GUI; it
    // is not persisted and not printed.
    SystemPrompt systemPrompt;
    systemPrompt.load(settings);
    BuiltinSettings builtinSettings;
    builtinSettings.load(settings);
    systemPrompt.setBuiltinSettings(&builtinSettings);
    const QString substituted = systemPrompt.substituted();
    if (substituted.isEmpty())
        return;
    Message systemMessage;
    systemMessage.role = Role::System;
    systemMessage.content = substituted;
    m_session->prependMessages({systemMessage});
}

int CliRunner::streamTurn() {
    auto backend =
        backendFactory ? backendFactory(m_backendConfig) : createBackend(m_backendConfig);
    if (!backend) {
        *m_err << QObject::tr("okapi: cannot create backend \"%1\"").arg(m_backendConfig.name)
               << '\n';
        return 1;
    }
    m_backend = backend.get();
    QEventLoop loop;
    m_loop = &loop;
    m_exitCode = -1;
    m_answerEndsNewline = true;
    if (terminalMarkdown())
        resetMarkdownStream();
    connect(backend.get(), &IBackend::tokenReceived, this, &CliRunner::onTokenReceived);
    connect(backend.get(), &IBackend::reasoningReceived, this, &CliRunner::onReasoningReceived);
    connect(backend.get(), &IBackend::finished, this, &CliRunner::onFinished);
    connect(backend.get(), &IBackend::failed, this, &CliRunner::onFailed);
    connect(backend.get(), &IBackend::toolCallsRequested, this, &CliRunner::onToolCallsRequested);

    sendBackendRound();

    if (m_exitCode < 0)
        loop.exec();
    backend->cancel();
    m_loop = nullptr;
    m_backend = nullptr;
    if (m_exitCode < 0) {
        *m_err << QObject::tr("okapi: the backend did not finish the turn") << '\n';
        return 1;
    }
    return m_exitCode;
}

void CliRunner::sendBackendRound(const QUuid &continueMessageId) {
    if (!m_backend)
        return;
    if (m_backend->supportsTools()) {
        m_backend->setAvailableTools(m_builtinTools ? m_builtinTools->availableTools()
                                                    : QJsonArray{});
    }
    m_roundContentOffset = messageContent(continueMessageId).size();
    m_roundHasVisibleOutput = false;
    const qsizetype countBefore = m_session->messages().size();
    m_backend->sendMessage(m_session, m_model, continueMessageId);
    if (m_session->messages().size() > countBefore) {
        const Message &assistant = m_session->messages().constLast();
        if (assistant.role == Role::Assistant) {
            if (assistant.id != m_streamedMessageId) {
                m_streamedLength = 0;
                m_roundContentOffset = 0;
            }
            m_streamedMessageId = assistant.id;
        }
    }
}

void CliRunner::continueAfterToolResults() {
    QTimer::singleShot(0, this, [this] {
        if (!m_runningTools || m_exitCode >= 0 || !m_backend)
            return;
        m_runningTools = false;
        sendBackendRound(m_streamedMessageId);
    });
}

void CliRunner::onTokenReceived(const QUuid &messageId, const QString &accumulated) {
    m_session->updateMessage(messageId, accumulated, true);
    // The first visible answer token ends the reasoning phase.
    m_session->setReasoningStreaming(messageId, false);
    if (messageId == m_streamedMessageId) {
        ++m_streamedTokens;
        if (!m_firstToken.isValid())
            m_firstToken = QDateTime::currentDateTime();
    }
    if (m_format == CliFormat::Json)
        return;
    if (accumulated.size() < m_streamedLength)
        m_streamedLength = 0;
    const qsizetype deltaOffset = qMax(m_streamedLength, m_roundContentOffset);
    const QString delta = accumulated.mid(qMin(deltaOffset, accumulated.size()));
    m_streamedLength = accumulated.size();
    if (!delta.isEmpty())
        m_roundHasVisibleOutput = true;
    if (terminalMarkdown()) {
        // Rendered markdown streams line by line.
        feedMarkdownDelta(delta);
        return;
    }
    writeAnswerOutput(delta);
}

void CliRunner::onReasoningReceived(const QUuid &messageId, const QString &accumulated) {
    // Thinking is persisted with the message (visible in the GUI chat view)
    // but excluded from the CLI output in every format.
    m_session->updateReasoning(messageId, accumulated, true);
}

void CliRunner::onFinished(const QUuid &messageId) {
    // Some backends emit finished() twice; only the first one counts. A
    // backend may also emit failed() and then finished() for the same turn;
    // the failure already finalized the turn.
    if (m_exitCode >= 0) {
        quitLoop(m_exitCode);
        return;
    }
    for (const auto &message : m_session->messages()) {
        if (message.id == messageId && !message.error.isEmpty()) {
            quitLoop(m_exitCode);
            return;
        }
    }
    const QString content = messageContent(messageId);
    m_session->updateMessage(messageId, content, false);
    m_session->setReasoningStreaming(messageId, false);
    if (m_runningTools) {
        persistStreamResult(messageId, content, -1.0);
        if (m_format != CliFormat::Json && m_roundHasVisibleOutput) {
            if (terminalMarkdown()) {
                finishMarkdownStream();
                resetMarkdownStream();
            } else if (!m_answerEndsNewline) {
                writeAnswerOutput(QStringLiteral("\n"));
            }
        }
        m_roundHasVisibleOutput = false;
        return;
    }
    double tokensPerSecond = -1.0;
    if (m_streamedTokens > 0 && m_firstToken.isValid()) {
        const qint64 elapsedMs = m_firstToken.msecsTo(QDateTime::currentDateTime());
        if (elapsedMs > 0)
            tokensPerSecond = m_streamedTokens * 1000.0 / static_cast<double>(elapsedMs);
    }
    if (tokensPerSecond > 0.0)
        m_session->setThroughput(messageId, tokensPerSecond);
    m_session->finishWorking(messageId);
    persistStreamResult(messageId, content, tokensPerSecond);
    m_session->setLastActivityAt(QDateTime::currentDateTime());
    m_db->updateSession(*m_session);
    saveLastModelForBackend(m_backendConfig.id.toString(), m_model);
    printTurnOutput(messageId, content);
    quitLoop(0);
}

void CliRunner::onFailed(const QUuid &messageId, const QString &error, int httpStatus) {
    if (m_exitCode >= 0) {
        quitLoop(m_exitCode);
        return;
    }
    // Show (and persist) a readable message instead of a raw JSON error body.
    const QString cleanError = readableBackendError(error);
    m_session->failMessage(messageId, cleanError);
    m_db->failMessage(messageId.toString(QUuid::WithoutBraces), cleanError);
    persistWorkingDuration(messageId);
    printTurnOutput(messageId, messageContent(messageId));
    *m_err << QStringLiteral("okapi: %1\n").arg(cleanError);
    // A wrong -m/--model name is the common cause of a 404: show what the
    // backend actually offers so the user can pick the right name.
    if (isModelNotFoundError(cleanError, httpStatus))
        printAvailableModels();
    m_err->flush();
    quitLoop(1);
}

void CliRunner::printAvailableModels() {
    if (!m_backend)
        return;
    QEventLoop loop;
    QStringList models;
    connect(m_backend, &IBackend::modelsReady, &loop, [&models, &loop](const QStringList &ready) {
        models = ready;
        loop.quit();
    });
    connect(m_backend, &IBackend::modelsFailed, &loop, [&loop](const QString &) { loop.quit(); });
    m_backend->listModels();
    QTimer::singleShot(kModelListTimeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    if (models.isEmpty())
        return;
    std::ranges::sort(models);
    *m_err << QObject::tr("okapi: available models on backend \"%1\": %2\n")
                  .arg(m_backendConfig.name, models.join(QStringLiteral(", ")))
           << QObject::tr("okapi: run \"okapi models\" to list the models of all backends\n");
}

void CliRunner::onToolCallsRequested(const QUuid &messageId, const QVector<ToolCall> &toolCalls) {
    if (m_exitCode >= 0) {
        quitLoop(m_exitCode);
        return;
    }
    if (toolCalls.isEmpty() || m_runningTools)
        return;
    if (!m_builtinTools) {
        const QString error =
            QObject::tr("the model requested tool calls, but no tool provider is configured");
        m_session->failMessage(messageId, error);
        m_db->failMessage(messageId.toString(QUuid::WithoutBraces), error);
        persistWorkingDuration(messageId);
        *m_err << QStringLiteral("okapi: %1\n").arg(error);
        m_err->flush();
        quitLoop(1);
        return;
    }

    QVector<ToolCall> calls = toolCalls;
    for (auto &call : calls) {
        if (call.id.isEmpty())
            call.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    m_streamedMessageId = messageId;
    m_session->appendToolCalls(messageId, calls);
    persistToolCalls(messageId);
    m_runningTools = true;
    m_pendingToolCalls = static_cast<int>(calls.size());

    auto *watcher = new QObject(this);
    connect(m_session, &ChatSession::messageAdded, watcher,
            [this, watcher](const Message &message) {
                if (message.role != Role::Tool || !m_runningTools || m_pendingToolCalls <= 0)
                    return;
                --m_pendingToolCalls;
                if (m_pendingToolCalls == 0) {
                    watcher->deleteLater();
                    continueAfterToolResults();
                }
            });
    connect(m_session, &QObject::destroyed, watcher, &QObject::deleteLater);
    for (const auto &call : calls) {
        if (!m_builtinTools->executeToolCall(m_session, call))
            appendToolError(call, QObject::tr("CLI mode offers no MCP tools."));
    }
}

void CliRunner::onBuiltinToolResultReady(const QUuid &sessionId, const QString &toolName,
                                         const QString &resultText, bool isError) {
    if (m_session && sessionId == m_session->id())
        markToolCallResult(toolName, QString(), resultText, isError);
}

void CliRunner::appendToolError(const ToolCall &call, const QString &error) {
    Message message;
    message.role = Role::Tool;
    message.toolCallId = call.id;
    message.toolName = call.name;
    message.content = error;
    m_session->appendMessage(message);
    markToolCallResult(call.name, call.id, error, true);
}

void CliRunner::markToolCallResult(const QString &toolName, const QString &toolCallId,
                                   const QString &resultText, bool isError) {
    for (const auto &message : m_session->messages()) {
        for (const auto &call : message.toolCalls) {
            bool matches = call.id == toolCallId;
            if (toolCallId.isEmpty())
                matches = call.name == toolName && call.status == ToolCallStatus::Running;
            if (!matches)
                continue;
            const auto status = isError ? ToolCallStatus::Failed : ToolCallStatus::Done;
            m_session->setToolCallStatus(message.id, call.id, status, resultText);
            m_db->updateToolCallStatus(message.id.toString(QUuid::WithoutBraces), call.id, status,
                                       resultText);
            if (message.workingDurationMs >= 0)
                m_db->setWorkingDuration(message.id.toString(QUuid::WithoutBraces),
                                         message.workingDurationMs);
            return;
        }
    }
}

void CliRunner::persistWorkingDuration(const QUuid &messageId) {
    for (const auto &message : m_session->messages()) {
        if (message.id != messageId)
            continue;
        if (message.workingDurationMs >= 0)
            m_db->setWorkingDuration(messageId.toString(QUuid::WithoutBraces),
                                     message.workingDurationMs);
        return;
    }
}

void CliRunner::persistStreamResult(const QUuid &messageId, const QString &content,
                                    double tokensPerSecond) {
    const QString messageIdString = messageId.toString(QUuid::WithoutBraces);
    m_db->updateMessage(messageIdString, content, false);
    for (const auto &message : m_session->messages()) {
        if (message.id == messageId) {
            if (!message.reasoningSegments.isEmpty())
                m_db->setReasoning(messageIdString, message.reasoningSegments);
            if (!message.elementOrder.isEmpty())
                m_db->setElementOrder(messageIdString, message.elementOrder);
            break;
        }
    }
    if (tokensPerSecond > 0.0)
        m_db->setThroughput(messageIdString, tokensPerSecond);
    persistWorkingDuration(messageId);
}

bool CliRunner::terminalMarkdown() const {
    return m_format == CliFormat::Markdown && terminalOutput;
}

void CliRunner::printDocument(const QByteArray &document) {
    if (terminalMarkdown())
        *m_out << renderMarkdownTerminal(QString::fromUtf8(document), {.color = colorOutput});
    else
        *m_out << document;
    m_out->flush();
}

void CliRunner::feedMarkdownDelta(const QString &delta) {
    if (!m_mdStream || delta.isEmpty())
        return;
    m_mdStream->feed(delta, m_mdRendered);
    writeNewRendered();
}

void CliRunner::finishMarkdownStream() {
    if (!m_mdStream)
        return;
    m_mdStream->finish(m_mdRendered);
    writeNewRendered();
    m_out->flush();
}

void CliRunner::resetMarkdownStream() {
    m_mdStream = std::make_unique<TerminalMarkdownStream>(colorOutput);
    m_mdRendered.clear();
    m_mdEmitted = 0;
}

void CliRunner::writeNewRendered() {
    if (m_mdEmitted >= m_mdRendered.size())
        return;
    const QString output = m_mdRendered.mid(m_mdEmitted);
    m_mdEmitted = m_mdRendered.size();
    writeAnswerOutput(output);
}

void CliRunner::writeAnswerOutput(const QString &text) {
    if (text.isEmpty())
        return;
    *m_out << text;
    m_out->flush();
    m_answerEndsNewline = text.endsWith(QLatin1Char('\n'));
}

void CliRunner::printTurnOutput(const QUuid &messageId, const QString &content) {
    const qsizetype contentOffset = qMin(m_roundContentOffset, content.size());
    const QString roundContent = content.mid(contentOffset);
    if (m_format == CliFormat::Json) {
        for (const auto &message : m_session->messages()) {
            if (message.id == messageId) {
                CliTurnInfo info;
                info.sessionId = m_session->id().toString(QUuid::WithoutBraces);
                info.backendName = m_backendConfig.name;
                info.model = m_model;
                Message outputMessage = message;
                outputMessage.content = roundContent;
                *m_out << formatAssistantMessage(outputMessage, CliFormat::Json, info);
                break;
            }
        }
        m_out->flush();
        return;
    }
    const qsizetype streamedOffset = qBound(contentOffset, m_streamedLength, content.size());
    const QString unstreamedContent = content.mid(streamedOffset);
    if (!unstreamedContent.isEmpty()) {
        m_roundHasVisibleOutput = true;
        if (terminalMarkdown())
            feedMarkdownDelta(unstreamedContent);
        else
            writeAnswerOutput(unstreamedContent);
    }
    if (m_roundHasVisibleOutput) {
        if (terminalMarkdown())
            finishMarkdownStream();
        else if (!m_answerEndsNewline)
            writeAnswerOutput(QStringLiteral("\n"));
    }
    m_out->flush();
}

QString CliRunner::messageContent(const QUuid &messageId) const {
    for (const auto &message : m_session->messages()) {
        if (message.id == messageId)
            return message.content;
    }
    return {};
}

void CliRunner::quitLoop(int exitCode) {
    m_exitCode = exitCode;
    m_runningTools = false;
    m_pendingToolCalls = 0;
    if (m_loop)
        m_loop->quit();
}

int runCli(BuiltinToolProvider *builtinTools) {
    const QStringList arguments = QCoreApplication::arguments().mid(1);
    QTextStream out(stdout);
    QTextStream err(stderr);
    CliOptions options;
    QString error;
    if (!parseCliArguments(arguments, options, error)) {
        err << QStringLiteral("okapi: %1\n\n").arg(error) << cliHelpText();
        return 2;
    }
    if (options.helpRequested) {
        out << cliHelpText();
        return 0;
    }
    if (options.versionRequested) {
        out << QStringLiteral("okapi %1\n").arg(QCoreApplication::applicationVersion());
        return 0;
    }
    if (options.positional.isEmpty()) {
        err << QObject::tr("okapi: no message or command given\n\n") << cliHelpText();
        return 2;
    }
    CliRunner runner(options, defaultDatabasePath(), &out, &err);
    runner.setBuiltinToolProvider(builtinTools);
    return runner.run();
}

} // namespace okapi
