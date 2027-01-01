#include "backends/ibackend.h"
#include "core/apppaths.h"
#include "core/backendconfig.h"
#include "core/backendregistry.h"
#include "core/chatsession.h"
#include "core/mathtool.h"
#include "core/modeldefaults.h"
#include "core/searchtool.h"
#include "storage/chatdatabase.h"
#include "ui/browserview.h"
#include "ui/composer.h"
#include "ui/followuppanel.h"
#include "ui/mainwindow.h"
#include "ui/settingsdialog.h"
#include "ui/sidebar.h"
#include "ui/theme.h"
#include "ui/topicpage.h"
#include "ui/topicspage.h"
#include "ui/webchatview.h"

#include <QAction>
#include <QApplication>
#include <QCommandLinkButton>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QPalette>
#include <QPlainTextEdit>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QtTest>

using namespace okapi;

namespace {

class ScopedEnvVar {
public:
    ScopedEnvVar(const char *name, const QByteArray &value)
        : m_name(name), m_previous(qgetenv(name)) {
        qputenv(m_name, value);
    }
    ~ScopedEnvVar() { qputenv(m_name, m_previous); }

private:
    QByteArray m_name;
    QByteArray m_previous;
};

// Whether the sidebar tree still lists the session with the given id. (All
// MainWindow instances of the test process share one temp database, so
// counting items would include sessions of earlier tests; assert on the
// specific ids instead.)
// Finds the sidebar tree item of a chat by its session-id role (findItems
// would match the display text instead). Chats live at different depths
// (Pinned/Deleted directly, date groups nested under "Date").
QTreeWidgetItem *findSessionItem(QTreeWidget *tree, const QUuid &id) {
    const QString idString = id.toString();
    const std::function<QTreeWidgetItem *(QTreeWidgetItem *)> find =
        [&](QTreeWidgetItem *parent) -> QTreeWidgetItem * {
        for (int i = 0; i < parent->childCount(); ++i) {
            auto *child = parent->child(i);
            if (child->data(0, Qt::UserRole).toString() == idString)
                return child;
            if (auto *nested = find(child))
                return nested;
        }
        return nullptr;
    };
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        if (auto *item = find(tree->topLevelItem(i)))
            return item;
    }
    return nullptr;
}

// Waits until the status bar shows the expected message. The transitions are
// driven by a QTimer, and on a loaded CI runner the timer fires much later than
// its interval, so fixed sleeps (e.g. QTest::qWait(150) for a 50 ms transient)
// made the test flaky.
bool waitForStatusMessage(QStatusBar *statusBar, const QString &expected, int timeoutMs = 10000) {
    return QTest::qWaitFor(
        [statusBar, expected]() { return statusBar->currentMessage() == expected; }, timeoutMs);
}

// Waits until all session metadata has been loaded: today's sessions are
// read synchronously at startup, older ones stream in from a background
// thread and are applied by the drain timer. Tests that seed older chats or
// assert on the full session list must wait for this before checking.
bool waitForAllSessionsLoaded(MainWindow &window, int timeoutMs = 10000) {
    return QTest::qWaitFor([&window]() { return window.areAllSessionsLoaded(); }, timeoutMs);
}

bool sidebarHasSession(MainWindow &window, const QUuid &id) {
    auto *tree = window.findChild<QTreeWidget *>();
    return tree && findSessionItem(tree, id) != nullptr;
}

// The sidebar section ("pinned"/"date"/"topics"/"deleted") the session is
// currently listed in, or empty when the chat is not in the tree at all.
QString sidebarSectionOf(MainWindow &window, const QUuid &id) {
    auto *tree = window.findChild<QTreeWidget *>();
    if (!tree)
        return {};
    const auto *item = findSessionItem(tree, id);
    if (!item)
        return {};
    for (const auto *p = item; p; p = p->parent()) {
        const QString section = p->data(0, Qt::UserRole + 2).toString();
        if (!section.isEmpty() && section != QLatin1String("time"))
            return section;
    }
    return {};
}

// The topic the session is currently listed under in the sidebar's "Topic"
// section (empty when the chat is not in a topic).
QString sidebarTopicOf(MainWindow &window, const QUuid &id) {
    auto *tree = window.findChild<QTreeWidget *>();
    if (!tree)
        return {};
    const auto *item = findSessionItem(tree, id);
    if (!item)
        return {};
    for (const auto *p = item->parent(); p; p = p->parent()) {
        const QString topic = p->data(0, Qt::UserRole + 4).toString();
        if (!topic.isEmpty())
            return topic;
    }
    return {};
}

// A top-level sidebar section by its key ("pinned"/"date"/"topics"/"deleted").
QTreeWidgetItem *sectionItem(QTreeWidget *tree, const QString &key) {
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto *item = tree->topLevelItem(i);
        if (item->data(0, Qt::UserRole).toString() == key)
            return item;
    }
    return nullptr;
}

// A topic item under the "Topic" section, by its topic id.
QTreeWidgetItem *topicItem(QTreeWidget *tree, const QString &topicId) {
    const auto items =
        tree->findItems(QStringLiteral("*"), Qt::MatchWildcard | Qt::MatchRecursive, 0);
    for (auto *item : items) {
        if (item->data(0, Qt::UserRole + 1).toBool() &&
            item->data(0, Qt::UserRole + 4).toString() == topicId)
            return item;
    }
    return nullptr;
}

// Clicks the given button of the modal confirmation dialog that
// onSessionDeleteRequested shows for multi-delete; the timer fires inside
// the dialog's nested event loop.
void clickModalButton(QMessageBox::StandardButton button) {
    QTimer::singleShot(0, [button]() {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        QVERIFY(box);
        auto *b = box->button(button);
        QVERIFY(b);
        b->click();
    });
}

// Number of tools the add-on providers (math and search) contribute for the
// given settings. Ask the providers themselves so the expectation stays correct
// when their tools change or a provider is unavailable (then it contributes
// nothing).
int addOnToolCount(BuiltinSettings *settings) {
    MathToolProvider mathProvider(settings);
    SearchToolProvider searchProvider(settings);
    return static_cast<int>(mathProvider.availableTools().size() +
                            searchProvider.availableTools().size());
}

// Expected status-bar text for the given built-in tool count, mirroring
// MainWindow::onBuiltinToolsChanged.
QString builtinStatusText(int count) {
    return count > 0 ? QStringLiteral("Built-in: %1 tool(s)").arg(count)
                     : QStringLiteral("Built-in: no tools");
}

} // namespace

// MainWindow writes okapi.conf/okapi.sqlite under the app config/data dirs;
// redirect them into a temp dir so the test does not touch real settings.
class TestMainWindow : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void newChatKeepsCurrentBackendAndModel();
    void newChatUsesConfiguredDefaultModel();
    void switchingToNewBackendDoesNotLeakOldModel();
    void reconfiguredBackendDropsStaleDetectedModels();
    void frequentlyUsedModelsRefreshWhenPickerOpens();
    void streamErrorSurvivesLateFinished();
    void transientStatusFallsBackToGenerating();
    void toolCallFailureAppendsToolMessageWithoutCrashing();
    void followUpToolPausesAndSelectionSendsUserMessage();
    void followUpPanelIsPerChatAndHidesForTypedMessage();
    void followUpCloseButtonDismissesRequest();
    void keyboardShortcuts();
    void reboundShortcutFiresImmediately();
    void scrollShortcutsPageTheChatView();
    void newChatFocusesInput();
    void f9TogglesSidebar();
    void sidebarToggleButtonPersistsVisibilityAcrossRestart();
    void builtinToolCountAppearsInStatusBar();
    void browserToggleControlsSplitViewAndCloseButton();
    void ctrlTabCyclesChats();
    void deleteSingleChatWithoutConfirmation();
    void deleteMultipleChatsWithoutConfirmation();
    void unreadChatIsNotDeleted();
    void statusBarShowsReadyAfterStreamFinishes();
    void followUpQueuedWhileStreaming();
    void editMessageTruncatesHistoryOnSend();
    void composerInsertTemplateAppendsTextAndAttachments();
    void promptMenuFiltersAndEnterConfirms();
    void promptMenuIsToolWindowSoItStaysOutOfTheTaskbar();
    void composerFollowsDarkPalette();
    void promptMenuOpensAtCaretAnchor();
    void promptMenuArrowKeysNavigateVisibleEntries();
    void promptTemplateToolbarMenuListsRecentFirstAndInserts();
    void promptTemplateToolbarMenuCapsAtTwentyPlusNewEntry();
    void promptTemplateToolbarMenuNewEntryOpensPromptTemplatesPage();
    void startupShowsNewChatAndLoadsOldChatsOnDemand();
    void recentChatsArePrefetchedInBackground();
    void sendLoadsFullHistoryBeforeInjectingSystemPrompt();
    void composerDraftIsPerChatAndRestoredOnSwitch();
    void composerDraftSurvivesRestart();
    void pinChatMovesItToPinnedSection();
    void restoreAndPermanentDeleteFromDeletedSection();
    void chatsDeletedOver30DaysAgoArePurgedOnStartup();
    void topicCreateRenameDeleteInSidebar();
    void topicsOverviewListsOpensCreatesAndDeletes();
    void topicPageSelectionAndNewChatInheritance();
    void topicDialogDataPersistsAndContextMenuChatUsesTarget();
    void topicChatsTabOpensChatsAndStartsNewChat();
    void topicContextIsInjectedIntoGuiModelCalls();
    void topicAssignmentIsPersisted();
    void moveChatToTopicAndRemoveFromTopic();
    void pinAndTopicAreMutuallyExclusive();
    void renameChatUpdatesSidebar();
    void dragAndDropMovesChatsBetweenSectionsAndTopics();
    void deletedSectionNotExpandedAfterDelete();
    void sidebarSearchFiltersChatsByTitleAndContent();
    void chatCycleRespectsSidebarSearchFilter();
    void ctrlFShowsSidebarAndFocusesSearch();
    void dragAndDropIntoTopicKeepsChatVisible();
    void cheapDefaultModelNamesTheChat();
    void cheapDefaultModelKeepsUserTitle();
    void noCheapDefaultModelLeavesTheTitleAlone();

private:
    QTemporaryDir m_home;
};

void TestMainWindow::initTestCase() {
    QVERIFY(m_home.isValid());
    // Redirect config and data into a per-process temp dir. Test mode is
    // deliberately NOT enabled: it forces the shared ~/.qttest paths and
    // would ignore these variables, letting sessions and backends leak
    // between test runs (and processes) and making order-dependent tests
    // flaky.
    qputenv("XDG_CONFIG_HOME", (m_home.path() + QStringLiteral("/.config")).toUtf8());
    qputenv("XDG_DATA_HOME", (m_home.path() + QStringLiteral("/.local/share")).toUtf8());
}

void TestMainWindow::newChatKeepsCurrentBackendAndModel() {
    MainWindow window;
    window.show();

    // Seed two backends: Mistral first (so the initial session lands on it),
    // Ollama second.
    auto &registry = window.registryForTest();
    auto &mistral = registry.add(QStringLiteral("Mistral AI"), BackendKind::Mistral);
    auto &ollama = registry.add(QStringLiteral("Ollama"), BackendKind::Ollama);
    registry.save();

    // The window created an initial session on startup; make sure it is the
    // first enabled backend, then simulate the user switching to Ollama and
    // picking one of its models.
    ChatSession *initial = window.currentSession();
    QVERIFY(initial);
    initial->setBackendId(ollama.id.toString());
    initial->setModel(QStringLiteral("llama3.2"));

    // "New chat" must continue with the same backend and model, not fall
    // back to the first backend (Mistral) or its persisted model.
    window.startNewChat();
    ChatSession *next = window.currentSession();
    QVERIFY(next);
    QVERIFY(next != initial);
    QCOMPARE(next->backendId(), ollama.id.toString());
    QCOMPARE(next->model(), QStringLiteral("llama3.2"));
    Q_UNUSED(mistral);
}

// A default model configured in Settings > Models > Defaults is used for
// every chat started in the GUI: the chat the window opens on startup and
// the ones started with the "New chat" action.
void TestMainWindow::newChatUsesConfiguredDefaultModel() {
    QString defaultBackendId;
    QString otherBackendId;
    {
        MainWindow window;
        window.show();
        auto &registry = window.registryForTest();
        defaultBackendId =
            registry.add(QStringLiteral("Default backend"), BackendKind::Ollama).id.toString();
        otherBackendId =
            registry.add(QStringLiteral("Other backend"), BackendKind::Ollama).id.toString();
        registry.save();
    }

    // Persist the default the way the Defaults settings page does, before a
    // window reads okapi.conf.
    ModelDefaults defaults;
    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    defaults.load(settings);
    defaults.setDefaultModel(
        {.backendId = defaultBackendId, .model = QStringLiteral("default-model")});
    defaults.save(settings);
    settings.sync();

    {
        MainWindow window;
        window.show();

        ChatSession *initial = window.currentSession();
        QVERIFY(initial);
        QCOMPARE(initial->backendId(), defaultBackendId);
        QCOMPARE(initial->model(), QStringLiteral("default-model"));

        // A chat switched to another backend and model must not leak that
        // selection into the next new chat.
        initial->setBackendId(otherBackendId);
        initial->setModel(QStringLiteral("other-model"));
        window.startNewChat();
        ChatSession *next = window.currentSession();
        QVERIFY(next);
        QVERIFY(next != initial);
        QCOMPARE(next->backendId(), defaultBackendId);
        QCOMPARE(next->model(), QStringLiteral("default-model"));
    }

    // Leave no default behind: later tests share this okapi.conf.
    defaults.setDefaultModel({});
    defaults.save(settings);
    settings.sync();
}

// Regression test: switching to a newly configured backend must not show the
// previous backend's model under the new backend. The session kept the old
// model while its backendId changed, and the picker then appended that
// foreign model to the new backend's model list.
void TestMainWindow::switchingToNewBackendDoesNotLeakOldModel() {
    MainWindow window;
    window.show();

    auto &registry = window.registryForTest();
    const QString ollamaId =
        registry.add(QStringLiteral("Ollama"), BackendKind::Ollama).id.toString();
    const QString freshId =
        registry.add(QStringLiteral("Fresh backend"), BackendKind::Ollama).id.toString();
    registry.save();

    ChatSession *session = window.currentSession();
    QVERIFY(session);
    session->setBackendId(ollamaId);
    session->setModel(QStringLiteral("llama3.2"));

    // Switch the chat to the new backend the way the picker menu does.
    auto *picker = window.modelPickerForTest();
    if (!picker)
        QFAIL("model picker not available");
    auto *menu = picker->menu();
    if (!menu)
        QFAIL("picker menu not built");
    QAction *freshAction = nullptr;
    for (auto *action : menu->actions()) {
        if (action->text() == QStringLiteral("Fresh backend"))
            freshAction = action;
    }
    if (!freshAction)
        QFAIL("backend action not found in picker menu");
    freshAction->trigger();

    // The session must no longer carry the old backend's model...
    QCOMPARE(session->backendId(), freshId);
    QVERIFY(session->model().isEmpty());
    // ...and the new backend's model list must not contain it, even after a
    // selector rebuild (e.g. when model detection for it completes).
    window.selectSessionForTest(session->id());
    const QStringList freshModels = picker->backendModels().value(freshId);
    QVERIFY(!freshModels.contains(QStringLiteral("llama3.2")));
    QVERIFY(picker->currentModel().isEmpty() || freshModels.contains(picker->currentModel()));
}

// Regression test: when a backend's configuration changes after its models
// were detected (e.g. a newly added backend is first probed with the default
// URL and only then edited), the stale model list must be dropped so the
// backend is queried again with the new config. Otherwise the picker keeps
// showing the previously configured backend's models until an app restart.
void TestMainWindow::reconfiguredBackendDropsStaleDetectedModels() {
    MainWindow window;
    window.show();

    auto &registry = window.registryForTest();
    registry.add(QStringLiteral("Ollama"), BackendKind::Ollama);
    const QString freshId =
        registry.add(QStringLiteral("New backend"), BackendKind::Ollama).id.toString();
    registry.save();
    auto *picker = window.modelPickerForTest();
    if (!picker)
        QFAIL("model picker not available");

    // A detection for the new backend completes (with whatever the backend
    // answered while it still had the default config).
    window.simulateModelsDetectedForTest(freshId, {QStringLiteral("stale-model")});
    QVERIFY(picker->backendModels().value(freshId).contains(QStringLiteral("stale-model")));

    // The user reconfigures the backend (different URL), as the settings page
    // signals via BackendRegistry::changed.
    auto *config = registry.find(QUuid(freshId));
    if (!config)
        QFAIL("backend not found in registry");
    config->baseUrl = QStringLiteral("http://127.0.0.1:59999");
    registry.save();
    emit registry.changed();

    // The stale list must be gone from the picker...
    QVERIFY(!picker->backendModels().value(freshId).contains(QStringLiteral("stale-model")));
    // ...and a fresh detection result replaces it.
    window.simulateModelsDetectedForTest(freshId, {QStringLiteral("fresh-model")});
    QCOMPARE(picker->backendModels().value(freshId), QStringList{QStringLiteral("fresh-model")});
}

void TestMainWindow::frequentlyUsedModelsRefreshWhenPickerOpens() {
    QTemporaryDir isolated;
    QVERIFY(isolated.isValid());
    ScopedEnvVar configPath("XDG_CONFIG_HOME",
                            (isolated.path() + QStringLiteral("/.config")).toUtf8());
    ScopedEnvVar dataPath("XDG_DATA_HOME",
                          (isolated.path() + QStringLiteral("/.local/share")).toUtf8());
    BackendConfig backend;
    backend.name = QStringLiteral("Frequent backend");
    backend.kind = BackendKind::Ollama;
    const QDateTime base = QDateTime::currentDateTime();
    const auto seed = [](ChatDatabase &db, const BackendConfig &config, const QString &model,
                         const QDateTime &activity) {
        ChatSession session(QStringLiteral("Chat"), config.id.toString());
        session.setModel(model);
        session.setCreatedAt(activity);
        session.setLastActivityAt(activity);
        QVERIFY2(db.insertSession(session), db.lastError().toUtf8().constData());
    };
    {
        ChatDatabase db;
        QVERIFY2(db.open(defaultDatabasePath()), db.lastError().toUtf8().constData());
        db.insertBackend(backend);
        seed(db, backend, QStringLiteral("alpha"), base.addSecs(1));
        seed(db, backend, QStringLiteral("alpha"), base.addSecs(2));
        seed(db, backend, QStringLiteral("beta"), base.addSecs(3));
    }

    MainWindow window;
    auto *picker = window.modelPickerForTest();
    QVERIFY(picker);
    QCOMPARE(picker->frequentlyUsedModels().size(), 2);
    QCOMPARE(picker->frequentlyUsedModels().at(0).first, backend.id.toString());
    QCOMPARE(picker->frequentlyUsedModels().at(0).second, QStringLiteral("alpha"));
    QCOMPARE(picker->frequentlyUsedModels().at(1).second, QStringLiteral("beta"));
    QCOMPARE(picker->menu()->actions().constFirst()->text(), QStringLiteral("Frequently Used"));

    {
        ChatDatabase db;
        QVERIFY2(db.open(defaultDatabasePath()), db.lastError().toUtf8().constData());
        seed(db, backend, QStringLiteral("beta"), base.addSecs(10));
        seed(db, backend, QStringLiteral("beta"), base.addSecs(11));
    }
    QVERIFY(QMetaObject::invokeMethod(picker, "menuAboutToBeShown", Qt::DirectConnection));
    QCOMPARE(picker->frequentlyUsedModels().size(), 2);
    QCOMPARE(picker->frequentlyUsedModels().at(0).second, QStringLiteral("beta"));
    QCOMPARE(picker->frequentlyUsedModels().at(1).second, QStringLiteral("alpha"));

    QAction *frequentAction = picker->menu()->actions().constFirst();
    QVERIFY(frequentAction->menu());
    QCOMPARE(frequentAction->menu()->actions().size(), 2);
    QCOMPARE(frequentAction->menu()->actions().constFirst()->text(),
             QStringLiteral("Frequent backend | beta"));
    frequentAction->menu()->actions().constFirst()->trigger();
    QVERIFY(window.currentSession());
    QCOMPARE(window.currentSession()->backendId(), backend.id.toString());
    QCOMPARE(window.currentSession()->model(), QStringLiteral("beta"));
    ChatDatabase db;
    QVERIFY2(db.open(defaultDatabasePath()), db.lastError().toUtf8().constData());
    QCOMPARE(db.sessionModel(window.currentSession()->id().toString(QUuid::WithoutBraces)),
             QStringLiteral("beta"));
}

// Regression test: when a backend reports failed() and then a late
// finished() for the same message (as SseClient emitted after an HTTP error),
// the error must stay visible in the chat instead of being cleared to an
// empty "Ready" turn.
void TestMainWindow::streamErrorSurvivesLateFinished() {
    MainWindow window;
    window.show();
    auto &registry = window.registryForTest();
    registry.add(QStringLiteral("Ollama"), BackendKind::Ollama);
    registry.save();
    window.startNewChat();
    ChatSession *session = window.currentSession();
    QVERIFY(session);

    window.simulateStreamErrorForTest(
        QStringLiteral("Your prepayment credits are depleted. See https://ai.google.dev/billing"),
        402);
    window.simulateLateStreamFinishForTest();
    // Let the deferred context deletion (singleShot(0)) run.
    QTest::qWait(20);

    bool checked = false;
    for (const auto &message : session->messages()) {
        if (message.role == Role::Assistant) {
            QVERIFY(message.error.contains(QStringLiteral("credits are depleted")));
            QVERIFY(!message.streaming);
            checked = true;
        }
    }
    QVERIFY(checked);
    // The status bar shows only the error class + HTTP status, not the full
    // server message (that goes to the error dialog).
    auto *statusBar = window.findChild<QStatusBar *>();
    QVERIFY(statusBar);
    QCOMPARE(statusBar->currentMessage(), QStringLiteral("Client error: HTTP 402"));
    const auto errorDialogs = window.findChildren<QMessageBox *>();
    QVERIFY(!errorDialogs.isEmpty());
    QCOMPARE(errorDialogs.constLast()->text(),
             QStringLiteral("Your prepayment credits are depleted. See "
                            "<a href=\"https://ai.google.dev/billing\">"
                            "https://ai.google.dev/billing</a>"));
}

// Regression test: while a turn is streaming, transient status messages
// (MCP logs, TTS, link hovers, ...) must not overwrite "Generating…" in the
// status bar — the sidebar spinner is the source of truth.
void TestMainWindow::transientStatusFallsBackToGenerating() {
    MainWindow window;
    window.show();
    auto &registry = window.registryForTest();
    registry.add(QStringLiteral("Ollama"), BackendKind::Ollama);
    registry.save();
    window.startNewChat();
    QVERIFY(window.currentSession());
    auto *statusBar = window.findChild<QStatusBar *>();
    QVERIFY(statusBar);

    window.simulateStreamStartForTest();
    QCOMPARE(statusBar->currentMessage(), QStringLiteral("Generating\u2026"));

    // A more specific transient message wins while busy…
    window.simulateTransientStatusForTest(QStringLiteral("MCP: 2 tool(s)"), 50);
    QCOMPARE(statusBar->currentMessage(), QStringLiteral("MCP: 2 tool(s)"));
    // …but when it expires, the lowest-priority base ("Generating…") returns.
    QVERIFY2(waitForStatusMessage(statusBar, QStringLiteral("Generating\u2026")),
             qPrintable(statusBar->currentMessage()));

    window.simulateStreamFinishForTest();
    QVERIFY2(waitForStatusMessage(statusBar, QStringLiteral("Ready")),
             qPrintable(statusBar->currentMessage()));

    // Not busy: base is "Ready"; a transient overrides it and falls back.
    window.simulateTransientStatusForTest(QStringLiteral("MCP: 2 tool(s)"), 50);
    QCOMPARE(statusBar->currentMessage(), QStringLiteral("MCP: 2 tool(s)"));
    QVERIFY2(waitForStatusMessage(statusBar, QStringLiteral("Ready")),
             qPrintable(statusBar->currentMessage()));
}

// Regression test: a synchronously failing MCP tool call (unknown tool, no
// server connected) appends a Role::Tool message from within the tool-call
// handling. The continuation must be deferred to the event loop so the
// backend object is never destroyed while its toolCallsRequested signal is
// still being delivered (that use-after-free crashed the app with
// "free(): invalid next size" / "invalid type id").
void TestMainWindow::toolCallFailureAppendsToolMessageWithoutCrashing() {
    MainWindow window;
    window.show();
    ChatSession *session = window.currentSession();
    QVERIFY(session);

    ToolCall call;
    call.id = QStringLiteral("call_1");
    call.name = QStringLiteral("no_such_server__no_such_tool");
    window.simulateToolCallsForTest({call});

    // The failure is reported synchronously as a tool message.
    bool sawToolMessage = false;
    for (const auto &message : session->messages()) {
        if (message.role == Role::Tool && message.toolCallId == call.id)
            sawToolMessage = true;
    }
    QVERIFY(sawToolMessage);

    // Let the deferred continuation run; must not crash or hang.
    QTest::qWait(100);
    QVERIFY(window.currentSession() == session);
}

void TestMainWindow::followUpToolPausesAndSelectionSendsUserMessage() {
    MainWindow window;
    window.show();
    auto &registry = window.registryForTest();
    const QString backendId =
        registry.add(QStringLiteral("Ollama"), BackendKind::Ollama).id.toString();
    registry.save();
    window.startNewChat();
    ChatSession *session = window.currentSession();
    QVERIFY(session);
    session->setBackendId(backendId);
    session->setModel(QStringLiteral("mock-model"));
    auto *panel = window.followUpPanelForTest();
    auto *composer = window.findChild<Composer *>();
    QVERIFY(panel);
    QVERIFY(composer);
    QVERIFY(panel->isHidden());

    ToolCall call;
    call.id = QStringLiteral("call-follow-up");
    call.name = QStringLiteral("builtin__follow_up");
    call.arguments = QJsonObject{
        {QStringLiteral("question"), QStringLiteral("Continue?")},
        {QStringLiteral("options"),
         QJsonArray{
             QJsonObject{{QStringLiteral("heading"), QStringLiteral("Yes")},
                         {QStringLiteral("text"), QStringLiteral("Yes, continue")}},
             QJsonObject{{QStringLiteral("heading"), QStringLiteral("No")},
                         {QStringLiteral("text"), QStringLiteral("No, stop")}},
         }},
    };
    window.simulateToolCallsForTest({call});

    QVERIFY(panel->isVisible());
    QCOMPARE(panel->findChildren<QCommandLinkButton *>().size(), 2);
    QVERIFY(panel->y() < composer->y());
    const qsizetype waitingMessageCount = session->messages().size();
    QTest::qWait(100);
    QCOMPARE(session->messages().size(), waitingMessageCount);
    QVERIFY(panel->isVisible());
    QVERIFY(!composer->isBusy());

    auto *answer = panel->findChild<QCommandLinkButton *>(QStringLiteral("followUpOption0"));
    QVERIFY(answer);
    QVERIFY(answer->text().contains(QStringLiteral("Ctrl + 1")));
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    composer->focusInput();
    QWidget *focusWidget = QApplication::focusWidget();
    QVERIFY(focusWidget);
    QTest::keyClick(focusWidget, Qt::Key_1, Qt::ControlModifier);
    QVERIFY(panel->isHidden());
    qsizetype toolIndex = -1;
    qsizetype userIndex = -1;
    for (qsizetype i = 0; i < session->messages().size(); ++i) {
        const Message &message = session->messages().at(i);
        if (message.role == Role::Tool && message.toolCallId == call.id)
            toolIndex = i;
        if (message.role == Role::User && message.content == QStringLiteral("Yes, continue"))
            userIndex = i;
    }
    QVERIFY(toolIndex >= 0);
    QVERIFY(userIndex > toolIndex);
}

void TestMainWindow::followUpPanelIsPerChatAndHidesForTypedMessage() {
    MainWindow window;
    window.show();
    auto &registry = window.registryForTest();
    const QString backendId =
        registry.add(QStringLiteral("Ollama"), BackendKind::Ollama).id.toString();
    registry.save();
    window.startNewChat();
    ChatSession *first = window.currentSession();
    QVERIFY(first);
    first->setBackendId(backendId);
    first->setModel(QStringLiteral("mock-model"));
    const QUuid firstId = first->id();
    auto *panel = window.followUpPanelForTest();
    QVERIFY(panel);

    ToolCall call;
    call.id = QStringLiteral("call-suggestions");
    call.name = QStringLiteral("builtin__follow_up");
    call.arguments = QJsonObject{
        {QStringLiteral("options"),
         QJsonArray{
             QJsonObject{{QStringLiteral("text"), QStringLiteral("Build the project")}},
             QJsonObject{{QStringLiteral("text"), QStringLiteral("Run the tests")}},
         }},
    };
    QVERIFY(window.builtinManagerForTest().executeToolCall(first, call));
    QVERIFY(panel->isVisible());

    window.startNewChat();
    QVERIFY(window.currentSession());
    QVERIFY(window.currentSession() != first);
    QVERIFY(panel->isHidden());
    window.selectSessionForTest(firstId);
    QCOMPARE(window.currentSession(), first);
    QVERIFY(panel->isVisible());

    window.sendTextForTest(QStringLiteral("Typed reply"));
    QVERIFY(panel->isHidden());
    bool sawTypedReply = false;
    for (const auto &message : first->messages()) {
        if (message.role == Role::User && message.content == QStringLiteral("Typed reply"))
            sawTypedReply = true;
    }
    QVERIFY(sawTypedReply);
}

void TestMainWindow::followUpCloseButtonDismissesRequest() {
    MainWindow window;
    window.show();
    ChatSession *first = window.currentSession();
    QVERIFY(first);
    const QUuid firstId = first->id();
    auto *panel = window.followUpPanelForTest();
    QVERIFY(panel);

    ToolCall call;
    call.id = QStringLiteral("call-close-suggestions");
    call.name = QStringLiteral("builtin__follow_up");
    call.arguments = QJsonObject{
        {QStringLiteral("options"),
         QJsonArray{QJsonObject{{QStringLiteral("text"), QStringLiteral("Build the project")}}}},
    };
    QVERIFY(window.builtinManagerForTest().executeToolCall(first, call));
    QVERIFY(panel->isVisible());
    const qsizetype messageCount = first->messages().size();
    auto *close = panel->findChild<QToolButton *>(QStringLiteral("followUpCloseButton"));
    QVERIFY(close);

    close->click();
    QVERIFY(panel->isHidden());
    QCOMPARE(first->messages().size(), messageCount);

    window.startNewChat();
    window.selectSessionForTest(firstId);
    QCOMPARE(window.currentSession(), first);
    QVERIFY(panel->isHidden());
}

// The toolbar/composer buttons must advertise their keyboard shortcuts in
// their tooltips, and Ctrl+N must start a new chat just like the button.
void TestMainWindow::keyboardShortcuts() {
    MainWindow window;
    window.show();

    QToolButton *newChatButton = nullptr;
    QToolButton *micButton = nullptr;
    for (auto *button : window.findChildren<QToolButton *>()) {
        if (button->text() == QStringLiteral("New"))
            newChatButton = button;
        if (button->accessibleName() == QStringLiteral("Dictate message"))
            micButton = button;
    }
    QVERIFY(newChatButton && newChatButton->toolTip().contains(QStringLiteral("Ctrl+N")));
    QVERIFY(micButton && micButton->toolTip().contains(QStringLiteral("Ctrl+.")));

    ChatSession *before = window.currentSession();
    QVERIFY(before);
    // Key events must reach the focus widget for window shortcuts to fire.
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QWidget *focusWidget = window.focusWidget();
    QVERIFY(focusWidget);
    QTest::keyClick(focusWidget, Qt::Key_N, Qt::ControlModifier);
    QVERIFY(window.currentSession());
    QVERIFY(window.currentSession() != before);
}

// PageUp/PageDown page the conversation, wherever the focus is (the shortcuts
// are window-wide, so they also scroll while the composer has the text
// cursor). Rebinding them in the registry takes effect immediately.
void TestMainWindow::scrollShortcutsPageTheChatView() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *chatView = window.findChild<WebChatView *>();
    QVERIFY(chatView);
    QWidget *focusWidget = window.focusWidget();
    QVERIFY(focusWidget);
    QCOMPARE(chatView->lastScrollDirectionForTest(), 0);
    // A step moves 0.45 of the viewport (half of the previous 0.9), so enough
    // lines of the previous page stay in view to follow the text.
    QCOMPARE(WebChatView::kPageScrollFraction, 0.45);

    QTest::keyClick(focusWidget, Qt::Key_PageUp);
    QCOMPARE(chatView->lastScrollDirectionForTest(), -1);

    QTest::keyClick(focusWidget, Qt::Key_PageDown);
    QCOMPARE(chatView->lastScrollDirectionForTest(), 1);

    // Rebinding "Scroll chat up" makes PageUp a no-op and the new sequence
    // scrolls up.
    window.shortcutsForTest().setSequence(QStringLiteral("scrollChatUp"),
                                          QKeySequence(QStringLiteral("Ctrl+K")));
    QTest::keyClick(focusWidget, Qt::Key_PageUp);
    QCOMPARE(chatView->lastScrollDirectionForTest(), 1);
    QTest::keyClick(focusWidget, Qt::Key_K, Qt::ControlModifier);
    QCOMPARE(chatView->lastScrollDirectionForTest(), -1);
}

// Rebinding a shortcut in the registry must re-create the window's
// QShortcut immediately: after rebinding "New chat" to Ctrl+Shift+N, that
// combo starts a new chat without a restart.
void TestMainWindow::reboundShortcutFiresImmediately() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    ChatSession *before = window.currentSession();
    QVERIFY(before);
    window.shortcutsForTest().setSequence(QStringLiteral("newChat"),
                                          QKeySequence(QStringLiteral("Ctrl+Shift+N")));

    QWidget *focusWidget = window.focusWidget();
    QVERIFY(focusWidget);
    QTest::keyClick(focusWidget, Qt::Key_N, Qt::ControlModifier | Qt::ShiftModifier);
    QVERIFY(window.currentSession());
    QVERIFY(window.currentSession() != before);
}

// F9 shows and hides the chat history sidebar.
void TestMainWindow::f9TogglesSidebar() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *sidebar = window.findChild<Sidebar *>();
    QVERIFY(sidebar);
    QVERIFY(sidebar->isVisible());

    QTest::keyClick(&window, Qt::Key_F9);
    QVERIFY(!sidebar->isVisible());

    QTest::keyClick(&window, Qt::Key_F9);
    QVERIFY(sidebar->isVisible());
}

// The first toolbar button (position 1) shows/hides the sidebar like F9
// does, keeps its checked state in sync, and the visibility is persisted
// so a restarted window restores it. The button is icon-only (no label).
void TestMainWindow::sidebarToggleButtonPersistsVisibilityAcrossRestart() {
    {
        MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *sidebar = window.findChild<Sidebar *>();
        QVERIFY(sidebar);
        QVERIFY(sidebar->isVisible());

        auto *toolBar = window.findChild<QToolBar *>();
        QVERIFY(toolBar);
        const QList<QAction *> actions = toolBar->actions();
        QCOMPARE(actions.size(), 5);
        QAction *toggle = actions.at(0);
        QCOMPARE(toggle, window.toggleSidebarButtonForTest());
        QVERIFY(toggle->isCheckable());
        QVERIFY(toggle->isChecked());
        QVERIFY(toggle->text().isEmpty()); // icon only, no label
        // (The icon itself is a qrc resource that only the app target
        // embeds, so it is not available in the test binary.)
        QVERIFY(!toggle->toolTip().isEmpty());
        QVERIFY(toggle->toolTip().contains(QStringLiteral("F9")));

        toggle->trigger(); // hide the sidebar
        QVERIFY(!sidebar->isVisible());
        QVERIFY(!toggle->isChecked());
    }
    // A new window ("restart") restores the persisted hidden state.
    {
        MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto *sidebar = window.findChild<Sidebar *>();
        QVERIFY(sidebar);
        QVERIFY(!sidebar->isVisible());
        QAction *toggle = window.findChild<QToolBar *>()->actions().at(0);
        QVERIFY(!toggle->isChecked());

        toggle->trigger(); // show it again
        QVERIFY(sidebar->isVisible());
        QVERIFY(toggle->isChecked());
    }
    // Leave the persisted state "visible" for the other tests.
    {
        MainWindow window;
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        QVERIFY(window.findChild<Sidebar *>()->isVisible());
    }
}

void TestMainWindow::builtinToolCountAppearsInStatusBar() {
    MainWindow window;
    auto *label = window.findChild<QLabel *>(QStringLiteral("builtinStatusLabel"));
    QVERIFY(label);
    auto &settings = window.builtinSettingsForTest();
    const bool assistantEnabled = settings.assistantEnabled();
    const bool timeEnabled = settings.timeEnabled();
    const bool followUpEnabled = settings.followUpEnabled();
    const bool readFilesEnabled = settings.readFilesEnabled();
    const bool openFilesEnabled = settings.openFilesEnabled();
    const bool writeFilesEnabled = settings.writeFilesEnabled();
    const bool deleteFilesEnabled = settings.deleteFilesEnabled();
    const bool openUrlsEnabled = settings.openUrlsEnabled();
    // Math tools are independent of the toggles below and stay enabled
    // throughout, so they contribute a constant offset to every count.
    const int addOnTools = addOnToolCount(&settings);

    settings.setTimeEnabled(true);
    settings.setFollowUpEnabled(true);
    settings.setReadFilesEnabled(false);
    settings.setOpenFilesEnabled(false);
    settings.setWriteFilesEnabled(false);
    settings.setDeleteFilesEnabled(false);
    settings.setAssistantEnabled(false);
    QCOMPARE(label->text(), builtinStatusText(2 + addOnTools));
    settings.setAssistantEnabled(true);
    QCOMPARE(label->text(), builtinStatusText(11 + addOnTools));
    settings.setOpenUrlsEnabled(false);
    QCOMPARE(label->text(), builtinStatusText(10 + addOnTools));
    settings.setAssistantEnabled(false);
    QCOMPARE(label->text(), builtinStatusText(2 + addOnTools));
    settings.setTimeEnabled(false);
    QCOMPARE(label->text(), builtinStatusText(1 + addOnTools));
    settings.setFollowUpEnabled(false);
    QCOMPARE(label->text(), builtinStatusText(addOnTools));
    settings.setReadFilesEnabled(true);
    QCOMPARE(label->text(), builtinStatusText(1 + addOnTools));
    settings.setOpenFilesEnabled(true);
    QCOMPARE(label->text(), builtinStatusText(2 + addOnTools));
    settings.setWriteFilesEnabled(true);
    QCOMPARE(label->text(), builtinStatusText(3 + addOnTools));
    settings.setDeleteFilesEnabled(true);
    QCOMPARE(label->text(), builtinStatusText(4 + addOnTools));
    settings.setDeleteFilesEnabled(false);
    settings.setReadFilesEnabled(false);
    settings.setOpenFilesEnabled(false);
    settings.setWriteFilesEnabled(false);

    settings.setTimeEnabled(timeEnabled);
    settings.setFollowUpEnabled(followUpEnabled);
    settings.setReadFilesEnabled(readFilesEnabled);
    settings.setOpenFilesEnabled(openFilesEnabled);
    settings.setWriteFilesEnabled(writeFilesEnabled);
    settings.setDeleteFilesEnabled(deleteFilesEnabled);
    settings.setOpenUrlsEnabled(openUrlsEnabled);
    settings.setAssistantEnabled(assistantEnabled);
}

void TestMainWindow::browserToggleControlsSplitViewAndCloseButton() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *host = window.findChild<QWidget *>(QStringLiteral("browserHost"));
    auto *action = window.toggleBrowserButtonForTest();
    QVERIFY(host && action);
    QVERIFY(!action->icon().isNull());
    QVERIFY(host->isHidden());
    QVERIFY(!action->isChecked());

    ChatSession *firstSession = window.currentSession();
    action->trigger();
    QVERIFY(!host->isHidden());
    QVERIFY(action->isChecked());
    auto *firstBrowser = window.browserViewForTest();
    QVERIFY(firstBrowser);
    auto *firstClose = firstBrowser->findChild<QToolButton *>(QStringLiteral("browserCloseButton"));
    QVERIFY(firstClose);
    firstClose->click();
    QVERIFY(host->isHidden());
    QVERIFY(!action->isChecked());

    action->trigger();
    QVERIFY(!host->isHidden());
    window.startNewChat();
    ChatSession *secondSession = window.currentSession();
    QVERIFY(secondSession != firstSession);
    QVERIFY(host->isHidden());
    QVERIFY(!action->isChecked());
    auto *secondBrowser = window.browserViewForTest();
    QVERIFY(secondBrowser);
    QVERIFY(secondBrowser != firstBrowser);
    QVERIFY(secondBrowser->profile() != firstBrowser->profile());
    QVERIFY(host->isHidden());

    window.selectSessionForTest(firstSession->id());
    QVERIFY(!host->isHidden());
    QVERIFY(window.browserViewForTest() == firstBrowser);
    window.selectSessionForTest(secondSession->id());
    QVERIFY(host->isHidden());
    QVERIFY(window.browserViewForTest() == secondBrowser);

    window.builtinSettingsForTest().setAssistantEnabled(true);
    ToolCall show;
    show.id = QStringLiteral("call-show-first");
    show.name = QStringLiteral("builtin__browser_show");
    QVERIFY(window.builtinManagerForTest().executeToolCall(firstSession, show));
    QCOMPARE(window.currentSession(), firstSession);
    QVERIFY(!host->isHidden());
    QCOMPARE(firstSession->messages().constLast().role, Role::Tool);
}

// Ctrl+Tab / Ctrl+Shift+Tab switch to the next / previous chat of the
// history, wrapping around at both ends. Earlier tests of this binary
// persist their chats, so the window loads leftover sessions; the test
// places its own chats at the top of the history and cycles around the
// whole list instead of assuming it is alone.
void TestMainWindow::ctrlTabCyclesChats() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // Leftover chats from earlier tests may stream in from the background
    // thread; wait until the session list is complete before counting.
    QVERIFY(waitForAllSessionsLoaded(window));

    ChatSession *oldest = window.currentSession();
    QVERIFY(oldest);
    window.startNewChat();
    ChatSession *middle = window.currentSession();
    window.startNewChat();
    ChatSession *newest = window.currentSession();
    QVERIFY(oldest != middle && middle != newest && oldest != newest);
    // Future timestamps put the three chats at the top of the newest-first
    // history, above any leftover chat of earlier tests.
    const QDateTime soon = QDateTime::currentDateTime().addSecs(3600);
    oldest->setLastActivityAt(soon.addSecs(-100));
    middle->setLastActivityAt(soon.addSecs(-50));
    newest->setLastActivityAt(soon);
    const int total = static_cast<int>(window.findChildren<ChatSession *>().size());
    QVERIFY(total >= 3);

    // Ctrl+Tab walks down the history: middle, oldest, then the leftovers,
    // and after a full cycle back to the newest.
    QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier);
    QVERIFY(window.currentSession() == middle);
    QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier);
    QVERIFY(window.currentSession() == oldest);
    for (int i = 0; i < total - 2; ++i)
        QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier);
    QVERIFY(window.currentSession() == newest);

    // Ctrl+Shift+Tab walks back up: one step wraps to the end of the list,
    // and a full cycle returns to the newest.
    QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
    QVERIFY(window.currentSession() != newest);
    for (int i = 0; i < total - 1; ++i)
        QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
    QVERIFY(window.currentSession() == newest);
    // Walking backward over the leftovers reaches our oldest chat again.
    for (int i = 0; i < total - 2; ++i)
        QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
    QVERIFY(window.currentSession() == oldest);
}

// Opening a new chat must move keyboard focus to the message input so the
// user can start typing immediately.
void TestMainWindow::newChatFocusesInput() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // Move focus away from the input first to prove onNewChat restores it.
    QToolButton *settingsButton = nullptr;
    for (auto *button : window.findChildren<QToolButton *>()) {
        if (button->text() == QStringLiteral("Settings"))
            settingsButton = button;
    }
    if (!settingsButton) {
        QFAIL("Settings button not found");
        return;
    }
    settingsButton->setFocus();
    QCOMPARE(window.focusWidget(), settingsButton);

    window.startNewChat();
    QTest::qWait(50); // focus is applied via a deferred singleShot(0)
    QWidget *focus = window.focusWidget();
    QVERIFY(focus && focus->accessibleName() == QStringLiteral("Message input"));
}

// A single chat is deleted immediately, without a confirmation dialog (if
// one appeared, the test would hang in its event loop).
void TestMainWindow::deleteSingleChatWithoutConfirmation() {
    MainWindow window;
    window.show();
    const QUuid initial = window.currentSession()->id();
    window.startNewChat();
    const QUuid second = window.currentSession()->id();
    QVERIFY(sidebarHasSession(window, initial));
    QVERIFY(sidebarHasSession(window, second));

    window.requestDeleteSessionsForTest({second});
    // Soft delete: the chat moved to the "Deleted" section, not gone entirely.
    QCOMPARE(sidebarSectionOf(window, second), QStringLiteral("deleted"));
    QCOMPARE(sidebarSectionOf(window, initial), QStringLiteral("date"));
    QVERIFY(window.currentSession());
    QCOMPARE(window.currentSession()->id(), initial);
}

// Deleting several chats at once no longer shows a confirmation dialog:
// they all move to "Deleted" immediately (if a modal dialog were opened,
// this synchronous call would block on it and the test would hang).
void TestMainWindow::deleteMultipleChatsWithoutConfirmation() {
    MainWindow window;
    window.show();
    const QUuid s0 = window.currentSession()->id();
    window.startNewChat();
    const QUuid s1 = window.currentSession()->id();
    window.startNewChat();
    const QUuid s2 = window.currentSession()->id();
    QVERIFY(sidebarHasSession(window, s0));
    QVERIFY(sidebarHasSession(window, s1));
    QVERIFY(sidebarHasSession(window, s2));

    window.requestDeleteSessionsForTest({s0, s1, s2});
    QCOMPARE(sidebarSectionOf(window, s0), QStringLiteral("deleted"));
    QCOMPARE(sidebarSectionOf(window, s1), QStringLiteral("deleted"));
    QCOMPARE(sidebarSectionOf(window, s2), QStringLiteral("deleted"));
    QVERIFY(window.currentSession());
    QVERIFY(window.currentSession()->id() != s0);
    QVERIFY(window.currentSession()->id() != s1);
    QVERIFY(window.currentSession()->id() != s2);
}

// Unread chats are never deleted: the unread one is filtered out before the
// confirmation, so deleting {read, unread} is a single deletion (no dialog)
// and only removes the read one.
void TestMainWindow::unreadChatIsNotDeleted() {
    MainWindow window;
    window.show();
    const QUuid read = window.currentSession()->id();
    window.startNewChat();
    const QUuid unread = window.currentSession()->id();
    window.markUnreadForTest(unread);

    window.requestDeleteSessionsForTest({read, unread});
    QCOMPARE(sidebarSectionOf(window, read), QStringLiteral("deleted"));
    QCOMPARE(sidebarSectionOf(window, unread), QStringLiteral("date"));
    QVERIFY(window.currentSession());
    QCOMPARE(window.currentSession()->id(), unread);
}

// Regression: after the last message of a turn finished, the status bar must
// show "Ready" again, not keep "Generating…" (the finished context still
// existed until its deferred deletion and updateStreamingUi() overwrote the
// final status with "Generating…").
void TestMainWindow::statusBarShowsReadyAfterStreamFinishes() {
    MainWindow window;
    window.show();
    auto *statusBar = window.findChild<QStatusBar *>();
    QVERIFY(statusBar);

    window.simulateStreamStartForTest();
    QVERIFY(statusBar->currentMessage().contains(QStringLiteral("Generating")));

    window.simulateStreamFinishForTest();
    // Let the deferred context deletion (singleShot(0)) run.
    QTest::qWait(20);
    QCOMPARE(statusBar->currentMessage(), QStringLiteral("Ready"));
}

// While a turn streams, the composer stays editable and a typed follow-up is
// queued; it is sent automatically once the current turn finishes.
void TestMainWindow::followUpQueuedWhileStreaming() {
    MainWindow window;
    window.show();
    auto &registry = window.registryForTest();
    auto &ollama = registry.add(QStringLiteral("Ollama"), BackendKind::Ollama);
    registry.save();
    ChatSession *session = window.currentSession();
    QVERIFY(session);
    session->setBackendId(ollama.id.toString());
    session->setModel(QStringLiteral("mock-model"));

    window.simulateStreamStartForTest();
    // Sending while the turn runs must queue the message, not send it.
    window.sendTextForTest(QStringLiteral("follow up question"));
    QVERIFY(session->messages().isEmpty());

    window.simulateStreamFinishForTest();
    // The deferred context deletion flushes the queue.
    QTest::qWait(100);
    bool sawFollowUp = false;
    for (const auto &message : session->messages()) {
        if (message.role == Role::User && message.content == QStringLiteral("follow up question"))
            sawFollowUp = true;
    }
    QVERIFY(sawFollowUp);
}

// Editing a user message and pressing Send removes the edited message and
// everything after it from the history, then sends the edited text.
void TestMainWindow::editMessageTruncatesHistoryOnSend() {
    MainWindow window;
    window.show();
    auto &registry = window.registryForTest();
    auto &ollama = registry.add(QStringLiteral("Ollama"), BackendKind::Ollama);
    registry.save();
    // Fresh chat: earlier tests of this process share the temp database, so
    // the initial session may already contain messages.
    window.startNewChat();
    ChatSession *session = window.currentSession();
    QVERIFY(session);
    session->setBackendId(ollama.id.toString());
    session->setModel(QStringLiteral("mock-model"));

    // Store the id by value: the messages vector reallocates on append.
    const QUuid userMsgId =
        session->appendMessage(Role::User, QStringLiteral("original question")).id;
    session->appendMessage(Role::Assistant, QStringLiteral("old answer"));
    session->appendMessage(Role::User, QStringLiteral("follow up"));
    QCOMPARE(session->messages().size(), 3);

    // Clicking the edit button loads the message into the composer.
    window.startEditMessageForTest(userMsgId);
    QVERIFY(window.isEditingMessageForTest());

    // Send the edited version: the old tail is gone (the remaining messages
    // are at most the system prompt, the new user message and the backend's
    // empty assistant placeholder).
    window.sendTextForTest(QStringLiteral("edited question"));
    QVERIFY(!window.isEditingMessageForTest());
    int userMessages = 0;
    for (const auto &message : session->messages()) {
        QVERIFY(!message.content.contains(QStringLiteral("old answer")));
        QVERIFY(!message.content.contains(QStringLiteral("follow up")));
        QVERIFY(!message.content.contains(QStringLiteral("original question")));
        if (message.role == Role::User) {
            ++userMessages;
            QCOMPARE(message.content, QStringLiteral("edited question"));
        }
    }
    QCOMPARE(userMessages, 1);
}

// insertTemplate (prompt-template autocompletion): inserts the template text
// at the cursor and appends its attachments.
void TestMainWindow::composerInsertTemplateAppendsTextAndAttachments() {
    MainWindow window;
    window.show();
    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer);
    composer->setText(QStringLiteral("Hello "));
    ImageAttachment image;
    image.fileName = QStringLiteral("chart.png");
    image.mimeType = QStringLiteral("image/png");
    image.data = QByteArray("fakepng");
    composer->insertTemplate(QStringLiteral("Summarize this:"), {image}, {});
    QVERIFY(composer->text().contains(QStringLiteral("Summarize this:")));
    QCOMPARE(composer->attachments().size(), 1);
    QCOMPARE(composer->attachments().first().fileName, QStringLiteral("chart.png"));
}

// The prompt-template trigger: typing "/" opens the menu, typing on filters
// it ("/re" shows only "Recherche"), Enter confirms the top entry and replaces
// the typed trigger text with the template.
// The prompt-template popup must be a non-activating tool window: tool
// windows stay out of the taskbar and do not grab keyboard input like Qt::Popup.
void TestMainWindow::promptMenuIsToolWindowSoItStaysOutOfTheTaskbar() {
    MainWindow window;
    window.show();
    auto &reg = window.promptTemplatesForTest();
    PromptTemplate t;
    t.name = QStringLiteral("Analyse");
    t.text = QStringLiteral("Analysiere:");
    reg.add(t);

    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer);
    auto *edit = composer->findChild<QPlainTextEdit *>();
    QVERIFY(edit);
    edit->setFocus();
    QTest::keyClicks(edit, QStringLiteral("/"));

    auto *menu = window.promptMenuForTest();
    QVERIFY(menu);
    QVERIFY(menu->isVisible());
    QCOMPARE(menu->windowType(), Qt::Tool);
    QVERIFY(menu->windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus));
}

void TestMainWindow::promptMenuFiltersAndEnterConfirms() {
    MainWindow window;
    window.show();
    auto &reg = window.promptTemplatesForTest();
    PromptTemplate a;
    a.name = QStringLiteral("Analyse");
    a.text = QStringLiteral("Analysiere:");
    reg.add(a);
    PromptTemplate r;
    r.name = QStringLiteral("Recherche");
    r.text = QStringLiteral("Recherchiere:");
    reg.add(r);

    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer);
    auto *edit = composer->findChild<QPlainTextEdit *>();
    QVERIFY(edit);
    edit->setFocus();

    QTest::keyClicks(edit, QStringLiteral("/re"));
    auto *menu = window.promptMenuForTest();
    QVERIFY(menu);
    QVERIFY(menu->isVisible());
    auto *list = menu->findChild<QListWidget *>();
    QVERIFY(list);
    int visible = 0;
    QString visibleName;
    for (int i = 0; i < list->count(); ++i) {
        if (!list->item(i)->isHidden()) {
            ++visible;
            visibleName = list->item(i)->text();
        }
    }
    QCOMPARE(visible, 1);
    QCOMPARE(visibleName, QStringLiteral("Recherche"));

    QTest::keyClick(edit, Qt::Key_Return);
    QCOMPARE(composer->text(), QStringLiteral("Recherchiere:"));
    QVERIFY(!menu->isVisible());
}

// The popup opens at the current caret position (IDE autocompletion style):
// horizontally aligned with the trigger character and directly below its
// line — not at the composer's top-left corner above the input.
void TestMainWindow::promptMenuOpensAtCaretAnchor() {
    MainWindow window;
    window.resize(400, 300);
    window.move(0, 0);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto &reg = window.promptTemplatesForTest();
    PromptTemplate a;
    a.name = QStringLiteral("Analyse");
    a.text = QStringLiteral("Analysiere:");
    reg.add(a);

    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer);
    auto *edit = composer->findChild<QPlainTextEdit *>();
    QVERIFY(edit);
    edit->setFocus();

    // Second line, then the trigger: the caret (and anchor) is below the
    // composer's top edge, so the old "above the composer" placement and the
    // caret placement differ measurably.
    QTest::keyClicks(edit, QStringLiteral("hello"));
    QTest::keyClick(edit, Qt::Key_Return, Qt::ShiftModifier);
    QTest::keyClicks(edit, QStringLiteral("/"));

    auto *menu = window.promptMenuForTest();
    QVERIFY(menu);
    QVERIFY(menu->isVisible());
    const QPoint anchor = composer->promptMenuAnchorGlobal();
    const QRect available = menu->screen()->availableGeometry();
    // Room below the caret in the offscreen screen: expect the popup right
    // below the trigger line, aligned with it horizontally.
    QVERIFY(anchor.y() + 2 + menu->height() <= available.bottom() + 1);
    QVERIFY(anchor.x() + menu->width() <= available.right() + 1);
    QCOMPARE(menu->pos().x(), anchor.x());
    QCOMPARE(menu->pos().y(), anchor.y() + 2);
    // And clearly below the composer's top edge (old behavior placed it
    // above the composer).
    QVERIFY(menu->pos().y() > composer->mapToGlobal(QPoint(0, 0)).y());
}

// Arrow up/down move the selection through the visible entries (wrapping at
// the ends, skipping filter-hidden ones) and are consumed, so the text caret
// does not move. Enter then confirms the selected entry.
void TestMainWindow::promptMenuArrowKeysNavigateVisibleEntries() {
    MainWindow window;
    window.show();
    auto &reg = window.promptTemplatesForTest();
    // Templates persist in the shared test settings across tests in this
    // process; start from a clean registry so the counts are deterministic.
    for (const auto &t : reg.templates())
        reg.remove(t.id);
    for (const auto &name :
         {QStringLiteral("Analyse"), QStringLiteral("Recherche"), QStringLiteral("Uebersetzen")}) {
        PromptTemplate t;
        t.name = name;
        t.text = name + QStringLiteral(":");
        reg.add(t);
    }

    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer);
    auto *edit = composer->findChild<QPlainTextEdit *>();
    QVERIFY(edit);
    edit->setFocus();
    // The composer input is disabled while no backend is selected, which
    // would swallow the key events; enable it so the typed trigger/filter
    // actually lands in the edit.
    composer->setBusy(false);
    composer->setSendEnabled(true);
    edit->setEnabled(true);

    QTest::keyClicks(edit, QStringLiteral("/"));
    auto *menu = window.promptMenuForTest();
    QVERIFY(menu && menu->isVisible());
    auto *list = menu->findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 3);
    QCOMPARE(list->currentRow(), 0);

    QTest::keyClick(edit, Qt::Key_Down);
    QCOMPARE(list->currentRow(), 1);
    QTest::keyClick(edit, Qt::Key_Down);
    QCOMPARE(list->currentRow(), 2);
    QTest::keyClick(edit, Qt::Key_Down); // wraps to the first entry
    QCOMPARE(list->currentRow(), 0);
    QTest::keyClick(edit, Qt::Key_Up); // wraps to the last entry
    QCOMPARE(list->currentRow(), 2);
    // The caret stayed right after the trigger character.
    QCOMPARE(edit->toPlainText(), QStringLiteral("/"));
    QCOMPARE(edit->textCursor().position(), 1);

    // With an active filter, hidden entries are skipped: "/re" leaves only
    // "Recherche" (row 1) visible, so navigation stays on it.
    QTest::keyClicks(edit, QStringLiteral("re"));
    QCOMPARE(list->currentRow(), 1);
    QTest::keyClick(edit, Qt::Key_Down);
    QCOMPARE(list->currentRow(), 1);
    QTest::keyClick(edit, Qt::Key_Up);
    QCOMPARE(list->currentRow(), 1);

    // Enter confirms the selected entry.
    QTest::keyClick(edit, Qt::Key_Return);
    QCOMPARE(composer->text(), QStringLiteral("Recherche:"));
    QVERIFY(!menu->isVisible());
}

// The toolbar's "Prompt Template" dropdown lists the most recently used
// templates first, then the never-used ones, a separator and "New prompt
// template…"; triggering an entry inserts it into the composer and records
// the usage.
void TestMainWindow::promptTemplateToolbarMenuListsRecentFirstAndInserts() {
    MainWindow window;
    window.show();
    auto &reg = window.promptTemplatesForTest();
    // Templates persist in the shared test settings across tests in this
    // process; start from a clean registry so the counts are deterministic.
    for (const auto &t : reg.templates())
        reg.remove(t.id);
    PromptTemplate a;
    a.name = QStringLiteral("Alpha");
    a.text = QStringLiteral("alpha text");
    const QUuid idA = reg.add(a).id;
    PromptTemplate b;
    b.name = QStringLiteral("Beta");
    b.text = QStringLiteral("beta text");
    reg.add(b);
    PromptTemplate c;
    c.name = QStringLiteral("Gamma");
    c.text = QStringLiteral("gamma text");
    const QUuid idC = reg.add(c).id;
    reg.recordUsed(idA);
    reg.recordUsed(idC); // most recent first: Gamma, Alpha, then unused Beta

    auto *toolBar = window.findChild<QToolBar *>();
    QVERIFY(toolBar);
    auto *button = window.promptTemplateButtonForTest();
    QVERIFY(button);
    QCOMPARE(button->text(), QStringLiteral("Prompt Template"));
    QCOMPARE(button->popupMode(), QToolButton::InstantPopup);
    auto *menu = window.promptTemplateMenuForTest();
    QVERIFY(menu);
    QCOMPARE(button->menu(), menu);
    // First the sidebar toggle, then "New", then this button before "Settings".
    const QList<QAction *> toolBarActions = toolBar->actions();
    QCOMPARE(toolBarActions.size(), 5);
    QCOMPARE(toolBarActions.at(0), window.toggleSidebarButtonForTest());
    QCOMPARE(toolBarActions.at(2), button->defaultAction());
    QCOMPARE(toolBarActions.at(3), window.toggleBrowserButtonForTest());

    window.rebuildPromptTemplateMenuForTest();
    const QList<QAction *> actions = menu->actions();
    QCOMPARE(actions.size(), 5); // 3 templates + separator + "New prompt template…"
    QCOMPARE(actions.at(0)->text(), QStringLiteral("Gamma"));
    QCOMPARE(actions.at(1)->text(), QStringLiteral("Alpha"));
    QCOMPARE(actions.at(2)->text(), QStringLiteral("Beta"));
    QVERIFY(actions.at(3)->isSeparator());
    QCOMPARE(actions.at(4)->text(), QStringLiteral("New prompt template…"));
    QVERIFY(actions.at(4)->data().toString().isEmpty());

    // Triggering "Alpha" inserts its text into the composer and makes it the
    // most recently used template.
    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer);
    actions.at(1)->trigger();
    QCOMPARE(composer->text(), QStringLiteral("alpha text"));
    QCOMPARE(reg.recentIds().first(), idA);
}

// With more than 20 used templates the dropdown is capped at the last 20
// used entries plus "New prompt template…" (21 selectable entries).
void TestMainWindow::promptTemplateToolbarMenuCapsAtTwentyPlusNewEntry() {
    MainWindow window;
    window.show();
    auto &reg = window.promptTemplatesForTest();
    for (const auto &t : reg.templates())
        reg.remove(t.id);
    QVector<QUuid> ids;
    for (int i = 0; i < 25; ++i) {
        PromptTemplate t;
        t.name = QStringLiteral("T%1").arg(i);
        t.text = QStringLiteral("text %1").arg(i);
        ids.append(reg.add(t).id);
    }
    for (const QUuid &id : ids)
        reg.recordUsed(id);

    window.rebuildPromptTemplateMenuForTest();
    auto *menu = window.promptTemplateMenuForTest();
    QVERIFY(menu);
    const QList<QAction *> actions = menu->actions();
    QCOMPARE(actions.size(), 22); // 20 templates + separator + "New…"
    int selectable = 0;
    for (const QAction *action : actions) {
        if (!action->isSeparator())
            ++selectable;
    }
    QCOMPARE(selectable, 21);
    // Most recently used first: T24 down to T5 (T0..T4 fell off the cap).
    QCOMPARE(actions.at(0)->text(), QStringLiteral("T24"));
    QCOMPARE(actions.at(19)->text(), QStringLiteral("T5"));
    QVERIFY(actions.at(20)->isSeparator());
    QCOMPARE(actions.at(21)->text(), QStringLiteral("New prompt template…"));
}

// Without any templates the dropdown shows a disabled placeholder plus "New
// prompt template…", which opens the settings dialog on the Prompt
// Templates page.
void TestMainWindow::promptTemplateToolbarMenuNewEntryOpensPromptTemplatesPage() {
    MainWindow window;
    window.show();
    auto &reg = window.promptTemplatesForTest();
    for (const auto &t : reg.templates())
        reg.remove(t.id);

    window.rebuildPromptTemplateMenuForTest();
    auto *menu = window.promptTemplateMenuForTest();
    QVERIFY(menu);
    const QList<QAction *> actions = menu->actions();
    QCOMPARE(actions.size(), 3); // placeholder + separator + "New prompt template…"
    QVERIFY(!actions.at(0)->isEnabled());
    QVERIFY(actions.at(1)->isSeparator());
    QAction *newAction = actions.at(2);
    QCOMPARE(newAction->text(), QStringLiteral("New prompt template…"));

    // openSettings() runs a modal dialog; inspect it from a timer inside its
    // nested event loop and close it again.
    bool sawPromptTemplatesTab = false;
    QTimer::singleShot(0, [&sawPromptTemplatesTab]() {
        auto *dialog = qobject_cast<SettingsDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        if (!dialog)
            return;
        const auto tabsList = dialog->findChildren<QTabWidget *>();
        for (const auto *tabs : tabsList) {
            if (tabs->tabText(tabs->currentIndex()) == QStringLiteral("Prompt Templates"))
                sawPromptTemplatesTab = true;
        }
        dialog->close();
    });
    newAction->trigger();
    QVERIFY(sawPromptTemplatesTab);
}

// Seeds one stored chat with one message directly into the shared temp
// database (the same file MainWindow opens via the redirected XDG dirs).
static void seedStoredChat(const QUuid &id, const QString &title, const QString &content,
                           const QDateTime &activity) {
    const QString dbPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                           QStringLiteral("/okapi.sqlite");
    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    ChatSession seed(id, title, QStringLiteral("backend-seed"));
    seed.setCreatedAt(activity);
    seed.setLastActivityAt(activity);
    QVERIFY(db.insertSession(seed));
    QVERIFY(db.insertMessage(id.toString(QUuid::WithoutBraces),
                             QUuid::createUuid().toString(QUuid::WithoutBraces),
                             QStringLiteral("user"), content, activity));
}

// Startup shows a fresh "New chat" instead of reopening the last chat, and
// older chats are read from the database only once they are selected.
void TestMainWindow::startupShowsNewChatAndLoadsOldChatsOnDemand() {
    const QUuid oldId = QUuid::createUuid();
    const QDateTime oldTime = QDateTime::currentDateTime().addDays(-5);
    seedStoredChat(oldId, QStringLiteral("Old chat"), QStringLiteral("hello old"), oldTime);

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // The stored chat is from 5 days ago, so it streams in from the
    // background thread rather than loading synchronously at startup.
    QVERIFY(waitForAllSessionsLoaded(window));

    // The startup chat is a new one, not the stored chat.
    QVERIFY(window.currentSession());
    QCOMPARE(window.currentSession()->title(), QStringLiteral("New chat"));
    QVERIFY(window.currentSession()->id() != oldId);

    // The stored chat is listed but its messages are not loaded yet (it is
    // older than yesterday, so the background prefetch skips it).
    ChatSession *old = window.sessionForTest(oldId);
    QVERIFY(old);
    QVERIFY(!old->property("okapi_messagesLoaded").toBool());
    QVERIFY(old->messages().isEmpty());

    // Selecting it loads its newest page on demand.
    window.selectSessionForTest(oldId);
    QCOMPARE(window.currentSession(), old);
    QVERIFY(old->property("okapi_messagesLoaded").toBool());
    QCOMPARE(old->messages().size(), 1);
    QCOMPARE(old->messages().constFirst().content, QStringLiteral("hello old"));
}

// Chats of today (and yesterday) are prefetched in the background shortly
// after startup, so they open without a visible load delay.
void TestMainWindow::recentChatsArePrefetchedInBackground() {
    const QUuid recentId = QUuid::createUuid();
    // Within the last minutes: always "today" or "yesterday" at prefetch time.
    const QDateTime recentTime = QDateTime::currentDateTime().addSecs(-120);
    seedStoredChat(recentId, QStringLiteral("Recent chat"), QStringLiteral("hello recent"),
                   recentTime);

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    ChatSession *recent = window.sessionForTest(recentId);
    QVERIFY(recent);
    QTRY_VERIFY_WITH_TIMEOUT(recent->property("okapi_messagesLoaded").toBool(), 5000);
    QCOMPARE(recent->messages().size(), 1);
    QCOMPARE(recent->messages().constFirst().content, QStringLiteral("hello recent"));
    // Prefetching must not change which chat is shown: still the new chat.
    QCOMPARE(window.currentSession()->title(), QStringLiteral("New chat"));
}

void TestMainWindow::sendLoadsFullHistoryBeforeInjectingSystemPrompt() {
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QVERIFY(QDir().mkpath(dataDir));
    const QString dbPath = dataDir + QStringLiteral("/okapi.sqlite");
    ChatDatabase db;
    QVERIFY(db.open(dbPath));

    BackendConfig backend;
    backend.name = QStringLiteral("Paged history backend");
    backend.kind = BackendKind::Ollama;
    backend.baseUrl = QStringLiteral("http://127.0.0.1:9");
    db.insertBackend(backend);

    const QUuid chatId = QUuid::createUuid();
    const QString sessionId = chatId.toString(QUuid::WithoutBraces);
    const QDateTime timestamp = QDateTime::currentDateTime().addDays(-5);
    ChatSession storedChat(chatId, QStringLiteral("Paged tool history"), backend.id.toString());
    storedChat.setModel(QStringLiteral("mock-model"));
    storedChat.setCreatedAt(timestamp);
    storedChat.setLastActivityAt(timestamp);
    QVERIFY(db.insertSession(storedChat));

    const auto insertMessage = [&](int index, Role role, const QString &content,
                                   const QVector<ToolCall> &toolCalls = {}) {
        Message message;
        message.role = role;
        message.content = content;
        message.timestamp = timestamp.addSecs(index);
        message.toolCalls = toolCalls;
        QVERIFY(db.insertMessage(sessionId, message.id.toString(QUuid::WithoutBraces),
                                 message.roleName(), message.content, message.timestamp, {}, {},
                                 message.toolCalls));
    };

    ToolCall call;
    call.id = QStringLiteral("call-1");
    call.name = QStringLiteral("Mock MCP__echo");
    call.status = ToolCallStatus::Done;
    call.result = QStringLiteral("echo: hi");
    insertMessage(0, Role::User, QStringLiteral("first question"));
    insertMessage(1, Role::Assistant, QString(), {call});
    insertMessage(2, Role::Tool, QStringLiteral("echo: hi"));
    for (int i = 3; i < 52; ++i) {
        insertMessage(i, i % 2 == 0 ? Role::User : Role::Assistant,
                      QStringLiteral("message %1").arg(i));
    }
    db.close();

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // The stored chat is from 5 days ago and streams in from the background
    // thread; wait for it before selecting.
    QVERIFY(waitForAllSessionsLoaded(window));
    window.selectSessionForTest(chatId);
    ChatSession *session = window.currentSession();
    QVERIFY(session);
    QCOMPARE(session->messages().size(), 50);
    QCOMPARE(session->messages().constFirst().role, Role::Tool);

    window.sendTextForTest(QStringLiteral("next question"));

    const auto &messages = session->messages();
    QCOMPARE(messages.constFirst().role, Role::System);
    QCOMPARE(messages.at(1).role, Role::User);
    QCOMPARE(messages.at(1).content, QStringLiteral("first question"));
    QCOMPARE(messages.at(2).role, Role::Assistant);
    QVERIFY(messages.at(2).hasToolCalls());
    QCOMPARE(messages.at(3).role, Role::Tool);
    QCOMPARE(messages.size(), 55);
    QCOMPARE(std::ranges::count_if(
                 messages, [](const Message &message) { return message.role == Role::System; }),
             1);
}

// The sidebar's search field filters the chat tree by chat title and by
// message content (full-text search in the database); title matches are
// highlighted, and clearing the search restores the tree while the selected
// chat stays active.
void TestMainWindow::sidebarSearchFiltersChatsByTitleAndContent() {
    const QDateTime now = QDateTime::currentDateTime();
    const QUuid titleId = QUuid::createUuid();
    seedStoredChat(titleId, QStringLiteral("Kubernetes migration"), QStringLiteral("hello"), now);
    const QUuid contentId = QUuid::createUuid();
    seedStoredChat(contentId, QStringLiteral("Random notes"), QStringLiteral("the needle is here"),
                   now.addSecs(-60));
    const QUuid otherId = QUuid::createUuid();
    seedStoredChat(otherId, QStringLiteral("Cooking"), QStringLiteral("pasta recipe"),
                   now.addSecs(-120));

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.selectSessionForTest(otherId);
    QCOMPARE(window.currentSession()->id(), otherId);

    auto *tree = window.findChild<QTreeWidget *>();
    auto *searchBox = window.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(tree);
    QVERIFY(searchBox);
    QVERIFY(sidebarHasSession(window, titleId));
    QVERIFY(sidebarHasSession(window, contentId));
    QVERIFY(sidebarHasSession(window, otherId));

    // Content match: only the chat whose message contains the term stays.
    searchBox->setText(QStringLiteral("needle"));
    QVERIFY(sidebarHasSession(window, contentId));
    QVERIFY(!sidebarHasSession(window, titleId));
    QVERIFY(!sidebarHasSession(window, otherId));

    // Title match: highlighted in the tree item.
    searchBox->setText(QStringLiteral("kubernetes"));
    QVERIFY(sidebarHasSession(window, titleId));
    QVERIFY(!sidebarHasSession(window, contentId));
    auto *item = findSessionItem(tree, titleId);
    QVERIFY(item);
    QVERIFY(item->text(0).contains(QStringLiteral("<span")));

    // Clearing the search restores all chats; the selected chat is still
    // the one that was active before the search.
    searchBox->setText(QStringLiteral(""));
    QVERIFY(sidebarHasSession(window, titleId));
    QVERIFY(sidebarHasSession(window, contentId));
    QVERIFY(sidebarHasSession(window, otherId));
    QCOMPARE(window.currentSession()->id(), otherId);
}

// While a sidebar search is active, Ctrl+Tab / Ctrl+Shift+Tab cycle only
// over the chats still visible in the sidebar (the search hits), never over
// the hidden ones.
void TestMainWindow::chatCycleRespectsSidebarSearchFilter() {
    const QDateTime now = QDateTime::currentDateTime();
    const QUuid a = QUuid::createUuid();
    seedStoredChat(a, QStringLiteral("ChatA"), QStringLiteral("xan one"), now);
    const QUuid b = QUuid::createUuid();
    seedStoredChat(b, QStringLiteral("ChatB"), QStringLiteral("xan two"), now.addSecs(-60));
    const QUuid c = QUuid::createUuid();
    seedStoredChat(c, QStringLiteral("ChatC"), QStringLiteral("zzz three"), now.addSecs(-120));

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.selectSessionForTest(a);
    QCOMPARE(window.currentSession()->id(), a);

    auto *searchBox = window.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(searchBox);
    // "xan" matches only the contents of a and b; c stays hidden.
    searchBox->setText(QStringLiteral("xan"));
    QVERIFY(sidebarHasSession(window, a));
    QVERIFY(sidebarHasSession(window, b));
    QVERIFY(!sidebarHasSession(window, c));

    // Visual order is newest first: [a, b]. Cycling from a wraps to b, then
    // back to a; the hidden chat c is never selected.
    QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier);
    QCOMPARE(window.currentSession()->id(), b);
    QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier);
    QCOMPARE(window.currentSession()->id(), a);
    QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(window.currentSession()->id(), b);

    // Clearing the search makes all chats cyclable again.
    searchBox->setText(QStringLiteral(""));
    QVERIFY(sidebarHasSession(window, c));
    bool sawC = false;
    for (int i = 0; i < 8 && !sawC; ++i) {
        QTest::keyClick(&window, Qt::Key_Tab, Qt::ControlModifier);
        sawC = window.currentSession()->id() == c;
    }
    QVERIFY(sawC);
}

// Ctrl+F (the "focusSearch" shortcut) focuses the sidebar's search field;
// when the sidebar is hidden it is shown first. Any existing query text is
// selected, so typing replaces it.
// NOLINTBEGIN(clang-analyzer-cplusplus.NewDelete): Qt 6.8.2 QPointer false positive
void TestMainWindow::ctrlFShowsSidebarAndFocusesSearch() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *sidebar = window.findChild<Sidebar *>();
    auto *searchBox = window.findChild<QLineEdit *>(QStringLiteral("searchBox"));
    QVERIFY(sidebar);
    QVERIFY(searchBox);
    QVERIFY(sidebar->isVisible());

    // With the sidebar visible, Ctrl+F focuses the search field and selects
    // its content.
    searchBox->setText(QStringLiteral("abc"));
    QTest::keyClick(&window, Qt::Key_F, Qt::ControlModifier);
    QVERIFY(QApplication::focusWidget() == searchBox);
    QCOMPARE(searchBox->selectedText(), QStringLiteral("abc"));

    // Hide the sidebar (F9): the search field loses focus with it. Ctrl+F
    // shows the sidebar again and focuses the search field.
    QTest::keyClick(&window, Qt::Key_F9);
    QVERIFY(!sidebar->isVisible());
    QVERIFY(QApplication::focusWidget() != searchBox);
    QTest::keyClick(&window, Qt::Key_F, Qt::ControlModifier);
    QVERIFY(sidebar->isVisible());
    QVERIFY(QApplication::focusWidget() == searchBox);
}
// NOLINTEND(clang-analyzer-cplusplus.NewDelete)

int main(int argc, char *argv[]) {
    // MainWindow is a QWidget, so the test needs a QApplication; force the
    // offscreen platform like tst_chatview does so CI needs no display.
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    TestMainWindow test;
    return QTest::qExec(&test, argc, argv);
}

// In dark mode the composer's text edit must use the dark base color (its
// viewport follows the widget palette, not a stylesheet background).
void TestMainWindow::composerFollowsDarkPalette() {
    const QPalette original = qApp->palette();
    QVERIFY(applyTheme(UiSettings::Theme::Dark));
    Composer composer;
    composer.refreshTheme();
    auto *edit = composer.findChild<QPlainTextEdit *>();
    if (!edit)
        QFAIL("text edit not found");
    QVERIFY(edit->palette().color(QPalette::Base).lightness() < 128);
    QVERIFY(!applyTheme(UiSettings::Theme::Light));
    composer.refreshTheme();
    QVERIFY(edit->palette().color(QPalette::Base).lightness() >= 128);
    qApp->setPalette(original);
}

// The composer content is a per-chat draft: typing in one chat and switching
// to another chat shows that chat's (empty) draft, switching back restores
// the text, the sidebar badges draft chats with the edit-entry icon, and
// sending clears the draft.
void TestMainWindow::composerDraftIsPerChatAndRestoredOnSwitch() {
    MainWindow window;
    window.show();
    auto &registry = window.registryForTest();
    auto &ollama = registry.add(QStringLiteral("Ollama"), BackendKind::Ollama);
    registry.save();
    window.startNewChat();
    ChatSession *chatA = window.currentSession();
    QVERIFY(chatA);
    chatA->setBackendId(ollama.id.toString());
    chatA->setModel(QStringLiteral("mock-model"));
    auto *composer = window.findChild<Composer *>();
    QVERIFY(composer);

    // Type an unsent draft in chat A.
    composer->setText(QStringLiteral("draft for A"));
    QCOMPARE(chatA->draft(), QStringLiteral("draft for A"));

    // A new chat starts with an empty composer; chat A keeps its draft.
    window.startNewChat();
    ChatSession *chatB = window.currentSession();
    QVERIFY(chatB);
    QVERIFY(chatB != chatA);
    QCOMPARE(composer->text(), QString());
    QCOMPARE(chatA->draft(), QStringLiteral("draft for A"));

    composer->setText(QStringLiteral("draft for B"));
    QCOMPARE(chatB->draft(), QStringLiteral("draft for B"));

    // Switching back and forth restores each chat's own draft.
    window.selectSessionForTest(chatA->id());
    QCOMPARE(composer->text(), QStringLiteral("draft for A"));
    window.selectSessionForTest(chatB->id());
    QCOMPARE(composer->text(), QStringLiteral("draft for B"));

    // Both draft chats carry the edit-entry badge in the sidebar.
    auto *tree = window.findChild<QTreeWidget *>();
    QVERIFY(tree);
    int badged = 0;
    for (const QUuid &chatId : {chatA->id(), chatB->id()}) {
        auto *item = findSessionItem(tree, chatId);
        QVERIFY(item);
        QVERIFY(!item->icon(0).isNull());
        QVERIFY(item->toolTip(0).contains(QStringLiteral("unsent draft")));
        ++badged;
    }
    QCOMPARE(badged, 2);

    // Sending the text clears the draft and the composer.
    window.sendTextForTest(QStringLiteral("draft for B"));
    QCOMPARE(composer->text(), QString());
    QCOMPARE(chatB->draft(), QString());
}

// An unsent draft survives an app restart: the draft is persisted with the
// chat and restored into the composer when the chat is selected again.
void TestMainWindow::composerDraftSurvivesRestart() {
    QUuid chatId;
    {
        MainWindow window;
        window.show();
        window.startNewChat();
        ChatSession *chat = window.currentSession();
        QVERIFY(chat);
        chatId = chat->id();
        auto *composer = window.findChild<Composer *>();
        QVERIFY(composer);
        composer->setText(QStringLiteral("remember me"));
        // Let the debounced draft write hit the database; the destructor
        // saves it as well.
        QTest::qWait(600);
    }
    MainWindow restarted;
    restarted.show();
    ChatSession *restored = restarted.sessionForTest(chatId);
    QVERIFY(restored);
    QCOMPARE(restored->draft(), QStringLiteral("remember me"));
    restarted.selectSessionForTest(chatId);
    auto *composer = restarted.findChild<Composer *>();
    QVERIFY(composer);
    QCOMPARE(composer->text(), QStringLiteral("remember me"));
}

// Pinning a chat moves it to the "Pinned" section (and out of the date
// groups); unpinning moves it back. The state persists in the database.
void TestMainWindow::pinChatMovesItToPinnedSection() {
    MainWindow window;
    window.show();
    window.startNewChat();
    const QUuid id = window.currentSession()->id();
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));

    window.pinChatForTest(id, true);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("pinned"));
    QVERIFY(window.sessionForTest(id)->pinned());

    window.pinChatForTest(id, false);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));
    QVERIFY(!window.sessionForTest(id)->pinned());
}

// A soft-deleted chat can be restored (back to the date tree) and permanently
// deleted (gone from the tree, the session list and the database).
void TestMainWindow::restoreAndPermanentDeleteFromDeletedSection() {
    MainWindow window;
    window.show();
    window.startNewChat();
    const QUuid id = window.currentSession()->id();

    window.requestDeleteSessionsForTest({id});
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("deleted"));
    QVERIFY(window.sessionForTest(id)->deletedAt().isValid());

    // Restore puts it back into the date-based tree.
    window.restoreSessionsForTest({id});
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));
    QVERIFY(!window.sessionForTest(id)->deletedAt().isValid());

    // Delete again, then permanently delete (with confirmation).
    window.requestDeleteSessionsForTest({id});
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("deleted"));
    clickModalButton(QMessageBox::Yes);
    window.permanentlyDeleteSessionsForTest({id});
    QVERIFY(!sidebarHasSession(window, id));
    QVERIFY(!window.sessionForTest(id));
}

// Chats that were deleted more than 30 days ago are purged permanently when
// the app starts: they are gone from the database and never loaded.
void TestMainWindow::chatsDeletedOver30DaysAgoArePurgedOnStartup() {
    const QUuid staleId = QUuid::createUuid();
    const QDateTime oldTime = QDateTime::currentDateTime().addDays(-40);
    {
        const QString dbPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                               QStringLiteral("/okapi.sqlite");
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        ChatSession seed(staleId, QStringLiteral("Stale deleted chat"), QStringLiteral("b"));
        seed.setCreatedAt(oldTime);
        seed.setLastActivityAt(oldTime);
        QVERIFY(db.insertSession(seed));
        QVERIFY(db.setSessionDeletedAt(staleId.toString(QUuid::WithoutBraces),
                                       QDateTime::currentDateTime().addDays(-31)));
    }
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(waitForAllSessionsLoaded(window));
    // Purged on startup: neither in memory nor in the sidebar nor in the DB.
    QVERIFY(!window.sessionForTest(staleId));
    QVERIFY(!sidebarHasSession(window, staleId));
    {
        const QString dbPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                               QStringLiteral("/okapi.sqlite");
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        QVERIFY(!db.sessionIds().contains(staleId.toString(QUuid::WithoutBraces)));
    }
}

// Topics can be created, renamed and deleted; the sidebar's "Topic" section
// mirrors them. Deleting a topic moves its chats back to the date tree (the
// chats themselves are not deleted).
void TestMainWindow::topicCreateRenameDeleteInSidebar() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.startNewChat();
    const QUuid id = window.currentSession()->id();
    auto *tree = window.findChild<QTreeWidget *>();
    QVERIFY(tree);
    QVERIFY(sectionItem(tree, QStringLiteral("topics")));

    const QString topicId = window.createTopicForTest(QStringLiteral("Research"));
    QVERIFY(!topicId.isEmpty());
    QCOMPARE(window.topicsForTest().size(), 1);
    auto *topic = topicItem(tree, topicId);
    QVERIFY(topic);
    QCOMPARE(topic->text(0), QStringLiteral("Research"));

    window.moveSessionToTopicForTest(id, topicId);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("topics"));
    QCOMPARE(sidebarTopicOf(window, id), topicId);

    window.renameTopicForTest(topicId, QStringLiteral("Science"));
    QCOMPARE(window.topicsForTest().first().name, QStringLiteral("Science"));
    topic = topicItem(tree, topicId);
    QVERIFY(topic);
    QCOMPARE(topic->text(0), QStringLiteral("Science"));

    // Deleting the topic keeps the chat but moves it back to the date tree.
    window.deleteTopicForTest(topicId);
    QVERIFY(window.topicsForTest().isEmpty());
    QVERIFY(!topicItem(tree, topicId));
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));
    QVERIFY(sidebarHasSession(window, id));
    QVERIFY(window.sessionForTest(id)->topicId().isEmpty());
}

void TestMainWindow::topicsOverviewListsOpensCreatesAndDeletes() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const int initialCount = static_cast<int>(window.topicsForTest().size());
    const QString first = window.createTopicForTest(QStringLiteral("Overview first"));
    const QString second = window.createTopicForTest(QStringLiteral("Overview second"));
    QVERIFY(!first.isEmpty());
    QVERIFY(!second.isEmpty());
    const QUuid chatId = window.currentSession()->id();
    window.moveSessionToTopicForTest(chatId, first);

    auto *overview = window.topicsPageForTest();
    auto *detail = window.topicPageForTest();
    auto *composerColumn = window.findChild<QWidget *>(QStringLiteral("composerColumn"));
    auto *tree = window.findChild<QTreeWidget *>();
    QVERIFY(overview);
    QVERIFY(detail);
    QVERIFY(composerColumn);
    QVERIFY(tree);
    auto *list = overview->findChild<QListWidget *>(QStringLiteral("topicsList"));
    auto *open = overview->findChild<QPushButton *>(QStringLiteral("topicsOpenButton"));
    auto *create = overview->findChild<QPushButton *>(QStringLiteral("topicsNewButton"));
    auto *remove = overview->findChild<QPushButton *>(QStringLiteral("topicsDeleteButton"));
    QVERIFY(list);
    QVERIFY(open);
    QVERIFY(create);
    QVERIFY(remove);
    const auto selectRow = [list](const QString &topicId) {
        for (int i = 0; i < list->count(); ++i) {
            if (list->item(i)->data(Qt::UserRole).toString() != topicId)
                continue;
            list->setCurrentRow(i);
            return true;
        }
        return false;
    };

    emit tree->itemClicked(sectionItem(tree, QStringLiteral("topics")), 0);
    QVERIFY(window.topicsOverviewActiveForTest());
    QVERIFY(overview->isVisible());
    QVERIFY(detail->isHidden());
    QVERIFY(composerColumn->isHidden());
    QCOMPARE(list->count(), initialCount + 2);

    QVERIFY(selectRow(second));
    open->click();
    QCOMPARE(window.currentTopicIdForTest(), second);
    QVERIFY(!window.topicsOverviewActiveForTest());
    QVERIFY(detail->isVisible());
    QVERIFY(overview->isHidden());

    emit tree->itemClicked(sectionItem(tree, QStringLiteral("topics")), 0);
    QVERIFY(window.topicsOverviewActiveForTest());
    QVERIFY(selectRow(first));
    remove->click();
    QCOMPARE(static_cast<int>(window.topicsForTest().size()), initialCount + 1);
    QCOMPARE(list->count(), initialCount + 1);
    QVERIFY(!selectRow(first));
    QVERIFY(window.topicsOverviewActiveForTest());
    QVERIFY(overview->isVisible());
    QVERIFY(window.sessionForTest(chatId));
    QVERIFY(window.sessionForTest(chatId)->topicId().isEmpty());

    bool dialogSeen = false;
    QTimer::singleShot(0, &window, [&dialogSeen]() {
        QWidget *dialog = QApplication::activeModalWidget();
        if (!dialog)
            return;
        auto *name = dialog->findChild<QLineEdit *>(QStringLiteral("topicNameEdit"));
        auto *createButton = dialog->findChild<QPushButton *>(QStringLiteral("topicCreateButton"));
        if (!name || !createButton) {
            dialog->close();
            return;
        }
        dialogSeen = true;
        name->setText(QStringLiteral("Created from overview"));
        createButton->click();
    });
    QTimer failsafe;
    failsafe.setSingleShot(true);
    connect(&failsafe, &QTimer::timeout, &window, []() {
        if (QWidget *dialog = QApplication::activeModalWidget())
            dialog->close();
    });
    failsafe.start(5000);
    create->click();
    failsafe.stop();

    QVERIFY(dialogSeen);
    QCOMPARE(static_cast<int>(window.topicsForTest().size()), initialCount + 2);
    const QString created = window.currentTopicIdForTest();
    QVERIFY(!created.isEmpty());
    QVERIFY(created != first);
    QVERIFY(created != second);
    QCOMPARE(window.topicsForTest().constLast().name, QStringLiteral("Created from overview"));
    QVERIFY(!window.topicsOverviewActiveForTest());
    QVERIFY(detail->isVisible());
    QVERIFY(overview->isHidden());

    const QString dbPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                           QStringLiteral("/okapi.sqlite");
    {
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        QVERIFY(!db.loadTopic(first).has_value());
        QVERIFY(db.loadTopic(second).has_value());
        QVERIFY(db.loadTopic(created).has_value());
    }
    window.deleteTopicForTest(created);
    window.deleteTopicForTest(second);
}

void TestMainWindow::topicPageSelectionAndNewChatInheritance() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const QUuid initialId = window.currentSession()->id();
    const QString topicId = window.createTopicForTest(QStringLiteral("Research"));
    auto *page = window.topicPageForTest();
    auto *composerColumn = window.findChild<QWidget *>(QStringLiteral("composerColumn"));
    QVERIFY(page);
    QVERIFY(composerColumn);

    window.selectTopicForTest(topicId);
    QVERIFY(!window.currentSession());
    QCOMPARE(window.currentTopicIdForTest(), topicId);
    QVERIFY(page->isVisible());
    QVERIFY(!composerColumn->isVisible());
    page->findChild<QPlainTextEdit *>(QStringLiteral("topicContextEdit"))
        ->setPlainText(QStringLiteral("Unsaved topic context"));

    window.startNewChat();
    ChatSession *first = window.currentSession();
    QVERIFY(first);
    QCOMPARE(first->topicId(), topicId);
    QVERIFY(window.currentTopicIdForTest().isEmpty());
    QVERIFY(page->isHidden());
    QVERIFY(composerColumn->isVisible());

    const QString dbPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                           QStringLiteral("/okapi.sqlite");
    {
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        QCOMPARE(db.loadTopic(topicId)->context, QStringLiteral("Unsaved topic context"));
        QCOMPARE(db.queryScalar(QStringLiteral("SELECT COUNT(*) FROM sessions WHERE id = '%1'")
                                    .arg(first->id().toString(QUuid::WithoutBraces)))
                     .toInt(),
                 0);
    }

    window.startNewChat();
    ChatSession *second = window.currentSession();
    QVERIFY(second);
    QVERIFY(second != first);
    QCOMPARE(second->topicId(), topicId);

    window.selectTopicForTest(topicId);
    QVERIFY(page->isVisible());
    window.renameTopicForTest(topicId, QStringLiteral("Science"));
    QCOMPARE(page->findChild<QLabel *>(QStringLiteral("topicTitleLabel"))->text(),
             QStringLiteral("Science"));
    window.deleteTopicForTest(topicId);
    QVERIFY(window.currentSession());
    QVERIFY(window.currentTopicIdForTest().isEmpty());
    QVERIFY(page->isHidden());
    QVERIFY(composerColumn->isVisible());
    QVERIFY(window.sessionForTest(initialId));
}

void TestMainWindow::topicDialogDataPersistsAndContextMenuChatUsesTarget() {
    QTemporaryDir allowed;
    QVERIFY(allowed.isValid());
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    ImageAttachment image;
    image.fileName = QStringLiteral("pixel.png");
    image.data = QByteArrayLiteral("image");
    FileAttachment file;
    file.fileName = QStringLiteral("notes.txt");
    file.extractedText = QStringLiteral("Dialog file text");
    const QVector<TopicDirectory> directories{
        {.path = QFileInfo(allowed.path()).canonicalFilePath(),
         .hint = QStringLiteral("Dialog directory hint")}};
    QString error;
    const QString target = window.createTopicWithContextForTest(
        QStringLiteral("Target"), QStringLiteral("Dialog context"), {image}, {file}, directories,
        &error);
    QVERIFY2(!target.isEmpty(), qPrintable(error));
    const QString other = window.createTopicForTest(QStringLiteral("Other"));
    QVERIFY(!other.isEmpty());

    window.selectTopicForTest(other);
    window.startNewChatInTopicForTest(target);
    ChatSession *session = window.currentSession();
    QVERIFY(session);
    QCOMPARE(session->topicId(), target);
    QVERIFY(window.currentTopicIdForTest().isEmpty());

    const QString dbPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                           QStringLiteral("/okapi.sqlite");
    {
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        const auto stored = db.loadTopic(target);
        QVERIFY(stored.has_value());
        QCOMPARE(stored->context, QStringLiteral("Dialog context"));
        QCOMPARE(stored->images.size(), 1);
        QCOMPARE(stored->images.constFirst().data, QByteArrayLiteral("image"));
        QCOMPARE(stored->files.size(), 1);
        QCOMPARE(stored->files.constFirst().extractedText, QStringLiteral("Dialog file text"));
        QCOMPARE(stored->directories.size(), 1);
        QCOMPARE(stored->directories.constFirst().hint, QStringLiteral("Dialog directory hint"));
        QCOMPARE(db.queryScalar(QStringLiteral("SELECT COUNT(*) FROM sessions WHERE id = '%1'")
                                    .arg(session->id().toString(QUuid::WithoutBraces)))
                     .toInt(),
                 0);
    }

    window.deleteTopicForTest(other);
    window.deleteTopicForTest(target);
}

void TestMainWindow::topicChatsTabOpensChatsAndStartsNewChat() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const QString topicId = window.createTopicForTest(QStringLiteral("Target"));
    const QString other = window.createTopicForTest(QStringLiteral("Other"));
    QVERIFY(!topicId.isEmpty());
    QVERIFY(!other.isEmpty());
    window.startNewChatInTopicForTest(topicId);
    ChatSession *existing = window.currentSession();
    QVERIFY(existing);

    window.selectTopicForTest(other);
    window.selectTopicForTest(topicId);
    auto *page = window.topicPageForTest();
    auto *tabs = page->findChild<QTabWidget *>(QStringLiteral("topicTabs"));
    auto *chats = page->findChild<QListWidget *>(QStringLiteral("topicChatsList"));
    auto *open = page->findChild<QPushButton *>(QStringLiteral("topicOpenChatButton"));
    auto *newChat = page->findChild<QPushButton *>(QStringLiteral("topicNewChatButton"));
    QVERIFY(tabs);
    QVERIFY(chats);
    QVERIFY(open);
    QVERIFY(newChat);
    QCOMPARE(chats->count(), 1);
    QCOMPARE(QUuid(chats->item(0)->data(Qt::UserRole).toString()), existing->id());

    tabs->setCurrentIndex(2);
    chats->setCurrentRow(0);
    open->click();
    QCOMPARE(window.currentSession()->id(), existing->id());
    QVERIFY(page->isHidden());

    window.selectTopicForTest(topicId);
    tabs->setCurrentIndex(2);
    newChat->click();
    ChatSession *created = window.currentSession();
    QVERIFY(created);
    QVERIFY(created != existing);
    QCOMPARE(created->topicId(), topicId);
    QVERIFY(page->isHidden());

    window.deleteTopicForTest(other);
    window.deleteTopicForTest(topicId);
}

void TestMainWindow::topicContextIsInjectedIntoGuiModelCalls() {
    QTemporaryDir allowed;
    QVERIFY(allowed.isValid());
    const QString filePath = allowed.filePath(QStringLiteral("topic.txt"));
    {
        QFile file(filePath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QVERIFY(file.write(QByteArrayLiteral("GUI topic file text")) > 0);
    }

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto &registry = window.registryForTest();
    auto &backend = registry.add(QStringLiteral("Topic backend"), BackendKind::Ollama);
    backend.baseUrl = QStringLiteral("http://127.0.0.1:9");
    backend.enabled = true;
    registry.save();
    window.builtinSettingsForTest().setReadDirectories({allowed.path()});
    window.builtinSettingsForTest().setReadWriteDirectories({});

    const QString topicId = window.createTopicForTest(QStringLiteral("GUI topic"));
    window.selectTopicForTest(topicId);
    auto *page = window.topicPageForTest();
    page->findChild<QPlainTextEdit *>(QStringLiteral("topicContextEdit"))
        ->setPlainText(QStringLiteral("GUI topic context"));
    page->findChild<QPushButton *>(QStringLiteral("topicSaveContextButton"))->click();
    QString error;
    QVERIFY2(page->addFile(filePath, &error), qPrintable(error));
    QVERIFY2(page->addDirectory(allowed.path(), QStringLiteral("GUI directory hint"), &error),
             qPrintable(error));

    window.startNewChat();
    ChatSession *session = window.currentSession();
    QVERIFY(session);
    QCOMPARE(session->topicId(), topicId);
    session->setBackendId(backend.id.toString());
    session->setModel(QStringLiteral("mock-model"));
    window.sendTextForTest(QStringLiteral("Question"));

    const auto &messages = session->messages();
    QCOMPARE(messages.size(), 3);
    QCOMPARE(messages.constFirst().role, Role::System);
    const Message &system = messages.constFirst();
    QVERIFY(system.content.contains(QStringLiteral("GUI topic context")));
    QVERIFY(system.content.contains(QStringLiteral("GUI directory hint")));
    QVERIFY(system.content.contains(QFileInfo(allowed.path()).canonicalFilePath()));
    QVERIFY(system.textForModel().contains(QStringLiteral("GUI topic file text")));
    QCOMPARE(system.files.size(), 1);
    QCOMPARE(std::ranges::count_if(
                 messages, [](const Message &message) { return message.role == Role::System; }),
             1);

    const QString dbPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                           QStringLiteral("/okapi.sqlite");
    ChatDatabase db;
    QVERIFY(db.open(dbPath));
    const auto stored = db.messagesForSession(session->id().toString(QUuid::WithoutBraces));
    QCOMPARE(std::ranges::count_if(stored,
                                   [](const StoredMessage &message) {
                                       return message.role == QLatin1String("user");
                                   }),
             1);
    for (const StoredMessage &message : stored) {
        QVERIFY(message.role != QLatin1String("system"));
        QVERIFY(!message.content.contains(QStringLiteral("GUI topic context")));
        QVERIFY(message.images.isEmpty());
        QVERIFY(message.files.isEmpty());
    }
    db.close();
    window.deleteTopicForTest(topicId);
}

// A topic assignment survives a restart: it is persisted in the database and
// loaded back into the sidebar.
void TestMainWindow::topicAssignmentIsPersisted() {
    const QUuid id = QUuid::createUuid();
    const QString topicId = QStringLiteral("topic-persist-1");
    const QString dbPath = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) +
                           QStringLiteral("/okapi.sqlite");
    {
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        ChatSession seed(id, QStringLiteral("Seed chat"), QStringLiteral("b"));
        QVERIFY(db.insertSession(seed));
        QVERIFY(db.insertTopic(topicId, QStringLiteral("Research")));
    }
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    // The topic and the session were loaded from the database (other tests
    // share the same database file, so assert on the specific topic id).
    bool topicLoaded = false;
    for (const auto &topic : window.topicsForTest()) {
        if (topic.id == topicId) {
            topicLoaded = true;
            QCOMPARE(topic.name, QStringLiteral("Research"));
        }
    }
    QVERIFY(topicLoaded);
    QVERIFY(window.sessionForTest(id));
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));
    QVERIFY(sidebarTopicOf(window, id).isEmpty());

    window.moveSessionToTopicForTest(id, topicId);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("topics"));
    QCOMPARE(sidebarTopicOf(window, id), topicId);
    {
        ChatDatabase db;
        QVERIFY(db.open(dbPath));
        QCOMPARE(db.queryScalar(QStringLiteral("SELECT topic_id FROM sessions WHERE id = '%1'")
                                    .arg(id.toString(QUuid::WithoutBraces)))
                     .toString(),
                 topicId);
    }
}

// "Move to topic" puts the chat under the topic; "Remove from topic" puts it
// back into the date tree.
void TestMainWindow::moveChatToTopicAndRemoveFromTopic() {
    MainWindow window;
    window.show();
    window.startNewChat();
    const QUuid id = window.currentSession()->id();
    const QString topicId = window.createTopicForTest(QStringLiteral("Research"));
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));

    window.moveSessionToTopicForTest(id, topicId);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("topics"));
    QCOMPARE(sidebarTopicOf(window, id), topicId);
    QCOMPARE(window.sessionForTest(id)->topicId(), topicId);

    window.removeSessionFromTopicForTest(id);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));
    QVERIFY(sidebarTopicOf(window, id).isEmpty());
    QVERIFY(window.sessionForTest(id)->topicId().isEmpty());
}

// Pin and topic are mutually exclusive: pinning a chat in a topic moves it
// to "Pinned"; moving a pinned chat into a topic unpins it.
void TestMainWindow::pinAndTopicAreMutuallyExclusive() {
    MainWindow window;
    window.show();
    window.startNewChat();
    const QUuid id = window.currentSession()->id();
    const QString topicId = window.createTopicForTest(QStringLiteral("Research"));

    window.moveSessionToTopicForTest(id, topicId);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("topics"));

    window.pinChatForTest(id, true);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("pinned"));
    QVERIFY(window.sessionForTest(id)->topicId().isEmpty());
    QVERIFY(window.sessionForTest(id)->pinned());

    window.moveSessionToTopicForTest(id, topicId);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("topics"));
    QCOMPARE(sidebarTopicOf(window, id), topicId);
    QVERIFY(!window.sessionForTest(id)->pinned());
}

// Renaming a chat (context menu "Rename") updates the session and the
// sidebar item.
void TestMainWindow::renameChatUpdatesSidebar() {
    MainWindow window;
    window.show();
    window.startNewChat();
    const QUuid id = window.currentSession()->id();

    window.renameSessionForTest(id, QStringLiteral("My renamed chat"));
    QCOMPARE(window.sessionForTest(id)->title(), QStringLiteral("My renamed chat"));
    auto *tree = window.findChild<QTreeWidget *>();
    QVERIFY(tree);
    auto *item = findSessionItem(tree, id);
    QVERIFY(item);
    QCOMPARE(item->text(0), QStringLiteral("My renamed chat"));
}

// Drag&drop moves chats between the top-level sections and topics: onto a
// topic ("topics" + topic id), "Pinned", "Date", the "Topic" header (leave
// the topic) and "Deleted" (soft delete); dragging out of "Deleted"
// restores the chat into the target.
void TestMainWindow::dragAndDropMovesChatsBetweenSectionsAndTopics() {
    MainWindow window;
    window.show();
    window.startNewChat();
    const QUuid id = window.currentSession()->id();
    const QString topicId = window.createTopicForTest(QStringLiteral("Research"));

    window.dropSessionsForTest({id}, QStringLiteral("topics"), topicId);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("topics"));
    QCOMPARE(sidebarTopicOf(window, id), topicId);

    window.dropSessionsForTest({id}, QStringLiteral("pinned"));
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("pinned"));
    QVERIFY(sidebarTopicOf(window, id).isEmpty());
    QVERIFY(window.sessionForTest(id)->pinned());

    window.dropSessionsForTest({id}, QStringLiteral("date"));
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));
    QVERIFY(!window.sessionForTest(id)->pinned());

    window.dropSessionsForTest({id}, QStringLiteral("topics"));
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));
    QVERIFY(sidebarTopicOf(window, id).isEmpty());

    window.dropSessionsForTest({id}, QStringLiteral("deleted"));
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("deleted"));
    QVERIFY(window.sessionForTest(id)->deletedAt().isValid());

    // Dragging the deleted chat onto a topic restores it into that topic.
    window.dropSessionsForTest({id}, QStringLiteral("topics"), topicId);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("topics"));
    QCOMPARE(sidebarTopicOf(window, id), topicId);
    QVERIFY(!window.sessionForTest(id)->deletedAt().isValid());
}

// Deleting a chat does not expand the "Deleted" section automatically.
void TestMainWindow::deletedSectionNotExpandedAfterDelete() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const QUuid id = window.currentSession()->id();
    auto *tree = window.findChild<QTreeWidget *>();
    QVERIFY(tree);
    auto *deletedSection = sectionItem(tree, QStringLiteral("deleted"));
    QVERIFY(deletedSection);
    QVERIFY(!deletedSection->isExpanded());

    window.requestDeleteSessionsForTest({id});
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("deleted"));
    deletedSection = sectionItem(tree, QStringLiteral("deleted"));
    QVERIFY(deletedSection);
    QVERIFY(!deletedSection->isExpanded());
}

// Regression test: dropping a chat onto a topic (drag & drop) must keep it
// visible under that topic right away.
//
// The sidebar translates a drop into sessionsDropped() in an event filter, so
// the tree's own drop handling never runs. QAbstractItemView::startDrag()
// still treats the drag as an internal move and, once QDrag::exec() returns a
// MoveAction, deletes the selected rows from the view's model
// (clearOrRemove()). If the tree were rebuilt inside the drop handler, those
// rows would be the freshly rebuilt ones and the dropped chat would disappear
// until the next restart (its topic assignment is persisted, so it comes back
// then). The test drives the event filter directly because a real drop is only
// delivered while a QDrag is running, and emulates the row removal afterwards.
void TestMainWindow::dragAndDropIntoTopicKeepsChatVisible() {
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    window.startNewChat();
    const QUuid id = window.currentSession()->id();
    const QString topicId = window.createTopicForTest(QStringLiteral("Research"));

    auto *sidebar = window.findChild<Sidebar *>();
    QVERIFY(sidebar);
    auto *tree = window.findChild<QTreeWidget *>();
    QVERIFY(tree);
    auto *topic = topicItem(tree, topicId);
    QVERIFY(topic);
    topic->setExpanded(true);
    auto *chat = findSessionItem(tree, id);
    QVERIFY(chat);
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("date"));
    // Select the chat that is being dragged (a real drag starts on the
    // selected item), then bring the topic into view: earlier tests share the
    // chat database, so the tree may have to scroll.
    tree->expandItem(chat->parent());
    tree->setCurrentItem(chat, 0, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    QVERIFY(tree->selectedItems().contains(chat));
    tree->scrollToItem(topic);
    QTest::qWait(10);
    const QPoint topicCenter = tree->visualItemRect(topic).center();
    QCOMPARE(tree->itemAt(topicCenter), topic);

    QMimeData mimeData;
    QDropEvent drop(QPointF(topicCenter), Qt::MoveAction, &mimeData, Qt::LeftButton,
                    Qt::NoModifier);
    QVERIFY(sidebar->eventFilter(tree->viewport(), &drop));
    QVERIFY(drop.isAccepted());

    // What QAbstractItemView::startDrag() does once the drag has finished.
    const QItemSelection selection = tree->selectionModel()->selection();
    for (const auto &range : selection) {
        tree->model()->removeRows(range.top(), range.bottom() - range.top() + 1, range.parent());
    }
    QTest::qWait(10);

    QVERIFY(window.sessionForTest(id));
    QCOMPARE(window.sessionForTest(id)->topicId(), topicId);
    QVERIFY(sidebarHasSession(window, id));
    QCOMPARE(sidebarSectionOf(window, id), QStringLiteral("topics"));
    QCOMPARE(sidebarTopicOf(window, id), topicId);
}

namespace {

// What the stub cheap-default backend answers and what it recorded from the
// title request.
struct TitleStubState {
    QString answer = QStringLiteral("Generated chat title");
    int requests = 0;
    QString lastModel;
    QString lastPrompt;
};

class TitleStubBackend : public IBackend {
public:
    TitleStubBackend(BackendConfig config, TitleStubState *state)
        : IBackend(std::move(config)), m_state(state) {}

    void listModels() override {}

    void sendMessage(ChatSession *session, const QString &model,
                     const QUuid &continueMessageId = {}) override {
        ++m_state->requests;
        m_state->lastModel = model;
        if (!session->messages().isEmpty())
            m_state->lastPrompt = session->messages().constFirst().content;
        QString accumulated;
        QString accumulatedReasoning;
        const QUuid id =
            beginAssistantMessage(session, continueMessageId, accumulated, accumulatedReasoning);
        QTimer::singleShot(0, this, [this, id] {
            emit tokenReceived(id, m_state->answer);
            emit finished(id);
        });
    }

    void cancel() override {}

private:
    TitleStubState *m_state;
};

std::function<std::unique_ptr<IBackend>(const BackendConfig &)>
titleStubFactory(TitleStubState *state) {
    return [state](const BackendConfig &config) {
        return std::unique_ptr<IBackend>(new TitleStubBackend(config, state));
    };
}

// Adds a backend in a throwaway window and returns its id, so the window under
// test finds it in its registry.
QString addCheapDefaultBackend() {
    MainWindow seed;
    seed.show();
    const QString id = seed.registryForTest()
                           .add(QStringLiteral("Cheap backend"), BackendKind::Ollama)
                           .id.toString();
    seed.registryForTest().save();
    return id;
}

// Persists the cheap default the way the Defaults settings page does; an empty
// backend id/model clears it again.
void setCheapDefaultModel(const QString &backendId, const QString &model) {
    ModelDefaults defaults;
    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    defaults.load(settings);
    defaults.setCheapDefault({.backendId = backendId, .model = model});
    defaults.save(settings);
    settings.sync();
}

} // namespace

// A configured cheap default model names the chat after the first assistant
// answer and, once more, after the third one: the model knows the topic by
// then and the chat may have changed direction. The second answer leaves the
// title (and the model) alone.
void TestMainWindow::cheapDefaultModelNamesTheChat() {
    const QString backendId = addCheapDefaultBackend();
    setCheapDefaultModel(backendId, QStringLiteral("cheap-model"));

    TitleStubState state;
    state.answer = QStringLiteral("Qt 6 port");
    MainWindow window;
    window.setTitleBackendFactoryForTest(titleStubFactory(&state));
    window.show();
    window.startNewChat();
    ChatSession *session = window.currentSession();
    QVERIFY(session);
    session->appendMessage(Role::User, QStringLiteral("How do I port the app to Qt 6?"));

    window.simulateFinishedAssistantTurnForTest(QStringLiteral("Start with the build system."));
    QTRY_COMPARE(session->title(), QStringLiteral("Qt 6 port"));
    QCOMPARE(state.requests, 1);
    QCOMPARE(state.lastModel, QStringLiteral("cheap-model"));
    QVERIFY(state.lastPrompt.contains(QStringLiteral("How do I port the app to Qt 6?")));

    session->appendMessage(Role::User, QStringLiteral("And the build system?"));
    window.simulateFinishedAssistantTurnForTest(QStringLiteral("Use CMake."));
    QTest::qWait(50);
    QCOMPARE(state.requests, 1);
    QCOMPARE(session->title(), QStringLiteral("Qt 6 port"));

    state.answer = QStringLiteral("Qt 6 build setup");
    session->appendMessage(Role::User, QStringLiteral("Anything else?"));
    window.simulateFinishedAssistantTurnForTest(QStringLiteral("That is all."));
    QTRY_COMPARE(session->title(), QStringLiteral("Qt 6 build setup"));
    QCOMPARE(state.requests, 2);

    setCheapDefaultModel(QString(), QString());
}

// A title the user typed is never overwritten, not even by the first or third
// answer of a chat with a cheap default model configured.
void TestMainWindow::cheapDefaultModelKeepsUserTitle() {
    const QString backendId = addCheapDefaultBackend();
    setCheapDefaultModel(backendId, QStringLiteral("cheap-model"));

    TitleStubState state;
    QUuid sessionId;
    {
        MainWindow window;
        window.setTitleBackendFactoryForTest(titleStubFactory(&state));
        window.show();
        window.startNewChat();
        ChatSession *session = window.currentSession();
        QVERIFY(session);
        sessionId = session->id();
        window.renameSessionForTest(sessionId, QStringLiteral("My own title"));
        QVERIFY(session->titleUserSet());

        session->appendMessage(Role::User, QStringLiteral("How do I port the app to Qt 6?"));
        window.simulateFinishedAssistantTurnForTest(QStringLiteral("Start with the build system."));
        QTest::qWait(100);
        QCOMPARE(session->title(), QStringLiteral("My own title"));
        // No title is requested at all for a chat the user named.
        QCOMPARE(state.requests, 0);
    }

    // The marker is stored with the chat, so a restart keeps the title safe.
    MainWindow reopened;
    reopened.show();
    ChatSession *restored = reopened.sessionForTest(sessionId);
    QVERIFY(restored);
    QCOMPARE(restored->title(), QStringLiteral("My own title"));
    QVERIFY(restored->titleUserSet());

    restored->appendMessage(Role::User, QStringLiteral("Thanks."));
    reopened.simulateFinishedAssistantTurnForTest(QStringLiteral("You are welcome."));
    QTest::qWait(100);
    QCOMPARE(restored->title(), QStringLiteral("My own title"));
    QCOMPARE(state.requests, 0);

    setCheapDefaultModel(QString(), QString());
}

// Without a cheap default model nothing is requested: the title keeps coming
// from the first user message.
void TestMainWindow::noCheapDefaultModelLeavesTheTitleAlone() {
    setCheapDefaultModel(QString(), QString());

    TitleStubState state;
    MainWindow window;
    window.setTitleBackendFactoryForTest(titleStubFactory(&state));
    window.show();
    window.startNewChat();
    ChatSession *session = window.currentSession();
    QVERIFY(session);
    session->appendMessage(Role::User, QStringLiteral("How do I port the app to Qt 6?"));
    QCOMPARE(session->title(), QStringLiteral("How do I port the app to Qt 6?"));

    window.simulateFinishedAssistantTurnForTest(QStringLiteral("Start with the build system."));
    QTest::qWait(100);
    QCOMPARE(state.requests, 0);
    QCOMPARE(session->title(), QStringLiteral("How do I port the app to Qt 6?"));
}

#include "tst_mainwindow.moc"
