#pragma once

#include <QObject>
#include <QSettings>
#include <QString>
#include <QStringList>

namespace okapi {

class BuiltinSettings : public QObject {
    Q_OBJECT

public:
    explicit BuiltinSettings(QObject *parent = nullptr);

    [[nodiscard]] bool assistantEnabled() const { return m_assistantEnabled; }
    void setAssistantEnabled(bool enabled);

    [[nodiscard]] bool timeEnabled() const { return m_timeEnabled; }
    void setTimeEnabled(bool enabled);

    [[nodiscard]] bool mathEnabled() const { return m_mathEnabled; }
    void setMathEnabled(bool enabled);

    [[nodiscard]] bool followUpEnabled() const { return m_followUpEnabled; }
    void setFollowUpEnabled(bool enabled);

    [[nodiscard]] bool readFilesEnabled() const { return m_readFilesEnabled; }
    void setReadFilesEnabled(bool enabled);

    [[nodiscard]] bool openFilesEnabled() const { return m_openFilesEnabled; }
    void setOpenFilesEnabled(bool enabled);

    [[nodiscard]] bool writeFilesEnabled() const { return m_writeFilesEnabled; }
    void setWriteFilesEnabled(bool enabled);

    [[nodiscard]] bool deleteFilesEnabled() const { return m_deleteFilesEnabled; }
    void setDeleteFilesEnabled(bool enabled);

    [[nodiscard]] bool searchEnabled() const { return m_searchEnabled; }
    void setSearchEnabled(bool enabled);

    [[nodiscard]] QStringList readDirectories() const { return m_readDirectories; }
    void setReadDirectories(const QStringList &directories);

    [[nodiscard]] QStringList readWriteDirectories() const { return m_readWriteDirectories; }
    void setReadWriteDirectories(const QStringList &directories);

    [[nodiscard]] bool openUrlsEnabled() const { return m_openUrlsEnabled; }
    void setOpenUrlsEnabled(bool enabled);

    [[nodiscard]] bool clickingEnabled() const { return m_clickingEnabled; }
    void setClickingEnabled(bool enabled);

    [[nodiscard]] bool formsEnabled() const { return m_formsEnabled; }
    void setFormsEnabled(bool enabled);

    [[nodiscard]] bool downloadsEnabled() const { return m_downloadsEnabled; }
    void setDownloadsEnabled(bool enabled);

    [[nodiscard]] bool tabManagementEnabled() const { return m_tabManagementEnabled; }
    void setTabManagementEnabled(bool enabled);

    [[nodiscard]] bool showBrowserEnabled() const { return m_showBrowserEnabled; }
    void setShowBrowserEnabled(bool enabled);

    [[nodiscard]] QString downloadDirectory() const { return m_downloadDirectory; }
    void setDownloadDirectory(const QString &directory);

    void load(QSettings &settings);
    void save(QSettings &settings) const;
    void save() const;

signals:
    void changed();

private:
    bool m_assistantEnabled = false;
    bool m_timeEnabled = true;
    bool m_mathEnabled = true;
    bool m_followUpEnabled = true;
    bool m_readFilesEnabled = false;
    bool m_openFilesEnabled = false;
    bool m_writeFilesEnabled = false;
    bool m_deleteFilesEnabled = false;
    bool m_searchEnabled = true;
    bool m_openUrlsEnabled = true;
    bool m_clickingEnabled = true;
    bool m_formsEnabled = true;
    bool m_downloadsEnabled = true;
    bool m_tabManagementEnabled = true;
    bool m_showBrowserEnabled = true;
    QStringList m_readDirectories;
    QStringList m_readWriteDirectories;
    QString m_downloadDirectory;
    QString m_persistPath;
    QSettings::Format m_persistFormat = QSettings::IniFormat;
};

} // namespace okapi
