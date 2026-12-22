#include "core/builtinsettings.h"
#include "core/fileaccess.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

using namespace okapi;

namespace {

void writeFile(const QString &path, const QByteArray &content = QByteArrayLiteral("content")) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        qFatal("Could not create file access test fixture");
    file.write(content);
}

} // namespace

class TestFileAccess : public QObject {
    Q_OBJECT

private slots:
    void readAndWriteRootsHaveDistinctPermissions();
    void missingWritePathsStayInsideAllowedTree();
    void relativeTraversalAndPrefixPathsAreRejected();
    void symbolicLinkEscapesAreRejected();
    void emptyAllowlistsDenyAccess();
};

void TestFileAccess::readAndWriteRootsHaveDistinctPermissions() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    const QString readable = root.filePath(QStringLiteral("readable.txt"));
    const QString secret = outside.filePath(QStringLiteral("secret.txt"));
    writeFile(readable);
    writeFile(secret);

    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({});
    BuiltinFileAccess access(&settings);
    QVERIFY(access.canRead(readable));
    QVERIFY(!access.canRead(secret));
    QVERIFY(!access.canWrite(readable));

    settings.setReadDirectories({});
    settings.setReadWriteDirectories({root.path()});
    QVERIFY(access.canRead(readable));
    QVERIFY(access.canWrite(readable));
    QVERIFY(!access.canRead(secret));
    QVERIFY(!access.canWrite(secret));
}

void TestFileAccess::missingWritePathsStayInsideAllowedTree() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    BuiltinSettings settings;
    settings.setReadDirectories({});
    settings.setReadWriteDirectories({root.path()});
    BuiltinFileAccess access(&settings);

    const QString requested = root.filePath(QStringLiteral("new/nested/file.txt"));
    QString error;
    const QString resolved = access.resolveWritePath(requested, &error);
    const QString canonicalRoot = QFileInfo(root.path()).canonicalFilePath();
    QCOMPARE(resolved, QDir(canonicalRoot).filePath(QStringLiteral("new/nested/file.txt")));
    QVERIFY(error.isEmpty());
    QVERIFY(!QFileInfo::exists(resolved));
    QVERIFY(!access.canWrite(outside.filePath(QStringLiteral("new.txt"))));
}

void TestFileAccess::relativeTraversalAndPrefixPathsAreRejected() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    writeFile(root.filePath(QStringLiteral("file.txt")));
    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({root.path()});
    BuiltinFileAccess access(&settings);

    QString error;
    QVERIFY(access.resolveReadPath(QStringLiteral("relative.txt"), &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("absolute")));
    const QString traversal = root.filePath(QStringLiteral("../outside.txt"));
    QVERIFY(access.resolveReadPath(traversal, &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("Access denied")));
    QVERIFY(access.resolveWritePath(traversal, &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("Access denied")));

    const QString prefixSibling = root.path() + QStringLiteral("-other/file.txt");
    QVERIFY(!access.canRead(prefixSibling));
    QVERIFY(!access.canWrite(prefixSibling));
}

void TestFileAccess::symbolicLinkEscapesAreRejected() {
    QTemporaryDir root;
    QTemporaryDir outside;
    QVERIFY(root.isValid());
    QVERIFY(outside.isValid());
    const QString secret = outside.filePath(QStringLiteral("secret.txt"));
    writeFile(secret);
    const QString link = root.filePath(QStringLiteral("linked.txt"));
    if (!QFile::link(secret, link))
        QSKIP("Symbolic links are not available in this environment");
    QVERIFY(QFileInfo(link).isSymLink());

    BuiltinSettings settings;
    settings.setReadDirectories({root.path()});
    settings.setReadWriteDirectories({root.path()});
    BuiltinFileAccess access(&settings);
    QString error;
    QVERIFY(access.resolveReadPath(link, &error).isEmpty());
    QVERIFY(error.contains(QStringLiteral("Access denied")));
    QVERIFY(access.resolveWritePath(link, &error).isEmpty());
    QVERIFY(!error.isEmpty());

    const QString internalTarget = root.filePath(QStringLiteral("internal.txt"));
    const QString internalLink = root.filePath(QStringLiteral("internal-link.txt"));
    writeFile(internalTarget);
    QVERIFY(QFile::link(internalTarget, internalLink));
    QCOMPARE(access.resolveReadPath(internalLink), QFileInfo(internalTarget).canonicalFilePath());
    QVERIFY(access.resolveWritePath(internalLink).isEmpty());
}

void TestFileAccess::emptyAllowlistsDenyAccess() {
    QTemporaryDir root;
    QVERIFY(root.isValid());
    const QString path = root.filePath(QStringLiteral("file.txt"));
    writeFile(path);
    BuiltinSettings settings;
    settings.setReadDirectories({});
    settings.setReadWriteDirectories({});
    BuiltinFileAccess access(&settings);
    QVERIFY(!access.canRead(path));
    QVERIFY(!access.canWrite(path));
    QVERIFY(!access.canWrite(root.filePath(QStringLiteral("new.txt"))));
}

QTEST_GUILESS_MAIN(TestFileAccess)

#include "tst_fileaccess.moc"
