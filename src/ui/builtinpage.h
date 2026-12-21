#pragma once

#include <QWidget>
#include <memory>

namespace Ui {
class BuiltinPage;
}

namespace okapi {

class BuiltinSettings;

class BuiltinPage : public QWidget {
    Q_OBJECT

public:
    explicit BuiltinPage(BuiltinSettings *settings, QWidget *parent = nullptr);
    ~BuiltinPage() override;

private:
    void syncToSettings();

    std::unique_ptr<Ui::BuiltinPage> m_ui;
    BuiltinSettings *m_settings;
    bool m_updating = false;
};

} // namespace okapi
