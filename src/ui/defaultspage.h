#pragma once

#include "core/modeldefaults.h"

#include <QWidget>
#include <memory>

namespace Ui {
class DefaultsPage;
}

class QComboBox;

namespace okapi {

class BackendRegistry;
class ModelDefaults;

// Settings page "Defaults" (Settings > Models > Defaults): picks the default
// model for new GUI chats, the default model for the command line interface
// and a cheap model for internal simple tasks. Each entry is a backend combo
// plus an editable model combo (free text allowed). Changes apply immediately
// and are persisted to okapi.conf.
class DefaultsPage : public QWidget {
    Q_OBJECT

public:
    ~DefaultsPage() override;

    explicit DefaultsPage(BackendRegistry *registry, ModelDefaults *defaults,
                          QWidget *parent = nullptr);

private:
    struct Row {
        QComboBox *backendCombo = nullptr;
        QComboBox *modelCombo = nullptr;
    };

    void populateBackendCombos();
    void loadIntoForm();
    void saveFromForm();
    void refillModelSuggestions(const Row &row);
    [[nodiscard]] static ModelDefault rowValue(const Row &row);
    static void setRowValue(const Row &row, const ModelDefault &value);

    std::unique_ptr<Ui::DefaultsPage> m_ui;
    BackendRegistry *m_registry;
    ModelDefaults *m_defaults;
    Row m_defaultRow;
    Row m_cliRow;
    Row m_cheapRow;
    bool m_loading = false;
};

} // namespace okapi
