#pragma once

#include "core/imagemessage.h"
#include "core/message.h"
#include "storage/chatdatabase.h"

#include <QEventLoop>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTextStream>
#include <QVector>

#include <functional>
#include <memory>

namespace okapi {

class IBackend;
struct BackendConfig;

enum class CliFormat {
    Text,
    Markdown,
    Json,
};

struct CliOptions {
    QString model;
    // -n/--new: start a new session instead of continuing the last active one.
    bool newSession = false;
    QString format = QStringLiteral("text");
    QStringList attachments;
    QStringList positional;
    bool helpRequested = false;
    bool versionRequested = false;
};

// Parses the command line arguments (without argv[0]). Returns false and
// fills \p error on usage errors (unknown option, invalid format, ...).
[[nodiscard]] bool parseCliArguments(const QStringList &arguments, CliOptions &options,
                                     QString &error);

[[nodiscard]] bool parseCliFormat(const QString &name, CliFormat &format);

// True when the positional arguments select the "ls" command.
[[nodiscard]] bool isListSessionsCommand(const QStringList &positional);

// True when the positional arguments select the "session <id>" command.
[[nodiscard]] bool isSessionCommand(const QStringList &positional);

// One chat row of the "ls" command output.
struct CliSessionEntry {
    StoredSession session;
    QString backendName;
    int messageCount = 0;
};

// Context of the current turn, embedded into the JSON output.
struct CliTurnInfo {
    QString sessionId;
    QString backendName;
    QString model;
};

// Renders the "ls" output in the requested format.
[[nodiscard]] QByteArray formatSessionList(const QVector<CliSessionEntry> &entries,
                                           CliFormat format);

// Renders one finished assistant message in the requested format.
[[nodiscard]] QByteArray formatAssistantMessage(const Message &message, CliFormat format,
                                                const CliTurnInfo &info);

struct CliAttachments {
    QVector<ImageAttachment> images;
    QVector<FileAttachment> files;
};

// Builds image/file attachments from paths exactly like the GUI composer does
// (images via ImagePreprocessor, everything else via TextExtractor). Returns
// false and fills \p errors when a path cannot be attached.
[[nodiscard]] bool buildCliAttachments(const QStringList &paths, CliAttachments &result,
                                       QStringList &errors);

// Runs one CLI invocation against the chat database: the "ls" command, the
// "session <id>" command, or a single user message whose answer is streamed
// to the output stream. A user message continues the last active session
// unless CliOptions::newSession is set.
class CliRunner : public QObject {
    Q_OBJECT

public:
    CliRunner(CliOptions options, QString databasePath, QTextStream *out, QTextStream *err,
              QObject *parent = nullptr);

    // Injectable backend factory for tests; defaults to createBackend().
    std::function<std::unique_ptr<IBackend>(const BackendConfig &)> backendFactory;

    // Returns the process exit code (0 success, 1 runtime error, 2 usage).
    int run();

private:
    int runListSessions();
    int runActivateSession(const QString &sessionIdArg);
    int runMessage(const QString &text);

    CliOptions m_options;
    QString m_databasePath;
    QTextStream *m_out;
    QTextStream *m_err;
    CliFormat m_format = CliFormat::Text;
    ChatDatabase *m_db = nullptr;
    ChatSession *m_session = nullptr;
    bool m_sessionPersisted = false;
    BackendConfig m_backendConfig;
    QString m_model;
    QUuid m_streamedMessageId;
    qsizetype m_streamedLength = 0;
    qsizetype m_reasoningLength = 0;
    bool m_reasoningOpen = false;
    int m_streamedTokens = 0;
    QDateTime m_firstToken;
    QEventLoop *m_loop = nullptr;
    int m_exitCode = -1;
};

// Entry point of the CLI mode; main() calls this when arguments are given.
int runCli(int argc, char *argv[]);

} // namespace okapi
