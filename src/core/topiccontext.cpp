#include "core/topiccontext.h"

#include "core/builtinsettings.h"
#include "core/fileaccess.h"
#include "storage/chatdatabase.h"

#include <QFileInfo>
#include <QStringList>

namespace okapi {

std::optional<Message> TopicContext::buildMessage(const QString &basePrompt, const QString &topicId,
                                                  const ChatDatabase &database,
                                                  const BuiltinSettings &settings) {
    QStringList sections;
    if (!basePrompt.trimmed().isEmpty())
        sections.push_back(basePrompt);

    std::optional<StoredTopic> topic;
    if (!topicId.isEmpty())
        topic = database.loadTopic(topicId);
    if (!topic) {
        if (sections.isEmpty())
            return std::nullopt;
        Message message;
        message.role = Role::System;
        message.content = sections.join(QStringLiteral("\n\n"));
        return message;
    }

    QStringList topicLines;
    topicLines.push_back(QStringLiteral("Topic: %1").arg(topic->name));
    if (!topic->context.trimmed().isEmpty())
        topicLines.push_back(QStringLiteral("Context:\n%1").arg(topic->context.trimmed()));

    QStringList directoryLines;
    const BuiltinFileAccess access(&settings);
    for (const TopicDirectory &directory : topic->directories) {
        const QString resolved = access.resolveReadPath(directory.path);
        const QFileInfo info(resolved);
        if (resolved.isEmpty() || !info.isDir() || !info.isReadable())
            continue;
        QString line = QStringLiteral("- %1").arg(resolved);
        if (!directory.hint.trimmed().isEmpty())
            line += QStringLiteral("\n  Hint: %1").arg(directory.hint.trimmed());
        directoryLines.push_back(line);
    }
    if (!directoryLines.isEmpty())
        topicLines.push_back(
            QStringLiteral("Directories:\n%1").arg(directoryLines.join(QStringLiteral("\n"))));

    const bool hasTopicContent =
        topicLines.size() > 1 || !topic->images.isEmpty() || !topic->files.isEmpty();
    if (hasTopicContent)
        sections.push_back(topicLines.join(QStringLiteral("\n\n")));
    if (sections.isEmpty())
        return std::nullopt;

    Message message;
    message.role = Role::System;
    message.content = sections.join(QStringLiteral("\n\n"));
    message.images = topic->images;
    message.files = topic->files;
    return message;
}

} // namespace okapi
