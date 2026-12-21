#include <QDir>
#include <QFile>
#include <QGuiApplication>
#include <QSet>
#include <QXmlStreamReader>
#include <QtTest>

// Guards the Qt Designer round-trip: Qt Designer's form engine cannot
// resolve namespaced class names (e.g. "okapi::Sidebar") and drops the
// promoted widgets plus the <customwidgets> block when saving, after which
// the generated ui_*.h no longer has the widget members and the app does
// not compile. Every non-Qt widget class used in a .ui file must therefore
// be a plain class name declared in <customwidgets>.
class TestUiFiles : public QObject {
    Q_OBJECT

private slots:
    void uiFilesUseDesignerCompatibleClassNames();
    void noWidgetChildrenInToolBarOrMenuBar();
    void desktopMetadataUsesApplicationId();
};

void TestUiFiles::uiFilesUseDesignerCompatibleClassNames() {
    const QDir dir(QStringLiteral(OKAPI_SOURCE_DIR) + QStringLiteral("/src/ui"));
    const QStringList files = dir.entryList({QStringLiteral("*.ui")}, QDir::Files);
    QVERIFY2(!files.isEmpty(), "no .ui files found under src/ui");

    for (const QString &name : files) {
        QFile file(dir.filePath(name));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(name));

        QSet<QString> declaredCustomWidgets;
        QList<QString> widgetClasses;
        QXmlStreamReader xml(&file);
        bool inCustomWidgets = false;
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement()) {
                if (xml.name() == QLatin1String("customwidgets"))
                    inCustomWidgets = true;
                else if (xml.name() == QLatin1String("widget")) {
                    const QString cls = xml.attributes().value(QLatin1String("class")).toString();
                    if (!cls.isEmpty())
                        widgetClasses.append(cls);
                } else if (xml.name() == QLatin1String("class") && inCustomWidgets)
                    declaredCustomWidgets.insert(xml.readElementText());
            } else if (xml.isEndElement()) {
                if (xml.name() == QLatin1String("customwidgets"))
                    inCustomWidgets = false;
            }
            QVERIFY2(!xml.hasError(), qPrintable(name + ": " + xml.errorString()));
        }

        for (const QString &cls : widgetClasses)
            QVERIFY2(!cls.contains(QLatin1String("::")),
                     qPrintable(name + ": namespaced widget class " + cls));
        for (const QString &cls : declaredCustomWidgets)
            QVERIFY2(!cls.contains(QLatin1String("::")),
                     qPrintable(name + ": namespaced customwidget class " + cls));
        for (const QString &cls : widgetClasses) {
            if (cls.startsWith(QLatin1Char('Q')))
                continue;
            QVERIFY2(declaredCustomWidgets.contains(cls),
                     qPrintable(name + ": widget class " + cls +
                                " has no <customwidget> entry and would be dropped by Designer"));
        }
    }
}

// Qt Designer does not support child widgets inside a QToolBar or QMenuBar
// (only <addaction>/<separator> referencing <action> elements); it drops
// widget children there on save, and the generated ui_*.h then loses the
// members. Status bar labels, in contrast, are supported.
void TestUiFiles::noWidgetChildrenInToolBarOrMenuBar() {
    const QDir dir(QStringLiteral(OKAPI_SOURCE_DIR) + QStringLiteral("/src/ui"));
    const QStringList files = dir.entryList({QStringLiteral("*.ui")}, QDir::Files);
    QVERIFY2(!files.isEmpty(), "no .ui files found under src/ui");

    for (const QString &name : files) {
        QFile file(dir.filePath(name));
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(name));

        QXmlStreamReader xml(&file);
        QStringList widgetStack; // class names of the open <widget> elements
        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isStartElement() && xml.name() == QLatin1String("widget")) {
                const QString cls = xml.attributes().value(QLatin1String("class")).toString();
                const QString widgetName = xml.attributes().value(QLatin1String("name")).toString();
                if (!widgetStack.isEmpty() && (widgetStack.last() == QLatin1String("QToolBar") ||
                                               widgetStack.last() == QLatin1String("QMenuBar")))
                    QFAIL(qPrintable(
                        name + ": widget child '" + widgetName + "' inside " + widgetStack.last() +
                        " is dropped by Designer on save; use an <action> + <addaction>"));
                widgetStack.append(cls);
            } else if (xml.isEndElement() && xml.name() == QLatin1String("widget")) {
                if (!widgetStack.isEmpty())
                    widgetStack.removeLast();
            }
            QVERIFY2(!xml.hasError(), qPrintable(name + ": " + xml.errorString()));
        }
    }
}

void TestUiFiles::desktopMetadataUsesApplicationId() {
    const QString appId = QStringLiteral("dev.sschmidhuber.okapi");
    const QDir sourceDir(QStringLiteral(OKAPI_SOURCE_DIR));

    QFile desktopFile(sourceDir.filePath(QStringLiteral("data/%1.desktop").arg(appId)));
    QVERIFY(desktopFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString iconKey = QStringLiteral("Icon=");
    const QString wmClassKey = QStringLiteral("StartupWMClass=");
    QString iconName;
    QString startupWmClass;
    while (!desktopFile.atEnd()) {
        const QString line = QString::fromUtf8(desktopFile.readLine()).trimmed();
        if (line.startsWith(iconKey))
            iconName = line.mid(iconKey.size());
        else if (line.startsWith(wmClassKey))
            startupWmClass = line.mid(wmClassKey.size());
    }
    QCOMPARE(iconName, appId);
    QCOMPARE(startupWmClass, QStringLiteral("okapi"));

    QFile mainFile(sourceDir.filePath(QStringLiteral("src/main.cpp")));
    QVERIFY(mainFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString mainSource = QString::fromUtf8(mainFile.readAll());
    const QString desktopFileSetter =
        QStringLiteral("QApplication::setDesktopFileName(QStringLiteral(\"%1\"));").arg(appId);
    QVERIFY(mainSource.contains(desktopFileSetter));

    QFile appDataFile(
        sourceDir.filePath(QStringLiteral("packaging/linux/%1.appdata.xml").arg(appId)));
    QVERIFY(appDataFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString appData = QString::fromUtf8(appDataFile.readAll());
    QVERIFY(appData.contains(QStringLiteral("<id>%1</id>").arg(appId)));
    QVERIFY(appData.contains(
        QStringLiteral("<launchable type=\"desktop-id\">%1.desktop</launchable>").arg(appId)));
    QVERIFY(appData.contains(QStringLiteral("<icon type=\"stock\">%1</icon>").arg(appId)));

    const QString expectedIcon = appId + QStringLiteral(".png");
    const QStringList sizes = {
        QStringLiteral("16x16"),   QStringLiteral("24x24"),   QStringLiteral("32x32"),
        QStringLiteral("48x48"),   QStringLiteral("64x64"),   QStringLiteral("128x128"),
        QStringLiteral("256x256"), QStringLiteral("512x512"),
    };
    for (const QString &size : sizes) {
        const QDir appsDir(
            sourceDir.filePath(QStringLiteral("resources/icons/hicolor/%1/apps").arg(size)));
        QVERIFY2(appsDir.exists(), qPrintable(appsDir.path()));
        const QStringList icons = appsDir.entryList({QStringLiteral("*.png")}, QDir::Files);
        QVERIFY2(
            icons == QStringList{expectedIcon},
            qPrintable(appsDir.path() + QStringLiteral(": ") + icons.join(QChar::fromLatin1(','))));
    }
}

int main(int argc, char *argv[]) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestUiFiles test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_uifiles.moc"
