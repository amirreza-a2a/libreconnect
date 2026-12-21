#include <QtTest/QtTest>

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QMutex>
#include <QMutexLocker>
#include <QPointF>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QtQml/QQmlExtensionPlugin>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QStringList>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>

#include "AppSettings.h"
#include "ChatModel.h"
#include "DeepFilterManager.h"
#include "LibraryModel.h"
#include "LiveRoomClient.h"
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
    void testPhase2BInteractiveContracts();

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
        {QStringLiteral("deepFilterManager"), QVariant::fromValue(&deepFilterManager)}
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
                && child->property("text").toString().startsWith(QStringLiteral("گفتگو"))) {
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
                && it->property("text").toString() == QStringLiteral("انصراف")) {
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
                && it->property("text").toString() == QStringLiteral("انصراف")) {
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
        QQuickItem *resetBtn = findBtnByText(qobject_cast<QQuickItem *>(dlg.get()), QStringLiteral("بازگردانی به پیش‌فرض"));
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

QTEST_MAIN(QmlSmokeTests)
#include "QmlSmokeTests.moc"
