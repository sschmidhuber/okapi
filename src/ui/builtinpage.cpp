#include "ui/builtinpage.h"

#include "core/builtinsettings.h"
#include "core/mathtool.h"
#include "ui_builtinpage.h"

#include <QDir>
#include <QFileDialog>
#include <QListWidget>
#include <QSplitter>

namespace okapi {

BuiltinPage::BuiltinPage(BuiltinSettings *settings, QWidget *parent)
    : QWidget(parent), m_ui(std::make_unique<Ui::BuiltinPage>()), m_settings(settings) {
    m_ui->setupUi(this);
    m_ui->leftWidget->setMaximumWidth(m_ui->toolsList->maximumWidth() + 20);
    m_ui->splitter->setStretchFactor(0, 1);
    m_ui->toolStack->insertWidget(0, m_ui->filesPage);
    new QListWidgetItem(tr("Files"), m_ui->toolsList);
    new QListWidgetItem(tr("Browser"), m_ui->toolsList);
    new QListWidgetItem(tr("Time"), m_ui->toolsList);
    new QListWidgetItem(tr("Follow-ups"), m_ui->toolsList);
    new QListWidgetItem(tr("Math"), m_ui->toolsList);
    m_ui->toolsList->setCurrentRow(0);
    m_ui->toolStack->setCurrentIndex(0);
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
    connect(m_ui->mathEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setMathEnabled(checked);
    });
    connect(m_ui->followUpEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setFollowUpEnabled(checked);
    });
    connectFileTools();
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

    // The math tools are only usable when libqalculate and its data files are
    // present. Keep the page visible but explain why the toggle is inert, so a
    // missing optional dependency is diagnosable instead of silently absent.
    const QString mathReason = MathToolProvider::unavailabilityReason();
    const bool mathAvailable = mathReason.isEmpty();
    m_ui->mathEnabledBox->setEnabled(mathAvailable);
    if (!mathAvailable) {
        m_ui->mathHintLabel->setText(mathReason);
        m_ui->mathHintLabel->setVisible(true);
    }
}

BuiltinPage::~BuiltinPage() = default;

void BuiltinPage::connectFileTools() {
    connect(m_ui->readFilesEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setReadFilesEnabled(checked);
    });
    connect(m_ui->openFilesEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setOpenFilesEnabled(checked);
    });
    connect(m_ui->writeFilesEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setWriteFilesEnabled(checked);
    });
    connect(m_ui->deleteFilesEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setDeleteFilesEnabled(checked);
    });
    connect(m_ui->searchEnabledBox, &QCheckBox::toggled, this, [this](bool checked) {
        if (!m_updating)
            m_settings->setSearchEnabled(checked);
    });
    connect(m_ui->readDirectoriesAddButton, &QPushButton::clicked, this,
            [this] { chooseDirectory(false); });
    connect(m_ui->readDirectoriesRemoveButton, &QPushButton::clicked, this,
            [this] { removeSelectedDirectories(false); });
    connect(m_ui->readWriteDirectoriesAddButton, &QPushButton::clicked, this,
            [this] { chooseDirectory(true); });
    connect(m_ui->readWriteDirectoriesRemoveButton, &QPushButton::clicked, this,
            [this] { removeSelectedDirectories(true); });
}

void BuiltinPage::chooseDirectory(bool readWrite) {
    const QListWidget *list =
        readWrite ? m_ui->readWriteDirectoriesList : m_ui->readDirectoriesList;
    QStringList directories =
        readWrite ? m_settings->readWriteDirectories() : m_settings->readDirectories();
    const QString current = list->currentItem() ? list->currentItem()->text() : QDir::homePath();
    const QString directory =
        QFileDialog::getExistingDirectory(this,
                                          readWrite ? tr("Choose a readable and writable directory")
                                                    : tr("Choose a readable directory"),
                                          current);
    if (directory.isEmpty() || directories.contains(directory))
        return;
    directories.append(directory);
    if (readWrite)
        m_settings->setReadWriteDirectories(directories);
    else
        m_settings->setReadDirectories(directories);
}

void BuiltinPage::removeSelectedDirectories(bool readWrite) {
    const QListWidget *list =
        readWrite ? m_ui->readWriteDirectoriesList : m_ui->readDirectoriesList;
    QStringList directories =
        readWrite ? m_settings->readWriteDirectories() : m_settings->readDirectories();
    const QList<QListWidgetItem *> selected = list->selectedItems();
    for (const QListWidgetItem *item : selected)
        directories.removeAll(item->text());
    if (readWrite)
        m_settings->setReadWriteDirectories(directories);
    else
        m_settings->setReadDirectories(directories);
}

void BuiltinPage::syncToSettings() {
    m_updating = true;
    m_ui->assistantEnabledBox->setChecked(m_settings->assistantEnabled());
    m_ui->timeEnabledBox->setChecked(m_settings->timeEnabled());
    m_ui->mathEnabledBox->setChecked(m_settings->mathEnabled());
    m_ui->followUpEnabledBox->setChecked(m_settings->followUpEnabled());
    m_ui->readFilesEnabledBox->setChecked(m_settings->readFilesEnabled());
    m_ui->openFilesEnabledBox->setChecked(m_settings->openFilesEnabled());
    m_ui->writeFilesEnabledBox->setChecked(m_settings->writeFilesEnabled());
    m_ui->deleteFilesEnabledBox->setChecked(m_settings->deleteFilesEnabled());
    m_ui->searchEnabledBox->setChecked(m_settings->searchEnabled());
    m_ui->readDirectoriesList->clear();
    m_ui->readDirectoriesList->addItems(m_settings->readDirectories());
    m_ui->readWriteDirectoriesList->clear();
    m_ui->readWriteDirectoriesList->addItems(m_settings->readWriteDirectories());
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
