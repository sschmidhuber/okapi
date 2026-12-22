#pragma once

#include <QHash>
#include <QList>
#include <QUrl>
#include <QWidget>
#include <functional>
#include <optional>

class QLineEdit;
class QTabWidget;
class QToolButton;
class QWebEngineDownloadRequest;
class QWebEnginePage;
class QWebEngineProfile;
class QWebEngineView;

namespace okapi {

class BuiltinSettings;

struct BrowserResult {
    bool success = false;
    QString text;
    QString error;
};

class BrowserView : public QWidget {
    Q_OBJECT

public:
    using ResultCallback = std::function<void(const BrowserResult &)>;

    explicit BrowserView(BuiltinSettings *settings, QWidget *parent = nullptr,
                         bool headless = false);
    ~BrowserView() override;

    [[nodiscard]] QWebEngineView *webView() const;
    [[nodiscard]] QWebEnginePage *page() const;
    [[nodiscard]] QWebEngineProfile *profile() const { return m_profile; }
    [[nodiscard]] int tabCount() const { return static_cast<int>(m_tabs.size()); }
    [[nodiscard]] QString currentTabId() const;

    void openUrl(const QUrl &url, ResultCallback callback, const QString &tabId = {});
    void newTab(const QUrl &url, ResultCallback callback);
    void closeTab(const QString &tabId, const ResultCallback &callback);
    void selectTab(const QString &tabId, ResultCallback callback);
    void listTabs(const ResultCallback &callback) const;
    void showBrowser(const QString &tabId, const ResultCallback &callback);
    void captureSnapshot(ResultCallback callback, const QString &tabId = {});
    void click(const QString &selector, ResultCallback callback, const QString &tabId = {});
    void enterData(const QString &selector, const QString &value, ResultCallback callback,
                   const QString &tabId = {});
    void download(const QUrl &url, const QString &fileName, ResultCallback callback,
                  const QString &tabId = {});

signals:
    void closeRequested();
    void showRequested();
    void statusMessage(const QString &message);

private:
    struct Tab {
        QString id;
        QWebEnginePage *page = nullptr;
        QWebEngineView *view = nullptr;
    };

    struct PendingDownload {
        quint64 id = 0;
        QUrl url;
        QString fileName;
        ResultCallback callback;
    };

    Tab *findTab(const QString &tabId);
    [[nodiscard]] const Tab *findTab(const QString &tabId) const;
    [[nodiscard]] int tabIndex(const QString &tabId) const;
    QString createTab();
    bool removeTab(const QString &tabId);
    void loadUrl(const QString &tabId, const QUrl &url, ResultCallback callback);
    void navigateUserUrl();
    void evaluate(const QString &script, ResultCallback callback, const QString &tabId);
    void updateToolbar();
    [[nodiscard]] QString tabsJson() const;
    void onDownloadRequested(QWebEngineDownloadRequest *download);
    std::optional<PendingDownload> takePendingDownload(QWebEngineDownloadRequest *download);
    bool configureDownload(QWebEngineDownloadRequest *download, const PendingDownload *pending);
    void onDownloadStateChanged(QWebEngineDownloadRequest *download);
    [[nodiscard]] static bool isWebUrl(const QUrl &url);
    [[nodiscard]] static QString safeFileName(const QString &fileName);

    BuiltinSettings *m_settings;
    QWebEngineProfile *m_profile = nullptr;
    QTabWidget *m_tabWidget = nullptr;
    QLineEdit *m_urlEdit = nullptr;
    QToolButton *m_backButton = nullptr;
    QToolButton *m_forwardButton = nullptr;
    QToolButton *m_reloadButton = nullptr;
    QList<Tab> m_tabs;
    QList<PendingDownload> m_pendingDownloads;
    QHash<quint32, ResultCallback> m_activeDownloads;
    quint64 m_nextDownloadId = 1;
    bool m_headless = false;
    bool m_destroyed = false;
};

} // namespace okapi
