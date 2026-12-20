#pragma once

#include <QHash>
#include <QList>
#include <QUrl>
#include <QWidget>
#include <functional>
#include <optional>

class QLineEdit;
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

    explicit BrowserView(BuiltinSettings *settings, QWidget *parent = nullptr);
    ~BrowserView() override;

    [[nodiscard]] QWebEngineView *webView() const { return m_view; }
    [[nodiscard]] QWebEnginePage *page() const { return m_page; }

    void openUrl(const QUrl &url, ResultCallback callback);
    void captureSnapshot(ResultCallback callback);
    void click(const QString &selector, ResultCallback callback);
    void enterData(const QString &selector, const QString &value, ResultCallback callback);
    void download(const QUrl &url, const QString &fileName, ResultCallback callback);

signals:
    void closeRequested();
    void automationRequested();
    void statusMessage(const QString &message);

private:
    struct PendingDownload {
        quint64 id = 0;
        QUrl url;
        QString fileName;
        ResultCallback callback;
    };

    void navigateUserUrl();
    void evaluate(const QString &script, ResultCallback callback);
    void onDownloadRequested(QWebEngineDownloadRequest *download);
    std::optional<PendingDownload> takePendingDownload(QWebEngineDownloadRequest *download);
    bool configureDownload(QWebEngineDownloadRequest *download, const PendingDownload *pending);
    void onDownloadStateChanged(QWebEngineDownloadRequest *download);
    [[nodiscard]] static bool isWebUrl(const QUrl &url);
    [[nodiscard]] static QString safeFileName(const QString &fileName);

    BuiltinSettings *m_settings;
    QWebEngineProfile *m_profile = nullptr;
    QWebEnginePage *m_page = nullptr;
    QWebEngineView *m_view = nullptr;
    QLineEdit *m_urlEdit = nullptr;
    QList<PendingDownload> m_pendingDownloads;
    QHash<quint32, ResultCallback> m_activeDownloads;
    quint64 m_nextDownloadId = 1;
    bool m_destroyed = false;
};

} // namespace okapi
