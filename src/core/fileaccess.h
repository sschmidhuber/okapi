#pragma once

#include <QString>

namespace okapi {

class BuiltinSettings;

class BuiltinFileAccess {
public:
    explicit BuiltinFileAccess(const BuiltinSettings *settings);

    [[nodiscard]] QString resolveReadPath(const QString &path, QString *error = nullptr) const;
    [[nodiscard]] QString resolveWritePath(const QString &path, QString *error = nullptr) const;
    [[nodiscard]] bool canRead(const QString &path) const;
    [[nodiscard]] bool canWrite(const QString &path) const;

private:
    enum class Permission { Read, Write };

    [[nodiscard]] QString resolvePath(const QString &path, Permission permission,
                                      QString *error) const;

    const BuiltinSettings *m_settings;
};

} // namespace okapi
