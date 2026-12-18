#include "core/mcplaunch.h"

#include <QDir>
#include <QStringList>
#include <QtTest>

using namespace okapi;

namespace {

ExecutableFinder finderWith(const QStringList &available) {
    return [available](const QString &name) {
        return available.contains(name) ? QStringLiteral("/sandbox/bin/") + name : QString();
    };
}

QStringList hostPathEntries(const StdioLaunchPlan &plan) {
    for (const auto &entry : plan.environment) {
        if (entry.startsWith(QLatin1String("PATH=")))
            return entry.mid(5).split(QLatin1Char(':'));
    }
    return {};
}

} // namespace

class TestMcpLaunch : public QObject {
    Q_OBJECT

private slots:
    void notSandboxedRunsCommandDirectly();
    void sandboxedCommandInsideSandboxRunsDirectly();
    void sandboxedMissingCommandRunsOnHost();
    void sandboxedHostLaunchGetsHostSearchPath();
    void sandboxedCommandAlreadyThroughFlatpakSpawnIsNotWrapped();
    void sandboxedWithoutFlatpakSpawnReportsError();
    void runningProcessIsNotASandboxHere();
};

void TestMcpLaunch::notSandboxedRunsCommandDirectly() {
    const StdioLaunchPlan plan =
        planStdioLaunch(QStringLiteral("julia"), {QStringLiteral("server.jl")}, false,
                        finderWith({QStringLiteral("julia"), QStringLiteral("flatpak-spawn")}));
    QCOMPARE(plan.program, QStringLiteral("julia"));
    QCOMPARE(plan.arguments, QStringList({QStringLiteral("server.jl")}));
    QVERIFY(!plan.viaHost);
    QVERIFY(plan.environment.isEmpty());
    QVERIFY(plan.error.isEmpty());
}

void TestMcpLaunch::sandboxedCommandInsideSandboxRunsDirectly() {
    const StdioLaunchPlan plan =
        planStdioLaunch(QStringLiteral("python3"), {QStringLiteral("server.py")}, true,
                        finderWith({QStringLiteral("python3"), QStringLiteral("flatpak-spawn")}));
    QCOMPARE(plan.program, QStringLiteral("python3"));
    QCOMPARE(plan.arguments, QStringList({QStringLiteral("server.py")}));
    QVERIFY(!plan.viaHost);
    QVERIFY(plan.error.isEmpty());
}

void TestMcpLaunch::sandboxedMissingCommandRunsOnHost() {
    const StdioLaunchPlan plan = planStdioLaunch(
        QStringLiteral("julia"), {QStringLiteral("--project=@mcp"), QStringLiteral("server.jl")},
        true, finderWith({QStringLiteral("flatpak-spawn")}));
    QCOMPARE(plan.program, QStringLiteral("/sandbox/bin/flatpak-spawn"));
    QCOMPARE(plan.arguments,
             QStringList({QStringLiteral("--host"), QStringLiteral("julia"),
                          QStringLiteral("--project=@mcp"), QStringLiteral("server.jl")}));
    QVERIFY(plan.viaHost);
    QVERIFY(plan.error.isEmpty());
}

void TestMcpLaunch::sandboxedHostLaunchGetsHostSearchPath() {
    const StdioLaunchPlan plan = planStdioLaunch(QStringLiteral("julia"), {}, true,
                                                 finderWith({QStringLiteral("flatpak-spawn")}));
    const QStringList entries = hostPathEntries(plan);
    QVERIFY(!entries.isEmpty());
    QVERIFY(entries.contains(QDir::homePath() + QStringLiteral("/.local/bin")));
    QVERIFY(entries.contains(QStringLiteral("/usr/local/bin")));
    QVERIFY(entries.contains(QStringLiteral("/usr/bin")));
    QVERIFY(entries.contains(QStringLiteral("/bin")));
}

void TestMcpLaunch::sandboxedCommandAlreadyThroughFlatpakSpawnIsNotWrapped() {
    const StdioLaunchPlan plan = planStdioLaunch(
        QStringLiteral("flatpak-spawn"), {QStringLiteral("--host"), QStringLiteral("julia")}, true,
        finderWith({QStringLiteral("flatpak-spawn")}));
    QCOMPARE(plan.program, QStringLiteral("flatpak-spawn"));
    QCOMPARE(plan.arguments, QStringList({QStringLiteral("--host"), QStringLiteral("julia")}));
    QVERIFY(!plan.viaHost);
    QVERIFY(plan.error.isEmpty());
}

void TestMcpLaunch::sandboxedWithoutFlatpakSpawnReportsError() {
    const StdioLaunchPlan plan = planStdioLaunch(QStringLiteral("julia"), {}, true, finderWith({}));
    QVERIFY(!plan.error.isEmpty());
    QVERIFY(!plan.viaHost);
    QVERIFY(plan.error.contains(QStringLiteral("julia")));
    QVERIFY(plan.error.contains(QStringLiteral("flatpak-spawn")));
}

void TestMcpLaunch::runningProcessIsNotASandboxHere() {
    QVERIFY(!isFlatpakSandbox());
    const StdioLaunchPlan plan = planStdioLaunch(QStringLiteral("/nonexistent/mcp-server"), {});
    QCOMPARE(plan.program, QStringLiteral("/nonexistent/mcp-server"));
    QVERIFY(!plan.viaHost);
}

QTEST_GUILESS_MAIN(TestMcpLaunch)
#include "tst_mcplaunch.moc"
