#include <QtTest/QtTest>

#include <QAbstractSocket>
#include <QByteArray>
#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkCookie>
#include <QNetworkRequest>
#include <QProcess>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QVariantList>
#include <QVariantMap>

#include <cstdio>
#include <memory>

#include "AppSettings.h"
#include "AudioFilterChain.h"
#include "ChatModel.h"
#include "DeepFilterManager.h"
#include "DeepLinkParser.h"
#include "FfmpegLocator.h"
#include "FfmpegPlanBuilder.h"
#include "FfmpegProgressParser.h"
#include "FormatUtils.h"
#include "LibraryModel.h"
#include "LiveFlvMuxer.h"
#include "LiveFlvTagReader.h"
#include "LiveFrameDemuxer.h"
#include "LiveMediaPublisher.h"
#include "LiveRoomBootstrap.h"
#include "LiveRoomClient.h"
#include "LiveSessionRecorder.h"
#include "SrtSubtitleWriter.h"
#include "TimelineEngine.h"
#include "WebSessionManager.h"
#include "WhiteboardEngine.h"

namespace {

quint32 readBE24(const QByteArray &b, int off)
{
    return (static_cast<quint32>(static_cast<quint8>(b.at(off))) << 16)
         | (static_cast<quint32>(static_cast<quint8>(b.at(off + 1))) << 8)
         | static_cast<quint32>(static_cast<quint8>(b.at(off + 2)));
}

quint32 readBE32(const QByteArray &b, int off)
{
    return (static_cast<quint32>(static_cast<quint8>(b.at(off))) << 24)
         | (static_cast<quint32>(static_cast<quint8>(b.at(off + 1))) << 16)
         | (static_cast<quint32>(static_cast<quint8>(b.at(off + 2))) << 8)
         | static_cast<quint32>(static_cast<quint8>(b.at(off + 3)));
}

} // namespace

class LiveTests : public QObject
{
    Q_OBJECT

public:
    static void initMain()
    {
        std::setvbuf(stdout, nullptr, _IONBF, 0);
        std::setvbuf(stderr, nullptr, _IONBF, 0);
#ifdef Q_OS_WIN
        if (qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND")
            && qEnvironmentVariable("QT_QPA_PLATFORM") == QLatin1String("offscreen")) {
            QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
        }
#endif
    }

private slots:
    void initTestCase();
    void cleanupTestCase();
    void testSoSyncUserListAndRoles();
    void testChangeListOldValueAndTopLevelData();
    void testSoSyncCmdStringChat();
    void testPodDiscoveryAndChatSync();
    void testBinaryChunkReassemblyAndF0V0VGuard();
    void testLiveFlvMuxerTagFramingAndLoopback();
    void testBootstrapCapturedAndFallbackLogic();
    void testPdfHttpsUpgradeAndSecureCookieDownload();
    void testPdfZipExtractionAnd404Classification();
    void testPdfDownloadFormInterstitial();
    void testAudioFilterChainAndEscaping();
    void testBundledModelExtraction();
    void testAppSettingsVoiceEnhanceMigration();
    void testMpvFilterRuntimeErrorDetection();
    void testFfmpegPlanBuilderVoiceModes();
    void testDeepFilterManagerDownloadVerifyUninstall();
    void testDeepFilterExportPrepassPlan();
    void testBatchDownloadPlayButtonAndQueuePaths();
    void testPortalUrlsDoNotOverwriteAdobeServerUrl();
    void testOnResponderChatHistorySortingAndDedup();
    void testCameraVoipVideoDemuxAlongsideScreenshare();
    void testCameraVoipWebcamStopAndUnsubscribe();
    void testFlvTagReaderIncrementalParsing();
    void testFfmpegPublishArgBuilderAndLavfiRoundTrip();
    void testPublishRightsDetectionFromSoSync();
    void testOutboundPublishProtocolAndSelfEchoGuard();
    void testWebViewBootstrapFallbackAndHtmlConnect();
    void testAppSettingsAutoRecordLiveSessions();
    void testLiveSessionRecorderRoundTrip();
    void testLibraryCourseManagementAndRouting();
    void testLibraryPanelQmlSmoke();
    void testLibraryPanelLayoutAndMenus();
    void testFlvNativeProbeAndNestedZipOpen();
    void testDeepLinkParserEdgeCases();
    void testWhiteboardEngineParsing();
    void testChatXmlAndChatModelSync();
    void testSrtSubtitleWriterAndFfmpegProgressParser();
    void testUnicodePersianZipPathExtraction();
    void testMultiUniversityUrlAndSlugHandling();
    void testRecordingZipCookies404FallbackAndErrorClassification();

private:
    QTemporaryDir m_testConfigDir;
    bool m_prevTestMode = false;
    QSettings::Format m_prevSettingsFormat = QSettings::NativeFormat;
    QString m_prevOrg;
    QString m_prevApp;
};

void LiveTests::initTestCase()
{
    QVERIFY(m_testConfigDir.isValid());

    m_prevTestMode = QStandardPaths::isTestModeEnabled();
    m_prevSettingsFormat = QSettings::defaultFormat();
    m_prevOrg = QCoreApplication::organizationName();
    m_prevApp = QCoreApplication::applicationName();

    // Isolate Qt standard paths and QSettings completely so tests never touch real user config/data files
    QStandardPaths::setTestModeEnabled(true);
    QCoreApplication::setOrganizationName(QStringLiteral("LibreConnectTest"));
    QCoreApplication::setApplicationName(QStringLiteral("LibreConnectLiveTests"));
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_testConfigDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_testConfigDir.path());

    QSettings settings;
    settings.clear();
    settings.sync();
    QVERIFY(QDir::cleanPath(settings.fileName()).startsWith(QDir::cleanPath(m_testConfigDir.path())));
}

void LiveTests::cleanupTestCase()
{
    {
        QSettings settings;
        if (QDir::cleanPath(settings.fileName()).startsWith(QDir::cleanPath(m_testConfigDir.path()))) {
            settings.clear();
            settings.sync();
        }
    }

    if (QStandardPaths::isTestModeEnabled()) {
        const QString localBase = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
        if (!localBase.isEmpty()) {
            QDir(QDir(localBase).filePath(QStringLiteral("models"))).removeRecursively();
            QDir(QDir(localBase).filePath(QStringLiteral("plugins"))).removeRecursively();
        }
    }

    QSettings::setDefaultFormat(m_prevSettingsFormat);
    QCoreApplication::setOrganizationName(m_prevOrg);
    QCoreApplication::setApplicationName(m_prevApp);
    QStandardPaths::setTestModeEnabled(m_prevTestMode);
}

void LiveTests::testSoSyncUserListAndRoles()
{
    LiveRoomClient client;
    QList<QJsonObject> outgoing;
    client.setTestOutgoingHook([&outgoing](const QJsonObject &obj) {
        outgoing.append(obj);
    });

    // Simulate loginHandler accepted
    const QJsonObject loginMsg{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onCommand")},
        {QStringLiteral("command"), QStringLiteral("loginHandler2")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("command"), QStringLiteral("accepted")},
                {QStringLiteral("userName"), QStringLiteral("Ali")},
                {QStringLiteral("role"), QStringLiteral("viewer")},
                {QStringLiteral("userID"), 1001},
                {QStringLiteral("registerMeetingValues"), QJsonObject{
                    {QStringLiteral("name"), QStringLiteral("Math 101")}
                }}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(loginMsg).toJson()));
    QVERIFY(client.connected());
    QCOMPARE(client.roomName(), QStringLiteral("Math 101"));

    const QSet<QString> subs = client.subscribedSharedObjectsForTest();
    QVERIFY(subs.contains(QStringLiteral("public/all/userList")));
    QVERIFY(subs.contains(QStringLiteral("userList")));
    QVERIFY(subs.contains(QStringLiteral("public/all/podList")));
    QVERIFY(subs.contains(QStringLiteral("public/all/layoutList")));
    QVERIFY(subs.contains(QStringLiteral("public/all/roomInfo")));
    QVERIFY(subs.contains(QStringLiteral("public/all/streamList")));

    // 1) SOSync with soName + syncEvents array + clear + mixed name/fullName/login + role/type
    const QJsonObject userSync1{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/userList")},
        {QStringLiteral("syncEvents"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("clear")}},
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("u1")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("userID"), 10},
                    {QStringLiteral("fullName"), QStringLiteral("Dr. Rezaei")},
                    {QStringLiteral("role"), QStringLiteral("host")}
                }}
            },
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("update")},
                {QStringLiteral("key"), QStringLiteral("u2")},
                {QStringLiteral("value"), QJsonObject{
                    {QStringLiteral("userID"), 20},
                    {QStringLiteral("name"), QStringLiteral("Sara")},
                    {QStringLiteral("type"), QStringLiteral("presenter")}
                }}
            },
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("u3")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("userID"), 30},
                    {QStringLiteral("login"), QStringLiteral("reza.k")},
                    {QStringLiteral("role"), QStringLiteral("viewer")}
                }}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(userSync1).toJson()));
    QCOMPARE(client.attendees().size(), 3);
    QCOMPARE(client.attendees().at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("Dr. Rezaei"));
    QCOMPARE(client.attendees().at(0).toMap().value(QStringLiteral("role")).toString(), QStringLiteral("host"));
    QCOMPARE(client.attendees().at(1).toMap().value(QStringLiteral("role")).toString(), QStringLiteral("presenter"));

    // 2) SOSync slots object + delete
    const QJsonObject userSync2{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("userList")},
        {QStringLiteral("slots"), QJsonObject{
            {QStringLiteral("u4"), QJsonObject{
                {QStringLiteral("userID"), 40},
                {QStringLiteral("userName"), QStringLiteral("Mina")}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(userSync2).toJson()));
    QCOMPARE(client.attendees().size(), 4);

    const QJsonObject userDel{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/userList")},
        {QStringLiteral("events"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("delete")}, {QStringLiteral("name"), QStringLiteral("u3")}}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(userDel).toJson()));
    QCOMPARE(client.attendees().size(), 3);
}

void LiveTests::testChangeListOldValueAndTopLevelData()
{
    LiveRoomClient client;

    // 1) Exact vc2.shirazu.ac.ir SOSync wire shape: changeList items with {code, name, oldValue: {arg_0: {...}}}
    const QJsonObject usersSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("method"), QStringLiteral("sync")},
        {QStringLiteral("name"), QStringLiteral("presenters/all/gShell_users")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("clear")}, {QStringLiteral("name"), QString()}},
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("101")},
                {QStringLiteral("oldValue"), QJsonObject{
                    {QStringLiteral("arg_0"), QJsonObject{
                        {QStringLiteral("id"), 101},
                        {QStringLiteral("fullName"), QStringLiteral("Prof. Karimi")},
                        {QStringLiteral("name"), QStringLiteral("Prof. Karimi")},
                        {QStringLiteral("role"), QStringLiteral("owner")}
                    }}
                }}
            },
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("103")},
                {QStringLiteral("oldValue"), QJsonObject{
                    {QStringLiteral("arg_0"), QJsonObject{
                        {QStringLiteral("id"), 103},
                        {QStringLiteral("fullName"), QStringLiteral("نيما فيروزي مقام")},
                        {QStringLiteral("name"), QStringLiteral("نيما فيروزي مقام")},
                        {QStringLiteral("role"), QStringLiteral("viewer")}
                    }}
                }}
            },
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("105")},
                {QStringLiteral("oldValue"), QJsonValue::Null}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(usersSync).toJson()));
    // Must have Prof. Karimi (host) and نيما فيروزي مقام (viewer), and must NOT fall back to "105"
    QCOMPARE(client.attendees().size(), 2);
    QCOMPARE(client.attendees().at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("Prof. Karimi"));
    QCOMPARE(client.attendees().at(0).toMap().value(QStringLiteral("role")).toString(), QStringLiteral("host"));
    QCOMPARE(client.attendees().at(1).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("نيما فيروزي مقام"));
    QCOMPARE(client.attendees().at(1).toMap().value(QStringLiteral("role")).toString(), QStringLiteral("viewer"));

    // 2) Top-level data[slotKey] unwrapping
    const QJsonObject dataMapSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("presenters/all/gShell_users")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("202")}}
        }},
        {QStringLiteral("data"), QJsonObject{
            {QStringLiteral("202"), QJsonObject{
                {QStringLiteral("arg_0"), QJsonObject{
                    {QStringLiteral("userID"), 202},
                    {QStringLiteral("fullName"), QStringLiteral("Maryam")},
                    {QStringLiteral("role"), QStringLiteral("presenter")}
                }}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(dataMapSync).toJson()));
    QCOMPARE(client.attendees().size(), 3);

    // 3) presenters/all/gShell_objects with {code: "change", name: "...", oldValue: {arg_0: {...}}}
    const QJsonObject objectsSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("method"), QStringLiteral("sync")},
        {QStringLiteral("name"), QStringLiteral("presenters/all/gShell_objects")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("0")},
                {QStringLiteral("oldValue"), QJsonObject{
                    {QStringLiteral("arg_0"), QJsonObject{
                        {QStringLiteral("name"), QStringLiteral("Notes")},
                        {QStringLiteral("type"), QStringLiteral("FtTitle")}
                    }}
                }}
            },
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("FtChat1")},
                {QStringLiteral("oldValue"), QJsonObject{
                    {QStringLiteral("arg_0"), QJsonObject{
                        {QStringLiteral("name"), QStringLiteral("Chat")},
                        {QStringLiteral("type"), QStringLiteral("FtChat")},
                        {QStringLiteral("podID"), QStringLiteral("FtChat1")}
                    }}
                }}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(objectsSync).toJson()));
    QVERIFY(client.subscribedChatPodsForTest().contains(QStringLiteral("FtChat1")));
    QVERIFY(client.subscribedSharedObjectsForTest().contains(QStringLiteral("public/all/FtChat1_message")));

    // 4) Chat SOSync with oldValue.arg_0
    const QJsonObject chatArg0Sync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/FtChat1_message")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("0")},
                {QStringLiteral("oldValue"), QJsonObject{
                    {QStringLiteral("arg_0"), QJsonObject{
                        {QStringLiteral("msgID"), QStringLiteral("c1")},
                        {QStringLiteral("fromName"), QStringLiteral("نيما فيروزي مقام")},
                        {QStringLiteral("text"), QStringLiteral("سلام استاد")}
                    }}
                }}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(chatArg0Sync).toJson()));
    QCOMPARE(client.liveChatMessages().size(), 1);
    QCOMPARE(client.liveChatMessages().at(0).toMap().value(QStringLiteral("sender")).toString(), QStringLiteral("نيما فيروزي مقام"));
    QCOMPARE(client.liveChatMessages().at(0).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("سلام استاد"));
}

void LiveTests::testPodDiscoveryAndChatSync()
{
    LiveRoomClient client;
    QList<QJsonObject> outgoing;
    client.setTestOutgoingHook([&outgoing](const QJsonObject &obj) {
        outgoing.append(obj);
    });

    // Discover FtChat pod via podList SOSync
    const QJsonObject podSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/podList")},
        {QStringLiteral("syncEvents"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("chatPod42")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("type"), QStringLiteral("FtChat")},
                    {QStringLiteral("podID"), QStringLiteral("chatPod42")}
                }}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(podSync).toJson()));

    QVERIFY(client.subscribedChatPodsForTest().contains(QStringLiteral("chatPod42")));
    QVERIFY(client.subscribedSharedObjectsForTest().contains(QStringLiteral("public/all/chatPod42_message")));

    // Verify outgoing createAndConnectSharedObject & clientToServerCall(getHistory)
    bool foundSoSub = false;
    bool foundGetHistory = false;
    int getHistoryResponderId = -1;
    for (const QJsonObject &obj : outgoing) {
        if (obj.value(QStringLiteral("method")).toString() == QLatin1String("createAndConnectSharedObject")
            && obj.value(QStringLiteral("soName")).toString() == QLatin1String("public/all/chatPod42_message")) {
            foundSoSub = true;
        }
        if (obj.value(QStringLiteral("method")).toString() == QLatin1String("call")
            && obj.value(QStringLiteral("method-name")).toString() == QLatin1String("clientToServerCall")) {
            const QJsonArray params = obj.value(QStringLiteral("params")).toArray();
            if (params.size() >= 2
                && params.at(0).toString() == QLatin1String("chatPod42")
                && params.at(1).toString() == QLatin1String("getHistory")) {
                foundGetHistory = true;
                getHistoryResponderId = obj.value(QStringLiteral("responderId")).toInt(-1);
            }
        }
    }
    QVERIFY(foundSoSub);
    QVERIFY(foundGetHistory);
    QVERIFY(getHistoryResponderId > 0);

    // 1) Simulate getHistory responder result
    const QJsonObject histResp{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onResponder")},
        {QStringLiteral("responderId"), getHistoryResponderId},
        {QStringLiteral("responseType"), QStringLiteral("result")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("history"), QJsonArray{
                    QJsonObject{
                        {QStringLiteral("msgID"), QStringLiteral("m1")},
                        {QStringLiteral("fromName"), QStringLiteral("Teacher")},
                        {QStringLiteral("text"), QStringLiteral("<P>Hello class!</P>")}
                    }
                }}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(histResp).toJson()));
    QCOMPARE(client.liveChatMessages().size(), 1);
    QCOMPARE(client.liveChatMessages().at(0).toMap().value(QStringLiteral("sender")).toString(), QStringLiteral("Teacher"));
    QCOMPARE(client.liveChatMessages().at(0).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("Hello class!"));

    // 2) Simulate new message arriving via public/all/chatPod42_message SOSync (sendMessage opcode)
    const QJsonObject chatSoSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/chatPod42_message")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("sendMessage")},
                {QStringLiteral("name"), QStringLiteral("receiveMessage")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("msgID"), QStringLiteral("m2")},
                    {QStringLiteral("userName"), QStringLiteral("Student1")},
                    {QStringLiteral("message"), QStringLiteral("Salam")}
                }}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(chatSoSync).toJson()));
    QCOMPARE(client.liveChatMessages().size(), 2);
    QCOMPARE(client.liveChatMessages().at(1).toMap().value(QStringLiteral("sender")).toString(), QStringLiteral("Student1"));
    QCOMPARE(client.liveChatMessages().at(1).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("Salam"));
}

void LiveTests::testLiveFlvMuxerTagFramingAndLoopback()
{
    // 1) Pure 13-byte FLV header checks (A+V 0x05, audio-only 0x04, video-only 0x01)
    const QByteArray hdr = LibreConnect::LiveFlvMuxer::flvHeader();
    QCOMPARE(hdr.size(), 13);
    QCOMPARE(hdr, QByteArrayLiteral("FLV\x01\x05\x00\x00\x00\x09\x00\x00\x00\x00"));
    QCOMPARE(LibreConnect::LiveFlvMuxer::flvHeader(true, false),
             QByteArrayLiteral("FLV\x01\x04\x00\x00\x00\x09\x00\x00\x00\x00"));
    QCOMPARE(LibreConnect::LiveFlvMuxer::flvHeader(false, true),
             QByteArrayLiteral("FLV\x01\x01\x00\x00\x00\x09\x00\x00\x00\x00"));

    // 2) Pure tag framing check (with TimestampExtended > 24-bit)
    const QByteArray audioPayload = QByteArrayLiteral("\x62\x01\x02\x03");
    const quint32 ts = 0x01020304U;
    const QByteArray audioTag = LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, ts, audioPayload);
    QCOMPARE(audioTag.size(), 11 + audioPayload.size() + 4);
    QCOMPARE(static_cast<quint8>(audioTag.at(0)), static_cast<quint8>(0x08));
    QCOMPARE(readBE24(audioTag, 1), static_cast<quint32>(audioPayload.size()));
    QCOMPARE(readBE24(audioTag, 4), static_cast<quint32>(0x020304U));
    QCOMPARE(static_cast<quint8>(audioTag.at(7)), static_cast<quint8>(0x01));
    QCOMPARE(readBE24(audioTag, 8), static_cast<quint32>(0)); // StreamID = 0
    QCOMPARE(audioTag.mid(11, audioPayload.size()), audioPayload);
    QCOMPARE(readBE32(audioTag, 11 + audioPayload.size()), static_cast<quint32>(11 + audioPayload.size()));

    // 3) Loopback HTTP streaming test (audio-only stream -> 0x04 FLV header)
    LibreConnect::LiveFlvMuxer muxer(QStringLiteral("public/v1/cameraVoip_0"), true, false);
    QVERIFY(muxer.start());
    QVERIFY(muxer.isListening());
    QVERIFY(muxer.port() > 0);

    QTcpSocket client;
    client.connectToHost(QHostAddress::LocalHost, muxer.port());
    QVERIFY(client.waitForConnected(2000));
    client.write("GET /live.flv HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    client.flush();

    QByteArray received;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 2000 && !received.contains("FLV\x01\x04")) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (client.bytesAvailable() > 0) {
            received.append(client.readAll());
        }
    }
    QVERIFY(received.contains("\r\n\r\nFLV\x01\x04"));

    const QByteArray audioFrame = QByteArrayLiteral("\x62\x01\x02\x03\x04\x05");
    muxer.pushMediaTag(0x08, 1000, audioFrame);
    muxer.pushMediaTag(0x08, 1033, QByteArrayLiteral("\x62\x06\x07\x08\x09\x0A"));

    const qsizetype flvStart = received.indexOf("FLV\x01\x04");
    timer.restart();
    while (timer.elapsed() < 2000 && (received.size() - flvStart) < (13 + 21 + 21)) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (client.bytesAvailable() > 0) {
            received.append(client.readAll());
        }
    }

    const QByteArray flvStream = received.mid(flvStart);
    QCOMPARE(flvStream.left(13), LibreConnect::LiveFlvMuxer::flvHeader(true, false));
    // First pushed tag normalized to timestamp 0
    QCOMPARE(static_cast<quint8>(flvStream.at(13)), static_cast<quint8>(0x08));
    QCOMPARE(readBE24(flvStream, 14), static_cast<quint32>(audioFrame.size()));
    QCOMPARE(readBE24(flvStream, 17), static_cast<quint32>(0));
    // Second pushed tag normalized to timestamp 33ms
    const int tag2Off = 13 + 11 + audioFrame.size() + 4;
    QCOMPARE(static_cast<quint8>(flvStream.at(tag2Off)), static_cast<quint8>(0x08));
    QCOMPARE(readBE24(flvStream, tag2Off + 4), static_cast<quint32>(33));

    muxer.stop();
    QVERIFY(!muxer.isListening());

    // 4) Video-only loopback check -> 0x01 FLV header
    LibreConnect::LiveFlvMuxer videoMuxer(QStringLiteral("public/v1/screenshare_0"), false, true);
    QVERIFY(videoMuxer.start());
    QTcpSocket vclient;
    vclient.connectToHost(QHostAddress::LocalHost, videoMuxer.port());
    QVERIFY(vclient.waitForConnected(2000));
    vclient.write("GET /live.flv HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    vclient.flush();
    QByteArray vreceived;
    timer.restart();
    while (timer.elapsed() < 2000 && !vreceived.contains("FLV\x01\x01")) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (vclient.bytesAvailable() > 0) {
            vreceived.append(vclient.readAll());
        }
    }
    QVERIFY(vreceived.contains("\r\n\r\nFLV\x01\x01"));
    videoMuxer.stop();
}

void LiveTests::testBootstrapCapturedAndFallbackLogic()
{
    // 1) Captured rawSwfParam
    QVariantMap cap1;
    cap1.insert(QStringLiteral("rawSwfParam"),
                QStringLiteral("swfUrl=https%3A%2F%2Fvc2.shirazu.ac.ir%2Fcommon%2Fshell.swf%3Fticket%3Dabcdef1234567890%26appInstance%3D7%2F53390544%2F%26connector_proto%3Dwss%3A1443"));
    cap1.insert(QStringLiteral("originUrl"), QStringLiteral("https://vc2.shirazu.ac.ir"));
    cap1.insert(QStringLiteral("host"), QStringLiteral("vc2.shirazu.ac.ir"));
    const auto info1 = LibreConnect::LiveRoomBootstrap::fromCapturedMap(cap1);
    QVERIFY(info1.valid);
    QCOMPARE(info1.ticket, QStringLiteral("abcdef1234567890"));
    QCOMPARE(info1.wsUrl, QStringLiteral("wss://vc2.shirazu.ac.ir:1443/"));
    QVERIFY(info1.rtmpUrl.contains(QStringLiteral("meetingas3app/7/53390544/")));

    // 2) Captured wsConnectionURI + ticket + appInstance (without rawSwfParam/rtmpUrl)
    QVariantMap cap2;
    cap2.insert(QStringLiteral("wsConnectionURI"), QStringLiteral("wss://vc2.shirazu.ac.ir:1443"));
    cap2.insert(QStringLiteral("ticket"), QStringLiteral("xyz9876543210fed"));
    cap2.insert(QStringLiteral("appInstance"), QStringLiteral("7/99887766/"));
    cap2.insert(QStringLiteral("host"), QStringLiteral("vc2.shirazu.ac.ir"));
    const auto info2 = LibreConnect::LiveRoomBootstrap::fromCapturedMap(cap2);
    QVERIFY(info2.valid);
    QCOMPARE(info2.wsUrl, QStringLiteral("wss://vc2.shirazu.ac.ir:1443/"));
    QCOMPARE(info2.rtmpUrl, QStringLiteral("rtmp://vc2.shirazu.ac.ir:1935/?rtmp://localhost:8506/meetingas3app/7/99887766/"));

    // 3) Incomplete map must return false in connectWithBootstrap so QML falls back cleanly
    QVariantMap incomplete;
    incomplete.insert(QStringLiteral("wsUrl"), QStringLiteral("wss://vc2.shirazu.ac.ir:1443/"));
    LiveRoomClient client;
    QVERIFY(!client.connectWithBootstrap(incomplete));
    QVERIFY(client.lastError().isEmpty());

    // 4) Login page detection flag in parseHtmlBootstrap
    const auto loginInfo = LibreConnect::LiveRoomBootstrap::parseHtmlBootstrap(
        QStringLiteral("<html><head><title>Adobe Connect Login</title></head><body></body></html>"),
        QStringLiteral("https://vc2.shirazu.ac.ir"),
        QStringLiteral("vc2.shirazu.ac.ir"),
        QStringLiteral("https://vc2.shirazu.ac.ir/system/login"));
    QVERIFY(!loginInfo.valid);
    QVERIFY(loginInfo.loginPageDetected);
}

void LiveTests::testSoSyncCmdStringChat()
{
    LiveRoomClient client;

    // Exact vc2.shirazu.ac.ir SOSync cmdString + params chat message on public/all/2_message (no changeList)
    const QJsonObject cmdChat1{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("method"), QStringLiteral("sync")},
        {QStringLiteral("name"), QStringLiteral("public/all/2_message")},
        {QStringLiteral("cmdString"), QStringLiteral("message")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("msgID"), QStringLiteral("cmd_1")},
                {QStringLiteral("fromName"), QStringLiteral("استاد محمدی")},
                {QStringLiteral("text"), QStringLiteral("خوش آمدید")}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(cmdChat1).toJson()));
    QCOMPARE(client.liveChatMessages().size(), 1);
    QCOMPARE(client.liveChatMessages().at(0).toMap().value(QStringLiteral("sender")).toString(), QStringLiteral("استاد محمدی"));
    QCOMPARE(client.liveChatMessages().at(0).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("خوش آمدید"));

    // Array params variant
    const QJsonObject cmdChat2{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("method"), QStringLiteral("sync")},
        {QStringLiteral("name"), QStringLiteral("public/all/2_message")},
        {QStringLiteral("cmdString"), QStringLiteral("receiveMessage")},
        {QStringLiteral("params"), QJsonArray{
            QJsonObject{
                {QStringLiteral("msgID"), QStringLiteral("cmd_2")},
                {QStringLiteral("userName"), QStringLiteral("Sara")},
                {QStringLiteral("msg"), QStringLiteral("Hello")}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(cmdChat2).toJson()));
    QCOMPARE(client.liveChatMessages().size(), 2);
    QCOMPARE(client.liveChatMessages().at(1).toMap().value(QStringLiteral("sender")).toString(), QStringLiteral("Sara"));
}

void LiveTests::testBinaryChunkReassemblyAndF0V0VGuard()
{
    auto buildWsFrame = [](std::uint8_t frameType, quint32 ts, const QByteArray &nsId, const QByteArray &payload) {
        QByteArray out;
        out.append(static_cast<char>(frameType));
        out.append(static_cast<char>((ts >> 24) & 0xFF));
        out.append(static_cast<char>((ts >> 16) & 0xFF));
        out.append(static_cast<char>((ts >> 8) & 0xFF));
        out.append(static_cast<char>(ts & 0xFF));
        const quint32 idLen = static_cast<quint32>(nsId.size());
        out.append(static_cast<char>((idLen >> 24) & 0xFF));
        out.append(static_cast<char>((idLen >> 16) & 0xFF));
        out.append(static_cast<char>((idLen >> 8) & 0xFF));
        out.append(static_cast<char>(idLen & 0xFF));
        out.append(nsId);
        out.append(payload);
        return out;
    };

    LiveRoomClient client;
    // Register screenshare_10 (nsID_0) and cameraVoip_0 (nsID_1)
    const QJsonObject streamSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/streamList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/screenshare_10")}},
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_0")}}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(streamSync).toJson()));

    // 1) Feed chunked F0V0V screenshare frames (remainingChunks: 0x0002 -> 0x0001 -> 0x0000)
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 100, "nsID_0", QByteArrayLiteral("\x00\x02\x14\x00\x44\x46\x30\x56\x30\x56")));
    QVERIFY(client.unsupportedVideoNotice().isEmpty());
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 100, "nsID_0", QByteArrayLiteral("\x00\x01\xAA\xBB\xCC")));
    QVERIFY(client.unsupportedVideoNotice().isEmpty());
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 100, "nsID_0", QByteArrayLiteral("\x00\x00\xDD\xEE\xFF")));
    // Must reject F0V0V from LiveFlvMuxer and populate unsupportedVideoNotice
    QVERIFY(client.liveVideoUrl().isEmpty());
    QVERIFY(!client.unsupportedVideoNotice().isEmpty());

    // 2) Feed valid chunked FLV AVC sequence header (0x0001 -> 0x0000)
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 200, "nsID_0", QByteArrayLiteral("\x00\x01\x17\x00\x00\x00")));
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 200, "nsID_0", QByteArrayLiteral("\x00\x00\x00\x01\x42\x00\x1E")));
    QVERIFY(!client.liveVideoUrl().isEmpty());
    QVERIFY(client.unsupportedVideoNotice().isEmpty());

    // 3) Feed valid FLV Nellymoser audio frame on nsID_1
    client.ingestBinaryMessageForTest(buildWsFrame(0x08, 250, "nsID_1", QByteArrayLiteral("\x62\x01\x02\x03\x04")));
    QCOMPARE(client.liveAudioUrls().size(), 1);
    QVERIFY(client.liveAudioUrls().at(0).startsWith(QStringLiteral("http://127.0.0.1:")));
}

void LiveTests::testPdfHttpsUpgradeAndSecureCookieDownload()
{
    // 1) http:// server URL & http:// downloadUrl must upgrade to https:// for non-loopback hosts
    QString err;
    const QUrl u1 = WebSessionManager::resolvePdfDownloadUrl(
        QStringLiteral("http://vc2.shirazu.ac.ir/"),
        QStringLiteral("/_a7/p123/source/slides.pdf"),
        &err);
    QVERIFY2(u1.isValid(), qPrintable(err));
    QCOMPARE(u1.toString(), QStringLiteral("https://vc2.shirazu.ac.ir/_a7/p123/source/slides.pdf"));

    const QUrl u2 = WebSessionManager::resolvePdfDownloadUrl(
        QStringLiteral("https://vc2.shirazu.ac.ir"),
        QStringLiteral("http://vc2.shirazu.ac.ir/_a7/p123/source/slides.pdf"),
        &err);
    QVERIFY2(u2.isValid(), qPrintable(err));
    QCOMPARE(u2.toString(), QStringLiteral("https://vc2.shirazu.ac.ir/_a7/p123/source/slides.pdf"));

    // Cross-host SSRF rejection
    const QUrl blocked = WebSessionManager::resolvePdfDownloadUrl(
        QStringLiteral("https://vc2.shirazu.ac.ir"),
        QStringLiteral("https://evil.example/slides.pdf"),
        &err);
    QVERIFY(!blocked.isValid());

    // 2) Secure BREEZESESSION cookie stored on https://vc2.shirazu.ac.ir is attached to request
    WebSessionManager session;
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    session.setDownloadsDir(tmpDir.path());

    QNetworkCookie secCookie(QByteArrayLiteral("BREEZESESSION"), QByteArrayLiteral("breez_secure_abc"));
    secCookie.setDomain(QStringLiteral("vc2.shirazu.ac.ir"));
    secCookie.setPath(QStringLiteral("/"));
    secCookie.setSecure(true);
    secCookie.setHttpOnly(true);
    session.injectCookieForTest(secCookie);

    const QNetworkRequest req = session.buildPdfRequest(u1, QStringLiteral("vc2.shirazu.ac.ir"));
    QVERIFY(req.rawHeader("Cookie").contains("BREEZESESSION=breez_secure_abc"));
    QCOMPARE(req.rawHeader("Referer"), QByteArrayLiteral("https://vc2.shirazu.ac.ir/"));

    // 3) Loopback end-to-end test: HTML login response on attempt 1 -> automatic ?session= retry -> %PDF- saved
    QNetworkCookie localCookie(QByteArrayLiteral("BREEZESESSION"), QByteArrayLiteral("loopback_sess"));
    localCookie.setDomain(QStringLiteral("127.0.0.1"));
    localCookie.setPath(QStringLiteral("/"));
    session.injectCookieForTest(localCookie);

    QTcpServer srv;
    QVERIFY(srv.listen(QHostAddress::LocalHost, 0));
    QStringList seenRequests;
    QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, &seenRequests]() {
        while (srv.hasPendingConnections()) {
            QTcpSocket *sock = srv.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &seenRequests]() {
                const QByteArray raw = sock->readAll();
                seenRequests.append(QString::fromUtf8(raw));
                const qsizetype lineEnd = raw.indexOf("\r\n");
                const QByteArray firstLine = lineEnd > 0 ? raw.left(lineEnd) : raw;
                if (firstLine.contains("session=loopback_sess")) {
                    const QByteArray pdf = QByteArrayLiteral("%PDF-1.4\n%LibreConnectTest\n");
                    const QByteArray resp =
                        "HTTP/1.1 200 OK\r\nContent-Type: application/pdf\r\nContent-Length: "
                        + QByteArray::number(pdf.size())
                        + "\r\nConnection: close\r\n\r\n" + pdf;
                    sock->write(resp);
                } else {
                    const QByteArray html = QByteArrayLiteral("<html><title>Adobe Connect Login</title></html>");
                    const QByteArray resp =
                        "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nContent-Length: "
                        + QByteArray::number(html.size())
                        + "\r\nConnection: close\r\n\r\n" + html;
                    sock->write(resp);
                }
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    QSignalSpy completedSpy(&session, &WebSessionManager::pdfDownloadCompleted);
    const QString localServerUrl = QStringLiteral("http://127.0.0.1:%1").arg(srv.serverPort());
    session.downloadPdfFromServer(localServerUrl, QStringLiteral("/_a7/p1/source/lec1.pdf"), QStringLiteral("lec1.pdf"), 42);

    QVERIFY(completedSpy.wait(4000));
    QCOMPARE(completedSpy.count(), 1);
    QCOMPARE(seenRequests.size(), 2);
    QVERIFY2(seenRequests.at(0).contains(QStringLiteral("Cookie: BREEZESESSION=loopback_sess"), Qt::CaseInsensitive),
             qPrintable(seenRequests.at(0)));
    QVERIFY(seenRequests.at(1).contains(QStringLiteral("session=loopback_sess")));

    const QString savedPath = completedSpy.at(0).at(0).toString();
    QCOMPARE(completedSpy.at(0).at(1).toInt(), 42);
    QFile savedFile(savedPath);
    QVERIFY(savedFile.open(QIODevice::ReadOnly));
    QVERIFY(savedFile.readAll().startsWith("%PDF-1.4"));
}

namespace {

quint32 crc32Ieee(const QByteArray &data)
{
    quint32 crc = 0xFFFFFFFFU;
    for (unsigned char b : data) {
        crc ^= b;
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

void appendLE16(QByteArray &out, quint16 v)
{
    out.append(static_cast<char>(v & 0xFF));
    out.append(static_cast<char>((v >> 8) & 0xFF));
}

void appendLE32(QByteArray &out, quint32 v)
{
    out.append(static_cast<char>(v & 0xFF));
    out.append(static_cast<char>((v >> 8) & 0xFF));
    out.append(static_cast<char>((v >> 16) & 0xFF));
    out.append(static_cast<char>((v >> 24) & 0xFF));
}

QByteArray makeStoredZip(const QList<QPair<QByteArray, QByteArray>> &entries)
{
    struct CdEntry {
        QByteArray name;
        quint32 crc = 0;
        quint32 size = 0;
        quint32 localOffset = 0;
    };

    QByteArray out;
    QList<CdEntry> cdEntries;
    cdEntries.reserve(entries.size());

    for (const auto &entry : entries) {
        const QByteArray &name = entry.first;
        const QByteArray &content = entry.second;
        const quint32 crc = crc32Ieee(content);
        const quint32 sz = static_cast<quint32>(content.size());
        const quint16 nameLen = static_cast<quint16>(name.size());
        const quint32 localOffset = static_cast<quint32>(out.size());

        appendLE32(out, 0x04034B50U);
        appendLE16(out, 20);
        appendLE16(out, 0);
        appendLE16(out, 0); // stored
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE32(out, crc);
        appendLE32(out, sz);
        appendLE32(out, sz);
        appendLE16(out, nameLen);
        appendLE16(out, 0);
        out.append(name);
        out.append(content);

        cdEntries.push_back({name, crc, sz, localOffset});
    }

    const quint32 cdOffset = static_cast<quint32>(out.size());
    for (const auto &cd : cdEntries) {
        const quint16 nameLen = static_cast<quint16>(cd.name.size());
        appendLE32(out, 0x02014B50U);
        appendLE16(out, 20);
        appendLE16(out, 20);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE32(out, cd.crc);
        appendLE32(out, cd.size);
        appendLE32(out, cd.size);
        appendLE16(out, nameLen);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE32(out, 0);
        appendLE32(out, cd.localOffset);
        out.append(cd.name);
    }

    const quint32 cdSize = static_cast<quint32>(out.size()) - cdOffset;
    appendLE32(out, 0x06054B50U);
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE16(out, static_cast<quint16>(cdEntries.size()));
    appendLE16(out, static_cast<quint16>(cdEntries.size()));
    appendLE32(out, cdSize);
    appendLE32(out, cdOffset);
    appendLE16(out, 0);
    return out;
}

QByteArray makeSingleFileStoredZip(const QByteArray &fileName, const QByteArray &content)
{
    return makeStoredZip({{fileName, content}});
}

} // namespace

void LiveTests::testPdfZipExtractionAnd404Classification()
{
    // 1) Pure PK\x03\x04 ZIP-wrapped PDF extraction check
    const QByteArray fakePdf = QByteArrayLiteral("%PDF-1.4\n1 0 obj\n<<>>\nendobj\n");
    const QByteArray zipBytes = makeSingleFileStoredZip(QByteArrayLiteral("Elec1.1.pdf"), fakePdf);
    QByteArray extractedPdf;
    QVERIFY(WebSessionManager::extractPdfFromZipBytes(zipBytes, extractedPdf));
    QCOMPARE(extractedPdf, fakePdf);

    // 2) Loopback server returning HTTP 404 -> error message must mention 404, NOT login page
    WebSessionManager session;
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    session.setDownloadsDir(tmpDir.path());

    QTcpServer srv404;
    QVERIFY(srv404.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&srv404, &QTcpServer::newConnection, &srv404, [&srv404]() {
        while (srv404.hasPendingConnections()) {
            QTcpSocket *sock = srv404.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock]() {
                sock->readAll();
                const QByteArray body = QByteArrayLiteral("<html><body>404 Not Found</body></html>");
                const QByteArray resp =
                    "HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\nContent-Length: "
                    + QByteArray::number(body.size())
                    + "\r\nConnection: close\r\n\r\n" + body;
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    QSignalSpy errSpy(&session, &WebSessionManager::lastErrorChanged);
    const QString url404 = QStringLiteral("http://127.0.0.1:%1").arg(srv404.serverPort());
    session.downloadPdfFromServer(url404, QStringLiteral("/_a7/p1/source/Elec1.1.pdf"), QStringLiteral("Elec1.1.pdf"), 7);

    QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
    QVERIFY(session.lastError().contains(QStringLiteral("۴۰۴")) || session.lastError().contains(QStringLiteral("404")));
    QVERIFY(!session.lastError().contains(QStringLiteral("صفحهٔ ورود")));

    // 3) Loopback server returning ZIP-wrapped PDF -> extracts and emits pdfDownloadCompleted
    QTcpServer srvZip;
    QVERIFY(srvZip.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&srvZip, &QTcpServer::newConnection, &srvZip, [&srvZip, zipBytes]() {
        while (srvZip.hasPendingConnections()) {
            QTcpSocket *sock = srvZip.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, zipBytes]() {
                sock->readAll();
                const QByteArray resp =
                    "HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\nContent-Length: "
                    + QByteArray::number(zipBytes.size())
                    + "\r\nConnection: close\r\n\r\n" + zipBytes;
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    QSignalSpy okSpy(&session, &WebSessionManager::pdfDownloadCompleted);
    const QString urlZip = QStringLiteral("http://127.0.0.1:%1").arg(srvZip.serverPort());
    session.downloadPdfFromServer(urlZip, QStringLiteral("/_a7/p1/source/Elec1.1.pdf"), QStringLiteral("Elec1.1.pdf"), 8);
    QVERIFY(okSpy.wait(4000));
    QCOMPARE(okSpy.count(), 1);
    QFile outPdf(okSpy.at(0).at(0).toString());
    QVERIFY(outPdf.open(QIODevice::ReadOnly));
    QCOMPARE(outPdf.readAll(), fakePdf);

    // 4) Loopback server returning 32KB "<title>Adobe Connect Central Login</title>" -> classified as login page
    QTcpServer srvLogin;
    QVERIFY(srvLogin.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&srvLogin, &QTcpServer::newConnection, &srvLogin, [&srvLogin]() {
        while (srvLogin.hasPendingConnections()) {
            QTcpSocket *sock = srvLogin.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock]() {
                sock->readAll();
                const QByteArray body = QByteArrayLiteral("<html><head><title>Adobe Connect Central Login</title></head><body>")
                    + QByteArray(8192, ' ') + QByteArrayLiteral("</body></html>");
                const QByteArray resp =
                    "HTTP/1.1 200 OK\r\nContent-Type: text/html;charset=UTF-8\r\nContent-Length: "
                    + QByteArray::number(body.size())
                    + "\r\nConnection: close\r\n\r\n" + body;
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    QSignalSpy loginSpy(&session, &WebSessionManager::pdfDownloadNeedsLogin);
    const QString urlLogin = QStringLiteral("http://127.0.0.1:%1").arg(srvLogin.serverPort());
    session.downloadPdfFromServer(urlLogin, QStringLiteral("/_a7/p1/source/Elec1.1.pdf"), QStringLiteral("Elec1.1.pdf"), 9);
    QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
    QCOMPARE(loginSpy.count(), 1);
    QVERIFY(session.lastError().contains(QStringLiteral("صفحهٔ ورود")));

    // 5) With WebEngine PDF bridge ready, auth-gated HTTP response delegates to webEnginePdfRequested
    WebSessionManager bridgedSession;
    bridgedSession.setDownloadsDir(tmpDir.path());
    bridgedSession.setWebEnginePdfBridgeReady(true);
    QSignalSpy bridgeSpy(&bridgedSession, &WebSessionManager::webEnginePdfRequested);
    QSignalSpy bridgeLoginSpy(&bridgedSession, &WebSessionManager::pdfDownloadNeedsLogin);
    bridgedSession.downloadPdfFromServer(urlLogin, QStringLiteral("/_a7/p1/source/Elec1.1.pdf"), QStringLiteral("Elec1.1.pdf"), 10);
    QVERIFY(bridgeSpy.wait(4000));
    QCOMPARE(bridgeSpy.count(), 1);
    const int reqSerial = bridgeSpy.at(0).at(1).toInt();
    bridgedSession.notifyWebEnginePdfPageLoaded(
        reqSerial,
        QUrl(QStringLiteral("https://vc2.shirazu.ac.ir/system/login")),
        QStringLiteral("Adobe Connect Central Login"),
        QStringLiteral("Login form"));
    QCOMPARE(bridgeLoginSpy.count(), 1);
    QVERIFY(!bridgedSession.downloading());
}

void LiveTests::testPdfDownloadFormInterstitial()
{
    const QByteArray fakePdf = QByteArrayLiteral("%PDF-1.4\n%InterstitialFollow\n");
    const QByteArray zipWrappedPdf = makeSingleFileStoredZip(QByteArrayLiteral("Elec1 s11.pdf"), fakePdf);

    WebSessionManager session;
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    session.setDownloadsDir(tmpDir.path());

    QNetworkCookie ck(QByteArrayLiteral("BREEZESESSION"), QByteArrayLiteral("sess_form_test"));
    ck.setDomain(QStringLiteral("127.0.0.1"));
    ck.setPath(QStringLiteral("/"));
    session.injectCookieForTest(ck);

    // 1) POST downloadForm with hidden input -> returns ZIP-wrapped PDF
    QTcpServer srvPost;
    QVERIFY(srvPost.listen(QHostAddress::LocalHost, 0));
    QStringList postReqs;
    QObject::connect(&srvPost, &QTcpServer::newConnection, &srvPost, [&srvPost, &postReqs, zipWrappedPdf]() {
        while (srvPost.hasPendingConnections()) {
            QTcpSocket *sock = srvPost.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &postReqs, zipWrappedPdf]() {
                const QByteArray raw = sock->readAll();
                postReqs.append(QString::fromUtf8(raw));
                if (raw.startsWith("POST /_a7/pkd3fgpo4p79/source/Elec1%20s11.pdf?download=true")) {
                    QVERIFY(raw.contains("token=xyz123"));
                    const QByteArray resp =
                        "HTTP/1.1 200 OK\r\nContent-Type: application/zip\r\nContent-Length: "
                        + QByteArray::number(zipWrappedPdf.size())
                        + "\r\nConnection: close\r\n\r\n" + zipWrappedPdf;
                    sock->write(resp);
                } else {
                    const QByteArray html = QByteArrayLiteral(
                        "<html><head><title>Adobe Connect File Share</title></head>"
                        "<body onload=\"document.forms['downloadForm'].submit();\">"
                        "<form name=\"downloadForm\" method=\"post\" action=\"/_a7/pkd3fgpo4p79/source/Elec1%20s11.pdf?download=true\">"
                        "<input type=\"hidden\" name=\"token\" value=\"xyz123\">"
                        "</form></body></html>");
                    const QByteArray resp =
                        "HTTP/1.1 200 OK\r\nContent-Type: text/html;charset=UTF-8\r\nContent-Length: "
                        + QByteArray::number(html.size())
                        + "\r\nConnection: close\r\n\r\n" + html;
                    sock->write(resp);
                }
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    QSignalSpy okSpy1(&session, &WebSessionManager::pdfDownloadCompleted);
    const QString url1 = QStringLiteral("http://127.0.0.1:%1").arg(srvPost.serverPort());
    session.downloadPdfFromServer(
        url1,
        QStringLiteral("/system/download?download-url=/_a7/pkd3fgpo4p79/source/&name=Elec1+s11.pdf"),
        QStringLiteral("Elec1 s11.pdf"),
        11);
    QVERIFY(okSpy1.wait(4000));
    QCOMPARE(okSpy1.count(), 1);
    QCOMPARE(postReqs.size(), 2);
    {
        QFile f1(okSpy1.at(0).at(0).toString());
        QVERIFY(f1.open(QIODevice::ReadOnly));
        QCOMPARE(f1.readAll(), fakePdf);
    }

    // 2) downloadForm with empty action -> fallback constructs /_a7/pkd3fgpo4p79/source/Elec1%20s11.pdf?download=true
    QTcpServer srvFallback;
    QVERIFY(srvFallback.listen(QHostAddress::LocalHost, 0));
    QStringList fbReqs;
    QObject::connect(&srvFallback, &QTcpServer::newConnection, &srvFallback, [&srvFallback, &fbReqs, fakePdf]() {
        while (srvFallback.hasPendingConnections()) {
            QTcpSocket *sock = srvFallback.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::disconnected, sock, &QObject::deleteLater);
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &fbReqs, fakePdf]() {
                const QByteArray raw = sock->readAll();
                fbReqs.append(QString::fromUtf8(raw));
                if (raw.startsWith("GET /_a7/pkd3fgpo4p79/source/Elec1%20s11.pdf?download=true")) {
                    const QByteArray resp =
                        "HTTP/1.1 200 OK\r\nContent-Type: application/pdf\r\nContent-Length: "
                        + QByteArray::number(fakePdf.size())
                        + "\r\nConnection: close\r\n\r\n" + fakePdf;
                    sock->write(resp);
                } else {
                    const QByteArray html = QByteArrayLiteral(
                        "<html><head><title>Adobe Connect File Share</title></head>"
                        "<body><form name=\"downloadForm\" action=\"\"></form></body></html>");
                    const QByteArray resp =
                        "HTTP/1.1 200 OK\r\nContent-Type: text/html;charset=UTF-8\r\nContent-Length: "
                        + QByteArray::number(html.size())
                        + "\r\nConnection: close\r\n\r\n" + html;
                    sock->write(resp);
                }
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    QSignalSpy okSpy2(&session, &WebSessionManager::pdfDownloadCompleted);
    const QString url2 = QStringLiteral("http://127.0.0.1:%1").arg(srvFallback.serverPort());
    session.downloadPdfFromServer(
        url2,
        QStringLiteral("/system/download?download-url=/_a7/pkd3fgpo4p79/source/&name=Elec1+s11.pdf"),
        QStringLiteral("Elec1 s11.pdf"),
        12);
    QVERIFY2(okSpy2.wait(4000),
             qPrintable(QStringLiteral("fbReqs=%1 err=%2").arg(fbReqs.join(QStringLiteral(" | ")), session.lastError())));
    QCOMPARE(okSpy2.count(), 1);
    QCOMPARE(fbReqs.size(), 2);
    QVERIFY(fbReqs.at(1).startsWith(QStringLiteral("GET /_a7/pkd3fgpo4p79/source/Elec1%20s11.pdf?download=true")));
}

void LiveTests::testAudioFilterChainAndEscaping()
{
    using namespace LibreConnect;

    QCOMPARE(clampVoiceEnhanceMode(-5), VoiceEnhanceMode::Off);
    QCOMPARE(clampVoiceEnhanceMode(1), VoiceEnhanceMode::Clear);
    QCOMPARE(clampVoiceEnhanceMode(99), VoiceEnhanceMode::Studio);

    // Cross-platform 2-level avfilter path escaping (Windows drive colon, space, apostrophe, brackets)
    const QString winPath = QStringLiteral(R"(C:\Users\Ali's [Lab]\AppData\Local\LibreConnect\bd.rnnn)");
    const QString escaped = escapeAvFilterPath(winPath);
    QVERIFY(!escaped.contains(QStringLiteral(R"(\Users)")));
    QVERIFY(escaped.contains(QStringLiteral(R"(C\\\:/Users/)")));
    QVERIFY(escaped.contains(QStringLiteral(R"(Ali\\\'s\ \\\[Lab\\\])")));

    // Off -> empty chain
    AudioFilterOptions offOpts;
    offOpts.mode = VoiceEnhanceMode::Off;
    const AudioFilterResult offRes = buildVoiceFilterChain(offOpts);
    QVERIFY(offRes.filterExpression.isEmpty());
    QCOMPARE(offRes.activeBackend, StudioBackend::None);

    // Clear -> highpass=100, lowpass=7500, clarity EQ, acompressor, capped dynaudnorm (m=4:r=0.5), alimiter
    AudioFilterOptions clearOpts;
    clearOpts.mode = VoiceEnhanceMode::Clear;
    const AudioFilterResult clearPlay = buildVoiceFilterChain(clearOpts);
    QVERIFY(clearPlay.filterExpression.startsWith(QStringLiteral("highpass=f=100,lowpass=f=7500,")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("equalizer=f=300:t=q:w=1.2:g=-3")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("equalizer=f=3000:t=q:w=1.2:g=3.5")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("acompressor=threshold=-20dB:ratio=3:attack=15:release=150")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("dynaudnorm=f=150:g=13:m=4:r=0.5:p=0.92")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("alimiter=limit=0.95")));
    QVERIFY(!clearPlay.filterExpression.contains(QStringLiteral("loudnorm")));

    clearOpts.forExport = true;
    const AudioFilterResult clearExport = buildVoiceFilterChain(clearOpts);
    QVERIFY(clearExport.filterExpression.endsWith(QStringLiteral(",loudnorm=I=-16:TP=-1.5:LRA=11")));

    // Studio with missing model -> automatic afftdn fallback, highpass=100 before, lowpass=10000 after
    AudioFilterOptions studioMissing;
    studioMissing.mode = VoiceEnhanceMode::Studio;
    studioMissing.rnnModelPath = QStringLiteral("/nonexistent/bd.rnnn");
    const AudioFilterResult fb1 = buildVoiceFilterChain(studioMissing);
    QCOMPARE(fb1.activeBackend, StudioBackend::SpectralAfftdn);
    QVERIFY(fb1.filterExpression.startsWith(QStringLiteral("highpass=f=100,afftdn=nr=12:nf=-35:tn=1,lowpass=f=10000,")));
    QVERIFY(fb1.filterExpression.contains(QStringLiteral("dynaudnorm=f=150:g=13:m=4:r=0.5:p=0.92")));
    QVERIFY(!fb1.filterExpression.contains(QStringLiteral("lowpass=f=7500")));

    // Studio with real extracted bd.rnnn -> no lowpass=7500 before arnndn; gentle lowpass=10000 after arnndn
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString extracted = ensureBundledRnnoiseModel(tmpDir.path());
    QVERIFY(isValidRnnoiseModelFile(extracted));

    AudioFilterOptions studioOk;
    studioOk.mode = VoiceEnhanceMode::Studio;
    studioOk.rnnModelPath = extracted;
    const AudioFilterResult stOk = buildVoiceFilterChain(studioOk);
    QCOMPARE(stOk.activeBackend, StudioBackend::NeuralArnndn);
    QVERIFY(stOk.filterExpression.startsWith(QStringLiteral("highpass=f=100,aresample=48000,arnndn=m=")));
    QVERIFY(stOk.filterExpression.contains(QStringLiteral(":mix=0.82,lowpass=f=10000,")));
    QVERIFY(stOk.filterExpression.contains(QStringLiteral("dynaudnorm=f=150:g=13:m=4:r=0.5:p=0.92")));
    QVERIFY(!stOk.filterExpression.contains(QStringLiteral("lowpass=f=7500")));

    // allowArnndn=false forces fallback to afftdn
    studioOk.allowArnndn = false;
    QCOMPARE(buildVoiceFilterChain(studioOk).activeBackend, StudioBackend::SpectralAfftdn);

    // Linux LADSPA path forces mono (aresample=48000,aformat=channel_layouts=mono) before ladspa
    const QString fakeSo = tmpDir.filePath(QStringLiteral("libdeep_filter_ladspa.so"));
    QFile soFile(fakeSo);
    QVERIFY(soFile.open(QIODevice::WriteOnly));
    soFile.write("ELF");
    soFile.close();

    AudioFilterOptions ladspaOpts;
    ladspaOpts.mode = VoiceEnhanceMode::Studio;
    ladspaOpts.rnnModelPath = extracted;
    ladspaOpts.deepFilterLadspaPath = fakeSo;
    ladspaOpts.allowLadspa = true;
    const AudioFilterResult ladRes = buildVoiceFilterChain(ladspaOpts);
    QCOMPARE(ladRes.activeBackend, StudioBackend::DeepFilterLadspa);
    QVERIFY(ladRes.filterExpression.startsWith(
        QStringLiteral("highpass=f=100,aresample=48000,aformat=channel_layouts=mono,ladspa=f=")));
    QVERIFY(ladRes.filterExpression.contains(QStringLiteral(":p=deep_filter_mono:c=c0=100,lowpass=f=10000,")));
    QVERIFY(ladRes.filterExpression.contains(QStringLiteral("dynaudnorm=f=100:g=5:m=2.5:r=0.5:p=0.92")));
}

void LiveTests::testBundledModelExtraction()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QString modelPath = LibreConnect::ensureBundledRnnoiseModel(tmpDir.path());
    QVERIFY(!modelPath.isEmpty());
    QVERIFY(LibreConnect::isValidRnnoiseModelFile(modelPath));

    // Corrupt model on disk -> ensureBundledRnnoiseModel must re-extract clean copy automatically
    {
        QFile f(modelPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("corrupted");
    }
    QVERIFY(!LibreConnect::isValidRnnoiseModelFile(modelPath));

    const QString repairedPath = LibreConnect::ensureBundledRnnoiseModel(tmpDir.path());
    QCOMPARE(repairedPath, modelPath);
    QVERIFY(LibreConnect::isValidRnnoiseModelFile(repairedPath));

    // Verify default extraction targets test-isolated AppLocalDataLocation/models/bd.rnnn cleanly
    QVERIFY(QStandardPaths::isTestModeEnabled());
    const QString expectedLocalBase = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QString defaultExtracted = LibreConnect::ensureBundledRnnoiseModel();
    auto removeDefaultExtracted = qScopeGuard([&defaultExtracted]() {
        if (!defaultExtracted.isEmpty()) {
            const QFileInfo fi(defaultExtracted);
            QDir(fi.absolutePath()).remove(fi.fileName());
        }
    });
    QVERIFY(!defaultExtracted.isEmpty());
    QCOMPARE(QFileInfo(defaultExtracted).absolutePath(), QDir(expectedLocalBase).filePath(QStringLiteral("models")));
    QVERIFY(LibreConnect::isValidRnnoiseModelFile(defaultExtracted));
}

void LiveTests::testAppSettingsVoiceEnhanceMigration()
{
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QString prevOrg = QCoreApplication::organizationName();
    const QString prevApp = QCoreApplication::applicationName();
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, cfgDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, cfgDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("LibreConnectTest"));
    QCoreApplication::setApplicationName(QStringLiteral("SettingsMigrationTest"));
    auto restore = qScopeGuard([this, prevOrg, prevApp]() {
        {
            QSettings cleanup;
            cleanup.clear();
            cleanup.sync();
        }
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_testConfigDir.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_testConfigDir.path());
        QCoreApplication::setOrganizationName(prevOrg);
        QCoreApplication::setApplicationName(prevApp);
    });

    {
        QSettings seed;
        seed.clear();
        seed.setValue(QStringLiteral("player/defaultVoiceBoost"), true);
        seed.sync();
    }

    // Legacy boolean defaultVoiceBoost=true must migrate cleanly to VoiceClear (1) and bump app/settingsVersion to 1
    AppSettings migrated;
    QCOMPARE(migrated.settingsVersion(), 1);
    QCOMPARE(migrated.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceClear));
    QCOMPARE(migrated.deepFilterEnabled(), false);
    QCOMPARE(QSettings().value(QStringLiteral("app/settingsVersion")).toInt(), 1);

    // Once at settingsVersion >= 1, deleting defaultVoiceEnhanceMode does not re-trigger legacy migration
    {
        QSettings s;
        s.remove(QStringLiteral("player/defaultVoiceEnhanceMode"));
        s.setValue(QStringLiteral("player/defaultVoiceBoost"), true);
        s.sync();
    }
    AppSettings alreadyMigrated;
    QCOMPARE(alreadyMigrated.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceOff));

    // Clamping & persistence check
    migrated.setDefaultVoiceEnhanceMode(99);
    QCOMPARE(migrated.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceStudio));
    migrated.setDeepFilterEnabled(true);
    QCOMPARE(migrated.deepFilterEnabled(), true);

    AppSettings reloaded;
    QCOMPARE(reloaded.settingsVersion(), 1);
    QCOMPARE(reloaded.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceStudio));
    QCOMPARE(reloaded.deepFilterEnabled(), true);

    // resetToDefaults resets values and preserves app/settingsVersion == 1
    reloaded.resetToDefaults();
    QCOMPARE(reloaded.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceOff));
    QCOMPARE(reloaded.deepFilterEnabled(), false);
    QCOMPARE(QSettings().value(QStringLiteral("app/settingsVersion")).toInt(), 1);
}

void LiveTests::testMpvFilterRuntimeErrorDetection()
{
    using LibreConnect::isMpvAudioFilterRuntimeError;

    QVERIFY(isMpvAudioFilterRuntimeError(
        QStringLiteral("lavfi"), QStringLiteral("fatal"), QStringLiteral("parsing the filter graph failed")));
    QVERIFY(isMpvAudioFilterRuntimeError(
        QStringLiteral("user_filter_wrapper"), QStringLiteral("error"), QStringLiteral("Creating filter 'lavfi' failed.")));
    QVERIFY(isMpvAudioFilterRuntimeError(
        QStringLiteral("ffmpeg"), QStringLiteral("error"), QStringLiteral("Parsed_arnndn_2: Failed to open model file")));
    QVERIFY(isMpvAudioFilterRuntimeError(
        QStringLiteral("ffmpeg"), QStringLiteral("error"), QStringLiteral("Parsed_ladspa_0: Failed to load")));
    QVERIFY(isMpvAudioFilterRuntimeError(
        QStringLiteral("cplayer"), QStringLiteral("error"), QStringLiteral("Audio filter initialized failed!")));
    QVERIFY(!isMpvAudioFilterRuntimeError(
        QStringLiteral("ao/pulse"), QStringLiteral("warn"), QStringLiteral("underrun")));
    QVERIFY(!isMpvAudioFilterRuntimeError(
        QStringLiteral("lavfi"), QStringLiteral("info"), QStringLiteral("filter graph ready")));
}

void LiveTests::testFfmpegPlanBuilderVoiceModes()
{
    using namespace LibreConnect;

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString modelPath = ensureBundledRnnoiseModel(tmpDir.path());
    QVERIFY(isValidRnnoiseModelFile(modelPath));

    QVector<MediaSegment> twoSegs;
    MediaSegment s0;
    s0.filePath = QStringLiteral("/tmp/audio0.flv");
    s0.recordingOffsetSec = 0.0;
    s0.durationSec = 100.0;
    MediaSegment s1;
    s1.filePath = QStringLiteral("/tmp/audio1.flv");
    s1.recordingOffsetSec = 12.5;
    s1.durationSec = 80.0;
    twoSegs << s0 << s1;

    // 1) Off -> anull, no loudnorm
    const QString offGraph = buildAudioFilterGraph(1, twoSegs, VoiceEnhanceMode::Off, modelPath, true);
    QVERIFY(offGraph.contains(QStringLiteral("amix=inputs=2:duration=longest:dropout_transition=0:normalize=0[amixed];[amixed]anull[aout]")));
    QVERIFY(!offGraph.contains(QStringLiteral("loudnorm")));

    // 2) Zero audio segments -> anull even if Studio mode requested
    const QString zeroGraph = buildAudioFilterGraph(1, {}, VoiceEnhanceMode::Studio, modelPath, true);
    QCOMPARE(zeroGraph, QStringLiteral("anullsrc=channel_layout=mono:sample_rate=44100[amixed];[amixed]anull[aout]"));

    // 3) Clear export -> highpass=100, lowpass=7500, capped dynaudnorm, alimiter, loudnorm
    const QString clearGraph = buildAudioFilterGraph(0, twoSegs.mid(0, 1), VoiceEnhanceMode::Clear, modelPath, true);
    QVERIFY(clearGraph.contains(QStringLiteral("[amixed]highpass=f=100,lowpass=f=7500,")));
    QVERIFY(clearGraph.contains(QStringLiteral("dynaudnorm=f=150:g=13:m=4:r=0.5:p=0.92,alimiter=limit=0.95,loudnorm=I=-16:TP=-1.5:LRA=11[aout]")));

    // 4) Studio AudioOnly (M4A) plan -> arnndn (no 7500Hz cut), lowpass=10000 after arnndn, loudnorm, and explicit -ar 44100
    ExportPlanInput audioIn;
    audioIn.preset = ExportPreset::Audio;
    audioIn.voiceEnhanceMode = VoiceEnhanceMode::Studio;
    audioIn.rnnModelPath = modelPath;
    audioIn.allowArnndn = true;
    audioIn.totalDuration = 120.0;
    audioIn.audioSegments = twoSegs.mid(0, 1);
    audioIn.outputPath = tmpDir.filePath(QStringLiteral("out.m4a"));

    const FfmpegPlan audioPlan = buildFfmpegPlan(audioIn);
    QCOMPARE(audioPlan.pipeline, ExportPipelineKind::AudioOnly);
    const int fcIdx = audioPlan.arguments.indexOf(QStringLiteral("-filter_complex"));
    QVERIFY(fcIdx >= 0 && fcIdx + 1 < audioPlan.arguments.size());
    const QString fc = audioPlan.arguments.at(fcIdx + 1);
    QVERIFY(fc.contains(QStringLiteral("aresample=48000,arnndn=m=")));
    QVERIFY(fc.contains(QStringLiteral(":mix=0.82,lowpass=f=10000,")));
    QVERIFY(fc.endsWith(QStringLiteral(",loudnorm=I=-16:TP=-1.5:LRA=11[aout]")));
    QVERIFY(!fc.contains(QStringLiteral("lowpass=f=7500")));

    const int arIdx = audioPlan.arguments.indexOf(QStringLiteral("-ar"));
    QVERIFY(arIdx >= 0 && arIdx + 1 < audioPlan.arguments.size());
    QCOMPARE(audioPlan.arguments.at(arIdx + 1), QStringLiteral("44100"));

    // 5) Studio with allowArnndn=false -> afftdn fallback + loudnorm
    const QString fallbackGraph = buildAudioFilterGraph(0, twoSegs.mid(0, 1), VoiceEnhanceMode::Studio, modelPath, false);
    QVERIFY(fallbackGraph.contains(QStringLiteral("afftdn=nr=12:nf=-35:tn=1,lowpass=f=10000,")));
    QVERIFY(fallbackGraph.endsWith(QStringLiteral(",loudnorm=I=-16:TP=-1.5:LRA=11[aout]")));
}

void LiveTests::testDeepFilterManagerDownloadVerifyUninstall()
{
    const QByteArray mockCliPayload = QByteArrayLiteral("#!/bin/sh\necho mock-deep-filter\n") + QByteArray(1024, 'A');
    const QByteArray mockCliSha = QCryptographicHash::hash(mockCliPayload, QCryptographicHash::Sha256).toHex();
    const QByteArray mockSoPayload = QByteArrayLiteral("ELF-MOCK-LADSPA") + QByteArray(1024, 'B');
    const QByteArray mockSoSha = QCryptographicHash::hash(mockSoPayload, QCryptographicHash::Sha256).toHex();

    QTcpServer srv;
    QVERIFY(srv.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, mockCliPayload, mockSoPayload]() {
        while (srv.hasPendingConnections()) {
            QTcpSocket *sock = srv.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, mockCliPayload, mockSoPayload]() {
                const QByteArray req = sock->readAll();
                const QByteArray body = req.contains("/ladspa.so") ? mockSoPayload : mockCliPayload;
                const QByteArray resp =
                    "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: "
                    + QByteArray::number(body.size())
                    + "\r\nConnection: close\r\n\r\n" + body;
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    QTemporaryDir pluginDir;
    QVERIFY(pluginDir.isValid());
    const QString baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(srv.serverPort());

    // 1) Mismatched SHA-256 must fail cleanly and leave installed=false
    DeepFilterManager badMgr;
    badMgr.setOverrideConfigForTest(
        pluginDir.path(),
        baseUrl + QStringLiteral("/deep-filter"),
        QByteArray(64, '0'),
        baseUrl + QStringLiteral("/ladspa.so"),
        mockSoSha);
    QSignalSpy failSpy(&badMgr, &DeepFilterManager::installFailed);
    badMgr.install();
    QVERIFY(failSpy.wait(4000));
    QVERIFY(!badMgr.installed());
    QVERIFY(!badMgr.errorMessage().isEmpty());

    // 2) Valid SHA-256 installs CLI (+ LADSPA on Linux), sets executable permission on Unix, then uninstalls cleanly
    DeepFilterManager okMgr;
    okMgr.setOverrideConfigForTest(
        pluginDir.path(),
        baseUrl + QStringLiteral("/deep-filter"),
        mockCliSha,
        baseUrl + QStringLiteral("/ladspa.so"),
        mockSoSha);
    QSignalSpy doneSpy(&okMgr, &DeepFilterManager::installCompleted);
    okMgr.install();
    QVERIFY(doneSpy.wait(4000));
    QVERIFY(okMgr.installed());
    QVERIFY(!okMgr.cliExecutablePath().isEmpty());
    QVERIFY(DeepFilterManager::verifyFileSha256(okMgr.cliExecutablePath(), mockCliSha));
#ifndef Q_OS_WIN
    QVERIFY(QFileInfo(okMgr.cliExecutablePath()).isExecutable());
    if (okMgr.ladspaPlaybackSupported()) {
        QVERIFY(okMgr.ladspaInstalled());
        QVERIFY(DeepFilterManager::verifyFileSha256(okMgr.ladspaPluginPath(), mockSoSha));
    }
#endif

    const QString installedCli = okMgr.cliExecutablePath();
    okMgr.uninstall();
    QVERIFY(!okMgr.installed());
    QVERIFY(okMgr.cliExecutablePath().isEmpty());
    QVERIFY(!QFileInfo::exists(installedCli));
}

void LiveTests::testDeepFilterExportPrepassPlan()
{
    using namespace LibreConnect;

    MediaSegment s0;
    s0.filePath = QStringLiteral("/tmp/df_in_0.wav");
    s0.recordingOffsetSec = 0.0;
    s0.durationSec = 30.0;

    // When skipDenoiserStage=true (audio already denoised by deep-filter CLI),
    // Studio export still applies highpass=100, lowpass=10000, clarity EQ, compressor, dynaudnorm, alimiter, and loudnorm,
    // without duplicating arnndn or afftdn.
    const QString predenoisedGraph = buildAudioFilterGraph(
        0, {s0}, VoiceEnhanceMode::Studio, QString(), true, /*skipDenoiserStage=*/true);
    QVERIFY(!predenoisedGraph.contains(QStringLiteral("arnndn")));
    QVERIFY(!predenoisedGraph.contains(QStringLiteral("afftdn")));
    QVERIFY(!predenoisedGraph.contains(QStringLiteral("ladspa")));
    QVERIFY(predenoisedGraph.contains(QStringLiteral("[amixed]highpass=f=100,lowpass=f=10000,equalizer=f=300:t=q:w=1.2:g=-3")));
    QVERIFY(predenoisedGraph.endsWith(QStringLiteral(",loudnorm=I=-16:TP=-1.5:LRA=11[aout]")));

    const QStringList dfArgs = buildDeepFilterCliArgs(
        QStringLiteral("/tmp/in_0.wav"), QStringLiteral("/tmp/df_out"));
    QCOMPARE(dfArgs,
             (QStringList{
                 QStringLiteral("--compensate-delay"),
                 QStringLiteral("--atten-lim-db"),
                 QStringLiteral("85"),
                 QStringLiteral("-o"),
                 QStringLiteral("/tmp/df_out"),
                 QStringLiteral("/tmp/in_0.wav")
             }));
}

void LiveTests::testBatchDownloadPlayButtonAndQueuePaths()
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

    // Create a valid >1024-byte ZIP artifact on disk so the row transitions to "exists" and shows "پخش"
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

    // Load BatchDownloadDialog inside a Loader matching Main.qml and trigger the real "پخش" button click
    qmlRegisterUncreatableType<RecordingQueueModel>(
        "LibreConnect", 1, 0, "RecordingQueueModel", QStringLiteral("Owned by test"));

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
        if (cur->property("text").toString() == QStringLiteral("پخش")) {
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

void LiveTests::testPortalUrlsDoNotOverwriteAdobeServerUrl()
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

void LiveTests::testOnResponderChatHistorySortingAndDedup()
{
    LiveRoomClient client;

    // 1) Simulate a live message arriving simultaneously BEFORE onResponder history
    const QJsonObject preLiveMsg{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("method"), QStringLiteral("sync")},
        {QStringLiteral("name"), QStringLiteral("public/all/2_message")},
        {QStringLiteral("cmdString"), QStringLiteral("message")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("color"), QStringLiteral("Default")},
                {QStringLiteral("fromName"), QStringLiteral("محمد موسي نژادکماچالي")},
                {QStringLiteral("fromPID"), QStringLiteral("29077457")},
                {QStringLiteral("text"), QStringLiteral("+")},
                {QStringLiteral("toName"), QStringLiteral("")},
                {QStringLiteral("toPID"), QJsonValue::Null},
                {QStringLiteral("type"), 0},
                {QStringLiteral("when"), 1797140058832.0}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(preLiveMsg).toJson()));
    QCOMPARE(client.liveChatMessages().size(), 1);

    // 2) Observed vc2.shirazu.ac.ir NCSink onResponder payload with string responderId,
    //    out-of-order keys ("100", "10", "2", "0"), equal-`when` tie ("2" vs "10"),
    //    and a duplicate of the pre-arrived live message.
    const QJsonObject historyMap{
        {QStringLiteral("100"), QJsonObject{
            {QStringLiteral("color"), QStringLiteral("Default")},
            {QStringLiteral("fromName"), QStringLiteral("استاد اول")},
            {QStringLiteral("fromPID"), QStringLiteral("10001")},
            {QStringLiteral("text"), QStringLiteral("  خوش آمدید  ")},
            {QStringLiteral("toName"), QStringLiteral("همه")},
            {QStringLiteral("toPID"), QJsonValue::Null},
            {QStringLiteral("type"), 0},
            {QStringLiteral("when"), 1797140050000.0}
        }},
        {QStringLiteral("10"), QJsonObject{
            {QStringLiteral("color"), QStringLiteral("#112233")},
            {QStringLiteral("fromName"), QStringLiteral("دانشجو دهم")},
            {QStringLiteral("fromPID"), QStringLiteral("20010")},
            {QStringLiteral("text"), QStringLiteral("پیام دهم")},
            {QStringLiteral("toName"), QStringLiteral("")},
            {QStringLiteral("toPID"), QJsonValue::Null},
            {QStringLiteral("type"), 1},
            {QStringLiteral("when"), 1797140055000.0}
        }},
        {QStringLiteral("2"), QJsonObject{
            {QStringLiteral("color"), QStringLiteral("Default")},
            {QStringLiteral("fromName"), QStringLiteral("دانشجو دوم")},
            {QStringLiteral("fromPID"), QStringLiteral("20002")},
            {QStringLiteral("text"), QStringLiteral("پیام دوم")},
            {QStringLiteral("toName"), QStringLiteral("")},
            {QStringLiteral("toPID"), QJsonValue::Null},
            {QStringLiteral("type"), 0},
            {QStringLiteral("when"), 1797140055000.0}
        }},
        {QStringLiteral("0"), QJsonObject{
            {QStringLiteral("color"), QStringLiteral("Default")},
            {QStringLiteral("fromName"), QStringLiteral("محمد موسي نژادکماچالي")},
            {QStringLiteral("fromPID"), QStringLiteral("29077457")},
            {QStringLiteral("text"), QStringLiteral("+")},
            {QStringLiteral("toName"), QStringLiteral("")},
            {QStringLiteral("toPID"), QJsonValue::Null},
            {QStringLiteral("type"), 0},
            {QStringLiteral("when"), 1797140058832.0}
        }},
        // Same (when, fromPID) as key "0" but different text -> must NOT be deduplicated
        {QStringLiteral("3"), QJsonObject{
            {QStringLiteral("color"), QStringLiteral("Default")},
            {QStringLiteral("fromName"), QStringLiteral("محمد موسي نژادکماچالي")},
            {QStringLiteral("fromPID"), QStringLiteral("29077457")},
            {QStringLiteral("text"), QStringLiteral("بله")},
            {QStringLiteral("toName"), QStringLiteral("استاد اول")},
            {QStringLiteral("toPID"), QJsonValue::Null},
            {QStringLiteral("type"), QStringLiteral("0")},
            {QStringLiteral("when"), 1797140058832.0}
        }},
        // Whitespace-only entry -> must be ignored
        {QStringLiteral("99"), QJsonObject{
            {QStringLiteral("fromName"), QStringLiteral("Ignored")},
            {QStringLiteral("fromPID"), QStringLiteral("999")},
            {QStringLiteral("text"), QStringLiteral("   ")},
            {QStringLiteral("when"), 1797140059000.0}
        }}
    };

    const QJsonObject responderObj{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onResponder")},
        {QStringLiteral("responderId"), QStringLiteral("resp_join_history")},
        {QStringLiteral("responseType"), QStringLiteral("result")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("fontSize"), QJsonValue::Null},
                {QStringLiteral("history"), historyMap}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(responderObj).toJson()));

    // Total = 1 (preLive "+") + 4 new ("100", "2", "10", "3"); key "0" ("+") was deduplicated
    QCOMPARE(client.liveChatMessages().size(), 5);
    // Index 0: preLive "+"
    QCOMPARE(client.liveChatMessages().at(0).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("+"));
    // Index 1: key "100" (earliest when = 1797140050000), trimmed text & extracted metadata
    const QVariantMap msg1 = client.liveChatMessages().at(1).toMap();
    QCOMPARE(msg1.value(QStringLiteral("sender")).toString(), QStringLiteral("استاد اول"));
    QCOMPARE(msg1.value(QStringLiteral("text")).toString(), QStringLiteral("خوش آمدید"));
    QCOMPARE(msg1.value(QStringLiteral("fromPID")).toString(), QStringLiteral("10001"));
    QCOMPARE(msg1.value(QStringLiteral("toName")).toString(), QStringLiteral("همه"));
    QCOMPARE(msg1.value(QStringLiteral("color")).toString(), QStringLiteral("Default"));
    QCOMPARE(msg1.value(QStringLiteral("type")).toInt(), 0);
    QCOMPARE(msg1.value(QStringLiteral("when")).toLongLong(), 1797140050000LL);
    // Index 2 & 3: tie-breaker on when=1797140055000 puts numeric key "2" BEFORE "10"
    QCOMPARE(client.liveChatMessages().at(2).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("پیام دوم"));
    QCOMPARE(client.liveChatMessages().at(3).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("پیام دهم"));
    QCOMPARE(client.liveChatMessages().at(3).toMap().value(QStringLiteral("color")).toString(), QStringLiteral("#112233"));
    QCOMPARE(client.liveChatMessages().at(3).toMap().value(QStringLiteral("type")).toInt(), 1);
    // Index 4: key "3" (same when & fromPID as key "0", different text, preserved UTF-8 Persian/Arabic, string type "0")
    QCOMPARE(client.liveChatMessages().at(4).toMap().value(QStringLiteral("sender")).toString(),
             QStringLiteral("محمد موسي نژادکماچالي"));
    QCOMPARE(client.liveChatMessages().at(4).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("بله"));
    QCOMPARE(client.liveChatMessages().at(4).toMap().value(QStringLiteral("type")).toInt(), 0);

    // 3) Duplicate live message arriving AFTER onResponder must also be ignored
    const QJsonObject postLiveDup{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onCommand")},
        {QStringLiteral("command"), QStringLiteral("FtChat1.onReceiveMessage")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("fromName"), QStringLiteral("محمد موسي نژادکماچالي")},
                {QStringLiteral("fromPID"), QStringLiteral("29077457")},
                {QStringLiteral("text"), QStringLiteral(" بله ")},
                {QStringLiteral("when"), 1797140058832.0}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(postLiveDup).toJson()));
    QCOMPARE(client.liveChatMessages().size(), 5);

    // 4) Array form of params.arg_0.history also sorts by `when` ascending
    const QJsonObject arrayResponder{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onResponder")},
        {QStringLiteral("responderId"), QStringLiteral("42")},
        {QStringLiteral("responseType"), QStringLiteral("result")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("history"), QJsonArray{
                    QJsonObject{
                        {QStringLiteral("fromName"), QStringLiteral("User B")},
                        {QStringLiteral("fromPID"), QStringLiteral("502")},
                        {QStringLiteral("text"), QStringLiteral("Later")},
                        {QStringLiteral("when"), 1797140062000.0}
                    },
                    QJsonObject{
                        {QStringLiteral("fromName"), QStringLiteral("User A")},
                        {QStringLiteral("fromPID"), QStringLiteral("501")},
                        {QStringLiteral("text"), QStringLiteral("Earlier")},
                        {QStringLiteral("when"), 1797140060000.0}
                    }
                }}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(arrayResponder).toJson()));
    QCOMPARE(client.liveChatMessages().size(), 7);
    QCOMPARE(client.liveChatMessages().at(5).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("Earlier"));
    QCOMPARE(client.liveChatMessages().at(6).toMap().value(QStringLiteral("text")).toString(), QStringLiteral("Later"));
}

void LiveTests::testCameraVoipVideoDemuxAlongsideScreenshare()
{
    auto buildWsFrame = [](std::uint8_t frameType, quint32 ts, const QByteArray &nsId, const QByteArray &payload) {
        QByteArray out;
        out.append(static_cast<char>(frameType));
        out.append(static_cast<char>((ts >> 24) & 0xFF));
        out.append(static_cast<char>((ts >> 16) & 0xFF));
        out.append(static_cast<char>((ts >> 8) & 0xFF));
        out.append(static_cast<char>(ts & 0xFF));
        const quint32 idLen = static_cast<quint32>(nsId.size());
        out.append(static_cast<char>((idLen >> 24) & 0xFF));
        out.append(static_cast<char>((idLen >> 16) & 0xFF));
        out.append(static_cast<char>((idLen >> 8) & 0xFF));
        out.append(static_cast<char>(idLen & 0xFF));
        out.append(nsId);
        out.append(payload);
        return out;
    };

    LiveRoomClient client;

    // 1) Populate attendee roles (viewer 100, host 200)
    const QJsonObject usersSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/gShell_users")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("100")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("userID"), 100},
                    {QStringLiteral("fullName"), QStringLiteral("Student Ali")},
                    {QStringLiteral("role"), QStringLiteral("viewer")}
                }}
            },
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("200")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("userID"), 200},
                    {QStringLiteral("fullName"), QStringLiteral("Prof. Shirazi")},
                    {QStringLiteral("role"), QStringLiteral("host")}
                }}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(usersSync).toJson()));

    // 2) Register screenshare_10 (nsID_0), viewer cameraVoip_100 (nsID_1), host cameraVoip_200 (nsID_2)
    const QJsonObject streamSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/streamList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/screenshare_10")}},
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_100")},
                {QStringLiteral("newValue"), QJsonObject{{QStringLiteral("streamName"), QStringLiteral("public/v1/cameraVoip_100")}, {QStringLiteral("userID"), 100}}}
            },
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_200")},
                {QStringLiteral("newValue"), QJsonObject{{QStringLiteral("streamName"), QStringLiteral("public/v1/cameraVoip_200")}, {QStringLiteral("userID"), 200}}}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(streamSync).toJson()));

    // Screenshare AVC video on nsID_0
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 100, "nsID_0", QByteArrayLiteral("\x00\x00\x17\x00\x00\x00\x00\x01\x42\x00\x1E")));
    QVERIFY(!client.liveVideoUrl().isEmpty());
    QVERIFY(client.liveWebcamUrl().isEmpty());

    // Audio on both cameraVoip streams
    client.ingestBinaryMessageForTest(buildWsFrame(0x08, 110, "nsID_1", QByteArrayLiteral("\x62\x01\x02\x03\x04")));
    client.ingestBinaryMessageForTest(buildWsFrame(0x08, 120, "nsID_2", QByteArrayLiteral("\x62\x05\x06\x07\x08")));
    QCOMPARE(client.liveAudioUrls().size(), 2);

    // 3) Regression: 0x04 video chunks starting with 0x00 0x01 (soundFormat == 0) must NOT be hijacked into audio muxer
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 200, "nsID_1", QByteArrayLiteral("\x00\x01\x17\x00\x00\x00")));
    QVERIFY(client.liveWebcamUrl().isEmpty()); // Still waiting for final chunk 0x00 0x00
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 200, "nsID_1", QByteArrayLiteral("\x00\x00\x00\x01\x42\x00\x1E")));
    QCOMPARE(client.liveWebcamStreams().size(), 1);
    const QString viewerWebcamUrl = client.liveWebcamUrl();
    QVERIFY(!viewerWebcamUrl.isEmpty());
    QVERIFY(viewerWebcamUrl != client.liveVideoUrl());

    // Host cameraVoip_200 webcam arrives second -> must take priority in liveWebcamUrl / liveWebcamStreams[0]
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 210, "nsID_2", QByteArrayLiteral("\x00\x01\x17\x00\x00\x00")));
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 210, "nsID_2", QByteArrayLiteral("\x00\x00\x00\x01\x64\x00\x1F")));
    QCOMPARE(client.liveWebcamStreams().size(), 2);
    const QVariantMap topWebcam = client.liveWebcamStreams().at(0).toMap();
    QCOMPARE(topWebcam.value(QStringLiteral("nsId")).toString(), QStringLiteral("nsID_2"));
    QCOMPARE(topWebcam.value(QStringLiteral("speakerName")).toString(), QStringLiteral("Prof. Shirazi"));
    QCOMPARE(client.liveWebcamUrl(), topWebcam.value(QStringLiteral("url")).toString());
    QVERIFY(client.liveWebcamUrl() != viewerWebcamUrl);
    QVERIFY(!client.liveVideoUrl().isEmpty());

    // Verify activeStreams marks cameraVoip_200 as "cameraVoip"
    bool foundCameraVoipKind = false;
    for (const QVariant &v : client.activeStreams()) {
        const QVariantMap row = v.toMap();
        if (row.value(QStringLiteral("nsId")).toString() == QLatin1String("nsID_2")) {
            QCOMPARE(row.value(QStringLiteral("kind")).toString(), QStringLiteral("cameraVoip"));
            foundCameraVoipKind = true;
        }
    }
    QVERIFY(foundCameraVoipKind);

    // 4) Verify webcam loopback videoMuxer serves video-only FLV header (0x01)
    const QUrl webcamParsed(client.liveWebcamUrl());
    QTcpSocket vClient;
    vClient.connectToHost(QHostAddress::LocalHost, static_cast<quint16>(webcamParsed.port()));
    QVERIFY(vClient.waitForConnected(2000));
    vClient.write("GET /live.flv HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
    vClient.flush();
    QByteArray vReceived;
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < 2000 && !vReceived.contains("FLV\x01\x01")) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (vClient.bytesAvailable() > 0) {
            vReceived.append(vClient.readAll());
        }
    }
    QVERIFY(vReceived.contains("\r\n\r\nFLV\x01\x01"));

    // 5) F0V0V guard on webcam must NOT overwrite screenshare unsupportedVideoNotice or stall host webcam
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 300, "nsID_1", QByteArrayLiteral("\x00\x00\x14\x00\x44\x46\x30\x56\x30\x56\x01\x02")));
    QVERIFY(!client.unsupportedWebcamNotice().isEmpty());
    QVERIFY(client.unsupportedVideoNotice().isEmpty());
    QCOMPARE(client.liveWebcamUrl(), topWebcam.value(QStringLiteral("url")).toString());

    // F0V0V on screenshare sets unsupportedVideoNotice without clearing webcam notice
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 310, "nsID_0", QByteArrayLiteral("\x00\x00\x14\x00\x44\x46\x30\x56\x30\x56\x03\x04")));
    QVERIFY(!client.unsupportedVideoNotice().isEmpty());
    QVERIFY(!client.unsupportedWebcamNotice().isEmpty());

    // 6) Unchunked F0V0V (no 0x00 0x00 chunk header) must also trigger notice immediately without stalling
    LiveRoomClient unchunkedClient;
    const QJsonObject unchunkedSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/streamList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_200")}},
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/screenshare_10")}}
        }}
    };
    unchunkedClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(unchunkedSync).toJson()));
    unchunkedClient.ingestBinaryMessageForTest(buildWsFrame(0x04, 100, "nsID_0", QByteArrayLiteral("\x14\x00\x44\x46\x30\x56\x30\x56\x01\x02")));
    QVERIFY(!unchunkedClient.unsupportedWebcamNotice().isEmpty());
    QVERIFY(unchunkedClient.unsupportedVideoNotice().isEmpty());
    unchunkedClient.ingestBinaryMessageForTest(buildWsFrame(0x04, 110, "nsID_1", QByteArrayLiteral("\x14\x00\x44\x46\x30\x56\x30\x56\x03\x04")));
    QVERIFY(!unchunkedClient.unsupportedVideoNotice().isEmpty());
}

void LiveTests::testCameraVoipWebcamStopAndUnsubscribe()
{
    auto buildWsFrame = [](std::uint8_t frameType, quint32 ts, const QByteArray &nsId, const QByteArray &payload) {
        QByteArray out;
        out.append(static_cast<char>(frameType));
        out.append(static_cast<char>((ts >> 24) & 0xFF));
        out.append(static_cast<char>((ts >> 16) & 0xFF));
        out.append(static_cast<char>((ts >> 8) & 0xFF));
        out.append(static_cast<char>(ts & 0xFF));
        const quint32 idLen = static_cast<quint32>(nsId.size());
        out.append(static_cast<char>((idLen >> 24) & 0xFF));
        out.append(static_cast<char>((idLen >> 16) & 0xFF));
        out.append(static_cast<char>((idLen >> 8) & 0xFF));
        out.append(static_cast<char>(idLen & 0xFF));
        out.append(nsId);
        out.append(payload);
        return out;
    };

    LiveRoomClient client;
    const QJsonObject streamSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/streamList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_200")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("streamName"), QStringLiteral("public/v1/cameraVoip_200")},
                    {QStringLiteral("userID"), 200}
                }}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(streamSync).toJson()));

    client.ingestBinaryMessageForTest(buildWsFrame(0x08, 100, "nsID_0", QByteArrayLiteral("\x62\x01\x02\x03")));
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 110, "nsID_0", QByteArrayLiteral("\x00\x00\x17\x00\x00\x00\x00\x01\x42\x00\x1E")));
    QCOMPARE(client.liveAudioUrls().size(), 1);
    QVERIFY(!client.liveWebcamUrl().isEmpty());
    QCOMPARE(client.liveWebcamStreams().size(), 1);

    // 1) streamList hasVideo=false stops webcam video while keeping audio alive
    const QJsonObject videoOffSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/streamList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_200")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("streamName"), QStringLiteral("public/v1/cameraVoip_200")},
                    {QStringLiteral("hasVideo"), false}
                }}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(videoOffSync).toJson()));
    QVERIFY(client.liveWebcamUrl().isEmpty());
    QVERIFY(client.liveWebcamStreams().isEmpty());
    QCOMPARE(client.liveAudioUrls().size(), 1);

    // 2) Re-start webcam video & verify FtStage video=false stops it
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 200, "nsID_0", QByteArrayLiteral("\x00\x00\x17\x00\x00\x00\x00\x01\x42\x00\x1E")));
    QVERIFY(!client.liveWebcamUrl().isEmpty());
    const QJsonObject stageStopSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/FtStage_1")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("200")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("userID"), 200},
                    {QStringLiteral("video"), false}
                }}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(stageStopSync).toJson()));
    QVERIFY(client.liveWebcamUrl().isEmpty());
    QCOMPARE(client.liveAudioUrls().size(), 1);

    // 3) Re-start webcam video & verify 11s inactivity fallback clears webcam while keeping audio
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 300, "nsID_0", QByteArrayLiteral("\x00\x00\x17\x00\x00\x00\x00\x01\x42\x00\x1E")));
    QVERIFY(!client.liveWebcamUrl().isEmpty());
    client.pruneStaleWebcamStreamsForTest(QDateTime::currentMSecsSinceEpoch() + 12000);
    QVERIFY(client.liveWebcamUrl().isEmpty());
    QVERIFY(client.liveWebcamStreams().isEmpty());
    QCOMPARE(client.liveAudioUrls().size(), 1);

    // 4) Partial chunk + full unsubscribe removes both audio and video
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 400, "nsID_0", QByteArrayLiteral("\x00\x02\x17\x00\x00\x00")));
    const QJsonObject unsubSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/streamList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("delete")},
                {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_200")}
            }
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(unsubSync).toJson()));
    QVERIFY(client.liveAudioUrls().isEmpty());
    QVERIFY(client.liveWebcamUrl().isEmpty());
    QVERIFY(client.activeStreams().isEmpty());
}

void LiveTests::testFlvTagReaderIncrementalParsing()
{
    LibreConnect::LiveFlvTagReader reader;
    QList<std::tuple<quint8, quint32, QByteArray>> parsed;
    QObject::connect(&reader, &LibreConnect::LiveFlvTagReader::tagParsed, &reader,
                     [&parsed](quint8 tagType, quint32 ts, const QByteArray &payload) {
                         parsed.append({tagType, ts, payload});
                     });

    const QByteArray scriptPayload = QByteArrayLiteral("\x02\x00\x0AonMetaData\x08\x00\x00\x00\x00");
    const QByteArray audioPayload1 = QByteArrayLiteral("\x62\x11\x22\x33\x44");
    const QByteArray videoPayload = QByteArrayLiteral("\x17\x00\x00\x00\x00\x01\x42\x00\x1E");
    const QByteArray audioPayload2 = QByteArrayLiteral("\x62\xAA\xBB\xCC");

    QByteArray stream;
    stream.append(LibreConnect::LiveFlvMuxer::flvHeader(true, true));
    stream.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x12, 0, scriptPayload));
    stream.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 42, audioPayload1));
    stream.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x09, 0x01020304U, videoPayload));
    stream.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 0x01020320U, audioPayload2));

    // Feed 1 byte at a time for header + script tag + first audio tag
    const int splitPoint = 13 + (15 + scriptPayload.size()) + 7;
    for (int i = 0; i < splitPoint; ++i) {
        reader.feed(stream.mid(i, 1));
    }
    QVERIFY(reader.headerSkipped());
    QCOMPARE(parsed.size(), 0); // audio tag 1 not complete yet

    // Feed remaining in uneven chunks (3, 7, rest)
    reader.feed(stream.mid(splitPoint, 3));
    reader.feed(stream.mid(splitPoint + 3, 7));
    reader.feed(stream.mid(splitPoint + 10));

    QVERIFY(!reader.hasError());
    QCOMPARE(reader.bufferedBytes(), 0);
    QCOMPARE(parsed.size(), 3); // 0x12 script tag ignored

    QCOMPARE(std::get<0>(parsed.at(0)), static_cast<quint8>(0x08));
    QCOMPARE(std::get<1>(parsed.at(0)), static_cast<quint32>(42));
    QCOMPARE(std::get<2>(parsed.at(0)), audioPayload1);

    QCOMPARE(std::get<0>(parsed.at(1)), static_cast<quint8>(0x09));
    QCOMPARE(std::get<1>(parsed.at(1)), static_cast<quint32>(0x01020304U));
    QCOMPARE(std::get<2>(parsed.at(1)), videoPayload);

    QCOMPARE(std::get<0>(parsed.at(2)), static_cast<quint8>(0x08));
    QCOMPARE(std::get<1>(parsed.at(2)), static_cast<quint32>(0x01020320U));
    QCOMPARE(std::get<2>(parsed.at(2)), audioPayload2);

    // Invalid header sets error flag cleanly
    reader.reset();
    reader.feed(QByteArrayLiteral("NOT_FLV_1234567890"));
    QVERIFY(reader.hasError());
}

void LiveTests::testFfmpegPublishArgBuilderAndLavfiRoundTrip()
{
    // 1) FfmpegLocator parsers: Windows dshow, Linux pulse/alsa, V4L2 formats
    const QString sampleDshow = QStringLiteral(
        "[dshow @ 000001] \"Integrated Webcam\" (video)\n"
        "[dshow @ 000001]   Alternative name \"@device_pnp_\\\\?\\usb#vid_046d#{65e8773d}\\global\"\n"
        "[dshow @ 000001] \"Microphone (Realtek Audio)\" (audio)\n"
        "[dshow @ 000001]   Alternative name \"@device_cm_{33d9a762}\\wave_{abcd}\"\n");
    const auto dshowVideo = LibreConnect::FfmpegLocator::parseDshowDevicesOutput(sampleDshow, true);
    QCOMPARE(dshowVideo.size(), 1);
    QCOMPARE(dshowVideo.at(0).label, QStringLiteral("Integrated Webcam"));
    QVERIFY(dshowVideo.at(0).id.startsWith(QStringLiteral("@device_pnp_")));

    const auto dshowAudio = LibreConnect::FfmpegLocator::parseDshowDevicesOutput(sampleDshow, false);
    QCOMPARE(dshowAudio.size(), 1);
    QCOMPARE(dshowAudio.at(0).label, QStringLiteral("Microphone (Realtek Audio)"));
    QVERIFY(dshowAudio.at(0).id.startsWith(QStringLiteral("@device_cm_")));

    const QString samplePulse = QStringLiteral(
        "Auto-detected sources for pulse:\n"
        "  alsa_output.pci.monitor [Monitor of Built-in Audio] (none)\n"
        "* alsa_input.pci [Built-in Audio Analog Stereo] (none)\n");
    const auto pulseDevs = LibreConnect::FfmpegLocator::parseSourcesOutput(samplePulse, QStringLiteral("pulse"));
    QCOMPARE(pulseDevs.size(), 2);
    QCOMPARE(pulseDevs.at(0).id, QStringLiteral("alsa_input.pci")); // default real mic prioritized before .monitor
    QVERIFY(pulseDevs.at(0).isDefault);

    const QString sampleProcPcm = QStringLiteral(
        "00-00: ALC256 Analog : ALC256 Analog : playback 1 : capture 1\n"
        "01-03: HDMI 0 : HDMI 0 : playback 1\n");
    const auto alsaPcm = LibreConnect::FfmpegLocator::parseAlsaPcmOutput(sampleProcPcm);
    QCOMPARE(alsaPcm.size(), 1);
    QCOMPARE(alsaPcm.at(0).id, QStringLiteral("plughw:0,0"));

    bool hasMjpeg = false;
    QVERIFY(LibreConnect::FfmpegLocator::v4l2OutputHasCaptureFormats(
        QStringLiteral("[video4linux2,v4l2 @ 0x1] Compressed: mjpeg : Motion-JPEG : 640x480\n"), &hasMjpeg));
    QVERIFY(hasMjpeg);
    QVERIFY(!LibreConnect::FfmpegLocator::v4l2OutputHasCaptureFormats(
        QStringLiteral("[video4linux2,v4l2 @ 0x1] Not a video capture device.\n"), &hasMjpeg));

    // 2) Arg builder checks across Linux/Windows and encoder fallback chains
    LibreConnect::CaptureCapabilities linuxCaps;
    linuxCaps.platform = LibreConnect::CapturePlatform::Linux;
    linuxCaps.hasPulse = true;
    linuxCaps.hasAlsa = true;
    linuxCaps.hasV4l2 = true;
    linuxCaps.hasNellymoser = true;
    linuxCaps.hasAac = true;
    linuxCaps.hasLibx264 = true;
    linuxCaps.hasLibopenh264 = true;
    linuxCaps.hasFlvVideo = true;

    const QStringList pulseAudioArgs = LibreConnect::LiveMediaPublisher::buildAudioArgs(
        {QStringLiteral("alsa_input.pci"), QString(), true, false}, linuxCaps);
    QVERIFY(pulseAudioArgs.contains(QStringLiteral("pulse")));
    QVERIFY(pulseAudioArgs.contains(QStringLiteral("nellymoser")));
    QVERIFY(pulseAudioArgs.contains(QStringLiteral("22050")));
    QCOMPARE(pulseAudioArgs.last(), QStringLiteral("pipe:1"));

    // ALSA fallback + AAC fallback
    LibreConnect::CaptureCapabilities alsaAacCaps = linuxCaps;
    alsaAacCaps.hasPulse = false;
    alsaAacCaps.hasNellymoser = false;
    const QStringList alsaAacArgs = LibreConnect::LiveMediaPublisher::buildAudioArgs(
        {QString(), QString(), true, false}, alsaAacCaps);
    QVERIFY(alsaAacArgs.contains(QStringLiteral("alsa")));
    QVERIFY(alsaAacArgs.contains(QStringLiteral("default")));
    QVERIFY(alsaAacArgs.contains(QStringLiteral("aac")));
    QVERIFY(alsaAacArgs.contains(QStringLiteral("44100")));

    // V4L2 MJPEG vs no-MJPEG fallback + encoder priority libx264 -> libopenh264 -> flv
    const QStringList v4lMjpegArgs = LibreConnect::LiveMediaPublisher::buildVideoArgs(
        {QStringLiteral("/dev/video0"), QString(), true, false}, linuxCaps);
    QVERIFY(v4lMjpegArgs.contains(QStringLiteral("video4linux2")));
    QVERIFY(v4lMjpegArgs.contains(QStringLiteral("mjpeg")));
    QVERIFY(v4lMjpegArgs.contains(QStringLiteral("libx264")));

    LibreConnect::CaptureCapabilities openh264Caps = linuxCaps;
    openh264Caps.hasLibx264 = false;
    const QStringList v4lFallbackArgs = LibreConnect::LiveMediaPublisher::buildVideoArgs(
        {QStringLiteral("/dev/video2"), QString(), false, false}, openh264Caps);
    QVERIFY(!v4lFallbackArgs.contains(QStringLiteral("mjpeg")));
    QVERIFY(v4lFallbackArgs.contains(QStringLiteral("libopenh264")));

    LibreConnect::CaptureCapabilities flvOnlyCaps = openh264Caps;
    flvOnlyCaps.hasLibopenh264 = false;
    QCOMPARE(LibreConnect::LiveMediaPublisher::selectVideoEncoder(flvOnlyCaps), QStringLiteral("flv"));

    // Windows dshow args
    LibreConnect::CaptureCapabilities winCaps;
    winCaps.platform = LibreConnect::CapturePlatform::Windows;
    winCaps.hasDshow = true;
    winCaps.hasNellymoser = true;
    winCaps.hasLibx264 = true;
    const QStringList winVideoArgs = LibreConnect::LiveMediaPublisher::buildVideoArgs(
        {QStringLiteral("@device_pnp_cam0"), QString(), true, false}, winCaps);
    QVERIFY(winVideoArgs.contains(QStringLiteral("dshow")));
    QVERIFY(winVideoArgs.contains(QStringLiteral("video=@device_pnp_cam0")));

    // 3) Live FFmpeg lavfi round-trip + monotonic timestamp continuity across mic restart
    const QString ffmpegExe = LibreConnect::FfmpegLocator::findFfmpegExecutable();
    if (ffmpegExe.isEmpty()) {
        return;
    }

    LibreConnect::LiveMediaPublisher pub;
    pub.setDummyModeForTest(true);

    QList<QPair<quint32, QByteArray>> audioTags;
    QList<QPair<quint32, QByteArray>> videoTags;
    QObject::connect(&pub, &LibreConnect::LiveMediaPublisher::audioTagReady, &pub,
                     [&audioTags](quint32 ts, const QByteArray &payload) {
                         audioTags.append({ts, payload});
                     });
    QObject::connect(&pub, &LibreConnect::LiveMediaPublisher::videoTagReady, &pub,
                     [&videoTags](quint32 ts, const QByteArray &payload) {
                         videoTags.append({ts, payload});
                     });

    QVERIFY(pub.startAudio());
    QVERIFY(pub.startVideo());
    QVERIFY(pub.isAudioRunning());
    QVERIFY(pub.isVideoRunning());

    QTRY_VERIFY_WITH_TIMEOUT(audioTags.size() >= 3 && videoTags.size() >= 2, 5000);

    // Verify LiveFrameDemuxer::mux -> demux round trip on captured FLV tags
    const QByteArray muxedAudio = LibreConnect::LiveFrameDemuxer::mux(
        0x03, audioTags.first().first, QStringLiteral("nsID_7"), audioTags.first().second);
    const auto demuxedAudio = LibreConnect::LiveFrameDemuxer::demux(muxedAudio);
    QVERIFY(demuxedAudio.valid);
    QCOMPARE(demuxedAudio.frameType, static_cast<std::uint8_t>(0x03));
    QCOMPARE(demuxedAudio.nsId, QStringLiteral("nsID_7"));
    QCOMPARE(demuxedAudio.timestampMs, audioTags.first().first);
    QCOMPARE(demuxedAudio.payload, audioTags.first().second);

    // Stop audio (simulating mute) and restart -> timestamps must stay monotonic (>= lastPreMuteTs)
    const quint32 lastPreMuteTs = audioTags.last().first;
    const int preCount = audioTags.size();
    pub.stopAudio();
    QVERIFY(!pub.isAudioRunning());
    QVERIFY(pub.isVideoRunning()); // independent pipeline unaffected

    QVERIFY(pub.startAudio());
    QTRY_VERIFY_WITH_TIMEOUT(audioTags.size() >= preCount + 2, 5000);
    QVERIFY(audioTags.at(preCount).first >= lastPreMuteTs);
    for (int i = 1; i < audioTags.size(); ++i) {
        QVERIFY(audioTags.at(i).first >= audioTags.at(i - 1).first);
    }

    pub.stopAll();
    QVERIFY(!pub.isAudioRunning());
    QVERIFY(!pub.isVideoRunning());

    // 4) Process exit / error cleanup (deferred QProcess destruction must not UAF and must emit error cleanly)
    LibreConnect::LiveMediaPublisher failPub;
    failPub.setDummyModeForTest(false);
    QSignalSpy audioErrSpy(&failPub, &LibreConnect::LiveMediaPublisher::audioError);
    QSignalSpy videoErrSpy(&failPub, &LibreConnect::LiveMediaPublisher::videoError);
    failPub.startAudio(QStringLiteral("/dev/nonexistent_lc_audio_test"), QStringLiteral("alsa"), true);
    failPub.startVideo(QStringLiteral("/dev/nonexistent_lc_video_test"), QStringLiteral("v4l2"), false);
    QTRY_VERIFY_WITH_TIMEOUT(audioErrSpy.count() >= 1 && videoErrSpy.count() >= 1, 5000);
    QCoreApplication::processEvents(); // Flush deferred QTimer::singleShot process cleanup
    QVERIFY(!failPub.isAudioRunning());
    QVERIFY(!failPub.isVideoRunning());
}

void LiveTests::testPublishRightsDetectionFromSoSync()
{
    // 1) Verify LIBRECONNECT_LIVE_DEBUG gating on LiveRoomBootstrap::observerScriptSource()
    const QByteArray prevDebug = qgetenv("LIBRECONNECT_LIVE_DEBUG");
    const auto restoreDebug = qScopeGuard([&prevDebug]() {
        if (prevDebug.isNull()) {
            qunsetenv("LIBRECONNECT_LIVE_DEBUG");
        } else {
            qputenv("LIBRECONNECT_LIVE_DEBUG", prevDebug);
        }
    });

    qunsetenv("LIBRECONNECT_LIVE_DEBUG");
    const QString scriptOff = LibreConnect::LiveRoomBootstrap::observerScriptSource();
    QVERIFY(scriptOff.contains(QStringLiteral("var lcWireDebug = false;")));
    QVERIFY(scriptOff.contains(QStringLiteral("lcRedactWireText")));

    qputenv("LIBRECONNECT_LIVE_DEBUG", "1");
    const QString scriptOn = LibreConnect::LiveRoomBootstrap::observerScriptSource();
    QVERIFY(scriptOn.contains(QStringLiteral("var lcWireDebug = true;")));
    QVERIFY(scriptOn.contains(QStringLiteral("[LiveDebug WSOut Text]")));
    QVERIFY(scriptOn.contains(QStringLiteral("[LiveDebug WSOut Bin]")));

    // Verify observerScriptSource executes cleanly in QJSEngine and redacts tokens/tickets
    {
        QQmlEngine jsEngine;
        const QString harness = QStringLiteral(
            "(function() {"
            "  var logs = [];"
            "  var window = { location: { origin: 'https://vc2.shirazu.ac.ir', hostname: 'vc2.shirazu.ac.ir', href: 'https://vc2.shirazu.ac.ir/r1' }, addEventListener: function(){} };"
            "  var document = { title: 'Test', addEventListener: function(){} };"
            "  var console = { info: function(m) { logs.push(String(m)); } };"
            "  var sent = [];"
            "  function WebSocket(u) { this.url = u; }"
            "  WebSocket.CONNECTING = 0; WebSocket.OPEN = 1; WebSocket.CLOSING = 2; WebSocket.CLOSED = 3;"
            "  WebSocket.prototype.send = function(d) { sent.push(d); };"
            "  window.WebSocket = WebSocket;"
            "  %1\n"
            "  var ws = new window.WebSocket('wss://vc2.shirazu.ac.ir:1443/');"
            "  ws.send(JSON.stringify({ type: 'NCFunc', params: { ticket: 'SECRET_TKT', sessionToken: 'SECRET_TOK' } }));"
            "  ws.send('ticket=START_TKT&BREEZESESSION=BRZ123&ok=1');"
            "  ws.send(new Uint8Array([0x04, 0x00, 0x00, 0x00, 0x64, 0xAA, 0xBB]).buffer);"
            "  return logs.join('\\n');"
            "})();").arg(scriptOn);
        const QJSValue res = jsEngine.evaluate(harness);
        QVERIFY2(!res.isError(), qPrintable(res.toString()));
        const QString logged = res.toString();
        QVERIFY(logged.contains(QStringLiteral("[LiveDebug WSOut Text]")));
        QVERIFY(logged.contains(QStringLiteral("[LiveDebug WSOut Bin] len=7 hex=04 00 00 00 64 aa bb")));
        QVERIFY(!logged.contains(QStringLiteral("SECRET_TKT")));
        QVERIFY(!logged.contains(QStringLiteral("SECRET_TOK")));
        QVERIFY(!logged.contains(QStringLiteral("START_TKT")));
        QVERIFY(!logged.contains(QStringLiteral("BRZ123")));
        QVERIFY(logged.contains(QStringLiteral("<REDACTED>")));
    }

    // 2) Presenter defaults to canPublishAudio=true, canPublishVideo=true
    {
        LiveRoomClient presenterClient;
        const QJsonObject presenterLogin{
            {QStringLiteral("type"), QStringLiteral("NCSink")},
            {QStringLiteral("method"), QStringLiteral("onCommand")},
            {QStringLiteral("command"), QStringLiteral("loginHandler2")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("arg_0"), QJsonObject{
                    {QStringLiteral("command"), QStringLiteral("accepted")},
                    {QStringLiteral("userName"), QStringLiteral("Teacher")},
                    {QStringLiteral("role"), QStringLiteral("presenter")},
                    {QStringLiteral("userID"), 200}
                }}
            }}
        };
        presenterClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(presenterLogin).toJson()));
        QVERIFY(presenterClient.canPublishAudio());
        QVERIFY(presenterClient.canPublishVideo());
    }

    // 3) Viewer (student) starts with false/false and updates via gShell_users, roomInfo, FtStage, onCommand
    LiveRoomClient studentClient;
    const QJsonObject viewerLogin{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onCommand")},
        {QStringLiteral("command"), QStringLiteral("loginHandler2")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("command"), QStringLiteral("accepted")},
                {QStringLiteral("userName"), QStringLiteral("Student")},
                {QStringLiteral("role"), QStringLiteral("viewer")},
                {QStringLiteral("userID"), 555}
            }}
        }}
    };
    studentClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(viewerLogin).toJson()));
    QVERIFY(studentClient.connected());
    QVERIFY(!studentClient.canPublishAudio());
    QVERIFY(!studentClient.canPublishVideo());

    // Discover FtStage pod from gShell_objects -> subscribes to FtStage SO
    const QJsonObject stagePodSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/gShell_objects")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("FtStage1")},
                {QStringLiteral("oldValue"), QJsonObject{
                    {QStringLiteral("arg_0"), QJsonObject{
                        {QStringLiteral("type"), QStringLiteral("FtStage")},
                        {QStringLiteral("podID"), QStringLiteral("FtStage1")}
                    }}
                }}
            }
        }}
    };
    studentClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(stagePodSync).toJson()));
    QVERIFY(studentClient.subscribedSharedObjectsForTest().contains(QStringLiteral("public/all/FtStage1")));
    QVERIFY(studentClient.subscribedSharedObjectsForTest().contains(QStringLiteral("public/all/FtStage")));

    // FtStage generic playback state ("video": true/false without userID/rights keys) must NOT grant/revoke student publish rights
    const QJsonObject stagePlaybackTrue{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/FtStage1")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("200")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("video"), true}
                }}
            }
        }}
    };
    studentClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(stagePlaybackTrue).toJson()));
    QVERIFY(!studentClient.canPublishVideo());

    // Per-user audioRights grant in gShell_users
    const QJsonObject userGrantSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/gShell_users")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("555")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("userID"), 555},
                    {QStringLiteral("fullName"), QStringLiteral("Student")},
                    {QStringLiteral("role"), QStringLiteral("viewer")},
                    {QStringLiteral("audioRights"), true}
                }}
            }
        }}
    };
    studentClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(userGrantSync).toJson()));
    QVERIFY(studentClient.canPublishAudio());
    QVERIFY(!studentClient.canPublishVideo());

    // Room-wide video grant via roomInfo
    const QJsonObject roomGrantSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/roomInfo")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("room")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("allParticipantsVideo"), true}
                }}
            }
        }}
    };
    studentClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(roomGrantSync).toJson()));
    QVERIFY(studentClient.canPublishAudio());
    QVERIFY(studentClient.canPublishVideo());

    // FtStage revokes participant video
    const QJsonObject stageRevokeSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/FtStage1")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("settings")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("allowParticipantVideo"), false}
                }}
            }
        }}
    };
    studentClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(stageRevokeSync).toJson()));
    QVERIFY(studentClient.canPublishAudio());
    QVERIFY(!studentClient.canPublishVideo());

    // onCommand rights update revokes audio and grants video
    const QJsonObject cmdRights{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onCommand")},
        {QStringLiteral("command"), QStringLiteral("onRightsChanged")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("userID"), 555},
                {QStringLiteral("canPublishAudio"), false},
                {QStringLiteral("canPublishVideo"), true}
            }}
        }}
    };
    studentClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(cmdRights).toJson()));
    QVERIFY(!studentClient.canPublishAudio());
    QVERIFY(studentClient.canPublishVideo());

    // Role promotion to presenter grants both
    const QJsonObject promoteSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("soName"), QStringLiteral("public/all/userList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{
                {QStringLiteral("code"), QStringLiteral("change")},
                {QStringLiteral("name"), QStringLiteral("555")},
                {QStringLiteral("newValue"), QJsonObject{
                    {QStringLiteral("userID"), 555},
                    {QStringLiteral("fullName"), QStringLiteral("Student")},
                    {QStringLiteral("role"), QStringLiteral("presenter")}
                }}
            }
        }}
    };
    studentClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(promoteSync).toJson()));
    QVERIFY(studentClient.canPublishAudio());
    QVERIFY(studentClient.canPublishVideo());
}

void LiveTests::testOutboundPublishProtocolAndSelfEchoGuard()
{
    LiveRoomClient client;
    if (client.mediaPublisherForTest()) {
        client.mediaPublisherForTest()->setDummyModeForTest(true);
        client.mediaPublisherForTest()->setSkipProcessSpawnForTest(true);
    }

    QList<QJsonObject> jsonOut;
    QList<QByteArray> binOut;
    client.setTestOutgoingHook([&jsonOut](const QJsonObject &obj) {
        jsonOut.append(obj);
    });
    client.setTestOutgoingBinaryHook([&binOut](const QByteArray &frame) {
        binOut.append(frame);
    });

    // Login as viewer 777 with explicit audio & video rights
    const QJsonObject loginMsg{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onCommand")},
        {QStringLiteral("command"), QStringLiteral("loginHandler2")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("command"), QStringLiteral("accepted")},
                {QStringLiteral("userName"), QStringLiteral("Student777")},
                {QStringLiteral("role"), QStringLiteral("viewer")},
                {QStringLiteral("userID"), 777},
                {QStringLiteral("canPublishAudio"), true},
                {QStringLiteral("canPublishVideo"), true}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(loginMsg).toJson()));
    QVERIFY(client.canPublishAudio());
    QVERIFY(client.canPublishVideo());

    jsonOut.clear();
    client.togglePublishAudio();

    // 1) Must emit NCFunc createNetStream for public/v1/cameraVoip_777
    QString pubNsId;
    for (const QJsonObject &o : jsonOut) {
        if (o.value(QStringLiteral("type")).toString() == QLatin1String("NCFunc")
            && o.value(QStringLiteral("method")).toString() == QLatin1String("createNetStream")) {
            pubNsId = o.value(QStringLiteral("nsId")).toString();
            QCOMPARE(o.value(QStringLiteral("streamName")).toString(), QStringLiteral("public/v1/cameraVoip_777"));
        }
    }
    QVERIFY(!pubNsId.isEmpty());
    QCOMPARE(client.publishStreamName(), QStringLiteral("public/v1/cameraVoip_777"));

    // 2) Simulate NsSync Success -> must emit NSFunc publish
    jsonOut.clear();
    const QJsonObject nsSuccess{
        {QStringLiteral("type"), QStringLiteral("NsSync")},
        {QStringLiteral("method"), QStringLiteral("onStatus")},
        {QStringLiteral("nsId"), pubNsId},
        {QStringLiteral("status"), QJsonObject{
            {QStringLiteral("code"), QStringLiteral("Success")}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(nsSuccess).toJson()));
    QVERIFY(client.publishingAudio());

    bool foundPublishCmd = false;
    for (const QJsonObject &o : jsonOut) {
        if (o.value(QStringLiteral("type")).toString() == QLatin1String("NSFunc")
            && o.value(QStringLiteral("method")).toString() == QLatin1String("publish")
            && o.value(QStringLiteral("nsId")).toString() == pubNsId) {
            QCOMPARE(o.value(QStringLiteral("publishType")).toString(), QStringLiteral("live"));
            QCOMPARE(o.value(QStringLiteral("streamName")).toString(), QStringLiteral("public/v1/cameraVoip_777"));
            foundPublishCmd = true;
        }
    }
    QVERIFY(foundPublishCmd);

    // 3) Self-stream echo guard in streamList SOSync
    jsonOut.clear();
    const QJsonObject streamEchoSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/streamList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_777")}},
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_200")}}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(streamEchoSync).toJson()));
    QCOMPARE(client.activeStreams().size(), 1);
    QCOMPARE(client.activeStreams().at(0).toMap().value(QStringLiteral("streamName")).toString(),
             QStringLiteral("public/v1/cameraVoip_200"));

    // 4) Outbound audio (0x03) + video (0x04) framing, chunking, and backpressure
    client.togglePublishVideo();
    QVERIFY(client.publishingVideo());

    binOut.clear();
    const QByteArray aacSeqHdr = QByteArrayLiteral("\xAF\x00\x12\x10");
    client.sendOutboundAudioTagForTest(100, aacSeqHdr);
    QCOMPARE(binOut.size(), 1);
    const auto dAudio = LibreConnect::LiveFrameDemuxer::demux(binOut.at(0));
    QVERIFY(dAudio.valid);
    QCOMPARE(dAudio.frameType, static_cast<std::uint8_t>(0x03));
    QCOMPARE(dAudio.nsId, pubNsId);
    QCOMPARE(dAudio.timestampMs, static_cast<quint32>(100));
    QCOMPARE(dAudio.payload, aacSeqHdr);

    // Multi-chunk 0x04 verification (> 16384 bytes)
    const QByteArray bigKeyframe(20000, 'K');
    const auto videoChunks = LiveRoomClient::buildOutboundVideoPayloads(bigKeyframe, 16384);
    QCOMPARE(videoChunks.size(), 2);
    QCOMPARE(static_cast<quint8>(videoChunks.at(0).at(0)), static_cast<quint8>(0x00));
    QCOMPARE(static_cast<quint8>(videoChunks.at(0).at(1)), static_cast<quint8>(0x01));
    QCOMPARE(static_cast<quint8>(videoChunks.at(1).at(0)), static_cast<quint8>(0x00));
    QCOMPARE(static_cast<quint8>(videoChunks.at(1).at(1)), static_cast<quint8>(0x00));
    QCOMPARE(videoChunks.at(0).mid(2) + videoChunks.at(1).mid(2), bigKeyframe);

    // Backpressure > 524288: drop delta P-frames, preserve keyframes, sequence headers, and audio
    binOut.clear();
    client.setTestSocketBytesToWrite(600000);
    client.sendOutboundVideoTagForTest(200, QByteArrayLiteral("\x27\x01\x00\x00\x10\xAA\xBB")); // P-frame -> dropped
    QCOMPARE(binOut.size(), 0);

    client.sendOutboundVideoTagForTest(210, QByteArrayLiteral("\x17\x00\x00\x00\x00\x01\x42")); // AVC seq hdr -> kept
    QCOMPARE(binOut.size(), 1);
    const auto dVidHdr = LibreConnect::LiveFrameDemuxer::demux(binOut.at(0));
    QVERIFY(dVidHdr.valid);
    QCOMPARE(dVidHdr.frameType, static_cast<std::uint8_t>(0x04));
    QCOMPARE(dVidHdr.payload.left(2), QByteArrayLiteral("\x00\x00"));
    QCOMPARE(dVidHdr.payload.mid(2), QByteArrayLiteral("\x17\x00\x00\x00\x00\x01\x42"));

    client.sendOutboundVideoTagForTest(220, QByteArrayLiteral("\x17\x01\x00\x00\x10\xCC\xDD")); // Keyframe -> kept
    QCOMPARE(binOut.size(), 2);

    client.sendOutboundAudioTagForTest(230, aacSeqHdr); // Audio -> kept even under backpressure
    QCOMPARE(binOut.size(), 3);
    client.setTestSocketBytesToWrite(-1);

    // 5) Mute / Unmute gating
    client.toggleMicMute();
    QVERIFY(client.micMuted());
    client.sendOutboundAudioTagForTest(240, QByteArrayLiteral("\x62\x01\x02"));
    QCOMPARE(binOut.size(), 3); // Dropped while muted
    client.toggleMicMute();
    QVERIFY(!client.micMuted());
    client.sendOutboundAudioTagForTest(250, QByteArrayLiteral("\x62\x01\x02"));
    QCOMPARE(binOut.size(), 4);

    // 6) Clean stopPublishing sends closeStream & deleteStream
    jsonOut.clear();
    client.stopPublishing();
    QVERIFY(!client.publishingAudio());
    QVERIFY(!client.publishingVideo());
    QVERIFY(client.publishStreamName().isEmpty());
    bool foundClose = false;
    bool foundDelete = false;
    for (const QJsonObject &o : jsonOut) {
        if (o.value(QStringLiteral("method")).toString() == QLatin1String("closeStream")
            && o.value(QStringLiteral("nsId")).toString() == pubNsId) {
            foundClose = true;
        }
        if (o.value(QStringLiteral("method")).toString() == QLatin1String("deleteStream")
            && o.value(QStringLiteral("nsId")).toString() == pubNsId) {
            foundDelete = true;
        }
    }
    QVERIFY(foundClose);
    QVERIFY(foundDelete);

    // 7) NsSync NetStream.Publish.Rejected handling
    jsonOut.clear();
    client.togglePublishAudio();
    QString pubNsId2;
    for (const QJsonObject &o : jsonOut) {
        if (o.value(QStringLiteral("method")).toString() == QLatin1String("createNetStream")) {
            pubNsId2 = o.value(QStringLiteral("nsId")).toString();
        }
    }
    QVERIFY(!pubNsId2.isEmpty());
    const QJsonObject nsRejected{
        {QStringLiteral("type"), QStringLiteral("NsSync")},
        {QStringLiteral("method"), QStringLiteral("onStatus")},
        {QStringLiteral("nsId"), pubNsId2},
        {QStringLiteral("status"), QJsonObject{
            {QStringLiteral("code"), QStringLiteral("NetStream.Publish.Rejected")}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(nsRejected).toJson()));
    QVERIFY(!client.publishError().isEmpty());
    QVERIFY(!client.publishingAudio());
    QVERIFY(client.publishStreamName().isEmpty());

    // 8) Self-stream echo guard must NOT collide when userID is a numeric prefix of another user (77 vs 777)
    LiveRoomClient prefixClient;
    if (prefixClient.mediaPublisherForTest()) {
        prefixClient.mediaPublisherForTest()->setDummyModeForTest(true);
        prefixClient.mediaPublisherForTest()->setSkipProcessSpawnForTest(true);
    }
    const QJsonObject login77{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onCommand")},
        {QStringLiteral("command"), QStringLiteral("loginHandler2")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("command"), QStringLiteral("accepted")},
                {QStringLiteral("userName"), QStringLiteral("Student77")},
                {QStringLiteral("role"), QStringLiteral("viewer")},
                {QStringLiteral("userID"), 77},
                {QStringLiteral("canPublishAudio"), true}
            }}
        }}
    };
    prefixClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(login77).toJson()));
    prefixClient.togglePublishAudio();
    const QJsonObject prefixEchoSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/streamList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_77")}},
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_777")}}
        }}
    };
    prefixClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(prefixEchoSync).toJson()));
    QCOMPARE(prefixClient.activeStreams().size(), 1);
    QCOMPARE(prefixClient.activeStreams().at(0).toMap().value(QStringLiteral("streamName")).toString(),
             QStringLiteral("public/v1/cameraVoip_777"));
}

void LiveTests::testWebViewBootstrapFallbackAndHtmlConnect()
{
    // 1) Parent-domain + HttpOnly + SSO cookies are preserved by WebSessionManager
    WebSessionManager session;
    QNetworkCookie parentCookie(QByteArrayLiteral("SSO_PARENT"), QByteArrayLiteral("parent_secret"));
    parentCookie.setDomain(QStringLiteral(".example.edu"));
    parentCookie.setPath(QStringLiteral("/"));
    parentCookie.setHttpOnly(true);
    session.injectCookieForTest(parentCookie);

    QNetworkCookie hostBreeze(QByteArrayLiteral("BREEZESESSION"), QByteArrayLiteral("breez_host_tok"));
    hostBreeze.setDomain(QStringLiteral("vc2.example.edu"));
    hostBreeze.setPath(QString()); // empty path must normalize cleanly
    hostBreeze.setHttpOnly(true);
    hostBreeze.setSecure(true);
    session.injectCookieForTest(hostBreeze);

    QNetworkCookie portalCookie(QByteArrayLiteral("ASP.NET_SessionId"), QByteArrayLiteral("sess_portal_tok"));
    portalCookie.setDomain(QStringLiteral("sess.example.edu"));
    portalCookie.setPath(QStringLiteral("/"));
    portalCookie.setHttpOnly(true);
    session.injectCookieForTest(portalCookie);

    const QList<QNetworkCookie> vcCookies = session.cookiesForHost(QStringLiteral("vc2.example.edu"));
    QCOMPARE(vcCookies.size(), 2);
    QCOMPARE(session.breezeSessionForHost(QStringLiteral("vc2.example.edu")), QStringLiteral("breez_host_tok"));
    const QByteArray vcHeader = session.cookieHeaderForHost(QStringLiteral("vc2.example.edu"));
    QVERIFY(vcHeader.contains("SSO_PARENT=parent_secret"));
    QVERIFY(vcHeader.contains("BREEZESESSION=breez_host_tok"));
    QCOMPARE(session.allCookies().size(), 3);

    // 2) connectWithBootstrapHtml: login-page HTML & empty HTML fail cleanly without emitting fallback loop
    LiveRoomClient client;
    QSignalSpy webFetchSpy(&client, &LiveRoomClient::freshBootstrapFromWebViewRequested);

    const QString loginHtml = QStringLiteral("<html><head><title>Adobe Connect Login</title></head><body>/system/login</body></html>");
    QVERIFY(!client.connectWithBootstrapHtml(loginHtml,
                                             QStringLiteral("https://vc2.example.edu/system/login"),
                                             QStringLiteral("https://vc2.example.edu/r123/")));
    QVERIFY(!client.connecting());
    QCOMPARE(client.statusText(), QStringLiteral("دریافت اطلاعات ورود ناموفق بود"));
    QVERIFY(!client.lastError().isEmpty());
    QCOMPARE(webFetchSpy.count(), 0);

    QVERIFY(!client.connectWithBootstrapHtml(QString(), QString(), QStringLiteral("https://vc2.example.edu/r123/")));
    QVERIFY(!client.connecting());
    QCOMPARE(client.statusText(), QStringLiteral("دریافت اطلاعات ورود ناموفق بود"));
    QCOMPARE(webFetchSpy.count(), 0);

    // 3) connectWithBootstrapHtml: valid HTML bootstrap succeeds and starts WebSocket handshake
    const QString validHtml = QStringLiteral(
        "<html><head><title>کلاس مدار</title></head><body><script>"
        "var roomNameForMobile = 'کلاس مدار';"
        "var swfParam = 'swfUrl=https%3A%2F%2Fvc2.example.edu%2Fcommon%2Fshell.swf%3Fticket%3Dfreshticket123456%26appInstance%3D7%2F53390544%2F%26connector_proto%3Dwss%3A1443';"
        "</script></body></html>");
    QVERIFY(client.connectWithBootstrapHtml(validHtml,
                                            QStringLiteral("https://vc2.example.edu/r123/?html-view=true"),
                                            QStringLiteral("https://vc2.example.edu/r123/")));
    QVERIFY(client.connecting());
    QVERIFY(client.lastError().isEmpty());
    QCOMPARE(client.serverHost(), QStringLiteral("vc2.example.edu"));
    QCOMPARE(client.roomName(), QStringLiteral("کلاس مدار"));

    // Rejecting the fresh ticket must NOT trigger a second WebView fallback (no infinite loop)
    const QJsonObject rejectedMsg{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onStatus")},
        {QStringLiteral("status"), QJsonObject{{QStringLiteral("code"), QStringLiteral("NetConnection.Connect.Rejected")}}}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(rejectedMsg).toJson()));
    QCOMPARE(webFetchSpy.count(), 0);
    QVERIFY(!client.connecting());
    QVERIFY(!client.lastError().isEmpty());

    // 4) Captured ticket rejected -> emits freshBootstrapFromWebViewRequested once; reset after disconnectFromRoom()
    client.disconnectFromRoom();
    QVariantMap captured;
    captured.insert(QStringLiteral("rawSwfParam"),
                    QStringLiteral("swfUrl=https%3A%2F%2Fvc2.example.edu%2Fcommon%2Fshell.swf%3Fticket%3Dstaleticket123456%26appInstance%3D7%2F53390544%2F%26connector_proto%3Dwss%3A1443"));
    captured.insert(QStringLiteral("originUrl"), QStringLiteral("https://vc2.example.edu"));
    captured.insert(QStringLiteral("host"), QStringLiteral("vc2.example.edu"));
    QVERIFY(client.connectWithBootstrap(captured, QStringLiteral("https://vc2.example.edu/r123/?html-view=true"), &session));
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(rejectedMsg).toJson()));
    QCOMPARE(webFetchSpy.count(), 1);
    QCOMPARE(webFetchSpy.at(0).at(0).toString(), QStringLiteral("https://vc2.example.edu/r123/?html-view=true"));
    QVERIFY(client.connecting());
    QVERIFY(client.lastError().isEmpty());

    // Second rejection before disconnectFromRoom does not re-emit
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(rejectedMsg).toJson()));
    QCOMPARE(webFetchSpy.count(), 1);
    QVERIFY(!client.connecting());

    // Full disconnect resets m_didWebViewFetchFallback so a later attempt can fall back again
    client.disconnectFromRoom();
    QVERIFY(client.connectWithBootstrap(captured, QStringLiteral("https://vc2.example.edu/r123/?html-view=true"), &session));
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(rejectedMsg).toJson()));
    QCOMPARE(webFetchSpy.count(), 2);

    // 5) startHttpBootstrap() hitting login page emits freshBootstrapFromWebViewRequested instead of immediate failure
    QNetworkCookie localHttpOnly(QByteArrayLiteral("BREEZESESSION"), QByteArrayLiteral("http_only_local_tok"));
    localHttpOnly.setDomain(QStringLiteral("127.0.0.1"));
    localHttpOnly.setPath(QStringLiteral("/"));
    localHttpOnly.setHttpOnly(true);
    session.injectCookieForTest(localHttpOnly);

    QTcpServer srv;
    QVERIFY(srv.listen(QHostAddress::LocalHost, 0));
    QStringList seenHttpReqs;
    QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, &seenHttpReqs]() {
        while (QTcpSocket *sock = srv.nextPendingConnection()) {
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, &seenHttpReqs]() {
                const QByteArray raw = sock->readAll();
                seenHttpReqs.append(QString::fromUtf8(raw));
                const QByteArray body = "<html><head><title>Adobe Connect Login</title></head><body>/system/login</body></html>";
                const QByteArray resp =
                    "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nContent-Length: "
                    + QByteArray::number(body.size())
                    + "\r\nConnection: close\r\n\r\n" + body;
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    LiveRoomClient httpClient;
    QSignalSpy httpFetchSpy(&httpClient, &LiveRoomClient::freshBootstrapFromWebViewRequested);
    const QString localRoomUrl = QStringLiteral("http://127.0.0.1:%1/r123/").arg(srv.serverPort());
    httpClient.connectToRoom(localRoomUrl, &session);
    QVERIFY(httpFetchSpy.wait(4000));
    QCOMPARE(httpFetchSpy.count(), 1);
    QCOMPARE(httpFetchSpy.at(0).at(0).toString(), localRoomUrl + QStringLiteral("?html-view=true"));
    QVERIFY(httpClient.connecting());
    QVERIFY(!seenHttpReqs.isEmpty());
    QVERIFY(seenHttpReqs.at(0).contains(QStringLiteral("BREEZESESSION=http_only_local_tok")));
}

void LiveTests::testAppSettingsAutoRecordLiveSessions()
{
    QVERIFY(QStandardPaths::isTestModeEnabled());

    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QString prevOrg = QCoreApplication::organizationName();
    const QString prevApp = QCoreApplication::applicationName();
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, cfgDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, cfgDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("LibreConnectTest"));
    QCoreApplication::setApplicationName(QStringLiteral("AutoRecordSettingsTest"));
    auto restore = qScopeGuard([this, prevOrg, prevApp]() {
        {
            QSettings cleanup;
            cleanup.clear();
            cleanup.sync();
        }
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_testConfigDir.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_testConfigDir.path());
        QCoreApplication::setOrganizationName(prevOrg);
        QCoreApplication::setApplicationName(prevApp);
    });

    {
        QSettings s;
        s.clear();
        s.sync();
    }

    AppSettings settings;
    QCOMPARE(settings.autoRecordLiveSessions(), false);

    QSignalSpy spy(&settings, &AppSettings::autoRecordLiveSessionsChanged);
    settings.setAutoRecordLiveSessions(true);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(settings.autoRecordLiveSessions(), true);
    QCOMPARE(QSettings().value(QStringLiteral("live/autoRecordSessions")).toBool(), true);

    AppSettings reloaded;
    QCOMPARE(reloaded.autoRecordLiveSessions(), true);

    reloaded.resetToDefaults();
    QCOMPARE(reloaded.autoRecordLiveSessions(), false);
    QCOMPARE(QSettings().value(QStringLiteral("live/autoRecordSessions")).toBool(), false);
}

void LiveTests::testLiveSessionRecorderRoundTrip()
{
    auto buildWsFrame = [](std::uint8_t frameType, quint32 ts, const QByteArray &nsId, const QByteArray &payload) {
        QByteArray out;
        out.append(static_cast<char>(frameType));
        out.append(static_cast<char>((ts >> 24) & 0xFF));
        out.append(static_cast<char>((ts >> 16) & 0xFF));
        out.append(static_cast<char>((ts >> 8) & 0xFF));
        out.append(static_cast<char>(ts & 0xFF));
        const quint32 idLen = static_cast<quint32>(nsId.size());
        out.append(static_cast<char>((idLen >> 24) & 0xFF));
        out.append(static_cast<char>((idLen >> 16) & 0xFF));
        out.append(static_cast<char>((idLen >> 8) & 0xFF));
        out.append(static_cast<char>(idLen & 0xFF));
        out.append(nsId);
        out.append(payload);
        return out;
    };

    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    // 1) Empty recording guard: starting and stopping with 0 media bytes must NOT create a .zip or leave staging
    {
        LiveRoomClient emptyClient;
        emptyClient.setRecordingOutputDir(dlDir.path());
        const QJsonObject loginOk{
            {QStringLiteral("type"), QStringLiteral("NCSink")},
            {QStringLiteral("method"), QStringLiteral("onCommand")},
            {QStringLiteral("command"), QStringLiteral("loginHandler2")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("arg_0"), QJsonObject{
                    {QStringLiteral("command"), QStringLiteral("accepted")},
                    {QStringLiteral("userName"), QStringLiteral("Ali")},
                    {QStringLiteral("role"), QStringLiteral("viewer")},
                    {QStringLiteral("userID"), 10},
                    {QStringLiteral("registerMeetingValues"), QJsonObject{
                        {QStringLiteral("name"), QStringLiteral("EmptyRoom")}
                    }}
                }}
            }}
        };
        emptyClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(loginOk).toJson()));
        QVERIFY(emptyClient.connected());
        QCOMPARE(emptyClient.recordingState(), static_cast<int>(LiveRoomClient::RecordingIdle));

        QVERIFY(emptyClient.startRecording());
        QCOMPARE(emptyClient.recordingState(), static_cast<int>(LiveRoomClient::RecordingActive));
        QVERIFY(emptyClient.isRecording());

        emptyClient.stopRecording();
        QCOMPARE(emptyClient.recordingState(), static_cast<int>(LiveRoomClient::RecordingIdle));
        QVERIFY(emptyClient.lastRecordedZipPath().isEmpty());
        QVERIFY(QDir(dlDir.path()).entryList({QStringLiteral("*.zip")}, QDir::Files).isEmpty());
        QVERIFY(QDir(dlDir.path()).entryList({QStringLiteral(".lc_rec_*")}, QDir::Dirs | QDir::Hidden).isEmpty());
    }

    // 2) Auto-record + audio/screenshare/chat capture + disconnect finalization + TimelineEngine extraction
    LiveRoomClient client;
    client.setAutoRecordLiveSessions(true);
    client.setRecordingOutputDir(dlDir.path());

    const QJsonObject loginAuto{
        {QStringLiteral("type"), QStringLiteral("NCSink")},
        {QStringLiteral("method"), QStringLiteral("onCommand")},
        {QStringLiteral("command"), QStringLiteral("loginHandler2")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("command"), QStringLiteral("accepted")},
                {QStringLiteral("userName"), QStringLiteral("Ali")},
                {QStringLiteral("role"), QStringLiteral("viewer")},
                {QStringLiteral("userID"), 1001},
                {QStringLiteral("registerMeetingValues"), QJsonObject{
                    {QStringLiteral("name"), QStringLiteral("کلاس ریاضی: ۱")}
                }}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(loginAuto).toJson()));
    QVERIFY(client.connected());
    QCOMPARE(client.recordingState(), static_cast<int>(LiveRoomClient::RecordingActive));
    QVERIFY(client.isRecording());

    const QJsonObject streamSync{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/streamList")},
        {QStringLiteral("changeList"), QJsonArray{
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/cameraVoip_0")}},
            QJsonObject{{QStringLiteral("code"), QStringLiteral("change")}, {QStringLiteral("name"), QStringLiteral("public/v1/screenshare_10")}}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(streamSync).toJson()));

    // Feed audio tags (Nellymoser 0x62 at ts=1000, ts=2500)
    const QByteArray nellyFrame1(120, '\x11');
    QByteArray nellyPayload1 = QByteArrayLiteral("\x62") + nellyFrame1;
    const QByteArray nellyFrame2(120, '\x22');
    QByteArray nellyPayload2 = QByteArrayLiteral("\x62") + nellyFrame2;
    client.ingestBinaryMessageForTest(buildWsFrame(0x08, 1000, "nsID_0", nellyPayload1));
    client.ingestBinaryMessageForTest(buildWsFrame(0x08, 2500, "nsID_0", nellyPayload2));

    // Feed screenshare video tags (AVC seq header + keyframe, spanning 1500ms)
    const QByteArray avcSeqHdr = QByteArrayLiteral("\x17\x00\x00\x00\x00\x01\x42\x00\x1E\xFF\xE1\x00\x04\x67\x42\x00\x1E\x01\x00\x02\x68\xCE");
    const QByteArray avcKeyframe = QByteArrayLiteral("\x17\x01\x00\x00\x00\x00\x00\x00\x08\x65\x88\x84\x21\xA0\x11\x22\x33") + QByteArray(512, 'V');
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 1000, "nsID_1", QByteArrayLiteral("\x00\x00") + avcSeqHdr));
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 2500, "nsID_1", QByteArrayLiteral("\x00\x00") + avcKeyframe));

    // Feed chat messages (including XML special characters, invalid XML 1.0 control chars, and Persian)
    const QJsonObject chatMsg1{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/2_message")},
        {QStringLiteral("cmdString"), QStringLiteral("message")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("msgID"), QStringLiteral("rec_c1")},
                {QStringLiteral("fromName"), QStringLiteral("استاد کرمی")},
                {QStringLiteral("fromPID"), QStringLiteral("4201")},
                {QStringLiteral("color"), QStringLiteral("#ff0000")},
                {QStringLiteral("text"), QStringLiteral("سلام بچه‌ها & خوش آمدید — \"نکته\" < ۳\x07\x0B\x0C")}
            }}
        }}
    };
    const QJsonObject chatMsg2{
        {QStringLiteral("type"), QStringLiteral("SOSync")},
        {QStringLiteral("name"), QStringLiteral("public/all/2_message")},
        {QStringLiteral("cmdString"), QStringLiteral("message")},
        {QStringLiteral("params"), QJsonObject{
            {QStringLiteral("arg_0"), QJsonObject{
                {QStringLiteral("msgID"), QStringLiteral("rec_c2")},
                {QStringLiteral("fromName"), QStringLiteral("دانشجو")},
                {QStringLiteral("text"), QStringLiteral("پیام دوم بعد از کاراکتر کنترلی")}
            }}
        }}
    };
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(chatMsg1).toJson()));
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(chatMsg2).toJson()));
    QVERIFY(client.recordingBytesWritten() > 0);

    // Disconnect while recording -> must finalize cleanly into .zip
    QSignalSpy savedSpy(&client, &LiveRoomClient::recordingSaved);
    client.disconnectFromRoom();
    QVERIFY(!client.connected());
    QTRY_COMPARE_WITH_TIMEOUT(savedSpy.count(), 1, 5000);
    QCOMPARE(client.recordingState(), static_cast<int>(LiveRoomClient::RecordingSaved));

    const QString zip1 = savedSpy.at(0).at(0).toString();
    QCOMPARE(zip1, client.lastRecordedZipPath());
    QVERIFY(QFileInfo::exists(zip1));
    QVERIFY(QFileInfo(zip1).fileName().startsWith(QStringLiteral("کلاس ریاضی- ۱_")));
    QVERIFY(zip1.endsWith(QStringLiteral(".zip")));
    QVERIFY(QDir(dlDir.path()).entryList({QStringLiteral(".lc_rec_*")}, QDir::Dirs | QDir::Hidden).isEmpty());

    // Extract with TimelineEngine::extractZip and validate all contents
    QTemporaryDir extractDir;
    QVERIFY(extractDir.isValid());
    QString extractErr;
    QVERIFY2(TimelineEngine::extractZip(zip1, extractDir.path(), extractErr), qPrintable(extractErr));

    const QDir exDir(extractDir.path());
    QVERIFY(exDir.exists(QStringLiteral("cameraVoip_0.flv")));
    QVERIFY(exDir.exists(QStringLiteral("cameraVoip_0.xml")));
    QVERIFY(exDir.exists(QStringLiteral("screenshare_0.flv")));
    QVERIFY(exDir.exists(QStringLiteral("screenshare_0.xml")));
    QVERIFY(exDir.exists(QStringLiteral("ftchat_live.xml")));

    const QDateTime audioDt = TimelineEngine::parseStartTimeFromXml(exDir.filePath(QStringLiteral("cameraVoip_0.xml")));
    const QDateTime videoDt = TimelineEngine::parseStartTimeFromXml(exDir.filePath(QStringLiteral("screenshare_0.xml")));
    const QDateTime chatDt = TimelineEngine::parseStartTimeFromXml(exDir.filePath(QStringLiteral("ftchat_live.xml")));
    QVERIFY(audioDt.isValid());
    QVERIFY(videoDt.isValid());
    QVERIFY(chatDt.isValid());

    struct ParsedFlvTag {
        quint8 tagType = 0;
        quint32 timestampMs = 0;
        QByteArray payload;
    };
    auto readFlvTags = [](const QByteArray &bytes) {
        QList<ParsedFlvTag> out;
        LibreConnect::LiveFlvTagReader reader;
        QObject::connect(&reader, &LibreConnect::LiveFlvTagReader::tagParsed, &reader,
                         [&out](quint8 tagType, quint32 timestampMs, const QByteArray &payload) {
                             out.append(ParsedFlvTag{tagType, timestampMs, payload});
                         });
        reader.feed(bytes);
        return out;
    };

    {
        QFile fAudio(exDir.filePath(QStringLiteral("cameraVoip_0.flv")));
        QVERIFY(fAudio.open(QIODevice::ReadOnly));
        const QByteArray audioBytes = fAudio.readAll();
        QVERIFY(audioBytes.startsWith(QByteArrayLiteral("FLV\x01\x04\x00\x00\x00\x09\x00\x00\x00\x00")));
        const auto tags = readFlvTags(audioBytes);
        QCOMPARE(tags.size(), 2);
        QCOMPARE(tags.at(0).tagType, static_cast<quint8>(0x08));
        QCOMPARE(tags.at(0).timestampMs, static_cast<quint32>(0));
        QCOMPARE(tags.at(0).payload, nellyPayload1);
        QCOMPARE(tags.at(1).timestampMs, static_cast<quint32>(1500));
        QCOMPARE(tags.at(1).payload, nellyPayload2);
    }

    {
        QFile fVideo(exDir.filePath(QStringLiteral("screenshare_0.flv")));
        QVERIFY(fVideo.open(QIODevice::ReadOnly));
        const QByteArray videoBytes = fVideo.readAll();
        QVERIFY(videoBytes.startsWith(QByteArrayLiteral("FLV\x01\x01\x00\x00\x00\x09\x00\x00\x00\x00")));
        const auto tags = readFlvTags(videoBytes);
        QCOMPARE(tags.size(), 2);
        QCOMPARE(tags.at(0).tagType, static_cast<quint8>(0x09));
        QCOMPARE(tags.at(0).timestampMs, static_cast<quint32>(0));
        QCOMPARE(tags.at(0).payload, avcSeqHdr);
        QCOMPARE(tags.at(1).timestampMs, static_cast<quint32>(1500));
        QCOMPARE(tags.at(1).payload, avcKeyframe);
    }

    const QVector<LibreConnect::ChatEntry> parsedChats =
        TimelineEngine::parseChatXml(exDir.filePath(QStringLiteral("ftchat_live.xml")), chatDt);
    QCOMPARE(parsedChats.size(), 2);
    QCOMPARE(parsedChats.at(0).sender, QStringLiteral("استاد کرمی"));
    QCOMPARE(parsedChats.at(0).text, QStringLiteral("سلام بچه‌ها & خوش آمدید — \"نکته\" < ۳"));
    QCOMPARE(parsedChats.at(0).color, QStringLiteral("#ff0000"));
    QVERIFY(parsedChats.at(0).recordingTimeSec >= 0.0);
    QCOMPARE(parsedChats.at(1).sender, QStringLiteral("دانشجو"));
    QCOMPARE(parsedChats.at(1).text, QStringLiteral("پیام دوم بعد از کاراکتر کنترلی"));

    if (!QStandardPaths::findExecutable(QStringLiteral("unzip")).isEmpty()) {
        QProcess unzipTest;
        unzipTest.start(QStringLiteral("unzip"), {QStringLiteral("-tq"), zip1});
        QVERIFY(unzipTest.waitForFinished(10000));
        QCOMPARE(unzipTest.exitStatus(), QProcess::NormalExit);
        QCOMPARE(unzipTest.exitCode(), 0);
    }

    if (!QStandardPaths::findExecutable(QStringLiteral("ffprobe")).isEmpty()) {
        bool hasAudio = false;
        bool hasVideo = false;
        const double audioDur = TimelineEngine::probeDuration(
            exDir.filePath(QStringLiteral("cameraVoip_0.flv")), hasAudio, hasVideo);
        QVERIFY(hasAudio);
        QVERIFY(!hasVideo);
        QVERIFY(audioDur > 0.5);

        bool screenHasAudio = false;
        bool screenHasVideo = false;
        const double screenDur = TimelineEngine::probeDuration(
            exDir.filePath(QStringLiteral("screenshare_0.flv")), screenHasAudio, screenHasVideo);
        QVERIFY(!screenHasAudio);
        QVERIFY(screenHasVideo);
        QVERIFY(screenDur > 0.5);

        // End-to-end TimelineEngine::openZip() load verification
        TimelineEngine tl;
        QSignalSpy readySpy(&tl, &TimelineEngine::timelineReady);
        tl.openZip(zip1);
        QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 15000);
        QVERIFY(tl.loaded());
        QVERIFY(tl.errorMessage().isEmpty());
        QCOMPARE(tl.audioSegments().size(), 1);
        QCOMPARE(tl.videoSegments().size(), 1);
        QCOMPARE(tl.chatModel()->totalCount(), 2);
    }

    // 3) Filename deduplication + mid-stream manual recording (prepends cached AAC/AVC init headers)
    client.setAutoRecordLiveSessions(false);
    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(loginAuto).toJson()));
    QCOMPARE(client.recordingState(), static_cast<int>(LiveRoomClient::RecordingIdle));

    client.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(streamSync).toJson()));
    const QByteArray aacSeqHdr = QByteArrayLiteral("\xAF\x00\x12\x10");
    const QByteArray aacRaw = QByteArrayLiteral("\xAF\x01\xDE\xAD\xBE\xEF") + QByteArray(128, 'A');
    const QByteArray avcPFrame = QByteArrayLiteral("\x27\x01\x00\x00\x21\x41\x9A") + QByteArray(512, 'P');

    // Init tags arrive BEFORE manual recording starts
    client.ingestBinaryMessageForTest(buildWsFrame(0x08, 100, "nsID_0", aacSeqHdr));
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 100, "nsID_1", QByteArrayLiteral("\x00\x00") + avcSeqHdr));
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 200, "nsID_1", QByteArrayLiteral("\x00\x00") + avcKeyframe));

    QVERIFY(client.startRecording());
    client.ingestBinaryMessageForTest(buildWsFrame(0x08, 5000, "nsID_0", aacRaw));
    client.ingestBinaryMessageForTest(buildWsFrame(0x04, 5000, "nsID_1", QByteArrayLiteral("\x00\x00") + avcPFrame));

    QSignalSpy savedSpy2(&client, &LiveRoomClient::recordingSaved);
    client.stopRecording();
    QTRY_COMPARE_WITH_TIMEOUT(savedSpy2.count(), 1, 5000);
    const QString zip2 = savedSpy2.at(0).at(0).toString();
    QVERIFY(zip2 != zip1);
    QVERIFY(QFileInfo::exists(zip2));

    QTemporaryDir extractDir2;
    QVERIFY(extractDir2.isValid());
    QVERIFY2(TimelineEngine::extractZip(zip2, extractDir2.path(), extractErr), qPrintable(extractErr));
    {
        QFile fAudio2(QDir(extractDir2.path()).filePath(QStringLiteral("cameraVoip_0.flv")));
        QVERIFY(fAudio2.open(QIODevice::ReadOnly));
        const auto tags = readFlvTags(fAudio2.readAll());
        QCOMPARE(tags.size(), 2);
        QCOMPARE(tags.at(0).payload, aacSeqHdr);
        QCOMPARE(tags.at(1).payload, aacRaw);
    }
    {
        QFile fVideo2(QDir(extractDir2.path()).filePath(QStringLiteral("screenshare_0.flv")));
        QVERIFY(fVideo2.open(QIODevice::ReadOnly));
        const auto tags = readFlvTags(fVideo2.readAll());
        QCOMPARE(tags.size(), 3);
        QCOMPARE(tags.at(0).payload, avcSeqHdr);
        QCOMPARE(tags.at(1).payload, avcKeyframe);
        QCOMPARE(tags.at(2).payload, avcPFrame);
    }

    LibraryModel lib;
    lib.setDownloadsDir(dlDir.path());
    lib.refresh();
    QCOMPARE(lib.totalCount(), 2);

    // 4) Error state when output directory cannot be created (path collides with regular file)
    {
        QTemporaryDir errDir;
        QVERIFY(errDir.isValid());
        const QString blockingFile = QDir(errDir.path()).filePath(QStringLiteral("not_a_dir"));
        QFile f(blockingFile);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("x");
        f.close();

        LiveRoomClient errClient;
        errClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(loginAuto).toJson()));
        QVERIFY(!errClient.startRecording(blockingFile));
        QCOMPARE(errClient.recordingState(), static_cast<int>(LiveRoomClient::RecordingError));
        QVERIFY(!errClient.recordingError().isEmpty());
    }

    // 5) Quick-reconnect pending auto-record while previous recording is finalizing + no stale roomName leak
    {
        QTemporaryDir reconnectDir;
        QVERIFY(reconnectDir.isValid());
        LiveRoomClient recClient;
        recClient.setAutoRecordLiveSessions(true);
        recClient.setRecordingOutputDir(reconnectDir.path());

        recClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(loginAuto).toJson()));
        QVERIFY(recClient.isRecording());
        recClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(streamSync).toJson()));
        recClient.ingestBinaryMessageForTest(buildWsFrame(0x08, 1000, "nsID_0", nellyPayload1));
        recClient.ingestBinaryMessageForTest(buildWsFrame(0x08, 2000, "nsID_0", nellyPayload2));

        QSignalSpy firstSavedSpy(&recClient, &LiveRoomClient::recordingSaved);
        recClient.stopRecording();
        QCOMPARE(recClient.recordingState(), static_cast<int>(LiveRoomClient::RecordingFinalizing));

        // Immediately reconnect to a different room (without registerMeetingValues.name) while finalizing
        const QJsonObject loginRoomB{
            {QStringLiteral("type"), QStringLiteral("NCSink")},
            {QStringLiteral("method"), QStringLiteral("onCommand")},
            {QStringLiteral("command"), QStringLiteral("loginHandler2")},
            {QStringLiteral("params"), QJsonObject{
                {QStringLiteral("arg_0"), QJsonObject{
                    {QStringLiteral("command"), QStringLiteral("accepted")},
                    {QStringLiteral("userName"), QStringLiteral("Ali")},
                    {QStringLiteral("role"), QStringLiteral("viewer")},
                    {QStringLiteral("userID"), 1002}
                }}
            }}
        };
        recClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(loginRoomB).toJson()));
        QTRY_COMPARE_WITH_TIMEOUT(firstSavedSpy.count(), 1, 5000);
        QTRY_COMPARE_WITH_TIMEOUT(recClient.recordingState(), static_cast<int>(LiveRoomClient::RecordingActive), 5000);
        QVERIFY(recClient.isRecording());

        // Also verify stale roomName clears when connecting to another room without roomName in bootstrap
        const QString noNameHtml = QStringLiteral(
            "<html><body><script>"
            "var swfParam = 'swfUrl=https%3A%2F%2Fvc2.example.edu%2Fcommon%2Fshell.swf%3Fticket%3Dtkt999999%26appInstance%3D7%2F53390544%2F%26connector_proto%3Dwss%3A1443';"
            "</script></body></html>");
        recClient.connectWithBootstrapHtml(noNameHtml,
                                           QStringLiteral("https://vc2.example.edu/r999/?html-view=true"),
                                           QStringLiteral("https://vc2.example.edu/r999/"));
        QVERIFY(recClient.roomName().isEmpty());
    }

    // 6) Synchronous finalization on destructor (~LiveRoomClient while RecordingActive)
    {
        QTemporaryDir shutdownDir;
        QVERIFY(shutdownDir.isValid());
        {
            LiveRoomClient shutdownClient;
            shutdownClient.setAutoRecordLiveSessions(true);
            shutdownClient.setRecordingOutputDir(shutdownDir.path());
            shutdownClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(loginAuto).toJson()));
            shutdownClient.ingestTextMessageForTest(QString::fromUtf8(QJsonDocument(streamSync).toJson()));
            shutdownClient.ingestBinaryMessageForTest(buildWsFrame(0x08, 1000, "nsID_0", nellyPayload1));
            shutdownClient.ingestBinaryMessageForTest(buildWsFrame(0x08, 2500, "nsID_0", nellyPayload2));
            QVERIFY(shutdownClient.isRecording());
        } // destroyed while RecordingActive

        const QStringList zips = QDir(shutdownDir.path()).entryList({QStringLiteral("*.zip")}, QDir::Files);
        QCOMPARE(zips.size(), 1);
        QVERIFY(QDir(shutdownDir.path()).entryList({QStringLiteral(".lc_rec_*")}, QDir::Dirs | QDir::Hidden).isEmpty());

        const QString shutdownZip = QDir(shutdownDir.path()).filePath(zips.first());
        QTemporaryDir shutdownExtract;
        QVERIFY(shutdownExtract.isValid());
        QVERIFY2(TimelineEngine::extractZip(shutdownZip, shutdownExtract.path(), extractErr), qPrintable(extractErr));
        QVERIFY(QDir(shutdownExtract.path()).exists(QStringLiteral("cameraVoip_0.flv")));
        QVERIFY(QDir(shutdownExtract.path()).exists(QStringLiteral("cameraVoip_0.xml")));
    }
}

void LiveTests::testLibraryCourseManagementAndRouting()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    auto createDummyZip = [](const QString &path, const QDateTime &mtime = QDateTime()) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return false;
        }
        const QByteArray payload = QByteArrayLiteral("PK\x03\x04") + QByteArray(2048, 'A');
        const bool ok = (f.write(payload) == payload.size());
        f.flush();
        if (ok && mtime.isValid()) {
            f.setFileTime(mtime, QFileDevice::FileModificationTime);
        }
        f.close();
        return ok;
    };

    // Create a hidden dot-directory like LiveSessionRecorder staging dir (must be ignored)
    QVERIFY(QDir(dlDir.path()).mkdir(QStringLiteral(".lc_rec_hidden")));

    AppSettings settings;
    LibraryModel library;
    library.setDownloadsDir(dlDir.path());

    // 1) Folder name validation & empty folder visibility in courseChips
    QVERIFY(!library.createCourseFolder(QStringLiteral("")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("../escape")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("a/b")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("a\\b")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("bad:name")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("bad*name")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("عمومی")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("همه")).value(QStringLiteral("ok")).toBool());

    const QVariantMap createRes = library.createCourseFolder(QStringLiteral("میدانها و امواج"));
    QVERIFY2(createRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(createRes.value(QStringLiteral("error")).toString()));
    QVERIFY(!library.createCourseFolder(QStringLiteral("میدانها و امواج")).value(QStringLiteral("ok")).toBool());

    QCOMPARE(library.totalCount(), 0);
    const QVariantList emptyChips = library.courseChips();
    QCOMPARE(emptyChips.size(), 2);
    QCOMPARE(emptyChips.at(0).toMap().value(QStringLiteral("isAll")).toBool(), true);
    QCOMPARE(emptyChips.at(0).toMap().value(QStringLiteral("count")).toInt(), 0);
    QCOMPARE(emptyChips.at(1).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("میدانها و امواج"));
    QCOMPARE(emptyChips.at(1).toMap().value(QStringLiteral("count")).toInt(), 0);

    // 2) Populate sessions with distinct modification times & resume progress
    const QDateTime now = QDateTime::currentDateTime();
    const QString rootPath = QDir(dlDir.path()).filePath(QStringLiteral("BetaRoot.zip"));
    const QString s1Path = QDir(dlDir.path()).filePath(QStringLiteral("میدانها و امواج/AlphaSession.zip"));
    const QString s2Path = QDir(dlDir.path()).filePath(QStringLiteral("میدانها و امواج/GammaSession.zip"));
    QVERIFY(createDummyZip(rootPath, now.addSecs(-3600)));
    QVERIFY(createDummyZip(s1Path, now.addSecs(-120)));
    QVERIFY(createDummyZip(s2Path, now));

    settings.saveResumePosition(s1Path, 95.0, 100.0); // >= 0.90 -> watched
    settings.saveResumePosition(s2Path, 35.0, 100.0); // < 0.90 -> unwatched
    settings.addBookmark(s1Path, 42.0, QStringLiteral("نکته مهم"));

    {
        QSettings rawSettings;
        rawSettings.setValue(QStringLiteral("pdfMappings/slides.pdf"),
                             QDir(dlDir.path()).filePath(QStringLiteral("میدانها و امواج/slides.pdf")));
        rawSettings.sync();
    }

    library.refresh();
    QCOMPARE(library.totalCount(), 3);
    QCOMPARE(library.courseChips().size(), 3); // همه, عمومی, میدانها و امواج
    QCOMPARE(library.courseChips().at(0).toMap().value(QStringLiteral("count")).toInt(), 3);
    QCOMPARE(library.courseChips().at(1).toMap().value(QStringLiteral("isGeneral")).toBool(), true);
    QCOMPARE(library.courseChips().at(1).toMap().value(QStringLiteral("count")).toInt(), 1);
    QCOMPARE(library.courseChips().at(2).toMap().value(QStringLiteral("count")).toInt(), 2);

    // 3) Sort modes & new metadata roles
    library.setSortMode(LibraryModel::SortNewest);
    QCOMPARE(library.data(library.index(0), LibraryModel::TitleRole).toString(), QStringLiteral("GammaSession"));
    QVERIFY(!library.data(library.index(0), LibraryModel::ModifiedDateTextRole).toString().isEmpty());
    QCOMPARE(library.data(library.index(0), LibraryModel::IsWatchedRole).toBool(), false);
    QCOMPARE(library.data(library.index(1), LibraryModel::IsWatchedRole).toBool(), true);

    library.setSortMode(LibraryModel::SortName);
    QCOMPARE(library.data(library.index(0), LibraryModel::TitleRole).toString(), QStringLiteral("AlphaSession"));
    QCOMPARE(library.data(library.index(1), LibraryModel::TitleRole).toString(), QStringLiteral("BetaRoot"));
    QCOMPARE(library.data(library.index(2), LibraryModel::TitleRole).toString(), QStringLiteral("GammaSession"));
    {
        QSettings rawSettings;
        QCOMPARE(rawSettings.value(QStringLiteral("library/sortMode")).toInt(),
                 static_cast<int>(LibraryModel::SortName));
    }

    library.setSortMode(LibraryModel::SortUnwatchedFirst);
    // AlphaSession (watched 95%) must be placed last after unwatched GammaSession & BetaRoot
    QCOMPARE(library.data(library.index(2), LibraryModel::TitleRole).toString(), QStringLiteral("AlphaSession"));

    // 4) Rename session (refuses invalid/duplicate, migrates resumeProgress & bookmarks, updates currentFilePath)
    library.setCurrentFilePath(s1Path);
    QVERIFY(!library.renameSession(s1Path, QStringLiteral("../evil")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.renameSession(s1Path, QStringLiteral("GammaSession")).value(QStringLiteral("ok")).toBool());

    QSignalSpy migratedSpy(&library, &LibraryModel::sessionPathMigrated);
    const QVariantMap renameRes = library.renameSession(s1Path, QStringLiteral("جلسه اول"));
    QVERIFY2(renameRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(renameRes.value(QStringLiteral("error")).toString()));
    const QString renamedS1Path = renameRes.value(QStringLiteral("filePath")).toString();
    QVERIFY(renamedS1Path.endsWith(QStringLiteral("/جلسه اول.zip")));
    QVERIFY(!QFileInfo::exists(s1Path));
    QVERIFY(QFileInfo::exists(renamedS1Path));
    QCOMPARE(QDir::cleanPath(library.currentFilePath()), renamedS1Path);
    QCOMPARE(migratedSpy.count(), 1);
    QVERIFY(settings.loadResumeProgress(renamedS1Path) >= 0.94);
    QCOMPARE(settings.loadBookmarks(renamedS1Path).size(), 1);

    // 5) Move session to new course folder and back to عمومی
    const QVariantMap moveNewRes = library.moveSessionToCourse(renamedS1Path, QStringLiteral("فیزیک جدید"));
    QVERIFY2(moveNewRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(moveNewRes.value(QStringLiteral("error")).toString()));
    const QString movedCoursePath = moveNewRes.value(QStringLiteral("filePath")).toString();
    QVERIFY(movedCoursePath.endsWith(QStringLiteral("/فیزیک جدید/جلسه اول.zip")));
    QVERIFY(QFileInfo::exists(movedCoursePath));
    QVERIFY(settings.loadResumeProgress(movedCoursePath) >= 0.94);

    const QVariantMap moveRootRes = library.moveSessionToCourse(movedCoursePath, QStringLiteral("عمومی"));
    QVERIFY(moveRootRes.value(QStringLiteral("ok")).toBool());
    const QString movedRootPath = moveRootRes.value(QStringLiteral("filePath")).toString();
    QCOMPARE(QDir::cleanPath(QFileInfo(movedRootPath).absolutePath()), QDir::cleanPath(dlDir.path()));
    QVERIFY(settings.loadResumeProgress(movedRootPath) >= 0.94);

    // 6) Rename & delete course folders (non-empty refused, empty succeeds, selectedCourse + metadata migrated)
    const QVariantMap nonEmptyDel = library.deleteCourseFolder(QStringLiteral("میدانها و امواج"));
    QVERIFY(!nonEmptyDel.value(QStringLiteral("ok")).toBool());
    QVERIFY(!nonEmptyDel.value(QStringLiteral("error")).toString().isEmpty());

    library.setSelectedCourse(QStringLiteral("میدانها و امواج"));
    const QVariantMap renameDirRes =
        library.renameCourseFolder(QStringLiteral("میدانها و امواج"), QStringLiteral("الکترومغناطیس"));
    QVERIFY2(renameDirRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(renameDirRes.value(QStringLiteral("error")).toString()));
    QCOMPARE(library.selectedCourse(), QStringLiteral("الکترومغناطیس"));
    const QString migratedS2Path = QDir(dlDir.path()).filePath(QStringLiteral("الکترومغناطیس/GammaSession.zip"));
    QVERIFY(QFileInfo::exists(migratedS2Path));
    QVERIFY(qAbs(settings.loadResumeProgress(migratedS2Path) - 0.35) < 0.02);
    {
        QSettings rawSettings;
        QCOMPARE(rawSettings.value(QStringLiteral("pdfMappings/slides.pdf")).toString(),
                 QDir::cleanPath(QDir(dlDir.path()).filePath(QStringLiteral("الکترومغناطیس/slides.pdf"))));
    }

    // Empty folder deletion
    QVERIFY(library.createCourseFolder(QStringLiteral("پوشه خالی")).value(QStringLiteral("ok")).toBool());
    const QVariantMap emptyDelRes = library.deleteCourseFolder(QStringLiteral("پوشه خالی"));
    QVERIFY2(emptyDelRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(emptyDelRes.value(QStringLiteral("error")).toString()));
    QVERIFY(!QFileInfo::exists(QDir(dlDir.path()).filePath(QStringLiteral("پوشه خالی"))));

    // 7) Trash session (non-destructive)
    const QVariantMap trashRes = library.trashSession(movedRootPath);
    QVERIFY2(trashRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(trashRes.value(QStringLiteral("error")).toString()));
    QVERIFY(!QFileInfo::exists(movedRootPath));

    // 8) LiveSessionRecorder course auto-routing
    QVERIFY(library.createCourseFolder(QStringLiteral("میدانها")).value(QStringLiteral("ok")).toBool());
    QVERIFY(library.createCourseFolder(QStringLiteral("میدانها و امواج")).value(QStringLiteral("ok")).toBool());
    QVERIFY(library.createCourseFolder(QStringLiteral("فیزیک")).value(QStringLiteral("ok")).toBool());
    QVERIFY(library.createCourseFolder(QStringLiteral("فیزیک\u200Cکوانتوم")).value(QStringLiteral("ok")).toBool());

    const QDateTime recDt = QDateTime::currentDateTime();
    // Longest matching prefix wins ("میدانها و امواج" over "میدانها")
    const QString routed1 = LibreConnect::LiveSessionRecorder::buildUniqueZipPath(
        dlDir.path(), QStringLiteral("میدانها و امواج-s14051-290232031-1"), recDt);
    QCOMPARE(QFileInfo(routed1).dir().dirName(), QStringLiteral("میدانها و امواج"));

    // ZWNJ + Arabic yeh/kaf normalization
    const QString routed2 = LibreConnect::LiveSessionRecorder::buildUniqueZipPath(
        dlDir.path(), QStringLiteral("فيزيك كوانتوم-s1405"), recDt);
    QCOMPARE(QFileInfo(routed2).dir().dirName(), QStringLiteral("فیزیک\u200Cکوانتوم"));

    // Word boundary prevents partial-word match ("فیزیک" must not match "فیزیکال")
    const QString unrouted = LibreConnect::LiveSessionRecorder::buildUniqueZipPath(
        dlDir.path(), QStringLiteral("فیزیکال-s999"), recDt);
    QCOMPARE(QDir::cleanPath(QFileInfo(unrouted).absolutePath()), QDir::cleanPath(dlDir.path()));

    // Full recorder round-trip routes finalized ZIP into matching course folder
    {
        LibreConnect::LiveSessionRecorder recorder;
        QString startErr;
        QVERIFY2(recorder.start(dlDir.path(), QStringLiteral("میدانها و امواج-s14051-290232031-1"), &startErr),
                 qPrintable(startErr));
        recorder.pushAudioTag(QStringLiteral("ns1"), 1000, QByteArrayLiteral("\x62\xAA\xBB\xCC"));
        QSignalSpy savedSpy(&recorder, &LibreConnect::LiveSessionRecorder::finishedSaved);
        recorder.stopAsync();
        QTRY_COMPARE_WITH_TIMEOUT(savedSpy.count(), 1, 5000);
        const QString savedPath = savedSpy.at(0).at(0).toString();
        QCOMPARE(QFileInfo(savedPath).dir().dirName(), QStringLiteral("میدانها و امواج"));
        QVERIFY(QFileInfo::exists(savedPath));
    }
}

void LiveTests::testLibraryPanelQmlSmoke()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    LibraryModel library;
    library.setDownloadsDir(dlDir.path());
    QVERIFY(library.createCourseFolder(QStringLiteral("میدانها و امواج")).value(QStringLiteral("ok")).toBool());

    qmlRegisterUncreatableType<LibraryModel>(
        "LibreConnect", 1, 0, "LibraryModel", QStringLiteral("Owned by test"));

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

void LiveTests::testLibraryPanelLayoutAndMenus()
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

    qmlRegisterUncreatableType<LibraryModel>(
        "LibreConnect", 1, 0, "LibraryModel", QStringLiteral("Owned by test"));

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

void LiveTests::testFlvNativeProbeAndNestedZipOpen()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    // Build a synthetic FLV with 0x08 audio + 0x09 video tags spanning 7.5 seconds (1000ms..8500ms)
    QByteArray flvBytes = LibreConnect::LiveFlvMuxer::flvHeader(true, true);
    flvBytes.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x12, 0, QByteArrayLiteral("\x02\x00\x0AonMetaData")));
    flvBytes.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 1000, QByteArrayLiteral("\xAF\x00\x12\x10")));
    flvBytes.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x09, 2500, QByteArrayLiteral("\x17\x00\x00\x00\x00")));
    flvBytes.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 8500, QByteArrayLiteral("\xAF\x01\xDE\xAD")));

    const QString flvPath = QDir(tmpDir.path()).filePath(QStringLiteral("mixed.flv"));
    {
        QFile f(flvPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(flvBytes), flvBytes.size());
    }

    // 1) Direct probeFlvNative() check on synthetic FLV (0x08 audio + 0x09 video tags, 1000ms..8500ms)
    {
        bool nativeAudio = false;
        bool nativeVideo = false;
        const double nativeDur = TimelineEngine::probeFlvNative(flvPath, nativeAudio, nativeVideo);
        QVERIFY(nativeAudio);
        QVERIFY(nativeVideo);
        QVERIFY(qAbs(nativeDur - 7.5) < 0.001);
    }

    // 1b) Direct probeFlvNative() check with 8-bit extended timestamp (> 24-bit)
    {
        QByteArray extFlv = LibreConnect::LiveFlvMuxer::flvHeader(true, false);
        extFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 0x01000000U, QByteArrayLiteral("\xAF\x00\x12\x10")));
        extFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 0x01001770U, QByteArrayLiteral("\xAF\x01\xDE\xAD"))); // +6000 ms
        const QString extPath = QDir(tmpDir.path()).filePath(QStringLiteral("ext_ts.flv"));
        QFile ef(extPath);
        QVERIFY(ef.open(QIODevice::WriteOnly));
        QCOMPARE(ef.write(extFlv), extFlv.size());
        ef.close();

        bool extAudio = false;
        bool extVideo = false;
        const double extDur = TimelineEngine::probeFlvNative(extPath, extAudio, extVideo);
        QVERIFY(extAudio);
        QVERIFY(!extVideo);
        QVERIFY(qAbs(extDur - 6.0) < 0.001);
    }

    // 2) Simulate a Windows/Linux machine with neither ffprobe nor ffmpeg in PATH
    {
        const QByteArray oldPath = qgetenv("PATH");
        const auto restorePath = qScopeGuard([oldPath]() {
            qputenv("PATH", oldPath);
        });
        qputenv("PATH", QByteArray());

        bool hasAudio = false;
        bool hasVideo = false;
        const double dur = TimelineEngine::probeDuration(flvPath, hasAudio, hasVideo);
        QVERIFY(hasAudio);
        QVERIFY(hasVideo);
        QVERIFY(qAbs(dur - 7.5) < 0.01);
    }

    // Build a nested-folder ZIP (e.g. user re-zipped a recording folder)
    QByteArray audioFlv = LibreConnect::LiveFlvMuxer::flvHeader(true, false);
    audioFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 0, QByteArrayLiteral("\xAF\x00\x12\x10")));
    audioFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 4200, QByteArrayLiteral("\xAF\x01\xAA\xBB")));

    const QByteArray audioXml = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root><Message time=\"0\"><Date>Mon Dec 16 10:00:00 2024</Date></Message></root>\n");

    const QByteArray nestedZip = makeStoredZip({
        {QByteArrayLiteral("ClassRecording/cameraVoip_0.flv"), audioFlv},
        {QByteArrayLiteral("ClassRecording/cameraVoip_0.xml"), audioXml},
    });
    const QString nestedZipPath = QDir(tmpDir.path()).filePath(QStringLiteral("nested.zip"));
    {
        QFile zf(nestedZipPath);
        QVERIFY(zf.open(QIODevice::WriteOnly));
        QCOMPARE(zf.write(nestedZip), nestedZip.size());
    }

    TimelineEngine tl;
    QSignalSpy readySpy(&tl, &TimelineEngine::timelineReady);
    tl.openZip(nestedZipPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 10000);
    QVERIFY2(tl.loaded(), qPrintable(tl.errorMessage()));
    QVERIFY(tl.errorMessage().isEmpty());
    QCOMPARE(tl.audioSegments().size(), 1);
    QVERIFY(qAbs(tl.audioSegments().first().durationSec - 4.2) < 0.05);
}

void LiveTests::testDeepLinkParserEdgeCases()
{
    // 1) connectpro:// deep link with proto=false, launcher/html-view stripping, guestName, and session token
    const QString deepRaw = QStringLiteral(
        "  connectpro://VC2.Shirazu.AC.IR/r123?session=breez123456&proto=false&launcher=false&html-view=false&guestName=Ali  ");
    QVERIFY(DeepLinkParser::isConnectDeepLink(deepRaw));
    QVERIFY(DeepLinkParser::isSupportedUrlInput(deepRaw));

    const ParsedDeepLink deep = DeepLinkParser::parse(deepRaw);
    QVERIFY2(deep.valid, qPrintable(deep.errorMessage));
    QVERIFY(deep.isDeepLinkScheme);
    QVERIFY(!deep.useHttps);
    QCOMPARE(deep.scheme, QStringLiteral("connectpro"));
    QCOMPARE(deep.host, QStringLiteral("vc2.shirazu.ac.ir"));
    QCOMPARE(deep.originUrl, QStringLiteral("http://vc2.shirazu.ac.ir"));
    QCOMPARE(deep.sessionToken, QStringLiteral("breez123456"));
    QCOMPARE(deep.guestName, QStringLiteral("Ali"));
    QVERIFY(!deep.roomUrl.contains(QStringLiteral("session="), Qt::CaseInsensitive));
    QVERIFY(!deep.roomUrl.contains(QStringLiteral("launcher="), Qt::CaseInsensitive));
    QVERIFY(deep.roomUrl.contains(QStringLiteral("html-view=true")));

    // 2) adobeconnect:// deep link with explicit port and HTTPS default
    const ParsedDeepLink adobeDeep = DeepLinkParser::parse(
        QStringLiteral("adobeconnect://connect.example.edu:8443/room1?session=tok_abcd_1234"));
    QVERIFY2(adobeDeep.valid, qPrintable(adobeDeep.errorMessage));
    QVERIFY(adobeDeep.isDeepLinkScheme);
    QVERIFY(adobeDeep.useHttps);
    QCOMPARE(adobeDeep.port, 8443);
    QCOMPARE(adobeDeep.originUrl, QStringLiteral("https://connect.example.edu:8443"));
    QCOMPARE(adobeDeep.sessionToken, QStringLiteral("tok_abcd_1234"));
    QVERIFY(adobeDeep.roomUrl.contains(QStringLiteral("html-view=true")));
    QVERIFY(!adobeDeep.roomUrl.contains(QStringLiteral("session=")));

    // 3) Standard https://vc2.shirazu.ac.ir/... URL with html-view=true & session=
    const ParsedDeepLink httpsRes = DeepLinkParser::parse(
        QStringLiteral("https://vc2.shirazu.ac.ir/math101?html-view=true&session=sess998877"));
    QVERIFY2(httpsRes.valid, qPrintable(httpsRes.errorMessage));
    QVERIFY(!httpsRes.isDeepLinkScheme);
    QVERIFY(httpsRes.useHttps);
    QCOMPARE(httpsRes.host, QStringLiteral("vc2.shirazu.ac.ir"));
    QCOMPARE(httpsRes.originUrl, QStringLiteral("https://vc2.shirazu.ac.ir"));
    QCOMPARE(httpsRes.sessionToken, QStringLiteral("sess998877"));
    QCOMPARE(httpsRes.roomUrl, QStringLiteral("https://vc2.shirazu.ac.ir/math101?html-view=true"));

    // 4) Bare host/path input defaults to https://
    QVERIFY(DeepLinkParser::isSupportedUrlInput(QStringLiteral("vc2.shirazu.ac.ir/myroom")));
    const ParsedDeepLink bare = DeepLinkParser::parse(QStringLiteral("vc2.shirazu.ac.ir/myroom"));
    QVERIFY2(bare.valid, qPrintable(bare.errorMessage));
    QVERIFY(bare.useHttps);
    QCOMPARE(bare.roomUrl, QStringLiteral("https://vc2.shirazu.ac.ir/myroom"));

    QVERIFY(DeepLinkParser::isSupportedUrlInput(QStringLiteral("vc2.shirazu.ac.ir:8443/room")));
    const ParsedDeepLink barePort = DeepLinkParser::parse(QStringLiteral("vc2.shirazu.ac.ir:8443/room"));
    QVERIFY2(barePort.valid, qPrintable(barePort.errorMessage));
    QCOMPARE(barePort.port, 8443);
    QCOMPARE(barePort.originUrl, QStringLiteral("https://vc2.shirazu.ac.ir:8443"));

    const ParsedDeepLink rootPathDeep = DeepLinkParser::parse(QStringLiteral("connectpro://vc2.shirazu.ac.ir"));
    QVERIFY2(rootPathDeep.valid, qPrintable(rootPathDeep.errorMessage));
    QCOMPARE(rootPathDeep.roomUrl, QStringLiteral("https://vc2.shirazu.ac.ir/?html-view=true"));

    // 5) Invalid session tokens are rejected from sessionToken and still stripped from roomUrl
    QVERIFY(!DeepLinkParser::isValidSessionToken(QStringLiteral("abc")));
    QVERIFY(!DeepLinkParser::isValidSessionToken(QStringLiteral("bad;token")));
    QVERIFY(!DeepLinkParser::isValidSessionToken(QStringLiteral("has space")));
    const ParsedDeepLink badSess = DeepLinkParser::parse(
        QStringLiteral("https://vc2.shirazu.ac.ir/r5?session=abc&html-view=true"));
    QVERIFY(badSess.valid);
    QVERIFY(badSess.sessionToken.isEmpty());
    QVERIFY(!badSess.roomUrl.contains(QStringLiteral("session=")));
    QVERIFY(badSess.roomUrl.contains(QStringLiteral("html-view=true")));

    // 6) Persian room slugs (both https:// and connectpro://)
    const ParsedDeepLink persianHttps = DeepLinkParser::parse(
        QStringLiteral("https://vc2.shirazu.ac.ir/کلاس-فیزیک?html-view=true"));
    QVERIFY2(persianHttps.valid, qPrintable(persianHttps.errorMessage));
    QCOMPARE(QUrl(persianHttps.roomUrl).path(), QStringLiteral("/کلاس-فیزیک"));
    QVERIFY(persianHttps.roomUrl.contains(QStringLiteral("html-view=true")));

    const ParsedDeepLink persianDeep = DeepLinkParser::parse(
        QStringLiteral("connectpro://vc2.shirazu.ac.ir/جلسه-اول"));
    QVERIFY2(persianDeep.valid, qPrintable(persianDeep.errorMessage));
    QCOMPARE(QUrl(persianDeep.roomUrl).path(), QStringLiteral("/جلسه-اول"));
    QVERIFY(persianDeep.roomUrl.contains(QStringLiteral("html-view=true")));

    // 7) Invalid, empty, and dangerous inputs
    const QStringList invalidInputs = {
        QString(),
        QStringLiteral("   "),
        QStringLiteral("javascript:alert(1)"),
        QStringLiteral("file:///etc/passwd"),
        QStringLiteral("data:text/html,hello"),
        QStringLiteral("ftp://vc2.shirazu.ac.ir/room"),
        QStringLiteral("connectpro://trusted.edu@evil.com/room"),
        QStringLiteral("https://vc2.shirazu.ac.ir/room\nsecond"),
        QStringLiteral("https://vc2.shirazu.ac.ir/ro\x01om"),
        QStringLiteral("https://-bad.com/room"),
        QStringLiteral("https://bad..com/room"),
        QStringLiteral("https://bad_host.com/room"),
        QStringLiteral("mailto:user@vc2.shirazu.ac.ir"),
        QStringLiteral("https://vc2.shirazu.ac.ir/") + QString(4100, QLatin1Char('a')),
    };
    for (const QString &bad : invalidInputs) {
        const ParsedDeepLink res = DeepLinkParser::parse(bad);
        QVERIFY2(!res.valid, qPrintable(QStringLiteral("Expected invalid for: %1").arg(bad)));
        QVERIFY(!res.errorMessage.isEmpty());
    }
    QVERIFY(!DeepLinkParser::isSupportedUrlInput(QString()));
    QVERIFY(!DeepLinkParser::isSupportedUrlInput(QStringLiteral("javascript:alert(1)")));
    QVERIFY(!DeepLinkParser::isSupportedUrlInput(QStringLiteral("file:///etc/passwd")));
    QVERIFY(!DeepLinkParser::isSupportedUrlInput(QStringLiteral("mailto:user@vc2.shirazu.ac.ir")));
    QVERIFY(!DeepLinkParser::isValidHost(QStringLiteral("bad_host.com")));
}

void LiveTests::testWhiteboardEngineParsing()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QDateTime globalT0 = QDateTime::fromString(QStringLiteral("2024-12-16T10:00:00"), Qt::ISODate);

    // 1) Valid recording with indexstream.xml + ftcontent1.xml (whiteboard shapes, delete/undo, page change, PDF)
    const QDir validDir(QDir(tmpDir.path()).filePath(QStringLiteral("valid")));
    QVERIFY(validDir.mkpath(QStringLiteral(".")));

    {
        QFile cat(validDir.filePath(QStringLiteral("indexstream.xml")));
        QVERIFY(cat.open(QIODevice::WriteOnly | QIODevice::Text));
        cat.write(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Object><ctID>10</ctID><theName>وایت‌برد درس</theName><theType>whiteboard</theType></Object>\n"
            "  <Object><ctID>20</ctID><theName>اسلاید فصل ۱.pdf</theName><theType>pdf2swf</theType>"
            "<downloadUrl>/_a7/p20/source/slides.pdf</downloadUrl></Object>\n"
            "</root>\n");
    }
    {
        QFile ftc(validDir.filePath(QStringLiteral("ftcontent1.xml")));
        QVERIFY(ftc.open(QIODevice::WriteOnly | QIODevice::Text));
        ftc.write(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Message time=\"0\"><Date>Mon Dec 16 10:00:00 2024</Date></Message>\n"
            "  <Message time=\"1000\"><Method>playEvent</Method><String>setContentSo</String>"
            "<Array><Object><name>ctID</name><newValue>10</newValue></Object></Array></Message>\n"
            "  <Message time=\"2000\"><Method>playEvent</Method><String>setWBSo</String>"
            "<Array>"
            "<Object><name>currentPage</name><newValue>0</newValue></Object>"
            "<Object><name>nativeWidth</name><newValue>1024</newValue></Object>"
            "<Object><name>nativeHeight</name><newValue>768</newValue></Object>"
            "</Array></Message>\n"
            "  <Message time=\"3000\"><Method>playEvent</Method><String>set_WB_So_0</String>"
            "<Array>"
            "<Object><code>change</code><name>s1</name><newValue>"
            "<type>pencil</type><x>10</x><y>20</y><width>100</width><height>50</height>"
            "<strokeWeight>3</strokeWeight><strokeCol>16711680</strokeCol><depth>1</depth>"
            "<pts><Object><x>0.0</x><y>0.0</y></Object><Object><x>1.0</x><y>1.0</y></Object></pts>"
            "</newValue></Object>"
            "<Object><code>change</code><name>s2</name><newValue>"
            "<type>rectangle</type><x>200</x><y>100</y><width>80</width><height>40</height>"
            "<fillCol>65280</fillCol><depth>2</depth>"
            "</newValue></Object>"
            "</Array></Message>\n"
            "  <Message time=\"4000\"><Method>playEvent</Method><String>set_WB_So_0</String>"
            "<Array><Object><code>delete</code><name>s1</name><newValue></newValue></Object></Array></Message>\n"
            "  <Message time=\"5000\"><Method>playEvent</Method><String>setWBSo</String>"
            "<Array><Object><name>currentPage</name><newValue>1</newValue></Object></Array></Message>\n"
            "  <Message time=\"6000\"><Method>playEvent</Method><String>set_WB_So_1</String>"
            "<Array><Object><code>change</code><name>s3</name><newValue>"
            "<type>text</type><x>50</x><y>60</y><width>200</width><height>40</height>"
            "<htmlText>نکته مهم</htmlText><depth>1</depth>"
            "</newValue></Object></Array></Message>\n"
            "  <Message time=\"7000\"><Method>playEvent</Method><String>setContentSo</String>"
            "<Array><Object><name>ctID</name><newValue>20</newValue></Object></Array></Message>\n"
            "  <Message time=\"7500\"><Method>playEvent</Method><String>setPointerSo</String>"
            "<Array><Object><name>visible</name><newValue>true</newValue></Object>"
            "<Object><name>x</name><newValue>42.5</newValue></Object>"
            "<Object><name>y</name><newValue>67.25</newValue></Object></Array></Message>\n"
            "  <Message time=\"8000\"><Method>playEvent</Method><String>setPdfContentSo</String>"
            "<Array><Object><name>memento</name><newValue>tPgNum-2|bPgNum-2|tPgPct-0|bPgPct-1|AR-1.333|zmR-1.5</newValue></Object></Array></Message>\n"
            "</root>\n");
    }

    auto parsed = WhiteboardEngine::parseFromDirectory(validDir.path(), globalT0);
    QVERIFY(parsed.events.size() >= 8);
    QCOMPARE(parsed.pdfCtIds, QVector<int>({20}));
    QCOMPARE(parsed.pdfEventCount, 1);
    QVERIFY(parsed.whiteboardEventCount >= 5);

    WhiteboardEngine wb;
    wb.applyParsedData(std::move(parsed), validDir.path());
    QVERIFY(wb.hasContent());
    QCOMPARE(wb.contentSections().size(), 2);
    QCOMPARE(wb.totalPdfCount(), 1);
    QVERIFY(wb.hasMissingPdfs());

    // At 3.5s: 2 shapes on page 1 (1-based)
    wb.updatePosition(3.5);
    QCOMPARE(wb.currentCtId(), 10);
    QCOMPARE(wb.currentContentName(), QStringLiteral("وایت‌برد درس"));
    QVERIFY(!wb.currentContentIsPdf());
    QCOMPARE(wb.currentWbPage(), 1);
    QCOMPARE(wb.nativeWidth(), 1024.0);
    QCOMPARE(wb.nativeHeight(), 768.0);
    QCOMPARE(wb.activeShapeCount(), 2);
    QCOMPARE(wb.activeShapes().at(0).id, QStringLiteral("s1"));
    QCOMPARE(wb.activeShapes().at(0).points.size(), 2);
    QCOMPARE(wb.activeShapes().at(0).strokeColor, QColor(255, 0, 0));
    QCOMPARE(wb.activeShapes().at(1).id, QStringLiteral("s2"));
    QVERIFY(wb.activeShapes().at(1).hasFill);
    QCOMPARE(wb.activeShapes().at(1).fillColor, QColor(0, 255, 0));

    // At 4.5s: s1 deleted (clear/undo)
    wb.updatePosition(4.5);
    QCOMPARE(wb.activeShapeCount(), 1);
    QCOMPARE(wb.activeShapes().at(0).id, QStringLiteral("s2"));

    // At 6.5s: page 2 (1-based) with s3
    wb.updatePosition(6.5);
    QCOMPARE(wb.currentWbPage(), 2);
    QCOMPARE(wb.activeShapeCount(), 1);
    QCOMPARE(wb.activeShapes().at(0).id, QStringLiteral("s3"));
    QCOMPARE(wb.activeShapes().at(0).text, QStringLiteral("نکته مهم"));

    // Seek backward to 3.5s: state rebuild restores page 1 and both shapes
    wb.updatePosition(3.5);
    QCOMPARE(wb.currentWbPage(), 1);
    QCOMPARE(wb.activeShapeCount(), 2);

    // Seek forward to 8.5s: PDF content active on page 3 (0-based 2 + 1) and laser pointer visible
    wb.updatePosition(8.5);
    QCOMPARE(wb.currentCtId(), 20);
    QVERIFY(wb.currentContentIsPdf());
    QCOMPARE(wb.currentPdfPage(), 3);
    QCOMPARE(wb.expectedPdfName(), QStringLiteral("اسلاید فصل ۱.pdf"));
    QVERIFY(qAbs(wb.currentPdfState().zoomRatio - 1.5) < 0.01);
    QVERIFY(wb.pointerVisible());
    QVERIFY(qAbs(wb.pointerPercent().x() - 42.5) < 0.01);
    QVERIFY(qAbs(wb.pointerPercent().y() - 67.25) < 0.01);

    // 2) Malformed / truncated XML resilience (must not crash)
    const QDir badDir(QDir(tmpDir.path()).filePath(QStringLiteral("malformed")));
    QVERIFY(badDir.mkpath(QStringLiteral(".")));
    {
        QFile badCat(badDir.filePath(QStringLiteral("indexstream.xml")));
        QVERIFY(badCat.open(QIODevice::WriteOnly | QIODevice::Text));
        badCat.write("<root><Object><ctID>10</ctID><theName>Broken");
    }
    {
        QFile badFtc(badDir.filePath(QStringLiteral("ftcontent0.xml")));
        QVERIFY(badFtc.open(QIODevice::WriteOnly | QIODevice::Text));
        badFtc.write("<<<not-valid-xml><Message time=\"1000\"><Method>playEvent</Method><String>setWBSo");
    }
    auto badParsed = WhiteboardEngine::parseFromDirectory(badDir.path(), globalT0);
    wb.applyParsedData(std::move(badParsed));
    wb.updatePosition(5.0);
    QVERIFY(!wb.hasContent());
}

void LiveTests::testChatXmlAndChatModelSync()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QDateTime globalT0 = QDateTime::fromString(QStringLiteral("2024-12-16T10:00:00"), Qt::ISODate);
    const QString chatXmlPath = QDir(tmpDir.path()).filePath(QStringLiteral("ftchat_0.xml"));
    {
        QFile f(chatXmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        // Chat stream starts 5s after globalT0, with out-of-order timestamps, Persian UTF-8, XML entities, & empty text
        f.write(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Message time=\"0\"><Date>Mon Dec 16 10:00:05 2024</Date></Message>\n"
            "  <Message time=\"30000\"><String>sendMessage6</String><Object>"
            "<fromPID>user9876</fromPID><text>سوال سوم &quot;مهم&quot;</text><color>#ffffff</color>"
            "</Object></Message>\n"
            "  <Message time=\"5000\"><String>setHistory6</String><Object>"
            "<fromName>استاد حسینی</fromName><text>سلام &amp; خوش آمدید &lt;کلاس ۱&gt;</text>"
            "</Object></Message>\n"
            "  <Message time=\"15000\"><String>sendMessage6</String><Object>"
            "<fromName>EmptyMsg</fromName><text>   </text>"
            "</Object></Message>\n"
            "  <Message time=\"20000\"><String>sendMessage6</String><Object>"
            "<fromName>سارا</fromName><text>بله تصویر واضح است</text>"
            "</Object></Message>\n"
            "</root>\n");
    }

    const QVector<LibreConnect::ChatEntry> parsed = TimelineEngine::parseChatXml(chatXmlPath, globalT0);
    QCOMPARE(parsed.size(), 3);
    QCOMPARE(parsed.at(0).sender, QStringLiteral("کاربر #9876"));
    QCOMPARE(parsed.at(0).text, QStringLiteral("سوال سوم \"مهم\""));
    QVERIFY(qAbs(parsed.at(0).recordingTimeSec - 35.0) < 0.01);
    QCOMPARE(parsed.at(1).sender, QStringLiteral("استاد حسینی"));
    QCOMPARE(parsed.at(1).text, QStringLiteral("سلام & خوش آمدید <کلاس ۱>"));
    QVERIFY(qAbs(parsed.at(1).recordingTimeSec - 10.0) < 0.01);
    QCOMPARE(parsed.at(2).sender, QStringLiteral("سارا"));
    QVERIFY(qAbs(parsed.at(2).recordingTimeSec - 25.0) < 0.01);

    ChatModel model;
    QSignalSpy activeSpy(&model, &ChatModel::activeIndexChanged);
    QSignalSpy dataSpy(&model, &ChatModel::dataChanged);
    model.setMessages(parsed);

    // ChatModel must sort chronologically: 10.0 -> 25.0 -> 35.0
    QCOMPARE(model.totalCount(), 3);
    QCOMPARE(model.rowCount(), 3);
    QCOMPARE(model.data(model.index(0), ChatModel::SenderRole).toString(), QStringLiteral("استاد حسینی"));
    QCOMPARE(model.data(model.index(0), ChatModel::TextRole).toString(), QStringLiteral("سلام & خوش آمدید <کلاس ۱>"));
    QCOMPARE(model.data(model.index(0), ChatModel::FormattedTimeRole).toString(), QStringLiteral("00:10"));
    QVERIFY(qAbs(model.data(model.index(0), ChatModel::TimeSecRole).toDouble() - 10.0) < 0.01);
    QCOMPARE(model.data(model.index(1), ChatModel::SenderRole).toString(), QStringLiteral("سارا"));
    QCOMPARE(model.data(model.index(1), ChatModel::TextRole).toString(), QStringLiteral("بله تصویر واضح است"));
    QCOMPARE(model.data(model.index(1), ChatModel::FormattedTimeRole).toString(), QStringLiteral("00:25"));
    QCOMPARE(model.data(model.index(2), ChatModel::SenderRole).toString(), QStringLiteral("کاربر #9876"));
    QCOMPARE(model.data(model.index(2), ChatModel::TextRole).toString(), QStringLiteral("سوال سوم \"مهم\""));
    QCOMPARE(model.data(model.index(2), ChatModel::FormattedTimeRole).toString(), QStringLiteral("00:35"));

    // Non-finite time must be ignored safely
    model.updatePlaybackRecordingTime(qQNaN());
    QCOMPARE(model.activeIndex(), -1);

    // Forward seek progression
    model.updatePlaybackRecordingTime(0.0);
    QCOMPARE(model.activeIndex(), -1);
    QCOMPARE(model.data(model.index(0), ChatModel::IsPastRole).toBool(), false);

    model.updatePlaybackRecordingTime(10.0);
    QCOMPARE(model.activeIndex(), 0);
    QCOMPARE(model.data(model.index(0), ChatModel::IsPastRole).toBool(), true);
    QCOMPARE(model.data(model.index(1), ChatModel::IsPastRole).toBool(), false);

    model.updatePlaybackRecordingTime(40.0);
    QCOMPARE(model.activeIndex(), 2);
    QCOMPARE(model.data(model.index(2), ChatModel::IsPastRole).toBool(), true);

    // Backward seek resets activeIndex and IsPastRole accurately
    model.updatePlaybackRecordingTime(24.8);
    QCOMPARE(model.activeIndex(), 1);
    QCOMPARE(model.data(model.index(1), ChatModel::IsPastRole).toBool(), true);
    QCOMPARE(model.data(model.index(2), ChatModel::IsPastRole).toBool(), false);

    model.updatePlaybackRecordingTime(5.0);
    QCOMPARE(model.activeIndex(), -1);
    QCOMPARE(model.data(model.index(0), ChatModel::IsPastRole).toBool(), false);
    QVERIFY(activeSpy.count() >= 4);
    QVERIFY(dataSpy.count() >= 4);

    model.clear();
    QCOMPARE(model.totalCount(), 0);
    QCOMPARE(model.activeIndex(), -1);
}

void LiveTests::testSrtSubtitleWriterAndFfmpegProgressParser()
{
    // 1) SrtSubtitleWriter timecode formatting & Persian UTF-8 SRT generation
    QCOMPARE(LibreConnect::formatSrtTime(0.0), QStringLiteral("00:00:00,000"));
    QCOMPARE(LibreConnect::formatSrtTime(-3.5), QStringLiteral("00:00:00,000"));
    QCOMPARE(LibreConnect::formatSrtTime(qQNaN()), QStringLiteral("00:00:00,000"));
    QCOMPARE(LibreConnect::formatSrtTime(3661.25), QStringLiteral("01:01:01,250"));

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString emptySrtPath = QDir(tmpDir.path()).filePath(QStringLiteral("empty.srt"));
    QVERIFY(!LibreConnect::writeChatSrtFile({}, 60.0, emptySrtPath));
    QVERIFY(!LibreConnect::writeChatSrtFile({{1.0, QStringLiteral("Ali"), QStringLiteral("   \r\n  "), QString()}},
                                            60.0, emptySrtPath));
    QVERIFY(!QFileInfo::exists(emptySrtPath));

    const QVector<LibreConnect::ChatEntry> cues = {
        {2.0, QStringLiteral("استاد\nرضایی"), QStringLiteral("سلام بچه‌ها\r\nخط دوم"), QString()},
        {5.0, QString(), QStringLiteral("سوال دارید؟"), QString()},
        {59.8, QStringLiteral("علی"), QStringLiteral("بله استاد"), QString()}
    };
    const QString srtPath = QDir(tmpDir.path()).filePath(QStringLiteral("زیرنویس.srt"));
    QVERIFY(LibreConnect::writeChatSrtFile(cues, 60.0, srtPath));

    QFile srtFile(srtPath);
    QVERIFY(srtFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString srtText = QString::fromUtf8(srtFile.readAll());
    QVERIFY(srtText.contains(QStringLiteral("1\n00:00:02,000 --> 00:00:04,900\nاستاد رضایی: سلام بچه‌ها\nخط دوم\n")));
    QVERIFY(srtText.contains(QStringLiteral("2\n00:00:05,000 --> 00:00:10,000\nسوال دارید؟\n")));
    // Cue near totalDuration=60.0 is clamped inside [0, 60.0]
    QVERIFY(srtText.contains(QStringLiteral("3\n00:00:59,500 --> 00:01:00,000\nعلی: بله استاد\n")));

    // 2) FfmpegProgressParser: chunked normal lines, N/A, negative/malformed lines, reset, computeProgress
    LibreConnect::FfmpegProgressParser parser;
    QCOMPARE(parser.outTimeSec(), 0.0);
    QVERIFY(parser.speedText().isEmpty());

    parser.feed("frame=12\r\nout_time_");
    parser.feed("us=1500000\r\nspeed= 2.4x\n");
    QVERIFY(qAbs(parser.outTimeSec() - 1.5) < 0.0001);
    QCOMPARE(parser.speedText(), QStringLiteral("\u20662.4x\u2069"));

    // N/A and malformed values must not overwrite last valid progress
    parser.feed("out_time_us=N/A\nspeed=N/A\nout_time_us=-500\nout_time_us=notanumber\npartial_garbage");
    QVERIFY(qAbs(parser.outTimeSec() - 1.5) < 0.0001);
    QCOMPARE(parser.speedText(), QStringLiteral("\u20662.4x\u2069"));

    parser.reset();
    QCOMPARE(parser.outTimeSec(), 0.0);
    QVERIFY(parser.speedText().isEmpty());

    const auto est = LibreConnect::computeProgress(30.0, 120.0, 10.0, 0.05, 0.95);
    QVERIFY(qAbs(est.fraction - 0.25) < 0.0001);
    QVERIFY(qAbs(est.rate - 3.0) < 0.0001);
    QVERIFY(est.hasEta);
    QVERIFY(qAbs(est.remainingSec - 30.0) < 0.01);

    const auto zeroEst = LibreConnect::computeProgress(0.0, 0.0, 0.0, 0.1, 0.9);
    QVERIFY(qAbs(zeroEst.fraction - 0.1) < 0.0001);
    QVERIFY(!zeroEst.hasEta);
}

void LiveTests::testUnicodePersianZipPathExtraction()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QDir persianDir(QDir(tmpDir.path()).filePath(QStringLiteral("کلاس آزمایشی ۱")));
    QVERIFY(persianDir.mkpath(QStringLiteral(".")));
    const QString persianZipPath = persianDir.filePath(QStringLiteral("جلسه اول.zip"));

    QByteArray audioFlv = LibreConnect::LiveFlvMuxer::flvHeader(true, false);
    audioFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 0, QByteArrayLiteral("\xAF\x00\x12\x10")));
    audioFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 3500, QByteArrayLiteral("\xAF\x01\xCA\xFE")));

    const QByteArray audioXml = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root><Message time=\"0\"><Date>Mon Dec 16 10:00:00 2024</Date></Message></root>\n");

    const QByteArray chatXml = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root>\n"
        "  <Message time=\"0\"><Date>Mon Dec 16 10:00:00 2024</Date></Message>\n"
        "  <Message time=\"1500\"><String>sendMessage6</String><Object>"
        "<fromName>دانشجو</fromName><text>سلام استاد</text>"
        "</Object></Message>\n"
        "</root>\n");

    const QByteArray zipBytes = makeStoredZip({
        {QByteArrayLiteral("cameraVoip_0.flv"), audioFlv},
        {QByteArrayLiteral("cameraVoip_0.xml"), audioXml},
        {QByteArrayLiteral("ftchat_0.xml"), chatXml},
    });
    {
        QFile zf(persianZipPath);
        QVERIFY(zf.open(QIODevice::WriteOnly));
        QCOMPARE(zf.write(zipBytes), zipBytes.size());
    }

    // 1) Direct extractZip() verification with Persian/spaced source AND destination paths
    const QString persianExtractDir = QDir(tmpDir.path()).filePath(QStringLiteral("خروجی آزمایشی ۱"));
    QVERIFY(QDir().mkpath(persianExtractDir));
    QString extractErr;
    QVERIFY2(TimelineEngine::extractZip(persianZipPath, persianExtractDir, extractErr), qPrintable(extractErr));
    QVERIFY(QFileInfo::exists(QDir(persianExtractDir).filePath(QStringLiteral("cameraVoip_0.flv"))));
    QVERIFY(QFileInfo::exists(QDir(persianExtractDir).filePath(QStringLiteral("ftchat_0.xml"))));

    // 2) Full TimelineEngine::openZip() end-to-end on the Persian/spaced ZIP path
    TimelineEngine tl;
    QSignalSpy readySpy(&tl, &TimelineEngine::timelineReady);
    tl.openZip(persianZipPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 10000);
    QVERIFY2(tl.loaded(), qPrintable(tl.errorMessage()));
    QVERIFY(tl.errorMessage().isEmpty());
    QCOMPARE(tl.archiveName(), QStringLiteral("جلسه اول.zip"));
    QCOMPARE(tl.audioSegments().size(), 1);
    QVERIFY(qAbs(tl.audioSegments().first().durationSec - 3.5) < 0.05);
    QCOMPARE(tl.chatModel()->totalCount(), 1);
    QCOMPARE(tl.chatModel()->data(tl.chatModel()->index(0), ChatModel::SenderRole).toString(),
             QStringLiteral("دانشجو"));
}

void LiveTests::testMultiUniversityUrlAndSlugHandling()
{
    using namespace LibreConnect::FormatUtils;

    // 1) Shiraz-style root URLs
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc2.shirazu.ac.ir/p6h4d0r5t9z/")),
             QStringLiteral("p6h4d0r5t9z"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc2.shirazu.ac.ir/p6h4d0r5t9z/"),
                                 QStringLiteral("p6h4d0r5t9z")).toString(),
             QStringLiteral("https://vc2.shirazu.ac.ir/p6h4d0r5t9z/output/p6h4d0r5t9z.zip?download=zip"));

    // 2) Non-Shiraz university hosts (Shahid Beheshti University)
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/p1234567/")),
             QStringLiteral("p1234567"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/p1234567/"),
                                 QStringLiteral("p1234567")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/p1234567/output/p1234567.zip?download=zip"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://azadac.sbu.ac.ir/pabcdef12/?proto=true")),
             QStringLiteral("pabcdef12"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://azadac.sbu.ac.ir/pabcdef12/?proto=true"),
                                 QStringLiteral("pabcdef12")).toString(),
             QStringLiteral("https://azadac.sbu.ac.ir/pabcdef12/output/pabcdef12.zip?download=zip"));

    // 3) Subpath deployments preserve path prefix before <slug> and offer fallback candidates
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/")),
             QStringLiteral("p123456"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/"),
                                 QStringLiteral("p123456")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/output/p123456.zip?download=zip"));
    const QList<QUrl> subpathCandidates = buildZipDownloadCandidates(
        QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/"), QStringLiteral("p123456"));
    QCOMPARE(subpathCandidates.size(), 4);
    QCOMPARE(subpathCandidates.at(0).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/output/p123456.zip?download=zip"));
    QCOMPARE(subpathCandidates.at(1).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/output/p123456.zip"));
    QCOMPARE(subpathCandidates.at(2).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/p123456/output/p123456.zip?download=zip"));
    QCOMPARE(subpathCandidates.at(3).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/p123456/output/p123456.zip"));

    // 4) Non-p slugs preceded by known recording/meeting markers
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/recording/math-101/")),
             QStringLiteral("math-101"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/recording/math-101/"),
                                 QStringLiteral("math-101")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/recording/math-101/output/math-101.zip?download=zip"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/ac/meetings/algo_s1/")),
             QStringLiteral("algo_s1"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/ac/meetings/algo_s1/"),
                                 QStringLiteral("algo_s1")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/ac/meetings/algo_s1/output/algo_s1.zip?download=zip"));

    // 5) Direct /output/*.zip URLs preserve path and ensure ?download=zip
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/p123456/output/custom_rec.zip")),
             QStringLiteral("p123456"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/p123456/output/custom_rec.zip"),
                                 QStringLiteral("p123456")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/p123456/output/custom_rec.zip?download=zip"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip")),
             QStringLiteral("lecture01"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip"),
                                 QStringLiteral("lecture01")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip?download=zip"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip?download=zip"),
                                 QStringLiteral("lecture01")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip?download=zip"));

    // 6) LMS wrapper URLs & Adobe internal PDF URLs must not be treated as recording slugs
    const QString moodleUrl = QStringLiteral("https://lms.sbu.ac.ir/mod/adobeconnect/view.php?id=456");
    QVERIFY(isLikelyLmsWrapperUrl(moodleUrl));
    QVERIFY(!isLikelyAdobeConnectUrl(moodleUrl));
    QVERIFY(extractRecordingSlug(moodleUrl).isEmpty());
    QVERIFY(!buildZipDownloadUrl(moodleUrl, QStringLiteral("p123456")).isValid());

    const QString courseUrl = QStringLiteral("https://elearn.sbu.ac.ir/course/view.php?id=12");
    QVERIFY(isLikelyLmsWrapperUrl(courseUrl));
    QVERIFY(!isLikelyAdobeConnectUrl(courseUrl));
    QVERIFY(extractRecordingSlug(courseUrl).isEmpty());

    const QString pdfAssetUrl = QStringLiteral("https://vc.sbu.ac.ir/_a7/p1234567/source/slides.pdf");
    QVERIFY(!isLikelyLmsWrapperUrl(pdfAssetUrl));
    QVERIFY(isLikelyAdobeConnectUrl(pdfAssetUrl));
    QVERIFY(extractRecordingSlug(pdfAssetUrl).isEmpty());

    // 6b) Ordinary LMS/portal path words and PATH_INFO PHP scripts must NOT false-positive as recording slugs
    QVERIFY(extractRecordingSlug(QStringLiteral("https://lms.sbu.ac.ir/user/profile.php?id=5")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://lms.sbu.ac.ir/programs/")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/playback/")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://elearn.sbu.ac.ir/course/class/123")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/class/10/students")).isEmpty());
    QVERIFY(isLikelyLmsWrapperUrl(QStringLiteral("https://lms.sbu.ac.ir/pluginfile.php/1234/mod_resource/content/1/slides.pdf")));
    QVERIFY(!isLikelyAdobeConnectUrl(QStringLiteral("https://elearn.sbu.ac.ir/course/class/123")));
    QVERIFY(WebSessionManager::isGenericPortalHost(QStringLiteral("https://elearn.sbu.ac.ir/course/view.php")));
    QVERIFY(WebSessionManager::isGenericPortalHost(QStringLiteral("https://sso.sbu.ac.ir/login")));

    // 6c) Direct /<prefix>/output/<name>.zip URLs yield distinct file stems instead of colliding on <prefix>
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/ac/output/lec1.zip")),
             QStringLiteral("lec1"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/ac/output/lec2.zip")),
             QStringLiteral("lec2"));

    // 7) Redacted diagnostics helper strips userinfo and sensitive tokens (including percent-encoded inside swfUrl)
    const QString sensitive = QStringLiteral(
        "https://alice:hunter2@vc.sbu.ac.ir/p1234567/?ticket=sec_tkt&session=breez123&BREEZESESSION=bs456&token=abc"
        "&swfUrl=https%3A%2F%2Fvc.sbu.ac.ir%2Fcommon%2Fshell.swf%3Fticket%3Denc_secret_99%26appInstance%3D7%2F1");
    const QString redacted = redactUrlForDebug(sensitive);
    QVERIFY(!redacted.contains(QStringLiteral("hunter2")));
    QVERIFY(!redacted.contains(QStringLiteral("sec_tkt")));
    QVERIFY(!redacted.contains(QStringLiteral("breez123")));
    QVERIFY(!redacted.contains(QStringLiteral("bs456")));
    QVERIFY(!redacted.contains(QStringLiteral("=abc")));
    QVERIFY(!redacted.contains(QStringLiteral("enc_secret_99")));
    QVERIFY(redacted.contains(QStringLiteral("<REDACTED>")));
    QVERIFY(redacted.contains(QStringLiteral("vc.sbu.ac.ir/p1234567/")));
}

void LiveTests::testRecordingZipCookies404FallbackAndErrorClassification()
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
        QVERIFY(session.lastError().contains(QStringLiteral("۴۰۴")));
        QVERIFY(session.lastError().contains(QStringLiteral("p1234567")));
    }

    // 3) 403 Forbidden -> actionable 403 Persian error
    mode = ServerMode::Forbidden403;
    {
        session.clearLastError();
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Forbidden"));
        QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
        QVERIFY(session.lastError().contains(QStringLiteral("۴۰۳")));
    }

    // 4) Login page HTML -> actionable session/login Persian error
    mode = ServerMode::LoginHtml;
    {
        session.clearLastError();
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Login"));
        QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
        QVERIFY(session.lastError().contains(QStringLiteral("ورود")) || session.lastError().contains(QStringLiteral("نشست")));
    }

    // 4b) Large >16KB SSO login page with #404040 in CSS -> still classified as login/session-expired, NOT 404
    mode = ServerMode::LargeSsoLoginHtml;
    {
        session.clearLastError();
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Large SSO"));
        QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
        QVERIFY(session.lastError().contains(QStringLiteral("ورود")) || session.lastError().contains(QStringLiteral("نشست")));
        QVERIFY(!session.lastError().contains(QStringLiteral("۴۰۴")));
    }

    // 5) Unsupported non-Adobe HTML page containing #404040 / 404px -> NOT misclassified as 404
    mode = ServerMode::UnsupportedHtmlWithHex404;
    {
        session.clearLastError();
        session.downloadRecordingZip(baseRecUrl, QStringLiteral("SBU Unsupported"));
        QTRY_VERIFY_WITH_TIMEOUT(!session.downloading() && !session.lastError().isEmpty(), 4000);
        QVERIFY(session.lastError().contains(QStringLiteral("غیرپشتیبانی")) || session.lastError().contains(QStringLiteral("غیرادوبی")));
        QVERIFY(!session.lastError().contains(QStringLiteral("۴۰۴")));
    }

    // 6) LMS wrapper URL rejected immediately with clear message
    {
        session.clearLastError();
        session.downloadRecordingZip(QStringLiteral("https://lms.sbu.ac.ir/mod/adobeconnect/view.php?id=99"),
                                     QStringLiteral("Moodle Link"));
        QVERIFY(!session.downloading());
        QVERIFY(session.lastError().contains(QStringLiteral("LMS")) || session.lastError().contains(QStringLiteral("مودل")));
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

        // Item 0: primary ?download=zip gets 404 (even via LoadFailedStatus htmlReturned=false) -> fallback to direct .zip -> second 404 -> clear 404 error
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
        QVERIFY(queue.data(queue.index(0), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("۴۰۴")));

        // Item 1 started automatically: simulate 403 Forbidden -> immediate clear 403 error
        QCOMPARE(requestedDownloads.size(), 3);
        queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("403 Forbidden"), true,
                                                  QStringLiteral("https://vc.sbu.ac.ir/p7654322/output/p7654322.zip?download=zip"),
                                                  QStringLiteral("Access Denied"));
        QCOMPARE(queue.data(queue.index(1), RecordingQueueModel::StatusRole).toString(), QStringLiteral("error"));
        QVERIFY(queue.data(queue.index(1), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("۴۰۳")));

        // Item 2 started automatically: simulate login redirect -> immediate clear login error
        QCOMPARE(requestedDownloads.size(), 4);
        queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("Adobe Connect Login"), true,
                                                  QStringLiteral("https://vc.sbu.ac.ir/system/login"),
                                                  QStringLiteral("Login Password"));
        QCOMPARE(queue.data(queue.index(2), RecordingQueueModel::StatusRole).toString(), QStringLiteral("error"));
        QVERIFY(queue.data(queue.index(2), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("ورود")));

        // Item 3 started automatically: Persian SSO page with password input marker -> immediate clear login error
        QCOMPARE(requestedDownloads.size(), 5);
        queue.notifyBrowserDownloadFailedDetailed(QStringLiteral("احراز هویت مرکزی"), true,
                                                  QStringLiteral("https://sso.sbu.ac.ir/login"),
                                                  QStringLiteral("نام کاربری رمز عبور [LC_PWD_INPUT]"));
        QCOMPARE(queue.data(queue.index(3), RecordingQueueModel::StatusRole).toString(), QStringLiteral("error"));
        QVERIFY(queue.data(queue.index(3), RecordingQueueModel::StatusTextRole).toString().contains(QStringLiteral("ورود")));
    }

    // 8) LiveRoomClient: LMS wrapper rejected, 404 gives clear 404 error, CAS login + JS-escaped shell.swf handled
    {
        LiveRoomClient lmsClient;
        lmsClient.connectToRoom(QStringLiteral("https://lms.sbu.ac.ir/mod/adobeconnect/view.php?id=55"), &session);
        QVERIFY(!lmsClient.connecting());
        QVERIFY(lmsClient.lastError().contains(QStringLiteral("LMS")) || lmsClient.lastError().contains(QStringLiteral("مودل")));

        mode = ServerMode::Always404;
        LiveRoomClient notFoundClient;
        QSignalSpy stateSpy(&notFoundClient, &LiveRoomClient::stateChanged);
        notFoundClient.connectToRoom(QStringLiteral("http://127.0.0.1:%1/r999/").arg(srv.serverPort()), &session);
        QTRY_VERIFY_WITH_TIMEOUT(!notFoundClient.connecting() && !notFoundClient.lastError().isEmpty(), 4000);
        QVERIFY(notFoundClient.lastError().contains(QStringLiteral("۴۰۴")));

        const auto casLoginInfo = LibreConnect::LiveRoomBootstrap::parseHtmlBootstrap(
            QStringLiteral("<html><head><title>CAS Login</title></head><body><input type=\"password\" name=\"pw\"></body></html>"),
            QStringLiteral("https://vc.sbu.ac.ir"),
            QStringLiteral("vc.sbu.ac.ir"),
            QStringLiteral("https://sso.sbu.ac.ir/cas/login"));
        QVERIFY(!casLoginInfo.valid);
        QVERIFY(casLoginInfo.loginPageDetected);

        const auto escapedSwfInfo = LibreConnect::LiveRoomBootstrap::parseHtmlBootstrap(
            QStringLiteral("<html><body><script>var cfg={\"url\":\"\\/ac\\/common\\/shell.swf?ticket=sbuticket123456&appInstance=7\\/9001\\/\"};</script></body></html>"),
            QStringLiteral("https://vc.sbu.ac.ir"),
            QStringLiteral("vc.sbu.ac.ir"),
            QStringLiteral("https://vc.sbu.ac.ir/ac/r9001/"));
        QVERIFY(escapedSwfInfo.valid);
        QCOMPARE(escapedSwfInfo.ticket, QStringLiteral("sbuticket123456"));
    }
}

QTEST_MAIN(LiveTests)
#include "LiveTests.moc"
