#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "core/followuptool.h"

#include <QJsonObject>
#include <QSignalSpy>
#include <QtTest>

using namespace okapi;

namespace {

QJsonObject option(const QString &text, const QString &heading = {}) {
    QJsonObject object{{QStringLiteral("text"), text}};
    if (!heading.isEmpty())
        object.insert(QStringLiteral("heading"), heading);
    return object;
}

QJsonArray options(std::initializer_list<QJsonObject> values) {
    QJsonArray array;
    for (const auto &value : values)
        array.append(value);
    return array;
}

QString words(int count) {
    QStringList values;
    for (int i = 0; i < count; ++i)
        values.append(QStringLiteral("word%1").arg(i));
    return values.join(QLatin1Char(' '));
}

} // namespace

class TestFollowUpTool : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void schemaAndSettings();
    void emitsStructuredSuggestions();
    void validatesArguments_data();
    void validatesArguments();
    void disabledToolReturnsError();
};

void TestFollowUpTool::initTestCase() {
    qRegisterMetaType<FollowUpRequest>("okapi::FollowUpRequest");
}

void TestFollowUpTool::schemaAndSettings() {
    BuiltinSettings settings;
    QVERIFY(settings.followUpEnabled());
    QVERIFY(!settings.assistantEnabled());
    FollowUpToolProvider provider(&settings);

    const QJsonArray tools = provider.availableTools();
    QCOMPARE(tools.size(), 1);
    const QJsonObject function =
        tools.first().toObject().value(QStringLiteral("function")).toObject();
    QCOMPARE(function.value(QStringLiteral("name")).toString(),
             QStringLiteral("builtin__follow_up"));
    const QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
    QCOMPARE(parameters.value(QStringLiteral("required")).toArray(),
             QJsonArray{QStringLiteral("options")});
    QCOMPARE(parameters.value(QStringLiteral("additionalProperties")).toBool(), false);
    const QJsonObject optionsSchema = parameters.value(QStringLiteral("properties"))
                                          .toObject()
                                          .value(QStringLiteral("options"))
                                          .toObject();
    QCOMPARE(optionsSchema.value(QStringLiteral("minItems")).toInt(), 1);
    QCOMPARE(optionsSchema.value(QStringLiteral("maxItems")).toInt(), 4);
    const QJsonObject optionSchema = optionsSchema.value(QStringLiteral("items")).toObject();
    QCOMPARE(optionSchema.value(QStringLiteral("required")).toArray(),
             QJsonArray{QStringLiteral("text")});

    settings.setFollowUpEnabled(false);
    QVERIFY(provider.availableTools().isEmpty());
}

void TestFollowUpTool::emitsStructuredSuggestions() {
    BuiltinSettings settings;
    FollowUpToolProvider provider(&settings);
    ChatSession session;
    ToolCall call;
    call.id = QStringLiteral("call-follow-up");
    call.name = QStringLiteral("builtin__follow_up");
    const QJsonArray suggestions = options(
        {option(QStringLiteral("  Build the project  "), QStringLiteral(" Build ")),
         option(QStringLiteral("Run the tests")), option(QStringLiteral("Open a pull request"))});
    call.arguments = QJsonObject{{QStringLiteral("options"), suggestions}};
    QSignalSpy requestSpy(&provider, &FollowUpToolProvider::followUpRequested);
    QSignalSpy resultSpy(&provider, &BuiltinToolProvider::toolResultReady);

    QVERIFY(provider.executeToolCall(&session, call));
    QCOMPARE(requestSpy.count(), 1);
    const auto request = qvariant_cast<FollowUpRequest>(requestSpy.first().at(1));
    QVERIFY(request.question.isEmpty());
    QCOMPARE(request.options.size(), 3);
    QCOMPARE(request.options.at(0).heading, QStringLiteral("Build"));
    QCOMPARE(request.options.at(0).text, QStringLiteral("Build the project"));
    QCOMPARE(request.options.at(1).text, QStringLiteral("Run the tests"));
    QCOMPARE(resultSpy.count(), 1);
    QCOMPARE(resultSpy.first().at(3).toBool(), false);
    QCOMPARE(session.messages().size(), 1);
    QCOMPARE(session.messages().constLast().role, Role::Tool);
    QCOMPARE(session.messages().constLast().toolCallId, call.id);
    QVERIFY(session.messages().constLast().content.contains(QStringLiteral("Wait")));
}

void TestFollowUpTool::validatesArguments_data() {
    QTest::addColumn<QJsonObject>("arguments");
    QTest::addColumn<bool>("valid");
    QTest::addColumn<QString>("error");

    QTest::newRow("missing options") << QJsonObject{} << false << QStringLiteral("options");
    QTest::newRow("one suggestion")
        << QJsonObject{{QStringLiteral("options"), options({option(QStringLiteral("One"))})}}
        << true << QString();
    QTest::newRow("three suggestions")
        << QJsonObject{{QStringLiteral("options"),
                        options({option(QStringLiteral("One")), option(QStringLiteral("Two")),
                                 option(QStringLiteral("Three"))})}}
        << true << QString();
    QTest::newRow("four suggestions")
        << QJsonObject{{QStringLiteral("options"),
                        options({option(QStringLiteral("One")), option(QStringLiteral("Two")),
                                 option(QStringLiteral("Three")), option(QStringLiteral("Four"))})}}
        << false << QStringLiteral("1 to 3");
    QTest::newRow("question without enough answers")
        << QJsonObject{{QStringLiteral("question"), QStringLiteral("Continue?")},
                       {QStringLiteral("options"), options({option(QStringLiteral("Yes"))})}}
        << false << QStringLiteral("2 to 4");
    QTest::newRow("question with two answers")
        << QJsonObject{{QStringLiteral("question"), QStringLiteral("Continue?")},
                       {QStringLiteral("options"),
                        options({option(QStringLiteral("Yes")), option(QStringLiteral("No"))})}}
        << true << QString();
    QTest::newRow("question with four answers")
        << QJsonObject{{QStringLiteral("question"), QStringLiteral("Choose")},
                       {QStringLiteral("options"),
                        options({option(QStringLiteral("One")), option(QStringLiteral("Two")),
                                 option(QStringLiteral("Three")), option(QStringLiteral("Four"))})}}
        << true << QString();
    QTest::newRow("question with five answers")
        << QJsonObject{{QStringLiteral("question"), QStringLiteral("Choose")},
                       {QStringLiteral("options"),
                        options({option(QStringLiteral("One")), option(QStringLiteral("Two")),
                                 option(QStringLiteral("Three")), option(QStringLiteral("Four")),
                                 option(QStringLiteral("Five"))})}}
        << false << QStringLiteral("2 to 4");
    QTest::newRow("empty text") << QJsonObject{{QStringLiteral("options"),
                                                options({option(QStringLiteral("  "))})}}
                                << false << QStringLiteral("empty");
    QTest::newRow("one hundred words")
        << QJsonObject{{QStringLiteral("options"), options({option(words(100))})}} << true
        << QString();
    QTest::newRow("one hundred one words")
        << QJsonObject{{QStringLiteral("options"), options({option(words(101))})}} << false
        << QStringLiteral("100 words");
    QTest::newRow("heading counts toward limit")
        << QJsonObject{{QStringLiteral("options"),
                        options({option(words(100), QStringLiteral("Extra"))})}}
        << false << QStringLiteral("100 words");
    QTest::newRow("question type")
        << QJsonObject{{QStringLiteral("question"), 42},
                       {QStringLiteral("options"),
                        options({option(QStringLiteral("One")), option(QStringLiteral("Two"))})}}
        << false << QStringLiteral("string");
    QTest::newRow("unknown argument")
        << QJsonObject{{QStringLiteral("options"), options({option(QStringLiteral("One"))})},
                       {QStringLiteral("unexpected"), true}}
        << false << QStringLiteral("Unknown");
}

void TestFollowUpTool::validatesArguments() {
    QFETCH(QJsonObject, arguments);
    QFETCH(bool, valid);
    QFETCH(QString, error);
    BuiltinSettings settings;
    FollowUpToolProvider provider(&settings);
    ChatSession session;
    ToolCall call;
    call.id = QStringLiteral("call-validation");
    call.name = QStringLiteral("builtin__follow_up");
    call.arguments = arguments;
    QSignalSpy requestSpy(&provider, &FollowUpToolProvider::followUpRequested);
    QSignalSpy resultSpy(&provider, &BuiltinToolProvider::toolResultReady);

    QVERIFY(provider.executeToolCall(&session, call));
    QCOMPARE(requestSpy.count(), valid ? 1 : 0);
    QCOMPARE(resultSpy.count(), 1);
    QCOMPARE(resultSpy.first().at(3).toBool(), !valid);
    QCOMPARE(session.messages().size(), 1);
    if (!valid)
        QVERIFY2(session.messages().constLast().content.contains(error),
                 qPrintable(session.messages().constLast().content));
}

void TestFollowUpTool::disabledToolReturnsError() {
    BuiltinSettings settings;
    settings.setFollowUpEnabled(false);
    FollowUpToolProvider provider(&settings);
    ChatSession session;
    ToolCall call;
    call.name = QStringLiteral("builtin__follow_up");
    call.arguments =
        QJsonObject{{QStringLiteral("options"), options({option(QStringLiteral("One"))})}};

    QVERIFY(provider.executeToolCall(&session, call));
    QCOMPARE(session.messages().size(), 1);
    QVERIFY(session.messages().constLast().content.contains(QStringLiteral("disabled")));
}

QTEST_GUILESS_MAIN(TestFollowUpTool)

#include "tst_followuptool.moc"
