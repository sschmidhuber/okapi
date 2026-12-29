#pragma once

#include "core/builtinprovider.h"
#include "core/filetrash.h"

namespace okapi {

class BuiltinSettings;

class FileToolProvider : public BuiltinToolProvider {
    Q_OBJECT

public:
    explicit FileToolProvider(BuiltinSettings *settings, QObject *parent = nullptr,
                              FileTrash fileTrash = {});

    [[nodiscard]] QJsonArray availableTools() const override;
    [[nodiscard]] static bool handlesToolCall(const QString &name);
    bool executeToolCall(ChatSession *session, const ToolCall &call) override;

private:
    void executeRead(ChatSession *session, const ToolCall &call);
    void executeWrite(ChatSession *session, const ToolCall &call);
    void executeDelete(ChatSession *session, const ToolCall &call);
    void appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                      bool isError);

    BuiltinSettings *m_settings;
    FileTrash m_fileTrash;
};

} // namespace okapi
