#include "ui/builtinpage.h"

#include "core/builtinsettings.h"
#include "ui_builtinpage.h"

#include <QFileDialog>
#include <QListWidget>
#include <QSplitter>

namespace okapi {

BuiltinPage::BuiltinPage(BuiltinSettings *settings, QWidget *parent)
    : QWidget(parent), m_ui(std::make_unique<Ui::BuiltinPage>()), m_settings(settings) {
    m_ui->setupUi(this);
    m_ui->leftWidget->setMaximumWidth(m_ui->toolsList->maximumWidth() + 20);
    m_ui->splitter->setStretchFactor(0, 1);
    new QListWidgetItem(tr("Browser"), m_ui->toolsList);
    new QListWidgetItem(tr("Time"), m_ui->toolsList);
    new QListWidgetItem(tr("Follow-ups"), m_ui->toolsList);
    m_ui->toolsList->setCurrentRow(0);
    syncToSettings();

    connect(m_ui->toolsList, &QListWidget::currentRowChanged, m_ui->toolStack,
            &QStackedWidget::setCurrentIndex);
    connect(m_ui->assistantEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setAssistantEnabled(checked);
    });
    connect(m_ui->timeEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setTimeEnabled(checked);
    });
    connect(m_ui->followUpEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setFollowUpEnabled(checked);
    });
    connect(m_ui->openUrlsBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setOpenUrlsEnabled(checked);
    });
    connect(m_ui->clickingBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setClickingEnabled(checked);
    });
    connect(m_ui->formsBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setFormsEnabled(checked);
    });
    connect(m_ui->downloadsBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setDownloadsEnabled(checked);
    });
    connect(m_ui->tabManagementBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setTabManagementEnabled(checked);
    });
    connect(m_ui->showBrowserBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setShowBrowserEnabled(checked);
    });
    connect(m_ui->downloadDirectoryEdit, &QLineEdit::editingFinished, this, [this] {
        if (!m_updating)
            m_settings->setDownloadDirectory(m_ui->downloadDirectoryEdit->text());
    });
    connect(m_ui->browseDownloadButton, &QPushButton::clicked, this, [this] {
        const QString directory = QFileDialog::getExistingDirectory(
            this, tr("Choose download folder"), m_settings->downloadDirectory());
        if (!directory.isEmpty())
            m_settings->setDownloadDirectory(directory);
    });
    connect(m_settings, &BuiltinSettings::changed, this, &BuiltinPage::syncToSettings);
}

BuiltinPage::~BuiltinPage() = default;

void BuiltinPage::syncToSettings() {
    m_updating = true;
    m_ui->assistantEnabledBox->setChecked(m_settings->assistantEnabled());
    m_ui->timeEnabledBox->setChecked(m_settings->timeEnabled());
    m_ui->followUpEnabledBox->setChecked(m_settings->followUpEnabled());
    m_ui->openUrlsBox->setChecked(m_settings->openUrlsEnabled());
    m_ui->clickingBox->setChecked(m_settings->clickingEnabled());
    m_ui->formsBox->setChecked(m_settings->formsEnabled());
    m_ui->downloadsBox->setChecked(m_settings->downloadsEnabled());
    m_ui->tabManagementBox->setChecked(m_settings->tabManagementEnabled());
    m_ui->showBrowserBox->setChecked(m_settings->showBrowserEnabled());
    m_ui->downloadDirectoryEdit->setText(m_settings->downloadDirectory());
    m_ui->capabilitiesGroup->setEnabled(m_settings->assistantEnabled());
    m_updating = false;
}

} // namespace okapi
