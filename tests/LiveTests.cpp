#include <QtTest/QtTest>

#include <QAbstractSocket>
#include <QByteArray>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpSocket>
#include <QVariantList>
#include <QVariantMap>

#include "LiveFlvMuxer.h"
#include "LiveFrameDemuxer.h"
#include "LiveRoomBootstrap.h"
#include "LiveRoomClient.h"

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

private slots:
    void testSoSyncUserListAndRoles();
    void testChangeListOldValueAndTopLevelData();
    void testSoSyncCmdStringChat();
    void testPodDiscoveryAndChatSync();
    void testBinaryChunkReassemblyAndF0V0VGuard();
    void testLiveFlvMuxerTagFramingAndLoopback();
    void testBootstrapCapturedAndFallbackLogic();
};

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

QTEST_MAIN(LiveTests)
#include "LiveTests.moc"
