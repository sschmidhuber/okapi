#pragma once

#include <QString>

#include <functional>

#ifdef Q_OS_LINUX
#include <QDBusMessage>
#endif

namespace okapi {

struct TrashResult {
    bool success = false;
    QString trashPath;
    QString error;
};

class FileTrash {
public:
    using Operation = std::function<TrashResult(const QString &)>;

    FileTrash();
    FileTrash(bool sandboxed, Operation portalOperation, Operation nativeOperation);

    [[nodiscard]] TrashResult moveToTrash(const QString &path) const;

private:
    bool m_sandboxed;
    Operation m_portalOperation;
    Operation m_nativeOperation;
};

#ifdef Q_OS_LINUX
using TrashPortalCall = std::function<QDBusMessage(const QDBusMessage &)>;
[[nodiscard]] TrashResult moveToTrashViaPortal(const QString &path,
                                               const TrashPortalCall &call = {});
#endif

} // namespace okapi
