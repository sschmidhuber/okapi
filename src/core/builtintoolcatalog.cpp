#include "core/builtintoolcatalog.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonParseError>

static void initializeBuiltinToolResources() {
    Q_INIT_RESOURCE(okapi_builtin_tool_resources);
}

namespace okapi {

namespace {

QJsonObject readCatalog() {
    initializeBuiltinToolResources();
    QFile file(QStringLiteral(":/resources/builtin-tools.json"));
    if (!file.open(QIODevice::ReadOnly))
        qFatal("Could not open the built-in tool catalog");
    QJsonParseError parseError{};
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject())
        qFatal("Could not parse the built-in tool catalog");
    return document.object();
}

const QJsonObject &catalog() {
    static const QJsonObject value = readCatalog();
    return value;
}

} // namespace

QJsonArray BuiltinToolCatalog::all() {
    return catalog().value(QStringLiteral("tools")).toArray();
}

QJsonObject BuiltinToolCatalog::tool(const QString &name) {
    const QJsonArray tools = all();
    for (const auto &value : tools) {
        const QJsonObject object = value.toObject();
        if (object.value(QStringLiteral("function"))
                .toObject()
                .value(QStringLiteral("name"))
                .toString() == name)
            return object;
    }
    return {};
}

QString BuiltinToolCatalog::prompt(const QString &toolName, const QString &promptName) {
    return catalog()
        .value(QStringLiteral("prompts"))
        .toObject()
        .value(toolName)
        .toObject()
        .value(promptName)
        .toString();
}

} // namespace okapi
