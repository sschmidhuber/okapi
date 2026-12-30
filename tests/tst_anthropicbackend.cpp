#include "backends/anthropicbackend.h"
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

class FakeAnthropicServer : public QObject {
    Q_OBJECT

public:
    explicit FakeAnthropicServer(QObject *parent = nullptr) : QObject(parent) {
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
    [[nodiscard]] QJsonObject lastRequest() const { return m_lastRequest; }

private:
    void respondIfComplete(QTcpSocket *socket) {
        QByteArray &buffer = m_requests[socket];
        const int headerEnd = static_cast<int>(buffer.indexOf("\r\n\r\n"));
        if (headerEnd < 0)
            return;
        const int contentLength = [&buffer, headerEnd]() {
            const QString headers = QString::fromLatin1(buffer.left(headerEnd)).toLower();
            const int index = static_cast<int>(headers.indexOf(QLatin1String("content-length:")));
            if (index < 0)
                return -1;
            return headers.mid(index + 16).split(QLatin1String("\r\n")).first().toInt();
        }();
        if (contentLength < 0 || buffer.size() < headerEnd + 4 + contentLength)
            return;
        m_lastRequest = QJsonDocument::fromJson(buffer.mid(headerEnd + 4, contentLength)).object();
        buffer.remove(0, headerEnd + 4 + contentLength);
        const QByteArray body = "event: message_stop\ndata: {}\n\n";
        socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\n"
                      "Content-Length: " +
                      QByteArray::number(body.size()) + "\r\n\r\n" + body);
        socket->disconnectFromHost();
    }

    QTcpServer m_server;
    QHash<QTcpSocket *, QByteArray> m_requests;
    QJsonObject m_lastRequest;
};

BackendConfig anthropicConfig(quint16 port) {
    BackendConfig config;
    config.name = QStringLiteral("fake-anthropic");
    config.kind = BackendKind::Anthropic;
    config.baseUrl = QStringLiteral("http://127.0.0.1:%1/v1").arg(port);
    config.apiKey = QStringLiteral("test");
    config.enabled = true;
    return config;
}

} // namespace

class TestAnthropicBackend : public QObject {
    Q_OBJECT

private slots:
    void systemFilesAndImagesAreSerialized();

private:
    FakeAnthropicServer m_server;
};

void TestAnthropicBackend::systemFilesAndImagesAreSerialized() {
    QVERIFY(m_server.start());
    AnthropicBackend backend(anthropicConfig(m_server.port()));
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
    backend.sendMessage(&session, QStringLiteral("claude-test"));
    QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() >= 1, 10000);

    const QJsonObject request = m_server.lastRequest();
    const QString systemText = request.value(QStringLiteral("system")).toString();
    QVERIFY(systemText.contains(QStringLiteral("Topic context")));
    QVERIFY(systemText.contains(QStringLiteral("Topic file text")));
    const QJsonArray messages = request.value(QStringLiteral("messages")).toArray();
    QCOMPARE(messages.size(), 1);
    const QJsonObject user = messages.first().toObject();
    QCOMPARE(user.value(QStringLiteral("role")).toString(), QStringLiteral("user"));
    const QJsonArray parts = user.value(QStringLiteral("content")).toArray();
    QCOMPARE(parts.size(), 2);
    QCOMPARE(parts.at(0).toObject().value(QStringLiteral("text")).toString(),
             QStringLiteral("question"));
    const QJsonObject source = parts.at(1).toObject().value(QStringLiteral("source")).toObject();
    QCOMPARE(source.value(QStringLiteral("media_type")).toString(), QStringLiteral("image/png"));
    QCOMPARE(source.value(QStringLiteral("data")).toString(),
             QString::fromLatin1(image.data.toBase64()));
    QCOMPARE(session.messages().size(), 3);
}

QTEST_GUILESS_MAIN(TestAnthropicBackend)
#include "tst_anthropicbackend.moc"
