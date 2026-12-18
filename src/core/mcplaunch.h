#pragma once

#include <QString>
#include <QStringList>

#include <functional>

namespace okapi {

// File Flatpak creates in the root of every sandbox; its presence means okapi
// runs as a Flatpak application.
inline constexpr auto kFlatpakInfoFile = "/.flatpak-info";

// Wrapper that runs a command on the host from inside a Flatpak sandbox.
inline constexpr auto kFlatpakSpawnCommand = "flatpak-spawn";

// The process okapi starts for a stdio MCP server, and the environment
// entries it needs for it.
struct StdioLaunchPlan {
    QString program;
    QStringList arguments;
    // KEY=VALUE entries to add on top of the system environment (a PATH that
    // reaches the host's binaries when the server runs on the host).
    QStringList environment;
    // True when the server runs on the host through flatpak-spawn.
    bool viaHost = false;
    // Non-empty when the server cannot be started at all.
    QString error;
};

// Whether okapi runs inside a Flatpak sandbox.
[[nodiscard]] bool isFlatpakSandbox();

// Resolves an executable the same way QProcess does: an absolute path is
// returned when it points to an executable file, a bare name is looked up in
// the search path and an empty string means "not found".
using ExecutableFinder = std::function<QString(const QString &)>;

// Resolves the configured stdio command into the process okapi starts.
//
// Inside a Flatpak sandbox the runtime replaces the host's filesystem, so host
// programs such as julia or npx are not present and QProcess fails with
// execve(ENOENT). A command that is not available inside the sandbox is
// therefore started on the host through `flatpak-spawn --host`, which forwards
// stdin/stdout/stderr, the exit status and the configured environment
// variables. Commands the sandbox provides (bundled interpreters) keep running
// as direct children, and a command that already goes through flatpak-spawn is
// not wrapped a second time.
[[nodiscard]] StdioLaunchPlan planStdioLaunch(const QString &command, const QStringList &arguments,
                                              bool sandboxed,
                                              const ExecutableFinder &findExecutable);

// Same as above for the running system, using QStandardPaths::findExecutable().
[[nodiscard]] StdioLaunchPlan planStdioLaunch(const QString &command, const QStringList &arguments);

} // namespace okapi
