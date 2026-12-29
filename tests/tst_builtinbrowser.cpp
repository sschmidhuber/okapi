#include "core/builtinsettings.h"
#include "core/builtintoolcatalog.h"
#include "core/chatsession.h"
#include "core/mathtool.h"
#include "core/searchtool.h"
#include "ui/browserview.h"
#include "ui/builtinmanager.h"

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QSet>
#include <QSignalSpy>
#include <QStackedWidget>
#include <QTemporaryDir>
#include <QTimeZone>
#include <QTimer>
#include <QVBoxLayout>
#include <QWebEnginePage>
#include <QWebEngineProfile>
#include <QWebEngineView>
#include <QtTest>

#include <memory>
#include <utility>

using namespace okapi;

namespace {

constexpr auto kFixtureServer = R"PY(
import sys
from http.server import BaseHTTPRequestHandler, HTTPServer

PAGE = b'''<!doctype html><html><head><meta charset="utf-8"><title>Browser fixture</title></head><body>
<h1>Browser fixture</h1><p>Visible fixture text</p>
<a id="link" href="/target">Open target</a>
<div id="editable" contenteditable="true" role="textbox" aria-label="User name"></div>
<div id="submitButton" role="button">Submit</div>
<div id="result"></div>
</body></html>'''
FORM = b'''<!doctype html><html><head><meta charset="utf-8"><title>Form fixture</title></head><body>
<label for="nameInput">User name</label><input id="nameInput" name="username">
<button id="submitButton" onclick="document.querySelector('#result').textContent='Clicked'">Submit</button>
<div id="result"></div>
</body></html>'''
TARGET = b'''<!doctype html><html><head><title>Target fixture</title></head><body>
<p>Target page reached</p></body></html>'''

class Handler(BaseHTTPRequestHandler):
    def do_GET(self):
        path = self.path.split('?', 1)[0]
        if path in ('/', '/index.html'):
            status, body, content_type = 200, PAGE, 'text/html; charset=utf-8'
        elif path == '/form':
            status, body, content_type = 200, FORM, 'text/html; charset=utf-8'
        elif path == '/target':
            status, body, content_type = 200, TARGET, 'text/html; charset=utf-8'
        elif path == '/file.txt':
            status, body, content_type = 200, b'download payload', 'text/plain'
        else:
            status, body, content_type = 404, b'not found', 'text/plain'
        self.send_response(status)
        self.send_header('Content-Type', content_type)
        self.send_header('Content-Length', str(len(body)))
        if path == '/file.txt':
            self.send_header('Content-Disposition', 'attachment; filename="fixture.txt"')
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass

server = HTTPServer(('127.0.0.1', 0), Handler)
with open(sys.argv[1], 'w') as port_file:
    port_file.write(str(server.server_address[1]))
server.serve_forever()
)PY";

QStringList *&capturedBrowserMessages() {
    static QStringList *messages = nullptr;
    return messages;
}

QtMessageHandler &previousBrowserMessageHandler() {
    static QtMessageHandler handler = nullptr;
    return handler;
}

void captureBrowserMessage(QtMsgType type, const QMessageLogContext &context,
                           const QString &message) {
    if (capturedBrowserMessages())
        capturedBrowserMessages()->append(message);
    if (previousBrowserMessageHandler())
        previousBrowserMessageHandler()(type, context, message);
}

class BrowserMessageCapture {
public:
    explicit BrowserMessageCapture(QStringList &messages) {
        capturedBrowserMessages() = &messages;
        previousBrowserMessageHandler() = qInstallMessageHandler(captureBrowserMessage);
    }
    ~BrowserMessageCapture() {
        qInstallMessageHandler(previousBrowserMessageHandler());
        capturedBrowserMessages() = nullptr;
        previousBrowserMessageHandler() = nullptr;
    }
};

class EnvVarRestore {
public:
    explicit EnvVarRestore(const char *name)
        : m_name(name), m_value(qgetenv(name)), m_wasSet(qEnvironmentVariableIsSet(name)) {}
    ~EnvVarRestore() {
        if (m_wasSet)
            qputenv(m_name, m_value);
        else
            qunsetenv(m_name);
    }

private:
    const char *m_name;
    QByteArray m_value;
    bool m_wasSet;
};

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

} // namespace

class TestBuiltinBrowser : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void profileIsOffTheRecordAndRejectsNonWebUrls();
    void headlessBrowserSuppressesPageConsoleMessages();
    void openReturnsMarkdownSnapshot();
    void snapshotClickAndEnterDataUsePageDom();
    void clickAndEnterDataOperateOnPage();
    void nativeFormControlsOperateOnPage();
    void downloadUsesConfiguredDirectory();
    void downloadRejectsDirectoryWithoutWritePermission();
    void headlessToolsOnlyShowOnRequest();
    void multipleTabsCanBeManagedIndependently();
    void managerControlsSchemasAndErrors();
    void managerHeadlessModeOmitsBrowserPanel();
    void managerDelegatesTimeTool();
    void managerDelegatesFileTools();
    void managerAppendsBrowserResults();
    void managerKeepsChatBrowsersIndependent();

private:
    template <typename Operation>
    static BrowserResult awaitResult(Operation &&operation) {
        struct State {
            BrowserResult result{
                .success = false,
                .text = {},
                .error = QStringLiteral("Test timed out"),
            };
            bool done = false;
        };
        auto state = std::make_shared<State>();
        auto loop = std::make_shared<QEventLoop>();
        auto timer = std::make_shared<QTimer>();
        timer->setSingleShot(true);
        QObject::connect(timer.get(), &QTimer::timeout, loop.get(), &QEventLoop::quit);
        timer->start(20000);
        std::forward<Operation>(operation)([state, loop](const BrowserResult &value) {
            state->result = value;
            state->done = true;
            loop->quit();
        });
        if (!state->done)
            loop->exec();
        timer->stop();
        return state->result;
    }

    static QVariant evalJs(QWebEnginePage *page, const QString &script, int timeoutMs = 10000) {
        struct State {
            QVariant result;
            bool done = false;
        };
        auto state = std::make_shared<State>();
        auto loop = std::make_shared<QEventLoop>();
        auto timer = std::make_shared<QTimer>();
        timer->setSingleShot(true);
        QObject::connect(timer.get(), &QTimer::timeout, loop.get(), &QEventLoop::quit);
        timer->start(timeoutMs);
        page->runJavaScript(script, [state, loop](const QVariant &value) {
            state->result = value;
            state->done = true;
            loop->quit();
        });
        if (!state->done)
            loop->exec();
        timer->stop();
        return state->result;
    }

    [[nodiscard]] QUrl url(const QString &path) const { return {m_baseUrl + path}; }
    [[nodiscard]] bool probePage(const QString &path, const QString &title);
    [[nodiscard]] bool httpRenderingAvailable();
    [[nodiscard]] bool nativeFormRenderingAvailable();

    QProcess m_serverProcess;
    QTemporaryDir m_serverDir;
    QString m_baseUrl;
    bool m_httpProbeDone = false;
    bool m_httpRenderingAvailable = false;
    bool m_nativeFormProbeDone = false;
    bool m_nativeFormRenderingAvailable = false;
};

void TestBuiltinBrowser::initTestCase() {
    QVERIFY(m_serverDir.isValid());
    QProcess python;
    python.start(QStringLiteral("python3"), {QStringLiteral("--version")});
    if (!python.waitForFinished(5000) || python.exitCode() != 0)
        QSKIP("python3 is required for the built-in browser tests");

    const QString scriptPath = m_serverDir.filePath(QStringLiteral("server.py"));
    QFile script(scriptPath);
    QVERIFY(script.open(QIODevice::WriteOnly));
    script.write(kFixtureServer);
    script.close();
    const QString portPath = m_serverDir.filePath(QStringLiteral("port"));
    m_serverProcess.start(QStringLiteral("python3"), {scriptPath, portPath});
    QTRY_VERIFY_WITH_TIMEOUT(([portPath]() {
                                 QFile file(portPath);
                                 return file.exists() && file.open(QIODevice::ReadOnly) &&
                                        file.size() > 0;
                             })(),
                             10000);
    QFile portFile(portPath);
    QVERIFY(portFile.open(QIODevice::ReadOnly));
    bool ok = false;
    const quint16 port = QString::fromUtf8(portFile.readAll()).trimmed().toUShort(&ok);
    QVERIFY(ok);
    m_baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(port);

    QNetworkAccessManager network;
    QNetworkReply *reply = network.get(QNetworkRequest(url(QStringLiteral("/"))));
    QTRY_VERIFY_WITH_TIMEOUT(reply->isFinished(), 5000);
    QCOMPARE(reply->error(), QNetworkReply::NoError);
    QVERIFY(reply->readAll().contains("Browser fixture"));
    reply->deleteLater();
}

bool TestBuiltinBrowser::probePage(const QString &path, const QString &title) {
    QWidget host;
    auto *layout = new QVBoxLayout(&host);
    auto *view = new QWebEngineView(&host);
    layout->addWidget(view);
    host.show();
    QTest::qWait(100);
    view->setUrl(url(path));
    QElapsedTimer elapsed;
    elapsed.start();
    while (elapsed.elapsed() < 10000) {
        if (evalJs(view->page(), QStringLiteral("document.title"), 1000).toString() == title)
            return true;
        QTest::qWait(100);
    }
    return false;
}

bool TestBuiltinBrowser::httpRenderingAvailable() {
    if (!m_httpProbeDone) {
        m_httpProbeDone = true;
        m_httpRenderingAvailable =
            probePage(QStringLiteral("/"), QStringLiteral("Browser fixture"));
    }
    return m_httpRenderingAvailable;
}

bool TestBuiltinBrowser::nativeFormRenderingAvailable() {
    if (!m_nativeFormProbeDone) {
        m_nativeFormProbeDone = true;
        m_nativeFormRenderingAvailable =
            probePage(QStringLiteral("/form"), QStringLiteral("Form fixture"));
    }
    return m_nativeFormRenderingAvailable;
}

void TestBuiltinBrowser::cleanupTestCase() {
    m_serverProcess.terminate();
    if (!m_serverProcess.waitForFinished(2000)) {
        m_serverProcess.kill();
        m_serverProcess.waitForFinished();
    }
}

void TestBuiltinBrowser::profileIsOffTheRecordAndRejectsNonWebUrls() {
    BuiltinSettings settings;
    BrowserView view(&settings);
    QVERIFY(view.page()->profile()->isOffTheRecord());
    const BrowserResult result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.openUrl(QUrl(QStringLiteral("file:///tmp/fixture.html")), std::move(callback));
    });
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("HTTP(S)")));
}

void TestBuiltinBrowser::headlessBrowserSuppressesPageConsoleMessages() {
    EnvVarRestore debugBrowser("OKAPI_DEBUG_BROWSER");
    qunsetenv("OKAPI_DEBUG_BROWSER");
    QStringList messages;
    BrowserMessageCapture capture(messages);
    {
        BuiltinSettings settings;
        BrowserView view(&settings, nullptr, true);
        evalJs(view.page(), QStringLiteral("console.warn('okapi-headless-console')"));
        QTest::qWait(100);
    }
    QVERIFY(!messages.join(QLatin1Char('\n')).contains(QStringLiteral("okapi-headless-console")));

    qputenv("OKAPI_DEBUG_BROWSER", "1");
    {
        BuiltinSettings settings;
        BrowserView view(&settings, nullptr, true);
        evalJs(view.page(), QStringLiteral("console.warn('okapi-headless-debug')"));
        QTRY_VERIFY(
            messages.join(QLatin1Char('\n')).contains(QStringLiteral("okapi-headless-debug")));
    }

    {
        BuiltinSettings settings;
        BrowserView view(&settings);
        evalJs(view.page(), QStringLiteral("console.warn('okapi-gui-console')"));
        QTRY_VERIFY(messages.join(QLatin1Char('\n')).contains(QStringLiteral("okapi-gui-console")));
    }
}

void TestBuiltinBrowser::openReturnsMarkdownSnapshot() {
    if (!httpRenderingAvailable())
        QSKIP("Plain Qt WebEngine cannot render loopback HTTP in this environment");
    BuiltinSettings settings;
    BrowserView view(&settings);
    const BrowserResult result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.openUrl(url(QStringLiteral("/")), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QVERIFY(result.text.contains(QStringLiteral("# Browser fixture")));
    QVERIFY(result.text.contains(QStringLiteral("## Page text")));
    QVERIFY(result.text.contains(QStringLiteral("Visible fixture text")));
    QVERIFY(result.text.contains(QStringLiteral("## Links")));
    QVERIFY(result.text.contains(QStringLiteral("#link")));
    QVERIFY(result.text.contains(QStringLiteral("Submit")));
    QVERIFY(result.text.size() <= 40000);
}

void TestBuiltinBrowser::snapshotClickAndEnterDataUsePageDom() {
    BuiltinSettings settings;
    BrowserView view(&settings);
    view.show();
    QTest::qWait(100);
    view.webView()->setUrl(QUrl(QStringLiteral("qrc:/resources/web/browser_fixture.html")));
    QTest::qWait(500);
    QCOMPARE(evalJs(view.page(), QStringLiteral("document.title")).toString(),
             QStringLiteral("Browser fixture"));

    BrowserResult result = awaitResult(
        [&](BrowserView::ResultCallback callback) { view.captureSnapshot(std::move(callback)); });
    QVERIFY2(result.success, qPrintable(result.error));
    QVERIFY(result.text.contains(QStringLiteral("# Browser fixture")));
    QVERIFY2(result.text.contains(QStringLiteral("Visible fixture text")), qPrintable(result.text));
    QVERIFY2(result.text.contains(QStringLiteral("#link")), qPrintable(result.text));
    QVERIFY2(result.text.contains(QStringLiteral("Submit")), qPrintable(result.text));
    QVERIFY2(result.text.contains(QStringLiteral("## Form controls")), qPrintable(result.text));
    QVERIFY2(result.text.contains(QStringLiteral("#hiddenInput")), qPrintable(result.text));

    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.enterData(QStringLiteral("#hiddenInput"), QStringLiteral("secret"),
                       std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(evalJs(view.page(), QStringLiteral("document.querySelector('#hiddenInput').value"))
                 .toString(),
             QStringLiteral("secret"));

    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.enterData(QStringLiteral("#editable"), QStringLiteral("Ada"), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(evalJs(view.page(), QStringLiteral("document.querySelector('#editable').textContent"))
                 .toString(),
             QStringLiteral("Ada"));
    QCOMPARE(evalJs(view.page(),
                    QStringLiteral(
                        "document.querySelector('#submitButton').addEventListener('click', () => { "
                        "document.querySelector('#result').textContent = 'Clicked'; }); true"))
                 .toBool(),
             true);
    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.click(QStringLiteral("#submitButton"), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(evalJs(view.page(), QStringLiteral("document.querySelector('#result').textContent"))
                 .toString(),
             QStringLiteral("Clicked"));
}

void TestBuiltinBrowser::clickAndEnterDataOperateOnPage() {
    if (!httpRenderingAvailable())
        QSKIP("Plain Qt WebEngine cannot render loopback HTTP in this environment");
    BuiltinSettings settings;
    BrowserView view(&settings);
    BrowserResult result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.openUrl(url(QStringLiteral("/")), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));

    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.enterData(QStringLiteral("#editable"), QStringLiteral("Ada"), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(evalJs(view.page(), QStringLiteral("document.querySelector('#editable').textContent"))
                 .toString(),
             QStringLiteral("Ada"));
    QCOMPARE(evalJs(view.page(),
                    QStringLiteral(
                        "document.querySelector('#submitButton').addEventListener('click', () => { "
                        "document.querySelector('#result').textContent = 'Clicked'; }); true"))
                 .toBool(),
             true);

    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.click(QStringLiteral("#submitButton"), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(evalJs(view.page(), QStringLiteral("document.querySelector('#result').textContent"))
                 .toString(),
             QStringLiteral("Clicked"));

    QSignalSpy loadSpy(view.webView(), &QWebEngineView::loadFinished);
    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.click(QStringLiteral("#link"), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QTRY_VERIFY_WITH_TIMEOUT(loadSpy.count() > 0, 10000);
    QCOMPARE(view.page()->url().path(), QStringLiteral("/target"));
    result = awaitResult(
        [&](BrowserView::ResultCallback callback) { view.captureSnapshot(std::move(callback)); });
    QVERIFY2(result.success, qPrintable(result.error));
    QVERIFY(result.text.contains(QStringLiteral("Target page reached")));
}

void TestBuiltinBrowser::nativeFormControlsOperateOnPage() {
    if (!nativeFormRenderingAvailable())
        QSKIP("Plain Qt WebEngine cannot render native form controls in this environment");
    BuiltinSettings settings;
    BrowserView view(&settings);
    BrowserResult result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.openUrl(url(QStringLiteral("/form")), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QVERIFY(result.text.contains(QStringLiteral("## Form controls")));
    QVERIFY(result.text.contains(QStringLiteral("#nameInput")));

    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.enterData(QStringLiteral("#nameInput"), QStringLiteral("Ada"), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(evalJs(view.page(), QStringLiteral("document.querySelector('#nameInput').value"))
                 .toString(),
             QStringLiteral("Ada"));
    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.click(QStringLiteral("#submitButton"), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(evalJs(view.page(), QStringLiteral("document.querySelector('#result').textContent"))
                 .toString(),
             QStringLiteral("Clicked"));
}

void TestBuiltinBrowser::downloadUsesConfiguredDirectory() {
    if (!httpRenderingAvailable())
        QSKIP("Plain Qt WebEngine cannot render loopback HTTP in this environment");
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    BuiltinSettings settings;
    settings.setDownloadDirectory(dir.path());
    settings.setReadWriteDirectories({dir.path()});
    BrowserView view(&settings);
    QSignalSpy showSpy(&view, &BrowserView::showRequested);
    const BrowserResult result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.download(url(QStringLiteral("/file.txt")), QStringLiteral("../escaped.txt"),
                      std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QFile file(dir.filePath(QStringLiteral("escaped.txt")));
    QVERIFY(file.exists());
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("download payload"));
    QVERIFY(result.text.contains(file.fileName()));
    QCOMPARE(showSpy.count(), 0);
}

void TestBuiltinBrowser::downloadRejectsDirectoryWithoutWritePermission() {
    if (!httpRenderingAvailable())
        QSKIP("Plain Qt WebEngine cannot render loopback HTTP in this environment");
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    BuiltinSettings settings;
    settings.setReadDirectories({});
    settings.setReadWriteDirectories({});
    settings.setDownloadDirectory(dir.path());
    BrowserView view(&settings);
    const BrowserResult result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.download(url(QStringLiteral("/file.txt")), QStringLiteral("denied.txt"),
                      std::move(callback));
    });
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("Access denied")));
    QVERIFY(!QFileInfo::exists(dir.filePath(QStringLiteral("denied.txt"))));
}

void TestBuiltinBrowser::headlessToolsOnlyShowOnRequest() {
    if (!httpRenderingAvailable())
        QSKIP("Plain Qt WebEngine cannot render loopback HTTP in this environment");
    BuiltinSettings settings;
    BrowserView view(&settings);
    QSignalSpy showSpy(&view, &BrowserView::showRequested);
    BrowserResult result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.openUrl(url(QStringLiteral("/")), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(showSpy.count(), 0);

    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.enterData(QStringLiteral("#editable"), QStringLiteral("Ada"), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.click(QStringLiteral("#submitButton"), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    result =
        awaitResult([&](const BrowserView::ResultCallback &callback) { view.listTabs(callback); });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(showSpy.count(), 0);
    QVERIFY(view.isHidden());

    result = awaitResult([&](const BrowserView::ResultCallback &callback) {
        view.showBrowser(QString(), callback);
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QVERIFY(result.text.contains(view.currentTabId()));
    QCOMPARE(showSpy.count(), 1);
}

void TestBuiltinBrowser::multipleTabsCanBeManagedIndependently() {
    if (!httpRenderingAvailable())
        QSKIP("Plain Qt WebEngine cannot render loopback HTTP in this environment");
    BuiltinSettings settings;
    BrowserView view(&settings);
    QSignalSpy showSpy(&view, &BrowserView::showRequested);
    BrowserResult result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.openUrl(url(QStringLiteral("/")), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    const QString firstId = view.currentTabId();
    auto *firstPage = view.page();

    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.newTab(url(QStringLiteral("/target")), std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QVERIFY(result.text.contains(QStringLiteral("Target page reached")));
    const QString secondId = view.currentTabId();
    auto *secondPage = view.page();
    QVERIFY(firstId != secondId);
    QCOMPARE(view.tabCount(), 2);

    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.enterData(QStringLiteral("#editable"), QStringLiteral("Ada"), std::move(callback),
                       firstId);
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(evalJs(firstPage, QStringLiteral("document.querySelector('#editable').textContent"))
                 .toString(),
             QStringLiteral("Ada"));
    QCOMPARE(
        evalJs(secondPage, QStringLiteral("document.querySelector('#editable') === null")).toBool(),
        true);

    result =
        awaitResult([&](const BrowserView::ResultCallback &callback) { view.listTabs(callback); });
    QVERIFY2(result.success, qPrintable(result.error));
    const QJsonArray tabs = QJsonDocument::fromJson(result.text.toUtf8()).array();
    QCOMPARE(tabs.size(), 2);
    QCOMPARE(tabs.at(0).toObject().value(QStringLiteral("id")).toString(), firstId);
    QCOMPARE(tabs.at(1).toObject().value(QStringLiteral("id")).toString(), secondId);
    QCOMPARE(tabs.at(1).toObject().value(QStringLiteral("active")).toBool(), true);

    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.selectTab(firstId, std::move(callback));
    });
    QVERIFY2(result.success, qPrintable(result.error));
    QVERIFY(result.text.contains(QStringLiteral("Browser fixture")));
    QCOMPARE(view.currentTabId(), firstId);
    result = awaitResult(
        [&](const BrowserView::ResultCallback &callback) { view.closeTab(secondId, callback); });
    QVERIFY2(result.success, qPrintable(result.error));
    QCOMPARE(view.tabCount(), 1);
    QCOMPARE(view.currentTabId(), firstId);
    result = awaitResult([&](BrowserView::ResultCallback callback) {
        view.openUrl(url(QStringLiteral("/")), std::move(callback), secondId);
    });
    QVERIFY(!result.success);
    QCOMPARE(view.tabCount(), 1);
    QCOMPARE(showSpy.count(), 0);
}

void TestBuiltinBrowser::managerControlsSchemasAndErrors() {
    BuiltinSettings settings;
    BuiltinManager manager(&settings);
    ChatSession session;
    const int addOnTools = addOnToolCount(&settings);
    QCOMPARE(manager.availableTools().size(), 2 + addOnTools);

    ToolCall call;
    call.id = QStringLiteral("call-disabled");
    call.name = QStringLiteral("builtin__browser_open");
    call.arguments = QJsonObject{{QStringLiteral("url"), url(QStringLiteral("/")).toString()}};
    QVERIFY(manager.executeToolCall(&session, call));
    QCOMPARE(session.messages().size(), 1);
    QCOMPARE(session.messages().constLast().role, Role::Tool);
    QVERIFY(session.messages().constLast().content.contains(QStringLiteral("disabled")));

    settings.setAssistantEnabled(true);
    const QJsonArray tools = manager.availableTools();
    QCOMPARE(tools.size(), 11 + addOnTools);
    QSet<QString> names;
    for (const auto &value : tools) {
        const QString name = value.toObject()
                                 .value(QStringLiteral("function"))
                                 .toObject()
                                 .value(QStringLiteral("name"))
                                 .toString();
        names.insert(name);
        QVERIFY(value.toObject() == BuiltinToolCatalog::tool(name));
    }
    QVERIFY(names.contains(QStringLiteral("builtin__time")));
    QVERIFY(names.contains(QStringLiteral("builtin__follow_up")));
    QVERIFY(names.contains(QStringLiteral("builtin__browser_open")));
    QVERIFY(names.contains(QStringLiteral("builtin__browser_click")));
    QVERIFY(names.contains(QStringLiteral("builtin__browser_enter_data")));
    QVERIFY(names.contains(QStringLiteral("builtin__browser_download")));
    QVERIFY(names.contains(QStringLiteral("builtin__browser_new_tab")));
    QVERIFY(names.contains(QStringLiteral("builtin__browser_close_tab")));
    QVERIFY(names.contains(QStringLiteral("builtin__browser_select_tab")));
    QVERIFY(names.contains(QStringLiteral("builtin__browser_list_tabs")));
    QVERIFY(names.contains(QStringLiteral("builtin__browser_show")));

    call.id = QStringLiteral("call-invalid-url");
    call.arguments =
        QJsonObject{{QStringLiteral("url"), QStringLiteral("file:///tmp/fixture.html")}};
    QVERIFY(manager.executeToolCall(&session, call));
    QCOMPARE(session.messages().size(), 2);
    QVERIFY(session.messages().constLast().content.contains(QStringLiteral("HTTP(S)")));

    ToolCall unknown;
    unknown.id = QStringLiteral("call-unknown");
    unknown.name = QStringLiteral("builtin__browser_unknown");
    QVERIFY(manager.executeToolCall(&session, unknown));
    QCOMPARE(session.messages().size(), 3);
    QVERIFY(
        session.messages().constLast().content.contains(QStringLiteral("Unknown built-in tool")));

    ToolCall mcp;
    mcp.name = QStringLiteral("server__tool");
    QVERIFY(!manager.executeToolCall(&session, mcp));
    QCOMPARE(session.messages().size(), 3);

    settings.setOpenUrlsEnabled(false);
    QCOMPARE(manager.availableTools().size(), 10 + addOnTools);
    call.id = QStringLiteral("call-disabled-capability");
    QVERIFY(manager.executeToolCall(&session, call));
    QCOMPARE(session.messages().size(), 4);
    QVERIFY(session.messages().constLast().content.contains(QStringLiteral("disabled")));
    settings.setTabManagementEnabled(false);
    QCOMPARE(manager.availableTools().size(), 6 + addOnTools);
    settings.setShowBrowserEnabled(false);
    QCOMPARE(manager.availableTools().size(), 5 + addOnTools);
    settings.setReadFilesEnabled(true);
    QCOMPARE(manager.availableTools().size(), 6 + addOnTools);
    settings.setWriteFilesEnabled(true);
    QCOMPARE(manager.availableTools().size(), 7 + addOnTools);
    settings.setDeleteFilesEnabled(true);
    QCOMPARE(manager.availableTools().size(), 8 + addOnTools);
    settings.setOpenFilesEnabled(true);
    QCOMPARE(manager.availableTools().size(), 9 + addOnTools);
}

void TestBuiltinBrowser::managerHeadlessModeOmitsBrowserPanel() {
    BuiltinSettings settings;
    settings.setAssistantEnabled(true);
    BuiltinManager manager(&settings);
    manager.setHeadless(true);
    const int addOnTools = addOnToolCount(&settings);

    const QJsonArray tools = manager.availableTools();
    QCOMPARE(tools.size(), 9 + addOnTools);
    for (const auto &value : tools) {
        const QString name = value.toObject()
                                 .value(QStringLiteral("function"))
                                 .toObject()
                                 .value(QStringLiteral("name"))
                                 .toString();
        QVERIFY(name != QLatin1String("builtin__browser_show"));
        QVERIFY(name != QLatin1String("builtin__follow_up"));
    }

    ChatSession session;
    ToolCall show;
    show.id = QStringLiteral("call-show-headless");
    show.name = QStringLiteral("builtin__browser_show");
    QSignalSpy resultSpy(&manager, &BuiltinManager::toolResultReady);
    QSignalSpy showSpy(&manager, &BuiltinManager::showBrowserRequested);
    QVERIFY(manager.executeToolCall(&session, show));
    QCOMPARE(session.messages().size(), 1);
    QVERIFY(session.messages().constLast().content.contains(QStringLiteral("GUI mode")));
    QCOMPARE(resultSpy.count(), 1);
    QVERIFY(resultSpy.first().at(3).toBool());
    QCOMPARE(showSpy.count(), 0);

    ToolCall followUp;
    followUp.id = QStringLiteral("call-follow-up-headless");
    followUp.name = QStringLiteral("builtin__follow_up");
    followUp.arguments = QJsonObject{
        {QStringLiteral("options"),
         QJsonArray{QJsonObject{{QStringLiteral("text"), QStringLiteral("Continue")}}}},
    };
    QVERIFY(manager.executeToolCall(&session, followUp));
    QCOMPARE(session.messages().size(), 2);
    QVERIFY(session.messages().constLast().content.contains(QStringLiteral("GUI mode")));
    QCOMPARE(resultSpy.count(), 2);
    QVERIFY(resultSpy.last().at(3).toBool());
}

void TestBuiltinBrowser::managerDelegatesTimeTool() {
    BuiltinSettings settings;
    QVERIFY(!settings.assistantEnabled());
    BuiltinManager manager(&settings);
    manager.setHeadless(true);
    ChatSession session;
    ToolCall call;
    call.id = QStringLiteral("call-manager-time");
    call.name = QStringLiteral("builtin__time");
    QSignalSpy resultSpy(&manager, &BuiltinManager::toolResultReady);

    QVERIFY(manager.executeToolCall(&session, call));
    QCOMPARE(session.messages().size(), 1);
    const QJsonObject result =
        QJsonDocument::fromJson(session.messages().constLast().content.toUtf8()).object();
    QVERIFY(QDateTime::fromString(result.value(QStringLiteral("localTime")).toString(),
                                  Qt::ISODateWithMs)
                .isValid());
    QCOMPARE(result.value(QStringLiteral("timezone")).toString(),
             QString::fromUtf8(QTimeZone::systemTimeZoneId()));
    QCOMPARE(resultSpy.count(), 1);
    QCOMPARE(resultSpy.first().at(3).toBool(), false);
    QCOMPARE(manager.browserStack()->count(), 0);
}

void TestBuiltinBrowser::managerDelegatesFileTools() {
    QTemporaryDir dir;
    QTemporaryDir trash;
    QVERIFY(dir.isValid());
    QVERIFY(trash.isValid());
    EnvVarRestore dataHome("XDG_DATA_HOME");
    qputenv("XDG_DATA_HOME", trash.path().toUtf8());
    BuiltinSettings settings;
    settings.setReadDirectories({dir.path()});
    settings.setReadWriteDirectories({dir.path()});
    settings.setReadFilesEnabled(true);
    settings.setWriteFilesEnabled(true);
    settings.setDeleteFilesEnabled(true);
    BuiltinManager manager(&settings);
    manager.setHeadless(true);
    const int addOnTools = addOnToolCount(&settings);
    QCOMPARE(manager.availableTools().size(), 4 + addOnTools);

    ChatSession session;
    const QString path = dir.filePath(QStringLiteral("manager.txt"));
    ToolCall write;
    write.id = QStringLiteral("call-manager-write");
    write.name = QStringLiteral("builtin__write_file");
    write.arguments = QJsonObject{{QStringLiteral("path"), path},
                                  {QStringLiteral("content"), QStringLiteral("manager text")},
                                  {QStringLiteral("mode"), QStringLiteral("create")}};
    QSignalSpy resultSpy(&manager, &BuiltinManager::toolResultReady);
    QVERIFY(manager.executeToolCall(&session, write));
    QCOMPARE(session.messages().size(), 1);
    QVERIFY(session.messages().constLast().content.contains(QStringLiteral("create succeeded")));

    ToolCall read;
    read.id = QStringLiteral("call-manager-read");
    read.name = QStringLiteral("builtin__read_file");
    read.arguments = QJsonObject{{QStringLiteral("path"), path}};
    QVERIFY(manager.executeToolCall(&session, read));
    QCOMPARE(session.messages().size(), 2);
    const QJsonObject result =
        QJsonDocument::fromJson(session.messages().constLast().content.toUtf8()).object();
    QCOMPARE(result.value(QStringLiteral("text")).toString(), QStringLiteral("manager text"));

    ToolCall remove;
    remove.id = QStringLiteral("call-manager-delete");
    remove.name = QStringLiteral("builtin__delete_file");
    remove.arguments = QJsonObject{{QStringLiteral("path"), path}};
    QVERIFY(manager.executeToolCall(&session, remove));
    QCOMPARE(session.messages().size(), 3);
    const QJsonObject deleteResult =
        QJsonDocument::fromJson(session.messages().constLast().content.toUtf8()).object();
    const QString trashPath = deleteResult.value(QStringLiteral("trashPath")).toString();
    QVERIFY(trashPath.startsWith(trash.path() + QDir::separator()));
    QVERIFY(QFileInfo::exists(trashPath));
    QVERIFY(!QFileInfo::exists(path));
    QCOMPARE(resultSpy.count(), 3);
    QCOMPARE(manager.browserStack()->count(), 0);
}

void TestBuiltinBrowser::managerAppendsBrowserResults() {
    if (!httpRenderingAvailable())
        QSKIP("Plain Qt WebEngine cannot render loopback HTTP in this environment");
    BuiltinSettings settings;
    settings.setAssistantEnabled(true);
    BuiltinManager manager(&settings);
    ChatSession session;
    ToolCall call;
    call.id = QStringLiteral("call-open");
    call.name = QStringLiteral("builtin__browser_open");
    call.arguments = QJsonObject{{QStringLiteral("url"), url(QStringLiteral("/")).toString()}};
    QSignalSpy resultSpy(&manager, &BuiltinManager::toolResultReady);
    QVERIFY(manager.executeToolCall(&session, call));
    ToolCall target = call;
    target.id = QStringLiteral("call-target");
    target.arguments =
        QJsonObject{{QStringLiteral("url"), url(QStringLiteral("/target")).toString()}};
    QVERIFY(manager.executeToolCall(&session, target));
    QTRY_VERIFY_WITH_TIMEOUT(resultSpy.count() == 2, 20000);
    QCOMPARE(session.messages().size(), 2);
    QCOMPARE(session.messages().at(0).role, Role::Tool);
    QCOMPARE(session.messages().at(0).toolCallId, call.id);
    QVERIFY(session.messages().at(0).content.contains(QStringLiteral("Browser fixture")));
    QCOMPARE(session.messages().at(1).toolCallId, target.id);
    QVERIFY(session.messages().at(1).content.contains(QStringLiteral("Target page reached")));
    QCOMPARE(resultSpy.first().at(0).toUuid(), session.id());
    QCOMPARE(resultSpy.first().at(3).toBool(), false);
    QCOMPARE(resultSpy.last().at(3).toBool(), false);
}

void TestBuiltinBrowser::managerKeepsChatBrowsersIndependent() {
    if (!httpRenderingAvailable())
        QSKIP("Plain Qt WebEngine cannot render loopback HTTP in this environment");
    BuiltinSettings settings;
    settings.setAssistantEnabled(true);
    BuiltinManager manager(&settings);
    ChatSession first;
    ChatSession second;
    QSignalSpy resultSpy(&manager, &BuiltinManager::toolResultReady);
    QSignalSpy showSpy(&manager, &BuiltinManager::showBrowserRequested);

    ToolCall openFirst;
    openFirst.id = QStringLiteral("call-first-open");
    openFirst.name = QStringLiteral("builtin__browser_open");
    openFirst.arguments = QJsonObject{{QStringLiteral("url"), url(QStringLiteral("/")).toString()}};
    ToolCall openSecond = openFirst;
    openSecond.id = QStringLiteral("call-second-open");
    openSecond.arguments =
        QJsonObject{{QStringLiteral("url"), url(QStringLiteral("/target")).toString()}};
    QVERIFY(manager.executeToolCall(&first, openFirst));
    QVERIFY(manager.executeToolCall(&second, openSecond));
    QTRY_VERIFY_WITH_TIMEOUT(resultSpy.count() == 2, 20000);

    auto *firstView = manager.browserView(&first);
    auto *secondView = manager.browserView(&second);
    QVERIFY(firstView);
    QVERIFY(secondView);
    QVERIFY(firstView != secondView);
    QVERIFY(firstView->profile());
    QVERIFY(secondView->profile());
    QVERIFY(firstView->profile() != secondView->profile());
    QVERIFY(firstView->page());
    QVERIFY(secondView->page());
    QCOMPARE(firstView->page()->url().path(), QStringLiteral("/"));
    QCOMPARE(secondView->page()->url().path(), QStringLiteral("/target"));
    QCOMPARE(first.messages().size(), 1);
    QCOMPARE(second.messages().size(), 1);
    QCOMPARE(showSpy.count(), 0);

    ToolCall list;
    list.id = QStringLiteral("call-first-list");
    list.name = QStringLiteral("builtin__browser_list_tabs");
    QVERIFY(manager.executeToolCall(&first, list));
    QTRY_VERIFY_WITH_TIMEOUT(resultSpy.count() == 3, 5000);
    QCOMPARE(first.messages().size(), 2);
    QCOMPARE(second.messages().size(), 1);
    QVERIFY(first.messages().constLast().content.contains(firstView->currentTabId()));

    ToolCall show;
    show.id = QStringLiteral("call-second-show");
    show.name = QStringLiteral("builtin__browser_show");
    QVERIFY(manager.executeToolCall(&second, show));
    QCOMPARE(resultSpy.count(), 4);
    QCOMPARE(showSpy.count(), 1);
    QCOMPARE(showSpy.first().at(0).toUuid(), second.id());
    QCOMPARE(second.messages().size(), 2);
    QCOMPARE(first.messages().size(), 2);
}

int main(int argc, char *argv[]) {
    if (qEnvironmentVariableIsEmpty("DISPLAY"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", "--no-sandbox --disable-gpu --disable-dev-shm-usage");
    QApplication app(argc, argv);
    TestBuiltinBrowser test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_builtinbrowser.moc"
