#include "core/chattitlegenerator.h"

#include "backends/backendfactory.h"
#include "backends/ibackend.h"
#include "core/backendconfig.h"
#include "core/chatsession.h"

#include <QRegularExpression>

namespace okapi {

namespace {

// The title request only needs the opening of the conversation: enough to
// know the topic, cheap enough to run on a small model.
constexpr qsizetype kMaxTranscriptMessages = 6;
constexpr qsizetype kMaxTranscriptMessageLength = 600;
// Generated titles are truncated like the ones derived from the first user
// message (see MainWindow::createSession()).
constexpr qsizetype kMaxTitleLength = 40;
// A request that takes longer than this is given up: a title is cosmetic and
// must never keep a backend around forever.
constexpr int kTimeoutMs = 30000;

// Characters models wrap titles in ("Title: \"Qt 6 migration\"" or
// "**Qt 6 migration**").
bool isDecoration(QChar character) {
    static const QString decorations = QStringLiteral("\"'`*\u201c\u201d\u2018\u2019\u00ab\u00bb");
    return decorations.contains(character);
}

// Closing punctuation is noise at the end of a title; a question or
// exclamation mark is kept because it can carry meaning.
bool isTrailingNoise(QChar character) {
    return QStringLiteral(".:;,\u2026").contains(character);
}

QString titlePrompt(const QString &transcript) {
    return QStringLiteral("You name chat conversations between a user and an assistant.\n"
                          "Answer with the title only: at most six words, in the language of "
                          "the conversation, without quotes and without closing punctuation.\n"
                          "\n"
                          "Conversation:\n"
                          "%1\n"
                          "\n"
                          "Title:")
        .arg(transcript);
}

} // namespace

ChatTitleGenerator::ChatTitleGenerator(QObject *parent) : QObject(parent) {
    m_timeout.setSingleShot(true);
    connect(&m_timeout, &QTimer::timeout, this, [this]() {
        // A stream that never ends is abandoned, not just ignored: its backend
        // would keep writing into the scratch session otherwise.
        releaseRequest(true);
        emit failed(tr("the title request timed out"));
    });
}

ChatTitleGenerator::~ChatTitleGenerator() {
    // Reached with a request still running only when the application shuts
    // down: no backend signal is being delivered here, so the request can be
    // torn down directly. The backend goes first, it may still reference the
    // scratch session.
    m_timeout.stop();
    m_backend.reset();
    m_scratch.reset();
}

qsizetype ChatTitleGenerator::assistantReplyCount(const QVector<Message> &messages) {
    qsizetype count = 0;
    for (const auto &message : messages) {
        if (message.role != Role::Assistant || !message.error.isEmpty())
            continue;
        if (message.content.trimmed().isEmpty())
            continue;
        ++count;
    }
    return count;
}

bool ChatTitleGenerator::isTitleTurn(qsizetype assistantReplies) {
    return assistantReplies == kFirstTurn || assistantReplies == kThirdTurn;
}

QString ChatTitleGenerator::buildPrompt(const QVector<Message> &messages) {
    QString transcript;
    qsizetype included = 0;
    for (const auto &message : messages) {
        if (included >= kMaxTranscriptMessages)
            break;
        if (message.role != Role::User && message.role != Role::Assistant)
            continue;
        // Only the typed text: attachments and thinking phases would blow up
        // the request without helping the model name the topic.
        QString text = message.content.simplified();
        if (text.isEmpty())
            continue;
        if (text.size() > kMaxTranscriptMessageLength)
            text = text.left(kMaxTranscriptMessageLength) + QStringLiteral("\u2026");
        transcript += QStringLiteral("%1: %2\n")
                          .arg(message.role == Role::User ? QStringLiteral("User")
                                                          : QStringLiteral("Assistant"),
                               text);
        ++included;
    }
    if (transcript.isEmpty())
        return {};
    return titlePrompt(transcript);
}

QString ChatTitleGenerator::sanitizeTitle(const QString &raw) {
    QString title;
    for (const QString &line : raw.split(QLatin1Char('\n'))) {
        title = line.simplified();
        if (!title.isEmpty())
            break;
    }
    if (title.isEmpty())
        return {};
    // Models like to answer "Title: ..." although the prompt asks for the
    // title alone.
    static const QRegularExpression prefix(
        QStringLiteral("^\\s*(?:title|titel|headline)\\s*[:\\-\u2013]\\s*"),
        QRegularExpression::CaseInsensitiveOption);
    title.remove(prefix);
    bool changed = true;
    while (changed && !title.isEmpty()) {
        changed = false;
        title = title.simplified();
        if (!title.isEmpty() && isDecoration(title.front())) {
            title.remove(0, 1);
            changed = true;
        }
        title = title.simplified();
        if (!title.isEmpty() && isDecoration(title.back())) {
            title.chop(1);
            changed = true;
        }
        title = title.simplified();
        if (!title.isEmpty() && isTrailingNoise(title.back())) {
            title.chop(1);
            changed = true;
        }
    }
    if (title.isEmpty())
        return {};
    if (title.size() > kMaxTitleLength)
        title = title.left(kMaxTitleLength) + QStringLiteral("\u2026");
    return title;
}

void ChatTitleGenerator::generate(const BackendConfig &config, const QString &model,
                                  const QVector<Message> &messages) {
    releaseRequest(true);
    m_answer.clear();
    const QString prompt = buildPrompt(messages);
    if (prompt.isEmpty() || model.trimmed().isEmpty()) {
        emit failed(tr("no conversation to derive a title from"));
        return;
    }
    std::unique_ptr<IBackend> backend = m_factory ? m_factory(config) : createBackend(config);
    if (!backend) {
        emit failed(tr("cannot create the backend \"%1\"").arg(config.name));
        return;
    }
    m_backend = std::move(backend);
    m_scratch = std::make_unique<ChatSession>();
    // The backend appends its assistant message to the session it is given;
    // the scratch session keeps that out of the chat's own history.
    m_scratch->appendMessage(Role::User, prompt);
    connect(m_backend.get(), &IBackend::tokenReceived, this,
            [this](const QUuid &, const QString &text) { m_answer = text; });
    connect(m_backend.get(), &IBackend::finished, this,
            [this](const QUuid &) { finishWithAnswer(m_answer); });
    connect(m_backend.get(), &IBackend::failed, this,
            [this](const QUuid &, const QString &error, int) { finishWithError(error); });
    m_timeout.start(kTimeoutMs);
    m_backend->sendMessage(m_scratch.get(), model);
}

void ChatTitleGenerator::cancel() {
    releaseRequest(true);
}

void ChatTitleGenerator::finishWithAnswer(const QString &answer) {
    // Clean up first: the receiver may delete this generator from its
    // titleReady() handler. The accumulated stream stays valid until the next
    // request, so \p answer is still usable afterwards.
    releaseRequest(false);
    const QString title = sanitizeTitle(answer);
    if (title.isEmpty()) {
        emit failed(tr("the model answered without a usable title"));
        return;
    }
    emit titleReady(title);
}

void ChatTitleGenerator::finishWithError(const QString &error) {
    releaseRequest(false);
    emit failed(error);
}

void ChatTitleGenerator::releaseRequest(bool abortBackend) {
    m_timeout.stop();
    if (m_backend) {
        IBackend *backend = m_backend.release();
        // Late signals of an abandoned request must not reach this generator.
        backend->disconnect(this);
        if (abortBackend)
            backend->cancel();
        // A backend must not be deleted while it is still delivering the
        // finished()/failed() signal that got us here, so backend and scratch
        // session go through the event loop instead (the backend first, it may
        // still reference the session).
        backend->deleteLater();
    }
    if (m_scratch) {
        ChatSession *scratch = m_scratch.release();
        scratch->deleteLater();
    }
}

} // namespace okapi
