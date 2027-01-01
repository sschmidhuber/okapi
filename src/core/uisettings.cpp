#include "core/uisettings.h"

#include <algorithm>

namespace okapi {

namespace {

constexpr auto kShowThroughputKey = "ui/showThroughput";
constexpr auto kComposerHeightKey = "ui/composerHeight";
constexpr auto kThemeKey = "ui/theme";
constexpr auto kLanguageKey = "ui/language";
constexpr auto kSidebarVisibleKey = "ui/sidebarVisible";

} // namespace

UiSettings::UiSettings(QObject *parent) : QObject(parent) {}

void UiSettings::setShowThroughput(bool enabled) {
    if (m_showThroughput == enabled)
        return;
    m_showThroughput = enabled;
    save();
    emit changed();
}

void UiSettings::setComposerHeight(int height) {
    const int clamped = std::clamp(height, kMinComposerHeight, kMaxComposerHeight);
    if (m_composerHeight == clamped)
        return;
    m_composerHeight = clamped;
    save();
    emit changed();
}

QString UiSettings::themeKey(UiSettings::Theme theme) {
    switch (theme) {
    case UiSettings::Theme::Auto:
        return QStringLiteral("auto");
    case UiSettings::Theme::Light:
        return QStringLiteral("light");
    case UiSettings::Theme::Dark:
        return QStringLiteral("dark");
    }
    return QStringLiteral("auto");
}

UiSettings::Theme UiSettings::themeFromString(const QString &key) {
    if (key == QLatin1String("light"))
        return UiSettings::Theme::Light;
    if (key == QLatin1String("dark"))
        return UiSettings::Theme::Dark;
    return UiSettings::Theme::Auto;
}

const QStringList &UiSettings::supportedLanguages() {
    static const QStringList languages{
        QStringLiteral("en"),    QStringLiteral("de"), QStringLiteral("fr"), QStringLiteral("es"),
        QStringLiteral("zh_CN"), QStringLiteral("ja"), QStringLiteral("hi"), QStringLiteral("pt"),
        QStringLiteral("it"),    QStringLiteral("nl"), QStringLiteral("hr"), QStringLiteral("tr"),
    };
    return languages;
}

QString UiSettings::normalizedLanguage(const QString &language) {
    QString normalized = language.trimmed();
    if (normalized.isEmpty() || normalized.compare(QLatin1String("auto"), Qt::CaseInsensitive) == 0)
        return {};
    normalized.replace(QLatin1Char('-'), QLatin1Char('_'));
    const QString code = normalized.section(QLatin1Char('_'), 0, 0).toLower();
    if (code == QLatin1String("zh"))
        return QStringLiteral("zh_CN");
    if (supportedLanguages().contains(code))
        return code;
    return {};
}

QString UiSettings::nativeLanguageName(const QString &language) {
    const QString normalized = normalizedLanguage(language);
    if (normalized == QLatin1String("en"))
        return QStringLiteral("English");
    if (normalized == QLatin1String("de"))
        return QStringLiteral("Deutsch");
    if (normalized == QLatin1String("fr"))
        return QStringLiteral("Français");
    if (normalized == QLatin1String("es"))
        return QStringLiteral("Español");
    if (normalized == QLatin1String("zh_CN"))
        return QStringLiteral("中文 (Simplified)");
    if (normalized == QLatin1String("ja"))
        return QStringLiteral("日本語");
    if (normalized == QLatin1String("hi"))
        return QStringLiteral("हिन्दी");
    if (normalized == QLatin1String("pt"))
        return QStringLiteral("Português");
    if (normalized == QLatin1String("it"))
        return QStringLiteral("Italiano");
    if (normalized == QLatin1String("nl"))
        return QStringLiteral("Nederlands");
    if (normalized == QLatin1String("hr"))
        return QStringLiteral("Hrvatski");
    if (normalized == QLatin1String("tr"))
        return QStringLiteral("Türkçe");
    return {};
}

void UiSettings::setLanguage(const QString &language) {
    const QString normalized = normalizedLanguage(language);
    if (m_language == normalized)
        return;
    m_language = normalized;
    save();
    emit changed();
}

void UiSettings::setTheme(UiSettings::Theme theme) {
    if (m_theme == theme)
        return;
    m_theme = theme;
    save();
    emit changed();
}

void UiSettings::setSidebarVisible(bool visible) {
    if (m_sidebarVisible == visible)
        return;
    m_sidebarVisible = visible;
    save();
    emit changed();
}

void UiSettings::load(QSettings &settings) {
    m_showThroughput = settings.value(QString::fromLatin1(kShowThroughputKey), false).toBool();
    m_composerHeight = std::clamp(
        settings.value(QString::fromLatin1(kComposerHeightKey), m_composerHeight).toInt(),
        kMinComposerHeight, kMaxComposerHeight);
    m_theme = themeFromString(
        settings.value(QString::fromLatin1(kThemeKey), themeKey(m_theme)).toString());
    m_language = normalizedLanguage(
        settings.value(QString::fromLatin1(kLanguageKey), m_language).toString());
    m_sidebarVisible = settings.value(QString::fromLatin1(kSidebarVisibleKey), true).toBool();
    // Persist through a fresh QSettings created from the path/format: the
    // caller's object is frequently stack-local (MainWindow opens one per
    // load), so keeping a pointer to it would dangle on save().
    m_persistPath = settings.fileName();
    m_persistFormat = settings.format();
    emit changed();
}

void UiSettings::save(QSettings &settings) const {
    settings.setValue(QString::fromLatin1(kShowThroughputKey), m_showThroughput);
    settings.setValue(QString::fromLatin1(kComposerHeightKey), m_composerHeight);
    settings.setValue(QString::fromLatin1(kThemeKey), themeKey(m_theme));
    settings.setValue(QString::fromLatin1(kLanguageKey), m_language);
    settings.setValue(QString::fromLatin1(kSidebarVisibleKey), m_sidebarVisible);
}

void UiSettings::save() const {
    if (m_persistPath.isEmpty())
        return;
    QSettings settings(m_persistPath, m_persistFormat);
    save(settings);
}

} // namespace okapi
