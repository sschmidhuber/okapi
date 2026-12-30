#include "core/builtinsettings.h"

#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

namespace okapi {

namespace {

constexpr auto kAssistantEnabledKey = "builtin/assistantEnabled";
constexpr auto kTimeEnabledKey = "builtin/timeEnabled";
constexpr auto kMathEnabledKey = "builtin/mathEnabled";
constexpr auto kFollowUpEnabledKey = "builtin/followUpEnabled";
constexpr auto kReadFilesEnabledKey = "builtin/readFilesEnabled";
constexpr auto kOpenFilesEnabledKey = "builtin/openFilesEnabled";
constexpr auto kWriteFilesEnabledKey = "builtin/writeFilesEnabled";
constexpr auto kDeleteFilesEnabledKey = "builtin/deleteFilesEnabled";
constexpr auto kSearchEnabledKey = "builtin/searchEnabled";
constexpr auto kReadDirectoriesKey = "builtin/readDirectories";
constexpr auto kReadWriteDirectoriesKey = "builtin/readWriteDirectories";
constexpr auto kOpenUrlsEnabledKey = "builtin/openUrlsEnabled";
constexpr auto kClickingEnabledKey = "builtin/clickingEnabled";
constexpr auto kFormsEnabledKey = "builtin/formsEnabled";
constexpr auto kDownloadsEnabledKey = "builtin/downloadsEnabled";
constexpr auto kTabManagementEnabledKey = "builtin/tabManagementEnabled";
constexpr auto kShowBrowserEnabledKey = "builtin/showBrowserEnabled";
constexpr auto kDownloadDirectoryKey = "builtin/downloadDirectory";

QString defaultOkapiFilesDirectory() {
    QString dataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    if (dataDirectory.isEmpty()) {
        dataDirectory = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
                        QStringLiteral("/okapi");
    }
    if (dataDirectory.isEmpty())
        dataDirectory = QDir::homePath() + QStringLiteral("/.local/share/okapi");
    return QDir(dataDirectory).filePath(QStringLiteral("files"));
}

QString defaultDownloadDirectory() {
    const QString location = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    return location.isEmpty() ? defaultOkapiFilesDirectory() : QDir::cleanPath(location);
}

QStringList defaultReadDirectories() {
    return {QDir::homePath()};
}

QStringList defaultReadWriteDirectories() {
    QStringList directories{defaultOkapiFilesDirectory()};
    const QString downloads = defaultDownloadDirectory();
    if (!directories.contains(downloads))
        directories.append(downloads);
    return directories;
}

QString normalizedDirectory(const QString &directory) {
    const QString trimmed = directory.trimmed();
    if (trimmed.isEmpty() || !QFileInfo(trimmed).isAbsolute())
        return {};
    return QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
}

QStringList normalizedDirectories(const QStringList &directories) {
    QStringList normalized;
    for (const QString &directory : directories) {
        const QString path = normalizedDirectory(directory);
        if (!path.isEmpty() && !normalized.contains(path))
            normalized.append(path);
    }
    return normalized;
}

} // namespace

BuiltinSettings::BuiltinSettings(QObject *parent)
    : QObject(parent), m_readDirectories(defaultReadDirectories()),
      m_readWriteDirectories(defaultReadWriteDirectories()),
      m_downloadDirectory(defaultDownloadDirectory()) {}

void BuiltinSettings::setAssistantEnabled(bool enabled) {
    if (m_assistantEnabled == enabled)
        return;
    m_assistantEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setTimeEnabled(bool enabled) {
    if (m_timeEnabled == enabled)
        return;
    m_timeEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setMathEnabled(bool enabled) {
    if (m_mathEnabled == enabled)
        return;
    m_mathEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setFollowUpEnabled(bool enabled) {
    if (m_followUpEnabled == enabled)
        return;
    m_followUpEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setReadFilesEnabled(bool enabled) {
    if (m_readFilesEnabled == enabled)
        return;
    m_readFilesEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setOpenFilesEnabled(bool enabled) {
    if (m_openFilesEnabled == enabled)
        return;
    m_openFilesEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setWriteFilesEnabled(bool enabled) {
    if (m_writeFilesEnabled == enabled)
        return;
    m_writeFilesEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setDeleteFilesEnabled(bool enabled) {
    if (m_deleteFilesEnabled == enabled)
        return;
    m_deleteFilesEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setSearchEnabled(bool enabled) {
    if (m_searchEnabled == enabled)
        return;
    m_searchEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setReadDirectories(const QStringList &directories) {
    const QStringList normalized = normalizedDirectories(directories);
    if (m_readDirectories == normalized)
        return;
    m_readDirectories = normalized;
    save();
    emit changed();
}

void BuiltinSettings::setReadWriteDirectories(const QStringList &directories) {
    const QStringList normalized = normalizedDirectories(directories);
    if (m_readWriteDirectories == normalized)
        return;
    m_readWriteDirectories = normalized;
    save();
    emit changed();
}

void BuiltinSettings::setOpenUrlsEnabled(bool enabled) {
    if (m_openUrlsEnabled == enabled)
        return;
    m_openUrlsEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setClickingEnabled(bool enabled) {
    if (m_clickingEnabled == enabled)
        return;
    m_clickingEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setFormsEnabled(bool enabled) {
    if (m_formsEnabled == enabled)
        return;
    m_formsEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setDownloadsEnabled(bool enabled) {
    if (m_downloadsEnabled == enabled)
        return;
    m_downloadsEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setTabManagementEnabled(bool enabled) {
    if (m_tabManagementEnabled == enabled)
        return;
    m_tabManagementEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setShowBrowserEnabled(bool enabled) {
    if (m_showBrowserEnabled == enabled)
        return;
    m_showBrowserEnabled = enabled;
    save();
    emit changed();
}

void BuiltinSettings::setDownloadDirectory(const QString &directory) {
    const QString normalized = normalizedDirectory(directory);
    const QString cleaned = normalized.isEmpty() ? defaultDownloadDirectory() : normalized;
    if (m_downloadDirectory == cleaned)
        return;
    m_downloadDirectory = cleaned;
    save();
    emit changed();
}

void BuiltinSettings::load(QSettings &settings) {
    m_assistantEnabled = settings.value(QString::fromLatin1(kAssistantEnabledKey), false).toBool();
    m_timeEnabled = settings.value(QString::fromLatin1(kTimeEnabledKey), true).toBool();
    m_mathEnabled = settings.value(QString::fromLatin1(kMathEnabledKey), true).toBool();
    m_followUpEnabled = settings.value(QString::fromLatin1(kFollowUpEnabledKey), true).toBool();
    m_readFilesEnabled = settings.value(QString::fromLatin1(kReadFilesEnabledKey), false).toBool();
    m_openFilesEnabled = settings.value(QString::fromLatin1(kOpenFilesEnabledKey), false).toBool();
    m_writeFilesEnabled =
        settings.value(QString::fromLatin1(kWriteFilesEnabledKey), false).toBool();
    m_deleteFilesEnabled =
        settings.value(QString::fromLatin1(kDeleteFilesEnabledKey), false).toBool();
    m_searchEnabled = settings.value(QString::fromLatin1(kSearchEnabledKey), true).toBool();
    m_readDirectories = normalizedDirectories(
        settings.value(QString::fromLatin1(kReadDirectoriesKey), defaultReadDirectories())
            .toStringList());
    m_readWriteDirectories = normalizedDirectories(
        settings.value(QString::fromLatin1(kReadWriteDirectoriesKey), defaultReadWriteDirectories())
            .toStringList());
    m_openUrlsEnabled = settings.value(QString::fromLatin1(kOpenUrlsEnabledKey), true).toBool();
    m_clickingEnabled = settings.value(QString::fromLatin1(kClickingEnabledKey), true).toBool();
    m_formsEnabled = settings.value(QString::fromLatin1(kFormsEnabledKey), true).toBool();
    m_downloadsEnabled = settings.value(QString::fromLatin1(kDownloadsEnabledKey), true).toBool();
    m_tabManagementEnabled =
        settings.value(QString::fromLatin1(kTabManagementEnabledKey), true).toBool();
    m_showBrowserEnabled =
        settings.value(QString::fromLatin1(kShowBrowserEnabledKey), true).toBool();
    const QString downloadDirectory = normalizedDirectory(
        settings.value(QString::fromLatin1(kDownloadDirectoryKey), defaultDownloadDirectory())
            .toString());
    m_downloadDirectory =
        downloadDirectory.isEmpty() ? defaultDownloadDirectory() : downloadDirectory;
    m_persistPath = settings.fileName();
    m_persistFormat = settings.format();
    emit changed();
}

void BuiltinSettings::save(QSettings &settings) const {
    settings.setValue(QString::fromLatin1(kAssistantEnabledKey), m_assistantEnabled);
    settings.setValue(QString::fromLatin1(kTimeEnabledKey), m_timeEnabled);
    settings.setValue(QString::fromLatin1(kMathEnabledKey), m_mathEnabled);
    settings.setValue(QString::fromLatin1(kFollowUpEnabledKey), m_followUpEnabled);
    settings.setValue(QString::fromLatin1(kReadFilesEnabledKey), m_readFilesEnabled);
    settings.setValue(QString::fromLatin1(kOpenFilesEnabledKey), m_openFilesEnabled);
    settings.setValue(QString::fromLatin1(kWriteFilesEnabledKey), m_writeFilesEnabled);
    settings.setValue(QString::fromLatin1(kDeleteFilesEnabledKey), m_deleteFilesEnabled);
    settings.setValue(QString::fromLatin1(kSearchEnabledKey), m_searchEnabled);
    settings.setValue(QString::fromLatin1(kReadDirectoriesKey), m_readDirectories);
    settings.setValue(QString::fromLatin1(kReadWriteDirectoriesKey), m_readWriteDirectories);
    settings.setValue(QString::fromLatin1(kOpenUrlsEnabledKey), m_openUrlsEnabled);
    settings.setValue(QString::fromLatin1(kClickingEnabledKey), m_clickingEnabled);
    settings.setValue(QString::fromLatin1(kFormsEnabledKey), m_formsEnabled);
    settings.setValue(QString::fromLatin1(kDownloadsEnabledKey), m_downloadsEnabled);
    settings.setValue(QString::fromLatin1(kTabManagementEnabledKey), m_tabManagementEnabled);
    settings.setValue(QString::fromLatin1(kShowBrowserEnabledKey), m_showBrowserEnabled);
    settings.setValue(QString::fromLatin1(kDownloadDirectoryKey), m_downloadDirectory);
}

void BuiltinSettings::save() const {
    if (m_persistPath.isEmpty())
        return;
    QSettings settings(m_persistPath, m_persistFormat);
    save(settings);
}

} // namespace okapi
