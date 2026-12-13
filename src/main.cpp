#include <clocale>

#include <QCommandLineParser>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QIcon>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QUrl>
#include <QtWebEngineQuick/QtWebEngineQuick>

int main(int argc, char *argv[])
{
    // Both libmpv OpenGL FBO and QtWebEngineQuick require OpenGL initialized before QGuiApplication
    QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
    QtWebEngineQuick::initialize();

    QGuiApplication app(argc, argv);
    app.setOrganizationName(QStringLiteral("LibreConnect"));
    app.setApplicationName(QStringLiteral("LibreConnect"));
    app.setApplicationVersion(QStringLiteral("0.5.1"));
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
    parser.setApplicationDescription(QStringLiteral("LibreConnect — Native Adobe Connect Client & Offline Player"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("file"), QStringLiteral("Optional Adobe Connect .zip recording to open."));
    parser.process(app);

    QString initialZipPath;
    if (!parser.positionalArguments().isEmpty()) {
        initialZipPath = parser.positionalArguments().constFirst();
    }

    QQmlApplicationEngine engine;
    engine.setInitialProperties({
        {QStringLiteral("initialZipPath"), initialZipPath}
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
