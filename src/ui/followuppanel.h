#pragma once

#include "core/followuptool.h"

#include <QVector>
#include <QWidget>

class QCommandLinkButton;
class QEvent;
class QGridLayout;
class QLabel;
class QScrollArea;
class QShortcut;
class QToolButton;

namespace okapi {

class FollowUpPanel : public QWidget {
    Q_OBJECT

public:
    explicit FollowUpPanel(QWidget *parent = nullptr);

    void setRequest(const FollowUpRequest &request);
    void clear();

signals:
    void optionSelected(const QString &text);
    void closeRequested();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    [[nodiscard]] int columnCount() const;
    void relayoutOptions();
    void updateScrollHeight();

    QLabel *m_questionLabel;
    QScrollArea *m_scrollArea;
    QWidget *m_optionsWidget;
    QGridLayout *m_optionsLayout;
    QToolButton *m_closeButton;
    QVector<QCommandLinkButton *> m_buttons;
    QVector<QShortcut *> m_shortcuts;
    int m_columnCount = 0;
    bool m_updatingLayout = false;
};

} // namespace okapi
