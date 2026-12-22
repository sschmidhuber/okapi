#pragma once

#include "cli/terminalmarkdown.h"
#include "core/imagemessage.h"
#include "core/message.h"
#include "core/modeldefaults.h"
#include "storage/chatdatabase.h"

#include <QEventLoop>
#include <QObject>
#include <QSettings>
#include <QString>
#include <QStringList>
#include <QTextStream>
#include <QVector>

#include <functional>
#include <memory>

namespace okapi {

class BackendRegistry;
class BuiltinSettings;
class BuiltinToolProvider;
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

[[nodiscard]] bool cliNeedsGuiApplication(const CliOptions &options,
                                          const BuiltinSettings &settings);
void configureCliGraphicsEnvironment();

// The full --help text: usage, options, and the arguments with the commands
// (chats, models, session) listed below "message".
[[nodiscard]] QString cliHelpText();

[[nodiscard]] bool parseCliFormat(const QString &name, CliFormat &format);

// True when the positional arguments select the "chats" command.
[[nodiscard]] bool isChatsCommand(const QStringList &positional);

// True when the positional arguments select the "models" command.
[[nodiscard]] bool isModelsCommand(const QStringList &positional);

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

// Renders the "chats" output in the requested format.
[[nodiscard]] QByteArray formatSessionList(const QVector<CliSessionEntry> &entries,
                                           CliFormat format);

// One backend row of the "models" command output.
struct CliModelEntry {
    QString backendId;
    QString backendName;
    QStringList models;
};

// Renders the "models" output in the requested format.
[[nodiscard]] QByteArray formatModelList(const QVector<CliModelEntry> &entries, CliFormat format);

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

// Result of asking the enabled backends which one provides a -m/--model.
enum class CliModelResolve {
    Resolved, // a backend answered listModels() with a list containing the model
    NotFound, // backends answered, but none has the model
    Unknown,  // no backend answered (e.g. server down); proceed unvalidated
};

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

    void setBuiltinToolProvider(BuiltinToolProvider *provider);

    // True when stdout is a terminal: markdown output is then rendered with
    // ANSI formatting instead of raw source. colorOutput additionally honors
    // NO_COLOR. Both are detected in the constructor; tests override them.
    bool terminalOutput = false;
    bool colorOutput = false;

    // Returns the process exit code (0 success, 1 runtime error, 2 usage).
    int run();

private:
    int runChats();
    int runModels();
    int runActivateSession(const QString &sessionIdArg);
    int runMessage(const QString &text);

    // Steps of runMessage(), split out to keep each function simple.
    bool openDatabase(ChatDatabase &database);
    void resolveSession(ChatDatabase &database, const QSettings &settings);
    void loadHistory(ChatDatabase &database, const StoredSession &stored);
    bool resolveBackendAndModel(BackendRegistry &registry);
    // With -m/--model, picks the enabled backend whose listModels() contains
    // the model (the preferred backend first, then the remaining enabled
    // ones). Fills \p resolved on Resolved and \p available on NotFound.
    CliModelResolve resolveBackendForModel(BackendRegistry &registry, const QString &model,
                                           const BackendConfig &preferred, BackendConfig &resolved,
                                           QVector<CliModelEntry> &available);
    bool collectAttachments();
    void startMessageTurn(const QString &text);
    void injectSystemPrompt(QSettings &settings);
    int streamTurn();
    void sendBackendRound(const QUuid &continueMessageId = {});
    void continueAfterToolResults();
    void persistMessage(const Message &message);
    void persistToolCalls(const QUuid &messageId);
    void appendToolError(const ToolCall &call, const QString &error);
    void markToolCallResult(const QString &toolName, const QString &toolCallId,
                            const QString &resultText, bool isError);

    // Backend stream handlers (connected in streamTurn()).
    void onTokenReceived(const QUuid &messageId, const QString &accumulated);
    void onReasoningReceived(const QUuid &messageId, const QString &accumulated);
    void onFinished(const QUuid &messageId);
    void onFailed(const QUuid &messageId, const QString &error, int httpStatus);
    void onToolCallsRequested(const QUuid &messageId, const QVector<ToolCall> &toolCalls);
    void onBuiltinToolResultReady(const QUuid &sessionId, const QString &toolName,
                                  const QString &resultText, bool isError);
    // On a "model not found" failure: lists the backend's available models.
    void printAvailableModels();
    // Shared tail of onFinished()/onFailed(): persist + print + quit.
    void persistStreamResult(const QUuid &messageId, const QString &content,
                             double tokensPerSecond);
    void persistWorkingDuration(const QUuid &messageId);
    void printTurnOutput(const QUuid &messageId, const QString &content);
    // True when markdown should be rendered as ANSI terminal output (markdown
    // format + stdout is a terminal); the turn then streams through the
    // markdown renderer line by line instead of raw.
    [[nodiscard]] bool terminalMarkdown() const;
    // Prints a markdown document (chats/models/session output), rendered for
    // the terminal when terminalMarkdown() is true, raw otherwise.
    void printDocument(const QByteArray &document);
    // Streaming markdown renderer output (terminalMarkdown() mode).
    void feedMarkdownDelta(const QString &delta);
    void finishMarkdownStream();
    void resetMarkdownStream();
    void writeNewRendered();
    void writeAnswerOutput(const QString &text);
    [[nodiscard]] QString messageContent(const QUuid &messageId) const;
    void quitLoop(int exitCode);

    CliOptions m_options;
    QString m_databasePath;
    QTextStream *m_out;
    QTextStream *m_err;
    CliFormat m_format = CliFormat::Text;
    ChatDatabase *m_db = nullptr;
    // Owns the session; m_session is a non-owning view of it.
    std::unique_ptr<ChatSession> m_sessionOwner;
    ChatSession *m_session = nullptr;
    bool m_sessionPersisted = false;
    bool m_isNewSession = false;
    BackendConfig m_backendConfig;
    ModelDefault m_cliDefault;
    CliAttachments m_attachments;
    QString m_model;
    QUuid m_streamedMessageId;
    qsizetype m_streamedLength = 0;
    qsizetype m_roundContentOffset = 0;
    bool m_roundHasVisibleOutput = false;
    bool m_answerEndsNewline = true;
    int m_streamedTokens = 0;
    QDateTime m_firstToken;
    QEventLoop *m_loop = nullptr;
    int m_exitCode = -1;
    // The backend of the current turn (owned by streamTurn()); used by
    // onFailed() to query listModels() when the model was not found.
    IBackend *m_backend = nullptr;
    BuiltinToolProvider *m_builtinTools = nullptr;
    bool m_runningTools = false;
    int m_pendingToolCalls = 0;
    // Terminal-markdown streaming state (only used when terminalMarkdown()).
    std::unique_ptr<TerminalMarkdownStream> m_mdStream;
    QString m_mdRendered;
    qsizetype m_mdEmitted = 0;
};

// Entry point of the CLI mode; main() calls this when arguments are given.
int runCli(BuiltinToolProvider *builtinTools = nullptr);

} // namespace okapi
