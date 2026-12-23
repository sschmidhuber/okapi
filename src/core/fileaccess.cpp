#include "core/fileaccess.h"

#include "core/builtinsettings.h"

#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QStringList>

namespace okapi {

namespace {

struct CanonicalPath {
    QString path;
    bool exists = false;
};

QString absolutePath(const QString &path) {
    const QString trimmed = path.trimmed();
    if (trimmed.isEmpty() || !QFileInfo(trimmed).isAbsolute())
        return {};
    return QDir::cleanPath(QFileInfo(trimmed).absoluteFilePath());
}

CanonicalPath canonicalPath(const QString &path) {
    QString current = path;
    QStringList missingParts;
    while (true) {
        const QFileInfo info(current);
        if (info.exists()) {
            QString resolved = info.canonicalFilePath();
            if (resolved.isEmpty())
                return {};
            const bool exists = missingParts.isEmpty();
            if (!missingParts.isEmpty())
                resolved = QDir(resolved).filePath(missingParts.join(QDir::separator()));
            return {.path = QDir::cleanPath(resolved), .exists = exists};
        }
        if (info.isSymLink() || info.fileName().isEmpty())
            return {};
        missingParts.prepend(info.fileName());
        const QString parent = info.absolutePath();
        if (parent == current)
            return {};
        current = parent;
    }
}

bool isWithin(const QString &path, const QString &directory) {
#ifdef Q_OS_WIN
    const Qt::CaseSensitivity sensitivity = Qt::CaseInsensitive;
#else
    const Qt::CaseSensitivity sensitivity = Qt::CaseSensitive;
#endif
    const QString cleanDirectory = QDir::cleanPath(directory);
    if (cleanDirectory.endsWith(QDir::separator()))
        return path.startsWith(cleanDirectory, sensitivity);
    return path.compare(cleanDirectory, sensitivity) == 0 ||
           path.startsWith(cleanDirectory + QDir::separator(), sensitivity);
}

QString failure(QString *error, const QString &message) {
    if (error)
        *error = message;
    return {};
}

} // namespace

BuiltinFileAccess::BuiltinFileAccess(const BuiltinSettings *settings) : m_settings(settings) {}

QString BuiltinFileAccess::resolveReadPath(const QString &path, QString *error) const {
    return resolvePath(path, Permission::Read, error);
}

QString BuiltinFileAccess::resolveWritePath(const QString &path, QString *error) const {
    return resolvePath(path, Permission::Write, error);
}

bool BuiltinFileAccess::canRead(const QString &path) const {
    return !resolveReadPath(path).isEmpty();
}

bool BuiltinFileAccess::canWrite(const QString &path) const {
    return !resolveWritePath(path).isEmpty();
}

QString BuiltinFileAccess::resolvePath(const QString &path, Permission permission,
                                       QString *error) const {
    if (error)
        error->clear();
    const QString requested = absolutePath(path);
    if (requested.isEmpty())
        return failure(error, QObject::tr("The file path must be absolute and must not be empty."));
    if (permission == Permission::Write && QFileInfo(requested).isSymLink())
        return failure(error, QObject::tr("A symbolic link cannot be used as a write target."));

    const CanonicalPath resolved = canonicalPath(requested);
    if (resolved.path.isEmpty())
        return failure(error, QObject::tr("The file path could not be resolved: %1").arg(path));

    QStringList allowedDirectories;
    if (m_settings) {
        allowedDirectories = m_settings->readWriteDirectories();
        if (permission == Permission::Read)
            allowedDirectories.append(m_settings->readDirectories());
    }
    bool allowed = false;
    for (const QString &directory : allowedDirectories) {
        const QString root = absolutePath(directory);
        if (root.isEmpty())
            continue;
        const CanonicalPath canonicalRoot = canonicalPath(root);
        if (canonicalRoot.path.isEmpty())
            continue;
        const QFileInfo rootInfo(canonicalRoot.path);
        if (rootInfo.exists() && !rootInfo.isDir())
            continue;
        if (isWithin(resolved.path, canonicalRoot.path)) {
            allowed = true;
            break;
        }
    }
    if (!allowed) {
        return failure(error, QObject::tr("Access denied: %1 is outside the directories granted to "
                                          "built-in tools for this operation.")
                                  .arg(path));
    }
    if (permission == Permission::Read && !resolved.exists)
        return failure(error, QObject::tr("File does not exist: %1").arg(path));
    return resolved.path;
}

} // namespace okapi
