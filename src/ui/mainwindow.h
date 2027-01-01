#pragma once

#include "core/backendregistry.h"
#include "core/builtinsettings.h"
#include "core/imagemessage.h"
#include "core/mcpmanager.h"
#include "core/mcpregistry.h"
#include "core/message.h"
#include "core/modeldefaults.h"
#include "core/prompttemplateregistry.h"
#include "core/shortcutregistry.h"
#include "core/sttregistry.h"
#include "core/systemprompt.h"
#include "core/ttsplayer.h"
#include "core/ttsregistry.h"
#include "core/uisettings.h"
#include "core/voiceinput.h"
#include "storage/chatdatabase.h"
#include "ui/builtinmanager.h"
#include "ui/modelpickerbutton.h"
#include <QDateTime>
#include <QPair>

#include <QAction>
#include <QHash>
#include <QLabel>
#include <QList>
#include <QListWidget>
#include <QMainWindow>
#include <QMenu>
#include <QMutex>
#include <QPushButton>
#include <QSet>
#include <QShortcut>
#include <QSplitter>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVector>
#include <functional>
#include <memory>

namespace Ui {
class MainWindow;
}

namespace okapi {

class BrowserView;
class ChatSession;
class ChatTitleGenerator;
class WebChatView;
class Composer;
class FollowUpPanel;
class IBackend;
class Sidebar;
class TopicPage;
class TopicsPage;

// One in-flight model turn per chat: chats run in parallel, so the backend
// instance and the streaming/tool-round bookkeeping live per session
// instead of as singletons in the main window.
struct StreamContext;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Test access to the current session, the new-chat path and the backend
    // registry (to seed backends in tests).
    [[nodiscard]] ChatSession *currentSession() const { return m_currentSession; }
    // For tests: whether all session metadata has been loaded (today's
    // sessions synchronously plus older ones streamed from the background
    // thread). Tests that seed older chats wait for this before asserting on
    // the sidebar or session list.
    [[nodiscard]] bool areAllSessionsLoaded() const {
        return m_sessionLoadOffset >= m_sessionTotalCount;
    }
    void startNewChat() { onNewChat(); }
    [[nodiscard]] BackendRegistry &registryForTest() { return m_registry; }
    [[nodiscard]] ShortcutRegistry &shortcutsForTest() { return m_shortcuts; }
    [[nodiscard]] PromptTemplateRegistry &promptTemplatesForTest() { return m_promptTemplates; }
    [[nodiscard]] QWidget *promptMenuForTest() const { return m_promptMenu; }
    [[nodiscard]] QMenu *promptTemplateMenuForTest() const { return m_promptTemplateMenu; }
    [[nodiscard]] QToolButton *promptTemplateButtonForTest() const {
        return m_promptTemplateToolButton;
    }
    void rebuildPromptTemplateMenuForTest() { rebuildPromptTemplateMenu(); }
    [[nodiscard]] ModelPickerButton *modelPickerForTest() const { return m_modelPicker; }
    [[nodiscard]] QAction *toggleSidebarButtonForTest() const { return m_toggleSidebarButton; }
    [[nodiscard]] QAction *toggleBrowserButtonForTest() const { return m_toggleBrowserButton; }
    [[nodiscard]] BuiltinSettings &builtinSettingsForTest() { return m_builtinSettings; }
    [[nodiscard]] BuiltinManager &builtinManagerForTest() { return m_builtinManager; }
    [[nodiscard]] FollowUpPanel *followUpPanelForTest() const { return m_followUpPanel; }
    [[nodiscard]] BrowserView *browserViewForTest() {
        return m_builtinManager.browserView(m_currentSession);
    }
    // Feeds a detection result for one backend directly, without network.
    void simulateModelsDetectedForTest(const QString &backendId, const QStringList &models) {
        onModelsDetected(backendId, models);
    }
    void requestDeleteSessionsForTest(const QList<QUuid> &ids) { onSessionDeleteRequested(ids); }
    void pinChatForTest(const QUuid &id, bool pin) { onSessionPinToggled(id, pin); }
    void restoreSessionsForTest(const QList<QUuid> &ids) { onSessionRestoreRequested(ids); }
    void permanentlyDeleteSessionsForTest(const QList<QUuid> &ids) {
        onSessionPermanentDeleteRequested(ids);
    }
    void renameSessionForTest(const QUuid &id, const QString &title) { renameSession(id, title); }
    void moveSessionToTopicForTest(const QUuid &id, const QString &topicId) {
        moveSessionToTopic(id, topicId);
    }
    void removeSessionFromTopicForTest(const QUuid &id) { moveSessionToTopic(id, QString()); }
    void dropSessionsForTest(const QList<QUuid> &ids, const QString &section,
                             const QString &topicId = {}) {
        onSessionsDropped(ids, section, topicId);
    }
    QString createTopicForTest(const QString &name) { return createTopic(name); }
    QString createTopicWithContextForTest(const QString &name, const QString &context,
                                          const QVector<ImageAttachment> &images,
                                          const QVector<FileAttachment> &files,
                                          const QVector<TopicDirectory> &directories,
                                          QString *error = nullptr) {
        return createTopic(name, context, images, files, directories, error);
    }
    void startNewChatInTopicForTest(const QString &topicId) { onTopicNewChatRequested(topicId); }
    void renameTopicForTest(const QString &topicId, const QString &name) {
        renameTopic(topicId, name);
    }
    void deleteTopicForTest(const QString &topicId) { deleteTopic(topicId); }
    [[nodiscard]] QVector<StoredTopic> topicsForTest() const { return m_topics; }
    void markUnreadForTest(const QUuid &id) { m_unreadSessions.insert(id); }
    [[nodiscard]] ChatSession *sessionForTest(const QUuid &id) const;
    void selectSessionForTest(const QUuid &id) { onSessionSelected(id); }
    void selectTopicForTest(const QString &topicId) { onTopicSelected(topicId); }
    [[nodiscard]] QString currentTopicIdForTest() const { return m_currentTopicId; }
    [[nodiscard]] TopicPage *topicPageForTest() const { return m_topicPage; }
    [[nodiscard]] TopicsPage *topicsPageForTest() const { return m_topicsPage; }
    [[nodiscard]] bool topicsOverviewActiveForTest() const { return m_topicsOverviewActive; }
    // Drives the streaming UI state of the current chat directly.
    void simulateStreamStartForTest();
    void simulateStreamFinishForTest();
    // Simulates a backend failing the current stream (assistant message gets
    // the error), and a late finished() for the same message afterwards.
    void simulateStreamErrorForTest(const QString &error, int httpStatus = 0);
    void simulateLateStreamFinishForTest();
    void simulateTransientStatusForTest(const QString &message, int timeoutMs = 10000) {
        showTransientStatus(message, timeoutMs);
    }
    void sendTextForTest(const QString &text) { onSend(text, {}, {}); }
    // Answers the current chat's last turn like a backend stream that
    // finished normally, so the cheap-default title generation runs without
    // network.
    void simulateFinishedAssistantTurnForTest(const QString &answer);
    // Backend factory of the cheap-default title requests; tests inject a
    // stub here so no request leaves the process.
    void setTitleBackendFactoryForTest(
        std::function<std::unique_ptr<IBackend>(const BackendConfig &)> factory) {
        m_titleBackendFactory = std::move(factory);
    }
    void startEditMessageForTest(const QUuid &id) {
        startEditMessage(id.toString(QUuid::WithoutBraces));
    }
    [[nodiscard]] bool isEditingMessageForTest() const { return !m_editingMessageId.isNull(); }
    // Simulates the backend requesting MCP tool calls on the current session.
    void simulateToolCallsForTest(const QVector<ToolCall> &calls) {
        if (!m_currentSession)
            return;
        onToolCallsRequested(ensureContextForTest(m_currentSession), QUuid::createUuid(), calls);
    }

protected:
    void showEvent(QShowEvent *event) override;

private slots:
    void onNewChat();
    // Shows/hides the chat-history sidebar (toolbar button and the
    // "toggleSidebar" shortcut); the visibility is persisted via
    // setSidebarVisible() so it survives restarts.
    void toggleSidebar();
    // The "focusSearch" shortcut: shows the sidebar when hidden and focuses
    // its search field (Ctrl+F by default).
    void focusSidebarSearch();
    void onSessionSelected(const QUuid &id);
    void onTopicSelected(const QString &topicId);
    void onTopicsOverviewSelected();
    // The sidebar's search field changed: runs the full-text search (chat
    // titles and message contents) in the database, pushes the matching
    // ids to the sidebar (which filters/highlights the tree) and forwards
    // the query to the chat view (which highlights matches in the shown
    // chat's content).
    void onSidebarSearchChanged(const QString &query);
    // Editing a user message: loads it into the composer; Send truncates the
    // history from that message on and resends, Cancel aborts.
    void startEditMessage(const QString &idString);
    void cancelEditMessage();
    // Prompt-template autocompletion popup above the composer (non-modal,
    // the composer keeps focus and keeps filtering while typing).
    void showPromptTemplateMenu();
    void onPromptFilterChanged(const QString &filter);
    // Toolbar dropdown ("Prompt Template"): rebuilt before each show with
    // the most recently used templates (up to 20) plus "New prompt
    // template"; picking an entry inserts it into the composer.
    void rebuildPromptTemplateMenu();
    void onPromptTemplateMenuTriggered(QAction *action);
    // Arrow up/down while the popup is open: move the selection through the
    // visible (non-filtered) entries, wrapping at both ends.
    void navigatePromptMenu(int delta);
    void confirmPromptMenu(int row = -1);
    void closePromptMenu();
    // Soft-deletes the given chats (moves them to the sidebar's "Deleted"
    // section) without a confirmation dialog, even when there are several.
    // Running and unread chats are never deleted.
    void onSessionDeleteRequested(const QList<QUuid> &ids);
    // Pins/unpins one chat (sidebar context menu). Pinning clears the
    // chat's topic (pin and topic are mutually exclusive).
    void onSessionPinToggled(const QUuid &id, bool pin);
    // Restores soft-deleted chats from the "Deleted" section back into the
    // date-based tree.
    void onSessionRestoreRequested(const QList<QUuid> &ids);
    // Permanently removes chats from the "Deleted" section (with
    // confirmation), including their messages.
    void onSessionPermanentDeleteRequested(const QList<QUuid> &ids);
    // Renames one chat: asks for the new title (context menu "Rename") and
    // applies it.
    void onSessionRenameRequested(const QUuid &id);
    // Regenerates the chat title with the configured "cheap default" model
    // after the first and the third assistant answer; a title the user set is
    // never touched (see ChatTitleGenerator).
    void maybeGenerateChatTitle(ChatSession *session);
    // Applies a generated title to the chat, unless the user renamed it while
    // the request was running.
    void applyGeneratedChatTitle(const QUuid &sessionId, const QString &title);
    // Drops a running title request of the chat (the chat is deleted).
    void cancelChatTitle(const QUuid &sessionId);
    // Moves one chat into a topic ("Move to topic" submenu) or out of its
    // topic (empty topicId, "Remove from topic").
    void onSessionMoveToTopicRequested(const QUuid &id, const QString &topicId);
    void onSessionRemoveFromTopicRequested(const QUuid &id);
    // Applies a drag&drop move of chats onto a sidebar section ("pinned",
    // "date", "deleted", "topics") or a specific topic (topicId set).
    void onSessionsDropped(const QList<QUuid> &ids, const QString &section, const QString &topicId);
    // Topic management (sidebar context menus on "Topic"/a topic).
    void onTopicCreateRequested();
    void onTopicNewChatRequested(const QString &topicId);
    void onTopicRenameRequested(const QString &topicId);
    void onTopicDeleteRequested(const QString &topicId);
    // Selects the next (direction 1) or previous (direction -1) chat of the
    // history in the sidebar's order, wrapping around at both ends.
    void cycleChat(int direction);
    void openSettings(const QString &pageId = {});
    void onSend(const QString &text, const QVector<ImageAttachment> &images = {},
                const QVector<FileAttachment> &files = {});
    // Sends the next queued follow-up message if no turn is running.
    void sendPendingIfIdle();
    void onStop();
    void onBackendChanged();
    void onModelSelected(const QString &backendId, const QString &model);
    void onModelsDetected(const QString &backendId, const QStringList &models);
    // Adds detected models to the picker's model list for the backend.
    void addModelsToPicker(const QString &backendId, const QStringList &models);
    void onToolCallsRequested(StreamContext *context, const QUuid &messageId,
                              const QVector<ToolCall> &toolCalls);
    // Marks the matching tool call finished and persists its status/result.
    void onToolResultReady(const QString &toolName, const QString &resultText, bool isError);
    void onBuiltinToolResultReady(const QUuid &sessionId, const QString &toolName,
                                  const QString &resultText, bool isError);
    void onMcpPermissionRequested(const QString &callKey, const QString &serverName,
                                  const QString &toolName, const QJsonObject &arguments);
    void onBuiltinToolsChanged();
    void onMcpToolsChanged();
    void onSpeakResponsesToggled();

private:
    void setupUi();
    // Applies and persists the sidebar visibility (ui/sidebarVisible in
    // okapi.conf) and keeps the toolbar button's checked state in sync.
    void setSidebarVisible(bool visible);
    void setBrowserVisible(bool visible);
    void syncBrowserToCurrentSession();
    [[nodiscard]] QJsonArray availableTools() const;
    // Turns the toolbar's promptTemplateButton action into a dropdown
    // button with the template menu (icon, popup mode, menu wiring).
    void setupPromptTemplateButton();
    void setupBrowserConnections();
    void setupConnections();
    // Creates the window-level QShortcut objects from the sequences in the
    // shortcut registry; reapplyShortcuts() re-creates them after changes.
    void createWindowShortcuts();
    // Re-creates the window shortcuts and the composer's dictate shortcut
    // from the current registry state and refreshes the tooltips.
    void reapplyShortcuts();
    // Pages the conversation one screen up (-1) or down (1); the scroll
    // shortcuts call this so they also work while the composer has the focus.
    void scrollChatByPage(int direction);
    // Chat-view signals: older-messages paging, link open/hover, file open.
    void setupChatViewConnections();
    // Wires the composer splitter (drag to resize, persist) and the
    // attachment-driven growth of the composer column.
    void setupComposerSplitter();
    // Sizes the composer column to the persisted base height plus the
    // attachment strip (chat area shrinks to make room for thumbnails).
    void applyComposerHeight();
    void onComposerSplitterMoved(int pos, int index);
    void connectContext(StreamContext *context);
    void onTokenReceived(StreamContext *context, const QUuid &messageId, const QString &text);
    void onReasoningReceived(StreamContext *context, const QUuid &messageId, const QString &text);
    void onStreamFinished(StreamContext *context, const QUuid &messageId);
    void onStreamFailed(StreamContext *context, const QUuid &messageId, const QString &error,
                        int httpStatus = 0);
    void createSession(const QString &backendId = {}, const QString &model = {},
                       const QString &topicId = {});
    [[nodiscard]] QString activeTopicId() const;
    // Moves a chat to the "Deleted" section (keeps it restorable).
    void softDeleteSession(const QUuid &id);
    // Applies a rename to a session and persists it (also used by tests).
    void renameSession(const QUuid &id, const QString &title);
    // Assigns a chat to a topic (empty topicId removes it from its topic);
    // moving into a topic clears the pin (mutually exclusive).
    void moveSessionToTopic(const QUuid &id, const QString &topicId);
    // Creates/renames/deletes a topic (context menus; the ForTest wrappers
    // above drive the same code paths). Returns the new topic's id.
    QString createTopic(const QString &name, const QString &context = {},
                        const QVector<ImageAttachment> &images = {},
                        const QVector<FileAttachment> &files = {},
                        const QVector<TopicDirectory> &directories = {}, QString *error = nullptr);
    void renameTopic(const QString &topicId, const QString &name);
    void deleteTopic(const QString &topicId);
    // Removes a chat completely (messages included) and cancels its turn.
    void deleteSession(const QUuid &id);
    // After the current chat was deleted/removed: selects the first
    // non-deleted chat, or starts a new chat when none is left.
    void selectFallbackSession();
    void refreshSidebar();
    void refreshBackendSelector();
    void refreshFrequentlyUsedModels();
    // Previously detected models for one backend (plus the persisted
    // last-selected model, which is kept even when the backend is offline).
    [[nodiscard]] QStringList knownModelsForBackend(const BackendConfig &config) const;
    // Last model the user picked for a backend; persisted in okapi.conf so
    // the selection survives restarts. Empty when never selected.
    [[nodiscard]] QString lastModelForBackend(const QString &backendId) const;
    // Signature of the config a backend's model list was detected with
    // (kind + base URL + API key); a mismatch means re-detection is required.
    [[nodiscard]] static QString detectionSignature(const BackendConfig &config);
    // Drops the cached detection of a backend whose config changed since the
    // last detection; returns true when stale state was removed.
    bool dropStaleDetectionIfReconfigured(const BackendConfig &config);
    void saveLastModelForBackend(const QString &backendId, const QString &model);
    void forgetLastModelForBackend(const QString &backendId);
    void updateEmptyState();
    [[nodiscard]] bool openDatabase();
    // Creates a ChatSession from a stored row and appends it to m_sessions.
    void appendSessionFromStored(const StoredSession &stored);
    // Dispatches a background thread that streams older session metadata
    // from the database into m_sessionLoadQueue.
    void loadRemainingSessions();
    // Applies session metadata batches queued by the background loader on
    // the UI thread. Called from the prefetch drain timer.
    void drainSessionLoadQueue();
    void loadBackendsFromDatabase();
    void loadSttSettingsFromDatabase();
    void loadSystemPrompt();
    void loadModelDefaults();
    void loadLastModels();
    void loadShortcuts();
    void loadUiSettings();
    void loadBuiltinSettings();
    void loadPromptTemplates();
    // Moves the prompt-template popup to the composer's caret anchor
    // (below the trigger line, flipped above the composer near the screen
    // bottom).
    void positionPromptMenu();
    void configureVoiceInput();
    void loadTtsSettingsFromDatabase();
    void configureTts();
    void loadMcpServersFromDatabase();
    void loadOlderMessages(ChatSession *session);
    void ensureFullHistoryLoaded(ChatSession *session);
    // Loads the newest message page of a chat on demand (first selection).
    void loadInitialMessages(ChatSession *session);
    // Background-prefetches the chats of today and yesterday after startup
    // so they open instantly, without reading them before the window shows.
    void prefetchRecentSessions();
    void prefetchSession(const QString &sessionId);
    // Applies prefetch results queued from worker threads on the UI thread.
    void drainPrefetchResults();
    void applyPrefetchedMessages(const QString &sessionId, const QVector<StoredMessage> &messages);
    void persistSession(ChatSession *session);
    // Per-chat composer drafts: the composer content belongs to the current
    // chat and unsent text is kept as a draft (persisted in the sessions
    // table so it survives restarts; chats with a draft get a
    // edit-entry icon in the sidebar).
    void onComposerTextChanged(const QString &text);
    // Stores the composer text as the current chat's draft and persists it.
    void saveCurrentDraft();
    // Loads the current chat's draft into the composer (on chat switch).
    void loadDraftIntoComposer();
    // Writes the current chat's draft to the database (debounced).
    void persistCurrentDraft();
    [[nodiscard]] QSet<QUuid> draftSessionIds() const;
    void persistMessageForSession(ChatSession *session, const Message &message);
    // Re-persists an assistant message so its current tool calls (status and
    // results) are stored.
    void persistToolCalls(ChatSession *session, const QUuid &messageId);
    void syncSessionToDatabase(ChatSession *session);
    [[nodiscard]] static QString messageContent(StreamContext *context, const QUuid &messageId);
    [[nodiscard]] double throughputFor(StreamContext *context, const QUuid &messageId);
    // Ends the turn of one chat: clears its streaming state, updates the UI
    // and schedules the context (with its backend) for deletion.
    void finalizeContext(StreamContext *context, const QString &statusMessage);
    void detectModels();
    // Runs the MCP tool-call loop for the chat: executes the requested
    // tools and re-sends the conversation until the model answers with text.
    void runToolCalls(StreamContext *context, const QUuid &assistantMessageId,
                      const QVector<ToolCall> &toolCalls);
    void continueAfterToolResults(StreamContext *context);
    void sendConversationAfterToolResults(StreamContext *context);
    void onFollowUpRequested(const QUuid &sessionId, const FollowUpRequest &request);
    void showFollowUpRequest(const QUuid &sessionId);
    void clearFollowUpRequest(const QUuid &sessionId);
    [[nodiscard]] int followUpPanelHeight() const;

    // Per-chat turn state (see StreamContext). A context exists while the
    // chat's model is streaming or running tools.
    [[nodiscard]] StreamContext *contextFor(const ChatSession *session) const;
    [[nodiscard]] StreamContext *ensureContext(ChatSession *session);
    [[nodiscard]] StreamContext *ensureContextForTest(ChatSession *session) {
        return ensureContext(session);
    }
    [[nodiscard]] bool contextAlive(const StreamContext *context) const;
    // Same check for callbacks (timers, session signals) that can outlive the
    // context: never dereferences it, so a deleted context is detected safely.
    [[nodiscard]] bool contextAliveFor(const QUuid &sessionId, const StreamContext *context) const;
    void destroyContext(StreamContext *context);
    // Cancels and drops the turn of one chat (stop button, deleted chat,
    // backend switch of that chat).
    void cancelContext(ChatSession *session);
    // Reflects the current chat's turn state in composer, stop button and
    // status bar, and pushes the running/unread badges to the sidebar.
    void updateStreamingUi();
    // Status bar priority: the base message ("Ready"/error from
    // finalizeContext(), "Generating…"/"Running MCP tools…" while busy) is
    // the lowest-priority fallback; transient messages (MCP logs, TTS, link
    // hovers, ...) are more specific and shown on top, falling back to the
    // base when they expire.
    void setStatusBase(const QString &message);
    void showTransientStatus(const QString &message, int timeoutMs = 0);
    void updateStatusBarMessage();
    // Marks the first running tool call with the given name (across all
    // chats) done/failed; returns whether one was found.
    [[nodiscard]] bool markRunningToolCallResult(const QString &toolName, const QString &resultText,
                                                 bool isError);
    [[nodiscard]] bool markRunningToolCallResultIn(ChatSession *session, const QString &toolName,
                                                   const QString &resultText, bool isError);
    void markChatUnread(const ChatSession *session);
    [[nodiscard]] QSet<QUuid> runningSessionIds() const;

    BackendRegistry m_registry;
    SttRegistry m_sttRegistry;
    TtsRegistry m_ttsRegistry;
    SystemPrompt m_systemPrompt;
    TtsPlayer m_ttsPlayer;
    VoiceInput m_voiceInput;
    McpRegistry m_mcpRegistry;
    McpManager m_mcpManager;
    BuiltinSettings m_builtinSettings;
    BuiltinManager m_builtinManager;
    ChatDatabase m_database;
    QVector<ChatSession *> m_sessions;
    // User-created topics (sidebar "Topic" section), mirrored in the
    // topics table.
    QVector<StoredTopic> m_topics;
    ChatSession *m_currentSession = nullptr;
    QString m_currentTopicId;
    bool m_topicsOverviewActive = false;
    QHash<QUuid, bool> m_browserVisibility;
    QHash<QUuid, FollowUpRequest> m_followUpRequests;
    // One in-flight model turn per chat, keyed by session id: chats run in
    // parallel and switching chats never interrupts a running one.
    QHash<QUuid, StreamContext *> m_streams;
    // Chats that produced assistant output the user has not seen yet.
    QSet<QUuid> m_unreadSessions;
    // The context whose tool call is currently being executed; permission
    // requests are emitted synchronously from executeToolCall, so the
    // context is read at the start of onMcpPermissionRequested.
    StreamContext *m_toolContext = nullptr;
    // One in-flight model detection per backend id.
    QHash<QString, IBackend *> m_detectors;
    QSet<QString> m_pendingDetection;
    bool m_loadingOlder = false;
    // Models detected per backend id (survives session switches).
    QHash<QString, QStringList> m_detectedModels;
    // Config signature per backend id at the time its models were detected.
    QHash<QString, QString> m_detectionSignatures;
    // Last model selected per backend id, loaded from/saved to okapi.conf.
    QHash<QString, QString> m_lastModels;
    // One title generator per chat, so the cheap-default titles of parallel
    // chats are requested independently.
    QHash<QUuid, ChatTitleGenerator *> m_titleGenerators;
    // Creates the backend of a title request; empty means createBackend().
    std::function<std::unique_ptr<IBackend>(const BackendConfig &)> m_titleBackendFactory;
    QString m_dictatedText;
    // Messages typed while a turn was still running; sent in order once the
    // current turn finishes (the composer stays editable while streaming).
    struct PendingMessage {
        QString text;
        QVector<ImageAttachment> images;
        QVector<FileAttachment> files;
    };
    QVector<PendingMessage> m_pendingMessages;
    // Configurable keyboard shortcuts (loaded from okapi.conf) and the
    // QShortcut objects currently bound to them.
    ShortcutRegistry m_shortcuts;
    QList<QShortcut *> m_windowShortcuts;
    // General UI settings (Settings > General > User Interface).
    UiSettings m_uiSettings;
    // Default models (Settings > Models > Defaults): GUI default for new
    // chats, CLI default, cheap default.
    ModelDefaults m_modelDefaults;
    // Effective dark mode after applyTheme() (drives the web chat view).
    bool m_darkMode = false;
    // Prompt templates (Settings > General > Prompt Templates).
    PromptTemplateRegistry m_promptTemplates;
    // Autocompletion popup (frameless top-level above the composer).
    // The whole main-window layout is loaded from ui/mainwindow.ui
    // (AUTOUIC); the m_* widget members below are assigned from it.
    std::unique_ptr<Ui::MainWindow> m_ui;

    QWidget *m_promptMenu = nullptr;
    QListWidget *m_promptMenuList = nullptr;

    Sidebar *m_sidebar = nullptr;
    WebChatView *m_chatView = nullptr;
    TopicPage *m_topicPage = nullptr;
    TopicsPage *m_topicsPage = nullptr;
    Composer *m_composer = nullptr;
    FollowUpPanel *m_followUpPanel = nullptr;
    // Vertical splitter between chat area and composer column.
    QSplitter *m_rightSplitter = nullptr;
    QWidget *m_composerColumn = nullptr;
    QToolBar *m_toolBar = nullptr;
    // Toolbar entries are QActions in the .ui (Designer drops widget children
    // of a QToolBar on save); the toolbar instantiates the buttons for them.
    QAction *m_newChatButton = nullptr;
    QAction *m_toggleSidebarButton = nullptr;
    QAction *m_toggleBrowserButton = nullptr;
    QAction *m_promptTemplateButton = nullptr;
    QAction *m_settingsButton = nullptr;
    // The toolbar instantiates a QToolButton for each action; the dropdown
    // button is that widget, with the template menu attached.
    QToolButton *m_promptTemplateToolButton = nullptr;
    QMenu *m_promptTemplateMenu = nullptr;
    ModelPickerButton *m_modelPicker = nullptr;
    QPushButton *m_sendButton = nullptr;
    QPushButton *m_stopButton = nullptr;
    QPushButton *m_cancelEditButton = nullptr;
    // The user message currently being edited (null uuid when not editing).
    QUuid m_editingMessageId;
    QToolButton *m_speakButton = nullptr;
    QLabel *m_statusLabel = nullptr;
    QLabel *m_emptyLabel = nullptr;
    QLabel *m_builtinStatusLabel = nullptr;
    QLabel *m_mcpStatusLabel = nullptr;
    // One finished background history prefetch, waiting to be applied.
    struct PrefetchResult {
        QString sessionId;
        QVector<StoredMessage> messages;
    };
    // Shared with the thread-pool workers so they can queue results without
    // touching this window (which may already be destroyed by then).
    struct PrefetchQueue {
        QMutex mutex;
        QVector<PrefetchResult> results;
    };
    std::shared_ptr<PrefetchQueue> m_prefetchQueue = std::make_shared<PrefetchQueue>();
    QTimer *m_prefetchDrainTimer = nullptr;
    // One batch of session metadata rows loaded by a background thread,
    // waiting to be turned into ChatSession objects on the UI thread.
    struct SessionBatchResult {
        QVector<StoredSession> sessions;
    };
    // Shared with the thread-pool worker that streams session metadata from
    // the database; the worker never touches this window.
    struct SessionLoadQueue {
        QMutex mutex;
        QVector<SessionBatchResult> batches;
        bool done = false;
    };
    std::shared_ptr<SessionLoadQueue> m_sessionLoadQueue = std::make_shared<SessionLoadQueue>();
    // Pagination state: openDatabase() loads today's sessions synchronously,
    // then a background thread streams older ones into m_sessionLoadQueue.
    int m_sessionLoadOffset = 0;
    int m_sessionTotalCount = 0;
    QString m_statusBase;
    QString m_transientStatus;
    QTimer *m_transientStatusTimer = nullptr;
    // Debounces persisting the current chat's composer draft to the database.
    QTimer *m_draftSaveTimer = nullptr;
    // The sidebar's current chat-search query (empty when no search is
    // active); re-applied on every sidebar refresh so newly arrived
    // messages are searched too.
    QString m_searchQuery;
    // Guards loadDraftIntoComposer() against the textChanged signal it causes.
    bool m_loadingDraft = false;
};

} // namespace okapi
