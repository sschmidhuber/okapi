#pragma once

#include <QDir>
#include <QStandardPaths>
#include <QString>

namespace okapi {

// SQLite chat database shared by the GUI and the command line interface, so
// chats started with `okapi "..."` show up in the sidebar and vice versa.
[[nodiscard]] inline QString defaultDatabasePath() {
    const QString dataDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (!QDir().mkpath(dataDir))
        return QStringLiteral("okapi.sqlite");
    return dataDir + QStringLiteral("/okapi.sqlite");
}

// INI file with the QSettings-based configuration (system prompt, last used
// model per backend, ...), shared by GUI and CLI.
[[nodiscard]] inline QString defaultConfigPath() {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    return configDir + QStringLiteral("/okapi.conf");
}

} // namespace okapi
