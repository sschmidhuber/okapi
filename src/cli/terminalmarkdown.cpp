#include "cli/terminalmarkdown.h"

#include <QChar>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <vector>

namespace okapi {

namespace {

// Character style for ANSI rendering. color is an ANSI SGR foreground code
// (0 = terminal default); the flags map to the SGR codes 1/3/4/9/2.
struct Style {
    int color = 0;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    bool strike = false;
    bool dim = false;

    [[nodiscard]] bool isPlain() const {
        return color == 0 && !bold && !italic && !underline && !strike && !dim;
    }
    bool operator==(const Style &) const = default;
};

QString ansiSequence(const Style &style) {
    QStringList codes;
    if (style.dim)
        codes << QStringLiteral("2");
    if (style.bold)
        codes << QStringLiteral("1");
    if (style.italic)
        codes << QStringLiteral("3");
    if (style.underline)
        codes << QStringLiteral("4");
    if (style.strike)
        codes << QStringLiteral("9");
    if (style.color != 0)
        codes << QString::number(style.color);
    return QStringLiteral("\x1b[") + codes.join(QLatin1Char(';')) + QLatin1Char('m');
}

[[nodiscard]] bool isEmphasisBody(const QString &inner) {
    return !inner.isEmpty() && !inner.startsWith(QLatin1Char(' ')) &&
           !inner.endsWith(QLatin1Char(' '));
}

// Renders inline markdown (code spans, links, bold/italic/strikethrough) of
// one text fragment; block structure is handled by the caller.
struct InlineRenderer {
    QString *out = nullptr;
    bool color = true;
    Style current;

    void setStyle(const Style &target) {
        if (current == target)
            return;
        const bool wasPlain = current.isPlain();
        current = target;
        if (!color)
            return;
        // No reset needed when coming from the plain style.
        if (!wasPlain)
            *out += QStringLiteral("\x1b[0m");
        if (!target.isPlain())
            *out += ansiSequence(target);
    }

    void render(const QString &text, const Style &base) {
        current = base;
        qsizetype i = 0;
        const qsizetype n = text.size();
        while (i < n) {
            const QChar c = text.at(i);
            if (c == QLatin1Char('\\') && i + 1 < n && text.at(i + 1).isPunct()) {
                *out += text.at(i + 1);
                i += 2;
                continue;
            }
            qsizetype next = tryCodeSpan(text, i, base);
            if (next == 0)
                next = tryLink(text, i, base);
            if (next == 0)
                next = tryStrong(text, i, base);
            if (next == 0)
                next = tryStrike(text, i, base);
            if (next == 0)
                next = tryEmphasis(text, i, base);
            if (next > i) {
                i = next;
                continue;
            }
            *out += c;
            ++i;
        }
    }

    qsizetype tryCodeSpan(const QString &text, qsizetype i, const Style &base) {
        if (text.at(i) != QLatin1Char('`'))
            return 0;
        const qsizetype close = text.indexOf(QLatin1Char('`'), i + 1);
        if (close <= i + 1)
            return 0;
        Style style = base;
        style.color = 36;
        setStyle(style);
        *out += text.mid(i + 1, close - i - 1);
        setStyle(base);
        return close + 1;
    }

    qsizetype tryLink(const QString &text, qsizetype i, const Style &base) {
        if (text.at(i) != QLatin1Char('['))
            return 0;
        const qsizetype labelEnd = text.indexOf(QLatin1Char(']'), i + 1);
        if (labelEnd < 0 || labelEnd + 1 >= text.size() ||
            text.at(labelEnd + 1) != QLatin1Char('('))
            return 0;
        const qsizetype urlEnd = text.indexOf(QLatin1Char(')'), labelEnd + 2);
        if (urlEnd < 0)
            return 0;
        const QString label = text.mid(i + 1, labelEnd - i - 1);
        const QString url = text.mid(labelEnd + 2, urlEnd - labelEnd - 2);
        Style style = base;
        style.underline = true;
        setStyle(style);
        render(label, style);
        setStyle(base);
        if (!url.isEmpty()) {
            Style dimStyle = base;
            dimStyle.dim = true;
            setStyle(dimStyle);
            *out += QStringLiteral(" (%1)").arg(url);
            setStyle(base);
        }
        return urlEnd + 1;
    }

    qsizetype tryStrong(const QString &text, qsizetype i, const Style &base) {
        const QChar c = text.at(i);
        if ((c != QLatin1Char('*') && c != QLatin1Char('_')) || i + 1 >= text.size() ||
            text.at(i + 1) != c)
            return 0;
        const QString marker = text.mid(i, 2);
        const qsizetype close = text.indexOf(marker, i + 2);
        if (close < 0)
            return 0;
        const QString inner = text.mid(i + 2, close - i - 2);
        if (!isEmphasisBody(inner))
            return 0;
        Style style = base;
        style.bold = true;
        setStyle(style);
        render(inner, style);
        setStyle(base);
        return close + 2;
    }

    qsizetype tryStrike(const QString &text, qsizetype i, const Style &base) {
        if (text.at(i) != QLatin1Char('~') || i + 1 >= text.size() ||
            text.at(i + 1) != QLatin1Char('~'))
            return 0;
        const qsizetype close = text.indexOf(QStringLiteral("~~"), i + 2);
        if (close < 0)
            return 0;
        const QString inner = text.mid(i + 2, close - i - 2);
        if (!isEmphasisBody(inner))
            return 0;
        Style style = base;
        style.strike = true;
        setStyle(style);
        render(inner, style);
        setStyle(base);
        return close + 2;
    }

    qsizetype tryEmphasis(const QString &text, qsizetype i, const Style &base) {
        const QChar c = text.at(i);
        if (c != QLatin1Char('*') && c != QLatin1Char('_'))
            return 0;
        // Intra-word underscores (snake_case) are not emphasis.
        const bool openFlank =
            c == QLatin1Char('*') || i == 0 || text.at(i - 1).isSpace() || text.at(i - 1).isPunct();
        if (!openFlank)
            return 0;
        for (qsizetype j = i + 1; j < text.size(); ++j) {
            if (text.at(j) != c || (j + 1 < text.size() && text.at(j + 1) == c))
                continue;
            const QString inner = text.mid(i + 1, j - i - 1);
            if (!isEmphasisBody(inner))
                continue;
            const bool closeFlank = c == QLatin1Char('*') || j + 1 >= text.size() ||
                                    text.at(j + 1).isSpace() || text.at(j + 1).isPunct();
            if (!closeFlank)
                continue;
            Style style = base;
            style.italic = true;
            setStyle(style);
            render(inner, style);
            setStyle(base);
            return j + 1;
        }
        return 0;
    }
};

qsizetype headingLevel(const QString &trimmed) {
    qsizetype level = 0;
    while (level < trimmed.size() && trimmed.at(level) == QLatin1Char('#'))
        ++level;
    if (level == 0 || level > 6)
        return 0;
    if (level < trimmed.size() && trimmed.at(level) != QLatin1Char(' '))
        return 0;
    return level;
}

bool isHorizontalRule(const QString &trimmed) {
    if (trimmed.size() < 3)
        return false;
    const QChar c = trimmed.at(0);
    if (c != QLatin1Char('-') && c != QLatin1Char('*') && c != QLatin1Char('_'))
        return false;
    return std::ranges::all_of(trimmed, [c](const QChar ch) { return ch == c || ch.isSpace(); });
}

struct ListItem {
    QString indent;
    QString marker;
    QString content;
};

bool parseListItem(const QString &line, ListItem &item) {
    qsizetype i = 0;
    while (i < line.size() && line.at(i) == QLatin1Char(' '))
        ++i;
    if (i >= line.size())
        return false;
    const QString indent = line.left(i);
    const QChar c = line.at(i);
    if ((c == QLatin1Char('-') || c == QLatin1Char('*') || c == QLatin1Char('+')) &&
        i + 1 < line.size() && line.at(i + 1) == QLatin1Char(' ')) {
        item = {.indent = indent, .marker = QStringLiteral("\u2022"), .content = line.mid(i + 2)};
        return true;
    }
    qsizetype digits = 0;
    while (i + digits < line.size() && line.at(i + digits).isDigit())
        ++digits;
    if (digits > 0 && i + digits + 1 < line.size() &&
        (line.at(i + digits) == QLatin1Char('.') || line.at(i + digits) == QLatin1Char(')')) &&
        line.at(i + digits + 1) == QLatin1Char(' ')) {
        item = {
            .indent = indent,
            .marker = line.mid(i, digits + 1),
            .content = line.mid(i + digits + 2),
        };
        return true;
    }
    return false;
}

// Splits a table row into cells; "\|" is an escaped literal pipe.
QStringList splitTableRow(const QString &line) {
    QStringList cells;
    QString current;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line.at(i);
        if (c == QLatin1Char('\\') && i + 1 < line.size() && line.at(i + 1) == QLatin1Char('|')) {
            current += QLatin1Char('|');
            ++i;
            continue;
        }
        if (c == QLatin1Char('|')) {
            cells << current.trimmed();
            current.clear();
            continue;
        }
        current += c;
    }
    cells << current.trimmed();
    if (!cells.isEmpty() && cells.first().isEmpty())
        cells.removeFirst();
    if (!cells.isEmpty() && cells.last().isEmpty())
        cells.removeLast();
    return cells;
}

bool isTableSeparator(const QString &line) {
    const QStringList cells = splitTableRow(line);
    bool any = false;
    for (const QString &cell : cells) {
        qsizetype k = 0;
        if (k < cell.size() && cell.at(k) == QLatin1Char(':'))
            ++k;
        qsizetype dashes = 0;
        while (k < cell.size() && cell.at(k) == QLatin1Char('-')) {
            ++k;
            ++dashes;
        }
        if (k < cell.size() && cell.at(k) == QLatin1Char(':'))
            ++k;
        if (k != cell.size() || dashes == 0)
            return false;
        any = true;
    }
    return any;
}

// Renders collected table lines (header, separator, rows) as padded columns.
void renderTableLines(const QStringList &tableLines, InlineRenderer &renderer) {
    QString *out = renderer.out;
    const QStringList header = splitTableRow(tableLines.at(0));
    QVector<QStringList> rows;
    for (qsizetype i = 2; i < tableLines.size(); ++i)
        rows.push_back(splitTableRow(tableLines.at(i)));
    const qsizetype columns = header.size();
    std::vector<qsizetype> widths(static_cast<size_t>(columns), 0);
    const auto grow = [&widths, columns](const QStringList &row) {
        for (qsizetype c = 0; c < columns; ++c) {
            const qsizetype cellSize = c < row.size() ? row.at(c).size() : 0;
            widths.at(static_cast<size_t>(c)) =
                std::max(widths.at(static_cast<size_t>(c)), cellSize);
        }
    };
    grow(header);
    for (const auto &row : rows)
        grow(row);
    const auto renderRow = [&renderer, &widths, columns](const QStringList &row,
                                                         const Style &style) {
        for (qsizetype c = 0; c < columns; ++c) {
            const QString cell = c < row.size() ? row.at(c) : QString();
            renderer.setStyle(style);
            renderer.render(cell, style);
            renderer.setStyle(Style{});
            if (c + 1 < columns)
                *renderer.out +=
                    QString(widths.at(static_cast<size_t>(c)) - cell.size() + 2, QLatin1Char(' '));
        }
        *renderer.out += QLatin1Char('\n');
    };
    renderRow(header, Style{.bold = true});
    Style dim;
    dim.dim = true;
    renderer.setStyle(dim);
    for (qsizetype c = 0; c < columns; ++c) {
        *out += QString(widths.at(static_cast<size_t>(c)), QChar(0x2500));
        if (c + 1 < columns)
            *out += QStringLiteral("  ");
    }
    renderer.setStyle(Style{});
    *out += QLatin1Char('\n');
    for (const auto &row : rows)
        renderRow(row, Style{});
}

} // namespace

struct TerminalMarkdownStream::Impl {
    bool color;
    // Unprocessed text; may end with an incomplete line.
    QString buffer;
    bool inFence = false;
    bool inTable = false;
    // Collected table lines while inTable (header, separator, rows).
    QStringList tableLines;
    InlineRenderer renderer;

    explicit Impl(bool streamColor) : color(streamColor) { renderer.color = streamColor; }

    void feed(const QString &delta, QString &out) {
        buffer += delta;
        process(false, out);
    }

    void finish(QString &out) {
        if (!buffer.isEmpty() && !buffer.endsWith(QLatin1Char('\n')))
            buffer += QLatin1Char('\n');
        process(true, out);
        if (inTable)
            flushTable(out);
    }

    // Renders all complete lines that are safe to render: in streaming mode
    // the last complete line stays buffered (one line of lookahead for
    // tables), plus the possibly-incomplete trailing line; at the end
    // everything goes.
    void process(bool final, QString &out) {
        renderer.out = &out;
        const QStringList lines = buffer.split(QLatin1Char('\n'));
        const qsizetype complete = lines.size() - 1; // last element is partial
        const qsizetype keepBack = final ? 0 : 1;
        const qsizetype limit = qMax<qsizetype>(0, complete - keepBack);
        qsizetype i = 0;
        while (i < limit)
            i += processLine(lines, i, out);
        buffer = lines.mid(i).join(QLatin1Char('\n'));
    }

    // Renders one line; returns how many lines were consumed (a table consumes
    // its separator line as well).
    qsizetype processLine(const QStringList &lines, qsizetype i, QString &out) {
        renderer.out = &out;
        const QString &line = lines.at(i);
        const QString trimmed = line.trimmed();
        if (inTable) {
            if (trimmed.startsWith(QLatin1Char('|'))) {
                tableLines << line;
                return 1;
            }
            flushTable(out);
        }
        if (inFence) {
            if (trimmed.startsWith(QStringLiteral("```"))) {
                inFence = false;
            } else {
                Style style;
                style.color = 90;
                renderer.setStyle(style);
                out += line;
                renderer.setStyle(Style{});
                out += QLatin1Char('\n');
            }
            return 1;
        }
        if (trimmed.startsWith(QStringLiteral("```"))) {
            inFence = true;
            return 1;
        }
        if (trimmed.isEmpty()) {
            out += QLatin1Char('\n');
            return 1;
        }
        const qsizetype level = headingLevel(trimmed);
        if (level > 0) {
            Style style;
            style.bold = true;
            style.underline = level <= 2;
            if (level == 1)
                style.color = 96;
            renderer.setStyle(style);
            renderer.render(trimmed.mid(level).trimmed(), style);
            renderer.setStyle(Style{});
            out += QLatin1Char('\n');
            return 1;
        }
        if (isHorizontalRule(trimmed)) {
            Style style;
            style.dim = true;
            renderer.setStyle(style);
            out += QString(40, QChar(0x2500));
            renderer.setStyle(Style{});
            out += QLatin1Char('\n');
            return 1;
        }
        if (trimmed.startsWith(QLatin1Char('>'))) {
            QString content = trimmed.mid(1);
            if (content.startsWith(QLatin1Char(' ')))
                content.remove(0, 1);
            Style bar;
            bar.color = 34;
            renderer.setStyle(bar);
            out += QStringLiteral("\u2502 ");
            renderer.setStyle(Style{});
            renderer.render(content, Style{});
            renderer.setStyle(Style{});
            out += QLatin1Char('\n');
            return 1;
        }
        if (trimmed.startsWith(QLatin1Char('|')) && i + 1 < lines.size() &&
            isTableSeparator(lines.at(i + 1))) {
            inTable = true;
            tableLines = {line, lines.at(i + 1)};
            return 2;
        }
        ListItem item;
        if (parseListItem(line, item)) {
            out += item.indent;
            Style style;
            style.bold = true;
            renderer.setStyle(style);
            out += item.marker;
            out += QLatin1Char(' ');
            renderer.setStyle(Style{});
            renderer.render(item.content, Style{});
            renderer.setStyle(Style{});
            out += QLatin1Char('\n');
            return 1;
        }
        renderer.render(line, Style{});
        renderer.setStyle(Style{});
        out += QLatin1Char('\n');
        return 1;
    }

    void flushTable(QString &out) {
        renderer.out = &out;
        renderTableLines(tableLines, renderer);
        tableLines.clear();
        inTable = false;
    }
};

TerminalMarkdownStream::TerminalMarkdownStream(bool color)
    : m_impl(std::make_unique<Impl>(color)) {}

TerminalMarkdownStream::~TerminalMarkdownStream() = default;

void TerminalMarkdownStream::feed(const QString &delta, QString &out) {
    m_impl->feed(delta, out);
}

void TerminalMarkdownStream::finish(QString &out) {
    m_impl->finish(out);
}

QByteArray renderMarkdownTerminal(const QString &markdown, const TerminalMarkdownOptions &options) {
    QString out;
    TerminalMarkdownStream stream(options.color);
    stream.feed(markdown, out);
    stream.finish(out);
    return out.toUtf8();
}

} // namespace okapi
