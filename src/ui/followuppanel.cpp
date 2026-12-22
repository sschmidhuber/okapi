#include "ui/followuppanel.h"

#include <QCommandLinkButton>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QScrollArea>
#include <QShortcut>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace okapi {

FollowUpPanel::FollowUpPanel(QWidget *parent)
    : QWidget(parent), m_questionLabel(new QLabel(this)), m_scrollArea(new QScrollArea(this)),
      m_optionsWidget(new QWidget), m_optionsLayout(new QGridLayout(m_optionsWidget)),
      m_closeButton(new QToolButton(this)) {
    setObjectName(QStringLiteral("followUpPanel"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    auto *headerLayout = new QHBoxLayout();
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(6);
    m_questionLabel->setObjectName(QStringLiteral("followUpQuestion"));
    m_questionLabel->setWordWrap(true);
    m_questionLabel->setTextFormat(Qt::PlainText);
    headerLayout->addWidget(m_questionLabel, 1);
    headerLayout->addStretch(1);

    m_closeButton->setObjectName(QStringLiteral("followUpCloseButton"));
    m_closeButton->setText(QStringLiteral("×"));
    m_closeButton->setToolTip(tr("Close suggestions"));
    m_closeButton->setAccessibleName(tr("Close suggestions"));
    m_closeButton->setAutoRaise(true);
    m_closeButton->setCursor(Qt::PointingHandCursor);
    connect(m_closeButton, &QToolButton::clicked, this, [this] {
        clear();
        emit closeRequested();
    });
    headerLayout->addWidget(m_closeButton, 0, Qt::AlignTop);
    layout->addLayout(headerLayout);

    m_scrollArea->setObjectName(QStringLiteral("followUpScrollArea"));
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scrollArea->setMaximumHeight(260);
    m_scrollArea->setWidget(m_optionsWidget);
    m_scrollArea->viewport()->installEventFilter(this);
    m_optionsWidget->setObjectName(QStringLiteral("followUpOptions"));
    m_optionsWidget->setMinimumWidth(0);
    m_optionsWidget->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_optionsLayout->setContentsMargins(0, 0, 0, 0);
    m_optionsLayout->setHorizontalSpacing(6);
    m_optionsLayout->setVerticalSpacing(6);
    layout->addWidget(m_scrollArea);
    hide();
}

void FollowUpPanel::setRequest(const FollowUpRequest &request) {
    clear();
    m_questionLabel->setText(request.question);
    m_questionLabel->setVisible(!request.question.isEmpty());
    for (qsizetype i = 0; i < request.options.size(); ++i) {
        const FollowUpOption &option = request.options.at(i);
        const int number = static_cast<int>(i + 1);
        const QString shortcutText = QStringLiteral("Ctrl + %1").arg(number);
        auto *button = new QCommandLinkButton(m_optionsWidget);
        button->setObjectName(QStringLiteral("followUpOption%1").arg(i));
        const QString defaultHeading = request.question.isEmpty() ? tr("Suggestion %1").arg(number)
                                                                  : tr("Answer %1").arg(number);
        const QString heading = option.heading.isEmpty() ? defaultHeading : option.heading;
        button->setText(QStringLiteral("%1  ·  %2").arg(shortcutText, heading));
        button->setDescription(option.text);
        button->setToolTip(QStringLiteral("%1\n%2").arg(option.text, shortcutText));
        const QString accessibleText = option.heading.isEmpty()
                                           ? option.text
                                           : option.heading + QStringLiteral(": ") + option.text;
        button->setAccessibleName(QStringLiteral("%1: %2").arg(shortcutText, accessibleText));
        button->setMinimumWidth(0);
        button->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        connect(button, &QCommandLinkButton::clicked, this,
                [this, text = option.text] { emit optionSelected(text); });

        auto *shortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+%1").arg(number)), this);
        shortcut->setContext(Qt::WindowShortcut);
        connect(shortcut, &QShortcut::activated, button, &QCommandLinkButton::click);
        m_shortcuts.append(shortcut);
        m_buttons.append(button);
    }
    show();
    relayoutOptions();
    updateScrollHeight();
}

void FollowUpPanel::clear() {
    hide();
    for (QShortcut *shortcut : m_shortcuts) {
        shortcut->setEnabled(false);
        shortcut->deleteLater();
    }
    m_shortcuts.clear();
    while (QLayoutItem *item = m_optionsLayout->takeAt(0))
        delete item;
    for (QCommandLinkButton *button : m_buttons) {
        button->hide();
        button->setObjectName(QString());
        button->deleteLater();
    }
    m_buttons.clear();
    m_columnCount = 0;
    m_questionLabel->clear();
}

int FollowUpPanel::columnCount() const {
    constexpr int kMinimumColumnWidth = 220;
    const int count = static_cast<int>(m_buttons.size());
    if (count <= 1)
        return count;
    const int available = m_scrollArea->viewport()->width();
    if (available <= 0)
        return std::min(count, 4);
    const int spacing = m_optionsLayout->horizontalSpacing();
    const int fitting = (available + spacing) / (kMinimumColumnWidth + spacing);
    return std::clamp(std::min(count, fitting), 1, 4);
}

void FollowUpPanel::relayoutOptions() {
    if (m_updatingLayout || m_buttons.isEmpty())
        return;
    const int columns = columnCount();
    if (columns == m_columnCount &&
        static_cast<qsizetype>(m_optionsLayout->count()) == m_buttons.size())
        return;
    m_updatingLayout = true;
    while (QLayoutItem *item = m_optionsLayout->takeAt(0))
        delete item;
    m_optionsLayout->invalidate();
    for (qsizetype i = 0; i < m_buttons.size(); ++i) {
        const int index = static_cast<int>(i);
        m_optionsLayout->addWidget(m_buttons.at(i), index / columns, index % columns);
    }
    m_columnCount = columns;
    m_optionsLayout->activate();
    m_updatingLayout = false;
}

void FollowUpPanel::updateScrollHeight() {
    if (m_updatingLayout || m_buttons.isEmpty())
        return;
    m_updatingLayout = true;
    m_optionsLayout->activate();
    m_scrollArea->setFixedHeight(std::clamp(m_optionsLayout->sizeHint().height() + 2, 40, 260));
    m_updatingLayout = false;
}

bool FollowUpPanel::eventFilter(QObject *watched, QEvent *event) {
    if (watched == m_scrollArea->viewport() && event->type() == QEvent::Resize) {
        relayoutOptions();
        updateScrollHeight();
    }
    return QWidget::eventFilter(watched, event);
}

} // namespace okapi
