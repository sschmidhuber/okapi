#include "core/mathtool.h"

#include "core/builtinsettings.h"
#include "core/builtintoolcatalog.h"
#include "core/chatsession.h"
#include "core/message.h"

#include <QJsonObject>
#include <QRegularExpression>

#if OKAPI_HAVE_QALCULATE
#include <libqalculate/qalculate.h>
#include <mutex>
#endif

namespace okapi {

namespace {
constexpr auto kCalculateTool = "builtin__math_calculate";
constexpr auto kSimplifyTool = "builtin__math_simplify";
constexpr auto kDeriveTool = "builtin__math_derive";
constexpr auto kIntegrateTool = "builtin__math_integrate";
constexpr auto kSolveTool = "builtin__math_solve";

// Wall-clock budget for a single evaluation. Symbolic integration or
// solving can grow quickly; without a cap a single tool call could block
// the UI thread indefinitely.
constexpr int kEvaluationTimeoutMs = 10000;
constexpr int kMaxExpressionLength = 2000;
constexpr int kMaxBoundLength = 200;

bool isValidIdentifier(const QString &value) {
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z][A-Za-z0-9_]{0,31}$"));
    return pattern.match(value).hasMatch();
}

#if OKAPI_HAVE_QALCULATE
// libqalculate keeps its state in the global CALCULATOR object, which is not
// thread-safe. All builtin tools run synchronously on the UI thread, so a
// single once-initialized calculator is sufficient. The definitions are
// loaded from the host's libqalculate data package so they always match the
// linked library version.
bool ensureQalculateInitialized() {
    static std::once_flag flag;
    static bool definitionsLoaded = false;
    std::call_once(flag, [] {
        calculator = new Calculator();
        definitionsLoaded = CALCULATOR->loadGlobalDefinitions();
    });
    return definitionsLoaded;
}

// Evaluates one expression with the options that produce clean, deterministic
// output (verified against the qalc reference CLI): exact results when
// possible, radians for trigonometry and no interval display of irrational
// numbers.
QString evaluate(const QString &expression, bool simplify, QString *error) {
    EvaluationOptions evalOptions;
    evalOptions.parse_options.angle_unit = ANGLE_UNIT_RADIANS;
    evalOptions.approximation = APPROXIMATION_TRY_EXACT;
    evalOptions.structuring = simplify ? STRUCTURING_SIMPLIFY : STRUCTURING_NONE;
    PrintOptions printOptions;
    printOptions.interval_display = INTERVAL_DISPLAY_SIGNIFICANT_DIGITS;
    const std::string result = CALCULATOR->calculateAndPrint(
        expression.toStdString(), kEvaluationTimeoutMs, evalOptions, printOptions);
    CalculatorMessage *message = CALCULATOR->message();
    if (message && message->type() == MESSAGE_ERROR) {
        *error = QString::fromStdString(message->message());
        return {};
    }
    QString text = QString::fromStdString(result).trimmed();
    if (text.isEmpty()) {
        *error = QStringLiteral("The expression could not be evaluated.");
        return {};
    }
    return text;
}
#endif

} // namespace

MathToolProvider::MathToolProvider(BuiltinSettings *settings, QObject *parent)
    : BuiltinToolProvider(parent), m_settings(settings) {}

bool MathToolProvider::isAvailable() {
#if OKAPI_HAVE_QALCULATE
    return ensureQalculateInitialized();
#else
    return false;
#endif
}

QString MathToolProvider::unavailabilityReason() {
    if (isAvailable())
        return {};
#if OKAPI_HAVE_QALCULATE
    return tr("libqalculate was found when Okapi was built, but its data files could not be "
              "loaded. Install the libqalculate data package and restart Okapi.");
#else
    return tr("Math tools require libqalculate, which was not found when Okapi was built. "
              "Install the libqalculate development package and rebuild Okapi.");
#endif
}

bool MathToolProvider::handlesToolCall(const QString &name) {
    return name == QLatin1String(kCalculateTool) || name == QLatin1String(kSimplifyTool) ||
           name == QLatin1String(kDeriveTool) || name == QLatin1String(kIntegrateTool) ||
           name == QLatin1String(kSolveTool);
}

QJsonArray MathToolProvider::availableTools() const {
    if (!isAvailable() || !m_settings->mathEnabled())
        return {};
    return {
        BuiltinToolCatalog::tool(QString::fromLatin1(kCalculateTool)),
        BuiltinToolCatalog::tool(QString::fromLatin1(kSimplifyTool)),
        BuiltinToolCatalog::tool(QString::fromLatin1(kDeriveTool)),
        BuiltinToolCatalog::tool(QString::fromLatin1(kIntegrateTool)),
        BuiltinToolCatalog::tool(QString::fromLatin1(kSolveTool)),
    };
}

QString MathToolProvider::buildTaskExpression(const ToolCall &call, QString *error) {
    const bool isSolve = call.name == QLatin1String(kSolveTool);
    const QString argumentName =
        isSolve ? QStringLiteral("equation") : QStringLiteral("expression");
    QString input = call.arguments.value(argumentName).toString().trimmed();
    QString variable = call.arguments.value(QStringLiteral("variable")).toString().trimmed();
    if (variable.isEmpty())
        variable = QStringLiteral("x");

    if (input.isEmpty()) {
        *error = tr(R"msg(Missing required argument "%1".)msg").arg(argumentName);
        return {};
    }
    if (input.size() > kMaxExpressionLength) {
        *error = tr("The expression is too long.");
        return {};
    }
    if (!isValidIdentifier(variable)) {
        *error = tr(R"msg(Invalid variable name "%1".)msg").arg(variable);
        return {};
    }

    if (call.name == QLatin1String(kCalculateTool) || call.name == QLatin1String(kSimplifyTool))
        return input;
    if (call.name == QLatin1String(kDeriveTool)) {
        const int order = call.arguments.value(QStringLiteral("order")).toInt(1);
        if (order < 1 || order > 10) {
            *error = tr("The derivation order must be between 1 and 10.");
            return {};
        }
        return order > 1 ? QStringLiteral("diff(%1, %2, %3)").arg(input, variable).arg(order)
                         : QStringLiteral("diff(%1, %2)").arg(input, variable);
    }
    if (call.name == QLatin1String(kIntegrateTool)) {
        const QString from = call.arguments.value(QStringLiteral("from")).toString().trimmed();
        const QString to = call.arguments.value(QStringLiteral("to")).toString().trimmed();
        if (from.isEmpty() != to.isEmpty()) {
            *error = tr(R"msg(Both "from" and "to" are required for a definite integral.)msg");
            return {};
        }
        if (from.size() > kMaxBoundLength || to.size() > kMaxBoundLength) {
            *error = tr("The integration bounds are too long.");
            return {};
        }
        // libqalculate positional arguments are (expression, from, to,
        // variable); the variable is the fourth argument, not the second.
        return from.isEmpty()
                   ? QStringLiteral("integrate(%1, , , %2)").arg(input, variable)
                   : QStringLiteral("integrate(%1, %2, %3, %4)").arg(input, from, to, variable);
    }
    return QStringLiteral("solve(%1, %2)").arg(input, variable);
}

bool MathToolProvider::executeToolCall(ChatSession *session, const ToolCall &call) {
    if (!handlesToolCall(call.name) || !session)
        return false;
    if (!isAvailable()) {
        appendResult(session, call,
                     tr("Mathematics support is not available in this build of Okapi."), true);
        return true;
    }
    if (!m_settings->mathEnabled()) {
        appendResult(session, call,
                     tr(R"msg(Built-in tool "%1" is disabled by the user.)msg").arg(call.name),
                     true);
        return true;
    }

    QString error;
    const QString task = buildTaskExpression(call, &error);
    if (!error.isEmpty()) {
        appendResult(session, call, error, true);
        return true;
    }

#if OKAPI_HAVE_QALCULATE
    const bool simplify = call.name == QLatin1String(kSimplifyTool);
    const QString result = evaluate(task, simplify, &error);
    if (!error.isEmpty()) {
        appendResult(session, call, error, true);
        return true;
    }
    appendResult(session, call, result, false);
#else
    appendResult(session, call, tr("Mathematics support is not compiled into this build."), true);
#endif
    return true;
}

void MathToolProvider::appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                                    bool isError) {
    Message message;
    message.role = Role::Tool;
    message.toolCallId = call.id;
    message.toolName = call.name;
    message.content = text;
    session->appendMessage(message);
    emit toolResultReady(session->id(), call.name, text, isError);
}

} // namespace okapi
