#include "ui/browserview.h"

#include "core/builtinsettings.h"

#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLineEdit>
#include <QMetaObject>
#include <QPointer>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QVariantMap>
#include <QWebEngineDownloadRequest>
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
    explicit BrowserPage(QWebEngineProfile *profile, QObject *parent = nullptr)
        : QWebEnginePage(profile, parent) {}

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
};

BrowserView::BrowserView(BuiltinSettings *settings, QWidget *parent)
    : QWidget(parent), m_settings(settings) {
    m_profile = new QWebEngineProfile(this);
    m_profile->setPersistentCookiesPolicy(QWebEngineProfile::NoPersistentCookies);
    m_profile->setHttpCacheType(QWebEngineProfile::MemoryHttpCache);
    m_profile->setPersistentPermissionsPolicy(
        QWebEngineProfile::PersistentPermissionsPolicy::StoreInMemory);
    m_profile->setDownloadPath(m_settings->downloadDirectory());
    m_page = new BrowserPage(m_profile, this);
    m_page->settings()->setAttribute(QWebEngineSettings::JavascriptEnabled, true);
    m_page->settings()->setAttribute(QWebEngineSettings::LocalContentCanAccessRemoteUrls, false);
    m_view = new QWebEngineView(this);
    m_view->setObjectName(QStringLiteral("browserWebView"));
    m_view->setAccessibleName(tr("Built-in browser"));
    m_view->setPage(m_page);

    auto *backButton = new QToolButton(this);
    backButton->setObjectName(QStringLiteral("browserBackButton"));
    backButton->setIcon(style()->standardIcon(QStyle::SP_ArrowBack));
    backButton->setToolTip(tr("Back"));
    backButton->setAutoRaise(true);
    auto *forwardButton = new QToolButton(this);
    forwardButton->setObjectName(QStringLiteral("browserForwardButton"));
    forwardButton->setIcon(style()->standardIcon(QStyle::SP_ArrowForward));
    forwardButton->setToolTip(tr("Forward"));
    forwardButton->setAutoRaise(true);
    auto *reloadButton = new QToolButton(this);
    reloadButton->setObjectName(QStringLiteral("browserReloadButton"));
    reloadButton->setIcon(style()->standardIcon(QStyle::SP_BrowserReload));
    reloadButton->setToolTip(tr("Reload"));
    reloadButton->setAutoRaise(true);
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
    toolbar->addWidget(backButton);
    toolbar->addWidget(forwardButton);
    toolbar->addWidget(reloadButton);
    toolbar->addWidget(m_urlEdit, 1);
    toolbar->addWidget(closeButton);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addLayout(toolbar);
    layout->addWidget(m_view, 1);

    connect(backButton, &QToolButton::clicked, m_view, &QWebEngineView::back);
    connect(forwardButton, &QToolButton::clicked, m_view, &QWebEngineView::forward);
    connect(reloadButton, &QToolButton::clicked, m_view, &QWebEngineView::reload);
    connect(closeButton, &QToolButton::clicked, this, &BrowserView::closeRequested);
    connect(m_urlEdit, &QLineEdit::returnPressed, this, &BrowserView::navigateUserUrl);
    connect(m_view, &QWebEngineView::urlChanged, this,
            [this](const QUrl &url) { m_urlEdit->setText(url.toString()); });
    connect(m_view, &QWebEngineView::loadStarted, this,
            [this] { emit statusMessage(tr("Loading %1…").arg(m_view->url().toString())); });
    connect(m_view, &QWebEngineView::loadFinished, this, [this](bool ok) {
        emit statusMessage(ok ? tr("Loaded %1").arg(m_view->url().toString())
                              : tr("Failed to load %1").arg(m_view->url().toString()));
    });
    connect(m_profile, &QWebEngineProfile::downloadRequested, this,
            &BrowserView::onDownloadRequested);
    connect(m_settings, &BuiltinSettings::changed, this,
            [this] { m_profile->setDownloadPath(m_settings->downloadDirectory()); });
}

BrowserView::~BrowserView() {
    m_destroyed = true;
    m_view->stop();
    delete m_page;
    delete m_view;
    delete m_profile;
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

void BrowserView::navigateUserUrl() {
    const QUrl url = QUrl::fromUserInput(m_urlEdit->text().trimmed());
    if (!isWebUrl(url)) {
        emit statusMessage(tr("Enter a valid HTTP(S) URL."));
        return;
    }
    m_view->load(url);
}

void BrowserView::openUrl(const QUrl &url, ResultCallback callback) {
    if (!isWebUrl(url)) {
        callback(browserError(tr("Only valid HTTP(S) URLs can be opened.")));
        return;
    }
    emit automationRequested();
    auto done = std::make_shared<bool>(false);
    auto connection = std::make_shared<QMetaObject::Connection>();
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    QPointer<BrowserView> guardedSelf(this);
    auto finish = [guardedSelf, callback = std::move(callback), done, connection,
                   timer](const BrowserResult &result) {
        if (!guardedSelf || guardedSelf->m_destroyed || *done)
            return;
        *done = true;
        if (*connection)
            QObject::disconnect(*connection);
        timer->stop();
        timer->deleteLater();
        callback(result);
    };
    *connection = connect(m_view, &QWebEngineView::loadFinished, this,
                          [this, finish, done, connection](bool ok) {
                              if (m_destroyed || *done)
                                  return;
                              if (*connection) {
                                  disconnect(*connection);
                                  *connection = QMetaObject::Connection();
                              }
                              if (!ok) {
                                  finish(browserError(tr("The page could not be loaded.")));
                                  return;
                              }
                              captureSnapshot([finish, done](const BrowserResult &result) {
                                  if (!*done)
                                      finish(result);
                              });
                          });
    connect(timer, &QTimer::timeout, this, [this, finish, done] {
        if (m_destroyed || *done)
            return;
        m_view->stop();
        finish(browserError(tr("Timed out while loading the page.")));
    });
    timer->start(45000);
    m_view->load(url);
}

void BrowserView::captureSnapshot(ResultCallback callback) {
    QPointer<BrowserView> guardedSelf(this);
    m_page->runJavaScript(
        snapshotScript(), [guardedSelf, callback = std::move(callback)](const QVariant &value) {
            if (!guardedSelf || guardedSelf->m_destroyed)
                return;
            const QString snapshot = value.toString();
            if (snapshot.isEmpty())
                callback(browserError(tr("The page did not return any readable content.")));
            else
                callback(browserSuccess(snapshot));
        });
}

void BrowserView::evaluate(const QString &script, ResultCallback callback) {
    QPointer<BrowserView> guardedSelf(this);
    m_page->runJavaScript(
        script, [guardedSelf, callback = std::move(callback)](const QVariant &value) {
            if (!guardedSelf || guardedSelf->m_destroyed)
                return;
            const QVariantMap result = value.toMap();
            if (result.value(QStringLiteral("ok")).toBool()) {
                callback(browserSuccess(result.value(QStringLiteral("text")).toString()));
                return;
            }
            const QString error = result.value(QStringLiteral("error")).toString();
            callback(browserError(error.isEmpty() ? tr("The browser script failed.") : error));
        });
}

void BrowserView::click(const QString &selector, ResultCallback callback) {
    if (selector.trimmed().isEmpty() || selector.size() > 4096) {
        callback(browserError(tr("A valid CSS selector is required.")));
        return;
    }
    emit automationRequested();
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
    evaluate(script, std::move(callback));
}

void BrowserView::enterData(const QString &selector, const QString &value,
                            ResultCallback callback) {
    if (selector.trimmed().isEmpty() || selector.size() > 4096 || value.size() > 100000) {
        callback(browserError(
            tr("A valid CSS selector and a value of at most 100000 characters are required.")));
        return;
    }
    emit automationRequested();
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
    evaluate(script, std::move(callback));
}

void BrowserView::download(const QUrl &url, const QString &fileName, ResultCallback callback) {
    if (!isWebUrl(url)) {
        callback(browserError(tr("Only valid HTTP(S) URLs can be downloaded.")));
        return;
    }
    emit automationRequested();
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
    m_page->download(url, safeFileName(fileName));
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
    const QString directory = m_settings->downloadDirectory();
    if (!QDir().mkpath(directory)) {
        const QString error = tr("The download folder could not be created: %1").arg(directory);
        if (pending)
            pending->callback(browserError(error));
        emit statusMessage(error);
        download->cancel();
        return false;
    }

    QString fileName = pending ? pending->fileName : QString();
    if (fileName.isEmpty())
        fileName = safeFileName(download->suggestedFileName());
    if (fileName.isEmpty())
        fileName = tr("download");
    download->setDownloadDirectory(directory);
    download->setDownloadFileName(fileName);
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
