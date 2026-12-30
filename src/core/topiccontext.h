#pragma once

#include "core/message.h"

#include <QString>
#include <optional>

namespace okapi {

class BuiltinSettings;
class ChatDatabase;

class TopicContext {
public:
    [[nodiscard]] static std::optional<Message> buildMessage(const QString &basePrompt,
                                                             const QString &topicId,
                                                             const ChatDatabase &database,
                                                             const BuiltinSettings &settings);
};

} // namespace okapi
