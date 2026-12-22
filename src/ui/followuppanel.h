#pragma once

#include "core/followuptool.h"

#include <QWidget>

class QLabel;
class QScrollArea;
class QVBoxLayout;

namespace okapi {

class FollowUpPanel : public QWidget {
    Q_OBJECT

public:
    explicit FollowUpPanel(QWidget *parent = nullptr);

    void setRequest(const FollowUpRequest &request);
    void clear();

signals:
    void optionSelected(const QString &text);

private:
    QLabel *m_questionLabel;
    QScrollArea *m_scrollArea;
    QWidget *m_optionsWidget;
    QVBoxLayout *m_optionsLayout;
};

} // namespace okapi
