#include <QtTest/QtTest>

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkCookie>
#include <QNetworkCookieJar>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QtQml/QQmlExtensionPlugin>
#include <QQuickItem>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

#include "DownloadPayloadUtils.h"
#include "HostCookieStore.h"
#include "LibraryModel.h"
#include "RecordingQueueModel.h"
#include "ServerProfileStore.h"
#include "TestHelpers.h"
#include "WebSessionManager.h"

Q_IMPORT_QML_PLUGIN(LibreConnectPlugin)

class WebTests : public QObject
{
    Q_OBJECT

public:
    static void initMain() { LibreConnectTest::initMainCommon(); }

private slots:
    void initTestCase();
    void cleanupTestCase();

    void testBatchDownloadPlayButtonAndQueuePaths();
    void testPortalUrlsDoNotOverwriteAdobeServerUrl();
    void testRecordingZipCookies404FallbackAndErrorClassification();
    void testRecordingQueueModelLifecycleAndSsoRetry();
    void testServerProfileStoreMultiUniversityAndSso();
    void testHostCookieStorePrecedenceAndJarSync();
    void testDownloadPayloadUtilsZipStreamAndForm();
    void testSbuSessionCookieInjectionAndBatchDownloads();

private:
    LibreConnectTest::IsolatedTestEnv m_env;
};

void WebTests::initTestCase()
{
    m_env.init(QStringLiteral("LibreConnectWebTests"));
}

void WebTests::cleanupTestCase()
{
    m_env.cleanup();
}

void WebTests::testBatchDownloadPlayButtonAndQueuePaths()
{
    QTemporaryDir dlBase;
    QVERIFY(dlBase.isValid());

    RecordingQueueModel queue;
    queue.setBaseDownloadsDir(dlBase.path());

    QSignalSpy detectedSpy(&queue, &RecordingQueueModel::detectedRecordingUrl);
    QVariantMap payload;
    payload.insert(QStringLiteral("courseName"), QStringLiteral("Signal & Systems"));
    payload.insert(QStringLiteral("portalOrigin"), QStringLiteral("https://sess.shirazu.ac.ir"));
    payload.insert(QStringLiteral("sessions"), QVariantList{
        QVariantMap{
            {QStringLiteral("rowNumber"), QStringLiteral("1")},
            {QStringLiteral("date"), QStringLiteral("1405-09-20")},
            {QStringLiteral("time"), QStringLiteral("10:00")},
            {QStringLiteral("title"), QStringLiteral("Session 1")},
            {QStringLiteral("url"), QStringLiteral("https://vc2.shirazu.ac.ir/p6h4d0r5t9z/")}
        }
    });
    queue.loadDetectedSessions(payload);
    QCOMPARE(queue.rowCount(), 1);
    QCOMPARE(detectedSpy.count(), 1);
    QCOMPARE(detectedSpy.at(0).at(0).toString(), QStringLiteral("https://vc2.shirazu.ac.ir/p6h4d0r5t9z/"));

    const QString targetPath = queue.data(queue.index(0), RecordingQueueModel::FilePathRole).toString();
    QVERIFY(!targetPath.isEmpty());
    QCOMPARE(targetPath, QDir::cleanPath(targetPath));

    // Create a valid >1024-byte ZIP artifact on disk so the row transitions to "exists" and shows "Play"
    QDir().mkpath(QFileInfo(targetPath).absolutePath());
    {
        QFile zipFile(targetPath);
        QVERIFY(zipFile.open(QIODevice::WriteOnly));
        const QByteArray dummyZip = QByteArrayLiteral("PK\x03\x04") + QByteArray(4096, 'Z');
        QCOMPARE(zipFile.write(dummyZip), dummyZip.size());
    }
    queue.loadDetectedSessions(payload);
    QCOMPARE(queue.data(queue.index(0), RecordingQueueModel::ExistsOnDiskRole).toBool(), true);
    QCOMPARE(queue.data(queue.index(0), RecordingQueueModel::StatusRole).toString(), QStringLiteral("exists"));

    LibraryModel library;
    library.setDownloadsDir(dlBase.path());
    library.refresh();
    QCOMPARE(library.totalCount(), 1);
    QCOMPARE(library.data(library.index(0), LibraryModel::FilePathRole).toString(), targetPath);

    // Load BatchDownloadDialog inside a Loader matching Main.qml and trigger the real "Play" button click
    QQmlEngine qmlEngine;
    qmlEngine.rootContext()->setContextProperty(QStringLiteral("testQueueModel"), &queue);

    const QByteArray qmlSrc = QByteArrayLiteral(
        "import QtQuick\n"
        "import LibreConnect\n"
        "Item {\n"
        "    id: host\n"
        "    width: 900\n"
        "    height: 760\n"
        "    property bool showBatchDownload: true\n"
        "    property int currentTab: 1\n"
        "    property bool libraryRefreshed: false\n"
        "    property string openedZipPath: \"\"\n"
        "    Loader {\n"
        "        id: batchDownloadLoader\n"
        "        anchors.fill: parent\n"
        "        active: host.showBatchDownload\n"
        "        sourceComponent: Component {\n"
        "            BatchDownloadDialog {\n"
        "                queueModel: testQueueModel\n"
        "                onPlayDownloadedZipRequested: (filePath) => {\n"
        "                    host.showBatchDownload = false\n"
        "                    host.libraryRefreshed = true\n"
        "                    host.currentTab = 0\n"
        "                    host.openedZipPath = filePath\n"
        "                }\n"
        "                onClosed: host.showBatchDownload = false\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "}\n"
    );

    QQmlComponent comp(&qmlEngine);
    comp.setData(qmlSrc, QUrl(QStringLiteral("qrc:/qt/qml/LibreConnect/qml/TestBatchHarness.qml")));
    QVERIFY2(comp.isReady(), qPrintable(comp.errorString()));

    std::unique_ptr<QObject> rootObj(comp.create());
    QVERIFY(rootObj != nullptr);
    QCoreApplication::processEvents();

    QQuickItem *listView = nullptr;
    const QList<QQuickItem *> allItems = rootObj->findChildren<QQuickItem *>();
    for (QQuickItem *item : allItems) {
        if (QString::fromLatin1(item->metaObject()->className()).contains(QLatin1String("QQuickListView"))) {
            listView = item;
            break;
        }
    }
    QVERIFY(listView != nullptr);
    listView->setSize(QSizeF(720.0, 400.0));
    QVERIFY(QMetaObject::invokeMethod(listView, "forceLayout"));
    QCoreApplication::processEvents();

    // Walk QQuickItem visual hierarchy (ListView delegates have visual parentItem, not QObject parent)
    QQuickItem *playBtn = nullptr;
    QList<QQuickItem *> stack{qobject_cast<QQuickItem *>(rootObj.get())};
    while (!stack.isEmpty() && !playBtn) {
        QQuickItem *cur = stack.takeLast();
        if (!cur) {
            continue;
        }
        if (cur->property("text").toString() == QStringLiteral("Play")) {
            playBtn = cur;
            break;
        }
        const QList<QQuickItem *> children = cur->childItems();
        for (QQuickItem *ch : children) {
            stack.append(ch);
        }
    }
    QVERIFY(playBtn != nullptr);
    QCOMPARE(playBtn->property("visible").toBool(), true);
    QVERIFY(QMetaObject::invokeMethod(playBtn, "clicked"));
    QTRY_VERIFY_WITH_TIMEOUT(!rootObj->property("showBatchDownload").toBool(), 2000);

    QCOMPARE(rootObj->property("showBatchDownload").toBool(), false);
    QCOMPARE(rootObj->property("currentTab").toInt(), 0);
    QCOMPARE(rootObj->property("libraryRefreshed").toBool(), true);
    QCOMPARE(rootObj->property("openedZipPath").toString(), targetPath);
}

void WebTests::testPortalUrlsDoNotOverwriteAdobeServerUrl()
{
    QVERIFY(WebSessionManager::isGenericPortalHost(QStringLiteral("https://sess.shirazu.ac.ir/sess/")));
    QVERIFY(WebSessionManager::isGenericPortalHost(QStringLiteral("sess2.shirazu.ac.ir")));
    QVERIFY(WebSessionManager::isGenericPortalHost(QStringLiteral("https://lms.ut.ac.ir/course/view.php?id=1")));
    QVERIFY(WebSessionManager::isGenericPortalHost(QStringLiteral("https://golestan.iau.ac.ir")));
    QVERIFY(!WebSessionManager::isGenericPortalHost(QStringLiteral("https://vc2.shirazu.ac.ir")));
    QVERIFY(!WebSessionManager::isGenericPortalHost(QStringLiteral("https://session.vc2.shirazu.ac.ir")));

    // 1) Startup self-healing: polluted web/serverBaseUrl=https://sess.shirazu.ac.ir reverts to vc2
    {
        QSettings seed;
        seed.setValue(QStringLiteral("web/serverBaseUrl"), QStringLiteral("https://sess.shirazu.ac.ir"));
        seed.sync();
    }
    WebSessionManager session;
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://vc2.shirazu.ac.ir"));

    // 2) Selecting SESS profile in serverProfiles must not overwrite remembered Adobe Connect server URL
    int sessIdx = -1;
    const QVariantList profiles = session.serverProfiles();
    for (int i = 0; i < profiles.size(); ++i) {
        if (profiles.at(i).toMap().value(QStringLiteral("url")).toString().contains(QLatin1String("sess."))) {
            sessIdx = i;
            break;
        }
    }
    QVERIFY(sessIdx >= 0);
    QVERIFY(!session.selectServerProfile(sessIdx));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://vc2.shirazu.ac.ir"));

    // 3) Visiting portal hosts or unconfirmed bare hosts never overwrites serverBaseUrl
    session.noteVisitedUrl(QUrl(QStringLiteral("https://sess.shirazu.ac.ir/sess/Script/main.aspx")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://vc2.shirazu.ac.ir"));
    session.noteVisitedUrl(QUrl(QStringLiteral("https://sess.shirazu.ac.ir/system/login")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://vc2.shirazu.ac.ir"));
    session.noteVisitedUrl(QUrl(QStringLiteral("https://lms.example.edu/common/meetinghtml/index.html")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://vc2.shirazu.ac.ir"));
    session.noteVisitedUrl(QUrl(QStringLiteral("https://golestan.example.edu/_a7/p123/source/slides.pdf")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://vc2.shirazu.ac.ir"));
    session.noteVisitedUrl(QUrl(QStringLiteral("https://vc9.unconfirmed.edu/")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://vc2.shirazu.ac.ir"));

    // 4) Genuine Adobe Connect endpoints update serverBaseUrl and confirm the host
    session.noteVisitedUrl(QUrl(QStringLiteral("https://classes.uni.edu/system/login")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://classes.uni.edu"));
    QVERIFY(session.isConfirmedAdobeHost(QStringLiteral("classes.uni.edu")));

    session.noteVisitedUrl(QUrl(QStringLiteral("http://webinar2.uni.edu/common/meetinghtml/index.html")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://webinar2.uni.edu"));

    session.noteVisitedUrl(QUrl(QStringLiteral("https://webinar3.uni.edu/_a7/pkd3fgpo4p79/source/Elec1.pdf")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://webinar3.uni.edu"));

    session.noteVisitedUrl(QUrl(QStringLiteral("https://webinar4.uni.edu/api/xml?action=common-info")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://webinar4.uni.edu"));

    session.noteVisitedUrl(QUrl(QStringLiteral("connectpro://webinar5.uni.edu/r12345/?session=breezxyz")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://webinar5.uni.edu"));

    // Bare revisit on an already confirmed Adobe host updates serverBaseUrl again
    session.noteVisitedUrl(QUrl(QStringLiteral("https://classes.uni.edu/")));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://classes.uni.edu"));

    // Portal navigation still cannot overwrite the confirmed Adobe host
    session.resolveAndPrepareUrl(QStringLiteral("https://sess.shirazu.ac.ir/sess/Service/VirtualClassRequest.aspx"));
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://classes.uni.edu"));

    // 5) Scanning a SESS page with Adobe Connect recording links confirms the recording host
    session.recordingQueue()->loadDetectedSessions(QVariantMap{
        {QStringLiteral("courseName"), QStringLiteral("TestCourse")},
        {QStringLiteral("portalOrigin"), QStringLiteral("https://sess.shirazu.ac.ir")},
        {QStringLiteral("sessions"), QVariantList{
            QVariantMap{
                {QStringLiteral("title"), QStringLiteral("Lecture 1")},
                {QStringLiteral("url"), QStringLiteral("https://vc2.shirazu.ac.ir/p6h4d0r5t9z/")}
            }
        }}
    });
    QCOMPARE(session.serverBaseUrl(), QStringLiteral("https://vc2.shirazu.ac.ir"));
    QVERIFY(session.isConfirmedAdobeHost(QStringLiteral("vc2.shirazu.ac.ir")));
    QVERIFY(!session.isConfirmedAdobeHost(QStringLiteral("sess.shirazu.ac.ir")));
}

void WebTests::testRecordingZipCookies404FallbackAndErrorClassification()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    WebSessionManager session;
    session.setDownloadsDir(dlDir.path());

    // Inject HttpOnly + Secure BREEZESESSION cookie for 127.0.0.1
    QNetworkCookie breeze(QByteArrayLiteral("BREEZESESSION"), QByteArrayLiteral("sbu_sess_tok_99"));
    breeze.setDomain(QStringLiteral("127.0.0.1"));
    breeze.setPath(QStringLiteral("/"));
    breeze.setHttpOnly(true);
    breeze.setSecure(true);
    session.injectCookieForTest(breeze);

    enum class ServerMode {
        Fallback404ThenZip,
        Always404,
        Forbidden403,
        LoginHtml,
        LargeSsoLoginHtml,
        UnsupportedHtmlWithHex404
    };
    ServerMode mode = ServerMode::Fallback404ThenZip;
    QStringList seenRequests;

    QTcpServer srv;
    QVERIFY(srv.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, &mode, &seenRequests]() {
        while (srv.hasPendingConnections()) {
            QTcpSocket *sock = srv.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &mode, &seenRequests]() {
                const QByteArray raw = sock->readAll();
                const QString reqText = QString::fromUtf8(raw);
                seenRequests.append(reqText);
                const QString firstLine = reqText.section(QLatin1Char('\n'), 0, 0).trimmed();

                auto sendResp = [sock](const QByteArray &statusLine, const QByteArray &contentType, const QByteArray &body) {
                    const QByteArray hdr =
                        "HTTP/1.1 " + statusLine + "\r\n"
                        "Content-Type: " + contentType + "\r\n"
                        "Content-Length: " + QByteArray::number(body.size()) + "\r\n"
                        "Connection: close\r\n\r\n";
                    sock->write(hdr + body);
                    sock->flush();
                    sock->disconnectFromHost();
                };

                if (mode == ServerMode::Fallback404ThenZip) {
                    if (firstLine.contains(QStringLiteral("?download=zip"))) {
                        sendResp("404 Not Found", "text/html; charset=utf-8", "<html><title>404 Not Found</title><body>Not Found</body></html>");
                    } else {
                        const QByteArray zipBody = QByteArrayLiteral("PK\x03\x04") + QByteArray(2048, 'A');
                        sendResp("200 OK", "application/zip", zipBody);
                    }
                } else if (mode == ServerMode::Always404) {
                    sendResp("404 Not Found", "text/html; charset=utf-8", "<html><title>404 Not Found</title><body>Not Found</body></html>");
                } else if (mode == ServerMode::Forbidden403) {
                    sendResp("403 Forbidden", "text/html; charset=utf-8", "<html><title>403 Forbidden</title><body>Access Denied</body></html>");
                } else if (mode == ServerMode::LoginHtml) {
                    sendResp("200 OK", "text/html; charset=utf-8",
                             "<html><head><title>Adobe Connect Login</title></head><body><form action=\"/system/login\"><input type=\"password\"></form></body></html>");
                } else if (mode == ServerMode::LargeSsoLoginHtml) {
                    const QByteArray largeHead(24000, ' ');
                    sendResp("200 OK", "text/html; charset=utf-8",
                             "<html><head><style>body{color:#404040}</style>" + largeHead
                             + "</head><body><form action=\"/auth/realms/sbu/login\"><input type=\"password\"></form></body></html>");
                } else {
                    sendResp("200 OK", "text/html; charset=utf-8",
                             "<html><head><title>University Portal</title><style>.box{color:#404040;width:404px}</style></head><body><div>Welcome to portal</div></body></html>");
                }
            });
        }
    });

    const QString baseRecUrl = QStringLiteral("http://127.0.0.1:%1/ac/p1234567/").arg(srv.serverPort());

    // 1) Cookie attachment + 404 fallback from ?download=zip to direct /output/p1234567.zip
    {
        QSignalSpy doneSpy(&session, &WebSessionManager::zipDownloadCompleted);
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Session 1"));
        QVERIFY(doneSpy.wait(4000));
        QCOMPARE(doneSpy.count(), 1);
        QVERIFY(session.lastError().isEmpty());
        QVERIFY(seenRequests.size() >= 2);
        QVERIFY(seenRequests.at(0).contains(QStringLiteral("BREEZESESSION=sbu_sess_tok_99")));
        QVERIFY(seenRequests.at(0).contains(QStringLiteral("/ac/p1234567/output/p1234567.zip?download=zip")));
        QVERIFY(seenRequests.at(1).contains(QStringLiteral("/ac/p1234567/output/p1234567.zip HTTP")));
    }

    // 2) Always 404 -> actionable 404 Persian error
    mode = ServerMode::Always404;
    {
        QSignalSpy errSpy(&session, &WebSessionManager::lastErrorChanged);
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Missing"));
        QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
        QVERIFY(errSpy.count() >= 1);
        QVERIFY(session.lastError().contains(QStringLiteral("404")));
        QVERIFY(session.lastError().contains(QStringLiteral("p1234567")));
    }

    // 3) 403 Forbidden -> actionable 403 error
    mode = ServerMode::Forbidden403;
    {
        session.clearLastError();
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Forbidden"));
        QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
        QVERIFY(session.lastError().contains(QStringLiteral("403")));
    }

    // 4) Login page HTML -> actionable session/login error
    mode = ServerMode::LoginHtml;
    {
        session.clearLastError();
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Login"));
        QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
        QVERIFY(session.lastError().contains(QStringLiteral("login"), Qt::CaseInsensitive)
                || session.lastError().contains(QStringLiteral("session"), Qt::CaseInsensitive));
    }

    // 4b) Large >16KB SSO login page with #404040 in CSS -> still classified as login/session-expired, NOT 404
    mode = ServerMode::LargeSsoLoginHtml;
    {
        session.clearLastError();
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Large SSO"));
        QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
        QVERIFY(session.lastError().contains(QStringLiteral("login"), Qt::CaseInsensitive)
                || session.lastError().contains(QStringLiteral("session"), Qt::CaseInsensitive));
        QVERIFY(!session.lastError().contains(QStringLiteral("404")));
    }

    // 5) Unsupported non-Adobe HTML page containing #404040 / 404px -> NOT misclassified as 404
    mode = ServerMode::UnsupportedHtmlWithHex404;
    {
        session.clearLastError();
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Unsupported"));
        QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
        QVERIFY(session.lastError().contains(QStringLiteral("unsupported"), Qt::CaseInsensitive)
                || session.lastError().contains(QStringLiteral("non-Adobe"), Qt::CaseInsensitive));
        QVERIFY(!session.lastError().contains(QStringLiteral("404")));
    }

    // 6) LMS wrapper URL rejected immediately with clear message
    {
        session.clearLastError();
        session.downloadRecordingZip(QStringLiteral("https://lms.sbu.ac.ir/mod/adobeconnect/view.php?id=99"),
                                     QStringLiteral("Moodle Link"));
        QVERIFY(!session.downloading());
        QVERIFY(session.lastError().contains(QStringLiteral("LMS")) || session.lastError().contains(QStringLiteral("Moodle")));
    }

    // 7) RecordingQueueModel: non-Shiraz portal does NOT trigger Shiraz SESS SSO, uses 404 fallback, and classifies errors
    {
        RecordingQueueModel queue;
        queue.setBaseDownloadsDir(dlDir.path());
        QList<QVariantList> requestedDownloads;
        QObject::connect(&queue, &RecordingQueueModel::browserDownloadRequested,
                         &queue, [&requestedDownloads](const QString &dlUrl, const QString &recUrl, const QString &portal, bool runSso) {
            requestedDownloads.append(QVariantList{dlUrl, recUrl, portal, runSso});
        });

        queue.loadDetectedSessions(QVariantMap{
            {QStringLiteral("courseName"), QStringLiteral("SBU Physics")},
            {QStringLiteral("portalOrigin"), QStringLiteral("https://lms.sbu.ac.ir")},
            {QStringLiteral("sessions"), QVariantList{
                QVariantMap{
                    {QStringLiteral("title"), QStringLiteral("Lecture 1")},
                    {QStringLiteral("url"), QStringLiteral("https://vc.sbu.ac.ir/p7654321/")}
                },
                QVariantMap{
                    {QStringLiteral("title"), QStringLiteral("Lecture 2")},
                    {QStringLiteral("url"), QStringLiteral("https://vc.sbu.ac.ir/p7654322/")}
                },
                QVariantMap{
                    {QStringLiteral("title"), QStringLiteral("Lecture 3")},
                    {QStringLiteral("url"), QStringLiteral("https://vc.sbu.ac.ir/p7654323/")}
                },
                QVariantMap{
                    {QStringLiteral("title"), QStringLiteral("Lecture 4")},
                    {QStringLiteral("url"), QStringLiteral("https://vc.sbu.ac.ir/p7654324/")}
                }
            }}
        });
        QCOMPARE(queue.rowCount(), 4);
        queue.startSelectedDownloads();

        // Item 0: primary ?download=zip gets 404 -> fallback to direct .zip -> second 404 -> clear 404 error
        QCOMPARE(requestedDownloads.size(), 1);
        QCOMPARE(requestedDownloads.at(0).at(0).toString(),
                 QStringLiteral("https://vc.sbu.ac.ir/p7654321/output/p7654321.zip?download=zip"));
        QCOMPARE(requestedDownloads.at(0).at(3).toBool(), false);

        queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("HTTP error 404 Not Found"), false,
                                                  QStringLiteral("https://vc.sbu.ac.ir/p7654321/output/p7654321.zip?download=zip"),
                                                  QString());
        QTRY_COMPARE_WITH_TIMEOUT(requestedDownloads.size(), 2, 2000);
        QCOMPARE(requestedDownloads.at(1).at(0).toString(),
                 QStringLiteral("https://vc.sbu.ac.ir/p7654321/output/p7654321.zip"));
        QCOMPARE(requestedDownloads.at(1).at(3).toBool(), false);

        queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("404 Not Found"), true,
                                                  QStringLiteral("https://vc.sbu.ac.ir/p7654321/output/p7654321.zip"),
                                                  QStringLiteral("Not Found"));
        QCOMPARE(queue.data(queue.index(0), RecordingQueueModel::StatusRole).toString(), QStringLiteral("error"));
        QVERIFY(queue.data(queue.index(0), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("404")));

        // Item 1 started automatically: simulate 403 Forbidden -> immediate clear 403 error
        QCOMPARE(requestedDownloads.size(), 3);
        queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("403 Forbidden"), true,
                                                  QStringLiteral("https://vc.sbu.ac.ir/p7654322/output/p7654322.zip?download=zip"),
                                                  QStringLiteral("Access Denied"));
        QCOMPARE(queue.data(queue.index(1), RecordingQueueModel::StatusRole).toString(), QStringLiteral("error"));
        QVERIFY(queue.data(queue.index(1), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("403")));

        // Item 2 started automatically: simulate login redirect -> immediate clear login error
        QCOMPARE(requestedDownloads.size(), 4);
        queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("Adobe Connect Login"), true,
                                                  QStringLiteral("https://vc.sbu.ac.ir/system/login"),
                                                  QStringLiteral("Login Password"));
        QCOMPARE(queue.data(queue.index(2), RecordingQueueModel::StatusRole).toString(), QStringLiteral("error"));
        QVERIFY(queue.data(queue.index(2), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("sign-in"), Qt::CaseInsensitive)
                || queue.data(queue.index(2), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("session"), Qt::CaseInsensitive));

        // Item 3 started automatically: Persian SSO page with password input marker -> immediate clear login error
        QCOMPARE(requestedDownloads.size(), 5);
        queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("احراز هویت مرکزی"), true,
                                                  QStringLiteral("https://sso.sbu.ac.ir/login"),
                                                  QStringLiteral("نام کاربری رمز عبور [LC_PWD_INPUT]"));
        QCOMPARE(queue.data(queue.index(3), RecordingQueueModel::StatusRole).toString(), QStringLiteral("error"));
        QVERIFY(queue.data(queue.index(3), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("sign-in"), Qt::CaseInsensitive)
                || queue.data(queue.index(3), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("session"), Qt::CaseInsensitive));
    }
}

void WebTests::testRecordingQueueModelLifecycleAndSsoRetry()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    RecordingQueueModel queue;
    queue.setBaseDownloadsDir(dlDir.path());

    // Empty payload is ignored
    queue.loadDetectedSessions(QVariantMap{{QStringLiteral("sessions"), QVariantList{}}});
    QCOMPARE(queue.totalCount(), 0);

    // Pre-create one existing valid ZIP on disk for item 2
    const QString existingFolder = QDir(dlDir.path()).filePath(QStringLiteral("Linear Algebra"));
    QVERIFY(QDir().mkpath(existingFolder));
    const QString existingZip = QDir(existingFolder).filePath(QStringLiteral("1405-09-02_Existing Lecture.zip"));
    {
        QFile f(existingZip);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArrayLiteral("PK\x03\x04") + QByteArray(2048, 'X'));
    }

    const QVariantMap payload{
        {QStringLiteral("courseName"), QStringLiteral("Linear Algebra")},
        {QStringLiteral("teacherName"), QStringLiteral("Dr. Rahimi")},
        {QStringLiteral("semester"), QStringLiteral("1405-1")},
        {QStringLiteral("portalOrigin"), QStringLiteral("https://sess.shirazu.ac.ir")},
        {QStringLiteral("sessions"), QVariantList{
            QVariantMap{
                {QStringLiteral("date"), QStringLiteral("1405-09-01")},
                {QStringLiteral("title"), QStringLiteral("Intro")},
                {QStringLiteral("url"), QStringLiteral("https://vc2.shirazu.ac.ir/p1111111/")}
            },
            // Duplicate slug must be deduplicated
            QVariantMap{
                {QStringLiteral("date"), QStringLiteral("1405-09-01")},
                {QStringLiteral("title"), QStringLiteral("Intro Duplicate")},
                {QStringLiteral("url"), QStringLiteral("https://vc2.shirazu.ac.ir/p1111111/")}
            },
            QVariantMap{
                {QStringLiteral("date"), QStringLiteral("1405-09-02")},
                {QStringLiteral("title"), QStringLiteral("Existing Lecture")},
                {QStringLiteral("url"), QStringLiteral("https://vc2.shirazu.ac.ir/p2222222/")}
            },
            QVariantMap{
                {QStringLiteral("date"), QStringLiteral("1405-09-03")},
                {QStringLiteral("title"), QStringLiteral("")},
                {QStringLiteral("url"), QStringLiteral("https://vc2.shirazu.ac.ir/ac/p3333333/")}
            }
        }}
    };

    queue.loadDetectedSessions(payload);
    QCOMPARE(queue.totalCount(), 3);
    QCOMPARE(queue.courseName(), QStringLiteral("Linear Algebra"));
    QCOMPARE(queue.teacherName(), QStringLiteral("Dr. Rahimi"));
    QCOMPARE(queue.semester(), QStringLiteral("1405-1"));
    QCOMPARE(queue.data(queue.index(1), RecordingQueueModel::StatusRole).toString(), QStringLiteral("exists"));
    QCOMPARE(queue.data(queue.index(1), RecordingQueueModel::SelectedRole).toBool(), false);
    QCOMPARE(queue.selectedCount(), 2);

    // Selection controls
    queue.selectNone();
    QCOMPARE(queue.selectedCount(), 0);
    queue.selectAll();
    QCOMPARE(queue.selectedCount(), 3);
    queue.selectNotDownloaded();
    QCOMPARE(queue.selectedCount(), 2);
    queue.toggleSelected(0);
    QCOMPARE(queue.selectedCount(), 1);
    queue.toggleSelected(0);
    QCOMPARE(queue.selectedCount(), 2);

    QList<QVariantList> requested;
    QObject::connect(&queue, &RecordingQueueModel::browserDownloadRequested,
                     &queue, [&requested](const QString &dlUrl, const QString &recUrl, const QString &portal, bool runSso) {
        requested.append(QVariantList{dlUrl, recUrl, portal, runSso});
    });
    QSignalSpy cancelSpy(&queue, &RecordingQueueModel::browserTransferCancelled);

    queue.startSelectedDownloads();
    QVERIFY(queue.running());
    QCOMPARE(queue.completedCount(), 0);
    QCOMPARE(queue.overallProgress(), 0.0);
    QCOMPARE(requested.size(), 1);
    QCOMPARE(requested.at(0).at(3).toBool(), false);

    // Selection/clear/load must be no-ops while queue is running
    queue.selectNone();
    QCOMPARE(queue.selectedCount(), 2);
    queue.clearSessions();
    QCOMPARE(queue.totalCount(), 3);

    // Item 0: Shiraz SESS HTML login failure triggers exactly ONE SSO retry (runSsoFirst=true)
    queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("Login required"), true,
                                              QStringLiteral("https://vc2.shirazu.ac.ir/system/login"),
                                              QStringLiteral("Adobe Connect Login"));
    QTRY_COMPARE_WITH_TIMEOUT(requested.size(), 2, 2000);
    QCOMPARE(requested.at(1).at(3).toBool(), true);

    // Second HTML login failure on Item 0 must NOT loop SSO again -> transitions to error and starts Item 2
    queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("Login required"), true,
                                              QStringLiteral("https://vc2.shirazu.ac.ir/system/login"),
                                              QStringLiteral("Adobe Connect Login"));
    QCOMPARE(queue.data(queue.index(0), RecordingQueueModel::StatusRole).toString(), QStringLiteral("error"));
    QCOMPARE(queue.failedCount(), 1);
    QCOMPARE(requested.size(), 3);

    // Item 2 (subpath /ac/p3333333/): 404 progresses across candidates
    queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("404 Not Found"), false,
                                              QStringLiteral("https://vc2.shirazu.ac.ir/ac/p3333333/output/p3333333.zip?download=zip"),
                                              QString());
    QTRY_COMPARE_WITH_TIMEOUT(requested.size(), 4, 2000);
    QCOMPARE(requested.at(3).at(0).toString(),
             QStringLiteral("https://vc2.shirazu.ac.ir/ac/p3333333/output/p3333333.zip"));

    // Cancel while Item 2 is downloading
    queue.cancelAllDownloads();
    QVERIFY(!queue.running());
    QCOMPARE(cancelSpy.count(), 1);
    QCOMPARE(queue.data(queue.index(2), RecordingQueueModel::StatusRole).toString(), QStringLiteral("cancelled"));

    // Retry failed re-queues ONLY Item 0 (status == "error")
    requested.clear();
    queue.retryFailed();
    QVERIFY(queue.running());
    QCOMPARE(requested.size(), 1);
    QCOMPARE(requested.at(0).at(1).toString(), QStringLiteral("https://vc2.shirazu.ac.ir/p1111111/"));

    queue.cancelAllDownloads();
    QVERIFY(!queue.running());

    // Clear sessions when idle
    queue.clearSessions();
    QCOMPARE(queue.totalCount(), 0);
    QVERIFY(queue.courseName().isEmpty());
    QVERIFY(queue.targetFolder().isEmpty());
}

void WebTests::testServerProfileStoreMultiUniversityAndSso()
{
    using Store = LibreConnect::ServerProfileStore;

    QCOMPARE(Store::normalizeServerBaseUrl(QStringLiteral("VC.SBU.AC.IR:8443/room")),
             QStringLiteral("https://vc.sbu.ac.ir:8443"));
    QVERIFY(Store::normalizeServerBaseUrl(QStringLiteral("   ")).isEmpty());
    QVERIFY(Store::normalizeServerBaseUrl(QStringLiteral("https://")).isEmpty());
    QCOMPARE(Store::normalizeHostKey(QStringLiteral(".VC2.SHIRAZU.AC.IR")),
             QStringLiteral("vc2.shirazu.ac.ir"));
    QCOMPARE(Store::normalizeHostKey(QStringLiteral("VC2.SHIRAZU.AC.IR/path")),
             QStringLiteral("vc2.shirazu.ac.ir"));
    QCOMPARE(Store::normalizeHostKey(QStringLiteral("https://VC2.SHIRAZU.AC.IR/path")),
             QStringLiteral("vc2.shirazu.ac.ir"));
    QVERIFY(Store::isGenericPortalHost(QStringLiteral("https://sess.shirazu.ac.ir")));
    QVERIFY(Store::isGenericPortalHost(QStringLiteral("cas2.ut.ac.ir")));
    QVERIFY(!Store::isGenericPortalHost(QStringLiteral("vc2.shirazu.ac.ir")));
    QVERIFY(Store::hostMatchesDomain(QStringLiteral("vc2.shirazu.ac.ir"), QStringLiteral(".shirazu.ac.ir")));
    QVERIFY(!Store::hostMatchesDomain(QStringLiteral("evilshirazu.ac.ir"), QStringLiteral("shirazu.ac.ir")));

    QString err;
    QCOMPARE(Store::resolveSameOriginUrl(QStringLiteral("http://vc2.shirazu.ac.ir"), QStringLiteral("/_a7/p1/s.pdf"), &err).toString(),
             QStringLiteral("https://vc2.shirazu.ac.ir/_a7/p1/s.pdf"));
    QCOMPARE(Store::resolveSameOriginUrl(QStringLiteral("http://127.0.0.1:9000"), QStringLiteral("/s.pdf"), &err).toString(),
             QStringLiteral("http://127.0.0.1:9000/s.pdf"));
    QVERIFY(!Store::resolveSameOriginUrl(QStringLiteral("https://vc2.shirazu.ac.ir"), QStringLiteral("https://evil.example/s.pdf"), &err).isValid());
    QVERIFY(!Store::resolveSameOriginUrl(QStringLiteral("https://vc2.shirazu.ac.ir:443"), QStringLiteral("https://vc2.shirazu.ac.ir:8443/s.pdf"), &err).isValid());

    QVERIFY(Store::looksLike404Body(QStringLiteral("<title>Error 404</title>")));
    QVERIFY(!Store::looksLike404Body(QStringLiteral("<html><body>welcome</body></html>")));
    QVERIFY(Store::isLoginLikeHtml(200, QStringLiteral("https://sso.sbu.ac.ir/cas/login"), QString()));
    QVERIFY(Store::isLoginLikeHtml(200, QStringLiteral("https://vc.sbu.ac.ir/x"), QStringLiteral("نام کاربری و رمز عبور")));
    QVERIFY(Store::isLoginLikeHtml(401, QStringLiteral("https://vc.sbu.ac.ir/x"), QString()));

    Store store;
    store.load();
    const QString initialBase = store.serverBaseUrl();
    QVERIFY(!initialBase.isEmpty());

    // Generic portal profile is stored without overwriting serverBaseUrl
    const auto portalRes = store.addProfile(QStringLiteral("SBU LMS"), QStringLiteral("https://lms.sbu.ac.ir"));
    QVERIFY(portalRes.ok && portalRes.profilesChanged && !portalRes.baseUrlChanged);
    QCOMPARE(store.serverBaseUrl(), initialBase);
    const int portalIdx = static_cast<int>(store.serverProfiles().size()) - 1;
    QVERIFY(!store.selectProfile(portalIdx));

    // Real Adobe Connect host switches active serverBaseUrl and persists
    const auto adobeRes = store.addProfile(QStringLiteral("SBU VC"), QStringLiteral("https://vc.sbu.ac.ir"));
    QVERIFY(adobeRes.ok && adobeRes.baseUrlChanged);
    QVERIFY(store.isConfirmedAdobeHost(QStringLiteral("vc.sbu.ac.ir")));
    QVERIFY(store.isAdobeConnectServerUrl(QUrl(QStringLiteral("https://vc.sbu.ac.ir/r123/"))));
    QVERIFY(!store.isAdobeConnectServerUrl(QUrl(QStringLiteral("https://lms.sbu.ac.ir/mod/adobeconnect/view.php?id=1"))));

    Store reloaded;
    reloaded.load();
    QCOMPARE(reloaded.serverBaseUrl(), QStringLiteral("https://vc.sbu.ac.ir"));
    QVERIFY(reloaded.isConfirmedAdobeHost(QStringLiteral("vc.sbu.ac.ir")));
}

void WebTests::testHostCookieStorePrecedenceAndJarSync()
{
    LibreConnect::HostCookieStore store;

    QNetworkCookie parentBreeze(QByteArrayLiteral("BREEZESESSION"), QByteArrayLiteral("parent-token"));
    parentBreeze.setDomain(QStringLiteral(".shirazu.ac.ir"));
    parentBreeze.setPath(QStringLiteral("/"));
    QNetworkCookie exactBreeze(QByteArrayLiteral("BREEZESESSION"), QByteArrayLiteral("exact-token"));
    exactBreeze.setDomain(QStringLiteral("vc2.shirazu.ac.ir"));
    exactBreeze.setPath(QStringLiteral("/"));
    QNetworkCookie otherUni(QByteArrayLiteral("SID"), QByteArrayLiteral("sbu-1"));
    otherUni.setDomain(QStringLiteral("vc.sbu.ac.ir"));
    otherUni.setPath(QStringLiteral("/"));
    QNetworkCookie expired(QByteArrayLiteral("OLD"), QByteArrayLiteral("gone"));
    expired.setDomain(QStringLiteral("vc2.shirazu.ac.ir"));
    expired.setPath(QStringLiteral("/"));
    expired.setExpirationDate(QDateTime::currentDateTimeUtc().addSecs(-60));

    QVERIFY(LibreConnect::HostCookieStore::sameCookieIdentity(parentBreeze, parentBreeze));
    QVERIFY(!LibreConnect::HostCookieStore::sameCookieIdentity(parentBreeze, exactBreeze));

    store.trackCookieAdded(parentBreeze);
    store.trackCookieAdded(exactBreeze);
    store.trackCookieAdded(otherUni);
    store.trackCookieAdded(expired);

    QCOMPARE(store.cookieCount(), 3);
    QCOMPARE(store.breezeSessionForHost(QStringLiteral("vc2.shirazu.ac.ir")), QStringLiteral("exact-token"));
    QCOMPARE(store.breezeSessionForHost(QStringLiteral("vc1.shirazu.ac.ir")), QStringLiteral("parent-token"));
    QVERIFY(store.cookieHeaderForHost(QStringLiteral("vc2.shirazu.ac.ir")).contains("BREEZESESSION=exact-token"));

    // Replacing existing cookie with expired copy removes it
    QNetworkCookie expiredOther = otherUni;
    expiredOther.setExpirationDate(QDateTime::currentDateTimeUtc().addSecs(-1));
    store.trackCookieAdded(expiredOther);
    QCOMPARE(store.cookieCount(), 2);

    store.trackCookieAdded(otherUni);
    QNetworkCookieJar matchJar;
    store.syncIntoCookieJar(&matchJar, QStringLiteral("vc2.shirazu.ac.ir"), LibreConnect::HostCookieStore::JarSyncScope::MatchingHost);
    QVERIFY(!matchJar.cookiesForUrl(QUrl(QStringLiteral("https://vc2.shirazu.ac.ir/"))).isEmpty());
    QVERIFY(matchJar.cookiesForUrl(QUrl(QStringLiteral("https://vc.sbu.ac.ir/"))).isEmpty());

    QNetworkCookieJar allJar;
    store.syncIntoCookieJar(&allJar, QStringLiteral("vc2.shirazu.ac.ir"), LibreConnect::HostCookieStore::JarSyncScope::AllHosts);
    QVERIFY(!allJar.cookiesForUrl(QUrl(QStringLiteral("https://vc.sbu.ac.ir/"))).isEmpty());

    store.clearForHost(QStringLiteral("vc2.shirazu.ac.ir"), &allJar);
    QCOMPARE(store.cookieCount(), 1);
    QCOMPARE(store.cookieCountForHost(QStringLiteral("vc.sbu.ac.ir")), 1);

    bool cbCalled = false;
    QObject receiver;
    store.syncCookiesForHost(QStringLiteral("vc.sbu.ac.ir"), &receiver, [&cbCalled]() { cbCalled = true; });
    QVERIFY(cbCalled);
}

void WebTests::testDownloadPayloadUtilsZipStreamAndForm()
{
    namespace Utils = LibreConnect::DownloadPayloadUtils;

    QCOMPARE(Utils::unescapeHtmlAttr(QStringLiteral(" a&amp;b &quot;c&quot; ")), QStringLiteral("a&b \"c\""));

    // Form parsing: POST, GET fallback, cross-origin block, non-share HTML ignored
    const QString postHtml = QStringLiteral(
        "<title>Adobe Connect File Share</title>"
        "<form name='downloadForm' method='POST' action='/_a7/p1/source/a.pdf?x=1&amp;y=2'>"
        "<input type='hidden' name='tok' value='abc'/></form>");
    const auto postForm = Utils::parseDownloadFormHtml(
        postHtml, QUrl(QStringLiteral("https://vc2.shirazu.ac.ir/system/download")), QStringLiteral("vc2.shirazu.ac.ir"));
    QVERIFY(postForm.found && postForm.isPost);
    QCOMPARE(postForm.postBody, QByteArray("tok=abc"));

    const QString crossOriginHtml = QStringLiteral(
        "<form name='downloadForm' action='https://evil.example/steal'></form>");
    QVERIFY(!Utils::parseDownloadFormHtml(
                crossOriginHtml, QUrl(QStringLiteral("https://vc2.shirazu.ac.ir/system/download")), QStringLiteral("vc2.shirazu.ac.ir")).found);

    QVERIFY(!Utils::parseDownloadFormHtml(
                QStringLiteral("<html><body>hello</body></html>"), QUrl(QStringLiteral("https://vc2.shirazu.ac.ir/")), QStringLiteral("vc2.shirazu.ac.ir")).found);

    // ZipStreamWriter: split 4-byte magic across 1-byte chunks
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QString goodZipPath = tmp.filePath(QStringLiteral("good.zip"));
    Utils::ZipStreamWriter writer;
    QVERIFY(writer.open(goodZipPath));
    QCOMPARE(writer.appendChunk(QByteArray("\x50", 1)), Utils::ZipStreamWriter::AppendResult::Ok);
    QCOMPARE(writer.appendChunk(QByteArray("\x4B", 1)), Utils::ZipStreamWriter::AppendResult::Ok);
    QVERIFY(!writer.isMagicChecked());
    QCOMPARE(writer.appendChunk(QByteArray("\x03\x04", 2)), Utils::ZipStreamWriter::AppendResult::Ok);
    QVERIFY(writer.isValidZip());
    QCOMPARE(writer.appendChunk(QByteArrayLiteral("PAYLOAD")), Utils::ZipStreamWriter::AppendResult::Ok);
    QVERIFY(writer.commit());
    QFile saved(goodZipPath);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), QByteArray("\x50\x4B\x03\x04PAYLOAD", 11));

    // ZipStreamWriter: non-ZIP bounded snippet & cancel
    const QString badZipPath = tmp.filePath(QStringLiteral("bad.zip"));
    QVERIFY(writer.open(badZipPath));
    QCOMPARE(writer.appendChunk(QByteArray(Utils::kMaxNonZipSnippetBytes + 1024, 'H')),
             Utils::ZipStreamWriter::AppendResult::AbortNonZipFull);
    QCOMPARE(writer.nonZipSnippet().size(), Utils::kMaxNonZipSnippetBytes);
    writer.cancel();
    QVERIFY(!QFileInfo::exists(badZipPath));

    // ZipStreamWriter: finalizePendingMagic captures <4 byte body
    QVERIFY(writer.open(badZipPath));
    QCOMPARE(writer.appendChunk(QByteArrayLiteral("no")), Utils::ZipStreamWriter::AppendResult::Ok);
    writer.finalizePendingMagic();
    QCOMPARE(writer.nonZipSnippet(), QByteArrayLiteral("no"));
    writer.cancel();

    // Failure classification
    const auto zip404 = Utils::classifyZipFailure(404, QNetworkReply::ContentNotFoundError, QString(), QString(), QString(), QByteArray(), QStringLiteral("p123"));
    QVERIFY(zip404.message.contains(QStringLiteral("p123")));
    const auto zip403 = Utils::classifyZipFailure(403, QNetworkReply::ContentAccessDenied, QString(), QString(), QString(), QByteArray(), QStringLiteral("p123"));
    QVERIFY(zip403.needsLogin);
    const auto pdfZipEmpty = Utils::classifyPdfFailure(200, QNetworkReply::NoError, QString(), QString(), QString(), QByteArray("\x50\x4B\x03\x04", 4));
    QVERIFY(pdfZipEmpty.message.contains(QStringLiteral("PDF")));
    const auto pdfLogin = Utils::classifyPdfFailure(401, QNetworkReply::AuthenticationRequiredError, QString(), QString(), QString(), QByteArray());
    QVERIFY(pdfLogin.needsLogin);

    // Safe PDF output path blocks traversal
    QString safeName;
    const QString safePath = Utils::buildSafePdfOutputPath(tmp.path(), QStringLiteral("../../evil.PDF"), &safeName);
    QCOMPARE(safeName, QStringLiteral("evil.pdf"));
    QCOMPARE(QFileInfo(safePath).absolutePath(), QDir::cleanPath(tmp.path()));

    // Progress formatting
    const auto dlProg = Utils::formatDownloadProgress(150, 100, QStringLiteral("a.zip"), Utils::ProgressVerb::Download);
    QCOMPARE(dlProg.progress, 1.0);
    QVERIFY(dlProg.statusText.contains(QStringLiteral("Downloading")));
    const auto rxProg = Utils::formatDownloadProgress(50, -1, QStringLiteral("a.pdf"), Utils::ProgressVerb::Receive);
    QCOMPARE(rxProg.progress, -1.0);
    QVERIFY(rxProg.statusText.contains(QStringLiteral("Receiving")));
}

void WebTests::testSbuSessionCookieInjectionAndBatchDownloads()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    WebSessionManager session;
    session.setDownloadsDir(dlDir.path());

    // 1) Local QTcpServer: downloadRecordingZip() overrides stale BREEZESESSION, sends ?download=zip&session=...,
    //    and preserves ?session=... on 404 fallback.
    //    NOTE: staleCookie MUST be non-secure because the local QTcpServer speaks plain http://;
    //    a secure=true cookie would never be sent over HTTP even without overriding it.
    QNetworkCookie staleCookie(QByteArrayLiteral("BREEZESESSION"), QByteArrayLiteral("stale_old_cookie"));
    staleCookie.setDomain(QStringLiteral("127.0.0.1"));
    staleCookie.setPath(QStringLiteral("/"));
    staleCookie.setSecure(false);
    session.injectCookieForTest(staleCookie);
    QCOMPARE(session.breezeSessionForHost(QStringLiteral("127.0.0.1")), QStringLiteral("stale_old_cookie"));

    QStringList seenRequests;
    QTcpServer srv;
    QVERIFY(srv.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, &seenRequests]() {
        while (srv.hasPendingConnections()) {
            QTcpSocket *sock = srv.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &seenRequests]() {
                const QString reqText = QString::fromUtf8(sock->readAll());
                seenRequests.append(reqText);
                const QString firstLine = reqText.section(QLatin1Char('\n'), 0, 0).trimmed();
                const QByteArray body = firstLine.contains(QStringLiteral("download=zip"))
                    ? QByteArrayLiteral("<html><title>404 Not Found</title><body>Not Found</body></html>")
                    : (QByteArrayLiteral("PK\x03\x04") + QByteArray(2048, 'S'));
                const QByteArray status = firstLine.contains(QStringLiteral("download=zip"))
                    ? QByteArrayLiteral("404 Not Found")
                    : QByteArrayLiteral("200 OK");
                const QByteArray ct = firstLine.contains(QStringLiteral("download=zip"))
                    ? QByteArrayLiteral("text/html")
                    : QByteArrayLiteral("application/zip");
                sock->write("HTTP/1.1 " + status + "\r\nContent-Type: " + ct
                            + "\r\nContent-Length: " + QByteArray::number(body.size())
                            + "\r\nConnection: close\r\n\r\n" + body);
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    const QString recWithSession = QStringLiteral("http://127.0.0.1:%1/p7654321/?session=breez_fresh_99")
                                       .arg(srv.serverPort());
    QSignalSpy doneSpy(&session, &WebSessionManager::zipDownloadCompleted);
    session.downloadRecordingZip(recWithSession, QStringLiteral("SBU Live Test"));
    QVERIFY(doneSpy.wait(4000));
    QCOMPARE(doneSpy.count(), 1);
    QVERIFY(seenRequests.size() >= 2);
    QVERIFY(seenRequests.at(0).contains(QStringLiteral("download=zip")));
    QVERIFY(seenRequests.at(0).contains(QStringLiteral("session=breez_fresh_99")));
    QVERIFY(seenRequests.at(0).contains(QStringLiteral("BREEZESESSION=breez_fresh_99")));
    QVERIFY(!seenRequests.at(0).contains(QStringLiteral("stale_old_cookie")));
    QVERIFY(!seenRequests.at(1).contains(QStringLiteral("download=zip")));
    QVERIFY(seenRequests.at(1).contains(QStringLiteral("session=breez_fresh_99")));
    QVERIFY(seenRequests.at(1).contains(QStringLiteral("BREEZESESSION=breez_fresh_99")));

    // 2) Host cookie isolation & rejection on LMS/portal/unconfirmed hosts and during loadDetectedSessions()
    session.clearSessionCookies();
    const QVariantMap lmsRes = session.resolveAndPrepareUrl(
        QStringLiteral("https://lms.sbu.ac.ir/mod/onlineclass/view.php?id=12&session=breez_lms_no"));
    QVERIFY(lmsRes.value(QStringLiteral("valid")).toBool());
    QVERIFY(!lmsRes.value(QStringLiteral("injectedSession")).toBool());
    QVERIFY(!session.hasBreezeSessionForHost(QStringLiteral("lms.sbu.ac.ir")));

    const QVariantMap unconfRes = session.resolveAndPrepareUrl(
        QStringLiteral("https://example.com/item?session=plain_tok_1234"));
    QVERIFY(unconfRes.value(QStringLiteral("valid")).toBool());
    QVERIFY(!unconfRes.value(QStringLiteral("injectedSession")).toBool());
    QVERIFY(!session.hasBreezeSessionForHost(QStringLiteral("example.com")));

    // loadDetectedSessions() must NOT inject BREEZESESSION cookies passively
    RecordingQueueModel *queue = session.recordingQueue();
    queue->loadDetectedSessions(QVariantMap{
        {QStringLiteral("courseName"), QStringLiteral("SBU Signals")},
        {QStringLiteral("portalOrigin"), QStringLiteral("https://lms2.sbu.ac.ir")},
        {QStringLiteral("sessions"), QVariantList{
            QVariantMap{
                {QStringLiteral("title"), QStringLiteral("Session 1")},
                {QStringLiteral("url"), QStringLiteral("https://vc1.sbu.ac.ir/rec1001/?session=breez_row_1")}
            },
            QVariantMap{
                {QStringLiteral("title"), QStringLiteral("Session 2")},
                {QStringLiteral("url"), QStringLiteral("https://vc1.sbu.ac.ir/rec1002/?BREEZESESSION=breez_row_2")}
            }
        }}
    });
    QCOMPARE(queue->rowCount(), 2);
    QVERIFY(!session.hasBreezeSessionForHost(QStringLiteral("vc1.sbu.ac.ir")));
    QVERIFY(!session.hasBreezeSessionForHost(QStringLiteral("vc2.sbu.ac.ir")));

    // 3) Starting batch download triggers BREEZESESSION injection scoped strictly to vc1.sbu.ac.ir
    //    and preserves session= on browserDownloadRequested without Shiraz SESS SSO retry
    QList<QVariantList> batchReqs;
    QObject::connect(queue, &RecordingQueueModel::browserDownloadRequested,
                     queue, [&batchReqs](const QString &dlUrl, const QString &recUrl, const QString &portal, bool runSso) {
        batchReqs.append(QVariantList{dlUrl, recUrl, portal, runSso});
    });

    queue->startSelectedDownloads();
    QCOMPARE(batchReqs.size(), 1);
    QCOMPARE(batchReqs.at(0).at(0).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec1001/output/rec1001.zip?download=zip&session=breez_row_1"));
    QCOMPARE(batchReqs.at(0).at(1).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec1001/?session=breez_row_1"));
    QCOMPARE(batchReqs.at(0).at(3).toBool(), false);
    QCOMPARE(session.breezeSessionForHost(QStringLiteral("vc1.sbu.ac.ir")), QStringLiteral("breez_row_1"));
    QVERIFY(!session.hasBreezeSessionForHost(QStringLiteral("vc2.sbu.ac.ir")));
    QVERIFY(!session.hasBreezeSessionForHost(QStringLiteral("example.com")));

    // 404 fallback stays on session=breez_row_1, then error advances to item 2 with breez_row_2 override
    queue->notifyBrowserDownloadFailedDetailed(QStringLiteral("404 Not Found"), false,
                                               batchReqs.at(0).at(0).toString(), QString());
    QTRY_COMPARE_WITH_TIMEOUT(batchReqs.size(), 2, 2000);
    QCOMPARE(batchReqs.at(1).at(0).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec1001/output/rec1001.zip?session=breez_row_1"));
    QCOMPARE(batchReqs.at(1).at(3).toBool(), false);

    // Login failure on non-Shiraz LMS portal must NOT trigger Shiraz SESS SSO retry; advances to item 2
    queue->notifyBrowserDownloadFailedDetailed(QStringLiteral("Login required"), true,
                                               QStringLiteral("https://vc1.sbu.ac.ir/system/login"),
                                               QStringLiteral("Adobe Connect Login"));
    QTRY_COMPARE_WITH_TIMEOUT(batchReqs.size(), 3, 2000);
    QCOMPARE(batchReqs.at(2).at(0).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec1002/output/rec1002.zip?download=zip&session=breez_row_2"));
    QCOMPARE(batchReqs.at(2).at(3).toBool(), false);
    QCOMPARE(session.breezeSessionForHost(QStringLiteral("vc1.sbu.ac.ir")), QStringLiteral("breez_row_2"));
}

QTEST_MAIN(WebTests)
#include "WebTests.moc"
