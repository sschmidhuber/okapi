#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace okapi {

class BuiltinToolCatalog {
public:
    [[nodiscard]] static QJsonArray all();
    [[nodiscard]] static QJsonObject tool(const QString &name);
    [[nodiscard]] static QString prompt(const QString &toolName, const QString &promptName);
};

} // namespace okapi
