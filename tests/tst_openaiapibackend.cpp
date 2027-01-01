#include "backends/openaiapibackend.h"
#include "core/backendconfig.h"
#include "core/chatsession.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QtTest>

using namespace okapi;

namespace {

// Minimal fake OpenAI-compatible server: one POST endpoint that replies with
// a scripted Server-Sent Events stream, following the harness shape of
// tst_ollamabackend's FakeOllamaServer.
class FakeOpenAiServer : public QObject {
    Q_OBJECT

public:
    explicit FakeOpenAiServer(QObject *parent = nullptr) : QObject(parent) {
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            auto *socket = m_server.nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QTcpSocket::deleteLater);
            connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
                m_requests[socket].append(socket->readAll());
                respondIfComplete(socket);
            });
        });
    }

    [[nodiscard]] bool start() {
        return m_server.isListening() || m_server.listen(QHostAddress::LocalHost, 0);
    }

    [[nodiscard]] quint16 port() const { return m_server.serverPort(); }

    void setStreamEvents(const QStringList &events) { m_events = events; }

    // The JSON body of the most recently completed request.
    [[nodiscard]] QJsonObject lastRequest() const { return m_lastRequest; }

private:
    void respondIfComplete(QTcpSocket *socket) {
        const QByteArray &buffer = m_requests[socket];
        const int headerEnd = static_cast<int>(buffer.indexOf("\r\n\r\n"));
        if (headerEnd < 0)
            return;
        const int contentLength = [this, &buffer, headerEnd]() {
            const QString headers = QString::fromLatin1(buffer.left(headerEnd)).toLower();
            const int index = static_cast<int>(headers.indexOf(QLatin1String("content-length:")));
            if (index < 0)
                return -1;
            return headers.mid(index + 16).split(QLatin1String("\r\n")).first().toInt();
        }();
        if (contentLength < 0 || buffer.size() < headerEnd + 4 + contentLength)
            return;
        m_lastRequest = QJsonDocument::fromJson(buffer.mid(headerEnd + 4, contentLength)).object();

        // Consume the parsed request: QNetworkAccessManager can reuse the
        // connection (keep-alive), so the next request can arrive on the same
        // socket while these bytes are still buffered. Without consuming them
        // the server would re-parse the PREVIOUS request and report it as the
        // last one, flaking the assertions on the second request's payload.
        m_requests[socket].remove(0, headerEnd + 4 + contentLength);

        QByteArray body;
        for (const QString &event : m_events)
            body += "data: " + event.toUtf8() + "\n\n";
        body += "data: [DONE]\n\n";
        QByteArray response;
        response += "HTTP/1.1 200 OK\r\n";
        response += "Content-Type: text/event-stream\r\n";
        response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
        response += "\r\n";
        response += body;
        socket->write(response);
        socket->disconnectFromHost();
    }

    QTcpServer m_server;
    QHash<QTcpSocket *, QByteArray> m_requests;
    QStringList m_events;
    QJsonObject m_lastRequest;
};

BackendConfig apiConfig(quint16 port) {
    BackendConfig config;
    config.name = QStringLiteral("fake");
    config.kind = BackendKind::OpenAi;
    config.baseUrl = QStringLiteral("http://127.0.0.1:%1/v1").arg(port);
    config.apiKey = QStringLiteral("test");
    config.defaultModel = QStringLiteral("fake-model");
    config.enabled = true;
    return config;
}

QString chunkJson(const QJsonObject &delta, const QString &finishReason) {
    QJsonObject choice{{QStringLiteral("index"), 0},
                       {QStringLiteral("delta"), delta},
                       {QStringLiteral("finish_reason"),
                        finishReason.isEmpty() ? QJsonValue() : QJsonValue(finishReason)}};
    return QString::fromUtf8(
        QJsonDocument(QJsonObject{{QStringLiteral("choices"), QJsonArray{choice}}})
            .toJson(QJsonDocument::Compact));
}

} // namespace

class TestOpenAiApiBackend : public QObject {
    Q_OBJECT

private slots:
    void sendMessageStreamsText();
    void contentPartsArrayIsRendered();
    void thinkingPartsAreIgnored();
    void reasoningContentIsStreamed();
    void thinkingPartsAreStreamedAsReasoning();
    void reasoningIsNotSentBackInConversationHistory();
    void toolCallNameSurvivesArgumentDeltas();
    void toolImageIsSentAsUserContent();
    void systemFilesAndImagesUseCompatibleRequestMessages();

private:
    FakeOpenAiServer m_server;
};

void TestOpenAiApiBackend::sendMessageStreamsText() {
    QVERIFY(m_server.start());
    m_server.setStreamEvents(
        {chunkJson(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                               {QStringLiteral("content"), QString()}},
                   QString()),
         chunkJson(QJsonObject{{QStringLiteral("content"), QStringLiteral("Hi ")}}, QString()),
         chunkJson(QJsonObject{{QStringLiteral("content"), QStringLiteral("there.")}},
                   QStringLiteral("stop"))});

    OpenAiApiBackend backend(apiConfig(m_server.port()));
    ChatSession session;
    session.appendMessage(Role::User, QStringLiteral("hello"));
    QSignalSpy tokenSpy(&backend, &IBackend::tokenReceived);
    QSignalSpy finishedSpy(&backend, &IBackend::finished);
    backend.sendMessage(&session, QStringLiteral("fake-model"));

    QVERIFY(tokenSpy.wait(10000));
    QTRY_COMPARE_WITH_TIMEOUT(tokenSpy.count(), 2, 10000);
    const QString accumulated = tokenSpy.last().at(1).toString();
    QCOMPARE(accumulated, QStringLiteral("Hi there."));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 10000);
}

void TestOpenAiApiBackend::contentPartsArrayIsRendered() {
    // Regression: reasoning-capable servers (e.g. Z.ai's GLM models) stream
    // the first visible token as a content-parts array and switch to plain
    // strings afterwards. The first token must not be dropped.
    QVERIFY(m_server.start());
    const QJsonObject textPart{{QStringLiteral("type"), QStringLiteral("text")},
                               {QStringLiteral("text"), QStringLiteral("I'm")}};
    m_server.setStreamEvents(
        {chunkJson(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                               {QStringLiteral("content"), QString()}},
                   QString()),
         chunkJson(QJsonObject{{QStringLiteral("content"), QJsonArray{textPart}}}, QString()),
         chunkJson(QJsonObject{{QStringLiteral("content"), QStringLiteral(" GLM, a model.")}},
                   QString()),
         chunkJson(QJsonObject{{QStringLiteral("content"), QString()}}, QStringLiteral("stop"))});

    OpenAiApiBackend backend(apiConfig(m_server.port()));
    ChatSession session;
    session.appendMessage(Role::User, QStringLiteral("who are you?"));
    QSignalSpy tokenSpy(&backend, &IBackend::tokenReceived);
    QSignalSpy finishedSpy(&backend, &IBackend::finished);
    backend.sendMessage(&session, QStringLiteral("fake-model"));

    QVERIFY(tokenSpy.wait(10000));
    QTRY_COMPARE_WITH_TIMEOUT(tokenSpy.count(), 2, 10000);
    const QString accumulated = tokenSpy.last().at(1).toString();
    QCOMPARE(accumulated, QStringLiteral("I'm GLM, a model."));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 10000);
}

void TestOpenAiApiBackend::thinkingPartsAreIgnored() {
    // Reasoning arrives as {"type":"thinking","thinking":[...]} parts; only
    // the visible "text" parts may be shown in the chat.
    QVERIFY(m_server.start());
    const QJsonObject thinkingPart{
        {QStringLiteral("type"), QStringLiteral("thinking")},
        {QStringLiteral("thinking"),
         QJsonArray{QJsonObject{{QStringLiteral("type"), QStringLiteral("text")},
                                {QStringLiteral("text"), QStringLiteral("Let me think")}}}},
        {QStringLiteral("closed"), true}};
    const QJsonObject textPart{{QStringLiteral("type"), QStringLiteral("text")},
                               {QStringLiteral("text"), QStringLiteral("Answer.")}};
    m_server.setStreamEvents(
        {chunkJson(QJsonObject{{QStringLiteral("content"), QJsonArray{thinkingPart, textPart}}},
                   QString()),
         chunkJson(QJsonObject{{QStringLiteral("content"), QString()}}, QStringLiteral("stop"))});

    OpenAiApiBackend backend(apiConfig(m_server.port()));
    ChatSession session;
    session.appendMessage(Role::User, QStringLiteral("hello"));
    QSignalSpy tokenSpy(&backend, &IBackend::tokenReceived);
    QSignalSpy finishedSpy(&backend, &IBackend::finished);
    backend.sendMessage(&session, QStringLiteral("fake-model"));

    QVERIFY(tokenSpy.wait(10000));
    QCOMPARE(tokenSpy.count(), 1);
    QCOMPARE(tokenSpy.first().at(1).toString(), QStringLiteral("Answer."));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 10000);
}

void TestOpenAiApiBackend::reasoningContentIsStreamed() {
    // DeepSeek-style servers stream reasoning as "reasoning_content" delta
    // fields before the visible answer; both must arrive on their signals.
    QVERIFY(m_server.start());
    m_server.setStreamEvents(
        {chunkJson(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                               {QStringLiteral("content"), QString()}},
                   QString()),
         chunkJson(QJsonObject{{QStringLiteral("reasoning_content"), QStringLiteral("Pondering ")}},
                   QString()),
         chunkJson(QJsonObject{{QStringLiteral("reasoning_content"), QStringLiteral("hard.")}},
                   QString()),
         chunkJson(QJsonObject{{QStringLiteral("content"), QStringLiteral("Answer.")}},
                   QStringLiteral("stop"))});

    OpenAiApiBackend backend(apiConfig(m_server.port()));
    ChatSession session;
    session.appendMessage(Role::User, QStringLiteral("hello"));
    QSignalSpy reasoningSpy(&backend, &IBackend::reasoningReceived);
    QSignalSpy tokenSpy(&backend, &IBackend::tokenReceived);
    QSignalSpy finishedSpy(&backend, &IBackend::finished);
    backend.sendMessage(&session, QStringLiteral("fake-model"));

    QVERIFY(reasoningSpy.wait(10000));
    QTRY_COMPARE_WITH_TIMEOUT(reasoningSpy.count(), 2, 10000);
    QCOMPARE(reasoningSpy.last().at(1).toString(), QStringLiteral("Pondering hard."));
    QTRY_VERIFY_WITH_TIMEOUT(tokenSpy.count() >= 1, 10000);
    QCOMPARE(tokenSpy.first().at(1).toString(), QStringLiteral("Answer."));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 10000);
}

void TestOpenAiApiBackend::thinkingPartsAreStreamedAsReasoning() {
    // GLM-style servers stream reasoning as thinking parts of the content
    // array; the reasoning text must not leak into the visible answer.
    QVERIFY(m_server.start());
    const QJsonObject thinkingPart{{QStringLiteral("type"), QStringLiteral("thinking")},
                                   {QStringLiteral("thinking"), QStringLiteral("Let me think")}};
    m_server.setStreamEvents(
        {chunkJson(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                               {QStringLiteral("content"), QString()}},
                   QString()),
         chunkJson(QJsonObject{{QStringLiteral("content"), QJsonArray{thinkingPart}}}, QString()),
         chunkJson(QJsonObject{{QStringLiteral("content"), QStringLiteral("Answer.")}},
                   QStringLiteral("stop"))});

    OpenAiApiBackend backend(apiConfig(m_server.port()));
    ChatSession session;
    session.appendMessage(Role::User, QStringLiteral("hello"));
    QSignalSpy reasoningSpy(&backend, &IBackend::reasoningReceived);
    QSignalSpy tokenSpy(&backend, &IBackend::tokenReceived);
    QSignalSpy finishedSpy(&backend, &IBackend::finished);
    backend.sendMessage(&session, QStringLiteral("fake-model"));

    QVERIFY(reasoningSpy.wait(10000));
    QCOMPARE(reasoningSpy.first().at(1).toString(), QStringLiteral("Let me think"));
    QTRY_VERIFY_WITH_TIMEOUT(tokenSpy.count() >= 1, 10000);
    QCOMPARE(tokenSpy.first().at(1).toString(), QStringLiteral("Answer."));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 10000);
}

void TestOpenAiApiBackend::reasoningIsNotSentBackInConversationHistory() {
    // Regression: the reasoning ("thinking") text of a previous answer is
    // display-only and must never be replayed into the model's context.
    QVERIFY(m_server.start());
    m_server.setStreamEvents({chunkJson(
        QJsonObject{{QStringLiteral("content"), QStringLiteral("ok")}}, QStringLiteral("stop"))});

    OpenAiApiBackend backend(apiConfig(m_server.port()));
    ChatSession session;
    session.appendMessage(Role::User, QStringLiteral("2+2?"));
    const QUuid answerId = session.appendMessage(Role::Assistant, QStringLiteral("Four.")).id;
    session.updateReasoning(answerId, QStringLiteral("secret chain of thought"), false);
    session.appendMessage(Role::User, QStringLiteral("thanks"));

    QSignalSpy finishedSpy(&backend, &IBackend::finished);
    backend.sendMessage(&session, QStringLiteral("fake-model"));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 10000);

    const auto messages = m_server.lastRequest().value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 3);
    const auto replayed = messages.at(1).toObject();
    QCOMPARE(replayed.value(QStringLiteral("role")).toString(), QStringLiteral("assistant"));
    QCOMPARE(replayed.value(QStringLiteral("content")).toString(), QStringLiteral("Four."));
    QVERIFY(!replayed.contains(QStringLiteral("reasoning")));
    QVERIFY(!replayed.value(QStringLiteral("content"))
                 .toString()
                 .contains(QStringLiteral("secret chain of thought")));
}

// OpenAI-compatible servers (OpenRouter, DeepSeek, ...) stream a tool call
// as several deltas: the first carries the id and the function name, the
// following ones only argument fragments. The name must survive the later
// deltas; wiping it to "" made every tool call fail with "Unknown MCP tool".
void TestOpenAiApiBackend::toolCallNameSurvivesArgumentDeltas() {
    QVERIFY(m_server.start());
    const auto delta = [](const char *json) { return QJsonDocument::fromJson(json).object(); };
    m_server.setStreamEvents(
        {chunkJson(
             delta(
                 R"({"tool_calls":[{"index":0,"id":"call_1","type":"function","function":{"name":"Mock MCP__echo","arguments":""}}]})"),
             QString()),
         chunkJson(
             delta(R"({"tool_calls":[{"index":0,"function":{"arguments":"{\"text\":\"hi\"}"}}]})"),
             QString()),
         chunkJson(QJsonObject{}, QStringLiteral("tool_calls"))});

    OpenAiApiBackend backend(apiConfig(m_server.port()));
    ChatSession session;
    session.appendMessage(Role::User, QStringLiteral("use the tool"));
    QSignalSpy callsSpy(&backend, &IBackend::toolCallsRequested);
    backend.sendMessage(&session, QStringLiteral("fake-model"));

    QVERIFY(callsSpy.wait(10000));
    QCOMPARE(callsSpy.count(), 1);
    const auto calls = callsSpy.first().at(1).value<QVector<ToolCall>>();
    QCOMPARE(calls.size(), 1);
    QCOMPARE(calls.first().id, QStringLiteral("call_1"));
    QCOMPARE(calls.first().name, QStringLiteral("Mock MCP__echo"));
    QCOMPARE(calls.first().arguments.value(QLatin1String("text")).toString(), QStringLiteral("hi"));
}

void TestOpenAiApiBackend::toolImageIsSentAsUserContent() {
    QVERIFY(m_server.start());
    m_server.setStreamEvents({chunkJson(
        QJsonObject{{QStringLiteral("content"), QStringLiteral("done")}}, QStringLiteral("stop"))});

    OpenAiApiBackend backend(apiConfig(m_server.port()));
    ChatSession session;
    session.appendMessage(Role::User, QStringLiteral("read the image"));
    Message assistant;
    assistant.role = Role::Assistant;
    ToolCall call;
    call.id = QStringLiteral("call-image");
    call.name = QStringLiteral("builtin__read_file");
    assistant.toolCalls.append(call);
    ToolCall textCall;
    textCall.id = QStringLiteral("call-text");
    textCall.name = QStringLiteral("builtin__read_file");
    assistant.toolCalls.append(textCall);
    session.appendMessage(assistant);
    Message tool;
    tool.role = Role::Tool;
    tool.toolCallId = call.id;
    tool.toolName = call.name;
    tool.content = QStringLiteral("{\"type\":\"image\",\"mimeType\":\"image/png\"}");
    ImageAttachment image;
    image.mimeType = QStringLiteral("image/png");
    image.data = QByteArrayLiteral("\x89PNG");
    tool.images.append(image);
    session.appendMessage(tool);
    Message textTool;
    textTool.role = Role::Tool;
    textTool.toolCallId = textCall.id;
    textTool.toolName = textCall.name;
    textTool.content = QStringLiteral("plain result");
    session.appendMessage(textTool);

    QSignalSpy finishedSpy(&backend, &IBackend::finished);
    backend.sendMessage(&session, QStringLiteral("fake-model"));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 10000);

    const QJsonArray messages = m_server.lastRequest().value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 5);
    const QJsonObject toolMessage = messages.at(2).toObject();
    QCOMPARE(toolMessage.value(QStringLiteral("role")).toString(), QStringLiteral("tool"));
    QCOMPARE(toolMessage.value(QStringLiteral("tool_call_id")).toString(), call.id);
    QVERIFY(toolMessage.value(QStringLiteral("content")).isString());
    const QJsonObject textToolMessage = messages.at(3).toObject();
    QCOMPARE(textToolMessage.value(QStringLiteral("role")).toString(), QStringLiteral("tool"));
    QCOMPARE(textToolMessage.value(QStringLiteral("tool_call_id")).toString(), textCall.id);
    const QJsonObject imageMessage = messages.at(4).toObject();
    QCOMPARE(imageMessage.value(QStringLiteral("role")).toString(), QStringLiteral("user"));
    const QJsonArray content = imageMessage.value(QStringLiteral("content")).toArray();
    QCOMPARE(content.size(), 1);
    const QJsonObject part = content.first().toObject();
    QCOMPARE(part.value(QStringLiteral("type")).toString(), QStringLiteral("image_url"));
    const QString imageUrl =
        part.value(QStringLiteral("image_url")).toObject().value(QStringLiteral("url")).toString();
    QVERIFY(imageUrl.startsWith(QStringLiteral("data:image/png;base64,")));
    QVERIFY(imageUrl.endsWith(QString::fromLatin1(image.data.toBase64())));
}

void TestOpenAiApiBackend::systemFilesAndImagesUseCompatibleRequestMessages() {
    QVERIFY(m_server.start());
    m_server.setStreamEvents({chunkJson(
        QJsonObject{{QStringLiteral("content"), QStringLiteral("done")}}, QStringLiteral("stop"))});

    OpenAiApiBackend backend(apiConfig(m_server.port()));
    ChatSession session;
    session.appendMessage(Role::User, QStringLiteral("question"));
    Message system;
    system.content = QStringLiteral("Topic context");
    FileAttachment file;
    file.fileName = QStringLiteral("topic.txt");
    file.extractedText = QStringLiteral("Topic file text");
    system.files.append(file);
    ImageAttachment image;
    image.mimeType = QStringLiteral("image/png");
    image.data = QByteArrayLiteral("topic-image");
    system.images.append(image);
    session.setSystemMessage(system);

    QSignalSpy finishedSpy(&backend, &IBackend::finished);
    backend.sendMessage(&session, QStringLiteral("fake-model"));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 10000);

    const QJsonArray messages = m_server.lastRequest().value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 3);
    const QJsonObject systemMessage = messages.at(0).toObject();
    QCOMPARE(systemMessage.value(QStringLiteral("role")).toString(), QStringLiteral("system"));
    QVERIFY(systemMessage.value(QStringLiteral("content")).isString());
    const QString systemText = systemMessage.value(QStringLiteral("content")).toString();
    QVERIFY(systemText.contains(QStringLiteral("Topic context")));
    QVERIFY(systemText.contains(QStringLiteral("Topic file text")));
    const QJsonObject imageMessage = messages.at(1).toObject();
    QCOMPARE(imageMessage.value(QStringLiteral("role")).toString(), QStringLiteral("user"));
    const QJsonArray imageParts = imageMessage.value(QStringLiteral("content")).toArray();
    QCOMPARE(imageParts.size(), 1);
    QCOMPARE(imageParts.first().toObject().value(QStringLiteral("type")).toString(),
             QStringLiteral("image_url"));
    QCOMPARE(messages.at(2).toObject().value(QStringLiteral("role")).toString(),
             QStringLiteral("user"));
    QCOMPARE(messages.at(2).toObject().value(QStringLiteral("content")).toString(),
             QStringLiteral("question"));
    QCOMPARE(session.messages().size(), 3);
}

QTEST_GUILESS_MAIN(TestOpenAiApiBackend)
#include "tst_openaiapibackend.moc"
