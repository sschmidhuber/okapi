#include "ui/topicdialog.h"

#include "ui/topicpage.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QVBoxLayout>

namespace okapi {

TopicDialog::TopicDialog(ChatDatabase *database, const BuiltinSettings *settings, QWidget *parent)
    : QDialog(parent) {
    setObjectName(QStringLiteral("topicDialog"));
    setWindowTitle(tr("New topic"));
    resize(720, 780);

    auto *layout = new QVBoxLayout(this);
    auto *nameLayout = new QHBoxLayout();
    auto *nameLabel = new QLabel(tr("Topic name:"), this);
    m_nameEdit = new QLineEdit(this);
    m_nameEdit->setObjectName(QStringLiteral("topicNameEdit"));
    m_nameEdit->setPlaceholderText(tr("Name of the new topic"));
    nameLabel->setBuddy(m_nameEdit);
    nameLayout->addWidget(nameLabel);
    nameLayout->addWidget(m_nameEdit, 1);
    layout->addLayout(nameLayout);

    m_page = new TopicPage(database, settings, this);
    m_page->startDraft();
    layout->addWidget(m_page, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->setObjectName(QStringLiteral("topicDialogButtons"));
    auto *createButton = buttons->button(QDialogButtonBox::Ok);
    createButton->setObjectName(QStringLiteral("topicCreateButton"));
    createButton->setText(tr("Create topic"));
    createButton->setDefault(true);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &TopicDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &TopicDialog::reject);
}

QString TopicDialog::topicName() const {
    return m_nameEdit->text().trimmed();
}

QString TopicDialog::context() const {
    return m_page->context();
}

const QVector<ImageAttachment> &TopicDialog::images() const {
    return m_page->images();
}

const QVector<FileAttachment> &TopicDialog::files() const {
    return m_page->files();
}

const QVector<TopicDirectory> &TopicDialog::directories() const {
    return m_page->directories();
}

void TopicDialog::accept() {
    if (topicName().isEmpty()) {
        QMessageBox::warning(this, tr("New topic"), tr("Enter a topic name."));
        m_nameEdit->setFocus();
        return;
    }
    QDialog::accept();
}

} // namespace okapi
