#include "ui/mainwindow.h"

#include "backends/backendfactory.h"
#include "backends/ibackend.h"
#include "core/apppaths.h"
#include "core/attachmentopener.h"
#include "core/audiorecorder.h"
#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "core/chattitlegenerator.h"
#include "core/tooldebug.h"
#include "core/topiccontext.h"
#include "core/ttsplayer.h"
#include "storage/chatdatabase.h"
#include "ui/composer.h"
#include "ui/followuppanel.h"
#include "ui/settingsdialog.h"
#include "ui/sidebar.h"
#include "ui/theme.h"
#include "ui/topicdialog.h"
#include "ui/topicpage.h"
#include "ui/topicspage.h"
#include "ui/webchatview.h"

// The generated ui_mainwindow.h refers to the promoted widgets by their plain
// class names (Qt Designer cannot handle namespaced class names and drops
// them on save), so make the okapi:: names visible at global scope here.
using okapi::Composer;
using okapi::ModelPickerButton;
using okapi::Sidebar;
using okapi::WebChatView;

#include "ui_mainwindow.h"

#include <QApplication>
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFrame>
#include <QIcon>
#include <QInputDialog>
#include <QJsonDocument>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QSettings>
#include <QShortcut>
#include <QSize>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyleHints>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace okapi {

namespace {

constexpr int kMessagesPerPage = 50;
// Delay before the background prefetch of recent chats starts, so first
// paint is never delayed by disk I/O for chat history.
constexpr int kPrefetchDelayMs = 300;
// Minimum height of the chat history area when the composer splitter is
// dragged; the composer column minimum is UiSettings::kMinComposerHeight.
constexpr int kMinChatHeight = 120;
// Batch size for background streaming of older session metadata.
constexpr int kSessionLoadBatchSize = 25;

// Short status-bar text for a stream failure: only the error class and the
// HTTP status code, e.g. "Client error: HTTP 402". The full server message
// is shown in a dialog instead (see onStreamFailed).
QString shortStreamErrorText(int httpStatus) {
    if (httpStatus >= 500)
        return QObject::tr("Server error: HTTP %1").arg(httpStatus);
    if (httpStatus >= 400)
        return QObject::tr("Client error: HTTP %1").arg(httpStatus);
    return QObject::tr("Error");
}

// Icon of the sidebar toggle button: the bundled Breeze symbolic icon
// (sidebar-expand-left), recolored to the palette text color like the
// other toolbar icons.
QIcon sidebarToggleIcon() {
    return themedIcon(QStringLiteral(":/resources/icons/sidebar-expand-left-symbolic.svg"));
}

// Rich-text version of a backend error message with clickable links, for the
// error dialog (server messages often contain URLs, e.g. billing pages).
QString linkifiedErrorText(const QString &error) {
    static const QRegularExpression urlPattern(QStringLiteral(R"re((https?://[^\s<>"']+))re"));
    QString escaped = error.toHtmlEscaped();
    escaped.replace(urlPattern, QStringLiteral(R"re(<a href="\1">\1</a>)re"));
    return escaped;
}

} // namespace

namespace {

void appendStoredMessage(ChatSession *session, const StoredMessage &stored) {
    const Message message = messageFromStored(stored);
    if (!message.id.isNull())
        session->appendMessage(message);
}

int historyMessageCount(const ChatSession *session) {
    return static_cast<int>(std::ranges::count_if(
        session->messages(), [](const Message &message) { return message.role != Role::System; }));
}

} // namespace

// Per-chat state of one in-flight model turn: the backend instance streaming
// it and the bookkeeping the stream handlers need. Chats run in parallel, so
// every value that used to be a singleton in the main window lives here now.
struct StreamContext {
    ChatSession *session = nullptr;
    std::unique_ptr<IBackend> backend;
    bool streaming = false;
    bool runningTools = false; // a tool-call round is in progress
    bool pauseAfterToolResults = false;
    int pendingToolRounds = 0;
    QUuid streamedMessageId;
    int streamedTokens = 0;
    QDateTime firstToken;
};

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent), m_mcpManager(&m_mcpRegistry), m_builtinManager(&m_builtinSettings) {
    setWindowTitle(tr("Okapi"));
    resize(1100, 720);

    if (!openDatabase())
        setStatusBase(tr("Warning: chat storage unavailable, chats will not be "
                         "persisted."));
    loadBackendsFromDatabase();
    loadMcpServersFromDatabase();
    loadSttSettingsFromDatabase();
    loadSystemPrompt();
    loadModelDefaults();
    loadLastModels();
    loadShortcuts();
    loadUiSettings();
    loadBuiltinSettings();
    m_systemPrompt.setBuiltinSettings(&m_builtinSettings);
    // Apply the theme before setupUi() creates any widgets, so icons created
    // in constructors (themedIcon) already use the correct palette.
    m_darkMode = applyTheme(m_uiSettings.theme());
    loadPromptTemplates();

    setupUi();
    setupConnections();

    // Voice input setup needs the composer, which setupUi() creates.
    configureVoiceInput();

    // TTS setup needs m_speakButton, which setupUi() creates.
    loadTtsSettingsFromDatabase();
    configureTts();

    m_mcpManager.reload();
    onBuiltinToolsChanged();
    onMcpToolsChanged();

    onBackendChanged();
    refreshSidebar();

    // Always start on a fresh chat: reopening the last chat would read its
    // full content (images, thumbnails) before the window is shown. Recent
    // chats are prefetched in the background, older ones load on demand when
    // selected.
    createSession();
    refreshFrequentlyUsedModels();
    // Stream older session metadata from a background thread; the UI thread
    // applies the batches via drainSessionLoadQueue().
    QTimer::singleShot(0, this, [this]() { loadRemainingSessions(); });
    // Drains background prefetch results and session-load batches on the UI
    // thread; the workers only append to the shared queues, so they never
    // touch this window.
    m_prefetchDrainTimer = new QTimer(this);
    m_prefetchDrainTimer->setInterval(100);
    connect(m_prefetchDrainTimer, &QTimer::timeout, this, [this]() {
        drainPrefetchResults();
        drainSessionLoadQueue();
    });
    m_prefetchDrainTimer->start();
    QTimer::singleShot(kPrefetchDelayMs, this, [this]() { prefetchRecentSessions(); });
    // Warm the audio backend once after startup: the first QMediaDevices
    // query initializes PulseAudio/PipeWire and can block noticeably, which
    // otherwise surfaces as a delay when the settings dialog's STT/TTS pages
    // enumerate audio devices for the first time. Run it on a thread-pool
    // thread so the UI thread never blocks on audio backend initialization.
    QThreadPool::globalInstance()->start([] {
        // Results are intentionally unused; the calls only warm the backend.
        static_cast<void>(AudioRecorder::availableInputDevices());
        static_cast<void>(TtsPlayer::availableOutputDevices());
    });
}

void MainWindow::showEvent(QShowEvent *event) {
    QMainWindow::showEvent(event);
    // The chat composer is where a conversation starts: focus it on every
    // show of the main window (first launch and re-show alike) so the user
    // can start typing immediately.
    if (m_topicsOverviewActive && m_topicsPage)
        m_topicsPage->focusTopicList();
    else if (!m_currentTopicId.isEmpty() && m_topicPage)
        m_topicPage->focusContext();
    else if (m_composer)
        m_composer->focusInput();
    applyComposerHeight();
}

void MainWindow::setupUi() {
    // The whole main-window layout is loaded from ui/mainwindow.ui
    // (AUTOUIC); the m_* widget members are assigned from the generated
    // Ui::MainWindow struct.
    m_ui = std::make_unique<Ui::MainWindow>();
    m_ui->setupUi(this);

    m_toolBar = m_ui->mainToolBar;
    m_newChatButton = m_ui->newChatButton;
    m_toggleSidebarButton = m_ui->toggleSidebarButton;
    m_toggleBrowserButton = m_ui->toggleBrowserButton;
    m_promptTemplateButton = m_ui->promptTemplateButton;
    m_settingsButton = m_ui->settingsButton;
    m_sidebar = m_ui->sidebar;
    m_chatView = m_ui->chatView;
    m_emptyLabel = m_ui->emptyLabel;
    m_composer = m_ui->composer;
    m_composerColumn = m_ui->composerColumn;
    m_followUpPanel = new FollowUpPanel(m_composerColumn);
    m_ui->composerColumnLayout->insertWidget(0, m_followUpPanel);
    m_rightSplitter = m_ui->rightSplitter;
    m_modelPicker = m_ui->modelPicker;
    m_sendButton = m_ui->sendButton;
    m_stopButton = m_ui->stopButton;
    m_cancelEditButton = m_ui->cancelEditButton;
    m_speakButton = m_ui->speakButton;
    m_topicPage = new TopicPage(&m_database, &m_builtinSettings, m_ui->chatViewHost);
    m_ui->chatMarginLayout->addWidget(m_topicPage);
    m_topicPage->hide();
    m_topicsPage = new TopicsPage(m_ui->chatViewHost);
    m_ui->chatMarginLayout->addWidget(m_topicsPage);
    m_topicsPage->hide();

    m_ui->browserHostLayout->addWidget(m_builtinManager.browserStack());
    m_ui->contentSplitter->setStretchFactor(0, 1);
    m_ui->contentSplitter->setStretchFactor(1, 1);
    m_ui->contentSplitter->setSizes({700, 500});

    // Icons need the current theme (re-set on theme changes as well).
    m_newChatButton->setIcon(
        themedIcon(QStringLiteral(":/resources/icons/contact-new-symbolic.svg")));
    m_toggleBrowserButton->setIcon(themedIcon(QStringLiteral(":/resources/icons/globe.svg")));
    m_settingsButton->setIcon(
        themedIcon(QStringLiteral(":/resources/icons/settings-configure-symbolic.svg")));
    setupPromptTemplateButton();
    const QKeySequence newChatSequence = m_shortcuts.sequence(QStringLiteral("newChat"));
    m_newChatButton->setToolTip(
        tr("Start a new chat (%1)").arg(newChatSequence.toString(QKeySequence::NativeText)));
    const QKeySequence sidebarSequence = m_shortcuts.sequence(QStringLiteral("toggleSidebar"));
    m_toggleSidebarButton->setToolTip(tr("Show/hide the chat history (%1)")
                                          .arg(sidebarSequence.toString(QKeySequence::NativeText)));
    const QIcon speakerIcon(themedIcon(QStringLiteral(":/resources/icons/audio-symbolic.svg")));
    if (!speakerIcon.isNull())
        m_speakButton->setIcon(speakerIcon);
    else
        m_speakButton->setText(QString::fromUtf8("\U0001F50A"));
    m_speakButton->setIconSize(QSize(18, 18));
    m_speakButton->setFixedSize(28, 28);

    m_ui->mainSplitter->setStretchFactor(1, 1);
    m_composerColumn->setMinimumHeight(UiSettings::kMinComposerHeight);

    // The mic/attach buttons and the status bar labels are declared in
    // mainwindow.ui; the composer adopts the buttons and wires its signals.
    m_composer->adoptToolButtons(m_ui->attachButton, m_ui->micButton);
    m_statusLabel = m_ui->statusLabel;
    statusBar()->addPermanentWidget(m_statusLabel);
    m_builtinStatusLabel = m_ui->builtinStatusLabel;
    statusBar()->addPermanentWidget(m_builtinStatusLabel);
    m_mcpStatusLabel = m_ui->mcpStatusLabel;
    statusBar()->addPermanentWidget(m_mcpStatusLabel);
    setStatusBase(tr("Ready"));
    // Restore the sidebar visibility persisted across restarts.
    setSidebarVisible(m_uiSettings.sidebarVisible());
    syncBrowserToCurrentSession();
}

QJsonArray MainWindow::availableTools() const {
    QJsonArray tools = m_builtinManager.availableTools();
    const QJsonArray mcpTools = m_mcpManager.availableTools();
    for (const auto &tool : mcpTools)
        tools.append(tool);
    return tools;
}

void MainWindow::setBrowserVisible(bool visible) {
    if (!m_currentSession) {
        m_ui->browserHost->hide();
        m_toggleBrowserButton->setChecked(false);
        return;
    }
    m_browserVisibility.insert(m_currentSession->id(), visible);
    syncBrowserToCurrentSession();
    if (visible && m_ui->contentSplitter->sizes().constLast() == 0)
        m_ui->contentSplitter->setSizes({700, 500});
}

void MainWindow::syncBrowserToCurrentSession() {
    const QUuid id = m_currentSession ? m_currentSession->id() : QUuid();
    const bool visible = !id.isNull() && m_browserVisibility.value(id, false);
    m_builtinManager.setCurrentSession(m_currentSession, visible);
    m_ui->browserHost->setVisible(visible);
    if (m_toggleBrowserButton->isChecked() != visible)
        m_toggleBrowserButton->setChecked(visible);
}

void MainWindow::toggleSidebar() {
    setSidebarVisible(!m_sidebar->isVisible());
}

void MainWindow::focusSidebarSearch() {
    // Searching lives in the sidebar: reveal it when it is hidden, then
    // move the focus into the search field.
    if (!m_sidebar->isVisible())
        setSidebarVisible(true);
    m_sidebar->focusSearchBox();
}

void MainWindow::setSidebarVisible(bool visible) {
    if (!m_sidebar)
        return;
    m_sidebar->setVisible(visible);
    // Saved immediately, so the state at exit is the state at the next start.
    m_uiSettings.setSidebarVisible(visible);
    if (m_toggleSidebarButton) {
        // Icon-only button (no label); the icon is the same in both states.
        m_toggleSidebarButton->setIcon(sidebarToggleIcon());
        if (m_toggleSidebarButton->isChecked() != visible)
            m_toggleSidebarButton->setChecked(visible);
    }
}

void MainWindow::setupPromptTemplateButton() {
    m_promptTemplateButton->setIcon(
        themedIcon(QStringLiteral(":/resources/icons/kmouth-phrase-new-symbolic.svg")));
    // The toolbar instantiates one QToolButton per action; attach the menu
    // to that button so a click opens the dropdown directly.
    auto *button = qobject_cast<QToolButton *>(m_toolBar->widgetForAction(m_promptTemplateButton));
    m_promptTemplateToolButton = button;
    if (button) {
        button->setPopupMode(QToolButton::InstantPopup);
        m_promptTemplateMenu = new QMenu(button);
        button->setMenu(m_promptTemplateMenu);
    } else {
        m_promptTemplateMenu = new QMenu(this);
        m_promptTemplateButton->setMenu(m_promptTemplateMenu);
    }
    // The menu content depends on the recent-usage list, which changes while
    // the window is open: rebuild it every time the dropdown is opened.
    connect(m_promptTemplateMenu, &QMenu::aboutToShow, this,
            &MainWindow::rebuildPromptTemplateMenu);
    connect(m_promptTemplateMenu, &QMenu::triggered, this,
            &MainWindow::onPromptTemplateMenuTriggered);
}

void MainWindow::rebuildPromptTemplateMenu() {
    m_promptTemplateMenu->clear();
    // Most recently used templates first, then the never-used ones in
    // definition order; capped at kMaxRecentTemplates (plus the "New…"
    // entry below, so at most 21 entries).
    QSet<QUuid> listed;
    QVector<const PromptTemplate *> ordered;
    for (const QUuid &id : m_promptTemplates.recentIds()) {
        if (const PromptTemplate *t = m_promptTemplates.find(id)) {
            ordered.append(t);
            listed.insert(id);
        }
    }
    for (const auto &t : m_promptTemplates.templates()) {
        if (!listed.contains(t.id)) {
            ordered.append(&t);
            listed.insert(t.id);
        }
    }
    const auto count = static_cast<int>(
        std::min<qsizetype>(ordered.size(), PromptTemplateRegistry::kMaxRecentTemplates));
    if (count == 0) {
        auto *empty = m_promptTemplateMenu->addAction(tr("No prompt templates yet"));
        empty->setEnabled(false);
    }
    for (int i = 0; i < count; ++i) {
        const PromptTemplate *t = ordered.at(i);
        auto *action = m_promptTemplateMenu->addAction(t->name);
        action->setData(t->id.toString(QUuid::WithoutBraces));
        action->setToolTip(t->text.left(200));
    }
    m_promptTemplateMenu->addSeparator();
    auto *newAction = m_promptTemplateMenu->addAction(tr("New prompt template…"));
    // Empty data marks the "New prompt template" entry (template actions
    // carry their id).
    connect(newAction, &QAction::triggered, this,
            [this] { openSettings(QStringLiteral("general/prompttemplates")); });
}

void MainWindow::onPromptTemplateMenuTriggered(QAction *action) {
    const QString idString = action->data().toString();
    if (idString.isEmpty())
        return;
    const QUuid id(idString);
    const PromptTemplate *t = m_promptTemplates.find(id);
    if (!t)
        return;
    m_promptTemplates.recordUsed(id);
    m_composer->insertTemplate(t->text, t->images, t->files);
    m_composer->focusInput();
}

void MainWindow::setupBrowserConnections() {
    connect(&m_builtinManager, &BuiltinManager::toolsChanged, this,
            &MainWindow::onBuiltinToolsChanged);
    connect(m_toggleBrowserButton, &QAction::triggered, this,
            [this](bool checked) { setBrowserVisible(checked); });
    connect(&m_builtinManager, &BuiltinManager::closeBrowserRequested, this,
            [this](const QUuid &id) {
                m_browserVisibility.insert(id, false);
                if (m_currentSession && m_currentSession->id() == id)
                    setBrowserVisible(false);
            });
    connect(&m_builtinManager, &BuiltinManager::showBrowserRequested, this,
            [this](const QUuid &id) {
                auto *session = sessionForTest(id);
                if (!session)
                    return;
                if (m_currentSession != session)
                    onSessionSelected(id);
                setBrowserVisible(true);
            });
    connect(&m_builtinManager, &BuiltinManager::statusMessage, this,
            [this](const QString &message) { showTransientStatus(message, 5000); });
    connect(&m_builtinManager, &BuiltinManager::toolResultReady, this,
            &MainWindow::onBuiltinToolResultReady);
    connect(&m_builtinManager, &BuiltinManager::followUpRequested, this,
            &MainWindow::onFollowUpRequested);
    connect(m_followUpPanel, &FollowUpPanel::optionSelected, this,
            [this](const QString &text) { onSend(text); });
    connect(m_followUpPanel, &FollowUpPanel::closeRequested, this, [this] {
        if (m_currentSession)
            clearFollowUpRequest(m_currentSession->id());
    });
}

void MainWindow::setupConnections() {
    connect(m_newChatButton, &QAction::triggered, this, &MainWindow::onNewChat);
    connect(m_toggleSidebarButton, &QAction::triggered, this, &MainWindow::toggleSidebar);
    setupBrowserConnections();
    createWindowShortcuts();
    m_composer->setDictateSequence(m_shortcuts.sequence(QStringLiteral("dictate")));
    m_composer->setPromptTriggerSequence(m_shortcuts.sequence(QStringLiteral("promptTemplates")));
    connect(m_composer, &Composer::promptTemplateRequested, this,
            &MainWindow::showPromptTemplateMenu);
    connect(m_composer, &Composer::promptFilterChanged, this, &MainWindow::onPromptFilterChanged);
    connect(m_composer, &Composer::promptMenuConfirmed, this, [this]() { confirmPromptMenu(); });
    connect(m_composer, &Composer::promptMenuNavigate, this, &MainWindow::navigatePromptMenu);
    connect(m_composer, &Composer::promptMenuClosed, this, &MainWindow::closePromptMenu);
    // Close the popup when the focus leaves composer and popup.
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget *now) {
        if (m_promptMenu && m_promptMenu->isVisible() && now != m_composer && now != m_promptMenu &&
            !m_promptMenu->isAncestorOf(now))
            closePromptMenu();
    });
    connect(&m_shortcuts, &ShortcutRegistry::changed, this, &MainWindow::reapplyShortcuts);
    m_chatView->setShowThroughput(m_uiSettings.showThroughput());
    connect(&m_uiSettings, &UiSettings::changed, this,
            [this]() { m_chatView->setShowThroughput(m_uiSettings.showThroughput()); });
    // Theme: applied immediately; in Auto mode also follow live OS changes.
    m_chatView->setDarkMode(m_darkMode);
    connect(&m_uiSettings, &UiSettings::changed, this, [this]() {
        m_darkMode = applyTheme(m_uiSettings.theme());
        m_chatView->setDarkMode(m_darkMode);
        // Re-theme the toolbar and composer icons (recolored on load).
        m_newChatButton->setIcon(
            themedIcon(QStringLiteral(":/resources/icons/contact-new-symbolic.svg")));
        m_toggleBrowserButton->setIcon(themedIcon(QStringLiteral(":/resources/icons/globe.svg")));
        m_toggleSidebarButton->setIcon(sidebarToggleIcon());
        m_promptTemplateButton->setIcon(
            themedIcon(QStringLiteral(":/resources/icons/kmouth-phrase-new-symbolic.svg")));
        m_settingsButton->setIcon(
            themedIcon(QStringLiteral(":/resources/icons/settings-configure-symbolic.svg")));
        m_composer->refreshTheme();
    });
    connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, this, [this](Qt::ColorScheme) {
        if (m_uiSettings.theme() == UiSettings::Theme::Auto) {
            m_darkMode = applyTheme(UiSettings::Theme::Auto);
            m_chatView->setDarkMode(m_darkMode);
            m_newChatButton->setIcon(
                themedIcon(QStringLiteral(":/resources/icons/contact-new-symbolic.svg")));
            m_toggleBrowserButton->setIcon(
                themedIcon(QStringLiteral(":/resources/icons/globe.svg")));
            m_toggleSidebarButton->setIcon(sidebarToggleIcon());
            m_promptTemplateButton->setIcon(
                themedIcon(QStringLiteral(":/resources/icons/kmouth-phrase-new-symbolic.svg")));
            m_settingsButton->setIcon(
                themedIcon(QStringLiteral(":/resources/icons/settings-configure-symbolic.svg")));
            m_composer->refreshTheme();
        }
    });
    connect(m_settingsButton, &QAction::triggered, this, [this] { openSettings(QString()); });
    setupComposerSplitter();
    connect(m_sidebar, &Sidebar::sessionSelected, this, &MainWindow::onSessionSelected);
    connect(m_sidebar, &Sidebar::topicSelected, this, &MainWindow::onTopicSelected);
    connect(m_sidebar, &Sidebar::topicsOverviewRequested, this,
            &MainWindow::onTopicsOverviewSelected);
    connect(m_sidebar, &Sidebar::sessionDeleteRequested, this,
            &MainWindow::onSessionDeleteRequested);
    connect(m_sidebar, &Sidebar::sessionPinToggled, this, &MainWindow::onSessionPinToggled);
    connect(m_sidebar, &Sidebar::sessionRestoreRequested, this,
            &MainWindow::onSessionRestoreRequested);
    connect(m_sidebar, &Sidebar::sessionPermanentDeleteRequested, this,
            &MainWindow::onSessionPermanentDeleteRequested);
    connect(m_sidebar, &Sidebar::sessionRenameRequested, this,
            &MainWindow::onSessionRenameRequested);
    connect(m_sidebar, &Sidebar::sessionMoveToTopicRequested, this,
            &MainWindow::onSessionMoveToTopicRequested);
    connect(m_sidebar, &Sidebar::sessionRemoveFromTopicRequested, this,
            &MainWindow::onSessionRemoveFromTopicRequested);
    connect(m_sidebar, &Sidebar::sessionsDropped, this, &MainWindow::onSessionsDropped);
    connect(m_sidebar, &Sidebar::topicCreateRequested, this, &MainWindow::onTopicCreateRequested);
    connect(m_sidebar, &Sidebar::topicNewChatRequested, this, &MainWindow::onTopicNewChatRequested);
    connect(m_sidebar, &Sidebar::topicRenameRequested, this, &MainWindow::onTopicRenameRequested);
    connect(m_sidebar, &Sidebar::topicDeleteRequested, this, &MainWindow::onTopicDeleteRequested);
    connect(m_topicPage, &TopicPage::chatOpenRequested, this, &MainWindow::onSessionSelected);
    connect(m_topicPage, &TopicPage::newChatRequested, this, &MainWindow::onTopicNewChatRequested);
    connect(m_topicsPage, &TopicsPage::topicOpenRequested, this, &MainWindow::onTopicSelected);
    connect(m_topicsPage, &TopicsPage::topicCreateRequested, this,
            &MainWindow::onTopicCreateRequested);
    connect(m_topicsPage, &TopicsPage::topicDeleteRequested, this,
            &MainWindow::onTopicDeleteRequested);
    connect(m_sidebar, &Sidebar::searchTextChanged, this, &MainWindow::onSidebarSearchChanged);
    connect(m_composer, &Composer::sendRequested, this,
            [this](const QString &text, const QVector<ImageAttachment> &images,
                   const QVector<FileAttachment> &files) { onSend(text, images, files); });
    // The composer content is a per-chat draft: track edits (debounced write
    // to the database) so unsent text survives chat switches and restarts.
    connect(m_composer, &Composer::textChanged, this, &MainWindow::onComposerTextChanged);
    m_draftSaveTimer = new QTimer(this);
    m_draftSaveTimer->setSingleShot(true);
    m_draftSaveTimer->setInterval(500);
    connect(m_draftSaveTimer, &QTimer::timeout, this, &MainWindow::persistCurrentDraft);
    connect(m_composer, &Composer::dictationRequested, this, [this]() {
        if (m_voiceInput.isActive())
            m_voiceInput.stop();
        else if (!m_voiceInput.start())
            m_composer->setDictationActive(false);
    });
    connect(&m_voiceInput, &VoiceInput::started, this,
            [this]() { m_composer->setDictationActive(true); });
    connect(&m_voiceInput, &VoiceInput::stopped, this,
            [this]() { m_composer->setDictationActive(false); });
    // Live transcription: while dictating, already-spoken words replace the
    // dictated prefix of the input field, so the user sees text as they speak.
    connect(&m_voiceInput, &VoiceInput::intermediateTranscription, this,
            [this](const QString &text) {
                m_dictatedText = text;
                m_composer->setDictatedText(text);
            });
    connect(&m_voiceInput, &VoiceInput::transcriptionUpdated, this, [this](const QString &text) {
        m_dictatedText.clear();
        m_composer->finishDictation(text);
        showTransientStatus(tr("Dictation finished."), 5000);
    });
    connect(&m_voiceInput, &VoiceInput::error, this, [this](const QString &message) {
        m_composer->setDictationActive(false);
        showTransientStatus(tr("Dictation failed: %1").arg(message), 10000);
    });
    connect(&m_sttRegistry, &SttRegistry::changed, this, [this]() { configureVoiceInput(); });
    connect(&m_ttsRegistry, &TtsRegistry::changed, this, [this]() { configureTts(); });
    connect(&m_ttsPlayer, &TtsPlayer::speakingChanged, this, [this](bool speaking) {
        QString message;
        int timeout = 5000;
        if (speaking) {
            message = tr("Speaking\u2026");
            timeout = 0;
        } else if (contextFor(m_currentSession)) {
            message = tr("Generating\u2026");
        } else {
            message = tr("Ready");
        }
        showTransientStatus(message, timeout);
    });
    connect(&m_ttsPlayer, &TtsPlayer::error, this, [this](const QString &message) {
        showTransientStatus(tr("Text-to-speech failed: %1").arg(message), 10000);
    });
    connect(m_speakButton, &QPushButton::clicked, this, &MainWindow::onSpeakResponsesToggled);
    setupChatViewConnections();
    connect(m_sendButton, &QPushButton::clicked, this, [this]() {
        if (m_composer->isEmpty())
            return;
        onSend(m_composer->composedText(), m_composer->attachments(), m_composer->documents());
    });
    connect(m_stopButton, &QPushButton::clicked, this, &MainWindow::onStop);
    connect(m_cancelEditButton, &QPushButton::clicked, this, &MainWindow::cancelEditMessage);
    connect(m_chatView, &WebChatView::messageEditRequested, this, &MainWindow::startEditMessage);
    connect(m_modelPicker, &ModelPickerButton::menuAboutToBeShown, this,
            &MainWindow::refreshFrequentlyUsedModels);
    connect(m_modelPicker, &ModelPickerButton::backendSelected, this, [this](const QString &id) {
        if (m_currentSession && !id.isEmpty()) {
            m_currentSession->setBackendId(id);
            // The session's model belongs to the previously selected backend;
            // switch to the model last used with the new backend (empty if it
            // has none yet) so the old backend's model is never shown under
            // the new one.
            m_currentSession->setModel(lastModelForBackend(id));
            syncSessionToDatabase(m_currentSession);
            // The running turn belongs to the previous backend; switching
            // the chat's backend ends it, as before the parallel-chats rework.
            cancelContext(m_currentSession);
        }
        refreshBackendSelector();
        detectModels();
    });
    connect(m_modelPicker, &ModelPickerButton::modelSelected, this,
            [this](const QString &backendId, const QString &model) {
                onModelSelected(backendId, model);
                if (m_currentSession) {
                    m_currentSession->setModel(model.trimmed());
                    syncSessionToDatabase(m_currentSession);
                }
            });
    connect(&m_registry, &BackendRegistry::changed, this, &MainWindow::onBackendChanged);
    connect(&m_mcpManager, &McpManager::toolsChanged, this, &MainWindow::onMcpToolsChanged);
    connect(&m_mcpManager, &McpManager::permissionRequested, this,
            &MainWindow::onMcpPermissionRequested);
    connect(&m_mcpManager, &McpManager::serverLog, this,
            [this](const QString &serverName, const QString &level, const QString &message) {
                showTransientStatus(tr("MCP [%1] %2: %3").arg(serverName, level, message), 10000);
            });
    connect(&m_mcpManager, &McpManager::serverStateChanged, this,
            [this](const QString &, const QString &serverName, bool connected) {
                showTransientStatus(connected
                                        ? tr("MCP server \"%1\" connected.").arg(serverName)
                                        : tr("MCP server \"%1\" disconnected.").arg(serverName),
                                    5000);
                onMcpToolsChanged();
            });
    connect(&m_mcpManager, &McpManager::toolResultReady, this, &MainWindow::onToolResultReady);
    connect(&m_mcpManager, &McpManager::toolCallFailed, this,
            [this](const QString &toolName, const QString &error) {
                showTransientStatus(tr("MCP tool \"%1\" failed: %2").arg(toolName, error), 10000);
            });
}

MainWindow::~MainWindow() {
    // Keep the current chat's unsent composer text as a draft.
    saveCurrentDraft();
    if (m_topicPage)
        m_topicPage->saveContext();
    qDeleteAll(m_sessions);
}

void MainWindow::onNewChat() {
    // Continue with the backend and model of the current chat, so a new
    // chat does not silently fall back to the first backend / another
    // provider's persisted model. A configured default model
    // (Settings > Models > Defaults) takes precedence in createSession().
    const QString backendId = m_currentSession ? m_currentSession->backendId() : QString();
    const QString model = m_currentSession ? m_currentSession->model() : QString();
    createSession(backendId, model);
    // A new chat is where the user starts typing: always move focus to the
    // input. Deferred to the next event-loop iteration so a focus grab by
    // the previously focused widget (e.g. the chat web view after a click
    // there) cannot steal the focus back afterwards.
    QTimer::singleShot(0, this, [this]() { m_composer->focusInput(); });
}

QString MainWindow::activeTopicId() const {
    return m_currentSession ? m_currentSession->topicId() : m_currentTopicId;
}

void MainWindow::createSession(const QString &backendId, const QString &model,
                               const QString &topicId) {
    QString inheritedTopicId = topicId.isEmpty() ? activeTopicId() : topicId;
    if (!inheritedTopicId.isEmpty() &&
        std::ranges::none_of(m_topics, [&inheritedTopicId](const StoredTopic &topic) {
            return topic.id == inheritedTopicId;
        }))
        inheritedTopicId.clear();
    // A configured default model (Settings > Models > Defaults) wins for
    // every chat started in the GUI, so a new chat starts on the model the
    // user configured instead of inheriting the previous chat's one.
    const ModelDefault defaultModel = m_modelDefaults.defaultModel();
    const bool useDefaultModel = defaultModel.isSet() && m_registry.find(defaultModel.backendId);

    QString effectiveBackendId = useDefaultModel ? defaultModel.backendId : backendId;
    if (effectiveBackendId.isEmpty()) {
        const auto enabled = m_registry.enabled();
        if (!enabled.isEmpty())
            effectiveBackendId = enabled.first().id.toString();
    }
    QString effectiveModel = useDefaultModel ? defaultModel.model : model;
    if (effectiveModel.isEmpty())
        effectiveModel = lastModelForBackend(effectiveBackendId);

    auto *session = new ChatSession(tr("New chat"), effectiveBackendId, this);
    session->setTopicId(inheritedTopicId);
    connect(session, &QObject::destroyed, this,
            [this, id = session->id()] { m_browserVisibility.remove(id); });
    if (!effectiveModel.isEmpty())
        session->setModel(effectiveModel);
    // The session starts empty and every message is persisted live, so the
    // database already holds all of them.
    session->setProperty("okapi_messagesLoaded", true);
    // Persist the row only once the chat gets content, so starting on a new
    // chat does not leave an empty row behind on every launch.
    session->setProperty("okapi_persisted", false);

    // Auto-generate a title from the first user message.
    connect(session, &ChatSession::messageAdded, this, [this, session](const Message &message) {
        if (message.role == Role::User && session->title() == tr("New chat")) {
            QString title = message.content;
            title.replace(QLatin1Char('\n'), QLatin1Char(' '));
            if (title.size() > 40)
                title = title.left(40) + QStringLiteral("…");
            session->setTitle(title);
            refreshSidebar();
        }
    });
    connect(session, &ChatSession::messageAdded, this, [this, session](const Message &message) {
        persistMessageForSession(session, message);
    });

    m_sessions.push_back(session);
    connect(session, &ChatSession::titleChanged, this,
            [this, session](const QString &) { syncSessionToDatabase(session); });
    refreshSidebar();
    onSessionSelected(session->id());
}

void MainWindow::onSessionSelected(const QUuid &id) {
    const bool wasTopicActive = !m_currentTopicId.isEmpty() || m_topicsOverviewActive;
    if (!m_editingMessageId.isNull())
        cancelEditMessage();
    // The composer text belongs to the previously shown chat: keep it as its
    // unsent draft before switching.
    saveCurrentDraft();
    if (m_topicPage) {
        QString error;
        if (!m_topicPage->saveContext(&error))
            QMessageBox::warning(this, tr("Topic context"), error);
    }
    m_currentTopicId.clear();
    m_topicsOverviewActive = false;
    if (m_topicPage)
        m_topicPage->hide();
    if (m_topicsPage)
        m_topicsPage->hide();
    // Switching chats never interrupts a running turn: the context of the
    // previous chat keeps streaming in the background.
    m_currentSession = nullptr;
    for (auto *session : m_sessions) {
        if (session->id() == id) {
            m_currentSession = session;
            break;
        }
    }
    // Chats restored from storage start with metadata only; the newest
    // message page is read on first selection (recent chats are usually
    // already prefetched in the background by then).
    if (m_currentSession)
        loadInitialMessages(m_currentSession);
    m_chatView->setSession(m_currentSession);
    syncBrowserToCurrentSession();
    m_sidebar->selectSession(id);
    // The composer now shows the newly selected chat's unsent draft.
    loadDraftIntoComposer();
    showFollowUpRequest(id);

    // The user is looking at this chat now: its unread badge clears.
    if (m_currentSession && m_unreadSessions.remove(id))
        updateStreamingUi();

    refreshBackendSelector();
    detectModels();

    const bool hasSession = m_currentSession != nullptr;
    m_composer->setEnabled(hasSession);
    m_sendButton->setEnabled(hasSession);
    m_modelPicker->setEnabled(hasSession);
    updateStreamingUi();
    updateEmptyState();
    if (wasTopicActive)
        applyComposerHeight();
}

void MainWindow::onTopicsOverviewSelected() {
    if (!m_editingMessageId.isNull())
        cancelEditMessage();
    saveCurrentDraft();
    QString error;
    if (!m_topicPage->saveContext(&error))
        QMessageBox::warning(this, tr("Topic context"), error);

    m_currentSession = nullptr;
    m_currentTopicId.clear();
    m_topicsOverviewActive = true;
    m_chatView->setSession(nullptr);
    m_chatView->hide();
    m_emptyLabel->hide();
    m_topicPage->hide();
    m_topicsPage->setTopics(m_topics);
    m_topicsPage->show();
    m_composerColumn->hide();
    m_followUpPanel->hide();
    syncBrowserToCurrentSession();
    m_sidebar->selectTopicsOverview();
    m_modelPicker->setEnabled(false);
    m_composer->setEnabled(false);
    m_sendButton->setEnabled(false);
    setStatusBase(tr("Ready"));
    updateStreamingUi();
    updateEmptyState();
    applyComposerHeight();
    m_topicsPage->focusTopicList();
}

void MainWindow::onTopicSelected(const QString &topicId) {
    if (topicId.isEmpty())
        return;
    if (!m_editingMessageId.isNull())
        cancelEditMessage();
    saveCurrentDraft();
    QString error;
    if (!m_topicPage->setTopic(topicId, &error)) {
        QMessageBox::warning(this, tr("Topic context"), error);
        return;
    }

    m_topicsOverviewActive = false;
    m_topicsPage->hide();
    m_currentSession = nullptr;
    m_currentTopicId = topicId;
    m_chatView->setSession(nullptr);
    m_chatView->hide();
    m_emptyLabel->hide();
    m_topicPage->show();
    m_composerColumn->hide();
    m_followUpPanel->hide();
    syncBrowserToCurrentSession();
    m_sidebar->selectTopic(topicId);
    m_modelPicker->setEnabled(false);
    m_composer->setEnabled(false);
    m_sendButton->setEnabled(false);
    setStatusBase(tr("Ready"));
    updateStreamingUi();
    updateEmptyState();
    applyComposerHeight();
    m_topicPage->focusContext();
}

ChatSession *MainWindow::sessionForTest(const QUuid &id) const {
    for (auto *session : m_sessions) {
        if (session->id() == id)
            return session;
    }
    return nullptr;
}

void MainWindow::cycleChat(int direction) {
    // Deleted chats (sidebar "Deleted" section) are not part of the cycle.
    // While a sidebar search is active, the cycle only covers the chats
    // still visible in the sidebar (the search hits), in their visual
    // top-to-bottom order.
    QVector<ChatSession *> cyclable;
    if (!m_sidebar->searchQuery().trimmed().isEmpty()) {
        for (const QUuid &id : m_sidebar->visibleSessionIds()) {
            const auto it = std::ranges::find_if(
                m_sessions, [&id](const ChatSession *s) { return s->id() == id; });
            if (it != m_sessions.end() && !(*it)->deletedAt().isValid())
                cyclable.push_back(*it);
        }
    } else {
        for (auto *session : m_sessions) {
            if (!session->deletedAt().isValid())
                cyclable.push_back(session);
        }
        // The sidebar lists chats sorted by last activity (newest first);
        // cycling walks that visual order and wraps around at both ends.
        std::ranges::sort(cyclable, [](const ChatSession *a, const ChatSession *b) {
            return a->lastActivityAt() > b->lastActivityAt();
        });
    }
    if (cyclable.isEmpty())
        return;
    const int count = static_cast<int>(cyclable.size());
    int index = 0;
    for (int i = 0; i < count; ++i) {
        if (cyclable.at(i) == m_currentSession) {
            index = i;
            break;
        }
    }
    index = (index + direction + count) % count;
    onSessionSelected(cyclable.at(index)->id());
}

void MainWindow::onSessionDeleteRequested(const QList<QUuid> &ids) {
    // Defense in depth: running and unread chats are never deleted, even if
    // the requester did not filter them out already.
    const QSet<QUuid> running = runningSessionIds();
    QList<QUuid> toDelete;
    for (const QUuid &id : ids) {
        const ChatSession *session = sessionForTest(id);
        if (!id.isNull() && session && !session->deletedAt().isValid() && !running.contains(id) &&
            !m_unreadSessions.contains(id))
            toDelete.append(id);
    }
    if (toDelete.isEmpty())
        return;
    // Deletion is soft: the chats move to the sidebar's "Deleted" section
    // and can be restored from there (they are purged permanently 30 days
    // after the deletion). No confirmation dialog, even for several chats.
    for (const QUuid &id : toDelete)
        softDeleteSession(id);
}

void MainWindow::softDeleteSession(const QUuid &id) {
    ChatSession *session = sessionForTest(id);
    if (!session || session->deletedAt().isValid())
        return;
    const QDateTime now = QDateTime::currentDateTime();
    session->setDeletedAt(now);
    if (m_database.isOpen())
        m_database.setSessionDeletedAt(id.toString(QUuid::WithoutBraces), now);
    m_unreadSessions.remove(id);
    if (session == m_currentSession) {
        clearFollowUpRequest(id);
        m_currentSession = nullptr;
        m_chatView->setSession(nullptr);
    } else {
        m_followUpRequests.remove(id);
    }
    refreshSidebar();
    if (!m_currentSession)
        selectFallbackSession();
    updateStreamingUi();
    updateEmptyState();
}

void MainWindow::onSessionPinToggled(const QUuid &id, bool pin) {
    ChatSession *session = sessionForTest(id);
    if (!session)
        return;
    session->setPinned(pin);
    // Pin and topic are mutually exclusive: pinning takes the chat out of
    // its topic (it appears under "Pinned").
    if (pin && !session->topicId().isEmpty()) {
        session->setTopicId(QString());
        if (m_database.isOpen())
            m_database.setSessionTopic(id.toString(QUuid::WithoutBraces), QString());
    }
    if (m_database.isOpen())
        m_database.setSessionPinned(id.toString(QUuid::WithoutBraces), pin);
    refreshSidebar();
}

void MainWindow::onSessionRestoreRequested(const QList<QUuid> &ids) {
    bool changed = false;
    for (const QUuid &id : ids) {
        ChatSession *session = sessionForTest(id);
        if (!session || !session->deletedAt().isValid())
            continue;
        session->setDeletedAt(QDateTime());
        if (m_database.isOpen())
            m_database.setSessionDeletedAt(id.toString(QUuid::WithoutBraces), QDateTime());
        changed = true;
    }
    if (changed)
        refreshSidebar();
}

void MainWindow::onSessionPermanentDeleteRequested(const QList<QUuid> &ids) {
    QList<QUuid> toDelete;
    for (const QUuid &id : ids) {
        ChatSession *session = sessionForTest(id);
        if (session && session->deletedAt().isValid())
            toDelete.append(id);
    }
    if (toDelete.isEmpty())
        return;
    const auto answer =
        QMessageBox::question(this, tr("Permanently delete chats"),
                              tr("Do you really want to permanently delete %1 chat(s)? "
                                 "This cannot be undone.")
                                  .arg(toDelete.size()),
                              QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;
    for (const QUuid &id : toDelete)
        deleteSession(id);
}

void MainWindow::onSessionRenameRequested(const QUuid &id) {
    ChatSession *session = sessionForTest(id);
    if (!session)
        return;
    bool ok = false;
    const QString title = QInputDialog::getText(this, tr("Rename chat"), tr("Chat title:"),
                                                QLineEdit::Normal, session->title(), &ok);
    if (ok && !title.trimmed().isEmpty())
        renameSession(id, title.trimmed());
}

void MainWindow::renameSession(const QUuid &id, const QString &title) {
    ChatSession *session = sessionForTest(id);
    if (!session || title.isEmpty())
        return;
    // A title the user typed is final: the cheap-default model never
    // overwrites it afterwards.
    session->setUserTitle(title);
    // Loaded sessions do not have the titleChanged->sync connection, so
    // persist explicitly here.
    syncSessionToDatabase(session);
    refreshSidebar();
}

void MainWindow::maybeGenerateChatTitle(ChatSession *session) {
    if (!session || session->titleUserSet())
        return;
    const ModelDefault cheap = m_modelDefaults.cheapDefault();
    if (!cheap.isSet())
        return;
    if (!ChatTitleGenerator::isTitleTurn(
            ChatTitleGenerator::assistantReplyCount(session->messages())))
        return;
    BackendConfig *config = m_registry.find(cheap.backendId);
    if (!config || !config->enabled)
        return;
    ChatTitleGenerator *generator = m_titleGenerators.value(session->id());
    if (!generator) {
        generator = new ChatTitleGenerator(this);
        if (m_titleBackendFactory)
            generator->setBackendFactory(m_titleBackendFactory);
        m_titleGenerators.insert(session->id(), generator);
        connect(generator, &ChatTitleGenerator::titleReady, this,
                [this, sessionId = session->id()](const QString &title) {
                    applyGeneratedChatTitle(sessionId, title);
                });
    }
    generator->generate(*config, cheap.model, session->messages());
}

void MainWindow::applyGeneratedChatTitle(const QUuid &sessionId, const QString &title) {
    ChatSession *session = sessionForTest(sessionId);
    if (!session || title.isEmpty() || session->titleUserSet())
        return;
    // setTitle() (not setUserTitle()): the title was generated, so a later
    // turn may replace it again.
    session->setTitle(title);
    // Loaded sessions do not have the titleChanged->sync connection.
    syncSessionToDatabase(session);
    refreshSidebar();
}

void MainWindow::cancelChatTitle(const QUuid &sessionId) {
    if (ChatTitleGenerator *generator = m_titleGenerators.value(sessionId))
        generator->cancel();
}

void MainWindow::onSessionMoveToTopicRequested(const QUuid &id, const QString &topicId) {
    moveSessionToTopic(id, topicId);
}

void MainWindow::onSessionRemoveFromTopicRequested(const QUuid &id) {
    moveSessionToTopic(id, QString());
}

void MainWindow::moveSessionToTopic(const QUuid &id, const QString &topicId) {
    ChatSession *session = sessionForTest(id);
    if (!session)
        return;
    session->setTopicId(topicId);
    // Pin and topic are mutually exclusive: moving into a topic unpins the
    // chat (it appears under the topic).
    if (!topicId.isEmpty() && session->pinned())
        session->setPinned(false);
    if (m_database.isOpen()) {
        m_database.setSessionTopic(id.toString(QUuid::WithoutBraces), topicId);
        if (!topicId.isEmpty())
            m_database.setSessionPinned(id.toString(QUuid::WithoutBraces), false);
    }
    refreshSidebar();
}

void MainWindow::onSessionsDropped(const QList<QUuid> &ids, const QString &section,
                                   const QString &topicId) {
    for (const QUuid &id : ids) {
        ChatSession *session = sessionForTest(id);
        if (!session)
            continue;
        const QString idString = id.toString(QUuid::WithoutBraces);
        if (section == QLatin1String("deleted")) {
            // Dropping onto "Deleted" soft-deletes the chats (no dialog).
            softDeleteSession(id);
            continue;
        }
        // Dragging a deleted chat onto another section/topic restores it.
        if (session->deletedAt().isValid()) {
            session->setDeletedAt(QDateTime());
            if (m_database.isOpen())
                m_database.setSessionDeletedAt(idString, QDateTime());
        }
        if (section == QLatin1String("pinned")) {
            session->setPinned(true);
            session->setTopicId(QString());
        } else if (section == QLatin1String("date") || section == QLatin1String("topics")) {
            session->setPinned(false);
            // "topics" with an empty topicId is the "Topic" header itself:
            // the chat leaves its topic and lands in the date-based tree.
            session->setTopicId(topicId);
        }
        if (m_database.isOpen()) {
            m_database.setSessionPinned(idString, session->pinned());
            m_database.setSessionTopic(idString, session->topicId());
        }
    }
    refreshSidebar();
    updateStreamingUi();
    updateEmptyState();
}

void MainWindow::onTopicNewChatRequested(const QString &topicId) {
    if (std::ranges::none_of(m_topics,
                             [&topicId](const StoredTopic &topic) { return topic.id == topicId; }))
        return;
    const QString backendId = m_currentSession ? m_currentSession->backendId() : QString();
    const QString model = m_currentSession ? m_currentSession->model() : QString();
    createSession(backendId, model, topicId);
    QTimer::singleShot(0, this, [this] { m_composer->focusInput(); });
}

void MainWindow::onTopicCreateRequested() {
    if (!m_database.isOpen()) {
        QMessageBox::warning(this, tr("New topic"), tr("Topic storage is unavailable."));
        return;
    }
    TopicDialog dialog(&m_database, &m_builtinSettings, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    QString error;
    const QString topicId = createTopic(dialog.topicName(), dialog.context(), dialog.images(),
                                        dialog.files(), dialog.directories(), &error);
    if (topicId.isEmpty()) {
        QMessageBox::warning(this, tr("New topic"),
                             error.isEmpty() ? tr("Could not create the topic.") : error);
        return;
    }
    onTopicSelected(topicId);
}

QString MainWindow::createTopic(const QString &name, const QString &context,
                                const QVector<ImageAttachment> &images,
                                const QVector<FileAttachment> &files,
                                const QVector<TopicDirectory> &directories, QString *error) {
    if (error)
        error->clear();
    QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (m_database.isOpen()) {
        if (!m_database.insertTopic(id, name)) {
            if (error)
                *error = m_database.lastError();
            return {};
        }
        const bool saved = m_database.setTopicContext(id, context) &&
                           m_database.setTopicAttachments(id, images, files) &&
                           m_database.setTopicDirectories(id, directories);
        if (!saved) {
            const QString message = m_database.lastError();
            m_database.deleteTopic(id);
            if (error)
                *error = message.isEmpty() ? tr("Could not save the topic context.") : message;
            return {};
        }
    } else if (!context.isEmpty() || !images.isEmpty() || !files.isEmpty() ||
               !directories.isEmpty()) {
        if (error)
            *error = tr("Topic storage is unavailable.");
        return {};
    }
    m_topics.push_back(StoredTopic{.id = id, .name = name});
    refreshSidebar();
    return id;
}

void MainWindow::onTopicRenameRequested(const QString &topicId) {
    const StoredTopic *topic = nullptr;
    for (const auto &t : m_topics) {
        if (t.id == topicId) {
            topic = &t;
            break;
        }
    }
    if (!topic)
        return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, tr("Rename topic"), tr("Topic name:"),
                                               QLineEdit::Normal, topic->name, &ok);
    if (ok && !name.trimmed().isEmpty())
        renameTopic(topicId, name.trimmed());
}

void MainWindow::renameTopic(const QString &topicId, const QString &name) {
    for (auto &topic : m_topics) {
        if (topic.id == topicId) {
            topic.name = name;
            break;
        }
    }
    if (m_database.isOpen())
        m_database.renameTopic(topicId, name);
    if (m_currentTopicId == topicId)
        m_topicPage->setTopicName(name);
    refreshSidebar();
}

void MainWindow::onTopicDeleteRequested(const QString &topicId) {
    deleteTopic(topicId);
}

void MainWindow::deleteTopic(const QString &topicId) {
    const bool wasCurrentTopic = m_currentTopicId == topicId;
    if (wasCurrentTopic) {
        m_currentTopicId.clear();
        m_topicPage->setTopic(QString());
    }
    // The chats that were in the topic are not deleted; they lose their
    // topic assignment and go back to the date-based tree / "Pinned".
    for (auto *session : m_sessions) {
        if (session->topicId() == topicId)
            session->setTopicId(QString());
    }
    if (m_database.isOpen())
        m_database.deleteTopic(topicId);
    const auto removed = std::ranges::remove_if(
        m_topics, [&topicId](const StoredTopic &topic) { return topic.id == topicId; });
    m_topics.erase(removed.begin(), removed.end());
    refreshSidebar();
    if (wasCurrentTopic) {
        selectFallbackSession();
        applyComposerHeight();
    } else {
        updateEmptyState();
    }
}

void MainWindow::selectFallbackSession() {
    if (!m_currentTopicId.isEmpty())
        return;
    for (auto *session : m_sessions) {
        if (!session->deletedAt().isValid()) {
            onSessionSelected(session->id());
            return;
        }
    }
    createSession();
}

void MainWindow::deleteSession(const QUuid &id) {
    cancelChatTitle(id);
    clearFollowUpRequest(id);
    for (auto it = m_sessions.begin(); it != m_sessions.end(); ++it) {
        if ((*it)->id() == id) {
            // A running turn of the deleted chat is cancelled with it.
            cancelContext(*it);
            if (*it == m_currentSession) {
                m_currentSession = nullptr;
                m_chatView->setSession(nullptr);
            }
            if (m_database.isOpen())
                m_database.deleteSession((*it)->id().toString(QUuid::WithoutBraces));
            delete *it;
            m_sessions.erase(it);
            break;
        }
    }
    m_unreadSessions.remove(id);
    refreshSidebar();
    if (!m_currentSession)
        selectFallbackSession();
    else
        updateEmptyState();
}

void MainWindow::setupChatViewConnections() {
    connect(m_chatView, &WebChatView::olderMessagesRequested, this,
            [this]() { loadOlderMessages(m_currentSession); });
    // Links in chat messages open in the default web browser (http/https
    // only); while hovering a link its URL is shown in the status bar.
    connect(m_chatView, &WebChatView::linkActivated, this, [](const QString &url) {
        const QUrl parsed(url);
        if (parsed.isValid() &&
            (parsed.scheme() == QLatin1String("http") || parsed.scheme() == QLatin1String("https")))
            QDesktopServices::openUrl(parsed);
    });
    connect(m_chatView, &WebChatView::linkHovered, this, [this](const QString &url) {
        showTransientStatus(url); // empty clears the transient, base shows again
    });
    // Clicking a file element in a user message opens the file with the
    // system's default application (non-modal error if that fails).
    connect(m_chatView, &WebChatView::attachmentOpenRequested, this, [this](const QString &path) {
        if (path.isEmpty())
            return;
        QString error;
        if (!AttachmentOpener::open(path, &error)) {
            auto *box = new QMessageBox(QMessageBox::Warning, tr("Could not open attachment"),
                                        error, QMessageBox::Ok, this);
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->setModal(false);
            box->show();
        }
    });
}

void MainWindow::setupComposerSplitter() {
    connect(m_rightSplitter, &QSplitter::splitterMoved, this, &MainWindow::onComposerSplitterMoved);
    // Attachments grow the composer column (chat area shrinks) while the
    // text input keeps its height.
    connect(m_composer, &Composer::attachmentsChanged, this, [this]() {
        // Defer until the layouts have settled, so the strip height is final.
        QTimer::singleShot(0, this, [this]() { applyComposerHeight(); });
    });
}

void MainWindow::applyComposerHeight() {
    if (!m_rightSplitter || m_rightSplitter->height() <= 0)
        return;
    const int total = m_rightSplitter->height();
    if (!m_currentTopicId.isEmpty() || m_topicsOverviewActive) {
        m_rightSplitter->setSizes({total, 0});
        return;
    }
    const int strip = m_composer ? m_composer->attachmentStripHeight() : 0;
    const int followUp = followUpPanelHeight();
    const int base = std::clamp(m_uiSettings.composerHeight(), UiSettings::kMinComposerHeight,
                                UiSettings::kMaxComposerHeight);
    const int maxComposer = std::max(UiSettings::kMinComposerHeight, total - kMinChatHeight);
    const int composer =
        std::clamp(base + strip + followUp, UiSettings::kMinComposerHeight, maxComposer);
    m_rightSplitter->setSizes({total - composer, composer});
}

void MainWindow::onComposerSplitterMoved(int /*pos*/, int /*index*/) {
    // Persist the base composer height (the composer column minus the
    // attachment strip, so adding files does not change the stored value).
    if (!m_rightSplitter || !m_composer || !m_currentTopicId.isEmpty() || m_topicsOverviewActive)
        return;
    const int column = m_rightSplitter->sizes().value(1);
    m_uiSettings.setComposerHeight(column - m_composer->attachmentStripHeight() -
                                   followUpPanelHeight());
}

void MainWindow::createWindowShortcuts() {
    // The sequences come from the shortcut registry so the user can rebind
    // them in the settings; reapplyShortcuts() re-creates the shortcuts when
    // the registry changes. Actions with windowScope=false (e.g. the
    // composer's prompt-template trigger) are bound to their widget instead.
    // The sidebar shortcut shows/hides the chat
    // history, like the classic file-manager panels; the tab shortcuts cycle
    // through the chats in the sidebar's order (newest activity first),
    // wrapping around at the ends.
    auto *newChatShortcut = new QShortcut(m_shortcuts.sequence(QStringLiteral("newChat")), this);
    newChatShortcut->setContext(Qt::WindowShortcut);
    connect(newChatShortcut, &QShortcut::activated, this, &MainWindow::onNewChat);
    m_windowShortcuts.append(newChatShortcut);
    auto *sidebarShortcut =
        new QShortcut(m_shortcuts.sequence(QStringLiteral("toggleSidebar")), this);
    sidebarShortcut->setContext(Qt::WindowShortcut);
    connect(sidebarShortcut, &QShortcut::activated, this, &MainWindow::toggleSidebar);
    m_windowShortcuts.append(sidebarShortcut);
    auto *nextChatShortcut = new QShortcut(m_shortcuts.sequence(QStringLiteral("nextChat")), this);
    nextChatShortcut->setContext(Qt::WindowShortcut);
    connect(nextChatShortcut, &QShortcut::activated, this, [this]() { cycleChat(1); });
    m_windowShortcuts.append(nextChatShortcut);
    auto *previousChatShortcut =
        new QShortcut(m_shortcuts.sequence(QStringLiteral("previousChat")), this);
    previousChatShortcut->setContext(Qt::WindowShortcut);
    connect(previousChatShortcut, &QShortcut::activated, this, [this]() { cycleChat(-1); });
    m_windowShortcuts.append(previousChatShortcut);
    auto *searchShortcut = new QShortcut(m_shortcuts.sequence(QStringLiteral("focusSearch")), this);
    searchShortcut->setContext(Qt::WindowShortcut);
    connect(searchShortcut, &QShortcut::activated, this, &MainWindow::focusSidebarSearch);
    m_windowShortcuts.append(searchShortcut);
    // Page the conversation up/down. The shortcuts are window-wide, so they
    // also scroll while the focus is in the composer.
    auto *scrollUpShortcut =
        new QShortcut(m_shortcuts.sequence(QStringLiteral("scrollChatUp")), this);
    scrollUpShortcut->setContext(Qt::WindowShortcut);
    connect(scrollUpShortcut, &QShortcut::activated, this, [this]() { scrollChatByPage(-1); });
    m_windowShortcuts.append(scrollUpShortcut);
    auto *scrollDownShortcut =
        new QShortcut(m_shortcuts.sequence(QStringLiteral("scrollChatDown")), this);
    scrollDownShortcut->setContext(Qt::WindowShortcut);
    connect(scrollDownShortcut, &QShortcut::activated, this, [this]() { scrollChatByPage(1); });
    m_windowShortcuts.append(scrollDownShortcut);
}

void MainWindow::scrollChatByPage(int direction) {
    if (m_chatView)
        m_chatView->scrollByPage(direction);
}

void MainWindow::simulateStreamStartForTest() {
    StreamContext *context = ensureContextForTest(m_currentSession);
    context->streaming = true;
    updateStreamingUi();
}

void MainWindow::simulateStreamFinishForTest() {
    if (StreamContext *context = contextFor(m_currentSession))
        finalizeContext(context, tr("Ready"));
}

void MainWindow::simulateStreamErrorForTest(const QString &error, int httpStatus) {
    if (!m_currentSession)
        return;
    StreamContext *context = ensureContextForTest(m_currentSession);
    const QUuid id = m_currentSession->appendMessage(Role::Assistant, {}, true).id;
    context->streamedMessageId = id;
    context->streaming = true;
    onStreamFailed(context, id, error, httpStatus);
}

void MainWindow::simulateLateStreamFinishForTest() {
    if (StreamContext *context = contextFor(m_currentSession))
        onStreamFinished(context, context->streamedMessageId);
}

void MainWindow::simulateFinishedAssistantTurnForTest(const QString &answer) {
    if (!m_currentSession)
        return;
    StreamContext *context = ensureContextForTest(m_currentSession);
    const QUuid id = m_currentSession->appendMessage(Role::Assistant, {}, true).id;
    context->streamedMessageId = id;
    context->streaming = true;
    onTokenReceived(context, id, answer);
    onStreamFinished(context, id);
}

void MainWindow::reapplyShortcuts() {
    qDeleteAll(m_windowShortcuts);
    m_windowShortcuts.clear();
    createWindowShortcuts();
    const QKeySequence newChatSequence = m_shortcuts.sequence(QStringLiteral("newChat"));
    m_newChatButton->setToolTip(
        tr("Start a new chat (%1)").arg(newChatSequence.toString(QKeySequence::NativeText)));
    const QKeySequence sidebarSequence = m_shortcuts.sequence(QStringLiteral("toggleSidebar"));
    m_toggleSidebarButton->setToolTip(tr("Show/hide the chat history (%1)")
                                          .arg(sidebarSequence.toString(QKeySequence::NativeText)));
    if (m_composer) {
        m_composer->setDictateSequence(m_shortcuts.sequence(QStringLiteral("dictate")));
        m_composer->setPromptTriggerSequence(
            m_shortcuts.sequence(QStringLiteral("promptTemplates")));
    }
}

void MainWindow::openSettings(const QString &pageId) {
    SettingsDialog dialog(&m_registry, &m_mcpRegistry, &m_mcpManager, &m_sttRegistry,
                          &m_ttsRegistry, &m_systemPrompt, &m_shortcuts, &m_uiSettings,
                          &m_builtinSettings, &m_promptTemplates, &m_modelDefaults,
                          &m_detectedModels, this);
    if (!pageId.isEmpty())
        dialog.selectPage(pageId);
    dialog.exec();
}

void MainWindow::loadMcpServersFromDatabase() {
    if (m_database.isOpen())
        m_mcpRegistry.load(m_database);
}

void MainWindow::loadModelDefaults() {
    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    m_modelDefaults.load(settings);
}

void MainWindow::loadSystemPrompt() {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    m_systemPrompt.load(settings);
}

void MainWindow::loadSttSettingsFromDatabase() {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    m_sttRegistry.loadSettings(settings);
}

void MainWindow::loadTtsSettingsFromDatabase() {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    m_ttsRegistry.loadSettings(settings);
}

void MainWindow::loadShortcuts() {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    m_shortcuts.load(settings);
}

void MainWindow::loadPromptTemplates() {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    m_promptTemplates.load(settings);
}

void MainWindow::showPromptTemplateMenu() {
    // Non-modal autocompletion popup above the composer: the composer keeps
    // the keyboard focus, so typing on filters the list live ("/re" shows
    // only "Recherche"); Enter confirms the top entry.
    if (!m_promptMenu) {
        // A non-activating tool window stays out of the taskbar without
        // grabbing keyboard input from the composer.
        m_promptMenu =
            new QFrame(this, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus);
        // Show without activating: the composer keeps focus and keyboard,
        // and the window-level shortcuts keep working while the menu is open.
        m_promptMenu->setAttribute(Qt::WA_ShowWithoutActivating);
        m_promptMenu->setFocusPolicy(Qt::NoFocus);
        m_promptMenu->setObjectName(QStringLiteral("promptTemplateMenu"));
        m_promptMenu->setStyleSheet(
            QStringLiteral("QFrame#promptTemplateMenu { border: 1px solid palette(mid); "
                           "border-radius: 4px; background: palette(base); }"));
        auto *menuLayout = new QVBoxLayout(m_promptMenu);
        menuLayout->setContentsMargins(2, 2, 2, 2);
        m_promptMenuList = new QListWidget(m_promptMenu);
        m_promptMenuList->setFocusPolicy(Qt::NoFocus);
        menuLayout->addWidget(m_promptMenuList);
        connect(m_promptMenuList, &QListWidget::itemClicked, this,
                [this](QListWidgetItem *item) { confirmPromptMenu(m_promptMenuList->row(item)); });
    }
    m_promptMenuList->clear();
    for (const auto &t : m_promptTemplates.templates()) {
        auto *item = new QListWidgetItem(t.name, m_promptMenuList);
        item->setData(Qt::UserRole, t.id.toString(QUuid::WithoutBraces));
        item->setToolTip(t.text.left(200));
    }
    m_promptMenu->setFixedWidth(320);
    m_promptMenuList->setFixedHeight((std::min(m_promptMenuList->count(), 8) * 24) + 8);
    m_promptMenu->adjustSize();
    positionPromptMenu();
    m_promptMenu->show();
    m_promptMenu->raise();
    onPromptFilterChanged(QString());
    m_composer->focusInput();
}

void MainWindow::positionPromptMenu() {
    if (!m_promptMenu || !m_composer)
        return;
    // Anchor at the caret (trigger line), like IDE autocompletion: below the
    // caret by default, flipped above the composer when the screen bottom is
    // too close.
    const QPoint anchor = m_composer->promptMenuAnchorGlobal();
    const int menuWidth = m_promptMenu->width() > 0 ? m_promptMenu->width() : 320;
    const int menuHeight = m_promptMenu->height() > 0 ? m_promptMenu->height() : 200;
    const QScreen *screen = m_promptMenu->screen();
    const QRect available = screen ? screen->availableGeometry() : QRect(anchor, QSize(1920, 1080));
    int x = anchor.x();
    if (x + menuWidth > available.right() + 1)
        x = std::max(available.left(), available.right() + 1 - menuWidth);
    int y = anchor.y() + 2;
    if (y + menuHeight > available.bottom() + 1) {
        const QPoint composerTopLeft = m_composer->mapToGlobal(QPoint(0, 0));
        y = composerTopLeft.y() - menuHeight - 4;
    }
    m_promptMenu->move(x, std::max(available.top(), y));
}

void MainWindow::onPromptFilterChanged(const QString &filter) {
    if (!m_promptMenu || !m_promptMenu->isVisible())
        return;
    int firstVisible = -1;
    for (int i = 0; i < m_promptMenuList->count(); ++i) {
        auto *item = m_promptMenuList->item(i);
        const bool matches = filter.isEmpty() || item->text().contains(filter, Qt::CaseInsensitive);
        item->setHidden(!matches);
        if (matches && firstVisible == -1)
            firstVisible = i;
    }
    if (firstVisible >= 0)
        m_promptMenuList->setCurrentRow(firstVisible);
    // Keep the popup anchored at the trigger line (it moves on line wraps).
    positionPromptMenu();
}

void MainWindow::navigatePromptMenu(int delta) {
    if (!m_promptMenu || !m_promptMenu->isVisible() || !m_promptMenuList)
        return;
    const int count = m_promptMenuList->count();
    if (count == 0)
        return;
    int row = m_promptMenuList->currentRow();
    for (int step = 0; step < count; ++step) {
        row += delta;
        if (row < 0)
            row = count - 1;
        else if (row >= count)
            row = 0;
        auto *item = m_promptMenuList->item(row);
        if (item && !item->isHidden()) {
            m_promptMenuList->setCurrentRow(row);
            m_promptMenuList->scrollToItem(item);
            return;
        }
    }
}

void MainWindow::confirmPromptMenu(int row) {
    if (!m_promptMenu || !m_promptMenu->isVisible())
        return;
    if (row < 0)
        row = m_promptMenuList->currentRow();
    row = std::max(row, 0); // Enter always confirms the top entry
    auto *item = m_promptMenuList->item(row);
    if (!item || item->isHidden())
        return;
    const QUuid id(item->data(Qt::UserRole).toString());
    if (const PromptTemplate *t = m_promptTemplates.find(id)) {
        m_promptTemplates.recordUsed(id);
        m_composer->applyPromptTemplate(t->text, t->images, t->files);
    }
    closePromptMenu();
}

void MainWindow::closePromptMenu() {
    if (m_promptMenu)
        m_promptMenu->hide();
}

void MainWindow::loadUiSettings() {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    m_uiSettings.load(settings);
}

void MainWindow::loadBuiltinSettings() {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    m_builtinSettings.load(settings);
}

void MainWindow::loadLastModels() {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    const auto keys = settings.allKeys();
    for (const QString &key : keys) {
        constexpr auto prefix = "models/last/";
        if (!key.startsWith(QString::fromLatin1(prefix)))
            continue;
        const QString backendId = key.mid(QString::fromLatin1(prefix).size());
        const QString model = settings.value(key).toString().trimmed();
        if (!backendId.isEmpty() && !model.isEmpty())
            m_lastModels.insert(backendId, model);
    }
}

void MainWindow::configureTts() {
    const auto services = m_ttsRegistry.enabled();
    QString activeId = m_ttsRegistry.activeServiceId();
    const TtsServiceConfig *active = nullptr;
    for (const auto &service : services) {
        if (service.id.toString(QUuid::WithoutBraces) == activeId) {
            active = &service;
            break;
        }
    }
    if (!active && !services.isEmpty())
        active = &services.first();
    if (active) {
        // A changed speed/voice on the same service must reach the player
        // without recreating it (setService would stop the running speech);
        // a different active service still needs a full swap.
        if (m_ttsPlayer.hasService() && m_ttsPlayer.serviceId() == active->id)
            m_ttsPlayer.updateService(*active);
        else
            m_ttsPlayer.setService(*active);
    }
    m_ttsPlayer.setOutputDevice(m_ttsRegistry.outputDevice());
    const bool available = active != nullptr;
    const bool enabled = available && m_ttsRegistry.speakResponses();
    m_speakButton->setVisible(available);
    const QSignalBlocker blocker(m_speakButton);
    m_speakButton->setChecked(enabled);
    if (!enabled)
        m_ttsPlayer.stop();
}

void MainWindow::onSpeakResponsesToggled() {
    const bool enabled = !m_ttsRegistry.speakResponses();
    m_ttsRegistry.setSpeakResponses(enabled);
    if (!enabled)
        m_ttsPlayer.stop();
}

void MainWindow::configureVoiceInput() {
    const auto services = m_sttRegistry.enabled();
    // Dictation is only offered when a speech-to-text service exists.
    if (m_composer)
        m_composer->setDictationAvailable(!services.isEmpty());
    QString activeId = m_sttRegistry.activeServiceId();
    const SttServiceConfig *active = nullptr;
    for (const auto &service : services) {
        if (service.id.toString(QUuid::WithoutBraces) == activeId) {
            active = &service;
            break;
        }
    }
    if (!active && !services.isEmpty())
        active = &services.first();
    if (active)
        m_voiceInput.setService(*active);
    m_voiceInput.setInputDevice(m_sttRegistry.inputDevice());
}

bool MainWindow::openDatabase() {
    if (!m_database.open(defaultDatabasePath()))
        return false;
    // Chats deleted more than 30 days ago are purged permanently on startup.
    m_database.deleteSessionsDeletedBefore(QDateTime::currentDateTime().addDays(-30));
    // User-created topics for the sidebar's "Topic" section.
    m_topics = m_database.loadTopics();
    // Only sessions active today are loaded synchronously before the first
    // paint; older chats stream in from a background thread
    // (loadRemainingSessions()) and are applied on the UI thread in small
    // batches (drainSessionLoadQueue()). Message content (images,
    // thumbnails) stays lazy either way: loaded on selection, or prefetched
    // in the background for recent chats.
    const QDateTime startOfToday{QDate::currentDate(), QTime(0, 0)};
    const auto initial = m_database.loadSessionsActiveSince(startOfToday.toSecsSinceEpoch());
    m_sessionLoadOffset = static_cast<int>(initial.size());
    m_sessionTotalCount = m_database.sessionCount();
    for (const auto &stored : initial)
        appendSessionFromStored(stored);
    return true;
}

void MainWindow::appendSessionFromStored(const StoredSession &stored) {
    const QUuid id(stored.id);
    if (id.isNull())
        return;
    auto *session = new ChatSession(id, stored.title, stored.backendId, this);
    connect(session, &QObject::destroyed, this, [this, id] { m_browserVisibility.remove(id); });
    session->setModel(stored.model);
    session->setCreatedAt(stored.createdAt);
    session->setLastActivityAt(stored.lastActivityAt);
    session->setDraft(stored.draft);
    session->setPinned(stored.pinned);
    session->setDeletedAt(stored.deletedAt);
    session->setTopicId(stored.topicId);
    session->setTitleUserSet(stored.titleUserSet);
    session->setProperty("okapi_messagesLoaded", false);
    session->setProperty("okapi_persisted", true);
    connect(session, &ChatSession::messageAdded, this, [this, session](const Message &message) {
        persistMessageForSession(session, message);
    });
    m_sessions.push_back(session);
}

void MainWindow::loadRemainingSessions() {
    // Stream the remaining (older) session metadata from a thread-pool
    // thread with its own database connection (WAL allows concurrent reads
    // while the UI thread writes). The worker only appends to the shared
    // queue; the UI thread picks the batches up via drainSessionLoadQueue().
    if (m_sessionLoadOffset >= m_sessionTotalCount)
        return;
    const QString filePath = m_database.filePath();
    const int offset = m_sessionLoadOffset;
    const int total = m_sessionTotalCount;
    const auto queue = m_sessionLoadQueue;
    QThreadPool::globalInstance()->start([queue, filePath, offset, total] {
        ChatDatabase db;
        if (!db.open(filePath)) {
            const QMutexLocker locker(&queue->mutex);
            queue->done = true;
            return;
        }
        int current = offset;
        while (current < total) {
            auto batch = db.loadSessions(kSessionLoadBatchSize, current);
            if (batch.isEmpty())
                break;
            current += static_cast<int>(batch.size());
            SessionBatchResult result;
            result.sessions = std::move(batch);
            const QMutexLocker locker(&queue->mutex);
            queue->batches.push_back(std::move(result));
        }
        const QMutexLocker locker(&queue->mutex);
        queue->done = true;
    });
}

void MainWindow::drainSessionLoadQueue() {
    // Take at most one batch per drain tick so creating ChatSession objects
    // and rebuilding the sidebar tree never blocks the UI thread for long.
    SessionBatchResult batch;
    bool done = false;
    {
        const QMutexLocker locker(&m_sessionLoadQueue->mutex);
        if (!m_sessionLoadQueue->batches.isEmpty())
            batch = m_sessionLoadQueue->batches.takeFirst();
        done = m_sessionLoadQueue->done && m_sessionLoadQueue->batches.isEmpty();
    }
    if (!batch.sessions.isEmpty()) {
        for (const auto &stored : batch.sessions)
            appendSessionFromStored(stored);
        m_sessionLoadOffset += static_cast<int>(batch.sessions.size());
        refreshSidebar();
    }
    if (done)
        m_sessionLoadOffset = m_sessionTotalCount;
}

void MainWindow::loadBackendsFromDatabase() {
    if (m_database.isOpen())
        m_registry.load(m_database);
}

void MainWindow::loadOlderMessages(ChatSession *session) {
    if (!m_database.isOpen() || !session || m_loadingOlder)
        return;
    const QString sessionId = session->id().toString(QUuid::WithoutBraces);
    const int total = m_database.messageCount(sessionId);
    const int loaded = historyMessageCount(session);
    if (loaded >= total)
        return;
    m_loadingOlder = true;
    const int pageSize = qMin(kMessagesPerPage, total - loaded);
    QVector<Message> older;
    for (const auto &stored : m_database.messagesForSession(sessionId, pageSize, loaded)) {
        Message message = messageFromStored(stored);
        // Skip messages the session already holds (e.g. after a live stream
        // that raced a page load); prepending them would duplicate rows.
        if (!message.id.isNull() &&
            std::ranges::none_of(session->messages(),
                                 [&message](const Message &m) { return m.id == message.id; }))
            older.push_back(message);
    }
    if (!older.isEmpty()) {
        session->prependMessages(older);
        m_chatView->prependMessages(older);
    }
    m_loadingOlder = false;
}

void MainWindow::ensureFullHistoryLoaded(ChatSession *session) {
    if (!m_database.isOpen() || !session)
        return;
    const QString sessionId = session->id().toString(QUuid::WithoutBraces);
    const int total = m_database.messageCount(sessionId);
    while (historyMessageCount(session) < total) {
        const int loaded = historyMessageCount(session);
        loadOlderMessages(session);
        if (historyMessageCount(session) <= loaded)
            return;
    }
}

void MainWindow::loadInitialMessages(ChatSession *session) {
    if (!m_database.isOpen() || !session)
        return;
    if (session->property("okapi_messagesLoaded").toBool())
        return;
    const QString sessionId = session->id().toString(QUuid::WithoutBraces);
    const int total = m_database.messageCount(sessionId);
    const int initial = qMin(total, kMessagesPerPage);
    for (const auto &message : m_database.messagesForSession(sessionId, initial, 0))
        appendStoredMessage(session, message);
    session->setProperty("okapi_messagesLoaded", true);
}

void MainWindow::prefetchRecentSessions() {
    const QDate today = QDate::currentDate();
    const QDate yesterday = today.addDays(-1);
    for (const auto *session : m_sessions) {
        if (session->property("okapi_messagesLoaded").toBool())
            continue;
        const QDate activity = session->lastActivityAt().date();
        if (activity == today || activity == yesterday)
            prefetchSession(session->id().toString(QUuid::WithoutBraces));
    }
}

void MainWindow::prefetchSession(const QString &sessionId) {
    // The read runs on a thread-pool thread with its own connection to the
    // database file (WAL lets it proceed while the UI thread writes); the
    // result goes into the shared queue and is applied on the UI thread by
    // the drain timer, so the worker never dereferences the window.
    const QString filePath = m_database.filePath();
    QThreadPool::globalInstance()->start([queue = m_prefetchQueue, filePath, sessionId] {
        ChatDatabase db;
        if (!db.open(filePath))
            return;
        const int total = db.messageCount(sessionId);
        const int initial = qMin(total, kMessagesPerPage);
        PrefetchResult result{
            .sessionId = sessionId,
            .messages = db.messagesForSession(sessionId, initial, 0),
        };
        const QMutexLocker locker(&queue->mutex);
        queue->results.push_back(std::move(result));
    });
}

void MainWindow::drainPrefetchResults() {
    QVector<PrefetchResult> results;
    {
        const QMutexLocker locker(&m_prefetchQueue->mutex);
        if (m_prefetchQueue->results.isEmpty())
            return;
        results = std::move(m_prefetchQueue->results);
        m_prefetchQueue->results.clear();
    }
    for (const auto &result : results)
        applyPrefetchedMessages(result.sessionId, result.messages);
}

void MainWindow::applyPrefetchedMessages(const QString &sessionId,
                                         const QVector<StoredMessage> &messages) {
    for (auto *session : m_sessions) {
        if (session->id().toString(QUuid::WithoutBraces) != sessionId)
            continue;
        // The chat may have been selected (and loaded on demand) while the
        // prefetch was in flight; never load the same page twice.
        if (session->property("okapi_messagesLoaded").toBool())
            return;
        for (const auto &stored : messages)
            appendStoredMessage(session, stored);
        session->setProperty("okapi_messagesLoaded", true);
        if (session == m_currentSession)
            m_chatView->setSession(m_currentSession);
        return;
    }
}

void MainWindow::persistSession(ChatSession *session) {
    if (!m_database.isOpen())
        return;
    m_database.insertSession(*session);
}

void MainWindow::persistMessageForSession(ChatSession *session, const Message &message) {
    if (!m_database.isOpen() || !session || message.role == Role::System)
        return;
    // A chat created this launch is persisted with its first message, so an
    // abandoned new chat never leaves a row behind.
    if (!session->property("okapi_persisted").toBool()) {
        persistSession(session);
        session->setProperty("okapi_persisted", true);
    }
    m_database.insertMessage(session->id().toString(QUuid::WithoutBraces),
                             message.id.toString(QUuid::WithoutBraces), message.roleName(),
                             message.content, message.timestamp, message.images, message.files,
                             message.toolCalls, message.reasoningSegments, message.elementOrder,
                             message.workingDurationMs, message.toolCallId, message.toolName);
    // Keep the session's last-activity timestamp fresh so the sidebar's
    // time groups stay current, then rebuild the tree to re-sort/re-group.
    session->setLastActivityAt(message.timestamp.isValid() ? message.timestamp
                                                           : QDateTime::currentDateTime());
    m_database.updateSession(*session);
    if (m_sessions.size() > 1)
        refreshSidebar();
}

void MainWindow::syncSessionToDatabase(ChatSession *session) {
    if (!m_database.isOpen() || !session)
        return;
    if (!session->property("okapi_persisted").toBool()) {
        persistSession(session);
        session->setProperty("okapi_persisted", true);
        return;
    }
    m_database.updateSession(*session);
}

void MainWindow::onBackendChanged() {
    // Drop persisted model selections of backends that no longer exist.
    QSet<QString> existing;
    for (const auto &config : m_registry.backends())
        existing.insert(config.id.toString());
    for (auto it = m_lastModels.begin(); it != m_lastModels.end();) {
        if (!existing.contains(it.key()))
            it = m_lastModels.erase(it);
        else
            ++it;
    }
    for (auto it = m_detectionSignatures.begin(); it != m_detectionSignatures.end();) {
        if (!existing.contains(it.key()))
            it = m_detectionSignatures.erase(it);
        else
            ++it;
    }
    m_pendingDetection.clear();
    refreshBackendSelector();
    updateEmptyState();
    detectModels();
}

QString MainWindow::detectionSignature(const BackendConfig &config) {
    return QStringLiteral("%1|%2|%3")
        .arg(BackendConfig::kindKey(config.kind), config.effectiveBaseUrl(), config.apiKey);
}

QStringList MainWindow::knownModelsForBackend(const BackendConfig &config) const {
    QStringList list;
    const QString last = m_lastModels.value(config.id.toString());
    if (!last.isEmpty())
        list.push_back(last);
    for (const QString &detected : m_detectedModels.value(config.id.toString()))
        if (!list.contains(detected))
            list.append(detected);
    return list;
}

QString MainWindow::lastModelForBackend(const QString &backendId) const {
    return m_lastModels.value(backendId);
}

void MainWindow::saveLastModelForBackend(const QString &backendId, const QString &model) {
    if (backendId.isEmpty() || model.trimmed().isEmpty())
        return;
    if (m_lastModels.value(backendId) == model.trimmed())
        return;
    m_lastModels.insert(backendId, model.trimmed());
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    settings.setValue(QStringLiteral("models/last/%1").arg(backendId), model.trimmed());
}

void MainWindow::forgetLastModelForBackend(const QString &backendId) {
    if (!m_lastModels.remove(backendId))
        return;
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QSettings settings(configDir + QStringLiteral("/okapi.conf"), QSettings::IniFormat);
    settings.remove(QStringLiteral("models/last/%1").arg(backendId));
}

void MainWindow::refreshSidebar() {
    // Sessions are kept sorted by last activity (newest first) so the
    // sidebar's time groups list recent chats at the top.
    std::ranges::sort(m_sessions, [](const ChatSession *a, const ChatSession *b) {
        return a->lastActivityAt() > b->lastActivityAt();
    });
    if (m_topicPage)
        m_topicPage->setSessions(m_sessions);
    if (m_topicsPage)
        m_topicsPage->setTopics(m_topics);
    // Sessions first: setTopics() also rebuilds the tree, and the sidebar's
    // stored session list must be up to date by then (a session may have
    // been deleted just before this call). Topics are plain values, so a
    // not-yet-updated topic list is harmless in the intermediate rebuild.
    m_sidebar->setSessions(m_sessions);
    m_sidebar->setTopics(m_topics);
    if (m_currentSession)
        m_sidebar->selectSession(m_currentSession->id());
    else if (!m_currentTopicId.isEmpty())
        m_sidebar->selectTopic(m_currentTopicId);
    else if (m_topicsOverviewActive)
        m_sidebar->selectTopicsOverview();
    // While a search is active, re-run it so newly arrived messages/chats
    // are reflected in the filtered tree.
    if (!m_searchQuery.trimmed().isEmpty())
        onSidebarSearchChanged(m_searchQuery);
}

void MainWindow::onSidebarSearchChanged(const QString &query) {
    m_searchQuery = query;
    QSet<QUuid> matches;
    if (!query.trimmed().isEmpty()) {
        for (const QString &id : m_database.searchSessions(query))
            matches.insert(QUuid(id));
    }
    m_sidebar->setSearchResults(matches);
    // The selected chat's content highlights the matches as well.
    m_chatView->setSearchQuery(query);
}

void MainWindow::refreshBackendSelector() {
    QVector<QPair<QString, QString>> backends;
    QHash<QString, QStringList> models;
    for (const auto &config : m_registry.backends()) {
        const QString name = config.enabled ? config.name : tr("%1 (disabled)").arg(config.name);
        backends.push_back(qMakePair(name, config.id.toString()));
        models.insert(config.id.toString(), knownModelsForBackend(config));
    }

    QString selectedId = m_currentSession ? m_currentSession->backendId() : QString();
    if (selectedId.isEmpty() && !backends.isEmpty())
        selectedId = backends.first().second;

    // The session's model only applies while it belongs to the selected
    // backend; after a backend switch it must not leak into the new one.
    QString model = m_currentSession && m_currentSession->backendId() == selectedId
                        ? m_currentSession->model()
                        : QString();
    if (model.isEmpty())
        model = lastModelForBackend(selectedId);
    if (model.isEmpty()) {
        // Nothing persisted for this backend: take the first detected model,
        // so the picker shows a model as soon as detection completed.
        const QStringList detected = m_detectedModels.value(selectedId);
        if (!detected.isEmpty())
            model = detected.first();
    }
    if (m_currentSession && !model.isEmpty())
        m_currentSession->setModel(model);

    QString backendName;
    for (const auto &entry : backends) {
        if (entry.second == selectedId)
            backendName = entry.first;
    }

    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS")) {
        QStringList perBackend;
        for (auto it = models.begin(); it != models.end(); ++it)
            perBackend << it.key() + QLatin1Char(':') + QString::number(it.value().size());
        qWarning().noquote() << "[okapi models] refreshBackendSelector selected=" << selectedId
                             << "model=" << model << "backends=" << backends.size()
                             << "modelLists=" << perBackend.join(QLatin1Char(' '));
    }
    const QSignalBlocker blocker(m_modelPicker);
    m_modelPicker->setBackends(backends, models);
    m_modelPicker->setBackendAndModel(backendName, selectedId, model);
    if (m_currentSession && !selectedId.isEmpty())
        m_currentSession->setBackendId(selectedId);
}

void MainWindow::refreshFrequentlyUsedModels() {
    QVector<QPair<QString, QString>> models;
    if (m_database.isOpen()) {
        const QVector<StoredModelUsage> usage = m_database.frequentlyUsedModels();
        models.reserve(usage.size());
        for (const auto &entry : usage) {
            const auto *config = m_registry.find(QUuid(entry.backendId));
            if (config)
                models.push_back(qMakePair(config->id.toString(), entry.model));
        }
    }
    m_modelPicker->setFrequentlyUsedModels(models);
}

void MainWindow::addModelsToPicker(const QString &backendId, const QStringList &models) {
    const QSignalBlocker blocker(m_modelPicker);
    m_modelPicker->addModels(backendId, models);
}

void MainWindow::onModelSelected(const QString &backendId, const QString &model) {
    if (m_currentSession && !backendId.isEmpty())
        m_currentSession->setBackendId(backendId);
    if (m_currentSession)
        m_currentSession->setModel(model.trimmed());
    // Persist the selection per backend until the user picks another model
    // or the backend is removed.
    saveLastModelForBackend(backendId, model);
}

bool MainWindow::dropStaleDetectionIfReconfigured(const BackendConfig &config) {
    const QString backendId = config.id.toString();
    const QString signature = detectionSignature(config);
    if (m_detectionSignatures.value(backendId) == signature)
        return false;
    // The backend was reconfigured since its models were detected (e.g. a
    // newly added backend still had the default URL when the first detection
    // ran): drop the stale list and any in-flight request so the backend is
    // queried again with the new config.
    m_detectedModels.remove(backendId);
    m_detectionSignatures.remove(backendId);
    m_pendingDetection.remove(backendId);
    const auto staleIt = m_detectors.find(backendId);
    if (staleIt != m_detectors.end()) {
        (*staleIt)->disconnect(this);
        (*staleIt)->deleteLater();
        m_detectors.erase(staleIt);
    }
    return true;
}

void MainWindow::detectModels() {
    // Query every enabled backend, not just the selected one: the picker
    // shows a submenu per provider, and a provider the user never selected
    // would otherwise stay at "No models detected yet".
    bool invalidatedStale = false;
    for (const auto &config : m_registry.backends()) {
        if (!config.enabled)
            continue;
        const QString backendId = config.id.toString();
        invalidatedStale = dropStaleDetectionIfReconfigured(config) || invalidatedStale;
        if (!m_detectedModels.value(backendId).isEmpty())
            continue; // already detected successfully for this backend
        if (m_pendingDetection.contains(backendId))
            continue; // request already in flight
        m_pendingDetection.insert(backendId);
        m_detectionSignatures.insert(backendId, detectionSignature(config));
        auto *detector = createBackend(config).release();
        detector->setParent(this);
        const QString url = config.effectiveBaseUrl();
        if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS"))
            qWarning().noquote() << "[okapi models] detectModels() sending listModels() for"
                                 << config.name << backendId << "to" << url;
        connect(detector, &IBackend::modelsReady, this,
                [this, backendId, detector](const QStringList &models) {
                    if (m_detectors.contains(backendId) && m_detectors.value(backendId) == detector)
                        onModelsDetected(backendId, models);
                });
        connect(detector, &IBackend::modelsFailed, this,
                [this, backendId, detector](const QString &error) {
                    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS"))
                        qWarning().noquote()
                            << "[okapi models] detection FAILED for" << backendId << ":" << error;
                    if (m_detectors.contains(backendId) &&
                        *m_detectors.find(backendId) == detector) {
                        m_pendingDetection.remove(backendId); // allow retry on next trigger
                        m_detectors.remove(backendId);
                        detector->deleteLater();
                    }
                });
        m_detectors.insert(backendId, detector);
        detector->listModels();
    }
    // Stale lists were dropped above: rebuild the picker right away so it no
    // longer shows the old backend's models while re-detection is running (or
    // if it fails).
    if (invalidatedStale)
        refreshBackendSelector();
    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS")) {
        QStringList pending;
        for (const QString &id : m_pendingDetection)
            pending << id;
        qWarning().noquote() << "[okapi models] detectModels() done; pending="
                             << pending.join(QLatin1Char(' '));
    }
}

void MainWindow::onModelsDetected(const QString &backendId, const QStringList &models) {
    m_pendingDetection.remove(backendId);
    const auto detIt = m_detectors.find(backendId);
    if (detIt != m_detectors.end()) {
        (*detIt)->deleteLater();
        m_detectors.erase(detIt);
    }
    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS"))
        qWarning().noquote() << "[okapi models] onModelsDetected backend=" << backendId
                             << "count=" << models.size() << "models=" << models;
    if (models.isEmpty())
        return;
    if (!m_registry.find(backendId))
        return;
    QStringList cached = m_detectedModels.value(backendId);
    for (const QString &model : models)
        if (!cached.contains(model))
            cached.append(model);
    m_detectedModels.insert(backendId, cached);
    // Rebuild the whole selector so the model lists (and the persisted
    // last-model entry) reach the picker even if only addModels() ran before.
    refreshBackendSelector();
    // If no model is selected for the current backend yet (fresh backend,
    // nothing persisted), take the first detected one so the picker shows
    // "Backend | model".
    if (backendId == m_modelPicker->currentBackendId() && m_modelPicker->currentModel().isEmpty() &&
        !cached.isEmpty()) {
        const QString &first = cached.first();
        m_modelPicker->setBackendAndModel(m_modelPicker->backendName(), backendId, first);
        if (m_currentSession)
            m_currentSession->setModel(first);
        saveLastModelForBackend(backendId, first);
    }
}

double MainWindow::throughputFor(StreamContext *context, const QUuid &messageId) {
    if (!contextAlive(context) || messageId != context->streamedMessageId ||
        context->streamedTokens <= 0 || !context->firstToken.isValid())
        return -1.0;
    const qint64 elapsedMs = context->firstToken.msecsTo(QDateTime::currentDateTime());
    if (elapsedMs <= 0)
        return -1.0;
    return context->streamedTokens * 1000.0 / static_cast<double>(elapsedMs);
}

void MainWindow::onSend(const QString &text, const QVector<ImageAttachment> &images,
                        const QVector<FileAttachment> &files) {
    if (!m_currentSession)
        return;
    if (text.isEmpty() && images.isEmpty() && files.isEmpty())
        return;
    clearFollowUpRequest(m_currentSession->id());
    if (contextFor(m_currentSession)) {
        // A turn is still running: the composer stays editable while
        // streaming, so queue the follow-up and send it when the current
        // turn finishes.
        m_pendingMessages.append({.text = text, .images = images, .files = files});
        m_composer->clearText();
        m_composer->clearAttachments();
        showTransientStatus(tr("Queued — will be sent when the current response finishes."), 5000);
        return;
    }
    if (!m_editingMessageId.isNull()) {
        // Resending an edited user message: drop it and everything after it
        // from the history (and the database), then send the edited version
        // with the remaining history.
        const QStringList removedIds = m_currentSession->truncateFrom(m_editingMessageId);
        if (m_database.isOpen())
            m_database.deleteMessagesFrom(m_currentSession->id().toString(QUuid::WithoutBraces),
                                          removedIds);
        m_editingMessageId = QUuid();
        m_cancelEditButton->setVisible(false);
    }

    const QString backendId = m_currentSession->backendId();
    auto *config = m_registry.find(backendId);
    if (!config) {
        QMessageBox::warning(
            this, tr("No backend"),
            tr("Please configure a backend first via \"Settings… → Model backends\"."));
        return;
    }
    if (!config->enabled) {
        QMessageBox::warning(this, tr("Backend disabled"),
                             tr("The backend \"%1\" is disabled.").arg(config->name));
        return;
    }

    QString model = m_currentSession->model();
    if (model.isEmpty())
        model = m_modelPicker->currentModel().trimmed();
    if (model.isEmpty()) {
        QMessageBox::warning(this, tr("No model"),
                             tr("Please select a model via the model picker above the input."));
        return;
    }
    m_currentSession->setModel(model);

    ensureFullHistoryLoaded(m_currentSession);
    Message userMessage;
    userMessage.role = Role::User;
    userMessage.content = text;
    userMessage.images = images;
    userMessage.files = files;
    m_currentSession->appendMessage(userMessage);
    m_composer->clearText();
    m_composer->clearAttachments();

    StreamContext *context = ensureContext(m_currentSession);
    context->backend = createBackend(*config);
    if (context->backend->supportsTools())
        context->backend->setAvailableTools(availableTools());
    context->streamedTokens = 0;
    context->firstToken = QDateTime();
    connectContext(context);
    context->streaming = true;
    updateStreamingUi();

    m_currentSession->setSystemMessage(TopicContext::buildMessage(
        m_systemPrompt.substituted(), m_currentSession->topicId(), m_database, m_builtinSettings));

    const qsizetype count = m_currentSession->messages().size();
    context->backend->sendMessage(m_currentSession, model);
    // The backend appends the assistant message inside sendMessage().
    if (m_currentSession->messages().size() > count) {
        const Message &assistant = m_currentSession->messages().constLast();
        if (assistant.role == Role::Assistant)
            context->streamedMessageId = assistant.id;
    }
}

void MainWindow::startEditMessage(const QString &idString) {
    if (!m_currentSession)
        return;
    const QUuid id(idString);
    const Message *message = nullptr;
    for (const auto &candidate : m_currentSession->messages()) {
        if (candidate.id == id) {
            message = &candidate;
            break;
        }
    }
    if (!message || message->role != Role::User)
        return;
    m_editingMessageId = id;
    m_composer->setText(message->content);
    m_composer->setAttachments(message->images, message->files);
    m_cancelEditButton->setVisible(true);
    m_composer->focusInput();
}

void MainWindow::cancelEditMessage() {
    m_editingMessageId = QUuid();
    m_cancelEditButton->setVisible(false);
    // Restore the chat's unsent draft: starting an edit had loaded the
    // message text into the composer instead. Attachments are not part of
    // the draft.
    loadDraftIntoComposer();
    m_composer->clearAttachments();
}

void MainWindow::onComposerTextChanged(const QString &text) {
    // While a draft is being loaded into the composer (chat switch) or a
    // message is being edited, the composer content is not the chat's draft.
    if (m_loadingDraft || !m_currentSession || !m_editingMessageId.isNull())
        return;
    m_currentSession->setDraft(text);
    m_draftSaveTimer->start();
    m_sidebar->setIndicators(runningSessionIds(), m_unreadSessions, draftSessionIds());
}

void MainWindow::saveCurrentDraft() {
    if (!m_currentSession)
        return;
    m_draftSaveTimer->stop();
    m_currentSession->setDraft(m_composer->text());
    persistCurrentDraft();
    m_sidebar->setIndicators(runningSessionIds(), m_unreadSessions, draftSessionIds());
}

void MainWindow::loadDraftIntoComposer() {
    m_loadingDraft = true;
    m_composer->setText(m_currentSession ? m_currentSession->draft() : QString());
    m_loadingDraft = false;
}

void MainWindow::persistCurrentDraft() {
    if (!m_currentSession || !m_database.isOpen())
        return;
    const QString id = m_currentSession->id().toString(QUuid::WithoutBraces);
    const QString draft = m_currentSession->draft();
    if (!m_currentSession->property("okapi_persisted").toBool()) {
        if (draft.isEmpty())
            return;
        // A draft in a not-yet-persisted chat must survive a restart too, so
        // the session row is persisted as soon as it has draft content.
        persistSession(m_currentSession);
        m_currentSession->setProperty("okapi_persisted", true);
        m_currentSession->setProperty("okapi_draftPersisted", true);
    }
    if (draft.isEmpty() && m_currentSession->messages().isEmpty() &&
        m_currentSession->property("okapi_draftPersisted").toBool()) {
        // The draft was removed again before any message was sent: drop the
        // row so an abandoned new chat does not linger in the history.
        m_database.deleteSession(id);
        m_currentSession->setProperty("okapi_persisted", false);
        m_currentSession->setProperty("okapi_draftPersisted", false);
        return;
    }
    m_database.setSessionDraft(id, draft);
}

QSet<QUuid> MainWindow::draftSessionIds() const {
    QSet<QUuid> drafts;
    for (const auto *session : m_sessions) {
        if (!session->draft().isEmpty())
            drafts.insert(session->id());
    }
    return drafts;
}

void MainWindow::onStop() {
    m_ttsPlayer.stop();
    StreamContext *context = contextFor(m_currentSession);
    if (!context)
        return;
    context->backend->cancel();
    // Do not rely on the backend emitting finished/failed after cancel():
    // end the turn right away, otherwise the sidebar spinner keeps running
    // and the Stop button never turns back into Send. The streamed message
    // keeps its partial content and is marked finished.
    if (!context->streamedMessageId.isNull()) {
        const QString content = messageContent(context, context->streamedMessageId);
        context->session->updateMessage(context->streamedMessageId, content, false);
        context->session->setReasoningStreaming(context->streamedMessageId, false);
    }
    context->runningTools = false;
    clearFollowUpRequest(context->session->id());
    finalizeContext(context, tr("Stopped"));
    if (!context->streamedMessageId.isNull() && m_database.isOpen()) {
        for (const auto &message : context->session->messages()) {
            if (message.id == context->streamedMessageId) {
                persistMessageForSession(context->session, message);
                break;
            }
        }
    }
}

void MainWindow::sendPendingIfIdle() {
    if (!m_currentSession || contextFor(m_currentSession) || m_pendingMessages.isEmpty())
        return;
    const PendingMessage next = m_pendingMessages.takeFirst();
    onSend(next.text, next.images, next.files);
}

void MainWindow::connectContext(StreamContext *context) {
    // Route every backend signal to its chat's context: chats run in
    // parallel, so the handlers must know which session a token belongs to.
    connect(context->backend.get(), &IBackend::toolCallsRequested, this,
            [this, context](const QUuid &messageId, const QVector<ToolCall> &toolCalls) {
                onToolCallsRequested(context, messageId, toolCalls);
            });
    connect(context->backend.get(), &IBackend::tokenReceived, this,
            [this, context](const QUuid &messageId, const QString &text) {
                onTokenReceived(context, messageId, text);
            });
    connect(context->backend.get(), &IBackend::reasoningReceived, this,
            [this, context](const QUuid &messageId, const QString &text) {
                onReasoningReceived(context, messageId, text);
            });
    connect(context->backend.get(), &IBackend::finished, this,
            [this, context](const QUuid &messageId) { onStreamFinished(context, messageId); });
    connect(context->backend.get(), &IBackend::failed, this,
            [this, context](const QUuid &messageId, const QString &error, int httpStatus) {
                onStreamFailed(context, messageId, error, httpStatus);
            });
}

void MainWindow::onTokenReceived(StreamContext *context, const QUuid &messageId,
                                 const QString &text) {
    if (!contextAlive(context))
        return;
    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_SSE"))
        qWarning().noquote() << "[okapi debug] tokenReceived" << messageId.toString()
                             << "len:" << text.size() << "text:" << text.left(200);
    if (messageId == context->streamedMessageId) {
        ++context->streamedTokens;
        if (!context->firstToken.isValid())
            context->firstToken = QDateTime::currentDateTime();
    }
    context->session->updateMessage(messageId, text, true);
    // The first visible answer token ends the reasoning phase.
    context->session->setReasoningStreaming(messageId, false);
    markChatUnread(context->session);
    // Only the chat the user is watching is spoken aloud.
    if (context->session == m_currentSession && m_ttsRegistry.speakResponses())
        m_ttsPlayer.feedText(text);
}

void MainWindow::onReasoningReceived(StreamContext *context, const QUuid &messageId,
                                     const QString &text) {
    if (!contextAlive(context))
        return;
    // Reasoning streams before the visible answer; keep the message in the
    // reasoning-streaming state until the answer or the stream end arrives.
    context->session->updateReasoning(messageId, text, true);
    markChatUnread(context->session);
    if (messageId == context->streamedMessageId) {
        ++context->streamedTokens;
        if (!context->firstToken.isValid())
            context->firstToken = QDateTime::currentDateTime();
    }
}

void MainWindow::onStreamFinished(StreamContext *context, const QUuid &messageId) {
    if (!contextAlive(context))
        return;
    // A backend may emit failed() and then finished() for the same turn (e.g.
    // an HTTP error at stream end). The failure already finalized the turn
    // and set the message error; a late finished() must not clear it again.
    for (const auto &message : context->session->messages()) {
        if (message.id == messageId && !message.error.isEmpty())
            return;
    }
    const QString content = messageContent(context, messageId);
    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_SSE"))
        qWarning().noquote() << "[okapi debug] streamFinished" << messageId.toString()
                             << "len:" << content.size() << "content:" << content.left(300);
    context->session->updateMessage(messageId, content, false);
    context->session->setReasoningStreaming(messageId, false);
    markChatUnread(context->session);
    const double tokensPerSecond = throughputFor(context, messageId);
    if (tokensPerSecond > 0.0)
        context->session->setThroughput(messageId, tokensPerSecond);
    if (!context->runningTools)
        context->session->finishWorking(messageId);
    if (m_database.isOpen()) {
        // Only the completed stream is persisted, and from a worker thread
        // so the write never stalls the UI.
        StreamResult result;
        result.messageId = messageId.toString(QUuid::WithoutBraces);
        result.content = content;
        result.tokensPerSecond = tokensPerSecond;
        for (const auto &message : context->session->messages()) {
            if (message.id == messageId) {
                result.reasoningSegments = message.reasoningSegments;
                result.elementOrder = message.elementOrder;
                result.workingDurationMs = message.workingDurationMs;
                break;
            }
        }
        ChatDatabase::persistStreamResultAsync(defaultDatabasePath(), result);
        syncSessionToDatabase(context->session);
    }
    // A tool round is about to continue the turn: the context stays alive
    // and the UI keeps showing the chat as busy (also fixes the double
    // "finished" emission of backends ending a tool-call round).
    if (context->runningTools)
        return;
    // The turn is complete: the configured cheap default model may name the
    // chat now (after the first and the third assistant answer).
    maybeGenerateChatTitle(context->session);
    finalizeContext(context, tr("Ready"));
}

void MainWindow::onStreamFailed(StreamContext *context, const QUuid &messageId,
                                const QString &error, int httpStatus) {
    if (!contextAlive(context))
        return;
    context->session->failMessage(messageId, error);
    markChatUnread(context->session);
    if (context->session == m_currentSession)
        m_ttsPlayer.stop();
    if (m_database.isOpen()) {
        StreamResult result;
        result.messageId = messageId.toString(QUuid::WithoutBraces);
        result.error = error;
        for (const auto &message : context->session->messages()) {
            if (message.id == messageId) {
                result.workingDurationMs = message.workingDurationMs;
                break;
            }
        }
        ChatDatabase::persistStreamResultAsync(defaultDatabasePath(), result);
    }
    // Status bar carries only the error class + HTTP status; the full message
    // goes to a dialog so it cannot be missed.
    finalizeContext(context, shortStreamErrorText(httpStatus));
    auto *box = new QMessageBox(QMessageBox::Warning, tr("Backend error"),
                                linkifiedErrorText(error), QMessageBox::Ok, this);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::RichText);
    box->setWindowFlags(box->windowFlags() | Qt::WindowStaysOnTopHint);
    if (auto *label = box->findChild<QLabel *>()) {
        label->setTextInteractionFlags(Qt::TextBrowserInteraction);
        label->setOpenExternalLinks(true);
        label->setWordWrap(true);
    }
    box->show();
    box->raise();
    box->activateWindow();
}

QString MainWindow::messageContent(StreamContext *context, const QUuid &messageId) {
    if (!context)
        return {};
    for (const auto &message : context->session->messages())
        if (message.id == messageId)
            return message.content;
    return {};
}

void MainWindow::finalizeContext(StreamContext *context, const QString &statusMessage) {
    if (!contextAlive(context))
        return;
    if (!context->streamedMessageId.isNull())
        context->session->finishWorking(context->streamedMessageId);
    context->streaming = false;
    const bool isCurrent = context->session == m_currentSession;
    if (isCurrent) {
        if (m_ttsRegistry.speakResponses())
            m_ttsPlayer.endOfText();
        setStatusBase(statusMessage);
        m_composer->focusInput();
    }
    updateStreamingUi();
    // The context (and its backend) may still be delivering this very
    // signal; defer the deletion to the next event-loop iteration. Backends
    // can emit failed AND finished for one turn, so this may be scheduled
    // twice; the id-based guard makes the second run a no-op instead of a
    // use-after-free.
    const QUuid sessionId = context->session->id();
    QTimer::singleShot(0, this, [this, sessionId, context]() {
        if (contextAliveFor(sessionId, context))
            destroyContext(context);
    });
}

StreamContext *MainWindow::contextFor(const ChatSession *session) const {
    return session ? m_streams.value(session->id()) : nullptr;
}

StreamContext *MainWindow::ensureContext(ChatSession *session) {
    if (!session)
        return nullptr;
    StreamContext *context = m_streams.value(session->id());
    if (!context) {
        context = new StreamContext;
        context->session = session;
        m_streams.insert(session->id(), context);
    }
    return context;
}

bool MainWindow::contextAlive(const StreamContext *context) const {
    return context && m_streams.value(context->session->id()) == context;
}

bool MainWindow::contextAliveFor(const QUuid &sessionId, const StreamContext *context) const {
    // Callbacks that outlive their context (timers, session signals) must
    // never dereference it: comparing against the map entry detects a
    // deleted context without touching freed memory.
    return context && m_streams.value(sessionId) == context;
}

void MainWindow::destroyContext(StreamContext *context) {
    if (!contextAlive(context))
        return;
    if (m_toolContext == context)
        m_toolContext = nullptr;
    m_streams.remove(context->session->id());
    if (context->backend)
        context->backend->cancel();
    delete context;
    updateStreamingUi();
    // A queued follow-up message can go out now that the turn is over.
    sendPendingIfIdle();
}

void MainWindow::cancelContext(ChatSession *session) {
    if (!session)
        return;
    clearFollowUpRequest(session->id());
    if (StreamContext *context = contextFor(session)) {
        context->runningTools = false;
        context->streaming = false;
        if (session == m_currentSession)
            m_ttsPlayer.stop();
        destroyContext(context);
    }
}

void MainWindow::setStatusBase(const QString &message) {
    m_statusBase = message;
    updateStatusBarMessage();
}

void MainWindow::showTransientStatus(const QString &message, int timeoutMs) {
    m_transientStatus = message;
    if (!m_transientStatusTimer) {
        m_transientStatusTimer = new QTimer(this);
        m_transientStatusTimer->setSingleShot(true);
        connect(m_transientStatusTimer, &QTimer::timeout, this, [this]() {
            m_transientStatus.clear();
            updateStatusBarMessage();
        });
    }
    if (timeoutMs > 0)
        m_transientStatusTimer->start(timeoutMs);
    else
        m_transientStatusTimer->stop();
    updateStatusBarMessage();
}

void MainWindow::updateStatusBarMessage() {
    // Transient (more specific) messages win over the base; when they expire,
    // the base ("Generating…" while busy, else "Ready"/error) shows again.
    statusBar()->showMessage(m_transientStatus.isEmpty() ? m_statusBase : m_transientStatus);
}

void MainWindow::updateStreamingUi() {
    const StreamContext *context = contextFor(m_currentSession);
    // A context whose turn already finished (streaming == false, no tool
    // round running) only waits for its deferred deletion; the chat is not
    // busy anymore, so it must not show "Generating…" — finalizeContext()
    // already put the final status ("Ready"/error) into the status bar.
    const bool busy = context && (context->streaming || context->runningTools);
    m_composer->setBusy(busy);
    m_sendButton->setVisible(!busy);
    m_stopButton->setVisible(busy);
    if (busy)
        setStatusBase(context->runningTools ? tr("Running tools\u2026") : tr("Generating\u2026"));
    m_sidebar->setIndicators(runningSessionIds(), m_unreadSessions, draftSessionIds());
    updateEmptyState();
}

void MainWindow::markChatUnread(const ChatSession *session) {
    if (!session || session == m_currentSession)
        return;
    if (m_unreadSessions.contains(session->id()))
        return;
    m_unreadSessions.insert(session->id());
    m_sidebar->setIndicators(runningSessionIds(), m_unreadSessions, draftSessionIds());
}

QSet<QUuid> MainWindow::runningSessionIds() const {
    QSet<QUuid> running;
    for (auto it = m_streams.keyBegin(); it != m_streams.keyEnd(); ++it)
        running.insert(*it);
    return running;
}

void MainWindow::onToolCallsRequested(StreamContext *context, const QUuid &messageId,
                                      const QVector<ToolCall> &toolCalls) {
    if (toolDebug::enabled()) {
        QJsonArray calls;
        for (const auto &call : toolCalls) {
            calls.append(QJsonObject{
                {QStringLiteral("id"), call.id},
                {QStringLiteral("name"), call.name},
                {QStringLiteral("arguments"), call.arguments},
            });
        }
        toolDebug::log(
            QStringLiteral("toolCallsRequested: messageId=%1 calls=%2")
                .arg(messageId.toString(QUuid::WithoutBraces),
                     QString::fromUtf8(QJsonDocument(calls).toJson(QJsonDocument::Compact))));
    }
    if (!contextAlive(context) || toolCalls.isEmpty())
        return;
    ChatSession *session = context->session;
    // Record the requested tool calls on the assistant message so the chat UI
    // can render them (collapsed, with a progress indicator) and the
    // conversation history stays complete. Tool-call rounds continue the same
    // assistant message, so append to the calls earlier rounds requested to
    // keep them in call order. Backends that do not provide a tool-call id
    // (e.g. Ollama) get a generated one: the id keys the chat element and
    // matches the finished status update to the right call.
    QVector<ToolCall> calls = toolCalls;
    for (auto &call : calls) {
        if (call.id.isEmpty())
            call.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    }
    session->appendToolCalls(messageId, calls);
    persistToolCalls(session, messageId);
    runToolCalls(context, messageId, calls);
}

void MainWindow::persistToolCalls(ChatSession *session, const QUuid &messageId) {
    if (!m_database.isOpen() || !session)
        return;
    const Message *message = nullptr;
    for (const auto &candidate : session->messages()) {
        if (candidate.id == messageId) {
            message = &candidate;
            break;
        }
    }
    if (!message)
        return;
    m_database.insertMessage(session->id().toString(QUuid::WithoutBraces),
                             messageId.toString(QUuid::WithoutBraces), message->roleName(),
                             message->content, message->timestamp, message->images, message->files,
                             message->toolCalls, message->reasoningSegments, message->elementOrder,
                             message->workingDurationMs, message->toolCallId, message->toolName);
}

bool MainWindow::markRunningToolCallResult(const QString &toolName, const QString &resultText,
                                           bool isError) {
    // Chats run in parallel, so the call can belong to any session; prefer
    // the ones with a running turn, they requested the most recent calls.
    for (auto it = m_streams.constBegin(); it != m_streams.constEnd(); ++it) {
        if (markRunningToolCallResultIn(it.value()->session, toolName, resultText, isError))
            return true;
    }
    return std::ranges::any_of(m_sessions, [&](ChatSession *session) {
        return markRunningToolCallResultIn(session, toolName, resultText, isError);
    });
}

bool MainWindow::markRunningToolCallResultIn(ChatSession *session, const QString &toolName,
                                             const QString &resultText, bool isError) {
    for (const auto &message : session->messages()) {
        for (const auto &call : message.toolCalls) {
            if (call.name == toolName && call.status == ToolCallStatus::Running) {
                const auto status = isError ? ToolCallStatus::Failed : ToolCallStatus::Done;
                session->setToolCallStatus(message.id, call.id, status, resultText);
                if (m_database.isOpen()) {
                    m_database.updateToolCallStatus(message.id.toString(QUuid::WithoutBraces),
                                                    call.id, status, resultText);
                    if (message.workingDurationMs >= 0)
                        m_database.setWorkingDuration(message.id.toString(QUuid::WithoutBraces),
                                                      message.workingDurationMs);
                }
                return true;
            }
        }
    }
    return false;
}

void MainWindow::onToolResultReady(const QString &toolName, const QString &resultText,
                                   bool isError) {
    // Mark the matching tool call finished on the assistant message that
    // requested it; the chat repaints the element without the spinner.
    if (markRunningToolCallResult(toolName, resultText, isError))
        return;
    showTransientStatus(isError ? tr("Tool \"%1\" failed.").arg(toolName)
                                : tr("Tool \"%1\" finished.").arg(toolName),
                        5000);
}

void MainWindow::onBuiltinToolResultReady(const QUuid &sessionId, const QString &toolName,
                                          const QString &resultText, bool isError) {
    if (auto *session = sessionForTest(sessionId);
        session && markRunningToolCallResultIn(session, toolName, resultText, isError))
        return;
    showTransientStatus(isError ? tr("Tool \"%1\" failed.").arg(toolName)
                                : tr("Tool \"%1\" finished.").arg(toolName),
                        5000);
}

void MainWindow::runToolCalls(StreamContext *context, const QUuid &assistantMessageId,
                              const QVector<ToolCall> &toolCalls) {
    Q_UNUSED(assistantMessageId)
    if (!contextAlive(context))
        return;
    ChatSession *session = context->session;
    context->runningTools = true;
    context->pendingToolRounds = static_cast<int>(toolCalls.size());
    updateStreamingUi();
    // Watch for tool result messages; each result decrements the round count.
    const QUuid sessionId = session->id();
    auto *watcher = new QObject(this);
    connect(session, &ChatSession::messageAdded, watcher,
            [this, sessionId, context, watcher](const Message &message) {
                if (message.role != Role::Tool)
                    return;
                if (!contextAliveFor(sessionId, context)) {
                    watcher->deleteLater();
                    return;
                }
                // Keep watching until every call of the round reported back:
                // results of parallel tool calls arrive in later event-loop
                // iterations, so stopping (and deleting the watcher) after the
                // first result left the round count stuck and the conversation
                // without its final assistant answer.
                --context->pendingToolRounds;
                if (context->pendingToolRounds <= 0) {
                    watcher->deleteLater();
                    continueAfterToolResults(context);
                }
            });
    connect(session, &QObject::destroyed, watcher, &QObject::deleteLater);
    for (const auto &call : toolCalls) {
        // executeToolCall returns false when the user must be asked first; in
        // that case the round is accounted for when the permission is decided
        // (see onMcpPermissionRequested). Synchronous failures (unknown tool,
        // disabled tool/server) append a Role::Tool message immediately, which
        // the watcher above picks up.
        m_toolContext = context;
        if (BuiltinManager::handlesToolCall(call.name))
            m_builtinManager.executeToolCall(session, call);
        else
            m_mcpManager.executeToolCall(session, call);
    }
    // When every call failed synchronously, the watcher already fired and the
    // loop continues via continueAfterToolResults. Calls that need a permission
    // decision resume in onMcpPermissionRequested.
}

void MainWindow::continueAfterToolResults(StreamContext *context) {
    // Defer to the next event-loop iteration: this can be reached synchronously
    // from within the backend's toolCallsRequested emission (a synchronously
    // failing tool call or a denied permission appends its tool result
    // immediately, and the watcher in runToolCalls then lands here). Replacing
    // the backend below would destroy the emitting backend while its signal is
    // still being delivered, corrupting the heap.
    const QUuid sessionId = context->session->id();
    QTimer::singleShot(0, this, [this, sessionId, context]() {
        if (contextAliveFor(sessionId, context))
            sendConversationAfterToolResults(context);
    });
}

void MainWindow::sendConversationAfterToolResults(StreamContext *context) {
    if (!contextAliveFor(context->session->id(), context) || !context->runningTools)
        return; // already continued or the turn was cancelled
    ChatSession *session = context->session;
    if (context->pauseAfterToolResults) {
        context->runningTools = false;
        finalizeContext(context, tr("Waiting for your response"));
        return;
    }
    if (toolDebug::enabled())
        toolDebug::logSession(session, QStringLiteral("session before next round"));
    context->runningTools = false;
    // Send the conversation (now including tool results) back to the model.
    const QString backendId = session->backendId();
    auto *config = m_registry.find(backendId);
    if (!config || !config->enabled) {
        finalizeContext(context, tr("Ready"));
        return;
    }
    QString model = session->model();
    if (model.isEmpty())
        model = m_modelPicker->currentModel().trimmed();
    context->backend = createBackend(*config);
    if (context->backend->supportsTools())
        context->backend->setAvailableTools(availableTools());
    context->streamedTokens = 0;
    context->firstToken = QDateTime();
    connectContext(context);
    context->streaming = true;
    updateStreamingUi();
    // Start a new assistant message for this round: the chat then shows each
    // round's thinking, tool calls and answer text as their own message in
    // the order they actually happened, instead of merging the new answer
    // into the message that already ended before the last tool call.
    const qsizetype messageCount = session->messages().size();
    context->backend->sendMessage(session, model);
    if (session->messages().size() > messageCount) {
        const Message &assistant = session->messages().constLast();
        if (assistant.role == Role::Assistant)
            context->streamedMessageId = assistant.id;
    }
}

void MainWindow::onFollowUpRequested(const QUuid &sessionId, const FollowUpRequest &request) {
    ChatSession *session = sessionForTest(sessionId);
    if (!session)
        return;
    if (StreamContext *context = contextFor(session))
        context->pauseAfterToolResults = true;
    m_followUpRequests.insert(sessionId, request);
    if (session == m_currentSession)
        showFollowUpRequest(sessionId);
    else
        markChatUnread(session);
}

void MainWindow::showFollowUpRequest(const QUuid &sessionId) {
    if (!m_followUpPanel || !m_currentSession || m_currentSession->id() != sessionId)
        return;
    const auto it = m_followUpRequests.constFind(sessionId);
    if (it == m_followUpRequests.constEnd())
        m_followUpPanel->clear();
    else
        m_followUpPanel->setRequest(it.value());
    QTimer::singleShot(0, this, [this] { applyComposerHeight(); });
}

void MainWindow::clearFollowUpRequest(const QUuid &sessionId) {
    m_followUpRequests.remove(sessionId);
    if (!m_followUpPanel || !m_currentSession || m_currentSession->id() != sessionId)
        return;
    m_followUpPanel->clear();
    QTimer::singleShot(0, this, [this] { applyComposerHeight(); });
}

int MainWindow::followUpPanelHeight() const {
    if (!m_followUpPanel || m_followUpPanel->isHidden())
        return 0;
    return m_followUpPanel->height() > 0 ? m_followUpPanel->height()
                                         : m_followUpPanel->sizeHint().height();
}

void MainWindow::onMcpPermissionRequested(const QString &callKey, const QString &serverName,
                                          const QString &toolName, const QJsonObject &arguments) {
    // The request is emitted synchronously from executeToolCall, which stored
    // its context right before; capture it before the modal dialog's nested
    // event loop can run other chats' tool calls.
    StreamContext *context = m_toolContext;
    if (!contextAlive(context))
        return;
    const QString args =
        QString::fromUtf8(QJsonDocument(arguments).toJson(QJsonDocument::Indented));
    QMessageBox box(this);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(tr("Allow tool call?"));
    box.setText(tr(R"(MCP server "%1" wants to run the tool "%2".)").arg(serverName, toolName));
    box.setDetailedText(args);
    box.setStandardButtons(QMessageBox::Yes | QMessageBox::No);
    box.setDefaultButton(QMessageBox::No);
    const bool allow = box.exec() == QMessageBox::Yes;
    // decidePermission either starts the call (result arrives via the session's
    // messageAdded signal) or appends a denial message synchronously.
    const int toolMessagesBefore = [context]() {
        int count = 0;
        for (const auto &message : context->session->messages())
            if (message.role == Role::Tool)
                ++count;
        return count;
    }();
    m_mcpManager.decidePermission(callKey, allow);
    if (!allow && contextAlive(context)) {
        // Denied: a tool message was appended synchronously; account for it.
        int toolMessagesAfter = 0;
        for (const auto &message : context->session->messages())
            if (message.role == Role::Tool)
                ++toolMessagesAfter;
        if (toolMessagesAfter > toolMessagesBefore) {
            --context->pendingToolRounds;
            if (context->pendingToolRounds <= 0)
                continueAfterToolResults(context);
        }
    }
}

void MainWindow::onBuiltinToolsChanged() {
    const int toolCount = static_cast<int>(m_builtinManager.availableTools().size());
    if (toolCount == 0)
        m_builtinStatusLabel->setText(tr("Built-in: no tools"));
    else
        m_builtinStatusLabel->setText(tr("Built-in: %n tool(s)", nullptr, toolCount));
}

void MainWindow::onMcpToolsChanged() {
    const int toolCount = static_cast<int>(m_mcpManager.availableTools().size());
    if (toolCount == 0)
        m_mcpStatusLabel->setText(tr("MCP: no tools"));
    else
        m_mcpStatusLabel->setText(tr("MCP: %n tool(s)", nullptr, toolCount));
}

void MainWindow::updateEmptyState() {
    if (m_topicsOverviewActive) {
        m_topicsPage->show();
        m_topicPage->hide();
        m_chatView->hide();
        m_emptyLabel->hide();
        m_composerColumn->hide();
        m_ui->browserHost->hide();
        m_composer->setEnabled(false);
        m_composer->micButton()->setEnabled(false);
        m_composer->attachButton()->setEnabled(false);
        m_sendButton->setEnabled(false);
        m_modelPicker->setEnabled(false);
        return;
    }
    m_topicsPage->hide();
    if (!m_currentTopicId.isEmpty()) {
        m_topicPage->show();
        m_chatView->hide();
        m_emptyLabel->hide();
        m_composerColumn->hide();
        m_ui->browserHost->hide();
        m_composer->setEnabled(false);
        m_composer->micButton()->setEnabled(false);
        m_composer->attachButton()->setEnabled(false);
        m_sendButton->setEnabled(false);
        m_modelPicker->setEnabled(false);
        return;
    }
    m_topicPage->hide();
    m_composerColumn->show();
    const bool noBackends = m_registry.backends().isEmpty();
    const bool noSession = m_currentSession == nullptr;
    m_emptyLabel->setVisible(noBackends || noSession);
    m_chatView->setVisible(!m_emptyLabel->isVisible());
    if (noBackends)
        m_emptyLabel->setText(tr("No backends configured yet.\n\n"
                                 "Open \"Settings… → Model backends\" to add Ollama, llama.cpp,\n"
                                 "vLLM, OpenAI, Anthropic, Google Gemini, Mistral AI or any\n"
                                 "OpenAI-compatible endpoint (local or remote)."));
    else if (noSession)
        m_emptyLabel->setText(tr("Select a chat or start a new one."));
    const bool enabled = !noSession && !noBackends;
    m_composer->setEnabled(enabled);
    // The mic/attach buttons live in the picker row, not inside the composer.
    m_composer->micButton()->setEnabled(enabled && !m_composer->isBusy());
    m_composer->attachButton()->setEnabled(enabled && !m_composer->isBusy());
    m_sendButton->setEnabled(!noSession && !noBackends);
}

} // namespace okapi
