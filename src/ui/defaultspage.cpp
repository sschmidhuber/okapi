#include "ui/defaultspage.h"

#include "core/apppaths.h"
#include "core/backendregistry.h"
#include "ui/modelpickerbutton.h"

// The generated ui_defaultspage.h refers to the promoted widget by its plain
// class name (Qt Designer cannot handle namespaced class names and drops
// them on save), so make the okapi:: name visible at global scope here.
using okapi::ModelPickerButton;

#include "ui_defaultspage.h"

#include <QPushButton>
#include <QSettings>

namespace okapi {

DefaultsPage::DefaultsPage(const BackendRegistry *registry, ModelDefaults *defaults,
                           const QHash<QString, QStringList> *detectedModels, QWidget *parent)
    : QWidget(parent), m_ui(std::make_unique<Ui::DefaultsPage>()), m_defaults(defaults) {
    m_ui->setupUi(this);
    m_defaultPicker = m_ui->defaultPicker;
    m_cliPicker = m_ui->cliPicker;
    m_cheapPicker = m_ui->cheapPicker;

    // Backends and their known models for the pickers: the detected models if
    // provided, plus each backend's default model and last used model.
    QVector<QPair<QString, QString>> backends;
    QHash<QString, QStringList> models;
    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    for (const auto &config : registry->backends()) {
        const QString id = config.id.toString();
        backends.append({config.name, id});
        QStringList list;
        if (detectedModels)
            list = detectedModels->value(id);
        const QString last =
            settings.value(QStringLiteral("models/last/%1").arg(id)).toString().trimmed();
        if (!last.isEmpty() && !list.contains(last))
            list << last;
        const QString backendDefault = config.defaultModel.trimmed();
        if (!backendDefault.isEmpty() && !list.contains(backendDefault))
            list << backendDefault;
        models.insert(id, list);
    }
    for (auto *picker : {m_defaultPicker, m_cliPicker, m_cheapPicker})
        picker->setBackends(backends, models);

    m_loading = true;
    setupPicker(m_defaultPicker, m_ui->defaultClearButton, m_defaults->defaultModel());
    setupPicker(m_cliPicker, m_ui->cliClearButton, m_defaults->cliDefault());
    setupPicker(m_cheapPicker, m_ui->cheapClearButton, m_defaults->cheapDefault());
    m_loading = false;

    for (auto *picker : {m_defaultPicker, m_cliPicker, m_cheapPicker}) {
        connect(picker, &ModelPickerButton::modelSelected, this, [this] {
            if (!m_loading)
                saveFromForm();
        });
        connect(picker, &ModelPickerButton::backendSelected, this, [this] {
            if (!m_loading)
                saveFromForm();
        });
    }
    connect(m_ui->defaultClearButton, &QPushButton::clicked, this, [this] {
        m_defaultPicker->setBackendAndModel({}, {}, {});
        saveFromForm();
    });
    connect(m_ui->cliClearButton, &QPushButton::clicked, this, [this] {
        m_cliPicker->setBackendAndModel({}, {}, {});
        saveFromForm();
    });
    connect(m_ui->cheapClearButton, &QPushButton::clicked, this, [this] {
        m_cheapPicker->setBackendAndModel({}, {}, {});
        saveFromForm();
    });
}

DefaultsPage::~DefaultsPage() = default;

void DefaultsPage::setupPicker(ModelPickerButton *picker, QPushButton *clearButton,
                               const ModelDefault &value) {
    QString backendName;
    for (const auto &[name, id] : picker->backends()) {
        if (id == value.backendId) {
            backendName = name;
            break;
        }
    }
    picker->setBackendAndModel(backendName, value.backendId, value.model);
    clearButton->setEnabled(value.isSet());
}

ModelDefault DefaultsPage::pickerValue(const ModelPickerButton *picker) {
    return {.backendId = picker->currentBackendId(), .model = picker->currentModel()};
}

void DefaultsPage::saveFromForm() {
    m_defaults->setDefaultModel(pickerValue(m_defaultPicker));
    m_defaults->setCliDefault(pickerValue(m_cliPicker));
    m_defaults->setCheapDefault(pickerValue(m_cheapPicker));
    // Persists to the path remembered by ModelDefaults::load() (a no-op for
    // a default-constructed object, e.g. in tests).
    m_defaults->save();
    m_ui->defaultClearButton->setEnabled(m_defaults->defaultModel().isSet());
    m_ui->cliClearButton->setEnabled(m_defaults->cliDefault().isSet());
    m_ui->cheapClearButton->setEnabled(m_defaults->cheapDefault().isSet());
}

} // namespace okapi
