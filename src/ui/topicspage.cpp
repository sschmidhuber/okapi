#include "ui/topicspage.h"

#include "storage/chatdatabase.h"

#include <QAbstractItemView>
#include <QBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QResizeEvent>
#include <QSizePolicy>
#include <QVBoxLayout>

namespace okapi {

namespace {

constexpr int kNarrowLayoutWidth = 520;

}

TopicsPage::TopicsPage(QWidget *parent) : QWidget(parent) {
    setObjectName(QStringLiteral("topicsPage"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(8);

    auto *title = new QLabel(tr("Topics"), this);
    title->setObjectName(QStringLiteral("topicsTitleLabel"));
    title->setWordWrap(true);
    QFont titleFont = title->font();
    titleFont.setBold(true);
    titleFont.setPointSizeF(titleFont.pointSizeF() * 1.3);
    title->setFont(titleFont);
    layout->addWidget(title);

    auto *description = new QLabel(
        tr("Select a topic to manage its context, files, directories, and chats."), this);
    description->setObjectName(QStringLiteral("topicsDescriptionLabel"));
    description->setWordWrap(true);
    layout->addWidget(description);

    m_emptyLabel = new QLabel(tr("No topics yet. Create one to get started."), this);
    m_emptyLabel->setObjectName(QStringLiteral("topicsEmptyLabel"));
    m_emptyLabel->setWordWrap(true);
    layout->addWidget(m_emptyLabel);

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("topicsList"));
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setAlternatingRowColors(true);
    m_list->setMinimumHeight(160);
    m_list->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    layout->addWidget(m_list, 1);

    m_buttonLayout = new QBoxLayout(QBoxLayout::LeftToRight);
    m_buttonLayout->setObjectName(QStringLiteral("topicsButtonLayout"));
    m_openButton = new QPushButton(tr("Open selected"), this);
    m_openButton->setObjectName(QStringLiteral("topicsOpenButton"));
    m_newButton = new QPushButton(tr("New topic"), this);
    m_newButton->setObjectName(QStringLiteral("topicsNewButton"));
    m_deleteButton = new QPushButton(tr("Delete selected"), this);
    m_deleteButton->setObjectName(QStringLiteral("topicsDeleteButton"));
    m_buttonLayout->addWidget(m_openButton);
    m_buttonLayout->addWidget(m_newButton);
    m_buttonLayout->addWidget(m_deleteButton);
    m_buttonLayout->addStretch();
    layout->addLayout(m_buttonLayout);

    connect(m_openButton, &QPushButton::clicked, this, &TopicsPage::openSelectedTopic);
    connect(m_newButton, &QPushButton::clicked, this, &TopicsPage::topicCreateRequested);
    connect(m_deleteButton, &QPushButton::clicked, this, [this]() {
        const QString topicId = selectedTopicId();
        if (!topicId.isEmpty())
            emit topicDeleteRequested(topicId);
    });
    connect(m_list, &QListWidget::itemSelectionChanged, this, &TopicsPage::updateButtonState);
    connect(m_list, &QListWidget::itemActivated, this, [this](QListWidgetItem *item) {
        m_list->setCurrentItem(item);
        openSelectedTopic();
    });

    setTopics({});
}

void TopicsPage::setTopics(const QVector<StoredTopic> &topics) {
    const QString selectedId = selectedTopicId();
    m_list->clear();
    int selectedRow = -1;
    for (qsizetype i = 0; i < topics.size(); ++i) {
        const StoredTopic &topic = topics.at(i);
        auto *item = new QListWidgetItem(topic.name, m_list);
        item->setData(Qt::UserRole, topic.id);
        item->setToolTip(topic.name);
        if (topic.id == selectedId)
            selectedRow = static_cast<int>(i);
    }
    if (selectedRow < 0 && !topics.isEmpty())
        selectedRow = 0;
    if (selectedRow >= 0)
        m_list->setCurrentRow(selectedRow);

    const bool hasTopics = !topics.isEmpty();
    m_emptyLabel->setVisible(!hasTopics);
    m_list->setVisible(hasTopics);
    updateButtonState();
}

QString TopicsPage::selectedTopicId() const {
    const QListWidgetItem *item = m_list->currentItem();
    return item ? item->data(Qt::UserRole).toString() : QString();
}

void TopicsPage::focusTopicList() {
    if (m_list->isVisible())
        m_list->setFocus();
    else
        m_newButton->setFocus();
}

void TopicsPage::updateButtonState() {
    const bool hasSelection = !selectedTopicId().isEmpty();
    m_openButton->setEnabled(hasSelection);
    m_deleteButton->setEnabled(hasSelection);
}

void TopicsPage::openSelectedTopic() {
    const QString topicId = selectedTopicId();
    if (!topicId.isEmpty())
        emit topicOpenRequested(topicId);
}

void TopicsPage::resizeEvent(QResizeEvent *event) {
    QWidget::resizeEvent(event);
    m_buttonLayout->setDirection(event->size().width() < kNarrowLayoutWidth
                                     ? QBoxLayout::TopToBottom
                                     : QBoxLayout::LeftToRight);
}

} // namespace okapi
