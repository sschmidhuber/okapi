#include "ui/followuppanel.h"

#include <QCommandLinkButton>
#include <QLabel>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>

namespace okapi {

FollowUpPanel::FollowUpPanel(QWidget *parent)
    : QWidget(parent), m_questionLabel(new QLabel(this)), m_scrollArea(new QScrollArea(this)),
      m_optionsWidget(new QWidget), m_optionsLayout(new QVBoxLayout(m_optionsWidget)) {
    setObjectName(QStringLiteral("followUpPanel"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(6, 6, 6, 6);
    layout->setSpacing(6);

    m_questionLabel->setObjectName(QStringLiteral("followUpQuestion"));
    m_questionLabel->setWordWrap(true);
    m_questionLabel->setTextFormat(Qt::PlainText);
    layout->addWidget(m_questionLabel);

    m_scrollArea->setObjectName(QStringLiteral("followUpScrollArea"));
    m_scrollArea->setWidgetResizable(true);
    m_scrollArea->setFrameShape(QFrame::NoFrame);
    m_scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scrollArea->setMaximumHeight(260);
    m_scrollArea->setWidget(m_optionsWidget);
    m_optionsWidget->setObjectName(QStringLiteral("followUpOptions"));
    m_optionsLayout->setContentsMargins(0, 0, 0, 0);
    m_optionsLayout->setSpacing(6);
    layout->addWidget(m_scrollArea);
    hide();
}

void FollowUpPanel::setRequest(const FollowUpRequest &request) {
    clear();
    m_questionLabel->setText(request.question);
    m_questionLabel->setVisible(!request.question.isEmpty());
    for (qsizetype i = 0; i < request.options.size(); ++i) {
        const FollowUpOption &option = request.options.at(i);
        auto *button = new QCommandLinkButton(m_optionsWidget);
        button->setObjectName(QStringLiteral("followUpOption%1").arg(i));
        const QString defaultHeading = request.question.isEmpty() ? tr("Suggestion %1").arg(i + 1)
                                                                  : tr("Answer %1").arg(i + 1);
        button->setText(option.heading.isEmpty() ? defaultHeading : option.heading);
        button->setDescription(option.text);
        button->setToolTip(option.text);
        button->setAccessibleName(option.heading.isEmpty()
                                      ? option.text
                                      : option.heading + QStringLiteral(": ") + option.text);
        connect(button, &QCommandLinkButton::clicked, this,
                [this, text = option.text] { emit optionSelected(text); });
        m_optionsLayout->addWidget(button);
    }
    m_optionsLayout->addStretch();
    m_optionsLayout->activate();
    m_scrollArea->setFixedHeight(std::clamp(m_optionsLayout->sizeHint().height() + 2, 40, 260));
    show();
}

void FollowUpPanel::clear() {
    hide();
    m_questionLabel->clear();
    while (QLayoutItem *item = m_optionsLayout->takeAt(0)) {
        if (QWidget *widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
}

} // namespace okapi
