#include "core/chatsession.h"
#include "ui/webchatview.h"

#include <QApplication>
#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTimer>
#include <QWebEnginePage>
#include <QtTest>

#include <memory>

using namespace okapi;

namespace {

QVariant evalJs(QWebEnginePage *page, const QString &expression) {
    QVariant result;
    QEventLoop loop;
    QTimer timer;
    timer.setSingleShot(true);
    QObject::connect(&timer, &QTimer::timeout, &loop, &QEventLoop::quit);
    timer.start(10000);
    bool returned = false;
    page->runJavaScript(expression, [&result, &loop, &returned](const QVariant &value) {
        result = value;
        returned = true;
        loop.quit();
    });
    loop.exec();
    return returned ? result : QVariant();
}

bool waitForLoad(WebChatView &view) {
    QSignalSpy spy(&view, &QWebEngineView::loadFinished);
    if (spy.isEmpty() && !spy.wait(10000))
        return false;
    return !spy.isEmpty() && spy.first().at(0).toBool();
}

} // namespace

class TestWebChatView : public QObject {
    Q_OBJECT

private slots:
    void init();
    void cleanup();
    void workingTracksActivityAndAggregatesChronologically();
    void workingMergesRoundsUntilAssistantAnswer();
    void workingFormatsDurationsAndLegacyOrder();
    void removingMessageTailAlsoRemovesWorking();
    void streamingUpdatePreservesUnchangedHistoryDom();
    void sessionBridgePassesWorkingDuration();
    void customTranslationsApplyToWebUi();

private:
    QString evalString(const QString &expression) {
        return evalJs(m_view->page(), expression).toString();
    }

    bool evalBool(const QString &expression) { return evalJs(m_view->page(), expression).toBool(); }

    QStringList evalStringList(const QString &expression) {
        const QJsonArray array =
            QJsonDocument::fromJson(
                evalString(QStringLiteral("JSON.stringify(%1)").arg(expression)).toUtf8())
                .array();
        QStringList result;
        for (const auto &value : array)
            result.append(value.toString());
        return result;
    }

    std::unique_ptr<WebChatView> m_view;
};

void TestWebChatView::init() {
    m_view = std::make_unique<WebChatView>();
    QVERIFY(waitForLoad(*m_view));
}

void TestWebChatView::cleanup() {
    m_view.reset();
}

void TestWebChatView::workingTracksActivityAndAggregatesChronologically() {
    evalString(QStringLiteral(
        "setMessage('a', 'assistant', '', true, ['phase'], true, [], ['thinking:0'], -1, {}, -1)"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-a-working > .working > summary').textContent")),
             QStringLiteral("Working: Thinking"));
    QCOMPARE(evalString(QStringLiteral(
                 "getComputedStyle(document.querySelector('#msg-a-working > .working > summary'))"
                 ".borderLeftWidth")),
             QStringLiteral("0px"));
    QCOMPARE(evalString(QStringLiteral(
                 "getComputedStyle(document.querySelector('#msg-a-working .working-children'))"
                 ".borderLeftWidth")),
             QStringLiteral("0px"));

    evalString(QStringLiteral(
        "setMessage('a', 'assistant', '', false, ['phase'], false, "
        "[{id: 't', name: 'server__echo', arguments: {}, status: 'running', result: ''}], "
        "['thinking:0', 'tool:0'], -1, {}, -1)"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-a-working .working-label').textContent")),
             QStringLiteral("Working: server: echo"));
    QCOMPARE(evalString(QStringLiteral("document.querySelectorAll('#log > .working-row').length"))
                 .toInt(),
             1);
    QCOMPARE(evalStringList(QStringLiteral(
                 "Array.from(document.querySelectorAll('#msg-a-working .working-children > "
                 ".element-row')).map((el) => el.firstChild.dataset.token)")),
             (QStringList{QStringLiteral("thinking:0"), QStringLiteral("tool:0")}));

    evalString(QStringLiteral(
        "setMessage('a', 'assistant', 'Answer', false, ['phase'], false, "
        "[{id: 't', name: 'server__echo', arguments: {}, status: 'done', result: 'ok'}], "
        "['thinking:0', 'tool:0', 'text'], -1, {}, 2000)"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-a-working .working-label').textContent")),
             QStringLiteral("Worked for 2 seconds"));
    QCOMPARE(evalString(QStringLiteral("document.getElementById('msg-a-working').nextSibling.id")),
             QStringLiteral("msg-a"));
    evalString(QStringLiteral("document.querySelector('#msg-a-working .working').open = true; "
                              "document.getElementById('msg-a-tool:0').firstChild.open = true"));

    evalString(QStringLiteral(
        "setMessage('a', 'assistant', 'Answer', true, ['phase', 'next'], true, "
        "[{id: 't', name: 'server__echo', arguments: {}, status: 'done', result: 'ok'}], "
        "['thinking:0', 'tool:0', 'thinking:1', 'text'], -1, {}, -1)"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-a-working .working-label').textContent")),
             QStringLiteral("Working: Thinking"));
    QCOMPARE(evalString(QStringLiteral("document.querySelectorAll('#log > .working-row').length"))
                 .toInt(),
             1);
    QCOMPARE(evalStringList(QStringLiteral(
                 "Array.from(document.querySelectorAll('#msg-a-working .working-children > "
                 ".element-row')).map((el) => el.firstChild.dataset.token)")),
             (QStringList{QStringLiteral("thinking:0"), QStringLiteral("tool:0"),
                          QStringLiteral("thinking:1")}));
    QCOMPARE(evalBool(QStringLiteral("document.querySelector('#msg-a-working .working').open")),
             true);
    QCOMPARE(evalBool(QStringLiteral("document.getElementById('msg-a-tool:0').firstChild.open")),
             true);

    evalString(QStringLiteral(
        "setMessage('a', 'assistant', 'Answer', false, ['phase', 'next'], false, "
        "[{id: 't', name: 'server__echo', arguments: {}, status: 'done', result: 'ok'}], "
        "['thinking:0', 'tool:0', 'thinking:1', 'text'], -1, {}, 65000)"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-a-working .working-label').textContent")),
             QStringLiteral("Worked for 1 minute 5 seconds"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-a-working > .working > summary .spinner')"
                 ".style.display")),
             QStringLiteral("none"));
}

void TestWebChatView::workingMergesRoundsUntilAssistantAnswer() {
    evalString(QStringLiteral(
        "setMessage('round1', 'assistant', '', false, ['first'], false, "
        "[{id: 't', name: 'server__echo', arguments: {}, status: 'done', result: 'ok'}], "
        "['thinking:0', 'tool:0'], -1, {}, 2000)"));
    evalString(
        QStringLiteral("setMessage('result', 'tool', 'ok', false, [], false, [], [], -1, {}, -1)"));
    evalString(QStringLiteral(
        "setMessage('round2', 'assistant', '', true, ['second'], true, [], ['thinking:0'], "
        "-1, {}, -1)"));
    QCOMPARE(evalString(QStringLiteral("document.querySelectorAll('#log > .working-row').length"))
                 .toInt(),
             1);
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-round1-working .working-label').textContent")),
             QStringLiteral("Working: Thinking"));
    evalString(
        QStringLiteral("setMessage('round2', 'assistant', 'Final', false, ['second'], false, [], "
                       "['thinking:0', 'text'], -1, {}, 3000)"));

    QCOMPARE(evalString(QStringLiteral("document.querySelectorAll('#log > .working-row').length"))
                 .toInt(),
             1);
    QCOMPARE(evalString(QStringLiteral(
                 "document.getElementById('msg-round1-working').dataset.messageIds")),
             QStringLiteral("round1,round2"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-round1-working .working-label').textContent")),
             QStringLiteral("Worked for 5 seconds"));
    QCOMPARE(
        evalString(QStringLiteral("document.getElementById('msg-round1-working').nextSibling.id")),
        QStringLiteral("msg-round2"));
    QCOMPARE(
        evalStringList(QStringLiteral(
            "Array.from(document.querySelectorAll('#msg-round1-working .working-children > "
            ".element-row')).map((el) => el.id)")),
        (QStringList{QStringLiteral("msg-round1-thinking:0"), QStringLiteral("msg-round1-tool:0"),
                     QStringLiteral("msg-round2-thinking:0")}));

    evalString(QStringLiteral(
        "setMessage('round3', 'assistant', '', true, ['third'], true, [], ['thinking:0'], "
        "-1, {}, -1)"));
    QCOMPARE(evalString(QStringLiteral("document.querySelectorAll('#log > .working-row').length"))
                 .toInt(),
             2);
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-round3-working .working-label').textContent")),
             QStringLiteral("Working: Thinking"));

    evalString(
        QStringLiteral("setMessage('round3', 'assistant', 'Next', false, ['third'], false, [], "
                       "['thinking:0', 'text'], -1, {}, 4000)"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-round3-working .working-label').textContent")),
             QStringLiteral("Worked for 4 seconds"));
    QCOMPARE(
        evalString(QStringLiteral(
                       "document.querySelectorAll('#log > .working-row + .working-row').length"))
            .toInt(),
        0);
}

void TestWebChatView::workingFormatsDurationsAndLegacyOrder() {
    QCOMPARE(evalString(QStringLiteral("formatWorkingDuration(0)")), QStringLiteral("0 seconds"));
    QCOMPARE(evalString(QStringLiteral("formatWorkingDuration(1000)")), QStringLiteral("1 second"));
    QCOMPARE(evalString(QStringLiteral("formatWorkingDuration(60000)")),
             QStringLiteral("1 minute"));
    QCOMPARE(evalString(QStringLiteral("formatWorkingDuration(65000)")),
             QStringLiteral("1 minute 5 seconds"));
    QCOMPARE(evalString(QStringLiteral("formatWorkingDuration(120000)")),
             QStringLiteral("2 minutes"));

    evalString(QStringLiteral(
        "setMessage('legacy', 'assistant', 'Answer', false, ['old'], false, "
        "[{id: 't', name: 'server__echo', arguments: {}, status: 'done', result: 'ok'}], "
        "[], -1, {}, -1)"));
    QCOMPARE(evalStringList(QStringLiteral(
                 "Array.from(document.querySelectorAll('#msg-legacy-working .working-children > "
                 ".element-row')).map((el) => el.firstChild.dataset.token)")),
             (QStringList{QStringLiteral("thinking:0"), QStringLiteral("tool:0")}));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-legacy-working .working-label').textContent")),
             QStringLiteral("Worked for 0 seconds"));
}

void TestWebChatView::removingMessageTailAlsoRemovesWorking() {
    evalString(QStringLiteral(
        "setMessage('u', 'user', 'Question', false, [], false, [], [], -1, {}, -1)"));
    evalString(QStringLiteral("setMessage('a', 'assistant', 'Answer', false, ['phase'], false, [], "
                              "['thinking:0', 'text'], -1, {}, 1000)"));
    evalString(QStringLiteral(
        "setMessage('later', 'user', 'Later', false, [], false, [], [], -1, {}, -1)"));
    evalString(QStringLiteral("removeMessagesFrom('a')"));

    QCOMPARE(evalBool(QStringLiteral("Boolean(document.getElementById('msg-u'))")), true);
    QCOMPARE(evalBool(QStringLiteral("Boolean(document.getElementById('msg-a'))")), false);
    QCOMPARE(evalBool(QStringLiteral("Boolean(document.getElementById('msg-a-working'))")), false);
    QCOMPARE(evalBool(QStringLiteral("Boolean(document.getElementById('msg-later'))")), false);
}

void TestWebChatView::streamingUpdatePreservesUnchangedHistoryDom() {
    evalString(QStringLiteral(
        "setMessage('old', 'assistant', 'Old answer', false, ['old thinking'], false, "
        "[{id: 'old-call', name: 'server__echo', arguments: {value: 1}, status: 'done', "
        "result: 'old result'}], ['thinking:0', 'tool:0', 'text'], -1, {}, 1000)"));
    evalString(QStringLiteral(
        "window.historyNodes = ["
        "document.getElementById('msg-old-thinking:0').querySelector('.reasoning-body').firstChild,"
        "document.getElementById('msg-old-tool:0').querySelector('.tc-params').firstChild,"
        "document.getElementById('msg-old-tool:0').querySelector('.tc-result').firstChild,"
        "document.querySelector('#msg-old-working .working-label').firstChild];"));

    evalString(QStringLiteral(
        "setMessage('new', 'assistant', 'New answer', true, [], false, [], [], -1, {}, -1)"));

    QCOMPARE(evalString(QStringLiteral(
                 "JSON.stringify(["
                 "window.historyNodes[0] === "
                 "document.getElementById('msg-old-thinking:0').querySelector('.reasoning-body')"
                 ".firstChild,"
                 "window.historyNodes[1] === "
                 "document.getElementById('msg-old-tool:0').querySelector('.tc-params').firstChild,"
                 "window.historyNodes[2] === "
                 "document.getElementById('msg-old-tool:0').querySelector('.tc-result').firstChild,"
                 "window.historyNodes[3] === "
                 "document.querySelector('#msg-old-working .working-label').firstChild])")),
             QStringLiteral("[true,true,true,true]"));

    evalString(QStringLiteral(
        "setMessage('old', 'assistant', 'Old answer', false, ['old thinking'], false, "
        "[{id: 'old-call', name: 'server__echo', arguments: {value: 1}, status: 'done', "
        "result: 'updated result'}], ['thinking:0', 'tool:0', 'text'], -1, {}, 1000)"));
    QCOMPARE(
        evalBool(QStringLiteral(
            "window.historyNodes[2] === "
            "document.getElementById('msg-old-tool:0').querySelector('.tc-result').firstChild")),
        false);
    QCOMPARE(
        evalString(QStringLiteral(
            "document.getElementById('msg-old-tool:0').querySelector('.tc-result').textContent")),
        QStringLiteral("updated result\n"));
}

void TestWebChatView::sessionBridgePassesWorkingDuration() {
    ChatSession session(QStringLiteral("chat"), QStringLiteral("backend"));
    Message message;
    message.role = Role::Assistant;
    message.content = QStringLiteral("Answer");
    message.reasoningSegments = {QStringLiteral("phase")};
    message.elementOrder = {QStringLiteral("thinking:0"), QStringLiteral("text")};
    message.workingDurationMs = 4200;
    session.appendMessage(message);
    m_view->setSession(&session);

    const QString labelExpression =
        QStringLiteral("document.querySelector('#msg-%1-working .working-label')?.textContent")
            .arg(message.id.toString(QUuid::WithoutBraces));
    QTRY_VERIFY_WITH_TIMEOUT(evalString(labelExpression) == QStringLiteral("Worked for 4 seconds"),
                             10000);
}

void TestWebChatView::customTranslationsApplyToWebUi() {
    evalString(
        QStringLiteral("setTranslations({thinking: 'Denken', working: 'Aktiv: %1', "
                       "workedFor: 'Arbeitsdauer: %1', second: 'Sekunde', seconds: 'Sekunden', "
                       "minute: 'Minute', minutes: 'Minuten', moveToBottom: 'Zum Ende springen', "
                       "copyCode: 'Code kopieren'}, 'de')"));
    QCOMPARE(evalString(QStringLiteral("document.documentElement.lang")), QStringLiteral("de"));
    QCOMPARE(evalString(QStringLiteral("document.getElementById('jump-btn').title")),
             QStringLiteral("Zum Ende springen"));

    evalString(QStringLiteral("setMessage('localized', 'assistant', '', true, ['phase'], true, [], "
                              "['thinking:0'], -1, {}, -1)"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-localized-working .working-label').textContent")),
             QStringLiteral("Aktiv: Denken"));

    evalString(QStringLiteral(
        "setMessage('localized', 'assistant', '```js\\nlet x = 1;\\n```', false, ['phase'], "
        "false, [], ['thinking:0', 'text'], -1, {}, 2000)"));
    QCOMPARE(evalString(QStringLiteral(
                 "document.querySelector('#msg-localized-working .working-label').textContent")),
             QStringLiteral("Arbeitsdauer: 2 Sekunden"));
    QCOMPARE(
        evalString(QStringLiteral("document.querySelector('#msg-localized .code-copy-btn').title")),
        QStringLiteral("Code kopieren"));
    QCOMPARE(
        evalString(QStringLiteral(
            "(() => { const button = document.querySelector('#msg-localized .code-copy-btn'); "
            "flashCopied(button); flashCopied(button); return button.dataset.copyLabel; })()")),
        QStringLiteral("Code kopieren"));
}

int main(int argc, char *argv[]) {
    if (qEnvironmentVariableIsEmpty("DISPLAY"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QTWEBENGINE_CHROMIUM_FLAGS", "--no-sandbox --disable-gpu --disable-dev-shm-usage");
    QApplication app(argc, argv);
    TestWebChatView test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_webchatview.moc"
