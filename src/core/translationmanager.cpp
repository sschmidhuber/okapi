#include "core/translationmanager.h"

#include "core/uisettings.h"

#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>

namespace okapi {

TranslationManager::TranslationManager(QCoreApplication &app) : m_app(&app) {}

QString TranslationManager::effectiveLanguage(const QString &configuredLanguage) {
    const QString explicitLanguage = UiSettings::normalizedLanguage(configuredLanguage);
    if (!explicitLanguage.isEmpty())
        return explicitLanguage;
    return UiSettings::normalizedLanguage(QLocale::system().name());
}

bool TranslationManager::load(const QString &configuredLanguage) {
    m_app->removeTranslator(&m_appTranslator);
    m_app->removeTranslator(&m_qtTranslator);

    const QString language = effectiveLanguage(configuredLanguage);
    if (language.isEmpty())
        return true;

    const QLocale locale(language);
    QLocale::setDefault(locale);
    if (m_qtTranslator.load(locale, QStringLiteral("qtbase"), QStringLiteral("_"),
                            QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
        m_app->installTranslator(&m_qtTranslator);
    }
    if (language == QLatin1String("en"))
        return true;

    const QString path = QStringLiteral(":/i18n/okapi_%1.qm").arg(language);
    if (!m_appTranslator.load(path))
        return false;
    m_app->installTranslator(&m_appTranslator);
    return true;
}

} // namespace okapi
