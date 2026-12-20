#include "ui/settingsdialog.h"
#include "ui/theme.h"
#include "ui_settingsdialog.h"

#include "core/backendregistry.h"
#include "core/builtinsettings.h"
#include "core/mcpmanager.h"
#include "core/mcpregistry.h"
#include "core/modeldefaults.h"
#include "core/prompttemplateregistry.h"
#include "core/shortcutregistry.h"
#include "core/sttregistry.h"
#include "core/systemprompt.h"
#include "core/ttsregistry.h"
#include "core/uisettings.h"
#include "ui/backendpage.h"
#include "ui/builtinpage.h"
#include "ui/defaultspage.h"
#include "ui/mcppage.h"
#include "ui/prompttemplatespage.h"
#include "ui/shortcutpage.h"
#include "ui/sttpage.h"
#include "ui/systempromptpage.h"
#include "ui/ttspage.h"
#include "ui/userinterfacepage.h"

#include <QDialogButtonBox>
#include <QListWidget>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStackedWidget>
#include <QTabWidget>

namespace okapi {

SettingsDialog::SettingsDialog(BackendRegistry *backendRegistry, McpRegistry *mcpRegistry,
                               McpManager *mcpManager, SttRegistry *sttRegistry,
                               TtsRegistry *ttsRegistry, SystemPrompt *systemPrompt,
                               ShortcutRegistry *shortcutRegistry, UiSettings *uiSettings,
                               BuiltinSettings *builtinSettings,
                               PromptTemplateRegistry *promptTemplates,
                               ModelDefaults *modelDefaults,
                               const QHash<QString, QStringList> *detectedModels, QWidget *parent)
    : QDialog(parent) {
    // The dialog shell comes from ui/settingsdialog.ui; categories and tabs
    // are registered dynamically below.
    m_ui = std::make_unique<Ui::SettingsDialog>();
    m_ui->setupUi(this);
    m_categories = m_ui->categories;
    m_stack = m_ui->stack;

    addCategory(tr("General"), QStringLiteral("general"),
                QStringLiteral(":/resources/icons/general.svg"));
    addTab(tr("System Prompt"), QStringLiteral("systemprompt"),
           [systemPrompt, uiSettings, stack = m_stack] {
               return new SystemPromptPage(systemPrompt, uiSettings, stack);
           });
    addTab(tr("Prompt Templates"), QStringLiteral("prompttemplates"),
           [promptTemplates, stack = m_stack] {
               return new PromptTemplatesPage(promptTemplates, stack);
           });
    addTab(tr("User Interface"), QStringLiteral("userinterface"),
           [uiSettings, stack = m_stack] { return new UserInterfacePage(uiSettings, stack); });

    addCategory(tr("Models"), QStringLiteral("models"),
                QStringLiteral(":/resources/icons/ai_chip.svg"));
    addTab(tr("LLM"), QStringLiteral("llm"),
           [backendRegistry, stack = m_stack] { return new BackendPage(backendRegistry, stack); });
    addTab(tr("Defaults"), QStringLiteral("defaults"),
           [backendRegistry, modelDefaults, detectedModels, stack = m_stack] {
               return new DefaultsPage(backendRegistry, modelDefaults, detectedModels, stack);
           });
    addTab(tr("STT"), QStringLiteral("stt"), [sttRegistry, backendRegistry, stack = m_stack] {
        return new SttPage(sttRegistry, backendRegistry, stack);
    });
    addTab(tr("TTS"), QStringLiteral("tts"), [ttsRegistry, backendRegistry, stack = m_stack] {
        return new TtsPage(ttsRegistry, backendRegistry, stack);
    });

    addCategory(tr("Tools"), QStringLiteral("tools"),
                QStringLiteral(":/resources/icons/tools.svg"));
    addTab(tr("Built-in"), QStringLiteral("builtin"),
           [builtinSettings, stack = m_stack] { return new BuiltinPage(builtinSettings, stack); });
    addTab(tr("MCP"), QStringLiteral("mcp"), [mcpRegistry, mcpManager, stack = m_stack] {
        return new McpPage(mcpRegistry, mcpManager, stack);
    });

    addCategory(tr("Shortcuts"), QStringLiteral("shortcuts"),
                QStringLiteral(":/resources/icons/keyboard.svg"));
    addTab(tr("Shortcuts"), QStringLiteral("shortcuts"), [shortcutRegistry, stack = m_stack] {
        return new ShortcutPage(shortcutRegistry, stack);
    });

    // Stretch factor 0 for the sidebar: on the first layout QSplitter
    // distributes extra space by stretch factor, so (1, 1) made the category
    // list grow far beyond its maximum width until the handle was moved once.
    m_ui->splitter->setStretchFactor(0, 1);

    connect(m_categories, &QListWidget::currentRowChanged, this, [this](int row) {
        m_stack->setCurrentIndex(row);
        buildCurrentTab();
    });
    connect(m_ui->buttonBox, &QDialogButtonBox::rejected, this, &QDialog::reject);

    {
        // Do not build the initial page in the constructor: a heavy first
        // page (the system prompt's web preview) would delay constructing
        // the dialog. It is built in showEvent() instead, still before the
        // modal event loop starts (building it from a timer inside exec()
        // broke the dialog under X11/AT-SPI, see PR history).
        const QSignalBlocker blocker(m_categories);
        m_categories->setCurrentRow(0);
    }
    m_stack->setCurrentIndex(0);
}

void SettingsDialog::showEvent(QShowEvent *event) {
    QDialog::showEvent(event);
    buildCurrentTab();
}

void SettingsDialog::selectPage(const QString &pageId) {
    const QString category = pageId.section(u'/', 0, 0);
    const QString tab = pageId.section(u'/', 1);

    for (int i = 0; i < m_categories->count(); ++i) {
        if (m_categories->item(i)->data(Qt::UserRole + 1).toString() == category) {
            m_categories->setCurrentRow(i);
            m_stack->setCurrentIndex(i);
            break;
        }
    }

    const int tabIndex = static_cast<int>(m_tabIds.indexOf(tab));
    if (tabIndex >= 0) {
        const int categoryRow = m_categories->currentRow();
        if (categoryRow >= 0 && categoryRow < m_tabWidgets.size()) {
            const int offset = m_tabOffsets.value(categoryRow, 0);
            m_tabWidgets.at(categoryRow)->setCurrentIndex(tabIndex - offset);
        }
    }
}

SettingsDialog::~SettingsDialog() = default;

void SettingsDialog::addCategory(const QString &title, const QString &categoryId,
                                 const QString &iconPath) {
    auto *tabs = new QTabWidget(m_stack);
    tabs->setDocumentMode(true);
    m_stack->addWidget(tabs);
    m_tabWidgets.append(tabs);
    m_tabOffsets.append(static_cast<int>(m_tabIds.count()));

    auto *item = new QListWidgetItem(title, m_categories);
    // Always use the bundled icon: theme lookups resolve to whatever the
    // installed icon theme provides, which may differ between (older or
    // newer) KDE installations and other desktops.
    item->setIcon(themedIcon(iconPath));
    item->setData(Qt::UserRole, m_stack->count() - 1);
    item->setData(Qt::UserRole + 1, categoryId);

    // Build a page only when its tab is first selected.
    connect(tabs, &QTabWidget::currentChanged, this,
            [this, tabs](int index) { ensureTabBuilt(tabs, index); });
}

void SettingsDialog::addTab(const QString &title, const QString &tabId,
                            std::function<QWidget *()> factory) {
    auto *tabs = m_tabWidgets.constLast();
    // Register before adding the tab: adding the first tab of a category
    // emits currentChanged(0), which must already find the factory.
    m_tabTitles.append(title);
    m_tabIds.append(tabId);
    m_tabFactories.append(std::move(factory));
    m_tabBuilt.append(false);
    // Placeholder page; replaced by the real page in ensureTabBuilt(). The
    // signal is blocked because adding the first tab emits currentChanged(0);
    // pages are built on demand (showEvent for the initial page, category or
    // tab changes afterwards) instead of eagerly at registration.
    const QSignalBlocker blocker(tabs);
    tabs->addTab(new QWidget(tabs), title);
}

void SettingsDialog::buildCurrentTab() {
    const int row = m_categories->currentRow();
    if (row < 0 || row >= m_tabWidgets.size())
        return;
    auto *tabs = m_tabWidgets.at(row);
    ensureTabBuilt(tabs, tabs->currentIndex());
}

void SettingsDialog::ensureTabBuilt(QTabWidget *tabs, int index) {
    const qsizetype categoryRow = m_tabWidgets.indexOf(tabs);
    if (categoryRow < 0 || index < 0)
        return;
    const int global = m_tabOffsets.value(static_cast<int>(categoryRow), 0) + index;
    if (global >= static_cast<int>(m_tabFactories.size()) || m_tabBuilt.value(global, true))
        return;
    // Mark as built before swapping the placeholder so the currentChanged
    // signals emitted by removeTab/insertTab do not recurse.
    m_tabBuilt[global] = true;
    QWidget *page = m_tabFactories.at(global)();
    const QSignalBlocker blocker(tabs);
    tabs->removeTab(index);
    tabs->insertTab(index, page, m_tabTitles.at(global));
    tabs->setCurrentIndex(index);
}

} // namespace okapi
