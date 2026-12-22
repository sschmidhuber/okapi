#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "core/timetool.h"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTimeZone>
#include <QtTest>

using namespace okapi;

class TestTimeTool : public QObject {
    Q_OBJECT

private slots:
    void availableByDefaultWithoutBrowserAccess();
    void returnsLocalTimeAndTimezone();
    void disabledAndUnknownTools();
};

void TestTimeTool::availableByDefaultWithoutBrowserAccess() {
    BuiltinSettings settings;
    QVERIFY(!settings.assistantEnabled());
    QVERIFY(settings.timeEnabled());
    TimeToolProvider provider(&settings);

    const QJsonArray tools = provider.availableTools();
    QCOMPARE(tools.size(), 1);
    const QJsonObject function =
        tools.first().toObject().value(QStringLiteral("function")).toObject();
    QCOMPARE(function.value(QStringLiteral("name")).toString(), QStringLiteral("builtin__time"));
    const QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
    QVERIFY(parameters.value(QStringLiteral("properties")).toObject().isEmpty());
    QVERIFY(parameters.value(QStringLiteral("required")).toArray().isEmpty());
    QCOMPARE(parameters.value(QStringLiteral("additionalProperties")).toBool(), false);
}

void TestTimeTool::returnsLocalTimeAndTimezone() {
    BuiltinSettings settings;
    TimeToolProvider provider(&settings);
    ChatSession session;
    ToolCall call;
    call.id = QStringLiteral("call-time");
    call.name = QStringLiteral("builtin__time");
    QSignalSpy resultSpy(&provider, &BuiltinToolProvider::toolResultReady);

    const QDateTime before = QDateTime::currentDateTime();
    QVERIFY(provider.executeToolCall(&session, call));
    const QDateTime after = QDateTime::currentDateTime();

    QCOMPARE(session.messages().size(), 1);
    const Message &message = session.messages().constLast();
    QCOMPARE(message.role, Role::Tool);
    QCOMPARE(message.toolCallId, call.id);
    QCOMPARE(message.toolName, call.name);
    const QJsonObject result = QJsonDocument::fromJson(message.content.toUtf8()).object();
    const QDateTime reported = QDateTime::fromString(
        result.value(QStringLiteral("localTime")).toString(), Qt::ISODateWithMs);
    QVERIFY(reported.isValid());
    QVERIFY(reported.toMSecsSinceEpoch() >= before.toMSecsSinceEpoch());
    QVERIFY(reported.toMSecsSinceEpoch() <= after.toMSecsSinceEpoch());
    QVERIFY(reported.offsetFromUtc() == before.offsetFromUtc() ||
            reported.offsetFromUtc() == after.offsetFromUtc());
    QCOMPARE(result.value(QStringLiteral("timezone")).toString(),
             QString::fromUtf8(QTimeZone::systemTimeZoneId()));
    QCOMPARE(resultSpy.count(), 1);
    QCOMPARE(resultSpy.first().at(1).toString(), call.name);
    QCOMPARE(resultSpy.first().at(3).toBool(), false);
}

void TestTimeTool::disabledAndUnknownTools() {
    BuiltinSettings settings;
    settings.setTimeEnabled(false);
    TimeToolProvider provider(&settings);
    QVERIFY(provider.availableTools().isEmpty());
    ChatSession session;
    ToolCall call;
    call.id = QStringLiteral("call-disabled-time");
    call.name = QStringLiteral("builtin__time");
    QSignalSpy resultSpy(&provider, &BuiltinToolProvider::toolResultReady);

    QVERIFY(provider.executeToolCall(&session, call));
    QCOMPARE(session.messages().size(), 1);
    QVERIFY(session.messages().constLast().content.contains(QStringLiteral("disabled")));
    QCOMPARE(resultSpy.count(), 1);
    QCOMPARE(resultSpy.first().at(3).toBool(), true);

    ToolCall browserCall;
    browserCall.name = QStringLiteral("builtin__browser_open");
    QVERIFY(!provider.executeToolCall(&session, browserCall));
    QCOMPARE(session.messages().size(), 1);
}

QTEST_GUILESS_MAIN(TestTimeTool)

#include "tst_timetool.moc"
