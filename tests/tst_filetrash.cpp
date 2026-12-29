#include "core/filetrash.h"

#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

#ifdef Q_OS_LINUX
#include <QDBusUnixFileDescriptor>
#include <QMetaType>
#include <QVariant>
#endif

using namespace okapi;

namespace {

void writeFixture(const QString &path, const QByteArray &content) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        qFatal("Could not create file trash test fixture");
    file.write(content);
}

} // namespace

class TestFileTrash : public QObject {
    Q_OBJECT

private slots:
    void nativeBackendIsUsedOutsideFlatpak();
    void portalBackendIsUsedInsideFlatpak();
    void portalFailureDoesNotUseNativeFallback();
#ifdef Q_OS_LINUX
    void portalCallPassesFileDescriptor();
    void portalRejectsFailureResults();
    void portalHandlesDBusErrors();
    void portalRejectsMalformedReplies();
    void portalOpenFailureDoesNotCallPortal();
#endif
};

void TestFileTrash::nativeBackendIsUsedOutsideFlatpak() {
    int portalCalls = 0;
    int nativeCalls = 0;
    FileTrash trash(
        false,
        [&](const QString &) {
            ++portalCalls;
            return TrashResult{.success = true};
        },
        [&](const QString &path) {
            ++nativeCalls;
            return TrashResult{.success = true, .trashPath = path + QStringLiteral(".trash")};
        });

    const TrashResult result = trash.moveToTrash(QStringLiteral("/tmp/file"));
    QVERIFY(result.success);
    QCOMPARE(result.trashPath, QStringLiteral("/tmp/file.trash"));
    QCOMPARE(portalCalls, 0);
    QCOMPARE(nativeCalls, 1);
}

void TestFileTrash::portalBackendIsUsedInsideFlatpak() {
    int portalCalls = 0;
    int nativeCalls = 0;
    FileTrash trash(
        true,
        [&](const QString &) {
            ++portalCalls;
            return TrashResult{.success = true};
        },
        [&](const QString &) {
            ++nativeCalls;
            return TrashResult{.success = true, .trashPath = QStringLiteral("native")};
        });

    const TrashResult result = trash.moveToTrash(QStringLiteral("/tmp/file"));
    QVERIFY(result.success);
    QVERIFY(result.trashPath.isEmpty());
    QCOMPARE(portalCalls, 1);
    QCOMPARE(nativeCalls, 0);
}

void TestFileTrash::portalFailureDoesNotUseNativeFallback() {
    int nativeCalls = 0;
    FileTrash trash(
        true, [](const QString &) { return TrashResult{.error = QStringLiteral("portal denied")}; },
        [&](const QString &) {
            ++nativeCalls;
            return TrashResult{.success = true};
        });

    const TrashResult result = trash.moveToTrash(QStringLiteral("/tmp/file"));
    QVERIFY(!result.success);
    QCOMPARE(result.error, QStringLiteral("portal denied"));
    QCOMPARE(nativeCalls, 0);
}

#ifdef Q_OS_LINUX
void TestFileTrash::portalCallPassesFileDescriptor() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.txt"));
    writeFixture(path, QByteArrayLiteral("delete me"));
    QDBusMessage captured;
    const TrashPortalCall call = [&](const QDBusMessage &message) {
        captured = message;
        return message.createReply(QVariant::fromValue(1U));
    };

    const TrashResult result = moveToTrashViaPortal(path, call);
    QVERIFY2(result.success, qPrintable(result.error));
    QVERIFY(result.trashPath.isEmpty());
    QVERIFY(captured.type() == QDBusMessage::MethodCallMessage);
    QCOMPARE(captured.service(), QStringLiteral("org.freedesktop.portal.Desktop"));
    QCOMPARE(captured.path(), QStringLiteral("/org/freedesktop/portal/desktop"));
    QCOMPARE(captured.interface(), QStringLiteral("org.freedesktop.portal.Trash"));
    QCOMPARE(captured.member(), QStringLiteral("TrashFile"));
    const QList<QVariant> arguments = captured.arguments();
    QCOMPARE(arguments.size(), 1);
    QVERIFY(arguments.constFirst().metaType().id() ==
            QMetaType::fromType<QDBusUnixFileDescriptor>().id());
    const auto descriptor = arguments.constFirst().value<QDBusUnixFileDescriptor>();
    QVERIFY(descriptor.isValid());
    const QString descriptorPath =
        QStringLiteral("/proc/self/fd/%1").arg(descriptor.fileDescriptor());
    QCOMPARE(QFileInfo(descriptorPath).symLinkTarget(), QFileInfo(path).canonicalFilePath());
    QVERIFY(QFileInfo::exists(path));
}

void TestFileTrash::portalRejectsFailureResults() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.txt"));
    writeFixture(path, QByteArrayLiteral("keep me"));

    for (const quint32 value : {0U, 2U}) {
        const TrashResult result = moveToTrashViaPortal(path, [value](const QDBusMessage &message) {
            return message.createReply(QVariant::fromValue(value));
        });
        QVERIFY(!result.success);
        QVERIFY(result.error.contains(QStringLiteral("could not move")));
        QVERIFY(QFileInfo::exists(path));
    }
}

void TestFileTrash::portalHandlesDBusErrors() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.txt"));
    writeFixture(path, QByteArrayLiteral("keep me"));
    const TrashPortalCall call = [](const QDBusMessage &message) {
        return message.createErrorReply(QStringLiteral("org.freedesktop.portal.Error.Failed"),
                                        QStringLiteral("denied"));
    };

    const TrashResult result = moveToTrashViaPortal(path, call);
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("denied")));
    QVERIFY(QFileInfo::exists(path));
}

void TestFileTrash::portalRejectsMalformedReplies() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("note.txt"));
    writeFixture(path, QByteArrayLiteral("keep me"));
    const TrashPortalCall call = [](const QDBusMessage &message) {
        return message.createReply(QStringLiteral("unexpected"));
    };

    const TrashResult result = moveToTrashViaPortal(path, call);
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("invalid response")));
    QVERIFY(QFileInfo::exists(path));
}

void TestFileTrash::portalOpenFailureDoesNotCallPortal() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    bool called = false;
    const TrashPortalCall call = [&](const QDBusMessage &message) {
        called = true;
        return message.createReply(QVariant::fromValue(1U));
    };

    const TrashResult result =
        moveToTrashViaPortal(dir.filePath(QStringLiteral("missing.txt")), call);
    QVERIFY(!result.success);
    QVERIFY(result.error.contains(QStringLiteral("Could not open")));
    QVERIFY(!called);
}
#endif

QTEST_GUILESS_MAIN(TestFileTrash)

#include "tst_filetrash.moc"
