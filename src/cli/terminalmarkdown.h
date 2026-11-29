#pragma once

#include <QByteArray>
#include <QString>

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

} // namespace okapi
