#include "core/builtinsettings.h"

#include <QDir>
#include <QStandardPaths>

namespace okapi {

namespace {

constexpr auto kAssistantEnabledKey = "builtin/assistantEnabled";
constexpr auto kBrowserVisibleKey = "builtin/browserVisible";
constexpr auto kOpenUrlsEnabledKey = "builtin/openUrlsEnabled";
constexpr auto kClickingEnabledKey = "builtin/clickingEnabled";
constexpr auto kFormsEnabledKey = "builtin/formsEnabled";
constexpr auto kDownloadsEnabledKey = "builtin/downloadsEnabled";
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

void BuiltinSettings::setBrowserVisible(bool visible) {
    if (m_browserVisible == visible)
        return;
    m_browserVisible = visible;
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
    m_browserVisible = settings.value(QString::fromLatin1(kBrowserVisibleKey), false).toBool();
    m_openUrlsEnabled = settings.value(QString::fromLatin1(kOpenUrlsEnabledKey), true).toBool();
    m_clickingEnabled = settings.value(QString::fromLatin1(kClickingEnabledKey), true).toBool();
    m_formsEnabled = settings.value(QString::fromLatin1(kFormsEnabledKey), true).toBool();
    m_downloadsEnabled = settings.value(QString::fromLatin1(kDownloadsEnabledKey), true).toBool();
    m_downloadDirectory =
        settings.value(QString::fromLatin1(kDownloadDirectoryKey), defaultDownloadDirectory())
            .toString();
    m_persistPath = settings.fileName();
    m_persistFormat = settings.format();
    emit changed();
}

void BuiltinSettings::save(QSettings &settings) const {
    settings.setValue(QString::fromLatin1(kAssistantEnabledKey), m_assistantEnabled);
    settings.setValue(QString::fromLatin1(kBrowserVisibleKey), m_browserVisible);
    settings.setValue(QString::fromLatin1(kOpenUrlsEnabledKey), m_openUrlsEnabled);
    settings.setValue(QString::fromLatin1(kClickingEnabledKey), m_clickingEnabled);
    settings.setValue(QString::fromLatin1(kFormsEnabledKey), m_formsEnabled);
    settings.setValue(QString::fromLatin1(kDownloadsEnabledKey), m_downloadsEnabled);
    settings.setValue(QString::fromLatin1(kDownloadDirectoryKey), m_downloadDirectory);
}

void BuiltinSettings::save() const {
    if (m_persistPath.isEmpty())
        return;
    QSettings settings(m_persistPath, m_persistFormat);
    save(settings);
}

} // namespace okapi
