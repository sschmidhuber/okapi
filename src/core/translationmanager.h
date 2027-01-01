#pragma once

#include <QTranslator>

namespace okapi {

class TranslationManager {
public:
    bool load(const QString &configuredLanguage);
    [[nodiscard]] static QString effectiveLanguage(const QString &configuredLanguage);

private:
    QTranslator m_qtTranslator;
    QTranslator m_appTranslator;
};

} // namespace okapi
