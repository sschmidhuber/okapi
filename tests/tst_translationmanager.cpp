#include "core/translationmanager.h"

#include <QCoreApplication>
#include <QTranslator>
#include <QtTest>

using namespace okapi;

class TestTranslationManager : public QObject {
    Q_OBJECT

private slots:
    void explicitLanguageTakesPrecedence();
    void managerLoadsEmbeddedCatalog();
    void catalogsTranslateUi_data();
    void catalogsTranslateUi();
};

void TestTranslationManager::explicitLanguageTakesPrecedence() {
    QCOMPARE(TranslationManager::effectiveLanguage(QStringLiteral("de_DE")), QStringLiteral("de"));
    QCOMPARE(TranslationManager::effectiveLanguage(QStringLiteral("en-US")), QStringLiteral("en"));
    QCOMPARE(TranslationManager::effectiveLanguage(QStringLiteral("zh_TW")),
             QStringLiteral("zh_CN"));
    QCOMPARE(TranslationManager::effectiveLanguage(QStringLiteral("pt_BR")), QStringLiteral("pt"));
}

void TestTranslationManager::managerLoadsEmbeddedCatalog() {
    TranslationManager manager(*QCoreApplication::instance());
    QVERIFY(manager.load(QStringLiteral("de")));
    QCOMPARE(QCoreApplication::translate("okapi::SettingsDialog", "General"),
             QStringLiteral("Allgemein"));
    QVERIFY(manager.load(QStringLiteral("en")));
    QCOMPARE(QCoreApplication::translate("okapi::SettingsDialog", "General"),
             QStringLiteral("General"));
}

void TestTranslationManager::catalogsTranslateUi_data() {
    QTest::addColumn<QString>("language");
    QTest::addColumn<QString>("general");
    QTest::addColumn<QString>("copyCode");
    QTest::newRow("de") << QStringLiteral("de") << QStringLiteral("Allgemein")
                        << QStringLiteral("Code kopieren");
    QTest::newRow("fr") << QStringLiteral("fr") << QStringLiteral("Général")
                        << QStringLiteral("Copier le code");
    QTest::newRow("es") << QStringLiteral("es") << QStringLiteral("General")
                        << QStringLiteral("Copiar código");
    QTest::newRow("zh_CN") << QStringLiteral("zh_CN") << QStringLiteral("常规")
                           << QStringLiteral("复制代码");
    QTest::newRow("ja") << QStringLiteral("ja") << QStringLiteral("一般")
                        << QStringLiteral("コードをコピー");
    QTest::newRow("hi") << QStringLiteral("hi") << QStringLiteral("सामान्य")
                        << QStringLiteral("कोड कॉपी करें");
    QTest::newRow("pt") << QStringLiteral("pt") << QStringLiteral("Geral")
                        << QStringLiteral("Copiar código");
    QTest::newRow("it") << QStringLiteral("it") << QStringLiteral("Generale")
                        << QStringLiteral("Copia il codice");
    QTest::newRow("nl") << QStringLiteral("nl") << QStringLiteral("Algemeen")
                        << QStringLiteral("Code kopiëren");
    QTest::newRow("hr") << QStringLiteral("hr") << QStringLiteral("Općenito")
                        << QStringLiteral("Kopiraj kôd");
    QTest::newRow("tr") << QStringLiteral("tr") << QStringLiteral("Genel")
                        << QStringLiteral("Kodu kopyala");
}

void TestTranslationManager::catalogsTranslateUi() {
    QFETCH(QString, language);
    QFETCH(QString, general);
    QFETCH(QString, copyCode);
    QTranslator translator;
    const QString path =
        QStringLiteral(OKAPI_QM_DIR) + QStringLiteral("/okapi_") + language + QStringLiteral(".qm");
    QVERIFY2(translator.load(path), qPrintable(path));
    QCOMPARE(translator.translate("okapi::SettingsDialog", "General"), general);
    QCOMPARE(translator.translate("okapi::WebChatView", "Copy code"), copyCode);
}

int main(int argc, char *argv[]) {
    QCoreApplication app(argc, argv);
    TestTranslationManager test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_translationmanager.moc"
