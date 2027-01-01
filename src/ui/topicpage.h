#pragma once

#include "core/imagemessage.h"
#include "core/message.h"
#include "storage/chatdatabase.h"

#include <QString>
#include <QUuid>
#include <QVector>
#include <QWidget>

class QBoxLayout;
class QEvent;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QTableWidget;
class QTabWidget;

namespace okapi {

class BuiltinSettings;
class ChatSession;

class TopicPage : public QWidget {
    Q_OBJECT

public:
    explicit TopicPage(ChatDatabase *database, const BuiltinSettings *settings,
                       QWidget *parent = nullptr);

    bool setTopic(const QString &topicId, QString *error = nullptr);
    void startDraft();
    void setSessions(const QVector<ChatSession *> &sessions);
    void setTopicName(const QString &name);
    void focusContext();
    [[nodiscard]] QString topicId() const { return m_topicId; }
    [[nodiscard]] QString context() const;
    bool saveContext(QString *error = nullptr);

    bool addFile(const QString &path, QString *error = nullptr);
    bool removeFile(const QUuid &id, QString *error = nullptr);
    bool addDirectory(const QString &path, const QString &hint = {}, QString *error = nullptr);
    bool removeDirectory(const QString &path, QString *error = nullptr);

    [[nodiscard]] const QVector<ImageAttachment> &images() const { return m_images; }
    [[nodiscard]] const QVector<FileAttachment> &files() const { return m_files; }
    [[nodiscard]] const QVector<TopicDirectory> &directories() const { return m_directories; }

signals:
    void chatOpenRequested(const QUuid &id);
    void newChatRequested(const QString &topicId);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void clearTopic();
    void updateResponsiveLayout(int availableWidth);
    void rebuildFileList();
    void rebuildDirectoryTable();
    void rebuildChatList();
    void updateDirectoryPermissions();
    bool replaceAttachments(const QVector<ImageAttachment> &images,
                            const QVector<FileAttachment> &files, QString *error);
    bool replaceDirectories(const QVector<TopicDirectory> &directories, QString *error);
    void removeSelectedFiles();
    void removeSelectedDirectories();
    void openSelectedChat();
    void chooseFiles();
    void chooseDirectory();
    void showError(const QString &error);

    ChatDatabase *m_database;
    const BuiltinSettings *m_settings;
    QString m_topicId;
    QLabel *m_titleLabel = nullptr;
    QScrollArea *m_scrollArea = nullptr;
    QTabWidget *m_tabs = nullptr;
    QVector<QBoxLayout *> m_buttonLayouts;
    QPlainTextEdit *m_contextEdit = nullptr;
    QPushButton *m_saveContextButton = nullptr;
    QListWidget *m_filesList = nullptr;
    QPushButton *m_removeFilesButton = nullptr;
    QTableWidget *m_directoriesTable = nullptr;
    QPushButton *m_removeDirectoriesButton = nullptr;
    QListWidget *m_chatsList = nullptr;
    QLabel *m_chatsEmptyLabel = nullptr;
    QPushButton *m_openChatButton = nullptr;
    QPushButton *m_newChatButton = nullptr;
    QVector<ChatSession *> m_sessions;
    QVector<ImageAttachment> m_images;
    QVector<FileAttachment> m_files;
    QVector<TopicDirectory> m_directories;
    bool m_loading = false;
    bool m_draftMode = false;
};

} // namespace okapi
