#include "core/filetrash.h"

#include "core/mcplaunch.h"

#include <QFile>
#include <QObject>

#ifdef Q_OS_LINUX
#include <QDBusConnection>
#include <QDBusUnixFileDescriptor>
#include <QMetaType>
#include <QVariant>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#endif

#include <utility>

namespace okapi {

namespace {

TrashResult failure(const QString &message) {
    return {.error = message};
}

TrashResult nativeTrash(const QString &path) {
    TrashResult result;
    result.success = QFile::moveToTrash(path, &result.trashPath);
    if (!result.success)
        result.error = QObject::tr("Could not move file %1 to the trash.").arg(path);
    return result;
}

TrashResult portalTrash(const QString &path) {
#ifdef Q_OS_LINUX
    return moveToTrashViaPortal(path);
#else
    Q_UNUSED(path)
    return failure(QObject::tr("The Flatpak trash portal is unavailable on this platform."));
#endif
}

#ifdef Q_OS_LINUX
constexpr int kPortalTimeoutMs = 10000;

TrashResult portalReplyResult(const QString &path, const QDBusMessage &reply) {
    if (reply.type() == QDBusMessage::ErrorMessage) {
        const QString detail =
            reply.errorMessage().isEmpty() ? reply.errorName() : reply.errorMessage();
        return failure(QObject::tr("The Flatpak trash portal failed for %1: %2").arg(path, detail));
    }
    if (reply.type() != QDBusMessage::ReplyMessage)
        return failure(
            QObject::tr("The Flatpak trash portal returned no response for %1.").arg(path));
    const QList<QVariant> arguments = reply.arguments();
    if (arguments.size() != 1 || arguments.constFirst().metaType().id() != QMetaType::UInt)
        return failure(
            QObject::tr("The Flatpak trash portal returned an invalid response for %1.").arg(path));
    if (arguments.constFirst().toUInt() != 1)
        return failure(
            QObject::tr("The Flatpak trash portal could not move %1 to the trash.").arg(path));
    return {.success = true};
}
#endif

} // namespace

FileTrash::FileTrash()
    : FileTrash(isFlatpakSandbox(), Operation(portalTrash), Operation(nativeTrash)) {}

FileTrash::FileTrash(bool sandboxed, Operation portalOperation, Operation nativeOperation)
    : m_sandboxed(sandboxed), m_portalOperation(std::move(portalOperation)),
      m_nativeOperation(std::move(nativeOperation)) {}

TrashResult FileTrash::moveToTrash(const QString &path) const {
    const Operation &operation = m_sandboxed ? m_portalOperation : m_nativeOperation;
    if (!operation)
        return failure(QObject::tr("No trash backend is available."));
    return operation(path);
}

#ifdef Q_OS_LINUX
TrashResult moveToTrashViaPortal(const QString &path, const TrashPortalCall &call) {
    const QByteArray encodedPath = QFile::encodeName(path);
    int flags = O_RDONLY | O_CLOEXEC;
#ifdef O_PATH
    flags |= O_PATH;
#endif
    const int fd = open(encodedPath.constData(), flags);
    if (fd < 0) {
        return failure(QObject::tr("Could not open file %1 for the trash portal: %2")
                           .arg(path, QString::fromLocal8Bit(std::strerror(errno))));
    }

    QDBusUnixFileDescriptor descriptor;
    descriptor.giveFileDescriptor(fd);
    if (!descriptor.isValid())
        return failure(QObject::tr("Could not prepare file %1 for the trash portal.").arg(path));

    QDBusMessage message = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.portal.Desktop"),
        QStringLiteral("/org/freedesktop/portal/desktop"),
        QStringLiteral("org.freedesktop.portal.Trash"), QStringLiteral("TrashFile"));
    message << QVariant::fromValue(descriptor);

    QDBusMessage reply;
    if (call) {
        reply = call(message);
    } else {
        const QDBusConnection bus = QDBusConnection::sessionBus();
        if (!bus.isConnected())
            return failure(QObject::tr("The Flatpak trash portal is unavailable."));
        if (!bus.connectionCapabilities().testFlag(QDBusConnection::UnixFileDescriptorPassing))
            return failure(
                QObject::tr("The Flatpak trash portal cannot receive file descriptors."));
        reply = bus.call(message, QDBus::Block, kPortalTimeoutMs);
    }
    return portalReplyResult(path, reply);
}
#endif

} // namespace okapi
