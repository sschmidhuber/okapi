#pragma once

#include "core/builtinprovider.h"
#include "core/filetrash.h"
#include "core/imagemessage.h"

#include <functional>

namespace okapi {

class BuiltinSettings;

using OpenFileOperation = std::function<bool(const QString &, QString *)>;

class FileToolProvider : public BuiltinToolProvider {
    Q_OBJECT

public:
    explicit FileToolProvider(BuiltinSettings *settings, QObject *parent = nullptr,
                              FileTrash fileTrash = {}, OpenFileOperation openFile = {});

    [[nodiscard]] QJsonArray availableTools() const override;
    [[nodiscard]] static bool handlesToolCall(const QString &name);
    bool executeToolCall(ChatSession *session, const ToolCall &call) override;

private:
    void executeRead(ChatSession *session, const ToolCall &call);
    void executeOpen(ChatSession *session, const ToolCall &call);
    void executeWrite(ChatSession *session, const ToolCall &call);
    void executeDelete(ChatSession *session, const ToolCall &call);
    void appendResult(ChatSession *session, const ToolCall &call, const QString &text, bool isError,
                      const QVector<ImageAttachment> &images = {});

    BuiltinSettings *m_settings;
    FileTrash m_fileTrash;
    OpenFileOperation m_openFile;
};

} // namespace okapi
