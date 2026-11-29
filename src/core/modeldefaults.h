#pragma once

#include <QSettings>
#include <QString>
#include <utility>

namespace okapi {

// One configured default model: a backend id (QUuid string) plus a model
// name. An empty model means "not set".
struct ModelDefault {
    QString backendId;
    QString model;

    [[nodiscard]] bool isSet() const { return !model.trimmed().isEmpty(); }
};

// The user-configurable default models (Settings > Models > Defaults): the
// default for new chats in the GUI, the default used by the command line
// interface when no -m/--model is given, and a cheap model for simple tasks
// without direct user interaction (only used when set). Persisted in
// okapi.conf, shared by GUI and CLI.
class ModelDefaults {
public:
    void load(QSettings &settings);
    void save(QSettings &settings) const;
    // Persists to the path/format remembered by load() (no-op when load()
    // was never called, e.g. in tests with a default-constructed object).
    void save() const;

    [[nodiscard]] ModelDefault defaultModel() const { return m_default; }
    [[nodiscard]] ModelDefault cliDefault() const { return m_cli; }
    [[nodiscard]] ModelDefault cheapDefault() const { return m_cheap; }

    void setDefaultModel(ModelDefault value) { m_default = std::move(value); }
    void setCliDefault(ModelDefault value) { m_cli = std::move(value); }
    void setCheapDefault(ModelDefault value) { m_cheap = std::move(value); }

private:
    ModelDefault m_default;
    ModelDefault m_cli;
    ModelDefault m_cheap;
    QString m_persistPath;
    QSettings::Format m_persistFormat = QSettings::IniFormat;
};

} // namespace okapi
