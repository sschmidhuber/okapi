#include "core/filetool.h"

#include "core/attachmentopener.h"
#include "core/builtinsettings.h"
#include "core/builtintoolcatalog.h"
#include "core/chatsession.h"
#include "core/fileaccess.h"
#include "core/message.h"
#include "core/textextractor.h"

#include <QByteArrayView>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <utility>

namespace okapi {

namespace {

constexpr auto kReadTool = "builtin__read_file";
constexpr auto kOpenTool = "builtin__open_file";
constexpr auto kWriteTool = "builtin__write_file";
constexpr auto kDeleteTool = "builtin__delete_file";

bool validatePathArguments(const QJsonObject &arguments, QString *path, QString *error) {
    for (auto it = arguments.constBegin(); it != arguments.constEnd(); ++it) {
        if (it.key() != QLatin1String("path")) {
            *error = QObject::tr("Unknown argument \"%1\".").arg(it.key());
            return false;
        }
    }
    const QJsonValue pathValue = arguments.value(QStringLiteral("path"));
    if (!pathValue.isString() || pathValue.toString().trimmed().isEmpty()) {
        *error = QObject::tr("The path argument must be a non-empty string.");
        return false;
    }
    *path = pathValue.toString();
    return true;
}

bool validateWriteArguments(const QJsonObject &arguments, QString *path, QString *content,
                            QString *mode, QString *error) {
    for (auto it = arguments.constBegin(); it != arguments.constEnd(); ++it) {
        if (it.key() != QLatin1String("path") && it.key() != QLatin1String("content") &&
            it.key() != QLatin1String("mode")) {
            *error = QObject::tr("Unknown argument \"%1\".").arg(it.key());
            return false;
        }
    }
    const QJsonValue pathValue = arguments.value(QStringLiteral("path"));
    const QJsonValue contentValue = arguments.value(QStringLiteral("content"));
    const QJsonValue modeValue = arguments.value(QStringLiteral("mode"));
    if (!pathValue.isString() || pathValue.toString().trimmed().isEmpty()) {
        *error = QObject::tr("The path argument must be a non-empty string.");
        return false;
    }
    if (!contentValue.isString()) {
        *error = QObject::tr("The content argument must be a string.");
        return false;
    }
    if (!modeValue.isString()) {
        *error = QObject::tr("The mode argument must be create, replace, or append.");
        return false;
    }
    *mode = modeValue.toString();
    if (*mode != QLatin1String("create") && *mode != QLatin1String("replace") &&
        *mode != QLatin1String("append")) {
        *error = QObject::tr("The mode argument must be create, replace, or append.");
        return false;
    }
    *path = pathValue.toString();
    *content = contentValue.toString();
    return true;
}

bool writeAll(QIODevice *device, const QByteArray &content) {
    QByteArrayView remaining(content);
    while (!remaining.isEmpty()) {
        const qint64 written = device->write(remaining.data(), remaining.size());
        if (written <= 0)
            return false;
        remaining = remaining.sliced(written);
    }
    return true;
}

bool createFile(const QString &path, const QByteArray &content, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        *error = QObject::tr("Could not create file %1: %2").arg(path, file.errorString());
        return false;
    }
    const bool written = writeAll(&file, content) && file.flush();
    if (!written) {
        *error = QObject::tr("Could not write file %1: %2").arg(path, file.errorString());
        file.close();
        QFile::remove(path);
        return false;
    }
    return true;
}

bool replaceFile(const QString &path, const QByteArray &content, QString *error) {
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QObject::tr("Could not replace file %1: %2").arg(path, file.errorString());
        return false;
    }
    if (!writeAll(&file, content) || !file.commit()) {
        *error = QObject::tr("Could not replace file %1: %2").arg(path, file.errorString());
        file.cancelWriting();
        return false;
    }
    return true;
}

bool appendFile(const QString &path, const QByteArray &content, QString *error) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append)) {
        *error = QObject::tr("Could not append to file %1: %2").arg(path, file.errorString());
        return false;
    }
    if (!writeAll(&file, content) || !file.flush()) {
        *error = QObject::tr("Could not append to file %1: %2").arg(path, file.errorString());
        return false;
    }
    return true;
}

bool writeText(const BuiltinSettings *settings, const QString &path, const QString &content,
               const QString &mode, QString *resolvedPath, QString *error) {
    const BuiltinFileAccess access(settings);
    QString resolved = access.resolveWritePath(path, error);
    if (resolved.isEmpty())
        return false;
    QFileInfo targetInfo(resolved);
    if (targetInfo.exists() && !targetInfo.isFile()) {
        *error = QObject::tr("The write target is not a regular file: %1").arg(path);
        return false;
    }
    const bool exists = targetInfo.exists();
    if (mode == QLatin1String("create") && exists) {
        *error =
            QObject::tr("The file already exists; use replace or append instead: %1").arg(path);
        return false;
    }
    if (exists && targetInfo.size() > 0 && !TextExtractor::isTextFile(resolved)) {
        *error = QObject::tr("Refusing to modify a binary or non-text file: %1").arg(path);
        return false;
    }
    if (!QDir().mkpath(targetInfo.absolutePath())) {
        *error = QObject::tr("Could not create the parent directory for: %1").arg(path);
        return false;
    }

    resolved = access.resolveWritePath(resolved, error);
    if (resolved.isEmpty())
        return false;
    targetInfo = QFileInfo(resolved);
    if (targetInfo.exists() && !targetInfo.isFile()) {
        *error = QObject::tr("The write target is not a regular file: %1").arg(path);
        return false;
    }

    const QByteArray utf8 = content.toUtf8();
    bool success = false;
    if (mode == QLatin1String("create"))
        success = createFile(resolved, utf8, error);
    else if (mode == QLatin1String("replace"))
        success = replaceFile(resolved, utf8, error);
    else
        success = appendFile(resolved, utf8, error);
    if (!success)
        return false;
    *resolvedPath = std::move(resolved);
    return true;
}

} // namespace

FileToolProvider::FileToolProvider(BuiltinSettings *settings, QObject *parent, FileTrash fileTrash,
                                   OpenFileOperation openFile)
    : BuiltinToolProvider(parent), m_settings(settings), m_fileTrash(std::move(fileTrash)),
      m_openFile(std::move(openFile)) {
    if (!m_openFile) {
        m_openFile = [](const QString &path, QString *error) {
            return AttachmentOpener::open(path, error);
        };
    }
}

bool FileToolProvider::handlesToolCall(const QString &name) {
    return name == QLatin1String(kReadTool) || name == QLatin1String(kOpenTool) ||
           name == QLatin1String(kWriteTool) || name == QLatin1String(kDeleteTool);
}

QJsonArray FileToolProvider::availableTools() const {
    QJsonArray tools;
    if (m_settings->readFilesEnabled())
        tools.append(BuiltinToolCatalog::tool(QString::fromLatin1(kReadTool)));
    if (m_settings->openFilesEnabled())
        tools.append(BuiltinToolCatalog::tool(QString::fromLatin1(kOpenTool)));
    if (m_settings->writeFilesEnabled())
        tools.append(BuiltinToolCatalog::tool(QString::fromLatin1(kWriteTool)));
    if (m_settings->deleteFilesEnabled())
        tools.append(BuiltinToolCatalog::tool(QString::fromLatin1(kDeleteTool)));
    return tools;
}

bool FileToolProvider::executeToolCall(ChatSession *session, const ToolCall &call) {
    if (!handlesToolCall(call.name) || !session)
        return false;
    if (call.name == QLatin1String(kReadTool))
        executeRead(session, call);
    else if (call.name == QLatin1String(kOpenTool))
        executeOpen(session, call);
    else if (call.name == QLatin1String(kWriteTool))
        executeWrite(session, call);
    else
        executeDelete(session, call);
    return true;
}

void FileToolProvider::executeRead(ChatSession *session, const ToolCall &call) {
    if (!m_settings->readFilesEnabled()) {
        appendResult(session, call,
                     tr("Built-in tool \"%1\" is disabled by the user.").arg(call.name), true);
        return;
    }
    QString path;
    QString error;
    if (!validatePathArguments(call.arguments, &path, &error)) {
        appendResult(session, call, error, true);
        return;
    }
    const BuiltinFileAccess access(m_settings);
    const QString resolved = access.resolveReadPath(path, &error);
    if (resolved.isEmpty()) {
        appendResult(session, call, error, true);
        return;
    }
    if (!QFileInfo(resolved).isFile()) {
        appendResult(session, call, tr("The read target is not a regular file: %1").arg(path),
                     true);
        return;
    }

    const QString suffix = QFileInfo(resolved).suffix().toLower();
    if (ImagePreprocessor::supportedSuffixes().contains(suffix)) {
        auto image = ImagePreprocessor::processFileForVision(resolved, &error);
        if (!image) {
            appendResult(session, call, error, true);
            return;
        }
        const QJsonObject result{
            {QStringLiteral("path"), resolved},
            {QStringLiteral("type"), QStringLiteral("image")},
            {QStringLiteral("mimeType"), image->mimeType},
            {QStringLiteral("width"), image->width},
            {QStringLiteral("height"), image->height},
            {QStringLiteral("resized"), image->resized},
        };
        appendResult(session, call,
                     QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)), false,
                     {std::move(*image)});
        return;
    }

    const QString text = TextExtractor::extractFromFile(resolved, &error);
    if (!error.isEmpty()) {
        appendResult(session, call, error, true);
        return;
    }
    const QJsonObject result{
        {QStringLiteral("path"), resolved},
        {QStringLiteral("text"), text},
    };
    appendResult(session, call,
                 QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)), false);
}

void FileToolProvider::executeOpen(ChatSession *session, const ToolCall &call) {
    if (!m_settings->openFilesEnabled()) {
        appendResult(session, call,
                     tr("Built-in tool \"%1\" is disabled by the user.").arg(call.name), true);
        return;
    }
    QString path;
    QString error;
    if (!validatePathArguments(call.arguments, &path, &error)) {
        appendResult(session, call, error, true);
        return;
    }
    const BuiltinFileAccess access(m_settings);
    const QString resolved = access.resolveReadPath(path, &error);
    if (resolved.isEmpty()) {
        appendResult(session, call, error, true);
        return;
    }
    const QFileInfo targetInfo(resolved);
    if (!targetInfo.exists()) {
        appendResult(session, call, tr("File does not exist: %1").arg(path), true);
        return;
    }
    if (!targetInfo.isFile() || targetInfo.isDir()) {
        appendResult(session, call, tr("The open target is not a regular file: %1").arg(path),
                     true);
        return;
    }
    if (!targetInfo.isReadable()) {
        appendResult(session, call, tr("The file is not readable: %1").arg(path), true);
        return;
    }
    if (!m_openFile(resolved, &error)) {
        appendResult(session, call,
                     error.isEmpty() ? tr("Could not open file: %1").arg(path) : error, true);
        return;
    }
    const QJsonObject result{
        {QStringLiteral("path"), resolved},
        {QStringLiteral("opened"), true},
    };
    appendResult(session, call,
                 QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)), false);
}

void FileToolProvider::executeWrite(ChatSession *session, const ToolCall &call) {
    if (!m_settings->writeFilesEnabled()) {
        appendResult(session, call,
                     tr("Built-in tool \"%1\" is disabled by the user.").arg(call.name), true);
        return;
    }
    QString path;
    QString content;
    QString mode;
    QString error;
    if (!validateWriteArguments(call.arguments, &path, &content, &mode, &error)) {
        appendResult(session, call, error, true);
        return;
    }
    QString resolved;
    if (!writeText(m_settings, path, content, mode, &resolved, &error)) {
        appendResult(session, call, error, true);
        return;
    }
    appendResult(
        session, call,
        tr("%1 succeeded for %2 (%3 bytes).").arg(mode, resolved).arg(content.toUtf8().size()),
        false);
}

void FileToolProvider::executeDelete(ChatSession *session, const ToolCall &call) {
    if (!m_settings->deleteFilesEnabled()) {
        appendResult(session, call,
                     tr("Built-in tool \"%1\" is disabled by the user.").arg(call.name), true);
        return;
    }
    QString path;
    QString error;
    if (!validatePathArguments(call.arguments, &path, &error)) {
        appendResult(session, call, error, true);
        return;
    }
    const BuiltinFileAccess access(m_settings);
    const QString resolved = access.resolveWritePath(path, &error);
    if (resolved.isEmpty()) {
        appendResult(session, call, error, true);
        return;
    }
    const QFileInfo targetInfo(resolved);
    if (!targetInfo.exists()) {
        appendResult(session, call, tr("File does not exist: %1").arg(path), true);
        return;
    }
    if (!targetInfo.isFile() || targetInfo.isDir()) {
        appendResult(session, call, tr("The delete target is not a regular file: %1").arg(path),
                     true);
        return;
    }
    const TrashResult trash = m_fileTrash.moveToTrash(resolved);
    if (!trash.success) {
        appendResult(session, call,
                     trash.error.isEmpty() ? tr("Could not move file %1 to the trash.").arg(path)
                                           : trash.error,
                     true);
        return;
    }
    const QJsonObject result{
        {QStringLiteral("path"), resolved},
        {QStringLiteral("deleted"), true},
        {QStringLiteral("trashPath"), trash.trashPath},
    };
    appendResult(session, call,
                 QString::fromUtf8(QJsonDocument(result).toJson(QJsonDocument::Compact)), false);
}

void FileToolProvider::appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                                    bool isError, const QVector<ImageAttachment> &images) {
    Message message;
    message.role = Role::Tool;
    message.toolCallId = call.id;
    message.toolName = call.name;
    message.content = text;
    message.images = images;
    session->appendMessage(message);
    emit toolResultReady(session->id(), call.name, text, isError);
}

} // namespace okapi
