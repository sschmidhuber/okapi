#include "core/mcplaunch.h"

#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QStandardPaths>

namespace okapi {

namespace {

QString executableName(const QString &command) {
    return QFileInfo(command).fileName();
}

// Search path for a server started on the host. The sandbox PATH points at
// runtime directories the host does not have, so the host launch gets the
// usual system directories plus the per-user ones (pipx, npm, juliaup). A
// PATH set in the server configuration overrides it.
QString hostSearchPath() {
    const QString home = QDir::homePath();
    return QStringList{
        home + QStringLiteral("/.local/bin"),
        home + QStringLiteral("/bin"),
        QStringLiteral("/usr/local/bin"),
        QStringLiteral("/usr/bin"),
        QStringLiteral("/bin"),
        QStringLiteral("/usr/local/sbin"),
        QStringLiteral("/usr/sbin"),
        QStringLiteral("/sbin"),
    }
        .join(QLatin1Char(':'));
}

} // namespace

bool isFlatpakSandbox() {
    return QFileInfo::exists(QString::fromLatin1(kFlatpakInfoFile));
}

StdioLaunchPlan planStdioLaunch(const QString &command, const QStringList &arguments,
                                bool sandboxed, const ExecutableFinder &findExecutable) {
    StdioLaunchPlan plan;
    plan.program = command;
    plan.arguments = arguments;
    if (!sandboxed)
        return plan;
    // Commands the sandbox itself provides run as direct children.
    if (!command.trimmed().isEmpty() && !findExecutable(command).isEmpty())
        return plan;
    // A command that already runs through flatpak-spawn is not wrapped twice;
    // this is how a configuration can bypass the wrapping on purpose.
    if (executableName(command.trimmed()) == QLatin1String(kFlatpakSpawnCommand))
        return plan;
    const QString spawn = findExecutable(QString::fromLatin1(kFlatpakSpawnCommand));
    if (spawn.isEmpty()) {
        plan.error =
            QObject::tr("The command \"%1\" is not available inside the Flatpak sandbox, and "
                        "flatpak-spawn was not found to start it on the host.")
                .arg(command);
        return plan;
    }
    plan.program = spawn;
    plan.arguments = QStringList{QStringLiteral("--host"), command} + arguments;
    plan.environment = QStringList{QStringLiteral("PATH=") + hostSearchPath()};
    plan.viaHost = true;
    return plan;
}

StdioLaunchPlan planStdioLaunch(const QString &command, const QStringList &arguments) {
    return planStdioLaunch(command, arguments, isFlatpakSandbox(), [](const QString &name) {
        return QStandardPaths::findExecutable(name);
    });
}

} // namespace okapi
