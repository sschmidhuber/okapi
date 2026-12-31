#pragma once

#include "core/imagemessage.h"
#include "core/message.h"
#include "storage/chatdatabase.h"

#include <QDialog>

class QLineEdit;

namespace okapi {

class BuiltinSettings;
class TopicPage;

class TopicDialog : public QDialog {
    Q_OBJECT

public:
    explicit TopicDialog(ChatDatabase *database, const BuiltinSettings *settings,
                         QWidget *parent = nullptr);

    [[nodiscard]] QString topicName() const;
    [[nodiscard]] QString context() const;
    [[nodiscard]] const QVector<ImageAttachment> &images() const;
    [[nodiscard]] const QVector<FileAttachment> &files() const;
    [[nodiscard]] const QVector<TopicDirectory> &directories() const;

    void accept() override;

private:
    QLineEdit *m_nameEdit = nullptr;
    TopicPage *m_page = nullptr;
};

} // namespace okapi
