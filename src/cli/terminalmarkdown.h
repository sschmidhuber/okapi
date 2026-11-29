#pragma once

#include <QByteArray>
#include <QString>

#include <memory>

namespace okapi {

struct TerminalMarkdownOptions {
    // ANSI colors on/off. With color disabled the text is still restructured
    // (bullets, table padding, blockquote bars) but without escape codes.
    bool color = true;
};

// Renders a markdown subset (headings, bold/italic/strikethrough, inline
// code, fenced code blocks, links, lists, blockquotes, tables, horizontal
// rules) to terminal output with ANSI escape sequences. Self-contained (no
// QTextDocument/fonts), so it also works in the CLI process which runs on a
// plain QCoreApplication.
[[nodiscard]] QByteArray renderMarkdownTerminal(const QString &markdown,
                                                const TerminalMarkdownOptions &options = {});

// Streaming variant of renderMarkdownTerminal() for token-by-token output:
// feed() accepts arbitrary chunks and appends the rendered output of all
// complete lines to \p out. The last (incomplete) lines are held back, so
// inline markup is never split mid-construct and block constructs that need
// one line of lookahead (tables) are detected correctly. finish() renders
// everything still buffered at the end of the stream.
class TerminalMarkdownStream {
public:
    explicit TerminalMarkdownStream(bool color);
    ~TerminalMarkdownStream();
    TerminalMarkdownStream(const TerminalMarkdownStream &) = delete;
    TerminalMarkdownStream &operator=(const TerminalMarkdownStream &) = delete;

    void feed(const QString &delta, QString &out);
    void finish(QString &out);

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace okapi
