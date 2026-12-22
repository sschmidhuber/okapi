#include "core/filetool.h"

#include "core/builtinsettings.h"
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
constexpr auto kWriteTool = "builtin__write_file";

QJsonObject stringProperty(const QString &description) {
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("string")},
        {QStringLiteral("description"), description},
    };
}

QJsonObject toolSchema(const QString &name, const QString &description,
                       const QJsonObject &properties, const QJsonArray &required) {
    const QJsonObject parameters{
        {QStringLiteral("type"), QStringLiteral("object")},
        {QStringLiteral("properties"), properties},
        {QStringLiteral("required"), required},
        {QStringLiteral("additionalProperties"), false},
    };
    const QJsonObject function{
        {QStringLiteral("name"), name},
        {QStringLiteral("description"), description},
        {QStringLiteral("parameters"), parameters},
    };
    return QJsonObject{
        {QStringLiteral("type"), QStringLiteral("function")},
        {QStringLiteral("function"), function},
    };
}

bool validateReadArguments(const QJsonObject &arguments, QString *path, QString *error) {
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

FileToolProvider::FileToolProvider(BuiltinSettings *settings, QObject *parent)
    : BuiltinToolProvider(parent), m_settings(settings) {}

bool FileToolProvider::handlesToolCall(const QString &name) {
    return name == QLatin1String(kReadTool) || name == QLatin1String(kWriteTool);
}

QJsonArray FileToolProvider::availableTools() const {
    QJsonArray tools;
    if (m_settings->readFilesEnabled()) {
        tools.append(toolSchema(
            QString::fromLatin1(kReadTool),
            tr("Read a file from an allowed directory and return JSON containing its path and "
               "extracted text. Supports the same text, HTML, PDF, image/OCR, Office, archive, "
               "and e-mail formats as Okapi attachments, subject to the features available in "
               "this build. Read/write directories are readable as well."),
            QJsonObject{
                {QStringLiteral("path"), stringProperty(tr("Absolute path of the file to read."))},
            },
            QJsonArray{QStringLiteral("path")}));
    }
    if (m_settings->writeFilesEnabled()) {
        QJsonObject mode = stringProperty(
            tr("create fails when the file exists, replace atomically replaces or creates it, "
               "and append adds to it or creates it."));
        mode.insert(QStringLiteral("enum"),
                    QJsonArray{QStringLiteral("create"), QStringLiteral("replace"),
                               QStringLiteral("append")});
        tools.append(toolSchema(
            QString::fromLatin1(kWriteTool),
            tr("Create, replace, or append a UTF-8 text file in an allowed read/write "
               "directory. Suitable for plain text, Markdown, JSON, XML, source code, and other "
               "text formats. Existing binary files are never modified."),
            QJsonObject{
                {QStringLiteral("path"),
                 stringProperty(tr("Absolute path of the text file to write."))},
                {QStringLiteral("content"), stringProperty(tr("The complete UTF-8 text content."))},
                {QStringLiteral("mode"), mode},
            },
            QJsonArray{QStringLiteral("path"), QStringLiteral("content"), QStringLiteral("mode")}));
    }
    return tools;
}

bool FileToolProvider::executeToolCall(ChatSession *session, const ToolCall &call) {
    if (!handlesToolCall(call.name) || !session)
        return false;
    if (call.name == QLatin1String(kReadTool))
        executeRead(session, call);
    else
        executeWrite(session, call);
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
    if (!validateReadArguments(call.arguments, &path, &error)) {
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

void FileToolProvider::appendResult(ChatSession *session, const ToolCall &call, const QString &text,
                                    bool isError) {
    Message message;
    message.role = Role::Tool;
    message.toolCallId = call.id;
    message.toolName = call.name;
    message.content = text;
    session->appendMessage(message);
    emit toolResultReady(session->id(), call.name, text, isError);
}

} // namespace okapi
