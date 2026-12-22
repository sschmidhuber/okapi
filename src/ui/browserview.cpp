#include "ui/browserview.h"

#include "core/builtinsettings.h"
#include "core/fileaccess.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QMetaObject>
#include <QPointer>
#include <QSignalBlocker>
#include <QStyle>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QUuid>
#include <QVBoxLayout>
#include <QVariantMap>
#include <QWebEngineDownloadRequest>
#include <QWebEngineHistory>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineSettings>
#include <QWebEngineView>

#include <memory>

namespace okapi {

namespace {

BrowserResult browserError(const QString &message) {
    return BrowserResult{.success = false, .text = {}, .error = message};
}

BrowserResult browserSuccess(const QString &message) {
    return BrowserResult{.success = true, .text = message, .error = {}};
}

QString javaScriptString(const QString &value) {
    const QString json =
        QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact));
    return json.mid(1, json.size() - 2);
}

QString snapshotScript() {
    return QString::fromUtf8(R"JS((() => {
  const clean = (value) => (value || '').replace(/\s+/g, ' ').trim();
  const readable = (element) => {
    const visible = clean(element.innerText);
    if (visible) return visible;
    const clone = element.cloneNode(true);
    clone.querySelectorAll('script, style, noscript, template').forEach((node) => node.remove());
    return clean(clone.textContent);
  };
  const selector = (element) => {
    if (element.id) return '#' + CSS.escape(element.id);
    const parts = [];
    let current = element;
    while (current && current.nodeType === Node.ELEMENT_NODE && parts.length < 5) {
      let part = current.tagName.toLowerCase();
      if (current.id) {
        part += '#' + CSS.escape(current.id);
        parts.unshift(part);
        break;
      }
      const parent = current.parentElement;
      if (parent) {
        const siblings = Array.from(parent.children).filter(
          (candidate) => candidate.tagName === current.tagName);
        if (siblings.length > 1) part += ':nth-of-type(' + (siblings.indexOf(current) + 1) + ')';
      }
      parts.unshift(part);
      current = parent;
    }
    return parts.join(' > ').slice(0, 500);
  };
  const quote = (value) => clean(value).replace(/["\\]/g, '\\$&').slice(0, 160);
  const title = clean(document.title) || clean(location.hostname) || 'Untitled page';
  const text = (document.body ? readable(document.body) : '').slice(0, 24000);
  const links = Array.from(document.querySelectorAll('a[href]')).slice(0, 120).map((link) => {
    const label = quote(readable(link) || link.getAttribute('aria-label') || link.href) || 'Link';
    return '- [' + label + '](' + link.href + ')\n  Selector: `' + selector(link) + '`';
  }).join('\n');
  const controls = Array.from(document.querySelectorAll('input, textarea, select, button')).slice(0, 120).map((control) => {
    const type = control.tagName.toLowerCase() === 'input' ? (control.type || 'text') : control.tagName.toLowerCase();
    const name = control.name ? ' name="' + quote(control.name) + '"' : '';
    const placeholder = control.placeholder ? ' placeholder="' + quote(control.placeholder) + '"' : '';
    const label = quote(control.getAttribute('aria-label') || readable(control) || control.value || control.placeholder || control.name || type);
    return '- ' + type + name + placeholder + ' "' + label + '"\n  Selector: `' + selector(control) + '`';
  }).join('\n');
  const sections = ['# ' + title, 'URL: ' + location.href, '', '## Page text', text || '(no visible text)'];
  if (links) sections.push('', '## Links', links);
  if (controls) sections.push('', '## Form controls', controls);
  return sections.join('\n').slice(0, 40000);
})())JS");
}

} // namespace

class BrowserPage : public QWebEnginePage {
public:
    explicit BrowserPage(QWebEngineProfile *profile, QObject *parent, bool headless)
        : QWebEnginePage(profile, parent), m_headless(headless) {}

    QWebEnginePage *createWindow(WebWindowType type) override {
        Q_UNUSED(type)
        return this;
    }

    bool acceptNavigationRequest(const QUrl &url, NavigationType type, bool isMainFrame) override {
        Q_UNUSED(type)
        if (!isMainFrame)
            return true;
        const QString scheme = url.scheme().toLower();
        if (scheme == QLatin1String("http") || scheme == QLatin1String("https") ||
            scheme == QLatin1String("about") || scheme == QLatin1String("blob") ||
            scheme == QLatin1String("qrc"))
            return QWebEnginePage::acceptNavigationRequest(url, type, isMainFrame);
        return false;
    }

protected:
    void javaScriptConsoleMessage(JavaScriptConsoleMessageLevel level, const QString &message,
                                  int lineNumber, const QString &sourceID) override {
        if (m_headless && !qEnvironmentVariableIsSet("OKAPI_DEBUG_BROWSER"))
            return;
        QWebEnginePage::javaScriptConsoleMessage(level, message, lineNumber, sourceID);
    }

private:
    bool m_headless;
};

BrowserView::BrowserView(BuiltinSettings *settings, QWidget *parent, bool headless)
    : QWidget(parent), m_settings(settings), m_headless(headless) {
    m_profile = new QWebEngineProfile(this);
    m_profile->setPersistentCookiesPolicy(QWebEngineProfile::NoPersistentCookies);
    m_profile->setHttpCacheType(QWebEngineProfile::MemoryHttpCache);
    m_profile->setPersistentPermissionsPolicy(
        QWebEngineProfile::PersistentPermissionsPolicy::StoreInMemory);
    m_profile->setDownloadPath(m_settings->downloadDirectory());

    m_backButton = new QToolButton(this);
    m_backButton->setObjectName(QStringLiteral("browserBackButton"));
    m_backButton->setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
    m_backButton->setToolTip(tr("Back"));
    m_backButton->setAutoRaise(true);
    m_forwardButton = new QToolButton(this);
    m_forwardButton->setObjectName(QStringLiteral("browserForwardButton"));
    m_forwardButton->setIcon(style()->standardIcon(QStyle::SP_ArrowForward));
    m_forwardButton->setToolTip(tr("Forward"));
    m_forwardButton->setAutoRaise(true);
    m_reloadButton = new QToolButton(this);
    m_reloadButton->setObjectName(QStringLiteral("browserReloadButton"));
    m_reloadButton->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
    m_reloadButton->setToolTip(tr("Reload"));
    m_reloadButton->setAutoRaise(true);
    m_urlEdit = new QLineEdit(this);
    m_urlEdit->setObjectName(QStringLiteral("browserUrlEdit"));
    m_urlEdit->setAccessibleName(tr("Browser address"));
    m_urlEdit->setPlaceholderText(tr("Enter an HTTP(S) URL"));
    m_urlEdit->setClearButtonEnabled(true);
    auto *closeButton = new QToolButton(this);
    closeButton->setObjectName(QStringLiteral("browserCloseButton"));
    closeButton->setIcon(style()->standardIcon(QStyle::SP_DialogCloseButton));
    closeButton->setToolTip(tr("Close browser"));
    closeButton->setAutoRaise(true);

    auto *toolbar = new QHBoxLayout();
    toolbar->setContentsMargins(4, 4, 4, 4);
    toolbar->setSpacing(4);
    toolbar->addWidget(m_backButton);
    toolbar->addWidget(m_forwardButton);
    toolbar->addWidget(m_reloadButton);
    toolbar->addWidget(m_urlEdit, 1);
    toolbar->addWidget(closeButton);

    m_tabWidget = new QTabWidget(this);
    m_tabWidget->setObjectName(QStringLiteral("browserTabs"));
    m_tabWidget->setDocumentMode(true);
    m_tabWidget->setTabsClosable(true);
    auto *addButton = new QToolButton(m_tabWidget);
    addButton->setObjectName(QStringLiteral("browserNewTabButton"));
    addButton->setText(QStringLiteral("+"));
    addButton->setToolTip(tr("New tab"));
    addButton->setAutoRaise(true);
    m_tabWidget->setCornerWidget(addButton, Qt::TopRightCorner);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(toolbar);
    layout->addWidget(m_tabWidget, 1);

    connect(m_backButton, &QToolButton::clicked, this, [this] {
        if (auto *view = webView())
            view->back();
    });
    connect(m_forwardButton, &QToolButton::clicked, this, [this] {
        if (auto *view = webView())
            view->forward();
    });
    connect(m_reloadButton, &QToolButton::clicked, this, [this] {
        if (auto *view = webView())
            view->reload();
    });
    connect(closeButton, &QToolButton::clicked, this, &BrowserView::closeRequested);
    connect(addButton, &QToolButton::clicked, this, [this] { createTab(); });
    connect(m_urlEdit, &QLineEdit::returnPressed, this, &BrowserView::navigateUserUrl);
    connect(m_tabWidget, &QTabWidget::currentChanged, this, [this](int) {
        if (const auto *tab = findTab(QString()))
            m_urlEdit->setText(tab->view->url().toString());
        else
            m_urlEdit->clear();
        updateToolbar();
    });
    connect(m_tabWidget, &QTabWidget::tabCloseRequested, this, [this](int index) {
        if (index >= 0 && index < m_tabs.size())
            removeTab(m_tabs.at(index).id);
    });
    connect(m_profile, &QWebEngineProfile::downloadRequested, this,
            &BrowserView::onDownloadRequested);
    connect(m_settings, &BuiltinSettings::changed, this,
            [this] { m_profile->setDownloadPath(m_settings->downloadDirectory()); });

    createTab();
}

BrowserView::~BrowserView() {
    m_destroyed = true;
    for (const auto &tab : m_tabs)
        tab.view->stop();
    delete m_tabWidget;
    for (const auto &tab : m_tabs)
        delete tab.page;
    delete m_profile;
}

BrowserView::Tab *BrowserView::findTab(const QString &tabId) {
    if (tabId.isEmpty()) {
        const int index = m_tabWidget->currentIndex();
        if (index < 0 || index >= m_tabs.size())
            return nullptr;
        return &*(m_tabs.begin() + index);
    }
    for (auto &tab : m_tabs) {
        if (tab.id == tabId)
            return &tab;
    }
    return nullptr;
}

const BrowserView::Tab *BrowserView::findTab(const QString &tabId) const {
    if (tabId.isEmpty()) {
        const int index = m_tabWidget->currentIndex();
        return index >= 0 && index < m_tabs.size() ? &m_tabs.at(index) : nullptr;
    }
    for (const auto &tab : m_tabs) {
        if (tab.id == tabId)
            return &tab;
    }
    return nullptr;
}

int BrowserView::tabIndex(const QString &tabId) const {
    for (qsizetype i = 0; i < m_tabs.size(); ++i) {
        if (m_tabs.at(i).id == tabId)
            return static_cast<int>(i);
    }
    return -1;
}

QWebEngineView *BrowserView::webView() const {
    const auto *tab = findTab(QString());
    return tab ? tab->view : nullptr;
}

QWebEnginePage *BrowserView::page() const {
    const auto *tab = findTab(QString());
    return tab ? tab->page : nullptr;
}

QString BrowserView::currentTabId() const {
    const auto *tab = findTab(QString());
    return tab ? tab->id : QString();
}

QString BrowserView::createTab() {
    const QString id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    auto *page = new BrowserPage(m_profile, this, m_headless);
    page->settings()->setAttribute(QWebEngineSettings::JavascriptEnabled, true);
    page->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
    auto *view = new QWebEngineView();
    view->setObjectName(QStringLiteral("browserWebView"));
    view->setAccessibleName(tr("Built-in browser"));
    view->setPage(page);

    connect(view, &QWebEngineView::titleChanged, this, [this, id](const QString &title) {
        const int index = tabIndex(id);
        if (index >= 0)
            m_tabWidget->setTabText(index, title.isEmpty() ? tr("New tab") : title);
    });
    connect(view, &QWebEngineView::urlChanged, this, [this, id](const QUrl &url) {
        const int index = tabIndex(id);
        if (index >= 0)
            m_tabWidget->setTabToolTip(index, url.toString());
        if (currentTabId() == id)
            m_urlEdit->setText(url.toString());
        updateToolbar();
    });
    connect(view, &QWebEngineView::loadStarted, this, [this, id] {
        if (currentTabId() == id) {
            const auto *tab = findTab(id);
            if (tab)
                emit statusMessage(tr("Loading %1…").arg(tab->view->url().toString()));
        }
    });
    connect(view, &QWebEngineView::loadFinished, this, [this, id](bool ok) {
        updateToolbar();
        if (currentTabId() != id)
            return;
        const auto *tab = findTab(id);
        if (!tab)
            return;
        emit statusMessage(ok ? tr("Loaded %1").arg(tab->view->url().toString())
                              : tr("Failed to load %1").arg(tab->view->url().toString()));
    });

    const QSignalBlocker blocker(m_tabWidget);
    m_tabs.append(Tab{.id = id, .page = page, .view = view});
    const int index = m_tabWidget->addTab(view, tr("New tab"));
    m_tabWidget->setTabToolTip(index, id);
    m_tabWidget->setCurrentIndex(index);
    view->setUrl(QUrl(QStringLiteral("about:blank")));
    updateToolbar();
    return id;
}

bool BrowserView::removeTab(const QString &tabId) {
    const int index = tabIndex(tabId);
    if (index < 0)
        return false;
    Tab removed;
    {
        const QSignalBlocker blocker(m_tabWidget);
        m_tabWidget->removeTab(index);
        removed = m_tabs.takeAt(index);
    }
    delete removed.view;
    delete removed.page;
    if (const auto *tab = findTab(QString()))
        m_urlEdit->setText(tab->view->url().toString());
    else
        m_urlEdit->clear();
    updateToolbar();
    return true;
}

void BrowserView::updateToolbar() {
    const auto *tab = findTab(QString());
    const bool enabled = tab != nullptr;
    m_backButton->setEnabled(enabled && tab->view->history()->canGoBack());
    m_forwardButton->setEnabled(enabled && tab->view->history()->canGoForward());
    m_reloadButton->setEnabled(enabled);
    m_urlEdit->setEnabled(enabled);
}

void BrowserView::navigateUserUrl() {
    const auto *tab = findTab(QString());
    if (!tab)
        return;
    const QUrl url = QUrl::fromUserInput(m_urlEdit->text().trimmed());
    if (!isWebUrl(url)) {
        emit statusMessage(tr("Enter a valid HTTP(S) URL."));
        return;
    }
    tab->view->load(url);
}

bool BrowserView::isWebUrl(const QUrl &url) {
    const QString scheme = url.scheme().toLower();
    return url.isValid() && !url.host().isEmpty() &&
           (scheme == QLatin1String("http") || scheme == QLatin1String("https"));
}

QString BrowserView::safeFileName(const QString &fileName) {
    QString normalized = fileName.trimmed();
    normalized.replace(u'\\', u'/');
    const QString name = QFileInfo(normalized).fileName();
    return name == QLatin1String(".") || name == QLatin1String("..") ? QString() : name;
}

void BrowserView::openUrl(const QUrl &url, ResultCallback callback, const QString &tabId) {
    if (!isWebUrl(url)) {
        callback(browserError(tr("Only valid HTTP(S) URLs can be opened.")));
        return;
    }
    QString id = tabId;
    if (m_tabs.isEmpty() && tabId.isEmpty())
        id = createTab();
    const auto *tab = findTab(id);
    if (!tab) {
        callback(browserError(tr("The requested browser tab does not exist.")));
        return;
    }
    loadUrl(tab->id, url, std::move(callback));
}

void BrowserView::newTab(const QUrl &url, ResultCallback callback) {
    if (!url.isEmpty() && !isWebUrl(url)) {
        callback(browserError(tr("Only valid HTTP(S) URLs can be opened.")));
        return;
    }
    const QString id = createTab();
    if (url.isEmpty()) {
        callback(browserSuccess(tabsJson()));
        return;
    }
    loadUrl(id, url, std::move(callback));
}

void BrowserView::loadUrl(const QString &tabId, const QUrl &url, ResultCallback callback) {
    const auto *tab = findTab(tabId);
    if (!tab) {
        callback(browserError(tr("The requested browser tab does not exist.")));
        return;
    }
    QPointer<QWebEngineView> guardedView(tab->view);
    QPointer<BrowserView> guardedSelf(this);
    auto done = std::make_shared<bool>(false);
    auto connection = std::make_shared<QMetaObject::Connection>();
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    auto finish = [guardedSelf, guardedView, tabId, callback = std::move(callback), done,
                   connection, timer](const BrowserResult &result) {
        if (!guardedSelf || guardedSelf->m_destroyed || *done)
            return;
        *done = true;
        if (*connection)
            QObject::disconnect(*connection);
        timer->stop();
        timer->deleteLater();
        if (!guardedView || !guardedSelf->findTab(tabId))
            callback(browserError(tr("The browser tab was closed before the page loaded.")));
        else
            callback(result);
    };
    *connection = connect(guardedView.data(), &QWebEngineView::loadFinished, this,
                          [guardedSelf, guardedView, tabId, finish, done, connection](bool ok) {
                              if (!guardedView) {
                                  finish(browserError(tr("The browser tab was closed.")));
                                  return;
                              }
                              if (*done)
                                  return;
                              disconnect(*connection);
                              *connection = QMetaObject::Connection();
                              if (!ok) {
                                  finish(browserError(tr("The page could not be loaded.")));
                                  return;
                              }
                              guardedSelf->captureSnapshot(
                                  [finish, done](const BrowserResult &result) {
                                      if (!*done)
                                          finish(result);
                                  },
                                  tabId);
                          });
    connect(timer, &QTimer::timeout, this, [guardedView, finish, done] {
        if (*done)
            return;
        if (guardedView)
            guardedView->stop();
        finish(browserError(tr("Timed out while loading the page.")));
    });
    timer->start(45000);
    guardedView->load(url);
}

void BrowserView::captureSnapshot(ResultCallback callback, const QString &tabId) {
    const auto *tab = findTab(tabId);
    if (!tab) {
        callback(browserError(tr("The requested browser tab does not exist.")));
        return;
    }
    QPointer<BrowserView> guardedSelf(this);
    QPointer<QWebEnginePage> guardedPage(tab->page);
    const QString id = tab->id;
    guardedPage->runJavaScript(
        snapshotScript(),
        [guardedSelf, guardedPage, id, callback = std::move(callback)](const QVariant &value) {
            if (!guardedSelf || guardedSelf->m_destroyed)
                return;
            if (!guardedPage || !guardedSelf->findTab(id)) {
                callback(browserError(tr("The browser tab was closed.")));
                return;
            }
            const QString snapshot = value.toString();
            if (snapshot.isEmpty())
                callback(browserError(tr("The page did not return any readable content.")));
            else
                callback(browserSuccess(tr("Tab ID: %1\n%2").arg(id, snapshot).left(40000)));
        });
}

void BrowserView::evaluate(const QString &script, ResultCallback callback, const QString &tabId) {
    const auto *tab = findTab(tabId);
    if (!tab) {
        callback(browserError(tr("The requested browser tab does not exist.")));
        return;
    }
    QPointer<BrowserView> guardedSelf(this);
    QPointer<QWebEnginePage> guardedPage(tab->page);
    const QString id = tab->id;
    guardedPage->runJavaScript(script, [guardedSelf, guardedPage, id,
                                        callback = std::move(callback)](const QVariant &value) {
        if (!guardedSelf || guardedSelf->m_destroyed)
            return;
        if (!guardedPage || !guardedSelf->findTab(id)) {
            callback(browserError(tr("The browser tab was closed.")));
            return;
        }
        const QVariantMap result = value.toMap();
        if (result.value(QStringLiteral("ok")).toBool()) {
            callback(browserSuccess(result.value(QStringLiteral("text")).toString()));
            return;
        }
        const QString error = result.value(QStringLiteral("error")).toString();
        callback(browserError(error.isEmpty() ? tr("The browser script failed.") : error));
    });
}

void BrowserView::click(const QString &selector, ResultCallback callback, const QString &tabId) {
    if (selector.trimmed().isEmpty() || selector.size() > 4096) {
        callback(browserError(tr("A valid CSS selector is required.")));
        return;
    }
    const QString script = QString::fromUtf8(R"JS((() => {
  let element;
  try {
    element = document.querySelector(%1);
  } catch (error) {
    return {ok: false, error: 'Invalid CSS selector: ' + error.message};
  }
  if (!element) return {ok: false, error: 'No element matches the selector.'};
  if (element.disabled) return {ok: false, error: 'The element is disabled.'};
  element.scrollIntoView({block: 'center'});
  element.click();
  const text = (element.innerText || element.value || element.tagName || '').replace(/\s+/g, ' ').trim();
  return {ok: true, text: 'Clicked ' + element.tagName.toLowerCase() + (text ? ': ' + text.slice(0, 500) : '')};
})())JS")
                               .arg(javaScriptString(selector));
    evaluate(script, std::move(callback), tabId);
}

void BrowserView::enterData(const QString &selector, const QString &value, ResultCallback callback,
                            const QString &tabId) {
    if (selector.trimmed().isEmpty() || selector.size() > 4096 || value.size() > 100000) {
        callback(browserError(
            tr("A valid CSS selector and a value of at most 100000 characters are required.")));
        return;
    }
    const QString script = QString::fromUtf8(R"JS((() => {
  let element;
  try {
    element = document.querySelector(%1);
  } catch (error) {
    return {ok: false, error: 'Invalid CSS selector: ' + error.message};
  }
  if (!element) return {ok: false, error: 'No element matches the selector.'};
  if (element.disabled || element.readOnly) return {ok: false, error: 'The form control is disabled or read-only.'};
  const value = %2;
  const tag = element.tagName.toLowerCase();
  const type = (element.type || '').toLowerCase();
  if (tag === 'input' && (type === 'checkbox' || type === 'radio')) {
    element.checked = /^(true|1|yes|on)$/i.test(value);
  } else if (tag === 'select') {
    const option = Array.from(element.options).find(
      (candidate) => candidate.value === value || candidate.text === value);
    if (!option) return {ok: false, error: 'No option matches the supplied value.'};
    element.value = option.value;
  } else if (tag === 'input' || tag === 'textarea' || tag === 'select') {
    element.value = value;
  } else if (element.isContentEditable) {
    element.textContent = value;
  } else {
    return {ok: false, error: 'The selected element is not a form control.'};
  }
  element.dispatchEvent(new Event('input', {bubbles: true}));
  element.dispatchEvent(new Event('change', {bubbles: true}));
  return {ok: true, text: 'Entered data into ' + tag + (element.name ? ' "' + element.name + '"' : '')};
})())JS")
                               .arg(javaScriptString(selector), javaScriptString(value));
    evaluate(script, std::move(callback), tabId);
}

void BrowserView::download(const QUrl &url, const QString &fileName, ResultCallback callback,
                           const QString &tabId) {
    if (!isWebUrl(url)) {
        callback(browserError(tr("Only valid HTTP(S) URLs can be downloaded.")));
        return;
    }
    const auto *tab = findTab(tabId);
    if (!tab) {
        callback(browserError(tr("The requested browser tab does not exist.")));
        return;
    }
    const quint64 id = m_nextDownloadId++;
    m_pendingDownloads.append(PendingDownload{
        .id = id,
        .url = url,
        .fileName = safeFileName(fileName),
        .callback = std::move(callback),
    });
    QTimer::singleShot(45000, this, [this, id] {
        if (m_destroyed)
            return;
        for (qsizetype i = 0; i < m_pendingDownloads.size(); ++i) {
            if (m_pendingDownloads.at(i).id != id)
                continue;
            const PendingDownload pending = m_pendingDownloads.takeAt(i);
            pending.callback(browserError(tr("Timed out while starting the download.")));
            return;
        }
    });
    tab->page->download(url, safeFileName(fileName));
}

QString BrowserView::tabsJson() const {
    QJsonArray tabs;
    const QString activeId = currentTabId();
    for (const auto &tab : m_tabs) {
        tabs.append(QJsonObject{
            {QStringLiteral("id"), tab.id},
            {QStringLiteral("title"), tab.view->title()},
            {QStringLiteral("url"), tab.view->url().toString()},
            {QStringLiteral("active"), tab.id == activeId},
        });
    }
    return QString::fromUtf8(QJsonDocument(tabs).toJson(QJsonDocument::Compact));
}

void BrowserView::listTabs(const ResultCallback &callback) const {
    callback(browserSuccess(tabsJson()));
}

void BrowserView::closeTab(const QString &tabId, const ResultCallback &callback) {
    const QString id = tabId.isEmpty() ? currentTabId() : tabId;
    if (id.isEmpty() || !removeTab(id)) {
        callback(browserError(tr("The requested browser tab does not exist.")));
        return;
    }
    callback(browserSuccess(tabsJson()));
}

void BrowserView::selectTab(const QString &tabId, ResultCallback callback) {
    const int index = tabIndex(tabId);
    if (index < 0) {
        callback(browserError(tr("The requested browser tab does not exist.")));
        return;
    }
    m_tabWidget->setCurrentIndex(index);
    captureSnapshot(std::move(callback), tabId);
}

void BrowserView::showBrowser(const QString &tabId, const ResultCallback &callback) {
    QString id = tabId;
    if (m_tabs.isEmpty() && tabId.isEmpty())
        id = createTab();
    if (id.isEmpty())
        id = currentTabId();
    const int index = tabIndex(id);
    if (index < 0) {
        callback(browserError(tr("The requested browser tab does not exist.")));
        return;
    }
    m_tabWidget->setCurrentIndex(index);
    emit showRequested();
    callback(browserSuccess(tr("Browser is visible for user input. Tab ID: %1").arg(id)));
}

std::optional<BrowserView::PendingDownload>
BrowserView::takePendingDownload(QWebEngineDownloadRequest *download) {
    qsizetype match = -1;
    for (qsizetype i = 0; i < m_pendingDownloads.size(); ++i) {
        const PendingDownload &pending = m_pendingDownloads.at(i);
        if (pending.url == download->url() ||
            (!pending.fileName.isEmpty() && pending.fileName == download->suggestedFileName())) {
            match = i;
            break;
        }
    }
    if (match < 0 && m_pendingDownloads.size() == 1)
        match = 0;
    if (match < 0)
        return std::nullopt;
    return m_pendingDownloads.takeAt(match);
}

bool BrowserView::configureDownload(QWebEngineDownloadRequest *download,
                                    const PendingDownload *pending) {
    const auto reject = [this, download, pending](const QString &error) {
        if (pending)
            pending->callback(browserError(error));
        emit statusMessage(error);
        download->cancel();
        return false;
    };

    QString fileName = pending ? pending->fileName : QString();
    if (fileName.isEmpty())
        fileName = safeFileName(download->suggestedFileName());
    if (fileName.isEmpty())
        fileName = tr("download");

    const QString directory = m_settings->downloadDirectory();
    const BuiltinFileAccess access(m_settings);
    QString error;
    QString resolved = access.resolveWritePath(QDir(directory).filePath(fileName), &error);
    if (resolved.isEmpty())
        return reject(error);
    if (QFileInfo(resolved).isDir())
        return reject(tr("The download target is not a file: %1").arg(resolved));
    if (!QDir().mkpath(QFileInfo(resolved).absolutePath()))
        return reject(tr("The download folder could not be created: %1").arg(directory));

    resolved = access.resolveWritePath(resolved, &error);
    if (resolved.isEmpty())
        return reject(error);
    if (QFileInfo(resolved).isDir())
        return reject(tr("The download target is not a file: %1").arg(resolved));
    download->setDownloadDirectory(QFileInfo(resolved).absolutePath());
    download->setDownloadFileName(QFileInfo(resolved).fileName());
    return true;
}

void BrowserView::onDownloadStateChanged(QWebEngineDownloadRequest *download) {
    if (m_destroyed)
        return;
    const auto state = download->state();
    if (state != QWebEngineDownloadRequest::DownloadCompleted &&
        state != QWebEngineDownloadRequest::DownloadCancelled &&
        state != QWebEngineDownloadRequest::DownloadInterrupted)
        return;
    const QString path = QDir(download->downloadDirectory()).filePath(download->downloadFileName());
    const bool ok = state == QWebEngineDownloadRequest::DownloadCompleted;
    const auto callback = m_activeDownloads.take(download->id());
    if (callback) {
        if (ok)
            callback(browserSuccess(tr("Downloaded to %1").arg(path)));
        else
            callback(browserError(download->interruptReasonString().isEmpty()
                                      ? tr("The download did not complete.")
                                      : download->interruptReasonString()));
    }
    emit statusMessage(ok ? tr("Downloaded %1").arg(path) : tr("Download failed: %1").arg(path));
}

void BrowserView::onDownloadRequested(QWebEngineDownloadRequest *download) {
    if (m_destroyed) {
        download->cancel();
        return;
    }
    auto pending = takePendingDownload(download);
    if (!configureDownload(download, pending ? &*pending : nullptr))
        return;
    if (pending)
        m_activeDownloads.insert(download->id(), pending->callback);
    connect(download, &QWebEngineDownloadRequest::stateChanged, this,
            [this, download] { onDownloadStateChanged(download); });
    download->accept();
}

} // namespace okapi
