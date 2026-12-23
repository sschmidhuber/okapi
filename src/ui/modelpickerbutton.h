#pragma once

#include <QHash>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QToolButton>
#include <QVector>

namespace okapi {

// Compact single-widget model picker: one button showing "Backend | model"
// with a menu that lists each backend's models as submenus.
class ModelPickerButton : public QToolButton {
    Q_OBJECT

public:
    explicit ModelPickerButton(QWidget *parent = nullptr);

    void setBackendAndModel(const QString &backendName, const QString &backendId,
                            const QString &model);
    [[nodiscard]] QString currentBackendId() const { return m_backendId; }
    [[nodiscard]] QString currentModel() const { return m_model; }

    // Replaces the menu with one section per backend; each section lists the
    // models known for that backend.
    void setBackends(const QVector<QPair<QString, QString>> &backends,
                     const QHash<QString, QStringList> &models);
    void setFrequentlyUsedModels(const QVector<QPair<QString, QString>> &models);

    // Adds models for one backend (e.g. detected via listModels) and rebuilds
    // the menu, keeping the current selection.
    void addModels(const QString &backendId, const QStringList &models);

    [[nodiscard]] const QVector<QPair<QString, QString>> &backends() const { return m_backends; }
    [[nodiscard]] const QHash<QString, QStringList> &backendModels() const { return m_models; }
    [[nodiscard]] const QVector<QPair<QString, QString>> &frequentlyUsedModels() const {
        return m_frequentlyUsedModels;
    }
    [[nodiscard]] QString backendName() const { return m_backendName; }

signals:
    void menuAboutToBeShown();
    void backendSelected(const QString &backendId);
    void modelSelected(const QString &backendId, const QString &model);

private:
    void showMenuAndRefresh();
    void rebuildMenu();
    QString m_backendName;
    QString m_backendId;
    QString m_model;
    QVector<QPair<QString, QString>> m_backends;
    QHash<QString, QStringList> m_models;
    QVector<QPair<QString, QString>> m_frequentlyUsedModels;
    bool m_showFrequentlyUsedModels = false;
};

} // namespace okapi
