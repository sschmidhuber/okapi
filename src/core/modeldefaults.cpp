#include "core/modeldefaults.h"

namespace okapi {

namespace {

constexpr auto kDefaultKey = "defaults/default";
constexpr auto kCliKey = "defaults/cli";
constexpr auto kCheapKey = "defaults/cheap";

ModelDefault readDefault(const QSettings &settings, const QString &prefix) {
    ModelDefault value;
    value.backendId = settings.value(prefix + QStringLiteral("/backend")).toString();
    value.model = settings.value(prefix + QStringLiteral("/model")).toString();
    return value;
}

void writeDefault(QSettings &settings, const QString &prefix, const ModelDefault &value) {
    settings.setValue(prefix + QStringLiteral("/backend"), value.backendId);
    settings.setValue(prefix + QStringLiteral("/model"), value.model);
}

} // namespace

void ModelDefaults::load(QSettings &settings) {
    // Remember the path/format so save() can persist without a caller-owned
    // QSettings (which is frequently stack-local, see UiSettings).
    m_persistPath = settings.fileName();
    m_persistFormat = settings.format();
    m_default = readDefault(settings, QString::fromLatin1(kDefaultKey));
    m_cli = readDefault(settings, QString::fromLatin1(kCliKey));
    m_cheap = readDefault(settings, QString::fromLatin1(kCheapKey));
}

void ModelDefaults::save(QSettings &settings) const {
    writeDefault(settings, QString::fromLatin1(kDefaultKey), m_default);
    writeDefault(settings, QString::fromLatin1(kCliKey), m_cli);
    writeDefault(settings, QString::fromLatin1(kCheapKey), m_cheap);
}

void ModelDefaults::save() const {
    if (m_persistPath.isEmpty())
        return;
    QSettings settings(m_persistPath, m_persistFormat);
    save(settings);
}

} // namespace okapi
