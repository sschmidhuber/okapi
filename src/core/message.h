#pragma once

#include "core/imagemessage.h"

#include <QDateTime>
#include <QJsonObject>
#include <QMetaType>
#include <QString>
#include <QStringList>
#include <QUuid>
#include <QVector>

namespace okapi {

enum class Role {
    System,
    User,
    Assistant,
    Tool,
};

// Lifecycle of one tool invocation requested by the assistant. Running
// calls show a progress indicator in the chat; finished calls render their
// result inline when the element is expanded.
enum class ToolCallStatus {
    Running,
    Done,
    Failed,
};

// One tool invocation requested by the assistant (OpenAI-style tool_calls).
struct ToolCall {
    QString id;
    QString name; // namespaced tool name, e.g. "server__tool"
    QJsonObject arguments;
    ToolCallStatus status = ToolCallStatus::Running;
    QString result; // tool output, empty until the call finished

    [[nodiscard]] bool operator==(const ToolCall &other) const {
        return id == other.id && name == other.name && arguments == other.arguments &&
               status == other.status && result == other.result;
    }
};

} // namespace okapi

Q_DECLARE_METATYPE(okapi::ToolCall)
Q_DECLARE_METATYPE(QVector<okapi::ToolCall>)

namespace okapi {

// A non-image file attached to a chat message (PDF, office document,
// archive, e-mail, plain text, ...). The thumbnail is a small PNG preview
// generated when the file is attached; the full document is embedded into
// the message text as extracted text.
struct FileAttachment {
    QUuid id = QUuid::createUuid();
    QString fileName;
    QString mimeType;
    QString sourcePath;
    QByteArray thumbnail;  // encoded PNG preview of the file's first page
    QString extractedText; // text sent to the model (set when the file is attached)

    [[nodiscard]] QImage decodeThumbnail() const { return QImage::fromData(thumbnail); }
};

} // namespace okapi

Q_DECLARE_METATYPE(okapi::FileAttachment)
Q_DECLARE_METATYPE(QVector<okapi::FileAttachment>)

namespace okapi {

struct Message {
    QUuid id = QUuid::createUuid();
    Role role = Role::User;
    QString content;
    QDateTime timestamp = QDateTime::currentDateTime();
    bool streaming = false;
    // Reasoning ("thinking") tokens streamed by reasoning-capable models
    // before/around the visible answer. Each entry is one thinking phase
    // (one collapsed "Thinking" element in the chat); a model that thinks
    // again after a tool round adds a new segment.
    QStringList reasoningSegments;
    // Interleaved order of the answer text, thinking phases and tool calls
    // inside this message, as tokens "text", "thinking:<segment index>" and
    // "tool:<call index>" (e.g. ["text", "tool:0", "thinking:1"]). Empty for
    // messages persisted before the order was recorded.
    QStringList elementOrder;
    // True while reasoning tokens are still arriving; the collapsed element
    // shows a progress indicator until the answer starts.
    bool reasoningStreaming = false;
    qint64 workingDurationMs = -1;
    QString error;
    double tokensPerSecond = -1.0;   // output tokens/s; negative when unknown
    QVector<ImageAttachment> images; // images attached to this message
    QVector<FileAttachment> files;   // non-image files attached to this message
    QVector<ToolCall> toolCalls;     // tool invocations requested by the assistant
    // For Role::Tool: which tool call this message answers.
    QString toolCallId;
    QString toolName;

    [[nodiscard]] bool hasImages() const { return !images.isEmpty(); }
    // All thinking phases joined; display-only, never sent to the model.
    [[nodiscard]] QString reasoningText() const {
        return reasoningSegments.join(QStringLiteral("\n\n"));
    }
    [[nodiscard]] bool hasReasoning() const { return !reasoningSegments.isEmpty(); }
    [[nodiscard]] bool hasFiles() const { return !files.isEmpty(); }
    // Text sent to the model: the typed message plus the extracted content
    // of every attached file. The chat UI shows only the typed content; the
    // file contents travel with the attachments instead of the message text.
    // The reasoning ("thinking") text is intentionally NOT included: it is
    // display-only and must never leak back into the model's context.
    [[nodiscard]] QString textForModel() const {
        QString text = content;
        for (const auto &file : files) {
            if (file.extractedText.isEmpty())
                continue;
            text += QStringLiteral("\n\n[Attached file: %1]\n%2")
                        .arg(file.fileName, file.extractedText);
        }
        return text;
    }
    [[nodiscard]] bool hasToolCalls() const { return !toolCalls.isEmpty(); }
    [[nodiscard]] bool isEmpty() const {
        return content.isEmpty() && images.isEmpty() && files.isEmpty() && toolCalls.isEmpty();
    }

    [[nodiscard]] QString roleName() const {
        switch (role) {
        case Role::System:
            return QStringLiteral("system");
        case Role::User:
            return QStringLiteral("user");
        case Role::Assistant:
            return QStringLiteral("assistant");
        case Role::Tool:
            return QStringLiteral("tool");
        }
        return QStringLiteral("unknown");
    }
};

} // namespace okapi
