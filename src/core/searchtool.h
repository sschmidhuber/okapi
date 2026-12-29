#pragma once

#include "core/builtinprovider.h"

namespace okapi {

class BuiltinSettings;

// Built-in local file and directory search. Runs entirely in process with
// QDirIterator so it respects the sandbox filesystem view (notably inside a
// Flatpak) and never shells out to a host `find` that could bypass the
// sandbox. Every reported entry is re-checked against BuiltinFileAccess so a
// symlink inside an allowed directory cannot escape the granted read scope.
class SearchToolProvider : public BuiltinToolProvider {
    Q_OBJECT

public:
    explicit SearchToolProvider(BuiltinSettings *settings, QObject *parent = nullptr);

    [[nodiscard]] QJsonArray availableTools() const override;
    [[nodiscard]] static bool handlesToolCall(const QString &name);
    bool executeToolCall(ChatSession *session, const ToolCall &call) override;

private:
    void appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                      bool isError);

    BuiltinSettings *m_settings;
};

} // namespace okapi
