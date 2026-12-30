#include <QtTest/QtTest>

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFont>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QMutex>
#include <QMutexLocker>
#include <QJSEngine>
#include <QPointF>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QtQml/QQmlExtensionPlugin>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>

#include "AccessibilityAnnouncer.h"
#include "AppSettings.h"
#include "ChatModel.h"
#include "DeepFilterManager.h"
#include "TinyAsrManager.h"
#include "BatchTranscriptQueue.h"
#include "LibraryTranscriptSearchModel.h"
#include "TranscriptEngine.h"
#include "LibraryModel.h"
#include "LiveRoomClient.h"
#include "RecordingQueueModel.h"
#include "TestHelpers.h"
#include "TimelineEngine.h"
#include "TranslationManager.h"
#include "DeckPdfExporter.h"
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
    void testPhase2BInteractiveContracts();
    void testLanguagePickerAndLiveSwitch();
    void testSbuRecordingToolbarAndScannerJs();
    void testAccessibilityControlsAndKeyboardNavigation();

private:
    LibreConnectTest::IsolatedTestEnv m_env;
};

void QmlSmokeTests::initTestCase()
{
    m_env.init(QStringLiteral("LibreConnectQmlSmokeTests"));
    Q_INIT_RESOURCE(app_fonts);
    Q_INIT_RESOURCE(app_icons);

    // Match src/main.cpp: register bundled Vazirmatn fonts so offscreen QPA (especially Windows CI
    // without lib/fonts) uses the app's real font metrics instead of missing-font fallback widths.
    const QStringList bundledFonts = {
        QStringLiteral(":/fonts/Vazirmatn-Regular.ttf"),
        QStringLiteral(":/fonts/Vazirmatn-Medium.ttf"),
        QStringLiteral(":/fonts/Vazirmatn-Bold.ttf")
    };
    QString vazirFamily;
    for (const QString &fontRes : bundledFonts) {
        const int id = QFontDatabase::addApplicationFont(fontRes);
        QVERIFY2(id >= 0, qPrintable(QStringLiteral("Failed to load bundled font: %1").arg(fontRes)));
        if (vazirFamily.isEmpty()) {
            const QStringList fams = QFontDatabase::applicationFontFamilies(id);
            if (!fams.isEmpty()) {
                vazirFamily = fams.constFirst();
            }
        }
    }
    QVERIFY2(!vazirFamily.isEmpty(), "Bundled Vazirmatn font returned no font families");
    QFont appFont(vazirFamily);
    appFont.setPointSize(10);
    appFont.setHintingPreference(QFont::PreferNoHinting);
    QGuiApplication::setFont(appFont);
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
        if (child->property("text").toString() == QStringLiteral("Course Library")) {
            titleLabel = child;
            break;
        }
    }
    QVERIFY(titleLabel != nullptr);
    QVERIFY2(!titleLabel->property("truncated").toBool(),
             "Header title 'Course Library' is truncated in 260px sidebar");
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
    TinyAsrManager tinyAsrManager;
    TranscriptEngine transcriptEngine;
    LibraryModel libraryModel;
    libraryModel.setDownloadsDir(dlDir.path());
    TimelineEngine timelineEngine;
    WebSessionManager webSession;
    webSession.setDownloadsDir(dlDir.path());
    VideoExporter exporter;
    DeckPdfExporter deckPdfExporter;
    LibraryTranscriptSearchModel transcriptSearchModel;
    transcriptSearchModel.setLibraryModel(&libraryModel);
    BatchTranscriptQueue batchTranscriptQueue;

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
    auto libraryBatchBar = instantiate(QStringLiteral("LibraryBatchBar.qml"), {
        {QStringLiteral("width"), 280},
        {QStringLiteral("batchQueue"), QVariant::fromValue(&batchTranscriptQueue)}
    });
    auto libraryTranscriptSearchView = instantiate(QStringLiteral("LibraryTranscriptSearchView.qml"), {
        {QStringLiteral("width"), 280},
        {QStringLiteral("height"), 400},
        {QStringLiteral("searchModel"), QVariant::fromValue(&transcriptSearchModel)},
        {QStringLiteral("canBatchTranscribe"), true}
    });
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
    auto settingsSectionCard = instantiate(QStringLiteral("SettingsSectionCard.qml"), {
        {QStringLiteral("width"), 560},
        {QStringLiteral("heading"), QStringLiteral("بخش آزمایشی")}
    });
    auto settingsToggleRow = instantiate(QStringLiteral("SettingsToggleRow.qml"), {
        {QStringLiteral("width"), 520},
        {QStringLiteral("title"), QStringLiteral("گزینه آزمایشی")},
        {QStringLiteral("subtitle"), QStringLiteral("توضیح کوتاه")},
        {QStringLiteral("checked"), true}
    });
    auto settingsPlaybackSection = instantiate(QStringLiteral("SettingsPlaybackSection.qml"), {
        {QStringLiteral("width"), 560},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
        {QStringLiteral("deepFilterManager"), QVariant::fromValue(&deepFilterManager)},
        {QStringLiteral("tinyAsrManager"), QVariant::fromValue(&tinyAsrManager)}
    });
    auto settingsServerSection = instantiate(QStringLiteral("SettingsServerSection.qml"), {
        {QStringLiteral("width"), 560},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)}
    });
    auto settingsPrivacySection = instantiate(QStringLiteral("SettingsPrivacySection.qml"), {
        {QStringLiteral("width"), 560},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)}
    });
    auto settingsDialog = instantiate(QStringLiteral("SettingsDialog.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("height"), 760},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
        {QStringLiteral("deepFilterManager"), QVariant::fromValue(&deepFilterManager)},
        {QStringLiteral("tinyAsrManager"), QVariant::fromValue(&tinyAsrManager)},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)}
    });
    auto exportDialog = instantiate(QStringLiteral("ExportDialog.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("height"), 760},
        {QStringLiteral("exporter"), QVariant::fromValue(&exporter)},
        {QStringLiteral("deckPdfExporter"), QVariant::fromValue(&deckPdfExporter)},
        {QStringLiteral("timelineEngine"), QVariant::fromValue(&timelineEngine)},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
        {QStringLiteral("deepFilterManager"), QVariant::fromValue(&deepFilterManager)},
        {QStringLiteral("transcriptEngine"), QVariant::fromValue(&transcriptEngine)},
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
    auto transcriptPanel = instantiate(QStringLiteral("TranscriptPanel.qml"), {
        {QStringLiteral("width"), 320},
        {QStringLiteral("height"), 600},
        {QStringLiteral("transcriptEngine"), QVariant::fromValue(&transcriptEngine)},
        {QStringLiteral("tinyAsrManager"), QVariant::fromValue(&tinyAsrManager)},
        {QStringLiteral("timelineEngine"), QVariant::fromValue(&timelineEngine)},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)}
    });
    auto rightSidebarPanel = instantiate(QStringLiteral("RightSidebarPanel.qml"), {
        {QStringLiteral("width"), 320},
        {QStringLiteral("height"), 600},
        {QStringLiteral("chatModel"), QVariant::fromValue(timelineEngine.chatModel())},
        {QStringLiteral("transcriptEngine"), QVariant::fromValue(&transcriptEngine)},
        {QStringLiteral("tinyAsrManager"), QVariant::fromValue(&tinyAsrManager)},
        {QStringLiteral("timelineEngine"), QVariant::fromValue(&timelineEngine)},
        {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)}
    });
    QVERIFY(transcriptPanel != nullptr);
    QVERIFY(rightSidebarPanel != nullptr);
    auto playerOsd = instantiate(QStringLiteral("PlayerOsd.qml"), {});
    auto playerOverlays = instantiate(QStringLiteral("PlayerOverlays.qml"), {
        {QStringLiteral("width"), 800},
        {QStringLiteral("height"), 600},
        {QStringLiteral("timelineEngine"), QVariant::fromValue(&timelineEngine)}
    });
    auto liveClassToolbar = instantiate(QStringLiteral("LiveClassToolbar.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)}
    });
    auto liveWebDialogs = instantiate(QStringLiteral("LiveWebDialogs.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("height"), 760}
    });
    {
        QQmlComponent hiddenBridgeComp(
            &engine,
            QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/LiveHiddenBridge.qml")));
        QVERIFY2(hiddenBridgeComp.isReady(), qPrintable(hiddenBridgeComp.errorString()));
    }
    LiveRoomClient liveClient;
    auto nativeLiveHeaderBar = instantiate(QStringLiteral("NativeLiveHeaderBar.qml"), {
        {QStringLiteral("width"), 1024},
        {QStringLiteral("liveClient"), QVariant::fromValue(&liveClient)}
    });
    auto nativeLiveSidebar = instantiate(QStringLiteral("NativeLiveSidebar.qml"), {
        {QStringLiteral("width"), 310},
        {QStringLiteral("height"), 640},
        {QStringLiteral("liveClient"), QVariant::fromValue(&liveClient)}
    });
    auto nativeLiveDevicePopup = instantiate(QStringLiteral("NativeLiveDevicePopup.qml"), {
        {QStringLiteral("liveClient"), QVariant::fromValue(&liveClient)}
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
    QVERIFY(settingsSectionCard != nullptr);
    QVERIFY(settingsToggleRow != nullptr);
    QVERIFY(settingsPlaybackSection != nullptr);
    QVERIFY(settingsServerSection != nullptr);
    QVERIFY(settingsPrivacySection != nullptr);
    QVERIFY(settingsDialog != nullptr);
    QVERIFY(exportDialog != nullptr);
    QVERIFY(batchDialog != nullptr);
    QVERIFY(chatPanel != nullptr);
    QVERIFY(playerOsd != nullptr);
    QVERIFY(playerOverlays != nullptr);
    QVERIFY(liveClassToolbar != nullptr);
    QVERIFY(liveWebDialogs != nullptr);
    QVERIFY(nativeLiveHeaderBar != nullptr);
    QVERIFY(nativeLiveSidebar != nullptr);
    QVERIFY(nativeLiveDevicePopup != nullptr);
    QVERIFY(nativeLivePanel != nullptr);

    QCoreApplication::processEvents();

    QMutexLocker locker(&capturedLog().mutex);
    QVERIFY2(capturedLog().runtimeErrors.isEmpty(),
             qPrintable(capturedLog().runtimeErrors.join(QLatin1Char('\n'))));
}

void QmlSmokeTests::testPhase2BInteractiveContracts()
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
    WebSessionManager webSession;
    webSession.setDownloadsDir(dlDir.path());
    LiveRoomClient liveClient;

    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("testAppSettings"), &appSettings);
    engine.rootContext()->setContextProperty(QStringLiteral("testWebSession"), &webSession);
    engine.rootContext()->setContextProperty(QStringLiteral("testLiveClient"), &liveClient);

    // 1) NativeLiveDevicePopup + DeviceCombo inline component with populated devices in RTL
    {
        const QByteArray qmlSrc = QByteArrayLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls.Basic\n"
            "import LibreConnect\n"
            "ApplicationWindow {\n"
            "    id: win\n"
            "    width: 640\n"
            "    height: 480\n"
            "    visible: true\n"
            "    LayoutMirroring.enabled: true\n"
            "    LayoutMirroring.childrenInherit: true\n"
            "    NativeLiveDevicePopup {\n"
            "        id: popup\n"
            "        parent: win.contentItem\n"
            "        liveClient: testLiveClient\n"
            "    }\n"
            "}\n");
        QQmlComponent comp(&engine);
        comp.setData(qmlSrc, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestDevicePopupHost.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> winObj(comp.create());
        QVERIFY2(winObj != nullptr, qPrintable(comp.errorString()));
        QCoreApplication::processEvents();

        QObject *popup = nullptr;
        for (QObject *child : winObj->findChildren<QObject *>()) {
            if (child->inherits("QQuickPopup")) {
                popup = child;
                break;
            }
        }
        QVERIFY(popup != nullptr);
        QVERIFY(QMetaObject::invokeMethod(popup, "open"));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(popup->property("width").toDouble(), 380.0);
        QVERIFY(popup->property("modal").toBool());

        QList<QObject *> combos;
        for (QObject *child : popup->findChildren<QObject *>()) {
            if (child->inherits("QQuickComboBox")) {
                combos.append(child);
            }
        }
        QCOMPARE(combos.size(), 2);

        QObject *micCombo = combos[0];
        QObject *camCombo = combos[1];

        // Null & empty devices should disable cleanly without warnings
        micCombo->setProperty("devices", QVariant());
        QCoreApplication::processEvents();
        QVERIFY(!micCombo->property("enabled").toBool());
        micCombo->setProperty("devices", QVariantList{});
        QCoreApplication::processEvents();
        QVERIFY(!micCombo->property("enabled").toBool());

        // Populate 2 devices and open combo popup
        const QVariantList mockMics{
            QVariantMap{{QStringLiteral("id"), QStringLiteral("mic-1")}, {QStringLiteral("label"), QStringLiteral("Mic One")}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("mic-2")}, {QStringLiteral("label"), QStringLiteral("Mic Two")}}
        };
        micCombo->setProperty("devices", mockMics);
        micCombo->setProperty("selectedId", QStringLiteral("mic-2"));
        QCoreApplication::processEvents();
        QVERIFY(micCombo->property("enabled").toBool());
        QCOMPARE(micCombo->property("currentIndex").toInt(), 1);

        QObject *micPopup = micCombo->property("popup").value<QObject *>();
        QVERIFY(micPopup != nullptr);
        QVERIFY(QMetaObject::invokeMethod(micPopup, "open"));
        QCoreApplication::processEvents();
        QTest::qWait(30);
        QVERIFY(micPopup->property("opened").toBool());
        QCOMPARE(micPopup->property("width").toDouble(), micCombo->property("width").toDouble());

        QQuickItem *listView = micPopup->property("contentItem").value<QQuickItem *>();
        QVERIFY(listView != nullptr);
        QCOMPARE(listView->property("count").toInt(), 2);
        QQuickItem *d0 = nullptr;
        QQuickItem *d1 = nullptr;
        QVERIFY(QMetaObject::invokeMethod(listView, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, d0), Q_ARG(int, 0)));
        QVERIFY(QMetaObject::invokeMethod(listView, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, d1), Q_ARG(int, 1)));
        QVERIFY(d0 != nullptr && d1 != nullptr);
        QVERIFY(d0->width() > 50.0 && d0->height() > 10.0);
        QVERIFY(d1->width() > 50.0 && d1->height() > 10.0);

        // Verify combo.highlightedIndex resolves inside Component { ItemDelegate { ... } }
        QMetaObject::invokeMethod(micCombo, "incrementCurrentIndex");
        QMetaObject::invokeMethod(micPopup, "close");
        QVERIFY(QMetaObject::invokeMethod(micPopup, "open"));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        const int hi = micCombo->property("highlightedIndex").toInt();
        QVERIFY(hi == 0 || hi == 1);
        QVERIFY(QMetaObject::invokeMethod(listView, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, d0), Q_ARG(int, 0)));
        QVERIFY(QMetaObject::invokeMethod(listView, "itemAtIndex", Q_RETURN_ARG(QQuickItem *, d1), Q_ARG(int, 1)));
        QVERIFY(d0 != nullptr && d1 != nullptr);
        QCOMPARE(d0->property("highlighted").toBool(), hi == 0);
        QCOMPARE(d1->property("highlighted").toBool(), hi == 1);

        // Verify selection signal updates liveClient.selectedAudioDeviceId
        QMetaObject::invokeMethod(micCombo, "activated", Q_ARG(int, 1));
        QCoreApplication::processEvents();
        QCOMPARE(liveClient.selectedAudioDeviceId(), QStringLiteral("mic-2"));

        // Verify webcam combo also activates cleanly
        const QVariantList mockCams{
            QVariantMap{{QStringLiteral("id"), QStringLiteral("cam-1")}, {QStringLiteral("label"), QStringLiteral("Cam One")}},
            QVariantMap{{QStringLiteral("id"), QStringLiteral("cam-2")}, {QStringLiteral("label"), QStringLiteral("Cam Two")}}
        };
        camCombo->setProperty("devices", mockCams);
        QCoreApplication::processEvents();
        QMetaObject::invokeMethod(camCombo, "activated", Q_ARG(int, 1));
        QCoreApplication::processEvents();
        QCOMPARE(liveClient.selectedVideoDeviceId(), QStringLiteral("cam-2"));

        // Close popup and test narrow parent clamping
        QMetaObject::invokeMethod(micPopup, "close");
        QMetaObject::invokeMethod(popup, "close");
        winObj->setProperty("width", 320);
        QCoreApplication::processEvents();
        QCOMPARE(popup->property("width").toDouble(), 272.0);
        winObj->setProperty("width", 40);
        QCoreApplication::processEvents();
        QCOMPARE(popup->property("width").toDouble(), 0.0);
    }

    // 2) NativeLivePanel sidebarTab initial property + two-way sync
    {
        QQmlComponent comp(&engine, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/NativeLivePanel.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> panel(comp.createWithInitialProperties({
            {QStringLiteral("width"), 1024},
            {QStringLiteral("height"), 700},
            {QStringLiteral("webSession"), QVariant::fromValue(&webSession)},
            {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
            {QStringLiteral("sidebarTab"), 1}
        }));
        QVERIFY2(panel != nullptr, qPrintable(comp.errorString()));
        QCoreApplication::processEvents();
        QCOMPARE(panel->property("sidebarTab").toInt(), 1);

        QObject *sidebar = nullptr;
        for (QObject *child : panel->findChildren<QObject *>()) {
            if (child->metaObject()->indexOfProperty("sidebarTab") >= 0
                && child->metaObject()->indexOfMethod("roleLabel(QVariant)") >= 0) {
                sidebar = child;
                break;
            }
        }
        QVERIFY(sidebar != nullptr);
        QCOMPARE(sidebar->property("sidebarTab").toInt(), 1);

        QObject *chatTabBtn = nullptr;
        for (QObject *child : sidebar->findChildren<QObject *>()) {
            if (child->inherits("QQuickAbstractButton")
                && child->property("text").toString().startsWith(QStringLiteral("Chat"))) {
                chatTabBtn = child;
                break;
            }
        }
        QVERIFY(chatTabBtn != nullptr);
        QVERIFY(QMetaObject::invokeMethod(chatTabBtn, "clicked"));
        QCoreApplication::processEvents();
        QCOMPARE(sidebar->property("sidebarTab").toInt(), 0);
        QCOMPARE(panel->property("sidebarTab").toInt(), 0);

        panel->setProperty("sidebarTab", 1);
        QCoreApplication::processEvents();
        QCOMPARE(sidebar->property("sidebarTab").toInt(), 1);

        QVERIFY(QMetaObject::invokeMethod(chatTabBtn, "clicked"));
        QCoreApplication::processEvents();
        QCOMPARE(sidebar->property("sidebarTab").toInt(), 0);
        QCOMPARE(panel->property("sidebarTab").toInt(), 0);
    }

    // 3) LiveClassToolbar serverCombo popup in RTL at narrow width (640px) + URL LTR check
    {
        QVERIFY(webSession.addServerProfile(QStringLiteral("Server One"), QStringLiteral("https://connect.one.edu")));
        QVERIFY(webSession.addServerProfile(QStringLiteral("Server Two"), QStringLiteral("https://connect.two.edu")));

        const QByteArray qmlSrc = QByteArrayLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls.Basic\n"
            "import LibreConnect\n"
            "ApplicationWindow {\n"
            "    id: win\n"
            "    width: 640\n"
            "    height: 480\n"
            "    visible: true\n"
            "    LayoutMirroring.enabled: true\n"
            "    LayoutMirroring.childrenInherit: true\n"
            "    LiveClassToolbar {\n"
            "        id: tb\n"
            "        width: win.width\n"
            "        webSession: testWebSession\n"
            "    }\n"
            "}\n");
        QQmlComponent comp(&engine);
        comp.setData(qmlSrc, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestToolbarHost.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> winObj(comp.create());
        QVERIFY2(winObj != nullptr, qPrintable(comp.errorString()));
        QCoreApplication::processEvents();
        QTest::qWait(30);

        QObject *toolbar = nullptr;
        QQuickItem *serverCombo = nullptr;
        for (QObject *child : winObj->findChildren<QObject *>()) {
            if (child->metaObject()->indexOfMethod("setUrlTextIfUnfocused(QVariant)") >= 0) {
                toolbar = child;
            }
            if (!serverCombo && child->inherits("QQuickComboBox")) {
                serverCombo = qobject_cast<QQuickItem *>(child);
            }
        }
        QVERIFY(toolbar != nullptr);
        QVERIFY(serverCombo != nullptr);

        QObject *serverPopup = serverCombo->property("popup").value<QObject *>();
        QVERIFY(serverPopup != nullptr);
        QVERIFY(QMetaObject::invokeMethod(serverPopup, "open"));
        QCoreApplication::processEvents();
        QTest::qWait(30);
        const double pw = serverPopup->property("width").toDouble();
        const double px = serverPopup->property("x").toDouble();
        const QPointF topLeftInWin = serverCombo->mapToScene(QPointF(px, 0));
        QVERIFY2(pw >= 220.0, qPrintable(QStringLiteral("serverCombo popup too narrow: %1").arg(pw)));
        QVERIFY2(topLeftInWin.x() >= 0.0 && topLeftInWin.x() + pw <= 640.0,
                 qPrintable(QStringLiteral("serverCombo popup out of bounds in RTL 640px: sceneX=%1 w=%2")
                                .arg(topLeftInWin.x())
                                .arg(pw)));
        QQuickItem *serverList = serverPopup->property("contentItem").value<QQuickItem *>();
        QVERIFY(serverList != nullptr);
        QVERIFY(serverList->property("count").toInt() >= 2);

        QSignalSpy navSpy(toolbar, SIGNAL(navigateRequested(QString)));
        QMetaObject::invokeMethod(serverCombo, "activated", Q_ARG(int, 1));
        QCoreApplication::processEvents();
        QCOMPARE(navSpy.count(), 1);
        QMetaObject::invokeMethod(serverPopup, "close");

        QVERIFY(QMetaObject::invokeMethod(toolbar, "setUrlTextIfUnfocused",
                                          Q_ARG(QVariant, QStringLiteral("https://example.edu/room"))));
        QCOMPARE(toolbar->property("urlInputText").toString(), QStringLiteral("https://example.edu/room"));
    // 3b) Check urlInput container exists inside LiveClassToolbar
        QQuickItem *urlBarContainer = nullptr;
        for (QQuickItem *child : toolbar->findChildren<QQuickItem *>()) {
            for (QQuickItem *grand : child->childItems()) {
                if (grand->inherits("QQuickTextInput")) {
                    urlBarContainer = child;
                    break;
                }
            }
            if (urlBarContainer) break;
        }
        QVERIFY(urlBarContainer != nullptr);
    }

    // 4) LiveWebDialogs hosted in ApplicationWindow: media permission, jsDialog prompt/confirm/alert + Escape/double-open, urlToLocalPath
    {
        const QByteArray qmlSrc = QByteArrayLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls.Basic\n"
            "import LibreConnect\n"
            "ApplicationWindow {\n"
            "    id: win\n"
            "    width: 800\n"
            "    height: 600\n"
            "    visible: true\n"
            "    LayoutMirroring.enabled: true\n"
            "    LayoutMirroring.childrenInherit: true\n"
            "    LiveWebDialogs {\n"
            "        id: dlgs\n"
            "        anchors.fill: parent\n"
            "    }\n"
            "    property int acceptCount: 0\n"
            "    property int rejectCount: 0\n"
            "    property string lastAcceptedText: ''\n"
            "    function makeReq(title, msg, defaultText) {\n"
            "        return {\n"
            "            title: title,\n"
            "            message: msg,\n"
            "            defaultText: defaultText,\n"
            "            dialogAccept: function(txt) { win.acceptCount++; win.lastAcceptedText = txt !== undefined ? String(txt) : '' },\n"
            "            dialogReject: function() { win.rejectCount++ }\n"
            "        }\n"
            "    }\n"
            "    function testJsFlow() {\n"
            "        var r1 = makeReq('T1', 'M1', 'hello')\n"
            "        var r2 = makeReq('T2', 'M2', undefined)\n"
            "        dlgs.openJsDialog(r1, true, false)\n"
            "        dlgs.openJsDialog(r2, false, true)\n"
            "        dlgs.resolvePendingJsDialog(true)\n"
            "        var r3 = makeReq('T3', 'M3', 'def')\n"
            "        dlgs.openJsDialog(r3, true, false)\n"
            "        dlgs.resolvePendingJsDialog(true)\n"
            "    }\n"
            "    function openPrompt() {\n"
            "        var r = makeReq('Prompt', 'Enter value', 'init')\n"
            "        dlgs.openJsDialog(r, true, false)\n"
            "    }\n"
            "    function openAlert() {\n"
            "        var r = makeReq('Alert', 'Notice', '')\n"
            "        dlgs.openJsDialog(r, false, true)\n"
            "    }\n"
            "}\n");
        QQmlComponent comp(&engine);
        comp.setData(qmlSrc, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestWebDialogsHost.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> host(comp.create());
        QVERIFY2(host != nullptr, qPrintable(comp.errorString()));
        QCoreApplication::processEvents();
        QTest::qWait(20);

        QObject *dlgs = nullptr;
        for (QObject *child : host->findChildren<QObject *>()) {
            if (child->metaObject()->indexOfMethod("openJsDialog(QVariant,QVariant,QVariant)") >= 0) {
                dlgs = child;
                break;
            }
        }
        QVERIFY(dlgs != nullptr);
        QSignalSpy mediaSpy(dlgs, SIGNAL(mediaPermissionResolved(QVariant,int,bool)));
        QMetaObject::invokeMethod(dlgs, "openMediaPermission",
                                  Q_ARG(QVariant, QStringLiteral("https://a.edu")),
                                  Q_ARG(QVariant, 1),
                                  Q_ARG(QVariant, QStringLiteral("a.edu")),
                                  Q_ARG(QVariant, QStringLiteral("میکروفون")));
        QCoreApplication::processEvents();
        QMetaObject::invokeMethod(dlgs, "openMediaPermission",
                                  Q_ARG(QVariant, QStringLiteral("https://b.edu")),
                                  Q_ARG(QVariant, 2),
                                  Q_ARG(QVariant, QStringLiteral("b.edu")),
                                  Q_ARG(QVariant, QStringLiteral("وب‌کم")));
        QCoreApplication::processEvents();
        QCOMPARE(mediaSpy.count(), 1);
        QCOMPARE(mediaSpy.at(0).at(2).toBool(), false);
        // Simulate closing mediaPermissionDialog (same as Escape) without clicking Allow/Reject
        QObject *mediaDlg = nullptr;
        QObject *jsDlg = nullptr;
        for (QObject *child : dlgs->findChildren<QObject *>()) {
            if (child->inherits("QQuickDialog")) {
                if (!mediaDlg) mediaDlg = child;
                else jsDlg = child;
            }
        }
        QVERIFY(mediaDlg != nullptr && jsDlg != nullptr);
        QVERIFY(mediaDlg->property("opened").toBool());
        QMetaObject::invokeMethod(mediaDlg, "close");
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(mediaSpy.count(), 2);
        QCOMPARE(mediaSpy.at(1).at(2).toBool(), false);

        // Open prompt, verify input & cancel visible, then close without clicking -> rejects once
        QMetaObject::invokeMethod(host.get(), "openPrompt");
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QVERIFY(jsDlg->property("opened").toBool());
        bool foundPromptInput = false;
        bool cancelVisible = false;
        for (QQuickItem *it : jsDlg->findChildren<QQuickItem *>()) {
            if (it->inherits("QQuickTextInput")) {
                foundPromptInput = it->isVisible();
            }
            if (it->inherits("QQuickAbstractButton")
                && it->property("text").toString() == QStringLiteral("Cancel")) {
                cancelVisible = it->isVisible();
            }
        }
        QVERIFY(foundPromptInput);
        QVERIFY(cancelVisible);
        QMetaObject::invokeMethod(jsDlg, "close");
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(host->property("rejectCount").toInt(), 1);

        // Open alert, verify input & cancel hidden
        QMetaObject::invokeMethod(host.get(), "openAlert");
        QCoreApplication::processEvents();
        QTest::qWait(20);
        bool alertInputVisible = true;
        bool alertCancelVisible = true;
        for (QQuickItem *it : jsDlg->findChildren<QQuickItem *>()) {
            if (it->inherits("QQuickTextInput")) {
                alertInputVisible = it->isVisible();
            }
            if (it->inherits("QQuickAbstractButton")
                && it->property("text").toString() == QStringLiteral("Cancel")) {
                alertCancelVisible = it->isVisible();
            }
        }
        QVERIFY(!alertInputVisible);
        QVERIFY(!alertCancelVisible);
        QMetaObject::invokeMethod(dlgs, "resolvePendingJsDialog", Q_ARG(QVariant, true));
        QMetaObject::invokeMethod(jsDlg, "close");
        QCoreApplication::processEvents();
        QCOMPARE(host->property("acceptCount").toInt(), 1);

        QMetaObject::invokeMethod(host.get(), "testJsFlow");
        QCoreApplication::processEvents();
        QCOMPARE(host->property("rejectCount").toInt(), 2);
        QCOMPARE(host->property("acceptCount").toInt(), 3);
        QCOMPARE(host->property("lastAcceptedText").toString(), QStringLiteral("def"));

        QVariant winPath;
        QVERIFY(QMetaObject::invokeMethod(dlgs, "urlToLocalPath", Q_RETURN_ARG(QVariant, winPath),
                                          Q_ARG(QVariant, QStringLiteral("file:///C:/Users/a%20b/%D8%AF%D8%B1%D8%B3.pdf"))));
        QCOMPARE(winPath.toString(), QStringLiteral("C:/Users/a b/درس.pdf"));
        QVariant badPath;
        QVERIFY(QMetaObject::invokeMethod(dlgs, "urlToLocalPath", Q_RETURN_ARG(QVariant, badPath),
                                          Q_ARG(QVariant, QStringLiteral("file:///bad%ZZ"))));
        QCOMPARE(badPath.toString(), QStringLiteral("/bad%ZZ"));
    }

    // 5) SettingsPlaybackSection with deepFilterManager: null + button actions
    {
        QQmlComponent comp(&engine, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/SettingsPlaybackSection.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> obj(comp.createWithInitialProperties({
            {QStringLiteral("width"), 560},
            {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
            {QStringLiteral("deepFilterManager"), QVariant::fromValue<QObject *>(nullptr)}
        }));
        QVERIFY2(obj != nullptr, qPrintable(comp.errorString()));
        QCoreApplication::processEvents();

        QSignalSpy fbSpy(obj.get(), SIGNAL(feedbackRequested(QString,bool)));
        std::function<QQuickItem *(QQuickItem *, const QString &)> findBtnByText =
            [&findBtnByText](QQuickItem *rootItem, const QString &txt) -> QQuickItem * {
                if (!rootItem) return nullptr;
                if (rootItem->inherits("QQuickAbstractButton") && rootItem->property("text").toString() == txt) {
                    return rootItem;
                }
                for (QQuickItem *ch : rootItem->childItems()) {
                    if (QQuickItem *found = findBtnByText(ch, txt)) {
                        return found;
                    }
                }
                return nullptr;
            };
        QQuickItem *speed2Btn = findBtnByText(qobject_cast<QQuickItem *>(obj.get()), QStringLiteral("2x"));
        QVERIFY(speed2Btn != nullptr);
        QVERIFY(QMetaObject::invokeMethod(speed2Btn, "clicked"));
        QCoreApplication::processEvents();
        QCOMPARE(fbSpy.count(), 1);
        QVERIFY(qAbs(appSettings.defaultPlaybackSpeed() - 2.0) < 0.01);
    }

    // 6) SettingsDialog resetToDefaults + SettingsServerSection addNewServer
    {
        QQmlComponent comp(&engine, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/SettingsDialog.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> dlg(comp.createWithInitialProperties({
            {QStringLiteral("width"), 1024},
            {QStringLiteral("height"), 760},
            {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
            {QStringLiteral("webSession"), QVariant::fromValue(&webSession)},
            {QStringLiteral("deepFilterManager"), QVariant::fromValue<QObject *>(nullptr)}
        }));
        QVERIFY2(dlg != nullptr, qPrintable(comp.errorString()));
        QCoreApplication::processEvents();

        std::function<QQuickItem *(QQuickItem *, const QString &)> findBtnByText =
            [&findBtnByText](QQuickItem *rootItem, const QString &txt) -> QQuickItem * {
                if (!rootItem) return nullptr;
                if (rootItem->inherits("QQuickAbstractButton") && rootItem->property("text").toString() == txt) {
                    return rootItem;
                }
                for (QQuickItem *ch : rootItem->childItems()) {
                    if (QQuickItem *found = findBtnByText(ch, txt)) {
                        return found;
                    }
                }
                return nullptr;
            };
        QQuickItem *resetBtn = findBtnByText(qobject_cast<QQuickItem *>(dlg.get()), QStringLiteral("Reset to Defaults"));
        QVERIFY(resetBtn != nullptr);
        QVERIFY(QMetaObject::invokeMethod(resetBtn, "clicked"));
        QCoreApplication::processEvents();
        QVERIFY(qAbs(appSettings.defaultPlaybackSpeed() - 1.0) < 0.05);
        QVERIFY(!dlg->property("feedbackText").toString().isEmpty());
        QVERIFY(!dlg->property("feedbackIsError").toBool());

        // Test SettingsServerSection invalid & valid addNewServer
        std::function<QObject *(QQuickItem *)> findServerSection =
            [&findServerSection](QQuickItem *rootItem) -> QObject * {
                if (!rootItem) return nullptr;
                if (rootItem->metaObject()->indexOfMethod("addNewServer()") >= 0) {
                    return rootItem;
                }
                for (QQuickItem *ch : rootItem->childItems()) {
                    if (QObject *found = findServerSection(ch)) {
                        return found;
                    }
                }
                return nullptr;
            };
        QObject *serverSection = findServerSection(qobject_cast<QQuickItem *>(dlg.get()));
        QVERIFY(serverSection != nullptr);
        QVERIFY(QMetaObject::invokeMethod(serverSection, "addNewServer"));
        QCoreApplication::processEvents();
        QVERIFY(dlg->property("feedbackIsError").toBool());

        // Fill valid server URL and invoke addNewServer
        QList<QQuickItem *> inputs;
        std::function<void(QQuickItem *)> collectInputs = [&collectInputs, &inputs](QQuickItem *rootItem) {
            if (!rootItem) return;
            if (rootItem->inherits("QQuickTextInput")) inputs.append(rootItem);
            for (QQuickItem *ch : rootItem->childItems()) collectInputs(ch);
        };
        collectInputs(qobject_cast<QQuickItem *>(serverSection));
        QCOMPARE(inputs.size(), 3);
        inputs[1]->setProperty("text", QStringLiteral("Test Uni"));
        inputs[2]->setProperty("text", QStringLiteral("https://connect.testuni.edu"));
        QVERIFY(QMetaObject::invokeMethod(serverSection, "addNewServer"));
        QCoreApplication::processEvents();
        QVERIFY(!dlg->property("feedbackIsError").toBool());
        QCOMPARE(inputs[1]->property("text").toString(), QString());
        QCOMPARE(inputs[2]->property("text").toString(), QString());
        QCOMPARE(inputs[0]->property("text").toString(), QStringLiteral("https://connect.testuni.edu"));
    }

    QMutexLocker locker(&capturedLog().mutex);
    QVERIFY2(capturedLog().runtimeErrors.isEmpty(),
             qPrintable(capturedLog().runtimeErrors.join(QLatin1Char('\n'))));
}

void QmlSmokeTests::testLanguagePickerAndLiveSwitch()
{
    QVERIFY(QStandardPaths::isTestModeEnabled());

    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    const QString prevOrg = QCoreApplication::organizationName();
    const QString prevApp = QCoreApplication::applicationName();
    const Qt::LayoutDirection prevDir = QGuiApplication::layoutDirection();
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, cfgDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, cfgDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("LibreConnectTest"));
    QCoreApplication::setApplicationName(QStringLiteral("LanguagePickerQmlTest"));

    {
        QMutexLocker locker(&capturedLog().mutex);
        capturedLog().runtimeErrors.clear();
    }
    g_prevHandler = qInstallMessageHandler(qmlSmokeMessageHandler);
    auto restoreAll = qScopeGuard([this, prevOrg, prevApp, prevDir]() {
        qInstallMessageHandler(g_prevHandler);
        g_prevHandler = nullptr;
        QGuiApplication::setLayoutDirection(prevDir);
        {
            QSettings cleanup;
            cleanup.clear();
            cleanup.sync();
        }
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_env.configDirPath());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_env.configDirPath());
        QCoreApplication::setOrganizationName(prevOrg);
        QCoreApplication::setApplicationName(prevApp);
    });

    {
        QSettings s;
        s.clear();
        s.sync();
    }

    AppSettings appSettings;
    TranslationManager translationManager;
    WebSessionManager webSession;
    webSession.setDownloadsDir(dlDir.path());

    QQmlEngine engine;
    translationManager.attachEngine(&engine);
    engine.rootContext()->setContextProperty(QStringLiteral("testAppSettings"), &appSettings);
    engine.rootContext()->setContextProperty(QStringLiteral("testTranslationManager"), &translationManager);
    engine.rootContext()->setContextProperty(QStringLiteral("testWebSession"), &webSession);

    QVERIFY(appSettings.languagePromptNeeded());
    QVERIFY(translationManager.applyLanguage(QStringLiteral("en")));

    std::function<QQuickItem *(QQuickItem *, const QString &)> findItemByObjectName =
        [&findItemByObjectName](QQuickItem *rootItem, const QString &name) -> QQuickItem * {
            if (!rootItem) {
                return nullptr;
            }
            if (rootItem->objectName() == name) {
                return rootItem;
            }
            for (QQuickItem *ch : rootItem->childItems()) {
                if (QQuickItem *found = findItemByObjectName(ch, name)) {
                    return found;
                }
            }
            return nullptr;
        };
    auto findByObjectName = [&findItemByObjectName](QObject *rootObj, const QString &name) -> QObject * {
        if (!rootObj) {
            return nullptr;
        }
        if (auto *win = qobject_cast<QQuickWindow *>(rootObj)) {
            if (QQuickItem *found = findItemByObjectName(win->contentItem(), name)) {
                return found;
            }
        }
        if (auto *item = qobject_cast<QQuickItem *>(rootObj)) {
            if (QQuickItem *found = findItemByObjectName(item, name)) {
                return found;
            }
        }
        return rootObj->findChild<QObject *>(name);
    };
    std::function<bool(QQuickItem *, const QString &)> itemTreeHasText =
        [&itemTreeHasText](QQuickItem *rootItem, const QString &expected) -> bool {
            if (!rootItem) {
                return false;
            }
            if (rootItem->property("text").toString() == expected) {
                return true;
            }
            for (QQuickItem *ch : rootItem->childItems()) {
                if (itemTreeHasText(ch, expected)) {
                    return true;
                }
            }
            return false;
        };
    auto hasLabelText = [&itemTreeHasText](QObject *rootObj, const QString &expected) -> bool {
        if (auto *win = qobject_cast<QQuickWindow *>(rootObj)) {
            if (itemTreeHasText(win->contentItem(), expected)) {
                return true;
            }
        }
        if (auto *item = qobject_cast<QQuickItem *>(rootObj)) {
            if (itemTreeHasText(item, expected)) {
                return true;
            }
        }
        for (QQuickItem *it : rootObj->findChildren<QQuickItem *>()) {
            if (it->property("text").toString() == expected) {
                return true;
            }
        }
        return false;
    };

    // 1) LanguagePickerDialog in English (LTR) and Persian (RTL) with Escape swallowed and fixed card order
    {
        const QByteArray hostQml = QByteArrayLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import LibreConnect\n"
            "ApplicationWindow {\n"
            "    id: win\n"
            "    width: 720\n"
            "    height: 520\n"
            "    visible: true\n"
            "    LayoutMirroring.enabled: testTranslationManager.isRtl\n"
            "    LayoutMirroring.childrenInherit: true\n"
            "    property string lastPicked: ''\n"
            "    property int pickCount: 0\n"
            "    Button {\n"
            "        objectName: 'bgFocusTrapSentinel'\n"
            "        text: 'Background'\n"
            "        activeFocusOnTab: true\n"
            "    }\n"
            "    LanguagePickerDialog {\n"
            "        id: picker\n"
            "        anchors.fill: parent\n"
            "        onLanguageSelected: (lang) => {\n"
            "            win.lastPicked = lang\n"
            "            win.pickCount++\n"
            "            if (testTranslationManager.applyLanguage(lang)) {\n"
            "                testAppSettings.selectInitialLanguage(lang)\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");

        QQmlComponent comp(&engine);
        comp.setData(hostQml, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestLanguagePickerHost.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> winObj(comp.create());
        QVERIFY2(winObj != nullptr, qPrintable(comp.errorString()));
        auto *win = qobject_cast<QQuickWindow *>(winObj.get());
        QVERIFY(win != nullptr);
        QCoreApplication::processEvents();
        QTest::qWait(25);

        QVERIFY(hasLabelText(winObj.get(), QStringLiteral("You can change this later in Settings.")));
        auto *enCard = qobject_cast<QQuickItem *>(findByObjectName(winObj.get(), QStringLiteral("languageCard_en")));
        auto *faCard = qobject_cast<QQuickItem *>(findByObjectName(winObj.get(), QStringLiteral("languageCard_fa")));
        QVERIFY(enCard != nullptr && faCard != nullptr);
        const double enSceneX = enCard->mapToScene(QPointF(0, 0)).x();
        const double faSceneX = faCard->mapToScene(QPointF(0, 0)).x();
        QVERIFY2(enSceneX < faSceneX,
                 qPrintable(QStringLiteral("Expected English left of Persian in LTR: en=%1 fa=%2")
                                .arg(enSceneX).arg(faSceneX)));

        // Escape must be swallowed without selecting a language
        QTest::keyClick(win, Qt::Key_Escape);
        QCoreApplication::processEvents();
        QCOMPARE(winObj->property("pickCount").toInt(), 0);
        QVERIFY(appSettings.languagePromptNeeded());

        // Focus trap: Tab and Shift+Tab must cycle inside the dialog cards and never escape to background controls
        enCard->forceActiveFocus();
        QCoreApplication::processEvents();
        QVERIFY(enCard->hasActiveFocus());
        QTest::keyClick(win, Qt::Key_Tab);
        QCoreApplication::processEvents();
        QVERIFY2(faCard->hasActiveFocus(), "Expected Tab from English card to move focus to Persian card");
        QTest::keyClick(win, Qt::Key_Tab);
        QCoreApplication::processEvents();
        QVERIFY2(enCard->hasActiveFocus(), "Expected Tab from Persian card to wrap focus back to English card");
        QTest::keyClick(win, Qt::Key_Tab, Qt::ShiftModifier);
        QCoreApplication::processEvents();
        QVERIFY2(faCard->hasActiveFocus(), "Expected Shift+Tab from English card to wrap focus to Persian card");
        QTest::keyClick(win, Qt::Key_Right);
        QCoreApplication::processEvents();
        QVERIFY2(enCard->hasActiveFocus(), "Expected Right arrow from Persian card to wrap focus to English card");
        QTest::keyClick(win, Qt::Key_Left);
        QCoreApplication::processEvents();
        QVERIFY2(faCard->hasActiveFocus(), "Expected Left arrow from English card to wrap focus to Persian card");

        // Keyboard Return on Persian card selects "fa", persists setting, updates RTL, and retranslates live
        faCard->forceActiveFocus();
        QCoreApplication::processEvents();
        QTest::keyClick(win, Qt::Key_Return);
        QCoreApplication::processEvents();
        QTest::qWait(25);

        QCOMPARE(winObj->property("pickCount").toInt(), 1);
        QCOMPARE(winObj->property("lastPicked").toString(), QStringLiteral("fa"));
        QCOMPARE(appSettings.uiLanguage(), QStringLiteral("fa"));
        QCOMPARE(appSettings.languagePromptNeeded(), false);
        QCOMPARE(translationManager.currentLanguage(), QStringLiteral("fa"));
        QCOMPARE(translationManager.isRtl(), true);
        QCOMPARE(QGuiApplication::layoutDirection(), Qt::RightToLeft);
        QVERIFY(hasLabelText(winObj.get(), QStringLiteral("می‌توانید این گزینه را هر زمان در تنظیمات تغییر دهید.")));

        // Cards stay in fixed order even while window is mirrored RTL
        const double enSceneXRtl = enCard->mapToScene(QPointF(0, 0)).x();
        const double faSceneXRtl = faCard->mapToScene(QPointF(0, 0)).x();
        QVERIFY2(enSceneXRtl < faSceneXRtl,
                 qPrintable(QStringLiteral("Expected fixed English-left order in RTL: en=%1 fa=%2")
                                .arg(enSceneXRtl).arg(faSceneXRtl)));

        // Real mouse click on English card switches live back to English LTR
        const QPoint enClickPos = enCard->mapToScene(QPointF(enCard->width() / 2.0, enCard->height() / 2.0)).toPoint();
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, enClickPos);
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(winObj->property("pickCount").toInt(), 2);
        QCOMPARE(appSettings.uiLanguage(), QStringLiteral("en"));
        QCOMPARE(translationManager.isRtl(), false);
        QCOMPARE(QGuiApplication::layoutDirection(), Qt::LeftToRight);
        QVERIFY(hasLabelText(winObj.get(), QStringLiteral("You can change this later in Settings.")));

        // Keyboard Space on Persian card selects "fa" and Enter on English card switches back to "en"
        faCard->forceActiveFocus();
        QCoreApplication::processEvents();
        QTest::keyClick(win, Qt::Key_Space);
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(winObj->property("pickCount").toInt(), 3);
        QCOMPARE(appSettings.uiLanguage(), QStringLiteral("fa"));

        enCard->forceActiveFocus();
        QCoreApplication::processEvents();
        QTest::keyClick(win, Qt::Key_Enter);
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(winObj->property("pickCount").toInt(), 4);
        QCOMPARE(appSettings.uiLanguage(), QStringLiteral("en"));

        // Tiny geometry clamping must never give Flickable negative width/height
        win->resize(32, 32);
        QCoreApplication::processEvents();
        QTest::qWait(15);
        std::function<bool(QQuickItem *)> hasNegativeFlickable =
            [&hasNegativeFlickable](QQuickItem *item) -> bool {
                if (!item) {
                    return false;
                }
                if (item->inherits("QQuickFlickable")
                    && (item->width() < 0.0 || item->height() < 0.0)) {
                    return true;
                }
                for (QQuickItem *ch : item->childItems()) {
                    if (hasNegativeFlickable(ch)) {
                        return true;
                    }
                }
                return false;
            };
        QVERIFY2(!hasNegativeFlickable(win->contentItem()),
                 "LanguagePickerDialog Flickable must not have negative dimensions on tiny windows");
    }

    // 1b) Main.qml-style Loader self-teardown via mouse click and keyboard Space
    {
        const QByteArray loaderHostQml = QByteArrayLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import LibreConnect\n"
            "ApplicationWindow {\n"
            "    id: win\n"
            "    width: 720\n"
            "    height: 520\n"
            "    visible: true\n"
            "    property bool showPicker: true\n"
            "    property string picked: ''\n"
            "    Loader {\n"
            "        anchors.fill: parent\n"
            "        active: win.showPicker\n"
            "        sourceComponent: Component {\n"
            "            LanguagePickerDialog {\n"
            "                onLanguageSelected: (lang) => {\n"
            "                    win.picked = lang\n"
            "                    win.showPicker = false\n"
            "                }\n"
            "            }\n"
            "        }\n"
            "    }\n"
            "}\n");

        QQmlComponent comp(&engine);
        comp.setData(loaderHostQml, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestPickerLoaderHost.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> winObj(comp.create());
        QVERIFY2(winObj != nullptr, qPrintable(comp.errorString()));
        auto *win = qobject_cast<QQuickWindow *>(winObj.get());
        QVERIFY(win != nullptr);
        QCoreApplication::processEvents();
        QTest::qWait(20);

        auto *faCard = qobject_cast<QQuickItem *>(findByObjectName(winObj.get(), QStringLiteral("languageCard_fa")));
        QVERIFY(faCard != nullptr);
        const QPoint faClickPos = faCard->mapToScene(QPointF(faCard->width() / 2.0, faCard->height() / 2.0)).toPoint();
        QTest::mouseClick(win, Qt::LeftButton, Qt::NoModifier, faClickPos);
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(winObj->property("showPicker").toBool(), false);
        QCOMPARE(winObj->property("picked").toString(), QStringLiteral("fa"));
    }

    // 2) SettingsDialog live language switch via buttons
    {
        const QByteArray hostQml = QByteArrayLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import LibreConnect\n"
            "ApplicationWindow {\n"
            "    id: win\n"
            "    width: 900\n"
            "    height: 760\n"
            "    visible: true\n"
            "    LayoutMirroring.enabled: testTranslationManager.isRtl\n"
            "    LayoutMirroring.childrenInherit: true\n"
            "    SettingsDialog {\n"
            "        id: dlg\n"
            "        anchors.fill: parent\n"
            "        appSettings: testAppSettings\n"
            "        translationManager: testTranslationManager\n"
            "        webSession: testWebSession\n"
            "    }\n"
            "}\n");

        QQmlComponent comp(&engine);
        comp.setData(hostQml, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestSettingsLangHost.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> winObj(comp.create());
        QVERIFY2(winObj != nullptr, qPrintable(comp.errorString()));
        QCoreApplication::processEvents();
        QTest::qWait(20);

        QObject *dlg = nullptr;
        for (QObject *ch : winObj->findChildren<QObject *>()) {
            if (ch->metaObject()->indexOfProperty("feedbackText") >= 0) {
                dlg = ch;
                break;
            }
        }
        QVERIFY(dlg != nullptr);
        QObject *enBtn = findByObjectName(dlg, QStringLiteral("settingsLangBtn_en"));
        QObject *faBtn = findByObjectName(dlg, QStringLiteral("settingsLangBtn_fa"));
        QVERIFY(enBtn != nullptr && faBtn != nullptr);
        QCOMPARE(enBtn->property("active").toBool(), true);
        QCOMPARE(faBtn->property("active").toBool(), false);
        QVERIFY(hasLabelText(dlg, QStringLiteral("Language")));

        // Switch live to Persian
        QVERIFY(QMetaObject::invokeMethod(faBtn, "clicked"));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(translationManager.currentLanguage(), QStringLiteral("fa"));
        QCOMPARE(translationManager.isRtl(), true);
        QCOMPARE(QGuiApplication::layoutDirection(), Qt::RightToLeft);
        QCOMPARE(appSettings.uiLanguage(), QStringLiteral("fa"));
        QCOMPARE(faBtn->property("active").toBool(), true);
        QCOMPARE(enBtn->property("active").toBool(), false);
        QVERIFY(hasLabelText(dlg, QStringLiteral("زبان برنامه")));
        QCOMPARE(dlg->property("feedbackText").toString(), QStringLiteral("زبان برنامه به فارسی تغییر کرد."));
        QCOMPARE(dlg->property("feedbackIsError").toBool(), false);

        // Switch live back to English
        QVERIFY(QMetaObject::invokeMethod(enBtn, "clicked"));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(translationManager.currentLanguage(), QStringLiteral("en"));
        QCOMPARE(translationManager.isRtl(), false);
        QCOMPARE(QGuiApplication::layoutDirection(), Qt::LeftToRight);
        QCOMPARE(appSettings.uiLanguage(), QStringLiteral("en"));
        QCOMPARE(enBtn->property("active").toBool(), true);
        QCOMPARE(faBtn->property("active").toBool(), false);
        QVERIFY(hasLabelText(dlg, QStringLiteral("Language")));
        QCOMPARE(dlg->property("feedbackText").toString(), QStringLiteral("Language changed to English."));
        QCOMPARE(dlg->property("feedbackIsError").toBool(), false);
    }

    // 3) Backward-compatible SettingsDialog with translationManager: null
    {
        appSettings.setUiLanguage(QStringLiteral("fa"));
        QQmlComponent comp(&engine, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/SettingsDialog.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> dlg(comp.createWithInitialProperties({
            {QStringLiteral("width"), 900},
            {QStringLiteral("height"), 760},
            {QStringLiteral("appSettings"), QVariant::fromValue(&appSettings)},
            {QStringLiteral("webSession"), QVariant::fromValue(&webSession)}
        }));
        QVERIFY2(dlg != nullptr, qPrintable(comp.errorString()));
        QCoreApplication::processEvents();

        QObject *enBtn = findByObjectName(dlg.get(), QStringLiteral("settingsLangBtn_en"));
        QObject *faBtn = findByObjectName(dlg.get(), QStringLiteral("settingsLangBtn_fa"));
        QVERIFY(enBtn != nullptr && faBtn != nullptr);
        QCOMPARE(faBtn->property("active").toBool(), true);

        QVERIFY(QMetaObject::invokeMethod(enBtn, "clicked"));
        QCoreApplication::processEvents();
        QCOMPARE(appSettings.uiLanguage(), QStringLiteral("en"));
        QCOMPARE(enBtn->property("active").toBool(), true);
        QCOMPARE(dlg->property("feedbackIsError").toBool(), false);
    }

    // 4) SettingsDialog error path when applyLanguage() returns false preserves persisted language
    {
        QVERIFY(translationManager.applyLanguage(QStringLiteral("en")));
        appSettings.setUiLanguage(QStringLiteral("en"));

        const QByteArray failHostQml = QByteArrayLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import LibreConnect\n"
            "ApplicationWindow {\n"
            "    width: 900\n"
            "    height: 760\n"
            "    visible: true\n"
            "    QtObject {\n"
            "        id: failingTm\n"
            "        property string currentLanguage: 'en'\n"
            "        function applyLanguage(lang) { return false }\n"
            "    }\n"
            "    SettingsDialog {\n"
            "        anchors.fill: parent\n"
            "        appSettings: testAppSettings\n"
            "        translationManager: failingTm\n"
            "        webSession: testWebSession\n"
            "    }\n"
            "}\n");

        QQmlComponent comp(&engine);
        comp.setData(failHostQml, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestSettingsFailHost.qml")));
        QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));
        std::unique_ptr<QObject> winObj(comp.create());
        QVERIFY2(winObj != nullptr, qPrintable(comp.errorString()));
        QCoreApplication::processEvents();

        QObject *dlg = nullptr;
        for (QObject *ch : winObj->findChildren<QObject *>()) {
            if (ch->metaObject()->indexOfProperty("feedbackText") >= 0) {
                dlg = ch;
                break;
            }
        }
        QVERIFY(dlg != nullptr);
        QObject *faBtn = findByObjectName(dlg, QStringLiteral("settingsLangBtn_fa"));
        QVERIFY(faBtn != nullptr);
        QVERIFY(QMetaObject::invokeMethod(faBtn, "clicked"));
        QCoreApplication::processEvents();
        QCOMPARE(appSettings.uiLanguage(), QStringLiteral("en"));
        QCOMPARE(dlg->property("feedbackIsError").toBool(), true);
        QCOMPARE(dlg->property("feedbackText").toString(), QStringLiteral("Failed to switch language."));

        // Same failure check while Persian translator is active
        QVERIFY(translationManager.applyLanguage(QStringLiteral("fa")));
        QVERIFY(QMetaObject::invokeMethod(faBtn, "clicked"));
        QCoreApplication::processEvents();
        QCOMPARE(appSettings.uiLanguage(), QStringLiteral("en"));
        QCOMPARE(dlg->property("feedbackIsError").toBool(), true);
        QCOMPARE(dlg->property("feedbackText").toString(), QStringLiteral("تغییر زبان برنامه انجام نشد."));
    }

    // 5) LibraryPanel & LibraryModel live-switch (en LTR <-> fa RTL): localized chips, dates, digits, and header width
    {
        QTemporaryDir libDir;
        QVERIFY(libDir.isValid());
        const QString rootZip = QDir(libDir.path()).filePath(QStringLiteral("RootLecture.zip"));
        QFile f(rootZip);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(QByteArrayLiteral("PK\x03\x04") + QByteArray(2048, 'B'));
        f.flush();
        QVERIFY(f.setFileTime(QDateTime(QDate(2026, 3, 21), QTime(10, 0), Qt::UTC), QFileDevice::FileModificationTime));
        f.close();

        QVERIFY(translationManager.applyLanguage(QStringLiteral("en")));
        LibraryModel lib;
        lib.setDownloadsDir(libDir.path());
        lib.setUiLanguage(QStringLiteral("en"));
        lib.refresh();
        QCOMPARE(lib.courseNames().at(0), QStringLiteral("All"));
        QCOMPARE(lib.courseNames().at(1), QStringLiteral("General"));
        lib.setSelectedCourse(QStringLiteral("General"));
        QCOMPARE(lib.rowCount(), 1);
        const QString enDate = lib.data(lib.index(0), LibraryModel::ModifiedDateTextRole).toString();
        QVERIFY(enDate.contains(QChar('-')));

        QVERIFY(translationManager.applyLanguage(QStringLiteral("fa")));
        lib.setUiLanguage(QStringLiteral("fa"));
        QCOMPARE(lib.courseNames().at(0), QStringLiteral("همه"));
        QCOMPARE(lib.courseNames().at(1), QStringLiteral("عمومی"));
        QCOMPARE(lib.selectedCourse(), QStringLiteral("عمومی"));
        QCOMPARE(lib.rowCount(), 1);
        const QString faDate = lib.data(lib.index(0), LibraryModel::ModifiedDateTextRole).toString();
        QVERIFY(faDate.contains(QChar('/')) && faDate.contains(QChar(0x2066)));

        // Switch back to English and verify filter + date restore cleanly
        QVERIFY(translationManager.applyLanguage(QStringLiteral("en")));
        lib.setUiLanguage(QStringLiteral("en"));
        QCOMPARE(lib.selectedCourse(), QStringLiteral("General"));
        QCOMPARE(lib.data(lib.index(0), LibraryModel::ModifiedDateTextRole).toString(), enDate);

        // Verify LibraryPanel isRtl binding, localizeDigits(), and translated header width under fa RTL
        engine.rootContext()->setContextProperty(QStringLiteral("testLiveSwitchLibrary"), &lib);
        const QByteArray libHostQml = QByteArrayLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import LibreConnect\n"
            "ApplicationWindow {\n"
            "    width: 300\n"
            "    height: 700\n"
            "    visible: true\n"
            "    LayoutMirroring.enabled: testTranslationManager.isRtl\n"
            "    LayoutMirroring.childrenInherit: true\n"
            "    LibraryPanel {\n"
            "        id: libPanel\n"
            "        width: 260\n"
            "        height: 700\n"
            "        libraryModel: testLiveSwitchLibrary\n"
            "    }\n"
            "}\n");
        QQmlComponent libComp(&engine);
        libComp.setData(libHostQml, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestLibraryLangHost.qml")));
        QVERIFY2(libComp.isReady(), qPrintable(libComp.errorString()));
        std::unique_ptr<QObject> libWin(libComp.create());
        QVERIFY2(libWin != nullptr, qPrintable(libComp.errorString()));
        QCoreApplication::processEvents();
        QTest::qWait(20);

        QObject *panel = nullptr;
        for (QObject *ch : libWin->findChildren<QObject *>()) {
            if (ch->metaObject()->indexOfMethod("localizeDigits(QVariant)") >= 0) {
                panel = ch;
                break;
            }
        }
        QVERIFY(panel != nullptr);
        QCOMPARE(panel->property("isRtl").toBool(), false);
        QVariant enDigits;
        QVERIFY(QMetaObject::invokeMethod(panel, "localizeDigits", Q_RETURN_ARG(QVariant, enDigits), Q_ARG(QVariant, 42)));
        QCOMPARE(enDigits.toString(), QStringLiteral("42"));

        // Switch live to Persian RTL
        QVERIFY(translationManager.applyLanguage(QStringLiteral("fa")));
        lib.setUiLanguage(QStringLiteral("fa"));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(panel->property("isRtl").toBool(), true);
        QVariant faDigits;
        QVERIFY(QMetaObject::invokeMethod(panel, "localizeDigits", Q_RETURN_ARG(QVariant, faDigits), Q_ARG(QVariant, 42)));
        QCOMPARE(faDigits.toString(), QStringLiteral("۴۲"));
        QVERIFY(hasLabelText(panel, QStringLiteral("کتابخانهٔ دروس")));
        for (QQuickItem *ch : panel->findChildren<QQuickItem *>()) {
            if (ch->property("text").toString() == QStringLiteral("کتابخانهٔ دروس")) {
                QVERIFY2(!ch->property("truncated").toBool(),
                         "Persian header 'کتابخانهٔ دروس' truncated in 260px sidebar");
            }
        }
        // Trigger sort button click to verify popupMenuSafely() bounds and menu item alignment in RTL vs LTR
        auto checkSortMenu = [](QObject *hostWin, bool expectRtl) {
            QObject *sortBtn = nullptr;
            for (QObject *child : hostWin->findChildren<QObject *>()) {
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

            QObject *openedMenu = nullptr;
            for (QObject *child : hostWin->findChildren<QObject *>()) {
                if (child->inherits("QQuickMenu") && child->property("opened").toBool()) {
                    openedMenu = child;
                    break;
                }
            }
            QVERIFY(openedMenu != nullptr);
            const double mx = openedMenu->property("x").toDouble();
            const double mw = openedMenu->property("width").toDouble();
            QVERIFY2(mw >= 150.0, qPrintable(QStringLiteral("Sort menu collapsed: w=%1").arg(mw)));
            QVERIFY2(mx >= 8.0 && mx + mw <= 300.0 - 8.0 + 0.5,
                     qPrintable(QStringLiteral("Sort menu out of bounds: x=%1 w=%2").arg(mx).arg(mw)));

            QQuickItem *firstItem = nullptr;
            QVERIFY(QMetaObject::invokeMethod(openedMenu, "itemAt", Q_RETURN_ARG(QQuickItem *, firstItem), Q_ARG(int, 0)));
            QVERIFY(firstItem != nullptr);
            auto *contentItem = firstItem->property("contentItem").value<QQuickItem *>();
            QVERIFY(contentItem != nullptr);
            QCOMPARE(contentItem->property("horizontalAlignment").toInt(),
                     expectRtl ? int(Qt::AlignRight) : int(Qt::AlignLeft));
            QVERIFY(QMetaObject::invokeMethod(openedMenu, "close"));
            QCoreApplication::processEvents();
        };

        checkSortMenu(libWin.get(), true);

        // Switch back to English LTR and verify popupMenuSafely() + menu alignment update live
        QVERIFY(translationManager.applyLanguage(QStringLiteral("en")));
        lib.setUiLanguage(QStringLiteral("en"));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        checkSortMenu(libWin.get(), false);

        libWin.reset();
        engine.rootContext()->setContextProperty(QStringLiteral("testLiveSwitchLibrary"), nullptr);
    }

    // 6) LiveClassToolbar arrow reversal, MissingPdfDialog 3-folder copy, NativeLiveHeaderBar live switch + Flow edge, and PlayerView BiDi strings
    {
        WebSessionManager webSession;
        WhiteboardEngine wbEngine;
        LiveRoomClient liveClient;
        engine.rootContext()->setContextProperty(QStringLiteral("testI18nWebSession"), &webSession);
        engine.rootContext()->setContextProperty(QStringLiteral("testI18nWbEngine"), &wbEngine);
        engine.rootContext()->setContextProperty(QStringLiteral("testI18nLiveClient"), &liveClient);

        const QByteArray multiHostQml = QByteArrayLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import QtQuick.Layouts\n"
            "import LibreConnect\n"
            "ApplicationWindow {\n"
            "    width: 1200\n"
            "    height: 700\n"
            "    visible: true\n"
            "    LayoutMirroring.enabled: testTranslationManager.isRtl\n"
            "    LayoutMirroring.childrenInherit: true\n"
            "    ColumnLayout {\n"
            "        anchors.fill: parent\n"
            "        LiveClassToolbar {\n"
            "            id: toolbar\n"
            "            objectName: \"i18nToolbar\"\n"
            "            webSession: testI18nWebSession\n"
            "            canGoBack: true\n"
            "            canGoForward: true\n"
            "        }\n"
            "        NativeLiveHeaderBar {\n"
            "            id: liveHeader\n"
            "            objectName: \"i18nLiveHeader\"\n"
            "            liveClient: testI18nLiveClient\n"
            "        }\n"
            "    }\n"
            "    MissingPdfDialog {\n"
            "        id: missingPdf\n"
            "        objectName: \"i18nMissingPdf\"\n"
            "        anchors.fill: parent\n"
            "        whiteboardEngine: testI18nWbEngine\n"
            "        webSession: testI18nWebSession\n"
            "    }\n"
            "}\n");

        QVERIFY(translationManager.applyLanguage(QStringLiteral("en")));
        QQmlComponent multiComp(&engine);
        multiComp.setData(multiHostQml, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestMultiI18nHost.qml")));
        QVERIFY2(multiComp.isReady(), qPrintable(multiComp.errorString()));
        std::unique_ptr<QObject> multiWin(multiComp.create());
        QVERIFY2(multiWin != nullptr, qPrintable(multiComp.errorString()));
        QCoreApplication::processEvents();
        QTest::qWait(20);

        auto *toolbarObj = multiWin->findChild<QQuickItem *>(QStringLiteral("i18nToolbar"));
        auto *liveHeaderObj = multiWin->findChild<QQuickItem *>(QStringLiteral("i18nLiveHeader"));
        auto *missingPdfObj = multiWin->findChild<QQuickItem *>(QStringLiteral("i18nMissingPdf"));
        QVERIFY(toolbarObj != nullptr);
        QVERIFY(liveHeaderObj != nullptr);
        QVERIFY(missingPdfObj != nullptr);

        auto findNavArrows = [](QObject *toolbar) -> QStringList {
            QStringList arrows;
            for (QObject *ch : toolbar->findChildren<QObject *>()) {
                if (ch->inherits("QQuickAbstractButton")) {
                    const QString t = ch->property("text").toString();
                    if (t == QStringLiteral("◀") || t == QStringLiteral("▶")) {
                        arrows.append(t);
                    }
                }
            }
            return arrows;
        };

        auto findFlowCenterX = [](QQuickItem *header) -> qreal {
            for (QQuickItem *ch : header->findChildren<QQuickItem *>()) {
                if (ch->inherits("QQuickFlow")) {
                    return ch->mapToItem(header, QPointF(ch->width() * 0.5, 0)).x();
                }
            }
            return -1.0;
        };

        // English (LTR)
        QCOMPARE(findNavArrows(toolbarObj), (QStringList{QStringLiteral("◀"), QStringLiteral("▶")}));
        QVERIFY(hasLabelText(toolbarObj, QStringLiteral("Web View")));
        QVERIFY(hasLabelText(missingPdfObj, QStringLiteral("Search system folders (class folder, Downloads, Documents)")));
        QVERIFY(hasLabelText(liveHeaderObj, QStringLiteral("Ready to record")));
        QVERIFY(hasLabelText(liveHeaderObj, QStringLiteral("Connect to Live Class")));
        const qreal ltrFlowCx = findFlowCenterX(liveHeaderObj);
        QVERIFY2(ltrFlowCx > liveHeaderObj->width() * 0.5,
                 qPrintable(QStringLiteral("Expected LTR Flow on right half, got cx=%1 w=%2").arg(ltrFlowCx).arg(liveHeaderObj->width())));

        // Switch live to Persian (RTL)
        QVERIFY(translationManager.applyLanguage(QStringLiteral("fa")));
        QCoreApplication::processEvents();
        QTest::qWait(20);
        QCOMPARE(findNavArrows(toolbarObj), (QStringList{QStringLiteral("▶"), QStringLiteral("◀")}));
        QVERIFY(hasLabelText(toolbarObj, QStringLiteral("نمای وب")));
        QVERIFY(hasLabelText(missingPdfObj, QStringLiteral("جست‌وجو در پوشه‌های سیستم (پوشهٔ کلاس، \u2066Downloads\u2069 و \u2066Documents\u2069)")));
        QVERIFY(hasLabelText(liveHeaderObj, QStringLiteral("آمادهٔ ضبط")));
        QVERIFY(hasLabelText(liveHeaderObj, QStringLiteral("اتصال به کلاس آنلاین")));
        const qreal rtlFlowCx = findFlowCenterX(liveHeaderObj);
        QVERIFY2(rtlFlowCx >= 0.0 && rtlFlowCx < liveHeaderObj->width() * 0.5,
                 qPrintable(QStringLiteral("Expected RTL Flow on left half, got cx=%1 w=%2").arg(rtlFlowCx).arg(liveHeaderObj->width())));

        // Verify BiDi bracket isolates, arrow reversal, and absence of em-dashes in key Persian strings
        QCOMPARE(QCoreApplication::translate("PlayerView", "Decrease speed ([)"),
                 QStringLiteral("کاهش سرعت (\u2066[\u2069)"));
        QCOMPARE(QCoreApplication::translate("PlayerView", "Increase speed (])"),
                 QStringLiteral("افزایش سرعت (\u2066]\u2069)"));
        const QString cycleTip = QCoreApplication::translate(
            "PlayerView", "Cycle voice enhancement (V): Off → Clear → Studio — current: %1")
                                     .arg(QStringLiteral("شفاف"));
        QVERIFY(cycleTip.contains(QChar(0x2190)) && !cycleTip.contains(QChar(0x2014)));
        QVERIFY(!QCoreApplication::translate("PlayerView", "Volume: %1% — click to mute, scroll to adjust").contains(QChar(0x2014)));
        QCOMPARE(QCoreApplication::translate("FormatUtils", "Name must not contain path separators (/ or \\)."),
                 QStringLiteral("نام نباید شامل جداکنندهٔ مسیر (\u2066/\u2069 یا \u2066\\\u2069) باشد."));

        // FileDialog nameFilters must never contain Unicode BiDi control characters (breaks xdg-desktop-portal glob parsing)
        const QStringList faFileFilters = {
            QCoreApplication::translate("Main", "ZIP files (*.zip *.ZIP)"),
            QCoreApplication::translate("Main", "Slides (*.pdf *.PDF *.pptx *.PPTX *.ppt *.PPT)"),
            QCoreApplication::translate("Main", "PDF files (*.pdf *.PDF)"),
            QCoreApplication::translate("Main", "PowerPoint files (*.pptx *.PPTX *.ppt *.PPT)"),
            QCoreApplication::translate("Main", "All files (*)"),
            QCoreApplication::translate("ExportDialog", "M4A audio (*.m4a)"),
            QCoreApplication::translate("ExportDialog", "MP4 video (*.mp4)"),
            QCoreApplication::translate("ExportDialog", "PDF document (*.pdf)"),
            QCoreApplication::translate("ExportDialog", "All files (*)")
        };
        for (const QString &flt : faFileFilters) {
            QVERIFY2(flt.endsWith(QLatin1Char(')')), qPrintable(flt));
            for (const QChar ch : flt) {
                const ushort u = ch.unicode();
                const bool isBidiControl = (u == 0x200EU || u == 0x200FU
                                            || (u >= 0x202AU && u <= 0x202EU)
                                            || (u >= 0x2066U && u <= 0x2069U));
                QVERIFY2(!isBidiControl, qPrintable(QStringLiteral("BiDi control char in FileDialog filter: %1").arg(flt)));
            }
        }

        QVERIFY(translationManager.applyLanguage(QStringLiteral("en")));
        multiWin.reset();
        engine.rootContext()->setContextProperty(QStringLiteral("testI18nWebSession"), nullptr);
        engine.rootContext()->setContextProperty(QStringLiteral("testI18nWbEngine"), nullptr);
        engine.rootContext()->setContextProperty(QStringLiteral("testI18nLiveClient"), nullptr);
    }

    QMutexLocker locker(&capturedLog().mutex);
    QVERIFY2(capturedLog().runtimeErrors.isEmpty(),
             qPrintable(capturedLog().runtimeErrors.join(QLatin1Char('\n'))));
}

void QmlSmokeTests::testSbuRecordingToolbarAndScannerJs()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());
    WebSessionManager webSession;
    webSession.setDownloadsDir(dlDir.path());

    // 1) LiveClassToolbar enables Download Session ZIP on ?session= recording URL without showing ?session= in urlInput
    QQmlEngine qmlEngine;
    QQmlComponent tbComp(&qmlEngine, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/LiveClassToolbar.qml")));
    QVERIFY2(tbComp.isReady(), qPrintable(tbComp.errorString()));
    std::unique_ptr<QObject> tb(tbComp.createWithInitialProperties({
        {QStringLiteral("width"), 1024},
        {QStringLiteral("webSession"), QVariant::fromValue(&webSession)},
        {QStringLiteral("currentRecordingUrl"), QStringLiteral("https://vc1.sbu.ac.ir/rec1001/?session=breezsecret")}
    }));
    QVERIFY2(tb != nullptr, qPrintable(tbComp.errorString()));
    QCoreApplication::processEvents();
    QVERIFY(QMetaObject::invokeMethod(tb.get(), "setUrlTextIfUnfocused",
                                      Q_ARG(QVariant, QStringLiteral("https://vc1.sbu.ac.ir/rec1001/"))));
    QVERIFY(!tb->property("urlInputText").toString().contains(QStringLiteral("session=")));
    QObject *dlBtn = nullptr;
    for (QObject *child : tb->findChildren<QObject *>()) {
        if (child->inherits("QQuickAbstractButton")
            && child->property("text").toString() == QStringLiteral("Download Session ZIP")) {
            dlBtn = child;
            break;
        }
    }
    QVERIFY(dlBtn != nullptr);
    QVERIFY(dlBtn->property("visible").toBool());
    QVERIFY(dlBtn->property("enabled").toBool());

    // 2) Execute the real scanPageForRecordings & extractHtmlViewRedirectUrl JS extracted from LiveClassView.qml
    QFile qmlFile(QStringLiteral(":/qt/qml/LibreConnect/qml/LiveClassView.qml"));
    QVERIFY(qmlFile.open(QIODevice::ReadOnly));
    const QString qmlSource = QString::fromUtf8(qmlFile.readAll());

    const int fnStart = qmlSource.indexOf(QStringLiteral("function extractHtmlViewRedirectUrl(rawUrl)"));
    const int fnEnd = qmlSource.indexOf(QStringLiteral("function navigateTo(rawUrl)"), fnStart);
    QVERIFY(fnStart >= 0 && fnEnd > fnStart);
    const QString redirectFnJs = qmlSource.mid(fnStart, fnEnd - fnStart);

    const int scanStart = qmlSource.indexOf(QStringLiteral("const js = `"));
    const int tickOpen = qmlSource.indexOf(QLatin1Char('`'), scanStart);
    const int tickClose = qmlSource.indexOf(QLatin1Char('`'), tickOpen + 1);
    QVERIFY(scanStart >= 0 && tickOpen > scanStart && tickClose > tickOpen);
    QString scanJs = qmlSource.mid(tickOpen + 1, tickClose - tickOpen - 1);
    scanJs.replace(QStringLiteral("${sessionFallbackPrefix}"), QStringLiteral("\"Session \""));
    // Unescape JS template-literal escaping (\\ -> \) as Qt's QML JS engine does at runtime
    scanJs.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));

    QJSEngine js;
    const QJSValue redirRes = js.evaluate(QStringLiteral("(function() { %1; return {\n"
        "  after: extractHtmlViewRedirectUrl('https://vc1.sbu.ac.ir/system/get-player?urlPath=%2Fclass-123%2F&session=breez123'),\n"
        "  before: extractHtmlViewRedirectUrl('https://vc1.sbu.ac.ir/system/get-player?BREEZESESSION=bs999&urlPath=%2Frec456%2F'),\n"
        "  dedup: extractHtmlViewRedirectUrl('https://vc1.sbu.ac.ir/system/get-player?session=outer&urlPath=%2Fp123456%2F%3Fsession%3Dinner')\n"
        "}; })()").arg(redirectFnJs));
    QVERIFY2(!redirRes.isError(), qPrintable(redirRes.toString()));
    QCOMPARE(redirRes.property(QStringLiteral("after")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/class-123/?html-view=true&session=breez123"));
    QCOMPARE(redirRes.property(QStringLiteral("before")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec456/?html-view=true&BREEZESESSION=bs999"));
    QCOMPARE(redirRes.property(QStringLiteral("dedup")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/p123456/?session=inner&html-view=true"));

    const QString mockDom = QStringLiteral(
        "var mkCell = function(t) { return { textContent: t }; };\n"
        "var mkAnchor = function(href, text, rowCells, onclick) {\n"
        "  var tr = rowCells ? { querySelectorAll: function() { return rowCells; } } : null;\n"
        "  return {\n"
        "    href: href,\n"
        "    textContent: text,\n"
        "    getAttribute: function(k) { return k === 'onclick' ? (onclick || '') : (k === 'href' ? href : ''); },\n"
        "    closest: function(sel) { return sel === 'tr' ? tr : null; }\n"
        "  };\n"
        "};\n"
        "var els = [\n"
        "  mkAnchor('https://lms2.sbu.ac.ir/mod/onlineclass/view.php?id=12&action=recording.list', 'Moodle', null, ''),\n"
        "  mkAnchor('https://vc1.sbu.ac.ir/class-123/?html-view=true&session=breezlive', 'Live', null, ''),\n"
        "  mkAnchor('https://vc1.sbu.ac.ir/badtok1/?BREEZESESSION=bad;tok', 'BadSemi', null, ''),\n"
        "  mkAnchor('https://vc1.sbu.ac.ir/badtok2/?session=breez%3Bbad', 'BadEncodedSemi', null, ''),\n"
        "  mkAnchor('https://vc1.sbu.ac.ir/class-456/?html-view=true&pbmode=offline&session=breezpb&extra=1#top', 'مشاهده',\n"
        "           [mkCell('۱'), mkCell('۱۴۰۵/۰۲/۱۰'), mkCell('۱۴:۳۰ - ۱۶:۰۰'), mkCell('جلسه سوم - سیستم‌های خطی'), mkCell('مشاهده')], ''),\n"
        "  mkAnchor('https://vc1.sbu.ac.ir/ab12cd34/?BREEZESESSION=bs_7788&foo=bar#sec', 'لينك',\n"
        "           [mkCell('2'), mkCell('2026-04-12'), mkCell('09:15'), mkCell('Lecture 4'), mkCell('View')], ''),\n"
        "  mkAnchor('https://example.com/item/?session=plain_tok_1234', 'BadHost', null, ''),\n"
        "  mkAnchor('https://vc1.sbu.ac.ir/playback/?session=breez99', 'Marker', null, '')\n"
        "];\n"
        "var window = { location: { origin: 'https://lms2.sbu.ac.ir', href: 'https://lms2.sbu.ac.ir/mod/onlineclass/view.php?id=12' } };\n"
        "var document = {\n"
        "  title: 'SBU Signals Course',\n"
        "  getElementById: function() { return null; },\n"
        "  querySelectorAll: function(sel) { return sel === 'a[href], [onclick]' ? els : []; }\n"
        "};\n");
    const QJSValue scanRes = js.evaluate(mockDom + QStringLiteral("var __r = ") + scanJs + QStringLiteral("; __r;"));
    QVERIFY2(!scanRes.isError(), qPrintable(scanRes.toString()));
    const QVariantMap resMap = scanRes.toVariant().toMap();
    const QVariantList sessions = resMap.value(QStringLiteral("sessions")).toList();
    QCOMPARE(sessions.size(), 2);

    const QVariantMap s0 = sessions.at(0).toMap();
    QCOMPARE(s0.value(QStringLiteral("url")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/class-456/?pbmode=offline&session=breezpb"));
    QCOMPARE(s0.value(QStringLiteral("title")).toString(), QStringLiteral("جلسه سوم - سیستم‌های خطی"));
    QCOMPARE(s0.value(QStringLiteral("date")).toString(), QStringLiteral("۱۴۰۵/۰۲/۱۰"));
    QCOMPARE(s0.value(QStringLiteral("time")).toString(), QStringLiteral("۱۴:۳۰"));

    const QVariantMap s1 = sessions.at(1).toMap();
    QCOMPARE(s1.value(QStringLiteral("url")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/ab12cd34/?BREEZESESSION=bs_7788"));
    QCOMPARE(s1.value(QStringLiteral("title")).toString(), QStringLiteral("Lecture 4"));
    QCOMPARE(s1.value(QStringLiteral("date")).toString(), QStringLiteral("2026-04-12"));
    QCOMPARE(s1.value(QStringLiteral("time")).toString(), QStringLiteral("09:15"));

    // 3) Execute real transientSessionUrl helpers extracted from LiveClassView.qml
    const int transStart = qmlSource.indexOf(QStringLiteral("function isValidSessionTokenValue(rawTok)"));
    const int transEnd = qmlSource.indexOf(QStringLiteral("function openExternalRoomUrl("), transStart);
    QVERIFY(transStart >= 0 && transEnd > transStart);
    const QString transJs = qmlSource.mid(transStart, transEnd - transStart);
    const QJSValue transRes = js.evaluate(QStringLiteral(
        "(function() {\n"
        "  var root = {\n"
        "    transientSessionUrl: '',\n"
        "    isAdobeConnectRecordingUrl: function(u) {\n"
        "      return /\\/rec\\d+\\/?\\?(?!.*html-view=).*session=/i.test(u)\n"
        "          || /\\/rec\\d+\\/?\\?.*pbmode=.*session=/i.test(u);\n"
        "    }\n"
        "  };\n"
        "  %1\n"
        "  root.isValidSessionTokenValue = isValidSessionTokenValue;\n"
        "  root.extractNormalizedOriginAndPath = extractNormalizedOriginAndPath;\n"
        "  root.rememberTransientSessionUrl = rememberTransientSessionUrl;\n"
        "  root.effectiveRecordingCandidateUrl = effectiveRecordingCandidateUrl;\n"
        "  root.rememberTransientSessionUrl('https://vc1.sbu.ac.ir/rec12345/?session=breez_ok_99#frag', 'https://vc1.sbu.ac.ir/rec12345/');\n"
        "  var saved = root.transientSessionUrl;\n"
        "  var effSame = root.effectiveRecordingCandidateUrl('https://vc1.sbu.ac.ir/rec12345');\n"
        "  var effPort = root.effectiveRecordingCandidateUrl('HTTPS://VC1.SBU.AC.IR:443/rec12345/');\n"
        "  var effOtherPath = root.effectiveRecordingCandidateUrl('https://vc1.sbu.ac.ir/other/');\n"
        "  var effOtherHost = root.effectiveRecordingCandidateUrl('https://vc2.sbu.ac.ir/rec12345/');\n"
        "  root.rememberTransientSessionUrl('connectpro://vc1.sbu.ac.ir/rec12345/?pbmode=offline&session=bad%3Btok', 'https://vc1.sbu.ac.ir/rec12345/?pbmode=offline&html-view=true');\n"
        "  var badDeep = root.transientSessionUrl;\n"
        "  root.rememberTransientSessionUrl('connectpro://vc1.sbu.ac.ir/rec12345/?pbmode=offline&session=breez_dl_77', 'https://vc1.sbu.ac.ir/rec12345/?pbmode=offline&html-view=true');\n"
        "  var goodDeep = root.transientSessionUrl;\n"
        "  root.rememberTransientSessionUrl('https://vc1.sbu.ac.ir/rec12345/?html-view=true&session=breez_live', 'https://vc1.sbu.ac.ir/rec12345/?html-view=true');\n"
        "  var liveSuppressed = root.transientSessionUrl;\n"
        "  return { saved: saved, effSame: effSame, effPort: effPort, effOtherPath: effOtherPath, effOtherHost: effOtherHost, badDeep: badDeep, goodDeep: goodDeep, liveSuppressed: liveSuppressed };\n"
        "})()").arg(transJs));
    QVERIFY2(!transRes.isError(), qPrintable(transRes.toString()));
    QCOMPARE(transRes.property(QStringLiteral("saved")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec12345/?session=breez_ok_99"));
    QCOMPARE(transRes.property(QStringLiteral("effSame")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec12345/?session=breez_ok_99"));
    QCOMPARE(transRes.property(QStringLiteral("effPort")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec12345/?session=breez_ok_99"));
    QCOMPARE(transRes.property(QStringLiteral("effOtherPath")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/other/"));
    QCOMPARE(transRes.property(QStringLiteral("effOtherHost")).toString(),
             QStringLiteral("https://vc2.sbu.ac.ir/rec12345/"));
    QVERIFY(transRes.property(QStringLiteral("badDeep")).toString().isEmpty());
    QCOMPARE(transRes.property(QStringLiteral("goodDeep")).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec12345/?pbmode=offline&html-view=true&session=breez_dl_77"));
    QVERIFY(transRes.property(QStringLiteral("liveSuppressed")).toString().isEmpty());
}


void QmlSmokeTests::testAccessibilityControlsAndKeyboardNavigation()
{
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
    TinyAsrManager tinyAsrManager;
    TranscriptEngine transcriptEngine;
    TimelineEngine timelineEngine;
    WebSessionManager webSession;
    VideoExporter exporter;

    QQmlEngine engine;
    engine.rootContext()->setContextProperty(QStringLiteral("testTimeline"), &timelineEngine);
    engine.rootContext()->setContextProperty(QStringLiteral("testTranscript"), &transcriptEngine);
    engine.rootContext()->setContextProperty(QStringLiteral("testTinyAsr"), &tinyAsrManager);
    engine.rootContext()->setContextProperty(QStringLiteral("testAppSettings"), &appSettings);
    engine.rootContext()->setContextProperty(QStringLiteral("testDeepFilter"), &deepFilterManager);
    engine.rootContext()->setContextProperty(QStringLiteral("testWebSession"), &webSession);
    engine.rootContext()->setContextProperty(QStringLiteral("testExporter"), &exporter);

    const QByteArray qmlSrc = QByteArrayLiteral(
        "import QtQuick\n"
        "import QtQuick.Controls.Basic\n"
        "import LibreConnect\n"
        "ApplicationWindow {\n"
        "    id: win\n"
        "    width: 960\n"
        "    height: 700\n"
        "    visible: true\n"
        "    property int buttonClicks: 0\n"
        "    property double lastSeek: -1\n"
        "    property bool toggleVal: false\n"
        "    property alias announcer: a11y\n"
        "    property alias testBtn: btn\n"
        "    property alias testToggle: toggleRow\n"
        "    property alias testTimelineSlider: tSlider\n"
        "    property alias testVolumeSlider: vSlider\n"
        "    property alias testInput: inputField\n"
        "    property alias testSidebar: sidebar\n"
        "    property alias testExportDlg: exportDlg\n"
        "    AccessibilityAnnouncer { id: a11y }\n"
        "    Column {\n"
        "        spacing: 8\n"
        "        AppButton {\n"
        "            id: btn\n"
        "            text: 'Play Class'\n"
        "            onClicked: win.buttonClicks += 1\n"
        "        }\n"
        "        SettingsToggleRow {\n"
        "            id: toggleRow\n"
        "            width: 400\n"
        "            title: 'Auto Record'\n"
        "            subtitle: 'Record live classes automatically'\n"
        "            checked: win.toggleVal\n"
        "            onToggled: (v) => win.toggleVal = v\n"
        "        }\n"
        "        TimelineSlider {\n"
        "            id: tSlider\n"
        "            width: 400\n"
        "            from: 0\n"
        "            to: 120\n"
        "            value: 30\n"
        "            onScrubFinished: (sec) => { win.lastSeek = sec }\n"
        "        }\n"
        "        VolumeSlider {\n"
        "            id: vSlider\n"
        "            width: 120\n"
        "            value: 50\n"
        "        }\n"
        "        TextInput {\n"
        "            id: inputField\n"
        "            width: 200\n"
        "            height: 28\n"
        "            text: 'search'\n"
        "            activeFocusOnTab: true\n"
        "            Accessible.role: Accessible.EditableText\n"
        "            Accessible.name: 'Search field'\n"
        "        }\n"
        "        RightSidebarPanel {\n"
        "            id: sidebar\n"
        "            width: 300\n"
        "            height: 260\n"
        "            chatModel: testTimeline.chatModel\n"
        "            transcriptEngine: testTranscript\n"
        "            tinyAsrManager: testTinyAsr\n"
        "            timelineEngine: testTimeline\n"
        "            appSettings: testAppSettings\n"
        "        }\n"
        "    }\n"
        "    ExportDialog {\n"
        "        id: exportDlg\n"
        "        visible: false\n"
        "        anchors.fill: parent\n"
        "        exporter: testExporter\n"
        "        timelineEngine: testTimeline\n"
        "        appSettings: testAppSettings\n"
        "        deepFilterManager: testDeepFilter\n"
        "        transcriptEngine: testTranscript\n"
        "        webSession: testWebSession\n"
        "    }\n"
        "}\n");

    QQmlComponent comp(&engine);
    comp.setData(qmlSrc, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestA11yHost.qml")));
    QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));

    std::unique_ptr<QObject> winObj(comp.create());
    QVERIFY2(winObj != nullptr, qPrintable(comp.errorString()));
    auto *window = qobject_cast<QQuickWindow *>(winObj.get());
    QVERIFY(window != nullptr);
    QCoreApplication::processEvents();
    QTest::qWait(30);

    auto *a11y = winObj->property("announcer").value<AccessibilityAnnouncer *>();
    auto *btn = winObj->property("testBtn").value<QQuickItem *>();
    auto *toggleRow = winObj->property("testToggle").value<QQuickItem *>();
    auto *tSlider = winObj->property("testTimelineSlider").value<QQuickItem *>();
    auto *vSlider = winObj->property("testVolumeSlider").value<QQuickItem *>();
    auto *inputField = winObj->property("testInput").value<QQuickItem *>();
    auto *sidebar = winObj->property("testSidebar").value<QQuickItem *>();
    auto *exportDlg = winObj->property("testExportDlg").value<QQuickItem *>();

    QVERIFY(a11y && btn && toggleRow && tSlider && vSlider && inputField && sidebar && exportDlg);

    // 1) AppButton keyboard accessibility + focus introspection
    QVERIFY(btn->activeFocusOnTab());
    QVERIFY(btn->property("consumesSpaceKey").toBool());
    QVERIFY(a11y->itemConsumesSpaceKey(btn));
    QVERIFY(!a11y->itemConsumesTextInput(btn));
    btn->forceActiveFocus();
    QCoreApplication::processEvents();
    QTest::keyClick(window, Qt::Key_Return);
    QCoreApplication::processEvents();
    QCOMPARE(winObj->property("buttonClicks").toInt(), 1);

    // 2) SettingsToggleRow keyboard toggle with Space and Return
    QQuickItem *toggleSwitch = nullptr;
    for (QQuickItem *child : toggleRow->findChildren<QQuickItem *>()) {
        if (child->activeFocusOnTab() && child->property("consumesSpaceKey").toBool()) {
            toggleSwitch = child;
            break;
        }
    }
    QVERIFY(toggleSwitch != nullptr);
    QVERIFY(a11y->itemConsumesSpaceKey(toggleSwitch));
    toggleSwitch->forceActiveFocus();
    QCoreApplication::processEvents();
    QTest::keyClick(window, Qt::Key_Space);
    QCoreApplication::processEvents();
    QCOMPARE(winObj->property("toggleVal").toBool(), true);
    QTest::keyClick(window, Qt::Key_Return);
    QCoreApplication::processEvents();
    QCOMPARE(winObj->property("toggleVal").toBool(), false);

    // 3) TimelineSlider keyboard seeking (Right, Left, Shift+Right, Home, End)
    QVERIFY(tSlider->activeFocusOnTab());
    QVERIFY(tSlider->property("consumesArrowKeys").toBool());
    QVERIFY(a11y->itemConsumesArrowKeys(tSlider));
    tSlider->forceActiveFocus();
    QCoreApplication::processEvents();
    QTest::keyClick(window, Qt::Key_Right);
    QCoreApplication::processEvents();
    QCOMPARE(winObj->property("lastSeek").toDouble(), 35.0);
    QTest::keyClick(window, Qt::Key_Left);
    QCoreApplication::processEvents();
    QCOMPARE(winObj->property("lastSeek").toDouble(), 30.0);
    QTest::keyClick(window, Qt::Key_Right, Qt::ShiftModifier);
    QCoreApplication::processEvents();
    QCOMPARE(winObj->property("lastSeek").toDouble(), 60.0);
    QTest::keyClick(window, Qt::Key_End);
    QCoreApplication::processEvents();
    QCOMPARE(winObj->property("lastSeek").toDouble(), 120.0);
    QTest::keyClick(window, Qt::Key_Home);
    QCoreApplication::processEvents();
    QCOMPARE(winObj->property("lastSeek").toDouble(), 0.0);

    // 4) VolumeSlider keyboard adjustment
    QVERIFY(vSlider->activeFocusOnTab());
    QVERIFY(vSlider->property("consumesArrowKeys").toBool());
    QVERIFY(a11y->itemConsumesArrowKeys(vSlider));
    vSlider->forceActiveFocus();
    QCoreApplication::processEvents();
    QTest::keyClick(window, Qt::Key_Right);
    QCoreApplication::processEvents();
    QCOMPARE(vSlider->property("value").toDouble(), 55.0);
    QTest::keyClick(window, Qt::Key_Left);
    QCoreApplication::processEvents();
    QCOMPARE(vSlider->property("value").toDouble(), 50.0);

    // 5) TextInput focus guard detection
    QVERIFY(a11y->itemConsumesTextInput(inputField));
    QVERIFY(a11y->itemConsumesSpaceKey(inputField));
    QVERIFY(a11y->itemConsumesArrowKeys(inputField));

    // 6) RightSidebarPanel focusPrimaryControl() moves activeFocus inside sidebar
    QVERIFY(QMetaObject::invokeMethod(sidebar, "focusPrimaryControl"));
    QCoreApplication::processEvents();
    QQuickItem *focusedInSidebar = window->activeFocusItem();
    QVERIFY(focusedInSidebar != nullptr);
    bool isChildOfSidebar = false;
    for (QQuickItem *p = focusedInSidebar; p != nullptr; p = p->parentItem()) {
        if (p == sidebar) {
            isChildOfSidebar = true;
            break;
        }
    }
    QVERIFY2(isChildOfSidebar, "RightSidebarPanel.focusPrimaryControl() did not focus a child inside sidebar");

    // 7) ExportDialog opens and focuses a control inside dialog
    exportDlg->setProperty("visible", true);
    QCoreApplication::processEvents();
    QTest::qWait(20);
    QQuickItem *focusedInDlg = window->activeFocusItem();
    QVERIFY(focusedInDlg != nullptr);
    bool isChildOfDlg = false;
    for (QQuickItem *p = focusedInDlg; p != nullptr; p = p->parentItem()) {
        if (p == exportDlg) {
            isChildOfDlg = true;
            break;
        }
    }
    QVERIFY2(isChildOfDlg, qPrintable(QStringLiteral("ExportDialog did not move focus inside dialog on open; focused=%1 text=%2").arg(QString::fromLatin1(focusedInDlg->metaObject()->className()), focusedInDlg->property("text").toString())));

    // 8) Switch ExportDialog to PDF preset and verify PDF options render cleanly without runtime errors
    QVERIFY(QMetaObject::invokeMethod(exportDlg, "selectPreset", Q_ARG(QVariant, QStringLiteral("pdf"))));
    QCoreApplication::processEvents();
    QCOMPARE(exportDlg->property("selectedPreset").toString(), QStringLiteral("pdf"));
    QVERIFY(exportDlg->property("isPdfPreset").toBool());
    exportDlg->setProperty("optPdfSensitivity", QStringLiteral("conservative"));
    exportDlg->setProperty("optPdfDeduplicate", false);
    QCoreApplication::processEvents();
    QCOMPARE(exportDlg->property("optPdfSensitivity").toString(), QStringLiteral("conservative"));
    QCOMPARE(exportDlg->property("optPdfDeduplicate").toBool(), false);

    // 9) SlideCropDialog instantiates, clamps crop coordinates, and closes cleanly
    {
        DeckPdfExporter cropDeckPdfExporter;
        TimelineEngine cropTimeline;
        QQmlComponent cropComp(&engine, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/SlideCropDialog.qml")));
        QVERIFY2(cropComp.isReady(), qPrintable(cropComp.errorString()));
        std::unique_ptr<QObject> cropObj(cropComp.createWithInitialProperties({
            {QStringLiteral("width"), 960},
            {QStringLiteral("height"), 700},
            {QStringLiteral("deckPdfExporter"), QVariant::fromValue(&cropDeckPdfExporter)},
            {QStringLiteral("timelineEngine"), QVariant::fromValue(&cropTimeline)}
        }));
        QVERIFY2(cropObj != nullptr, qPrintable(cropComp.errorString()));
        QVERIFY(QMetaObject::invokeMethod(cropObj.get(), "setNormalizedCrop",
                                          Q_ARG(QVariant, 0.15), Q_ARG(QVariant, 0.12),
                                          Q_ARG(QVariant, 0.70), Q_ARG(QVariant, 0.80)));
        QCoreApplication::processEvents();
        QVERIFY(cropObj->property("hasCrop").toBool());
        QVERIFY(qAbs(cropObj->property("cropW").toDouble() - 0.70) < 0.001);
        QVERIFY(QMetaObject::invokeMethod(cropObj.get(), "setNormalizedCrop",
                                          Q_ARG(QVariant, 0.0), Q_ARG(QVariant, 0.0),
                                          Q_ARG(QVariant, 1.0), Q_ARG(QVariant, 1.0)));
        QVERIFY(!cropObj->property("hasCrop").toBool());
    }

    QMutexLocker locker(&capturedLog().mutex);
    QVERIFY2(capturedLog().runtimeErrors.isEmpty(),
             qPrintable(capturedLog().runtimeErrors.join(QLatin1Char('\n'))));
}

QTEST_MAIN(QmlSmokeTests)
#include "QmlSmokeTests.moc"
