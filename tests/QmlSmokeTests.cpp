#include <QtTest/QtTest>

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QtQml/QQmlExtensionPlugin>
#include <QQuickItem>
#include <QScopeGuard>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariantMap>

#include <memory>

#include "AppSettings.h"
#include "ChatModel.h"
#include "DeepFilterManager.h"
#include "LibraryModel.h"
#include "RecordingQueueModel.h"
#include "TestHelpers.h"
#include "TimelineEngine.h"
#include "VideoExporter.h"
#include "WebSessionManager.h"
#include "WhiteboardEngine.h"

Q_IMPORT_QML_PLUGIN(LibreConnectPlugin)

namespace {

struct CapturedQmlLog {
    QMutex mutex;
    QStringList runtimeErrors;
};

CapturedQmlLog &capturedLog()
{
    static CapturedQmlLog log;
    return log;
}

QtMessageHandler g_prevHandler = nullptr;

void qmlSmokeMessageHandler(QtMsgType type, const QMessageLogContext &ctx, const QString &msg)
{
    if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg) {
        if (msg.contains(QLatin1String("TypeError"), Qt::CaseInsensitive)
            || msg.contains(QLatin1String("ReferenceError"), Qt::CaseInsensitive)
            || msg.contains(QLatin1String("Binding loop"), Qt::CaseInsensitive)
            || msg.contains(QLatin1String("Cannot open:"), Qt::CaseInsensitive)
            || msg.contains(QLatin1String("Unable to assign"), Qt::CaseInsensitive)
            || msg.contains(QLatin1String("Cannot assign"), Qt::CaseInsensitive)) {
            QMutexLocker locker(&capturedLog().mutex);
            capturedLog().runtimeErrors.append(msg);
        }
    }
    if (g_prevHandler) {
        g_prevHandler(type, ctx, msg);
    }
}

} // namespace

class QmlSmokeTests : public QObject
{
    Q_OBJECT

public:
    static void initMain() { LibreConnectTest::initMainCommon(); }

private slots:
    void initTestCase();
    void cleanupTestCase();

    void testLibraryPanelQmlSmoke();
    void testLibraryPanelLayoutAndMenus();
    void testAllComponentsOffscreenSmoke();

private:
    LibreConnectTest::IsolatedTestEnv m_env;
};

void QmlSmokeTests::initTestCase()
{
    m_env.init(QStringLiteral("LibreConnectQmlSmokeTests"));
    Q_INIT_RESOURCE(app_icons);
}

void QmlSmokeTests::cleanupTestCase()
{
    m_env.cleanup();
}

void QmlSmokeTests::testLibraryPanelQmlSmoke()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    LibraryModel library;
    library.setDownloadsDir(dlDir.path());
    QVERIFY(library.createCourseFolder(QStringLiteral("میدانها و امواج")).value(QStringLiteral("ok")).toBool());

    QQmlEngine qmlEngine;
    QQmlComponent comp(&qmlEngine, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/LibraryPanel.qml")));
    QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));

    std::unique_ptr<QObject> obj(comp.createWithInitialProperties({
        {QStringLiteral("libraryModel"), QVariant::fromValue(&library)},
        {QStringLiteral("width"), 300},
        {QStringLiteral("height"), 640},
    }));
    QVERIFY2(obj != nullptr, qPrintable(comp.errorString()));
    auto *item = qobject_cast<QQuickItem *>(obj.get());
    QVERIFY(item != nullptr);
    QCoreApplication::processEvents();
}

void QmlSmokeTests::testLibraryPanelLayoutAndMenus()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    {
        QFile f(QDir(dlDir.path()).filePath(QStringLiteral("Session1.zip")));
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArrayLiteral("PK\x03\x04") + QByteArray(2048, 'Z'));
    }

    LibraryModel library;
    library.setDownloadsDir(dlDir.path());
    QVERIFY(library.createCourseFolder(QStringLiteral("میدانها و امواج")).value(QStringLiteral("ok")).toBool());

    QQmlEngine qmlEngine;
    qmlEngine.rootContext()->setContextProperty(QStringLiteral("testLibraryModel"), &library);

    const QByteArray qmlSrc = QByteArrayLiteral(
        "import QtQuick\n"
        "import QtQuick.Controls.Basic\n"
        "import LibreConnect\n"
        "ApplicationWindow {\n"
        "    id: win\n"
        "    width: 900\n"
        "    height: 640\n"
        "    visible: true\n"
        "    LayoutMirroring.enabled: true\n"
        "    LayoutMirroring.childrenInherit: true\n"
        "    LibraryPanel {\n"
        "        id: panel\n"
        "        anchors.left: parent.left\n"
        "        anchors.top: parent.top\n"
        "        anchors.bottom: parent.bottom\n"
        "        width: 260\n"
        "        libraryModel: testLibraryModel\n"
        "    }\n"
        "}\n");

    QQmlComponent comp(&qmlEngine);
    comp.setData(qmlSrc, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestLibraryHost.qml")));
    QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));

    std::unique_ptr<QObject> winObj(comp.create());
    QVERIFY2(winObj != nullptr, qPrintable(comp.errorString()));
    QCoreApplication::processEvents();
    QTest::qWait(30);

    // 1) Check header title label is not truncated at narrow sidebar width (260px)
    QQuickItem *titleLabel = nullptr;
    for (QQuickItem *child : winObj->findChildren<QQuickItem *>()) {
        if (child->property("text").toString() == QStringLiteral("کتابخانهٔ دروس")) {
            titleLabel = child;
            break;
        }
    }
    QVERIFY(titleLabel != nullptr);
    QVERIFY2(!titleLabel->property("truncated").toBool(),
             "Header title 'کتابخانهٔ دروس' is truncated in 260px sidebar");
    QVERIFY(titleLabel->width() >= titleLabel->implicitWidth());

    // 2) Check Open-Folder button does not rely on missing emoji glyph
    for (QObject *child : winObj->findChildren<QObject *>()) {
        if (child->property("text").toString() == QStringLiteral("📁")) {
            QFAIL("Open-Folder button still uses raw 📁 emoji text");
        }
    }

    // 3) Check every Menu has explicit non-collapsed width (>= 150px) and full-width MenuItems
    int menuCount = 0;
    for (QObject *child : winObj->findChildren<QObject *>()) {
        if (!child->inherits("QQuickMenu")) {
            continue;
        }
        ++menuCount;
        QVERIFY(QMetaObject::invokeMethod(child, "open"));
        QCoreApplication::processEvents();
        QTest::qWait(15);

        const double menuW = child->property("width").toDouble();
        const double menuX = child->property("x").toDouble();
        QVERIFY2(menuW >= 150.0, qPrintable(QStringLiteral("Menu collapsed to width=%1").arg(menuW)));
        QVERIFY2(menuX >= 0.0 && menuX + menuW <= 900.0,
                 qPrintable(QStringLiteral("Menu clipped outside window: x=%1 w=%2").arg(menuX).arg(menuW)));

        const int itemCount = child->property("count").toInt();
        QVERIFY(itemCount >= 2);
        for (int i = 0; i < itemCount; ++i) {
            QQuickItem *menuItem = nullptr;
            QVERIFY(QMetaObject::invokeMethod(
                child, "itemAt", Q_RETURN_ARG(QQuickItem *, menuItem), Q_ARG(int, i)));
            QVERIFY(menuItem != nullptr);
            QVERIFY2(menuItem->width() >= menuW - 16.0,
                     qPrintable(QStringLiteral("MenuItem width=%1 menuW=%2").arg(menuItem->width()).arg(menuW)));
            QVERIFY2(menuItem->height() >= 34.0,
                     qPrintable(QStringLiteral("MenuItem height=%1").arg(menuItem->height())));
        }

        QMetaObject::invokeMethod(child, "close");
        QCoreApplication::processEvents();
    }
    QCOMPARE(menuCount, 3);

    // 4) Trigger sort button click to exercise popupMenuSafely() left-edge clamping
    QObject *sortBtn = nullptr;
    for (QObject *child : winObj->findChildren<QObject *>()) {
        if (child->inherits("QQuickAbstractButton")
            && child->property("text").toString().contains(QStringLiteral("▾"))) {
            sortBtn = child;
            break;
        }
    }
    QVERIFY(sortBtn != nullptr);
    QVERIFY(QMetaObject::invokeMethod(sortBtn, "clicked"));
    QCoreApplication::processEvents();
    QTest::qWait(15);
    bool sortMenuOpened = false;
    for (QObject *child : winObj->findChildren<QObject *>()) {
        if (child->inherits("QQuickMenu") && child->property("opened").toBool()) {
            sortMenuOpened = true;
            const double mx = child->property("x").toDouble();
            const double mw = child->property("width").toDouble();
            QVERIFY2(mx >= 8.0 && mx + mw <= 900.0,
                     qPrintable(QStringLiteral("Sort menu out of bounds: x=%1 w=%2").arg(mx).arg(mw)));
            QMetaObject::invokeMethod(child, "close");
        }
    }
    QVERIFY(sortMenuOpened);
}

void QmlSmokeTests::testAllComponentsOffscreenSmoke()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    {
        QMutexLocker locker(&capturedLog().mutex);
        capturedLog().runtimeErrors.clear();
    }
    g_prevHandler = qInstallMessageHandler(qmlSmokeMessageHandler);
    auto restoreHandler = qScopeGuard([]() {
        qInstallMessageHandler(g_prevHandler);
        g_prevHandler = nullptr;
    });

    AppSettings appSettings;
    DeepFilterManager deepFilterManager;
    LibraryModel libraryModel;
    libraryModel.setDownloadsDir(dlDir.path());
    TimelineEngine timelineEngine;
    WebSessionManager webSession;
    webSession.setDownloadsDir(dlDir.path());
    VideoExporter exporter;

    QQmlEngine engine;

    auto instantiate = [&engine](const QString &fileName, const QVariantMap &props) -> std::unique_ptr<QObject> {
        const QUrl url(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/") + fileName);
        QQmlComponent comp(&engine, url);
        if (!comp.isReady()) {
            QTest::qFail(qPrintable(fileName + QStringLiteral(": ") + comp.errorString()), __FILE__, __LINE__);
            return nullptr;
        }
        std::unique_ptr<QObject> obj(comp.createWithInitialProperties(props));
        if (!obj) {
            QTest::qFail(qPrintable(fileName + QStringLiteral(": ") + comp.errorString()), __FILE__, __LINE__);
            return nullptr;
        }
        QCoreApplication::processEvents();
        return obj;
    };

    auto appButton = instantiate(QStringLiteral("AppButton.qml"), {
        {QStringLiteral("text"), QStringLiteral("تست")},
        {QStringLiteral("primary"), true}
    });
    auto appHeader = instantiate(QStringLiteral("AppHeader.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("timelineEngine"), QVariant::fromValue(&timelineEngine)},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)},
        {QStringLiteral("exporter"), QVariant::fromValue(&exporter)},
        {QStringLiteral("libraryModel"), QVariant::fromValue(&libraryModel)},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)}
    });
    auto timelineSlider = instantiate(QStringLiteral("TimelineSlider.qml"), {
        {QStringLiteral("width"), 400},
        {QStringLiteral("from"), 0.0},
        {QStringLiteral("to"), 120.0},
        {QStringLiteral("value"), 30.0}
    });
    auto volumeSlider = instantiate(QStringLiteral("VolumeSlider.qml"), {
        {QStringLiteral("width"), 100},
        {QStringLiteral("value"), 80.0}
    });
    auto spinnerRing = instantiate(QStringLiteral("SpinnerRing.qml"), {});
    auto downloadBanner = instantiate(QStringLiteral("DownloadBanner.qml"), {
        {QStringLiteral("width"), 800},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)}
    });
    auto missingPdfDialog = instantiate(QStringLiteral("MissingPdfDialog.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("height"), 760},
        {QStringLiteral("whiteboardEngine"), QVariant::fromValue(timelineEngine.whiteboardEngine())},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)}
    });
    auto settingsDialog = instantiate(QStringLiteral("SettingsDialog.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("height"), 760},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
        {QStringLiteral("deepFilterManager"), QVariant::fromValue(&deepFilterManager)},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)}
    });
    auto exportDialog = instantiate(QStringLiteral("ExportDialog.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("height"), 760},
        {QStringLiteral("exporter"), QVariant::fromValue(&exporter)},
        {QStringLiteral("timelineEngine"), QVariant::fromValue(&timelineEngine)},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
        {QStringLiteral("deepFilterManager"), QVariant::fromValue(&deepFilterManager)},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)}
    });
    auto batchDialog = instantiate(QStringLiteral("BatchDownloadDialog.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("height"), 760},
        {QStringLiteral("queueModel"), QVariant::fromValue(webSession.recordingQueue())}
    });
    auto chatPanel = instantiate(QStringLiteral("ChatPanel.qml"), {
        {QStringLiteral("width"), 300},
        {QStringLiteral("height"), 600},
        {QStringLiteral("chatModel"), QVariant::fromValue(timelineEngine.chatModel())}
    });
    auto playerOsd = instantiate(QStringLiteral("PlayerOsd.qml"), {});
    auto playerOverlays = instantiate(QStringLiteral("PlayerOverlays.qml"), {
        {QStringLiteral("width"), 800},
        {QStringLiteral("height"), 600},
        {QStringLiteral("timelineEngine"), QVariant::fromValue(&timelineEngine)}
    });
    auto nativeLivePanel = instantiate(QStringLiteral("NativeLivePanel.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("height"), 700},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
        {QStringLiteral("deepFilterManager"), QVariant::fromValue(&deepFilterManager)}
    });

    QVERIFY(appButton != nullptr);
    QVERIFY(appHeader != nullptr);
    QVERIFY(timelineSlider != nullptr);
    QVERIFY(volumeSlider != nullptr);
    QVERIFY(spinnerRing != nullptr);
    QVERIFY(downloadBanner != nullptr);
    QVERIFY(missingPdfDialog != nullptr);
    QVERIFY(settingsDialog != nullptr);
    QVERIFY(exportDialog != nullptr);
    QVERIFY(batchDialog != nullptr);
    QVERIFY(chatPanel != nullptr);
    QVERIFY(playerOsd != nullptr);
    QVERIFY(playerOverlays != nullptr);
    QVERIFY(nativeLivePanel != nullptr);

    QCoreApplication::processEvents();

    QMutexLocker locker(&capturedLog().mutex);
    QVERIFY2(capturedLog().runtimeErrors.isEmpty(),
             qPrintable(capturedLog().runtimeErrors.join(QLatin1Char('\n'))));
}

QTEST_MAIN(QmlSmokeTests)
#include "QmlSmokeTests.moc"
