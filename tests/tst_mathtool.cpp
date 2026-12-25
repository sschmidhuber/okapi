#include "core/builtinsettings.h"
#include "core/chatsession.h"
#include "core/mathtool.h"

#include <QJsonObject>
#include <QSignalSpy>
#include <QtTest>

using namespace okapi;

namespace {

// Executes one tool call and returns the appended tool message content.
QString runTool(MathToolProvider &provider, ChatSession &session, const QString &name,
                const QJsonObject &arguments, bool *isError) {
    ToolCall call;
    call.id = QStringLiteral("call-math");
    call.name = name;
    call.arguments = arguments;
    QSignalSpy spy(&provider, &BuiltinToolProvider::toolResultReady);
    if (!provider.executeToolCall(&session, call))
        return {};
    if (spy.isEmpty())
        return {};
    *isError = spy.first().at(3).toBool();
    return session.messages().constLast().content;
}

// Normalizes a libqalculate result for version-independent comparison. The
// exact text format (whitespace, explicit "*", a trailing ".0" on integers)
// differs between libqalculate releases without changing the value, so drop
// those before comparing.
QString normalizedResult(QString text) {
    text = text.trimmed();
    text.remove(QLatin1Char(' '));
    text.remove(QLatin1Char('*'));
    while (text.endsWith(QLatin1String(".0")))
        text.chop(2);
    return text;
}

} // namespace

class TestMathTool : public QObject {
    Q_OBJECT

private slots:
    void availabilityMatchesBuild();
    void toolsListedWhenEnabled();
    void disabledToolReturnsError();
    void rejectsInvalidInput();
    void calculateEvaluatesExpressions();
    void simplifyReducesExpression();
    void deriveDifferentiates();
    void integrateDefinite();
    void solveFindsSolutions();
};

void TestMathTool::availabilityMatchesBuild() {
    BuiltinSettings settings;
    MathToolProvider provider(&settings);
#if OKAPI_HAVE_QALCULATE
    // Compiled in: availability depends on whether the definition files
    // loaded, and the tool list must reflect that consistently.
    const bool available = MathToolProvider::isAvailable();
    QCOMPARE(provider.availableTools().isEmpty(), !available);
#else
    QVERIFY(!MathToolProvider::isAvailable());
    QVERIFY(provider.availableTools().isEmpty());
#endif
    // The reason string is empty exactly when the tools are usable, so the
    // settings page can show it as an explanation whenever they are not.
    QCOMPARE(MathToolProvider::unavailabilityReason().isEmpty(), MathToolProvider::isAvailable());
}

void TestMathTool::toolsListedWhenEnabled() {
    BuiltinSettings settings;
    settings.setMathEnabled(true);
    MathToolProvider provider(&settings);
    const QJsonArray tools = provider.availableTools();
    if (!MathToolProvider::isAvailable()) {
        QVERIFY(tools.isEmpty());
        return;
    }
    QCOMPARE(tools.size(), 5);
    QSet<QString> names;
    for (const auto &value : tools)
        names.insert(value.toObject()
                         .value(QStringLiteral("function"))
                         .toObject()
                         .value(QStringLiteral("name"))
                         .toString());
    QVERIFY(names.contains(QStringLiteral("builtin__math_calculate")));
    QVERIFY(names.contains(QStringLiteral("builtin__math_simplify")));
    QVERIFY(names.contains(QStringLiteral("builtin__math_derive")));
    QVERIFY(names.contains(QStringLiteral("builtin__math_integrate")));
    QVERIFY(names.contains(QStringLiteral("builtin__math_solve")));

    settings.setMathEnabled(false);
    QVERIFY(provider.availableTools().isEmpty());
}

void TestMathTool::disabledToolReturnsError() {
    if (!MathToolProvider::isAvailable())
        QSKIP("libqalculate definitions not available");
    BuiltinSettings settings;
    settings.setMathEnabled(false);
    MathToolProvider provider(&settings);
    ChatSession session;
    bool isError = false;
    const QString result =
        runTool(provider, session, QStringLiteral("builtin__math_calculate"),
                QJsonObject{{QStringLiteral("expression"), QStringLiteral("2+2")}}, &isError);
    QVERIFY(isError);
    QVERIFY(result.contains(QStringLiteral("disabled")));
}

void TestMathTool::rejectsInvalidInput() {
    if (!MathToolProvider::isAvailable())
        QSKIP("libqalculate definitions not available");
    BuiltinSettings settings;
    MathToolProvider provider(&settings);
    ChatSession session;
    bool isError = false;

    // Missing expression.
    QString result = runTool(provider, session, QStringLiteral("builtin__math_calculate"),
                             QJsonObject{}, &isError);
    QVERIFY(isError);

    // Invalid variable name.
    result = runTool(provider, session, QStringLiteral("builtin__math_derive"),
                     QJsonObject{
                         {QStringLiteral("expression"), QStringLiteral("x^2")},
                         {QStringLiteral("variable"), QStringLiteral("x); drop")},
                     },
                     &isError);
    QVERIFY(isError);
    QVERIFY(result.contains(QStringLiteral("variable")));

    // Only one integration bound.
    result = runTool(provider, session, QStringLiteral("builtin__math_integrate"),
                     QJsonObject{
                         {QStringLiteral("expression"), QStringLiteral("x^2")},
                         {QStringLiteral("from"), QStringLiteral("0")},
                     },
                     &isError);
    QVERIFY(isError);

    // Unknown tool is not handled.
    ToolCall unknown;
    unknown.name = QStringLiteral("builtin__browser_open");
    QVERIFY(!provider.executeToolCall(&session, unknown));
}

void TestMathTool::calculateEvaluatesExpressions() {
    if (!MathToolProvider::isAvailable())
        QSKIP("libqalculate definitions not available");
    BuiltinSettings settings;
    MathToolProvider provider(&settings);
    ChatSession session;
    bool isError = true;

    QString result =
        runTool(provider, session, QStringLiteral("builtin__math_calculate"),
                QJsonObject{{QStringLiteral("expression"), QStringLiteral("2+2")}}, &isError);
    QVERIFY(!isError);
    QCOMPARE(normalizedResult(result), QStringLiteral("4"));

    result =
        runTool(provider, session, QStringLiteral("builtin__math_calculate"),
                QJsonObject{{QStringLiteral("expression"), QStringLiteral("sqrt(4)")}}, &isError);
    QVERIFY(!isError);
    QCOMPARE(normalizedResult(result), QStringLiteral("2"));
}

void TestMathTool::simplifyReducesExpression() {
    if (!MathToolProvider::isAvailable())
        QSKIP("libqalculate definitions not available");
    BuiltinSettings settings;
    MathToolProvider provider(&settings);
    ChatSession session;
    bool isError = true;
    const QString result = runTool(
        provider, session, QStringLiteral("builtin__math_simplify"),
        QJsonObject{{QStringLiteral("expression"), QStringLiteral("(x^2 - 1)/(x - 1)")}}, &isError);
    QVERIFY(!isError);
    QVERIFY(!result.isEmpty());
    QVERIFY(result.contains(QStringLiteral("x")));
}

void TestMathTool::deriveDifferentiates() {
    if (!MathToolProvider::isAvailable())
        QSKIP("libqalculate definitions not available");
    BuiltinSettings settings;
    MathToolProvider provider(&settings);
    ChatSession session;
    bool isError = true;

    // Second derivative of x^3 is 6x.
    QString result = runTool(provider, session, QStringLiteral("builtin__math_derive"),
                             QJsonObject{
                                 {QStringLiteral("expression"), QStringLiteral("x^3")},
                                 {QStringLiteral("order"), 2},
                             },
                             &isError);
    QVERIFY(!isError);
    QCOMPARE(normalizedResult(result), QStringLiteral("6x"));

    // First derivative of x^2 is 2x.
    result = runTool(provider, session, QStringLiteral("builtin__math_derive"),
                     QJsonObject{{QStringLiteral("expression"), QStringLiteral("x^2")}}, &isError);
    QVERIFY(!isError);
    QCOMPARE(normalizedResult(result), QStringLiteral("2x"));
}

void TestMathTool::integrateDefinite() {
    if (!MathToolProvider::isAvailable())
        QSKIP("libqalculate definitions not available");
    BuiltinSettings settings;
    MathToolProvider provider(&settings);
    ChatSession session;
    bool isError = true;

    // Definite integral of sin(x) from 0 to pi is exactly 2.
    const QString result = runTool(provider, session, QStringLiteral("builtin__math_integrate"),
                                   QJsonObject{
                                       {QStringLiteral("expression"), QStringLiteral("sin(x)")},
                                       {QStringLiteral("from"), QStringLiteral("0")},
                                       {QStringLiteral("to"), QStringLiteral("pi")},
                                   },
                                   &isError);
    QVERIFY(!isError);
    QCOMPARE(normalizedResult(result), QStringLiteral("2"));
}

void TestMathTool::solveFindsSolutions() {
    if (!MathToolProvider::isAvailable())
        QSKIP("libqalculate definitions not available");
    BuiltinSettings settings;
    MathToolProvider provider(&settings);
    ChatSession session;
    bool isError = true;
    const QString result =
        runTool(provider, session, QStringLiteral("builtin__math_solve"),
                QJsonObject{{QStringLiteral("equation"), QStringLiteral("x^2 - 4 = 0")}}, &isError);
    QVERIFY(!isError);
    QVERIFY(result.contains(QStringLiteral("2")));
}

QTEST_GUILESS_MAIN(TestMathTool)

#include "tst_mathtool.moc"
