#pragma once

#include <QTranslator>

class QCoreApplication;

namespace okapi {

class TranslationManager {
public:
    explicit TranslationManager(QCoreApplication &app);

    bool load(const QString &configuredLanguage);
    [[nodiscard]] static QString effectiveLanguage(const QString &configuredLanguage);

private:
    QCoreApplication *m_app;
    QTranslator m_qtTranslator;
    QTranslator m_appTranslator;
};

} // namespace okapi
