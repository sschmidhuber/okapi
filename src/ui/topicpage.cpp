#include "ui/topicpage.h"

#include "core/builtinsettings.h"
#include "core/fileaccess.h"
#include "core/filepreview.h"
#include "core/textextractor.h"

#include <QAbstractItemView>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace okapi {

namespace {

constexpr int kMaxTopicAttachments = 50;
constexpr int kDocumentThumbRenderSize = 256;

bool fail(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}

void clearError(QString *error) {
    if (error)
        error->clear();
}

bool isImageFile(const QString &path) {
    return ImagePreprocessor::supportedSuffixes().contains(QFileInfo(path).suffix().toLower());
}

} // namespace

TopicPage::TopicPage(ChatDatabase *database, const BuiltinSettings *settings, QWidget *parent)
    : QWidget(parent), m_database(database), m_settings(settings) {
    setObjectName(QStringLiteral("topicPage"));
    auto *outerLayout = new QVBoxLayout(this);
    auto *scrollArea = new QScrollArea(this);
    scrollArea->setWidgetResizable(true);
    scrollArea->setFrameShape(QFrame::NoFrame);
    auto *content = new QWidget(scrollArea);
    auto *layout = new QVBoxLayout(content);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(8);

    m_titleLabel = new QLabel(content);
    m_titleLabel->setObjectName(QStringLiteral("topicTitleLabel"));
    m_titleLabel->setWordWrap(true);
    QFont titleFont = m_titleLabel->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.3);
    m_titleLabel->setFont(titleFont);
    layout->addWidget(m_titleLabel);

    layout->addWidget(new QLabel(tr("Context"), content));
    m_contextEdit = new QPlainTextEdit(content);
    m_contextEdit->setObjectName(QStringLiteral("topicContextEdit"));
    m_contextEdit->setPlaceholderText(
        tr("Information that should apply to every chat in this topic…"));
    m_contextEdit->setMinimumHeight(90);
    m_contextEdit->setMaximumHeight(160);
    layout->addWidget(m_contextEdit);
    m_saveContextButton = new QPushButton(tr("Save context"), content);
    m_saveContextButton->setObjectName(QStringLiteral("topicSaveContextButton"));
    layout->addWidget(m_saveContextButton, 0, Qt::AlignRight);
    connect(m_saveContextButton, &QPushButton::clicked, this, [this]() {
        QString error;
        if (!saveContext(&error))
            showError(error);
    });

    layout->addWidget(new QLabel(tr("Files"), content));
    m_filesList = new QListWidget(content);
    m_filesList->setObjectName(QStringLiteral("topicFilesList"));
    m_filesList->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_filesList->setMinimumHeight(70);
    m_filesList->setMaximumHeight(140);
    layout->addWidget(m_filesList);
    auto *fileButtons = new QHBoxLayout();
    auto *addFilesButton = new QPushButton(tr("Add files…"), content);
    addFilesButton->setObjectName(QStringLiteral("topicAddFilesButton"));
    m_removeFilesButton = new QPushButton(tr("Remove selected"), content);
    m_removeFilesButton->setObjectName(QStringLiteral("topicRemoveFilesButton"));
    fileButtons->addWidget(addFilesButton);
    fileButtons->addWidget(m_removeFilesButton);
    fileButtons->addStretch();
    layout->addLayout(fileButtons);
    connect(addFilesButton, &QPushButton::clicked, this, &TopicPage::chooseFiles);
    connect(m_removeFilesButton, &QPushButton::clicked, this, &TopicPage::removeSelectedFiles);
    connect(m_filesList, &QListWidget::itemSelectionChanged, this,
            [this]() { m_removeFilesButton->setEnabled(!m_filesList->selectedItems().isEmpty()); });

    layout->addWidget(new QLabel(tr("Directories"), content));
    m_directoriesTable = new QTableWidget(0, 3, content);
    m_directoriesTable->setObjectName(QStringLiteral("topicDirectoriesTable"));
    m_directoriesTable->setHorizontalHeaderLabels({tr("Path"), tr("Hint"), tr("Permissions")});
    m_directoriesTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_directoriesTable->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_directoriesTable->setEditTriggers(QAbstractItemView::DoubleClicked |
                                        QAbstractItemView::EditKeyPressed |
                                        QAbstractItemView::SelectedClicked);
    m_directoriesTable->setAlternatingRowColors(true);
    m_directoriesTable->verticalHeader()->setVisible(false);
    m_directoriesTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_directoriesTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_directoriesTable->setMinimumHeight(140);
    m_directoriesTable->setMaximumHeight(240);
    layout->addWidget(m_directoriesTable);
    auto *directoryButtons = new QHBoxLayout();
    auto *addDirectoryButton = new QPushButton(tr("Add directory…"), content);
    addDirectoryButton->setObjectName(QStringLiteral("topicAddDirectoryButton"));
    m_removeDirectoriesButton = new QPushButton(tr("Remove selected"), content);
    m_removeDirectoriesButton->setObjectName(QStringLiteral("topicRemoveDirectoriesButton"));
    directoryButtons->addWidget(addDirectoryButton);
    directoryButtons->addWidget(m_removeDirectoriesButton);
    directoryButtons->addStretch();
    layout->addLayout(directoryButtons);
    connect(addDirectoryButton, &QPushButton::clicked, this, &TopicPage::chooseDirectory);
    connect(m_removeDirectoriesButton, &QPushButton::clicked, this,
            &TopicPage::removeSelectedDirectories);
    connect(m_directoriesTable, &QTableWidget::itemSelectionChanged, this, [this]() {
        m_removeDirectoriesButton->setEnabled(!m_directoriesTable->selectedItems().isEmpty());
    });
    connect(m_directoriesTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (m_loading || !item || item->column() != 1)
            return;
        const int row = item->row();
        if (row < 0 || row >= m_directories.size())
            return;
        QVector<TopicDirectory> candidate = m_directories;
        candidate[row].hint = item->text();
        QString error;
        if (!replaceDirectories(candidate, &error)) {
            rebuildDirectoryTable();
            showError(error);
        }
    });
    if (m_settings) {
        connect(m_settings, &BuiltinSettings::changed, this,
                [this] { updateDirectoryPermissions(); });
    }

    layout->addStretch();
    scrollArea->setWidget(content);
    outerLayout->addWidget(scrollArea);
    clearTopic();
}

bool TopicPage::setTopic(const QString &topicId, QString *error) {
    clearError(error);
    if (!m_draftMode && topicId == m_topicId)
        return true;
    if (!saveContext(error))
        return false;
    if (topicId.isEmpty()) {
        clearTopic();
        return true;
    }
    if (!m_database || !m_database->isOpen())
        return fail(error, tr("Topic storage is unavailable."));
    const auto topic = m_database->loadTopic(topicId);
    if (!topic) {
        const QString message = m_database->lastError().isEmpty()
                                    ? tr("The topic could not be found.")
                                    : m_database->lastError();
        return fail(error, message);
    }

    m_draftMode = false;
    m_topicId = topic->id;
    m_images = topic->images;
    m_files = topic->files;
    m_directories = topic->directories;
    m_titleLabel->show();
    m_saveContextButton->show();
    m_titleLabel->setText(topic->name);
    m_contextEdit->setPlainText(topic->context);
    rebuildFileList();
    rebuildDirectoryTable();
    setEnabled(true);
    return true;
}

void TopicPage::startDraft() {
    clearTopic();
    m_draftMode = true;
    m_titleLabel->hide();
    m_saveContextButton->hide();
    setEnabled(true);
}

void TopicPage::setTopicName(const QString &name) {
    m_titleLabel->setText(name);
}

void TopicPage::focusContext() {
    m_contextEdit->setFocus();
}

QString TopicPage::context() const {
    return m_contextEdit->toPlainText();
}

void TopicPage::clearTopic() {
    m_draftMode = false;
    m_topicId.clear();
    m_images.clear();
    m_files.clear();
    m_directories.clear();
    m_titleLabel->show();
    m_saveContextButton->show();
    m_titleLabel->clear();
    m_contextEdit->clear();
    rebuildFileList();
    rebuildDirectoryTable();
    setEnabled(false);
}

bool TopicPage::saveContext(QString *error) {
    clearError(error);
    if (m_draftMode || m_topicId.isEmpty())
        return true;
    if (!m_database || !m_database->isOpen())
        return fail(error, tr("Topic storage is unavailable."));
    if (m_database->setTopicContext(m_topicId, m_contextEdit->toPlainText()))
        return true;
    return fail(error, m_database->lastError().isEmpty() ? tr("Could not save the topic context.")
                                                         : m_database->lastError());
}

bool TopicPage::replaceAttachments(const QVector<ImageAttachment> &images,
                                   const QVector<FileAttachment> &files, QString *error) {
    clearError(error);
    if (m_draftMode) {
        m_images = images;
        m_files = files;
        rebuildFileList();
        return true;
    }
    if (m_topicId.isEmpty() || !m_database || !m_database->isOpen())
        return fail(error, tr("Topic storage is unavailable."));
    if (!m_database->setTopicAttachments(m_topicId, images, files))
        return fail(error, m_database->lastError());
    m_images = images;
    m_files = files;
    rebuildFileList();
    return true;
}

bool TopicPage::replaceDirectories(const QVector<TopicDirectory> &directories, QString *error) {
    clearError(error);
    if (m_draftMode) {
        m_directories = directories;
        rebuildDirectoryTable();
        return true;
    }
    if (m_topicId.isEmpty() || !m_database || !m_database->isOpen())
        return fail(error, tr("Topic storage is unavailable."));
    if (!m_database->setTopicDirectories(m_topicId, directories))
        return fail(error, m_database->lastError());
    m_directories = directories;
    rebuildDirectoryTable();
    return true;
}

bool TopicPage::addFile(const QString &path, QString *error) {
    clearError(error);
    if (!m_draftMode && m_topicId.isEmpty())
        return fail(error, tr("Select a topic first."));
    if (m_images.size() + m_files.size() >= kMaxTopicAttachments)
        return fail(error,
                    tr("At most %1 files can be attached to a topic.").arg(kMaxTopicAttachments));

    const BuiltinFileAccess access(m_settings);
    const QString resolved = access.resolveReadPath(path, error);
    if (resolved.isEmpty())
        return false;
    const QFileInfo info(resolved);
    if (!info.isFile() || !info.isReadable())
        return fail(error, tr("The selected path is not a readable file: %1").arg(path));
    const auto duplicate = [&resolved](const auto &attachment) {
        return attachment.sourcePath == resolved;
    };
    if (std::ranges::any_of(m_images, duplicate) || std::ranges::any_of(m_files, duplicate))
        return fail(error, tr("This file is already attached to the topic."));

    if (isImageFile(resolved)) {
        auto image = ImagePreprocessor::processFile(resolved, error);
        if (!image)
            return false;
        image->sourcePath = resolved;
        QVector<ImageAttachment> candidate = m_images;
        candidate.push_back(std::move(*image));
        return replaceAttachments(candidate, m_files, error);
    }

    QString extractionError;
    const QString text = TextExtractor::extractFromFile(resolved, &extractionError);
    if (text.trimmed().isEmpty()) {
        return fail(error, extractionError.isEmpty()
                               ? tr("No readable text could be extracted from %1.").arg(path)
                               : extractionError);
    }
    FileAttachment file;
    file.fileName = info.fileName();
    file.mimeType = QStringLiteral("application/octet-stream");
    file.sourcePath = resolved;
    file.thumbnail = FilePreview::thumbnailForFile(resolved, kDocumentThumbRenderSize);
    file.extractedText = text.trimmed();
    QVector<FileAttachment> candidate = m_files;
    candidate.push_back(std::move(file));
    return replaceAttachments(m_images, candidate, error);
}

bool TopicPage::removeFile(const QUuid &id, QString *error) {
    clearError(error);
    QVector<ImageAttachment> images = m_images;
    QVector<FileAttachment> files = m_files;
    const auto removedImages = std::ranges::remove_if(
        images, [&id](const ImageAttachment &image) { return image.id == id; });
    images.erase(removedImages.begin(), removedImages.end());
    const auto removedFiles =
        std::ranges::remove_if(files, [&id](const FileAttachment &file) { return file.id == id; });
    files.erase(removedFiles.begin(), files.end());
    if (images.size() == m_images.size() && files.size() == m_files.size())
        return true;
    return replaceAttachments(images, files, error);
}

bool TopicPage::addDirectory(const QString &path, const QString &hint, QString *error) {
    clearError(error);
    if (!m_draftMode && m_topicId.isEmpty())
        return fail(error, tr("Select a topic first."));
    const BuiltinFileAccess access(m_settings);
    const QString resolved = access.resolveReadPath(path, error);
    if (resolved.isEmpty())
        return false;
    const QFileInfo info(resolved);
    if (!info.isDir() || !info.isReadable())
        return fail(error, tr("The selected path is not a readable directory: %1").arg(path));
    const auto duplicate = std::ranges::find_if(
        m_directories, [&resolved](const TopicDirectory &dir) { return dir.path == resolved; });
    if (duplicate != m_directories.end())
        return fail(error, tr("This directory is already attached to the topic."));
    QVector<TopicDirectory> candidate = m_directories;
    candidate.push_back({.path = resolved, .hint = hint.trimmed()});
    return replaceDirectories(candidate, error);
}

bool TopicPage::removeDirectory(const QString &path, QString *error) {
    clearError(error);
    const QString canonical = QFileInfo(path).canonicalFilePath();
    const QString cleaned = canonical.isEmpty() ? QDir::cleanPath(path) : canonical;
    QVector<TopicDirectory> candidate;
    for (const TopicDirectory &directory : m_directories) {
        if (directory.path != cleaned)
            candidate.push_back(directory);
    }
    if (candidate.size() == m_directories.size())
        return true;
    return replaceDirectories(candidate, error);
}

void TopicPage::rebuildFileList() {
    m_filesList->clear();
    const auto addItem = [this](const QString &name, const QString &path, const QUuid &id) {
        auto *item = new QListWidgetItem(name, m_filesList);
        item->setData(Qt::UserRole, id.toString(QUuid::WithoutBraces));
        item->setToolTip(path);
    };
    for (const ImageAttachment &image : m_images)
        addItem(image.fileName, image.sourcePath, image.id);
    for (const FileAttachment &file : m_files)
        addItem(file.fileName, file.sourcePath, file.id);
    m_removeFilesButton->setEnabled(false);
}

void TopicPage::rebuildDirectoryTable() {
    m_loading = true;
    m_directoriesTable->setRowCount(0);
    m_directoriesTable->setRowCount(static_cast<int>(m_directories.size()));
    for (qsizetype i = 0; i < m_directories.size(); ++i) {
        const TopicDirectory &directory = m_directories.at(i);
        const int row = static_cast<int>(i);
        auto *pathItem = new QTableWidgetItem(directory.path);
        pathItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        pathItem->setToolTip(directory.path);
        auto *hintItem = new QTableWidgetItem(directory.hint);
        hintItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsEditable);
        hintItem->setToolTip(tr("Optional hint for the model"));
        auto *permissionItem = new QTableWidgetItem;
        permissionItem->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        m_directoriesTable->setItem(row, 0, pathItem);
        m_directoriesTable->setItem(row, 1, hintItem);
        m_directoriesTable->setItem(row, 2, permissionItem);
    }
    m_loading = false;
    updateDirectoryPermissions();
    m_removeDirectoriesButton->setEnabled(false);
}

void TopicPage::updateDirectoryPermissions() {
    const BuiltinFileAccess access(m_settings);
    for (qsizetype i = 0; i < m_directories.size(); ++i) {
        const int row = static_cast<int>(i);
        QTableWidgetItem *item = m_directoriesTable->item(row, 2);
        if (!item)
            continue;
        const QString &path = m_directories.at(i).path;
        if (access.canWrite(path))
            item->setText(tr("Read/write"));
        else if (access.canRead(path))
            item->setText(tr("Read-only"));
        else
            item->setText(tr("No access"));
        item->setToolTip(tr("Current access configured under Settings → Tools → Built-in"));
    }
}

void TopicPage::removeSelectedFiles() {
    QSet<QUuid> ids;
    for (const QListWidgetItem *item : m_filesList->selectedItems())
        ids.insert(QUuid(item->data(Qt::UserRole).toString()));
    QVector<ImageAttachment> images = m_images;
    QVector<FileAttachment> files = m_files;
    const auto removedImages = std::ranges::remove_if(
        images, [&ids](const ImageAttachment &image) { return ids.contains(image.id); });
    images.erase(removedImages.begin(), removedImages.end());
    const auto removedFiles = std::ranges::remove_if(
        files, [&ids](const FileAttachment &file) { return ids.contains(file.id); });
    files.erase(removedFiles.begin(), files.end());
    QString error;
    if (!replaceAttachments(images, files, &error))
        showError(error);
}

void TopicPage::removeSelectedDirectories() {
    QSet<int> rows;
    for (const QTableWidgetItem *item : m_directoriesTable->selectedItems())
        rows.insert(item->row());
    QVector<TopicDirectory> candidate;
    for (qsizetype i = 0; i < m_directories.size(); ++i) {
        if (!rows.contains(static_cast<int>(i)))
            candidate.push_back(m_directories.at(i));
    }
    QString error;
    if (!replaceDirectories(candidate, &error))
        showError(error);
}

void TopicPage::chooseFiles() {
    const QStringList paths =
        QFileDialog::getOpenFileNames(this, tr("Add topic files"), QString(), tr("All files (*)"));
    for (const QString &path : paths) {
        QString error;
        if (!addFile(path, &error))
            showError(error);
    }
}

void TopicPage::chooseDirectory() {
    const QString path = QFileDialog::getExistingDirectory(this, tr("Add topic directory"));
    if (path.isEmpty())
        return;
    QString error;
    if (!addDirectory(path, QString(), &error))
        showError(error);
}

void TopicPage::showError(const QString &error) {
    if (!error.isEmpty())
        QMessageBox::warning(this, tr("Topic context"), error);
}

} // namespace okapi
