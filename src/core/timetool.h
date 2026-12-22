#pragma once

#include "core/builtinprovider.h"

namespace okapi {

class BuiltinSettings;

class TimeToolProvider : public BuiltinToolProvider {
    Q_OBJECT

public:
    explicit TimeToolProvider(BuiltinSettings *settings, QObject *parent = nullptr);

    [[nodiscard]] QJsonArray availableTools() const override;
    [[nodiscard]] static bool handlesToolCall(const QString &name);
    bool executeToolCall(ChatSession *session, const ToolCall &call) override;

private:
    void appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                      bool isError);

    BuiltinSettings *m_settings;
};

} // namespace okapi
