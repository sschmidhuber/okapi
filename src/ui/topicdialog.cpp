#include "ui/topicdialog.h"

#include "ui/topicpage.h"

#include <QBoxLayout>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QResizeEvent>
#include <QVBoxLayout>

namespace okapi {

namespace {

constexpr int kNarrowDialogWidth = 520;

} // namespace

TopicDialog::TopicDialog(ChatDatabase *database, const BuiltinSettings *settings, QWidget *parent)
    : QDialog(parent) {
    setObjectName(QStringLiteral("topicDialog"));
    setWindowTitle(tr("New topic"));
    resize(720, 780);

    auto *layout = new QVBoxLayout(this);
    m_nameLayout = new QBoxLayout(QBoxLayout::LeftToRight);
    m_nameLayout->setObjectName(QStringLiteral("topicNameLayout"));
    auto *nameLabel = new QLabel(tr("Topic name:"), this);
    m_nameEdit = new QLineEdit(this);
    m_nameEdit->setObjectName(QStringLiteral("topicNameEdit"));
    m_nameEdit->setPlaceholderText(tr("Name of the new topic"));
    nameLabel->setBuddy(m_nameEdit);
    m_nameLayout->addWidget(nameLabel);
    m_nameLayout->addWidget(m_nameEdit, 1);
    layout->addLayout(m_nameLayout);

    m_page = new TopicPage(database, settings, this);
    m_page->startDraft();
    layout->addWidget(m_page, 1);

    m_buttonBox = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_buttonBox->setObjectName(QStringLiteral("topicDialogButtons"));
    auto *createButton = m_buttonBox->button(QDialogButtonBox::Ok);
    createButton->setObjectName(QStringLiteral("topicCreateButton"));
    createButton->setText(tr("Create topic"));
    createButton->setDefault(true);
    layout->addWidget(m_buttonBox);

    connect(m_buttonBox, &QDialogButtonBox::accepted, this, &TopicDialog::accept);
    connect(m_buttonBox, &QDialogButtonBox::rejected, this, &TopicDialog::reject);
    updateResponsiveLayout(width());
}

void TopicDialog::resizeEvent(QResizeEvent *event) {
    QDialog::resizeEvent(event);
    updateResponsiveLayout(event->size().width());
}

void TopicDialog::updateResponsiveLayout(int availableWidth) {
    if (!m_nameLayout || !m_buttonBox)
        return;
    const bool narrow = availableWidth > 0 && availableWidth < kNarrowDialogWidth;
    m_nameLayout->setDirection(narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight);
    m_buttonBox->setOrientation(narrow ? Qt::Vertical : Qt::Horizontal);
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
