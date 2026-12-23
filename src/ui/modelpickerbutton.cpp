#include "ui/modelpickerbutton.h"

#include <QAction>
#include <QDebug>
#include <QMenu>
#include <QtEnvironmentVariables>

#include <algorithm>

namespace okapi {

namespace {

constexpr int kMaxFrequentlyUsedModels = 5;

QString backendDisplayName(const QVector<QPair<QString, QString>> &backends, const QString &id) {
    for (const auto &[name, backendId] : backends) {
        if (backendId == id)
            return name;
    }
    return {};
}

} // namespace

ModelPickerButton::ModelPickerButton(QWidget *parent) : QToolButton(parent) {
    setPopupMode(QToolButton::InstantPopup);
    setToolButtonStyle(Qt::ToolButtonTextOnly);
    // No explicit accessible name: AT-SPI then exposes the button text
    // ("Backend | model"), which the E2E test relies on.
    connect(this, &QToolButton::clicked, this, &ModelPickerButton::showMenuAndRefresh);
}

void ModelPickerButton::showMenuAndRefresh() {
    emit menuAboutToBeShown();
    QToolButton::showMenu();
}

void ModelPickerButton::setBackendAndModel(const QString &backendName, const QString &backendId,
                                           const QString &model) {
    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS"))
        qWarning().noquote() << "[okapi models] setBackendAndModel" << backendName << backendId
                             << "model=" << model
                             << "listForBackend=" << m_models.value(backendId).size();
    const bool changed = m_backendId != backendId || m_model != model;
    m_backendName = backendName;
    m_backendId = backendId;
    m_model = model;
    const QString label = model.isEmpty() ? backendName : tr("%1 | %2").arg(backendName, model);
    setText(label.isEmpty() ? tr("Select backend and model\u2026") : label);
    if (model.isEmpty() || m_models.value(m_backendId).contains(model)) {
        if (changed)
            rebuildMenu();
        return;
    }
    QStringList entry = m_models.value(m_backendId);
    entry.append(model);
    m_models.insert(m_backendId, entry);
    if (changed)
        rebuildMenu();
}

void ModelPickerButton::setBackends(const QVector<QPair<QString, QString>> &backends,
                                    const QHash<QString, QStringList> &models) {
    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS")) {
        QStringList perBackend;
        for (auto it = models.begin(); it != models.end(); ++it)
            perBackend << it.key() + QLatin1Char(':') + QString::number(it.value().size());
        qWarning().noquote() << "[okapi models] setBackends backends=" << backends.size()
                             << "modelLists=" << perBackend.join(QLatin1Char(' '));
    }
    m_backends = backends;
    // Sort providers alphabetically by display name, and each provider's
    // models alphabetically, so the menu does not depend on the order in
    // which backends were configured or models detected.
    std::ranges::sort(m_backends, [](const auto &a, const auto &b) {
        return a.first.localeAwareCompare(b.first) < 0;
    });
    m_models = models;
    for (auto &list : m_models)
        std::ranges::sort(
            list, [](const QString &a, const QString &b) { return a.localeAwareCompare(b) < 0; });
    rebuildMenu();
}

void ModelPickerButton::setFrequentlyUsedModels(const QVector<QPair<QString, QString>> &models) {
    m_frequentlyUsedModels = models.mid(0, kMaxFrequentlyUsedModels);
    m_showFrequentlyUsedModels = true;
    rebuildMenu();
}

void ModelPickerButton::addModels(const QString &backendId, const QStringList &models) {
    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS"))
        qWarning().noquote() << "[okapi models] addModels called for" << backendId
                             << "new=" << models.size()
                             << "currentListSize=" << m_models.value(backendId).size()
                             << "backendsInPicker=" << m_backends.size();
    QStringList list = m_models.value(backendId);
    for (const QString &model : models) {
        if (!list.contains(model))
            list.append(model);
    }
    std::ranges::sort(
        list, [](const QString &a, const QString &b) { return a.localeAwareCompare(b) < 0; });
    m_models.insert(backendId, list);
    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS"))
        qWarning().noquote() << "[okapi models] addModels" << backendId << "->" << list.size()
                             << list;
    rebuildMenu();
}

void ModelPickerButton::rebuildMenu() {
    if (qEnvironmentVariableIsSet("OKAPI_DEBUG_MODELS")) {
        QStringList perBackend;
        for (const auto &[name, id] : m_backends)
            perBackend << name + QLatin1Char('(') + QString::number(m_models.value(id).size()) +
                              QLatin1Char(')');
        qWarning().noquote() << "[okapi models] rebuildMenu current=" << m_backendName << '|'
                             << m_model << "entries=" << perBackend.join(QLatin1Char(' '));
    }
    auto *menu = new QMenu(this);
    if (m_showFrequentlyUsedModels) {
        auto *frequentAction = menu->addAction(tr("Frequently Used"));
        auto *section = new QMenu(tr("Frequently Used"), menu);
        frequentAction->setMenu(section);
        int added = 0;
        for (const auto &[id, model] : m_frequentlyUsedModels) {
            const QString name = backendDisplayName(m_backends, id);
            if (name.isEmpty())
                continue;
            auto *action = section->addAction(tr("%1 | %2").arg(name, model));
            action->setCheckable(true);
            action->setChecked(id == m_backendId && model == m_model);
            connect(action, &QAction::triggered, this, [this, id, name, model](bool) {
                setBackendAndModel(name, id, model);
                emit modelSelected(id, model);
            });
            ++added;
        }
        if (added == 0) {
            auto *none = section->addAction(tr("No recently used models"));
            none->setEnabled(false);
        }
        menu->addSeparator();
    }
    for (const auto &[name, id] : m_backends) {
        auto *backendAction = menu->addAction(name);
        backendAction->setCheckable(true);
        backendAction->setChecked(id == m_backendId);
        connect(backendAction, &QAction::triggered, this, [this, id, name]() {
            const QStringList sorted = m_models.value(id);
            setBackendAndModel(name, id, sorted.value(0));
            emit backendSelected(id);
        });
        auto *section = new QMenu(name, menu);
        backendAction->setMenu(section);
        const QStringList list = m_models.value(id);
        if (list.isEmpty()) {
            auto *none = section->addAction(tr("No models detected yet"));
            none->setEnabled(false);
        }
        for (const QString &model : list) {
            auto *action = section->addAction(model);
            action->setCheckable(true);
            action->setChecked(id == m_backendId && model == m_model);
            connect(action, &QAction::triggered, this, [this, id, name, model]() {
                setBackendAndModel(name, id, model);
                emit modelSelected(id, model);
            });
        }
    }
    setMenu(menu);
}

} // namespace okapi
