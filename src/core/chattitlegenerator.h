#pragma once

#include "core/message.h"

#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>
#include <memory>

namespace okapi {

class BackendConfig;
class ChatSession;
class IBackend;

// Asks the "cheap default" model (Settings > Models > Defaults) for a short
// title of a chat: once after the first and once after the third assistant
// answer, so a chat that changed direction gets a second chance. The request
// runs as a detached one-shot turn on its own scratch session, so it never
// adds messages to the chat itself and never interferes with a running turn.
class ChatTitleGenerator : public QObject {
    Q_OBJECT

public:
    // Creates the backend of one title request; tests inject a stub here, the
    // application uses createBackend().
    using BackendFactory = std::function<std::unique_ptr<IBackend>(const BackendConfig &)>;

    // The assistant answers after which a title is generated: the first one
    // (the model knows the topic by then) and the third one.
    static constexpr qsizetype kFirstTurn = 1;
    static constexpr qsizetype kThirdTurn = 3;

    explicit ChatTitleGenerator(QObject *parent = nullptr);
    ~ChatTitleGenerator() override;

    void setBackendFactory(BackendFactory factory) { m_factory = std::move(factory); }

    // Number of answered assistant messages in \p messages; failed and empty
    // replies (e.g. a turn that only requested tools) do not count.
    [[nodiscard]] static qsizetype assistantReplyCount(const QVector<Message> &messages);

    // True when the assistant answer with this count is one a title is
    // generated for.
    [[nodiscard]] static bool isTitleTurn(qsizetype assistantReplies);

    // The prompt sent to the model: the opening of the conversation as a
    // compact transcript plus the instruction to answer with the title only.
    // Empty when the conversation has no text to derive a title from.
    [[nodiscard]] static QString buildPrompt(const QVector<Message> &messages);

    // The model's answer reduced to a title: first non-empty line, without
    // quotes, a "Title:" prefix or closing punctuation, single spaces, and
    // truncated to 40 characters like the title derived from the first user
    // message. Empty when nothing usable is left.
    [[nodiscard]] static QString sanitizeTitle(const QString &raw);

    // Requests a title for \p messages from \p model on the backend described
    // by \p config; a request that is still running is abandoned. Emits
    // titleReady() or failed().
    void generate(const BackendConfig &config, const QString &model,
                  const QVector<Message> &messages);

    [[nodiscard]] bool busy() const { return m_backend != nullptr; }
    // Abandons a running request without emitting anything.
    void cancel();

signals:
    void titleReady(const QString &title);
    void failed(const QString &error);

private:
    void finishWithAnswer(const QString &answer);
    void finishWithError(const QString &error);
    // Stops listening to the request and hands backend and scratch session to
    // the event loop for deletion (\p abortBackend also stops a running
    // request). Emits nothing, so it is safe before emitting a result.
    void releaseRequest(bool abortBackend);

    BackendFactory m_factory;
    std::unique_ptr<IBackend> m_backend;
    std::unique_ptr<ChatSession> m_scratch;
    QTimer m_timeout;
    QString m_answer;
};

} // namespace okapi
