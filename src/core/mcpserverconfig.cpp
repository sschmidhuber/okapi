#include "core/mcpserverconfig.h"

#include <QObject>

#include <algorithm>

namespace okapi {

QString McpServerConfig::transportName(McpTransport transport) {
    switch (transport) {
    case McpTransport::Stdio:
        return QStringLiteral("stdio");
    case McpTransport::StreamableHttp:
        return QObject::tr("Streamable HTTP");
    case McpTransport::HttpSse:
        return QObject::tr("HTTP + SSE (legacy)");
    }
    return QObject::tr("unknown");
}

QString McpServerConfig::transportKey(McpTransport transport) {
    switch (transport) {
    case McpTransport::Stdio:
        return QStringLiteral("stdio");
    case McpTransport::StreamableHttp:
        return QStringLiteral("http");
    case McpTransport::HttpSse:
        return QStringLiteral("sse");
    }
    return QStringLiteral("unknown");
}

McpTransport McpServerConfig::transportFromString(const QString &key) {
    if (key == QLatin1String("stdio"))
        return McpTransport::Stdio;
    if (key == QLatin1String("http"))
        return McpTransport::StreamableHttp;
    if (key == QLatin1String("sse"))
        return McpTransport::HttpSse;
    return McpTransport::StreamableHttp;
}

const QVector<McpTransport> &McpServerConfig::allTransports() {
    static const QVector<McpTransport> transports{
        McpTransport::StreamableHttp,
        McpTransport::Stdio,
        McpTransport::HttpSse,
    };
    return transports;
}

QStringList McpServerConfig::effectiveHeaders() const {
    QStringList result = headers;
    if (!apiKey.trimmed().isEmpty()) {
        const auto hasAuthorization = std::ranges::any_of(result, [](const QString &header) {
            const qsizetype colon = header.indexOf(QLatin1Char(':'));
            return colon > 0 && header.left(colon).trimmed().compare(
                                    QStringLiteral("Authorization"), Qt::CaseInsensitive) == 0;
        });
        if (!hasAuthorization)
            result.append(QStringLiteral("Authorization: Bearer %1").arg(apiKey.trimmed()));
    }
    return result;
}

QString McpServerConfig::permissionName(McpPermission permission) {
    switch (permission) {
    case McpPermission::Off:
        return QObject::tr("Off");
    case McpPermission::Ask:
        return QObject::tr("Ask");
    case McpPermission::Allow:
        return QObject::tr("Allow");
    }
    return QObject::tr("unknown");
}

QString McpServerConfig::permissionKey(McpPermission permission) {
    switch (permission) {
    case McpPermission::Off:
        return QStringLiteral("off");
    case McpPermission::Ask:
        return QStringLiteral("ask");
    case McpPermission::Allow:
        return QStringLiteral("allow");
    }
    return QStringLiteral("ask");
}

McpPermission McpServerConfig::permissionFromString(const QString &key) {
    if (key == QLatin1String("off"))
        return McpPermission::Off;
    if (key == QLatin1String("allow"))
        return McpPermission::Allow;
    return McpPermission::Ask;
}

const QVector<McpPermission> &McpServerConfig::allPermissions() {
    static const QVector<McpPermission> permissions{
        McpPermission::Off,
        McpPermission::Ask,
        McpPermission::Allow,
    };
    return permissions;
}

} // namespace okapi
