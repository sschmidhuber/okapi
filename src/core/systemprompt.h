#pragma once

#include <QDateTime>
#include <QString>

class QSettings;

namespace okapi {

class BuiltinSettings;

// Stores the user-configurable system prompt template and substitutes the
// dynamic fields {{date}}, {{language}}, {{os}} and {{file_permissions}} in it.
class SystemPrompt {
public:
    static QString defaultTemplate();
    // Replaces the dynamic fields (case-insensitive): {{date}} from \p now in
    // the system locale, {{language}} from the system locale, {{os}} from
    // QSysInfo, and {{file_permissions}} from \p builtinSettings.
    static QString substitute(const QString &templ,
                              const QDateTime &now = QDateTime::currentDateTime(),
                              const BuiltinSettings *builtinSettings = nullptr);

    void setBuiltinSettings(const BuiltinSettings *settings) { m_builtinSettings = settings; }
    void load(QSettings &settings);
    void save(QSettings &settings) const;

    [[nodiscard]] QString text() const { return m_text; }
    void setText(const QString &text) { m_text = text; }
    // The template with all dynamic fields substituted for right now.
    [[nodiscard]] QString substituted() const {
        return substitute(m_text, QDateTime::currentDateTime(), m_builtinSettings);
    }
    [[nodiscard]] QString substituted(const QString &templ) const {
        return substitute(templ, QDateTime::currentDateTime(), m_builtinSettings);
    }

private:
    QString m_text;
    const BuiltinSettings *m_builtinSettings = nullptr;
};

} // namespace okapi
