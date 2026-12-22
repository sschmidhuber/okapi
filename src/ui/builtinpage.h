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
    void connectFileTools();
    void chooseDirectory(bool readWrite);
    void removeSelectedDirectories(bool readWrite);

    std::unique_ptr<Ui::BuiltinPage> m_ui;
    BuiltinSettings *m_settings;
    bool m_updating = false;
};

} // namespace okapi
