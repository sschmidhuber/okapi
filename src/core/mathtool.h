#pragma once

#include "core/builtinprovider.h"

namespace okapi {

class BuiltinSettings;

// Built-in symbolic and numeric mathematics powered by libqalculate.
// Offers expression evaluation, simplification, differentiation,
// integration and equation solving as separate tools so the model can
// pick the right operation instead of guessing from one generic call.
class MathToolProvider : public BuiltinToolProvider {
    Q_OBJECT

public:
    explicit MathToolProvider(BuiltinSettings *settings, QObject *parent = nullptr);

    [[nodiscard]] QJsonArray availableTools() const override;
    [[nodiscard]] static bool handlesToolCall(const QString &name);
    bool executeToolCall(ChatSession *session, const ToolCall &call) override;

    // True when the provider was compiled with libqalculate support and the
    // library's definition files could be loaded. Initializes the library on
    // first call.
    [[nodiscard]] static bool isAvailable();

    // Human-readable reason the math tools are unavailable, or an empty string
    // when they are available. Distinguishes a build without libqalculate from
    // a runtime failure to load its data files so the settings page can explain
    // why the tools are missing.
    [[nodiscard]] static QString unavailabilityReason();

private:
    void appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                      bool isError);
    // Validates the tool arguments and builds the libqalculate expression for
    // the requested operation. Returns the expression, or an empty string and
    // sets error on invalid input. Pure string handling, no libqalculate
    // types, so it stays available in builds without libqalculate.
    [[nodiscard]] static QString buildTaskExpression(const ToolCall &call, QString *error);

    BuiltinSettings *m_settings;
};

} // namespace okapi
