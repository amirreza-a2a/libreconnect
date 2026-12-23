#include <QtTest/QtTest>

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTemporaryDir>

#include "AudioFilterChain.h"
#include "ChatModel.h"
#include "LiveFlvMuxer.h"
#include "MpvItem.h"
#include "TestHelpers.h"
#include "TimelineEngine.h"
#include "WhiteboardEngine.h"

class PlayerTests : public QObject
{
    Q_OBJECT

public:
    static void initMain() { LibreConnectTest::initMainCommon(); }

private slots:
    void initTestCase();
    void cleanupTestCase();

    void testMpvFilterRuntimeErrorDetection();
    void testFlvNativeProbeAndNestedZipOpen();
    void testWhiteboardEngineParsing();
    void testChatXmlAndChatModelSync();
    void testUnicodePersianZipPathExtraction();
    void testAvSyncDriftPolicy();
    void testMainstreamXmlMillisecondOffsets();

private:
    LibreConnectTest::IsolatedTestEnv m_env;
};

void PlayerTests::initTestCase()
{
    m_env.init(QStringLiteral("LibreConnectPlayerTests"));
}

void PlayerTests::cleanupTestCase()
{
    m_env.cleanup();
}

void PlayerTests::testMpvFilterRuntimeErrorDetection()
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

void PlayerTests::testFlvNativeProbeAndNestedZipOpen()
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

    const QByteArray nestedZip = LibreConnectTest::makeStoredZip({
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

void PlayerTests::testWhiteboardEngineParsing()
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

void PlayerTests::testChatXmlAndChatModelSync()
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
    QCOMPARE(parsed.at(0).sender, QStringLiteral("User #9876"));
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
    QCOMPARE(model.data(model.index(2), ChatModel::SenderRole).toString(), QStringLiteral("User #9876"));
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

void PlayerTests::testUnicodePersianZipPathExtraction()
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

    const QByteArray zipBytes = LibreConnectTest::makeStoredZip({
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

void PlayerTests::testAvSyncDriftPolicy()
{
    using namespace LibreConnect;

    // 1) Small drift inside deadband -> no action
    {
        const auto d = evaluateAvSyncDrift(0.015, 1.0, /*isVideo=*/true, /*isHeavyAudioFilter=*/false, false);
        QCOMPARE(d.action, AvSyncAction::None);
        QVERIFY(qAbs(d.targetSpeed - 1.0) < 0.0001);
    }

    // 2) Moderate video drift (+100ms ahead -> slow down slightly; -120ms behind -> speed up slightly)
    {
        const auto ahead = evaluateAvSyncDrift(0.10, 1.0, true, false, false);
        QCOMPARE(ahead.action, AvSyncAction::SpeedNudge);
        QVERIFY(ahead.targetSpeed < 1.0 && ahead.targetSpeed >= 0.94);

        const auto behind = evaluateAvSyncDrift(-0.12, 1.0, true, false, false);
        QCOMPARE(behind.action, AvSyncAction::SpeedNudge);
        QVERIFY(behind.targetSpeed > 1.0 && behind.targetSpeed <= 1.06);
    }

    // 3) Hysteresis: while nudged, 30ms stays nudged; 15ms restores nominal speed
    {
        const auto hold = evaluateAvSyncDrift(0.030, 1.5, true, false, /*currentlyNudged=*/true);
        QCOMPARE(hold.action, AvSyncAction::SpeedNudge);
        QVERIFY(hold.targetSpeed < 1.5);

        const auto release = evaluateAvSyncDrift(0.015, 1.5, true, false, /*currentlyNudged=*/true);
        QCOMPARE(release.action, AvSyncAction::RestoreSpeed);
        QVERIFY(qAbs(release.targetSpeed - 1.5) < 0.0001);
    }

    // 4) Large drift (> 220ms) -> HardSeek with nominal speed
    {
        const auto seek = evaluateAvSyncDrift(-0.30, 1.25, true, false, true);
        QCOMPARE(seek.action, AvSyncAction::HardSeek);
        QVERIFY(qAbs(seek.targetSpeed - 1.25) < 0.0001);
    }

    // 5) Audio with heavy neural filter -> never nudges speed; restores if previously nudged; hard-seeks past 450ms
    {
        const auto noNudge = evaluateAvSyncDrift(0.12, 1.0, false, /*isHeavyAudioFilter=*/true, false);
        QCOMPARE(noNudge.action, AvSyncAction::None);

        const auto clearNudge = evaluateAvSyncDrift(0.12, 1.0, false, /*isHeavyAudioFilter=*/true, true);
        QCOMPARE(clearNudge.action, AvSyncAction::RestoreSpeed);

        const auto heavySeek = evaluateAvSyncDrift(0.50, 1.0, false, /*isHeavyAudioFilter=*/true, false);
        QCOMPARE(heavySeek.action, AvSyncAction::HardSeek);
    }

    // 6) Non-finite drift safely returns None / RestoreSpeed
    {
        const auto nanIdle = evaluateAvSyncDrift(qQNaN(), 1.0, true, false, false);
        QCOMPARE(nanIdle.action, AvSyncAction::None);
        const auto nanNudged = evaluateAvSyncDrift(qQNaN(), 1.0, true, false, true);
        QCOMPARE(nanNudged.action, AvSyncAction::RestoreSpeed);
    }
}

void PlayerTests::testMainstreamXmlMillisecondOffsets()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    // 1) Direct parseMainstreamOffsets() verification (CDATA, leading slash, streamRemoved ignored, msg-time fallback)
    const QString msXmlPath = QDir(tmpDir.path()).filePath(QStringLiteral("mainstream.xml"));
    const QByteArray msXmlBytes = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root>\n"
        "  <Message time=\"0\"><Date>Tue Dec 22 10:42:26 2026</Date></Message>\n"
        "  <Message time=\"0\" type=\"data\">\n"
        "    <Method><![CDATA[playEvent]]></Method>\n"
        "    <String><![CDATA[streamAdded]]></String>\n"
        "    <Array><Object>\n"
        "      <startTime><![CDATA[35]]></startTime>\n"
        "      <streamId><![CDATA[cameraVoip_0]]></streamId>\n"
        "      <streamName><![CDATA[/cameraVoip_0_3]]></streamName>\n"
        "    </Object></Array>\n"
        "  </Message>\n"
        "  <Message time=\"17417\" type=\"data\">\n"
        "    <Method><![CDATA[playEvent]]></Method>\n"
        "    <String><![CDATA[streamAdded]]></String>\n"
        "    <Array><Object>\n"
        "      <startTime><![CDATA[17485]]></startTime>\n"
        "      <streamId><![CDATA[screenshare_2]]></streamId>\n"
        "      <streamName><![CDATA[/screenshare_2_4]]></streamName>\n"
        "    </Object></Array>\n"
        "  </Message>\n"
        "  <Message time=\"1185782\" type=\"data\">\n"
        "    <Method><![CDATA[playEvent]]></Method>\n"
        "    <String><![CDATA[streamRemoved]]></String>\n"
        "    <Array><Object>\n"
        "      <startTime><![CDATA[999999]]></startTime>\n"
        "      <streamName><![CDATA[/cameraVoip_0_3]]></streamName>\n"
        "    </Object></Array>\n"
        "  </Message>\n"
        "  <Message time=\"1224226\" type=\"data\">\n"
        "    <Method><![CDATA[playEvent]]></Method>\n"
        "    <String><![CDATA[streamAdded]]></String>\n"
        "    <Array><Object>\n"
        "      <startTime><![CDATA[1224231]]></startTime>\n"
        "      <streamId><![CDATA[cameraVoip_0]]></streamId>\n"
        "      <streamName><![CDATA[cameraVoip_0_5.flv]]></streamName>\n"
        "    </Object></Array>\n"
        "  </Message>\n"
        "</root>\n");
    {
        QFile f(msXmlPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Text));
        QCOMPARE(f.write(msXmlBytes), msXmlBytes.size());
    }

    const QHash<QString, double> offsets = TimelineEngine::parseMainstreamOffsets(msXmlPath);
    QCOMPARE(offsets.size(), 3);
    QVERIFY(offsets.contains(QStringLiteral("cameraVoip_0_3")));
    QVERIFY(offsets.contains(QStringLiteral("screenshare_2_4")));
    QVERIFY(offsets.contains(QStringLiteral("cameraVoip_0_5")));
    QVERIFY(qAbs(offsets.value(QStringLiteral("cameraVoip_0_3")) - 0.035) < 0.0005);
    QVERIFY(qAbs(offsets.value(QStringLiteral("screenshare_2_4")) - 17.485) < 0.0005);
    QVERIFY(qAbs(offsets.value(QStringLiteral("cameraVoip_0_5")) - 1224.231) < 0.0005);

    // 2) Full TimelineEngine::openZip() end-to-end: <Date> says screenshare is +14.0s after audio,
    //    but mainstream.xml proves it is +17.450s after audio (3.45s A/V skew eliminated).
    QByteArray audioFlv = LibreConnect::LiveFlvMuxer::flvHeader(true, false);
    audioFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 0, QByteArrayLiteral("\xAF\x00\x12\x10")));
    audioFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 5000, QByteArrayLiteral("\xAF\x01\xAA\xBB")));

    QByteArray videoFlv = LibreConnect::LiveFlvMuxer::flvHeader(false, true);
    videoFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x09, 0, QByteArrayLiteral("\x17\x00\x00\x00\x00")));
    videoFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x09, 5000, QByteArrayLiteral("\x17\x01\x00\x00\x00")));

    const QByteArray chatXml = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root><Message time=\"0\"><Date>Tue Dec 22 10:42:26 2026</Date></Message></root>\n");
    const QByteArray cam3Xml = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root><Message time=\"0\"><Date>Tue Dec 22 10:42:36 2026</Date></Message></root>\n");
    const QByteArray screenXml = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root><Message time=\"0\"><Date>Tue Dec 22 10:42:50 2026</Date></Message></root>\n");
    const QByteArray cam5Xml = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root><Message time=\"0\"><Date>Tue Dec 22 11:03:00 2026</Date></Message></root>\n");

    const QByteArray zipBytes = LibreConnectTest::makeStoredZip({
        {QByteArrayLiteral("mainstream.xml"), msXmlBytes},
        {QByteArrayLiteral("ftchat0.xml"), chatXml},
        {QByteArrayLiteral("cameraVoip_0_3.flv"), audioFlv},
        {QByteArrayLiteral("cameraVoip_0_3.xml"), cam3Xml},
        {QByteArrayLiteral("screenshare_2_4.flv"), videoFlv},
        {QByteArrayLiteral("screenshare_2_4.xml"), screenXml},
        {QByteArrayLiteral("cameraVoip_0_5.flv"), audioFlv},
        {QByteArrayLiteral("cameraVoip_0_5.xml"), cam5Xml},
    });
    const QString zipPath = QDir(tmpDir.path()).filePath(QStringLiteral("mainstream_sync.zip"));
    {
        QFile zf(zipPath);
        QVERIFY(zf.open(QIODevice::WriteOnly));
        QCOMPARE(zf.write(zipBytes), zipBytes.size());
    }

    TimelineEngine tl;
    QSignalSpy readySpy(&tl, &TimelineEngine::timelineReady);
    tl.openZip(zipPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 10000);
    QVERIFY2(tl.loaded(), qPrintable(tl.errorMessage()));
    QCOMPARE(tl.audioSegments().size(), 2);
    QCOMPARE(tl.videoSegments().size(), 1);

    const double cam3Offset = tl.audioSegments().at(0).recordingOffsetSec;
    const double cam5Offset = tl.audioSegments().at(1).recordingOffsetSec;
    const double screenOffset = tl.videoSegments().at(0).recordingOffsetSec;

    // Exact millisecond relative A/V offsets from mainstream.xml:
    QVERIFY(qAbs((screenOffset - cam3Offset) - 17.450) < 0.001);
    QVERIFY(qAbs((cam5Offset - cam3Offset) - 1224.196) < 0.001);
    // Still anchored close to globalT0 wall-clock (~9.9s) so chat/whiteboard stay aligned:
    QVERIFY(cam3Offset >= 9.5 && cam3Offset <= 10.5);
}

QTEST_MAIN(PlayerTests)
#include "PlayerTests.moc"
