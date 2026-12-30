#include "core/searchtool.h"

#include "core/builtinsettings.h"
#include "core/builtintoolcatalog.h"
#include "core/chatsession.h"
#include "core/fileaccess.h"
#include "core/message.h"

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>

namespace okapi {

namespace {

constexpr auto kSearchTool = "builtin__search_files";

// Bounds that keep a single search from flooding the model context or blocking
// the UI thread on very large trees. All of them only ever *reduce* what is
// reported; the caller can lower maxResults/maxDepth but not raise them past
// the caps.
constexpr int kDefaultMaxResults = 50;
constexpr int kMaxMaxResults = 200;
constexpr int kDefaultMaxDepth = 10;
constexpr int kMaxMaxDepth = 50;
constexpr int kMaxVisitedEntries = 100000;
constexpr int kMaxQueryLength = 200;
constexpr qint64 kMsPerDay = 24LL * 60 * 60 * 1000;

enum class EntryType { Any, File, Directory };
enum class SortField { None, Created, Changed, Name, Size };

struct SearchCriteria {
    QRegularExpression namePattern;
    QString extension; // normalized: lowercase, no leading dot; empty = any
    EntryType type = EntryType::Any;
    bool includeHidden = false;
    bool readableOnly = true;
    bool hasModifiedAfter = false;
    QDateTime modifiedAfter;
    bool hasModifiedBefore = false;
    QDateTime modifiedBefore;
    int maxResults = kDefaultMaxResults;
    int maxDepth = kDefaultMaxDepth;
    SortField sortField = SortField::None;
    bool sortDescending = false;
};

struct SearchState {
    const BuiltinFileAccess *access = nullptr;
    const SearchCriteria *criteria = nullptr;
    QList<QFileInfo> matches;
    int visited = 0;
    bool truncated = false;
};

bool failure(QString *error, const QString &message) {
    if (error)
        *error = message;
    return false;
}

QRegularExpression buildNamePattern(const QString &query, bool caseSensitive, QString *error) {
    QString pattern;
    if (query.contains(QLatin1Char('*')) || query.contains(QLatin1Char('?'))) {
        pattern = QRegularExpression::wildcardToRegularExpression(query);
    } else {
        pattern =
            QLatin1String("\\A.*") + QRegularExpression::escape(query) + QLatin1String(".*\\z");
    }
    QRegularExpression re(pattern);
    if (!caseSensitive)
        re.setPatternOptions(re.patternOptions() | QRegularExpression::CaseInsensitiveOption);
    if (!re.isValid()) {
        failure(error, QObject::tr(R"msg(The search pattern is not valid: %1)msg").arg(query));
        return {};
    }
    return re;
}

bool parseDate(const QJsonObject &arguments, const QString &key, QDateTime *out, bool *present,
               QString *error) {
    const QString text = arguments.value(key).toString().trimmed();
    if (text.isEmpty()) {
        *present = false;
        return true;
    }
    const QDateTime parsed = QDateTime::fromString(text, Qt::ISODate);
    if (!parsed.isValid())
        return failure(
            error,
            QObject::tr(R"msg(The date "%1" for "%2" is not valid ISO 8601.)msg").arg(text, key));
    *out = parsed;
    *present = true;
    return true;
}

bool parseSortCriteria(const QJsonObject &arguments, SearchCriteria *criteria, QString *error) {
    const QString sortBy = arguments.value(QStringLiteral("sortBy")).toString().trimmed();
    if (sortBy.isEmpty())
        criteria->sortField = SortField::None;
    else if (sortBy == QLatin1String("created"))
        criteria->sortField = SortField::Created;
    else if (sortBy == QLatin1String("changed"))
        criteria->sortField = SortField::Changed;
    else if (sortBy == QLatin1String("name"))
        criteria->sortField = SortField::Name;
    else if (sortBy == QLatin1String("size"))
        criteria->sortField = SortField::Size;
    else
        return failure(
            error,
            QObject::tr(R"msg(The sortBy value "%1" must be created, changed, name, or size.)msg")
                .arg(sortBy));

    const QString sortOrder =
        arguments.value(QStringLiteral("sortOrder")).toString(QStringLiteral("asc"));
    if (sortOrder == QLatin1String("asc"))
        criteria->sortDescending = false;
    else if (sortOrder == QLatin1String("desc"))
        criteria->sortDescending = true;
    else
        return failure(
            error,
            QObject::tr(R"msg(The sortOrder value "%1" must be asc or desc.)msg").arg(sortOrder));
    return true;
}

bool parseCriteria(const QJsonObject &arguments, SearchCriteria *criteria, QString *query,
                   QString *error) {
    *query = arguments.value(QStringLiteral("query")).toString().trimmed();
    if (query->isEmpty())
        return failure(error, QObject::tr(R"msg(Missing required argument "query".)msg"));
    if (query->size() > kMaxQueryLength)
        return failure(error, QObject::tr("The search query is too long."));

    const bool caseSensitive = arguments.value(QStringLiteral("caseSensitive")).toBool(false);
    criteria->namePattern = buildNamePattern(*query, caseSensitive, error);
    if (!criteria->namePattern.isValid())
        return false;

    QString extension = arguments.value(QStringLiteral("extension")).toString().trimmed();
    while (extension.startsWith(QLatin1Char('.')))
        extension.remove(0, 1);
    criteria->extension = extension.toLower();

    const QString type = arguments.value(QStringLiteral("type")).toString(QStringLiteral("any"));
    if (type == QLatin1String("file"))
        criteria->type = EntryType::File;
    else if (type == QLatin1String("directory"))
        criteria->type = EntryType::Directory;
    else if (type == QLatin1String("any"))
        criteria->type = EntryType::Any;
    else
        return failure(
            error,
            QObject::tr(R"msg(The type "%1" must be file, directory, or any.)msg").arg(type));

    criteria->includeHidden = arguments.value(QStringLiteral("includeHidden")).toBool(false);
    criteria->readableOnly = arguments.value(QStringLiteral("readableOnly")).toBool(true);

    if (!parseDate(arguments, QStringLiteral("modifiedAfter"), &criteria->modifiedAfter,
                   &criteria->hasModifiedAfter, error))
        return false;
    if (!parseDate(arguments, QStringLiteral("modifiedBefore"), &criteria->modifiedBefore,
                   &criteria->hasModifiedBefore, error))
        return false;

    // Relative age convenience: maxAgeDays = N means "modified within the last
    // N days", i.e. a lower bound of now - N days. Combined with an explicit
    // modifiedAfter the more restrictive (later) lower bound wins.
    const double maxAgeDays = arguments.value(QStringLiteral("maxAgeDays")).toDouble(-1.0);
    if (maxAgeDays >= 0.0) {
        const auto ageMs = static_cast<qint64>(-maxAgeDays * static_cast<double>(kMsPerDay));
        const QDateTime ageBound = QDateTime::currentDateTime().addMSecs(ageMs);
        if (!criteria->hasModifiedAfter || ageBound > criteria->modifiedAfter) {
            criteria->modifiedAfter = ageBound;
            criteria->hasModifiedAfter = true;
        }
    }
    if (criteria->hasModifiedAfter && criteria->hasModifiedBefore &&
        criteria->modifiedAfter >= criteria->modifiedBefore)
        return failure(error, QObject::tr("modifiedAfter must be earlier than modifiedBefore."));

    const int maxResults = arguments.value(QStringLiteral("maxResults")).toInt(kDefaultMaxResults);
    if (maxResults < 1)
        return failure(error, QObject::tr("maxResults must be at least 1."));
    criteria->maxResults = qMin(maxResults, kMaxMaxResults);

    const int maxDepth = arguments.value(QStringLiteral("maxDepth")).toInt(kDefaultMaxDepth);
    if (maxDepth < 1)
        return failure(error, QObject::tr("maxDepth must be at least 1."));
    criteria->maxDepth = qMin(maxDepth, kMaxMaxDepth);

    return parseSortCriteria(arguments, criteria, error);
}

bool matchesCriteria(const QFileInfo &info, const SearchCriteria &criteria) {
    const bool isDir = info.isDir();
    const bool isFile = info.isFile();
    if (criteria.type == EntryType::File && !isFile)
        return false;
    if (criteria.type == EntryType::Directory && !isDir)
        return false;
    if (!criteria.namePattern.match(info.fileName()).hasMatch())
        return false;
    if (isFile && !criteria.extension.isEmpty() &&
        !info.fileName().endsWith(QLatin1Char('.') + criteria.extension, Qt::CaseInsensitive))
        return false;
    if (criteria.readableOnly && !info.isReadable())
        return false;
    const QDateTime modified = info.lastModified();
    if (criteria.hasModifiedAfter && modified <= criteria.modifiedAfter)
        return false;
    if (criteria.hasModifiedBefore && modified >= criteria.modifiedBefore)
        return false;
    return true;
}

void searchDirectory(const QString &dirPath, int depth, SearchState *state) {
    const SearchCriteria &criteria = *state->criteria;
    if (state->truncated || depth > criteria.maxDepth)
        return;
    const QDir::Filters filter = QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot |
                                 (criteria.includeHidden ? QDir::Hidden : QDir::Filters());
    const QFileInfoList entries = QDir(dirPath).entryInfoList(filter, QDir::Name | QDir::DirsFirst);
    for (const QFileInfo &info : entries) {
        if ((criteria.sortField == SortField::None &&
             state->matches.size() >= criteria.maxResults) ||
            ++state->visited > kMaxVisitedEntries) {
            state->truncated = true;
            return;
        }
        const QString path = info.absoluteFilePath();
        // Report only entries that match every filter and are inside the
        // granted read scope. canRead resolves symlinks, so a link that points
        // outside the allowed directories is never reported.
        if (matchesCriteria(info, criteria) && state->access->canRead(path))
            state->matches.append(info);
        // Recurse into real subdirectories only (never symlinked ones, so a
        // link loop or an out-of-scope target cannot be traversed).
        if (info.isDir() && !info.isSymLink() && depth < criteria.maxDepth) {
            searchDirectory(path, depth + 1, state);
            if (state->truncated)
                return;
        }
    }
}

bool pathWithin(const QString &path, const QString &directory) {
    const QString cleanDir = QDir::cleanPath(directory);
    const QString cleanPath = QDir::cleanPath(path);
    if (cleanPath == cleanDir)
        return true;
    return cleanPath.startsWith(cleanDir + QDir::separator());
}

// Resolve the directories to search through the same permission gate the read
// tool uses, so a search can never start outside the granted read directories.
// An explicit directory must resolve to a directory inside the read scope; when
// it is omitted every granted read directory that exists in this (possibly
// sandboxed) environment is used, skipping roots already covered by a broader
// one to avoid duplicate results.
bool resolveSearchRoots(const BuiltinFileAccess &access, const BuiltinSettings *settings,
                        const QString &requestedDir, QStringList *roots, QString *error) {
    if (!requestedDir.isEmpty()) {
        const QString resolved = access.resolveReadPath(requestedDir, error);
        if (resolved.isEmpty() || !QFileInfo(resolved).isDir()) {
            if (error->isEmpty())
                *error = QObject::tr(R"msg(The search directory is not a directory: %1)msg")
                             .arg(requestedDir);
            return false;
        }
        roots->append(resolved);
        return true;
    }
    QStringList candidates = settings->readDirectories();
    candidates.append(settings->readWriteDirectories());
    for (const QString &candidate : candidates) {
        QString ignored;
        const QString resolved = access.resolveReadPath(candidate, &ignored);
        if (resolved.isEmpty() || !QFileInfo(resolved).isDir())
            continue;
        bool covered = false;
        for (const QString &root : *roots) {
            if (pathWithin(resolved, root)) {
                covered = true;
                break;
            }
        }
        if (!covered)
            roots->append(resolved);
    }
    return true;
}

QDateTime creationTime(const QFileInfo &info) {
    const QDateTime birthTime = info.birthTime();
    return birthTime.isValid() ? birthTime : info.lastModified();
}

template <typename T>
int compareOrdered(const T &left, const T &right) {
    if (left == right)
        return 0;
    return left < right ? -1 : 1;
}

int compareEntries(const QFileInfo &left, const QFileInfo &right, SortField field) {
    switch (field) {
    case SortField::Created: {
        const QDateTime leftTime = creationTime(left);
        const QDateTime rightTime = creationTime(right);
        return compareOrdered(leftTime, rightTime);
    }
    case SortField::Changed: {
        const QDateTime leftTime = left.lastModified();
        const QDateTime rightTime = right.lastModified();
        return compareOrdered(leftTime, rightTime);
    }
    case SortField::Name: {
        const int comparison =
            QString::compare(left.fileName(), right.fileName(), Qt::CaseInsensitive);
        return comparison != 0
                   ? comparison
                   : QString::compare(left.fileName(), right.fileName(), Qt::CaseSensitive);
    }
    case SortField::Size:
        return compareOrdered(left.size(), right.size());
    case SortField::None:
        return 0;
    }
    return 0;
}

void finalizeMatches(SearchState *state) {
    const SearchCriteria &criteria = *state->criteria;
    if (criteria.sortField != SortField::None) {
        std::ranges::sort(
            state->matches, [&criteria](const QFileInfo &left, const QFileInfo &right) {
                const int comparison = compareEntries(left, right, criteria.sortField);
                if (comparison == 0)
                    return left.absoluteFilePath() < right.absoluteFilePath();
                return criteria.sortDescending ? comparison > 0 : comparison < 0;
            });
    }
    if (state->matches.size() > criteria.maxResults) {
        state->matches.resize(criteria.maxResults);
        state->truncated = true;
    }
}

QString buildResultJson(const QString &query, const QStringList &roots, const SearchState &state) {
    QJsonArray matches;
    for (const QFileInfo &info : state.matches) {
        QJsonObject match;
        match.insert(QStringLiteral("path"), info.absoluteFilePath());
        const bool isDir = info.isDir();
        match.insert(QStringLiteral("type"),
                     isDir ? QStringLiteral("directory") : QStringLiteral("file"));
        if (!isDir)
            match.insert(QStringLiteral("size"), info.size());
        match.insert(QStringLiteral("modified"), info.lastModified().toString(Qt::ISODate));
        matches.append(match);
    }

    QJsonObject result;
    result.insert(QStringLiteral("query"), query);
    result.insert(QStringLiteral("count"), matches.size());
    result.insert(QStringLiteral("truncated"), state.truncated);
    QJsonArray searchedRoots;
    for (const QString &root : roots)
        searchedRoots.append(root);
    result.insert(QStringLiteral("roots"), searchedRoots);
    result.insert(QStringLiteral("matches"), matches);
    return QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact));
}

} // namespace

SearchToolProvider::SearchToolProvider(BuiltinSettings *settings, QObject *parent)
    : BuiltinToolProvider(parent), m_settings(settings) {}

bool SearchToolProvider::handlesToolCall(const QString &name) {
    return name == QLatin1String(kSearchTool);
}

QJsonArray SearchToolProvider::availableTools() const {
    if (!m_settings->searchEnabled())
        return {};
    return {BuiltinToolCatalog::tool(QString::fromLatin1(kSearchTool))};
}

bool SearchToolProvider::executeToolCall(ChatSession *session, const ToolCall &call) {
    if (!handlesToolCall(call.name) || !session)
        return false;
    if (!m_settings->searchEnabled()) {
        appendResult(session, call,
                     tr(R"msg(Built-in tool "%1" is disabled by the user.)msg").arg(call.name),
                     true);
        return true;
    }

    SearchCriteria criteria;
    QString query;
    QString error;
    if (!parseCriteria(call.arguments, &criteria, &query, &error)) {
        appendResult(session, call, error, true);
        return true;
    }

    const BuiltinFileAccess access(m_settings);
    QStringList roots;
    const QString requestedDir =
        call.arguments.value(QStringLiteral("directory")).toString().trimmed();
    if (!resolveSearchRoots(access, m_settings, requestedDir, &roots, &error)) {
        appendResult(session, call, error, true);
        return true;
    }
    if (roots.isEmpty()) {
        appendResult(session, call,
                     tr("No readable directory is available to search in this environment."), true);
        return true;
    }

    SearchState state;
    state.access = &access;
    state.criteria = &criteria;
    for (const QString &root : roots) {
        searchDirectory(root, 1, &state);
        if (state.truncated)
            break;
    }
    finalizeMatches(&state);

    appendResult(session, call, buildResultJson(query, roots, state), false);
    return true;
}

void SearchToolProvider::appendResult(ChatSession *session, const ToolCall &call,
                                      const QString &text, bool isError) {
    Message message;
    message.role = Role::Tool;
    message.toolCallId = call.id;
    message.toolName = call.name;
    message.content = text;
    session->appendMessage(message);
    emit toolResultReady(session->id(), call.name, text, isError);
}

} // namespace okapi
