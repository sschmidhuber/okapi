#pragma once

#include "core/builtinprovider.h"

#include <QVector>

namespace okapi {

class BuiltinSettings;

struct FollowUpOption {
    QString heading;
    QString text;
};

struct FollowUpRequest {
    QString question;
    QVector<FollowUpOption> options;
};

class FollowUpToolProvider : public BuiltinToolProvider {
    Q_OBJECT

public:
    explicit FollowUpToolProvider(BuiltinSettings *settings, QObject *parent = nullptr);

    [[nodiscard]] QJsonArray availableTools() const override;
    [[nodiscard]] static bool handlesToolCall(const QString &name);
    bool executeToolCall(ChatSession *session, const ToolCall &call) override;

signals:
    void followUpRequested(const QUuid &sessionId, const okapi::FollowUpRequest &request);

private:
    void appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                      bool isError);

    BuiltinSettings *m_settings;
};

} // namespace okapi

Q_DECLARE_METATYPE(okapi::FollowUpOption)
Q_DECLARE_METATYPE(QVector<okapi::FollowUpOption>)
Q_DECLARE_METATYPE(okapi::FollowUpRequest)
