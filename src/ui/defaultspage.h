#pragma once

#include "core/modeldefaults.h"

#include <QHash>
#include <QStringList>
#include <QWidget>
#include <memory>

namespace Ui {
class DefaultsPage;
}

class QPushButton;

namespace okapi {

class BackendRegistry;
class ModelPickerButton;

// Settings page "Defaults" (Settings > Models > Defaults): picks the default
// model for new GUI chats, the default model for the command line interface
// and a cheap model for internal simple tasks. Each entry uses the shared
// ModelPickerButton (backend + model menu) plus a Clear button to unset it.
// Changes apply immediately and are persisted to okapi.conf.
class DefaultsPage : public QWidget {
    Q_OBJECT

public:
    ~DefaultsPage() override;

    // \p detectedModels holds the models detected per backend id (as in
    // MainWindow); each backend's default and last used model are added as
    // fallback entries.
    explicit DefaultsPage(const BackendRegistry *registry, ModelDefaults *defaults,
                          const QHash<QString, QStringList> *detectedModels,
                          QWidget *parent = nullptr);

private:
    static void setupPicker(ModelPickerButton *picker, QPushButton *clearButton,
                            const ModelDefault &value);
    void saveFromForm();
    [[nodiscard]] static ModelDefault pickerValue(const ModelPickerButton *picker);

    std::unique_ptr<Ui::DefaultsPage> m_ui;
    ModelDefaults *m_defaults;
    ModelPickerButton *m_defaultPicker = nullptr;
    ModelPickerButton *m_cliPicker = nullptr;
    ModelPickerButton *m_cheapPicker = nullptr;
    bool m_loading = false;
};

} // namespace okapi
