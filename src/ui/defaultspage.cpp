#include "ui/defaultspage.h"
#include "ui_defaultspage.h"

#include "core/apppaths.h"
#include "core/backendregistry.h"

#include <QComboBox>
#include <QSettings>

namespace okapi {

namespace {

// Combo item data role for the backend id (empty for the "(none)" entry).
constexpr int kBackendIdRole = Qt::UserRole;

QStringList modelSuggestionsFor(BackendRegistry *registry, const QString &backendId) {
    QStringList models;
    if (const BackendConfig *config = registry->find(backendId);
        config && !config->defaultModel.trimmed().isEmpty())
        models << config->defaultModel.trimmed();
    // The last model the user picked for this backend in the GUI.
    QSettings settings(defaultConfigPath(), QSettings::IniFormat);
    const QString last =
        settings.value(QStringLiteral("models/last/%1").arg(backendId)).toString().trimmed();
    if (!last.isEmpty() && !models.contains(last))
        models << last;
    return models;
}

} // namespace

DefaultsPage::DefaultsPage(BackendRegistry *registry, ModelDefaults *defaults, QWidget *parent)
    : QWidget(parent), m_ui(std::make_unique<Ui::DefaultsPage>()), m_registry(registry),
      m_defaults(defaults) {
    m_ui->setupUi(this);
    m_defaultRow = {.backendCombo = m_ui->defaultBackendCombo,
                    .modelCombo = m_ui->defaultModelCombo};
    m_cliRow = {.backendCombo = m_ui->cliBackendCombo, .modelCombo = m_ui->cliModelCombo};
    m_cheapRow = {.backendCombo = m_ui->cheapBackendCombo, .modelCombo = m_ui->cheapModelCombo};
    m_ui->cheapHintLabel->setBuddy(m_ui->cheapModelCombo);

    populateBackendCombos();
    loadIntoForm();

    for (const Row *row : {&m_defaultRow, &m_cliRow, &m_cheapRow}) {
        connect(row->backendCombo, &QComboBox::currentIndexChanged, this, [this, row] {
            if (m_loading)
                return;
            refillModelSuggestions(*row);
            saveFromForm();
        });
        connect(row->modelCombo, &QComboBox::currentTextChanged, this, [this] {
            if (!m_loading)
                saveFromForm();
        });
    }
}

DefaultsPage::~DefaultsPage() = default;

void DefaultsPage::populateBackendCombos() {
    for (const Row *row : {&m_defaultRow, &m_cliRow, &m_cheapRow}) {
        row->backendCombo->clear();
        row->backendCombo->addItem(tr("(none)"), QString());
        for (const auto &config : m_registry->backends())
            row->backendCombo->addItem(config.name, config.id.toString());
    }
}

void DefaultsPage::loadIntoForm() {
    const QSignalBlocker blocker(this);
    m_loading = true;
    setRowValue(m_defaultRow, m_defaults->defaultModel());
    setRowValue(m_cliRow, m_defaults->cliDefault());
    setRowValue(m_cheapRow, m_defaults->cheapDefault());
    for (const Row *row : {&m_defaultRow, &m_cliRow, &m_cheapRow})
        refillModelSuggestions(*row);
    m_loading = false;
}

void DefaultsPage::refillModelSuggestions(const Row &row) {
    const QString backendId = row.backendCombo->currentData(kBackendIdRole).toString();
    const QString currentText = row.modelCombo->currentText();
    const QSignalBlocker blocker(row.modelCombo);
    row.modelCombo->clear();
    for (const QString &model : modelSuggestionsFor(m_registry, backendId))
        row.modelCombo->addItem(model);
    row.modelCombo->setCurrentText(currentText);
}

ModelDefault DefaultsPage::rowValue(const Row &row) {
    ModelDefault value;
    value.backendId = row.backendCombo->currentData(kBackendIdRole).toString();
    value.model = row.modelCombo->currentText().trimmed();
    return value;
}

void DefaultsPage::setRowValue(const Row &row, const ModelDefault &value) {
    const int index = row.backendCombo->findData(value.backendId, kBackendIdRole);
    row.backendCombo->setCurrentIndex(index >= 0 ? index : 0);
    const QSignalBlocker blocker(row.modelCombo);
    row.modelCombo->setCurrentText(value.model);
}

void DefaultsPage::saveFromForm() {
    m_defaults->setDefaultModel(rowValue(m_defaultRow));
    m_defaults->setCliDefault(rowValue(m_cliRow));
    m_defaults->setCheapDefault(rowValue(m_cheapRow));
    // Persists to the path remembered by ModelDefaults::load() (a no-op for
    // a default-constructed object, e.g. in tests).
    m_defaults->save();
}

} // namespace okapi
