#pragma once

#include <QString>
#include <QVector>
#include <QWidget>

class QBoxLayout;
class QLabel;
class QListWidget;
class QPushButton;
class QResizeEvent;

namespace okapi {

struct StoredTopic;

class TopicsPage : public QWidget {
    Q_OBJECT

public:
    explicit TopicsPage(QWidget *parent = nullptr);

    void setTopics(const QVector<StoredTopic> &topics);
    void focusTopicList();
    [[nodiscard]] QString selectedTopicId() const;

signals:
    void topicOpenRequested(const QString &topicId);
    void topicCreateRequested();
    void topicDeleteRequested(const QString &topicId);

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void updateButtonState();
    void openSelectedTopic();

    QLabel *m_emptyLabel = nullptr;
    QListWidget *m_list = nullptr;
    QPushButton *m_openButton = nullptr;
    QPushButton *m_newButton = nullptr;
    QPushButton *m_deleteButton = nullptr;
    QBoxLayout *m_buttonLayout = nullptr;
};

} // namespace okapi
