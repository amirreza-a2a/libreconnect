#include <clocale>
#include <cstdlib>

#include <QCommandLineParser>
#include <QFileInfo>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QtQml/QQmlExtensionPlugin>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QUrl>
#include <QtWebEngineQuick/QtWebEngineQuick>

#include "AiPromptStore.h"
#include "AppSettings.h"
#include "DeepLinkParser.h"
#include "SingleInstanceGuard.h"
#include "TranslationManager.h"

Q_IMPORT_QML_PLUGIN(LibreConnectPlugin)

#ifndef LIBRECONNECT_VERSION
#define LIBRECONNECT_VERSION "0.10.1"
#endif

int main(int argc, char *argv[])
{
    // Both libmpv OpenGL FBO and QtWebEngineQuick require OpenGL initialized before QGuiApplication
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QtWebEngineQuick::initialize();

    QGuiApplication app(argc, argv);
    Q_INIT_RESOURCE(app_fonts);
    Q_INIT_RESOURCE(app_icons);
    app.setOrganizationName(QStringLiteral("LibreConnect"));
    app.setApplicationName(QStringLiteral("LibreConnect"));
    app.setApplicationVersion(QStringLiteral(LIBRECONNECT_VERSION));
    app.setDesktopFileName(QStringLiteral("libreconnect"));
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/libreconnect.png")));

    // Mandatory for libmpv
    std::setlocale(LC_NUMERIC, "C");

    // Load bundled Vazirmatn fonts so Persian UI always renders with Vazirmatn on Linux & Windows
    const QStringList bundledFonts = {
        QStringLiteral(":/fonts/Vazirmatn-Regular.ttf"),
        QStringLiteral(":/fonts/Vazirmatn-Medium.ttf"),
        QStringLiteral(":/fonts/Vazirmatn-Bold.ttf")
    };
    QString vazirFamily;
    for (const QString &fontRes : bundledFonts) {
        const int id = QFontDatabase::addApplicationFont(fontRes);
        if (id >= 0 && vazirFamily.isEmpty()) {
            const QStringList fams = QFontDatabase::applicationFontFamilies(id);
            if (!fams.isEmpty()) {
                vazirFamily = fams.constFirst();
            }
        }
    }

    if (!vazirFamily.isEmpty()) {
        QFont appFont(vazirFamily);
        appFont.setPointSize(10);
        appFont.setHintingPreference(QFont::PreferNoHinting);
        app.setFont(appFont);
    }

    QQuickStyle::setStyle(QStringLiteral("Basic"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("LibreConnect — Universal Adobe Connect Client & Offline Player"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(
        QStringLiteral("target"),
        QStringLiteral("Optional Adobe Connect .zip recording path or connectpro:// / https:// room URL."));
    parser.process(app);

    QString primaryArg;
    QString initialZipPath;
    QString initialUrl;
    if (!parser.positionalArguments().isEmpty()) {
        primaryArg = parser.positionalArguments().constFirst().trimmed();
        if (DeepLinkParser::isConnectDeepLink(primaryArg)
            || primaryArg.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)
            || primaryArg.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)) {
            initialUrl = primaryArg;
        } else {
            QString localPath = primaryArg;
            if (localPath.startsWith(QLatin1String("file://"), Qt::CaseInsensitive)) {
                localPath = QUrl(localPath).toLocalFile();
            }
            const QFileInfo fi(localPath);
            initialZipPath = fi.exists() ? fi.absoluteFilePath() : localPath;
            primaryArg = initialZipPath;
        }
    }

    // Forward deep-link URLs / ZIP paths to an existing LibreConnect instance if one is running
    SingleInstanceGuard instanceGuard;
    if (instanceGuard.tryActivateExisting(primaryArg)) {
        return 0;
    }

    AppSettings appSettings;
    AiPromptStore promptStore;
    TranslationManager translationManager;
    translationManager.applyLanguage(appSettings.uiLanguage());

    QQmlApplicationEngine engine;
    translationManager.attachEngine(&engine);
    engine.setInitialProperties({
        {QStringLiteral("initialZipPath"), initialZipPath},
        {QStringLiteral("initialUrl"), initialUrl},
        {QStringLiteral("instanceGuard"), QVariant::fromValue(&instanceGuard)},
        {QStringLiteral("settingsStore"), QVariant::fromValue(&appSettings)},
        {QStringLiteral("promptStore"), QVariant::fromValue(&promptStore)},
        {QStringLiteral("translationStore"), QVariant::fromValue(&translationManager)}
    });

    QObject::connect(
        &engine,
        &QQmlApplicationEngine::objectCreationFailed,
        &app,
        []() { QCoreApplication::exit(EXIT_FAILURE); },
        Qt::QueuedConnection);

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    engine.loadFromModule(QStringLiteral("LibreConnect"), QStringLiteral("Main"));
#else
    engine.load(QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/Main.qml")));
#endif

    if (engine.rootObjects().isEmpty()) {
        return EXIT_FAILURE;
    }

    return app.exec();
}
