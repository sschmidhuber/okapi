#include "core/builtinsettings.h"

#include <QDir>
#include <QStandardPaths>

namespace okapi {

namespace {

constexpr auto kAssistantEnabledKey = "builtin/assistantEnabled";
constexpr auto kTimeEnabledKey = "builtin/timeEnabled";
constexpr auto kFollowUpEnabledKey = "builtin/followUpEnabled";
constexpr auto kOpenUrlsEnabledKey = "builtin/openUrlsEnabled";
constexpr auto kClickingEnabledKey = "builtin/clickingEnabled";
constexpr auto kFormsEnabledKey = "builtin/formsEnabled";
constexpr auto kDownloadsEnabledKey = "builtin/downloadsEnabled";
constexpr auto kTabManagementEnabledKey = "builtin/tabManagementEnabled";
constexpr auto kShowBrowserEnabledKey = "builtin/showBrowserEnabled";
constexpr auto kDownloadDirectoryKey = "builtin/downloadDirectory";

QString defaultDownloadDirectory() {
    const QString location = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    return location.isEmpty() ? QDir::homePath() : location;
}

} // namespace

BuiltinSettings::BuiltinSettings(QObject *parent)
    : QObject(parent), m_downloadDirectory(defaultDownloadDirectory()) {}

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

void BuiltinSettings::setFollowUpEnabled(bool enabled) {
    if (m_followUpEnabled == enabled)
        return;
    m_followUpEnabled = enabled;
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
    const QString cleaned = directory.trimmed().isEmpty() ? defaultDownloadDirectory()
                                                          : QDir::cleanPath(directory.trimmed());
    if (m_downloadDirectory == cleaned)
        return;
    m_downloadDirectory = cleaned;
    save();
    emit changed();
}

void BuiltinSettings::load(QSettings &settings) {
    m_assistantEnabled = settings.value(QString::fromLatin1(kAssistantEnabledKey), false).toBool();
    m_timeEnabled = settings.value(QString::fromLatin1(kTimeEnabledKey), true).toBool();
    m_followUpEnabled = settings.value(QString::fromLatin1(kFollowUpEnabledKey), true).toBool();
    m_openUrlsEnabled = settings.value(QString::fromLatin1(kOpenUrlsEnabledKey), true).toBool();
    m_clickingEnabled = settings.value(QString::fromLatin1(kClickingEnabledKey), true).toBool();
    m_formsEnabled = settings.value(QString::fromLatin1(kFormsEnabledKey), true).toBool();
    m_downloadsEnabled = settings.value(QString::fromLatin1(kDownloadsEnabledKey), true).toBool();
    m_tabManagementEnabled =
        settings.value(QString::fromLatin1(kTabManagementEnabledKey), true).toBool();
    m_showBrowserEnabled =
        settings.value(QString::fromLatin1(kShowBrowserEnabledKey), true).toBool();
    m_downloadDirectory =
        settings.value(QString::fromLatin1(kDownloadDirectoryKey), defaultDownloadDirectory())
            .toString();
    m_persistPath = settings.fileName();
    m_persistFormat = settings.format();
    emit changed();
}

void BuiltinSettings::save(QSettings &settings) const {
    settings.setValue(QString::fromLatin1(kAssistantEnabledKey), m_assistantEnabled);
    settings.setValue(QString::fromLatin1(kTimeEnabledKey), m_timeEnabled);
    settings.setValue(QString::fromLatin1(kFollowUpEnabledKey), m_followUpEnabled);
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
