#include <QtTest/QtTest>

#include <QByteArray>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QProcess>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstring>

#include "AudioFilterChain.h"
#include "FfmpegLocator.h"
#include "ChatModel.h"
#include "LiveFlvMuxer.h"
#include "MpvItem.h"
#include "TestHelpers.h"
#include "TimelineEngine.h"
#include "WhiteboardEngine.h"
#include "BatchTranscriptQueue.h"
#include "LibraryModel.h"
#include "LibraryTranscriptSearchModel.h"
#include "SilenceSkipper.h"
#include "TranscriptEngine.h"
#include "TranscriptModel.h"
#include "DeckPdfExporter.h"
#include "TranscriptStudyExport.h"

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
    void testPowerPointProducerHybridParsing();
    void testChatXmlAndChatModelSync();
    void testUnicodePersianZipPathExtraction();
    void testAvSyncDriftPolicy();
    void testMainstreamXmlMillisecondOffsets();
    void testTranscriptModelAndEngineCache();
    void testSlideAlignedStudyPack();
    void testTranscriptFfmpegPtsAlignmentAndCacheVersion();
    void testOfflineWebcamSegmentsAndFollowerSync();
    void testCrossSessionTranscriptSearchAndNormalization();
    void testBatchTranscriptQueueSkipCancelAndFailure();
    void testTranscriptCacheMigrationAfterFileMove();
    void testSilenceSkipperVadWordsAndFfmpegParsing();
    void testCustomPromptTemplatesAndTokenEstimation();
    void testTranscriptEngineRealNativeAudio();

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

    // 1c) Webcam-only FLV with 1-byte 0x08 audio stub tag must not be misclassified as having decodable audio
    {
        QByteArray camStubFlv = LibreConnect::LiveFlvMuxer::flvHeader(true, true);
        camStubFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x08, 0, QByteArrayLiteral("\xAF")));
        camStubFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x09, 0, QByteArrayLiteral("\x17\x00\x00\x00\x00")));
        camStubFlv.append(LibreConnect::LiveFlvMuxer::encodeFlvTag(0x09, 5000, QByteArrayLiteral("\x27\x01\x00\x00\x00")));
        const QString camStubPath = QDir(tmpDir.path()).filePath(QStringLiteral("cam_audio_stub.flv"));
        QFile cf(camStubPath);
        QVERIFY(cf.open(QIODevice::WriteOnly));
        QCOMPARE(cf.write(camStubFlv), camStubFlv.size());
        cf.close();

        bool camAudio = true;
        bool camVideo = false;
        const double camDur = TimelineEngine::probeFlvNative(camStubPath, camAudio, camVideo);
        QVERIFY(!camAudio);
        QVERIFY(camVideo);
        QVERIFY(qAbs(camDur - 5.0) < 0.001);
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

    // 1b) Multi-ftcontent*.xml across recording pause/resume (smaller pre-pause + larger post-pause)
    const QDir pauseDir(QDir(tmpDir.path()).filePath(QStringLiteral("pause_resume")));
    QVERIFY(pauseDir.mkpath(QStringLiteral(".")));
    {
        QFile cat(pauseDir.filePath(QStringLiteral("indexstream.xml")));
        QVERIFY(cat.open(QIODevice::WriteOnly | QIODevice::Text));
        cat.write(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Object><ctID>20</ctID><theName>اسلاید مدار.pdf</theName><theType>pdf2swf</theType>"
            "<downloadUrl>/_a7/p20/source/madar.pdf</downloadUrl></Object>\n"
            "</root>\n");
    }
    {
        // Pre-pause stream (smaller, started 10s before globalT0 = 2024-12-16 10:00:00)
        QFile ft4(pauseDir.filePath(QStringLiteral("ftcontent4.xml")));
        QVERIFY(ft4.open(QIODevice::WriteOnly | QIODevice::Text));
        ft4.write(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Message time=\"0\"><Date>Mon Dec 16 09:59:50 2024</Date></Message>\n"
            "  <Message time=\"0\"><Method>playEvent</Method><String>setContentSo</String>"
            "<Array><Object><name>ctID</name><newValue>20</newValue></Object></Array></Message>\n"
            "  <Message time=\"1000\"><Method>playEvent</Method><String>setPdfContentSo</String>"
            "<Array><Object><name>memento</name><newValue>tPgNum-0|bPgNum-0|tPgPct-0|bPgPct-1|AR-1.333|zmR-1.0</newValue></Object></Array></Message>\n"
            "  <Message time=\"40000\"><Method>playEvent</Method><String>setPdfContentSo</String>"
            "<Array><Object><name>memento</name><newValue>tPgNum-1|bPgNum-1|tPgPct-0|bPgPct-1|AR-1.333|zmR-1.0</newValue></Object></Array></Message>\n"
            "</root>\n");
    }
    {
        // Post-pause stream (larger, started 200s after globalT0)
        QFile ft9(pauseDir.filePath(QStringLiteral("ftcontent9.xml")));
        QVERIFY(ft9.open(QIODevice::WriteOnly | QIODevice::Text));
        QByteArray postXml(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Message time=\"0\"><Date>Mon Dec 16 10:03:20 2024</Date></Message>\n"
            "  <Message time=\"0\"><Method>playEvent</Method><String>setContentSo</String>"
            "<Array><Object><name>ctID</name><newValue>20</newValue></Object></Array></Message>\n");
        for (int i = 0; i < 6; ++i) {
            postXml.append(
                QStringLiteral(
                    "  <Message time=\"%1\"><Method>playEvent</Method><String>setPdfContentSo</String>"
                    "<Array><Object><name>memento</name><newValue>tPgNum-%2|bPgNum-%2|tPgPct-0|bPgPct-1|AR-1.333|zmR-1.0</newValue></Object></Array></Message>\n")
                    .arg((i + 1) * 5000)
                    .arg(i + 2)
                    .toUtf8());
        }
        postXml.append("</root>\n");
        ft9.write(postXml);
    }
    {
        auto pauseParsed = WhiteboardEngine::parseFromDirectory(pauseDir.path(), globalT0);
        WhiteboardEngine pauseWb;
        pauseWb.applyParsedData(std::move(pauseParsed), pauseDir.path());
        // Before pause (t=5s): pre-pause ftcontent4.xml page 1 (0-based 0) MUST be visible
        pauseWb.updatePosition(5.0);
        QCOMPARE(pauseWb.currentCtId(), 20);
        QVERIFY(pauseWb.currentContentIsPdf());
        QCOMPARE(pauseWb.currentPdfPage(), 1);
        // Negative offset preserved: time=40000ms - 10s = 30s -> at t=31s page 2 (0-based 1) is active
        pauseWb.updatePosition(31.0);
        QCOMPARE(pauseWb.currentPdfPage(), 2);
        // After pause/resume (t=212s): post-pause ftcontent9.xml page 4 (0-based 3) is active
        pauseWb.updatePosition(212.0);
        QCOMPARE(pauseWb.currentPdfPage(), 4);
    }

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

void PlayerTests::testPowerPointProducerHybridParsing()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QDateTime globalT0 = QDateTime::fromString(QStringLiteral("2026-12-22T10:00:00"), Qt::ISODate);

    const QDir sessionDir(QDir(tmpDir.path()).filePath(QStringLiteral("ppt_session")));
    QVERIFY(sessionDir.mkpath(QStringLiteral(".")));

    {
        QFile cat(sessionDir.filePath(QStringLiteral("indexstream.xml")));
        QVERIFY(cat.open(QIODevice::WriteOnly | QIODevice::Text));
        cat.write(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Object>\n"
            "    <newValue><documentDescriptor>"
            "<ctID>9</ctID><theName>Ch 7 (Pairwise Alignment).pptx</theName>"
            "<theType>producer-hybrid</theType><contentW>960</contentW><contentH>720</contentH>"
            "<theUrl>/_a7/pl39alllupr3/default/viewer.swf</theUrl>"
            "</documentDescriptor></newValue>\n"
            "    <oldValue><documentDescriptor>"
            "<ctID>9</ctID><theName>StaleOldName.pptx</theName>"
            "<theType>producer-hybrid</theType><contentW>640</contentW><contentH>480</contentH>"
            "</documentDescriptor></oldValue>\n"
            "  </Object>\n"
            "  <Object><ctID>12</ctID><theName>Whiteboard 12</theName><theType>whiteboard</theType></Object>\n"
            "</root>\n");
    }
    {
        QFile ftc(sessionDir.filePath(QStringLiteral("ftcontent1.xml")));
        QVERIFY(ftc.open(QIODevice::WriteOnly | QIODevice::Text));
        ftc.write(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Message time=\"0\"><Date>Tue Dec 22 10:00:00 2026</Date></Message>\n"
            "  <Message time=\"1000\"><Method>playEvent</Method><String>setContentSo</String>"
            "<Array><Object><name>ctID</name><newValue>9</newValue></Object></Array></Message>\n"
            "  <Message time=\"1500\"><Method>playEvent</Method><String>setPptLoaderSo</String>"
            "<Array><Object><name>slideIndex</name><newValue>0</newValue></Object>"
            "<Object><name>slideTitle</name><newValue>Type I Alignment</newValue></Object></Array></Message>\n"
            "  <Message time=\"2000\"><Method>playEvent</Method><String>setPptLoaderSo</String>"
            "<Array><Object><name>animationState</name><newValue>0_1200</newValue></Object></Array></Message>\n"
            "  <Message time=\"3000\"><Method>playEvent</Method><String>setPptLoaderSo</String>"
            "<Array><Object><name>slideIndex</name><newValue>1</newValue></Object></Array></Message>\n"
            "  <Message time=\"3100\"><Method>playEvent</Method><String>setPptLoaderSo</String>"
            "<Array><Object><name>slideTitle</name><newValue>Score of Type I Semi-global Alignment</newValue></Object></Array></Message>\n"
            "  <Message time=\"3500\"><Method>playEvent</Method><String>setPptLoaderSo</String>"
            "<Array><Object><name>animationState</name><newValue>1_1233.3333</newValue></Object></Array></Message>\n"
            "  <Message time=\"4000\"><Method>playEvent</Method><String>setWBSo</String>"
            "<Array><Object><name>currentPage</name><newValue>1</newValue></Object>"
            "<Object><name>nativeWidth</name><newValue>800</newValue></Object>"
            "<Object><name>nativeHeight</name><newValue>600</newValue></Object></Array></Message>\n"
            "  <Message time=\"4500\"><Method>playEvent</Method><String>set_WB_So_1</String>"
            "<Array><Object><code>change</code><name>p1</name><newValue>"
            "<type>rectangle</type><x>40</x><y>50</y><width>120</width><height>60</height>"
            "<strokeCol>255</strokeCol><depth>1</depth></newValue></Object></Array></Message>\n"
            "  <Message time=\"5000\"><Method>playEvent</Method><String>setPptLoaderSo</String>"
            "<Array><Object><name>anyChangeSlideIndex</name><newValue>2</newValue></Object></Array></Message>\n"
            "  <Message time=\"6000\"><Method>playEvent</Method><String>setContentSo</String>"
            "<Array><Object><name>ctID</name><newValue>12</newValue></Object></Array></Message>\n"
            "  <Message time=\"7000\"><Method>playEvent</Method><String>setContentSo</String>"
            "<Array><Object><name>ctID</name><newValue>9</newValue></Object></Array></Message>\n"
            "</root>\n");
    }

    auto parsed = WhiteboardEngine::parseFromDirectory(sessionDir.path(), globalT0);
    QCOMPARE(parsed.pdfCtIds, QVector<int>({9}));
    QVERIFY(parsed.pdfEventCount >= 6);
    QCOMPARE(parsed.catalog.value(9).name, QStringLiteral("Ch 7 (Pairwise Alignment).pptx"));
    QCOMPARE(parsed.catalog.value(9).contentWidth, 960.0);
    QCOMPARE(parsed.catalog.value(9).contentHeight, 720.0);

    WhiteboardEngine wb;
    wb.applyParsedData(std::move(parsed), sessionDir.path());
    QVERIFY(wb.hasContent());
    QVERIFY(wb.hasMissingPdfs());
    QCOMPARE(wb.totalPdfCount(), 1);
    QVERIFY(wb.promptTargetIsPowerPoint());
    QCOMPARE(wb.promptTargetPdfName(), QStringLiteral("Ch 7 (Pairwise Alignment).pptx"));
    QCOMPARE(wb.promptTargetPdfDownloadUrl(),
             QStringLiteral("/_a7/pl39alllupr3/output/Ch%207%20%28Pairwise%20Alignment%29.pptx?download=zip"));

    // At 2.5s: slide 1 (0-based 0), animationState ignored, catalog dimensions applied
    wb.updatePosition(2.5);
    QCOMPARE(wb.currentCtId(), 9);
    QVERIFY(wb.currentContentIsPdf());
    QVERIFY(wb.currentContentIsPowerPoint());
    QCOMPARE(wb.currentPdfPage(), 1);
    QCOMPARE(wb.currentSlideTitle(), QStringLiteral("Type I Alignment"));
    QCOMPARE(wb.nativeWidth(), 960.0);
    QCOMPARE(wb.nativeHeight(), 720.0);
    QVERIFY(qAbs(wb.currentPdfState().aspectRatio - (960.0 / 720.0)) < 0.01);

    // At 4.8s: split slideIndex + slideTitle messages preserve slide 2 (0-based 1) + title + overlaid stroke
    wb.updatePosition(4.8);
    QCOMPARE(wb.currentPdfPage(), 2);
    QCOMPARE(wb.currentSlideTitle(), QStringLiteral("Score of Type I Semi-global Alignment"));
    QCOMPARE(wb.activeShapeCount(), 1);
    QCOMPARE(wb.activeShapes().at(0).id, QStringLiteral("p1"));

    // At 5.5s: anyChangeSlideIndex fallback advances to slide 3 (0-based 2)
    wb.updatePosition(5.5);
    QCOMPARE(wb.currentPdfPage(), 3);
    QCOMPARE(wb.activeShapeCount(), 0);

    // At 6.5s: switched to standalone Whiteboard
    wb.updatePosition(6.5);
    QCOMPARE(wb.currentCtId(), 12);
    QVERIFY(!wb.currentContentIsPdf());
    QVERIFY(!wb.currentContentIsPowerPoint());
    QVERIFY(wb.currentSlideTitle().isEmpty());

    // At 7.5s: switching back to PowerPoint restores last slide (3) and last title
    wb.updatePosition(7.5);
    QCOMPARE(wb.currentCtId(), 9);
    QVERIFY(wb.currentContentIsPowerPoint());
    QCOMPARE(wb.currentPdfPage(), 3);
    QCOMPARE(wb.currentSlideTitle(), QStringLiteral("Score of Type I Semi-global Alignment"));

    // Seek backward to 4.8s: state rebuild restores slide 2 + title + overlaid stroke
    wb.updatePosition(4.8);
    QCOMPARE(wb.currentPdfPage(), 2);
    QCOMPARE(wb.currentSlideTitle(), QStringLiteral("Score of Type I Semi-global Alignment"));
    QCOMPARE(wb.activeShapeCount(), 1);

    // System search should match an exported <base>.pdf sitting in the session folder
    {
        QFile exportedPdf(sessionDir.filePath(QStringLiteral("Ch 7 (Pairwise Alignment).pdf")));
        QVERIFY(exportedPdf.open(QIODevice::WriteOnly));
        exportedPdf.write("%PDF-1.4\n%%EOF\n");
    }
    QVERIFY(wb.searchSystemForPdf(9));
    QVERIFY(wb.systemSearchMessage().contains(QStringLiteral("Ch 7 (Pairwise Alignment).pdf")));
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

    // Multi-ftchat*.xml pause/resume deduplication:
    // ftchat8.xml replays all prior ftchat3.xml messages via setHistory6 at time=0, plus a message
    // sent during the pause and new live sendMessage6 entries after resume.
    const QDir pauseChatDir(QDir(tmpDir.path()).filePath(QStringLiteral("pause_chat")));
    QVERIFY(pauseChatDir.mkpath(QStringLiteral(".")));
    {
        QFile ft3(pauseChatDir.filePath(QStringLiteral("ftchat3.xml")));
        QVERIFY(ft3.open(QIODevice::WriteOnly | QIODevice::Text));
        ft3.write(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Message time=\"0\"><Date>Mon Dec 16 10:00:00 2024</Date></Message>\n"
            "  <Message time=\"0\"><String>setHistory6</String><Object>"
            "<fromName>استاد</fromName><text>سلام به همه</text></Object></Message>\n"
            "  <Message time=\"10000\"><String>sendMessage6</String><Object>"
            "<fromName>سارا</fromName><text>+</text></Object></Message>\n"
            "  <Message time=\"20000\"><String>sendMessage6</String><Object>"
            "<fromName>سارا</fromName><text>+</text></Object></Message>\n"
            "</root>\n");
    }
    {
        QFile ft8(pauseChatDir.filePath(QStringLiteral("ftchat8.xml")));
        QVERIFY(ft8.open(QIODevice::WriteOnly | QIODevice::Text));
        ft8.write(
            "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<root>\n"
            "  <Message time=\"0\"><Date>Mon Dec 16 10:05:00 2024</Date></Message>\n"
            "  <Message time=\"0\"><String>setHistory6</String>"
            "<Object><fromName>استاد</fromName><text>سلام به همه</text></Object>"
            "<Object><fromName>سارا</fromName><text>+</text></Object>"
            "<Object><fromName>سارا</fromName><text>+</text></Object>"
            "<Object><fromName>علی</fromName><text>پیام حین توقف</text></Object>"
            "</Message>\n"
            "  <Message time=\"15000\"><String>sendMessage6</String><Object>"
            "<fromName>سارا</fromName><text>+</text></Object></Message>\n"
            "</root>\n");
    }
    const QVector<LibreConnect::ChatEntry> mergedChats =
        TimelineEngine::parseChatFromDirectory(pauseChatDir.path(), globalT0);
    // Expected 5 unique entries: 3 from ftchat3 + 1 during-pause history + 1 post-resume live
    QCOMPARE(mergedChats.size(), 5);
    QCOMPARE(mergedChats.at(0).text, QStringLiteral("سلام به همه"));
    QVERIFY(qAbs(mergedChats.at(0).recordingTimeSec - 0.0) < 0.01);
    QCOMPARE(mergedChats.at(1).text, QStringLiteral("+"));
    QVERIFY(qAbs(mergedChats.at(1).recordingTimeSec - 10.0) < 0.01);
    QCOMPARE(mergedChats.at(2).text, QStringLiteral("+"));
    QVERIFY(qAbs(mergedChats.at(2).recordingTimeSec - 20.0) < 0.01);
    QCOMPARE(mergedChats.at(3).sender, QStringLiteral("علی"));
    QCOMPARE(mergedChats.at(3).text, QStringLiteral("پیام حین توقف"));
    QVERIFY(qAbs(mergedChats.at(3).recordingTimeSec - 300.0) < 0.01);
    QCOMPARE(mergedChats.at(4).sender, QStringLiteral("سارا"));
    QCOMPARE(mergedChats.at(4).text, QStringLiteral("+"));
    QVERIFY(qAbs(mergedChats.at(4).recordingTimeSec - 315.0) < 0.01);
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


void PlayerTests::testTranscriptModelAndEngineCache()
{
    using namespace LibreConnect;

    // 1) JSON parsing with paragraph break tokens and segment offset shifting
    bool pendingPara = false;
    const QByteArray sampleJson = QByteArrayLiteral(
        R"([{"text":"سلام","start":0.10,"end":0.40},{"text":"\n\n","start":0.40,"end":0.40},{"text":"تقویت‌کننده","start":1.00,"end":1.60}])");
    const QVector<TranscriptWord> parsed = TranscriptEngine::parseTinyAsrWordsJson(sampleJson, 10.0, pendingPara);
    QCOMPARE(parsed.size(), 2);
    QCOMPARE(parsed.at(0).text, QStringLiteral("سلام"));
    QCOMPARE(parsed.at(0).startSec, 10.10);
    QCOMPARE(parsed.at(0).paragraphBreak, false);
    QCOMPARE(parsed.at(1).text, QStringLiteral("تقویت‌کننده"));
    QCOMPARE(parsed.at(1).startSec, 11.00);
    QCOMPARE(parsed.at(1).paragraphBreak, true);

    // 2) Context hint builder
    QVector<ChatEntry> chats = {
        {1.0, QStringLiteral("Ali"), QStringLiteral("استاد جدول PAM و Common Emitter چطوره؟"), QString()}
    };
    const QString hint = TranscriptEngine::buildContextHint(QStringLiteral("الکترونیک_۱"), chats);
    QVERIFY(hint.contains(QStringLiteral("PAM")));
    QVERIFY(hint.contains(QStringLiteral("Common")));

    // 3) TranscriptModel search, binary-search position sync, subtitle overlay & export
    TranscriptModel model;
    model.setWords(parsed);
    QCOMPARE(model.wordCount(), 2);
    QCOMPARE(model.totalCount(), 2);
    QCOMPARE(model.count(), 2);

    model.updatePosition(11.20);
    QCOMPARE(model.activeIndex(), 1);
    QCOMPARE(model.activeSubtitleText(), QStringLiteral("تقویت‌کننده"));

    model.setSearchQuery(QStringLiteral("تقویت"));
    QCOMPARE(model.count(), 1);
    QCOMPARE(model.activeIndex(), 0);

    // Zero-match search query & clean recovery
    model.setSearchQuery(QStringLiteral("عبارت‌ناموجود"));
    QCOMPARE(model.count(), 0);
    QCOMPARE(model.activeIndex(), -1);
    model.setSearchQuery(QString());
    QCOMPARE(model.count(), 2);
    QCOMPARE(model.activeIndex(), 1);

    // Incremental monotonic append should NOT trigger full modelReset
    QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
    QSignalSpy insertSpy(&model, &QAbstractItemModel::rowsInserted);
    QVector<TranscriptWord> extraMonotonic = {
        {QStringLiteral("خروجی"), 25.00, 25.60, true}
    };
    model.appendWords(extraMonotonic);
    QCOMPARE(resetSpy.count(), 0);
    QCOMPARE(insertSpy.count(), 1);
    QCOMPARE(model.count(), 3);

    // Out-of-order multi-track words are stably sorted for binary search safety
    QVector<TranscriptWord> outOfOrder = {
        {QStringLiteral("دوم"), 8.0, 8.5, true},
        {QStringLiteral("اول"), 2.0, 2.5, false}
    };
    TranscriptModel sortedModel;
    sortedModel.setWords(outOfOrder);
    QCOMPARE(sortedModel.segments().size(), 2);
    QCOMPARE(sortedModel.segments().at(0).text, QStringLiteral("اول"));
    QCOMPARE(sortedModel.segments().at(1).text, QStringLiteral("دوم"));
    sortedModel.updatePosition(2.2);
    QCOMPARE(sortedModel.activeIndex(), 0);
    sortedModel.updatePosition(8.2);
    QCOMPARE(sortedModel.activeIndex(), 1);

    // Cancel safety on idle engine
    TranscriptEngine idleEngine;
    idleEngine.cancel();
    QVERIFY(!idleEngine.transcribing());

    // 4) Cache round-trip + SRT/TXT export
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cacheFile = tmpDir.filePath(QStringLiteral("session.transcript.json"));
    QVERIFY(TranscriptEngine::saveCacheFile(cacheFile, QStringLiteral("en-fa"), parsed));

    QString loadedModel;
    QVector<TranscriptWord> loadedWords;
    QVERIFY(TranscriptEngine::loadCacheFile(cacheFile, &loadedModel, &loadedWords));
    QCOMPARE(loadedModel, QStringLiteral("en-fa"));
    QCOMPARE(loadedWords.size(), 2);
    QCOMPARE(loadedWords.at(1).paragraphBreak, true);

    const QString srtOut = tmpDir.filePath(QStringLiteral("out.srt"));
    const QString txtOut = tmpDir.filePath(QStringLiteral("out.txt"));
    const QString mdOut = tmpDir.filePath(QStringLiteral("study.md"));
    QVERIFY(model.exportSrt(srtOut, 20.0));
    QVERIFY(model.exportPlainText(txtOut));
    QVERIFY(model.exportMarkdown(mdOut, nullptr, true, false, QStringLiteral("fa")));
    QVERIFY(QFileInfo(srtOut).size() > 0);
    QVERIFY(QFileInfo(txtOut).size() > 0);
    QVERIFY(QFileInfo(mdOut).size() > 0);

    // 5) AI Study Prompts (all 5 presets in fa & en) + Markdown with chat & timestamps
    StudyExportInput studyIn;
    studyIn.classTitle = QStringLiteral("الکترونیک ۱ - جلسه ۱۰");
    studyIn.totalDurationSec = 3665.0;
    studyIn.segments = model.segments();
    studyIn.chatMessages = {
        {15.0, QStringLiteral("Sara"), QStringLiteral("ددلاین تمرین کی هست؟"), QString()},
        {5.0, QStringLiteral("Ali"), QStringLiteral("فرمول گین چیه؟"), QString()}
    };
    studyIn.includeTimestamps = true;
    studyIn.includeChat = true;
    studyIn.language = QStringLiteral("fa");

    const QString mdFull = formatStudyMarkdown(studyIn);
    QVERIFY(mdFull.contains(QStringLiteral("# الکترونیک ۱ - جلسه ۱۰")));
    QVERIFY(mdFull.contains(QStringLiteral("1:01:05")));
    QVERIFY(mdFull.contains(QStringLiteral("[00:10]")));
    QVERIFY(mdFull.contains(QStringLiteral("## چت کلاس")));
    // Verify chronological chat sorting (Ali at 00:05 before Sara at 00:15)
    QVERIFY(mdFull.indexOf(QStringLiteral("Ali")) < mdFull.indexOf(QStringLiteral("Sara")));

    // Verify all 5 presets in Persian and English
    for (const QString &preset : {QStringLiteral("notes"), QStringLiteral("summary"),
                                  QStringLiteral("exam"), QStringLiteral("formulas"),
                                  QStringLiteral("anki")}) {
        studyIn.language = QStringLiteral("fa");
        const QString pFa = buildAiStudyPrompt(preset, studyIn);
        QVERIFY(pFa.contains(QStringLiteral("## متن گفتار کلاس")));
        QVERIFY(pFa.contains(QStringLiteral("## چت کلاس")));

        studyIn.language = QStringLiteral("en");
        const QString pEn = buildAiStudyPrompt(preset, studyIn);
        QVERIFY(pEn.contains(QStringLiteral("## Transcript")));
        QVERIFY(pEn.contains(QStringLiteral("## Class Chat")));
    }

    // Verify toggles: disabling timestamps & chat cleanly omits both
    studyIn.includeTimestamps = false;
    studyIn.includeChat = false;
    studyIn.language = QStringLiteral("fa");
    const QString mdClean = formatStudyMarkdown(studyIn);
    QVERIFY(!mdClean.contains(QStringLiteral("[00:10]")));
    QVERIFY(!mdClean.contains(QStringLiteral("## چت کلاس")));
}



void PlayerTests::testSlideAlignedStudyPack()
{
    using namespace LibreConnect;

    StudyExportInput in;
    in.classTitle = QStringLiteral("Communication Systems - Lecture 8");
    in.totalDurationSec = 300.0;
    in.includeTimestamps = true;
    in.includeChat = true;
    in.groupBySlides = true;
    in.companionPdfFileName = QStringLiteral("CommSys_slides.pdf");

    // Slides:
    // 1) Starts at 30s (so 0..29s goes to Introduction)
    // 2) Generic auto title "Slide 2" (should not duplicate "Slide 2 — Slide 2")
    // 3) Bookmark at 90s with custom title
    // 4) Empty slide at 105..120s (no speech or chat)
    // 5-6) Two re-paginated stitched pages sharing identical [120, 240] range -> proportional split [120,180] and [180,240]
    DeckSlide s1;
    s1.startSec = 30.0;
    s1.endSec = 60.0;
    s1.title = QStringLiteral("FM Threshold Effect");
    s1.sourceKind = DeckSourceKind::NativeSlide;
    s1.hasCustomTitle = true;

    DeckSlide s2;
    s2.startSec = 60.0;
    s2.endSec = 90.0;
    s2.title = QStringLiteral("Slide 2");
    s2.sourceKind = DeckSourceKind::ScreenshareAuto;
    s2.hasCustomTitle = false;

    DeckSlide s3;
    s3.startSec = 90.0;
    s3.endSec = 105.0;
    s3.title = QStringLiteral("Key SNR Derivation");
    s3.sourceKind = DeckSourceKind::Bookmark;
    s3.hasCustomTitle = true;

    DeckSlide s4;
    s4.startSec = 105.0;
    s4.endSec = 120.0;
    s4.title = QStringLiteral("Diagram Overview");
    s4.sourceKind = DeckSourceKind::NativeSlide;
    s4.hasCustomTitle = true;

    DeckSlide s5;
    s5.startSec = 120.0;
    s5.endSec = 240.0;
    s5.title = QStringLiteral("Worked Example Part 1");
    s5.sourceKind = DeckSourceKind::ScreenshareAuto;
    s5.hasCustomTitle = true;

    DeckSlide s6;
    s6.startSec = 120.0;
    s6.endSec = 240.0;
    s6.title = QStringLiteral("Worked Example Part 2");
    s6.sourceKind = DeckSourceKind::ScreenshareAuto;
    s6.hasCustomTitle = true;

    in.slides = {s1, s2, s3, s4, s5, s6};

    in.segments = {
        {5.0, 12.0, QStringLiteral("Welcome everyone, let us begin."), true},
        {35.0, 48.0, QStringLiteral("Above threshold, FM improves SNR."), true},
        {65.0, 75.0, QStringLiteral("Here is the discriminator block."), true},
        {92.0, 100.0, QStringLiteral("Remember this exact threshold equation."), true},
        {135.0, 150.0, QStringLiteral("First half of the worked example."), true},
        {200.0, 220.0, QStringLiteral("Second half of the worked example."), true},
        {260.0, 275.0, QStringLiteral("Final wrap-up remarks."), false}
    };

    in.chatMessages = {
        {10.0, QStringLiteral("Ali"), QStringLiteral("Audio is clear!"), QString()},
        {95.0, QStringLiteral("Sara"), QStringLiteral("Is this on the midterm?"), QString()},
        {210.0, QStringLiteral("Reza"), QStringLiteral("Thanks for the example."), QString()}
    };

    // 1) Pure bucketing verification: zero dropped segments and zero dropped chat messages.
    const AlignedStudySections aligned = alignStudyContentToSlides(in);
    QCOMPARE(aligned.slides.size(), 6);
    QCOMPARE(aligned.introSegments.size(), 1);
    QCOMPARE(aligned.introChat.size(), 1);
    QCOMPARE(aligned.slides.at(0).segments.size(), 1); // Slide 1 (35..48s)
    QCOMPARE(aligned.slides.at(1).segments.size(), 1); // Slide 2 (65..75s)
    QCOMPARE(aligned.slides.at(2).segments.size(), 1); // Slide 3 bookmark (92..100s)
    QCOMPARE(aligned.slides.at(2).chatMessages.size(), 1);
    QCOMPARE(aligned.slides.at(3).segments.size(), 0); // Slide 4 empty
    QCOMPARE(aligned.slides.at(3).chatMessages.size(), 0);
    QCOMPARE(aligned.slides.at(4).segments.size(), 1); // Split stitched page 1 (135..150s in [120,180])
    QCOMPARE(aligned.slides.at(5).segments.size(), 2); // Split stitched page 2 (200..220s + 260..275s)
    QCOMPARE(aligned.slides.at(5).chatMessages.size(), 1);

    int totalSegments = aligned.introSegments.size();
    int totalChat = aligned.introChat.size();
    for (const AlignedStudySlide &sl : aligned.slides) {
        totalSegments += sl.segments.size();
        totalChat += sl.chatMessages.size();
    }
    QCOMPARE(totalSegments, in.segments.size());
    QCOMPARE(totalChat, in.chatMessages.size());

    // 2) English Markdown formatting & generic title deduplication
    in.language = QStringLiteral("en");
    const QString mdEn = formatStudyMarkdown(in);
    QVERIFY(mdEn.contains(QStringLiteral("## Slide Index")));
    QVERIFY(mdEn.contains(QStringLiteral("`CommSys_slides.pdf`")));
    QVERIFY(mdEn.contains(QStringLiteral("## Introduction (Before Slide 1)")));
    QVERIFY(mdEn.contains(QStringLiteral("## Slide 1 — FM Threshold Effect (00:30 – 01:00)")));
    QVERIFY(mdEn.contains(QStringLiteral("## Slide 2 (01:00 – 01:30)")));
    QVERIFY(!mdEn.contains(QStringLiteral("Slide 2 — Slide 2")));
    QVERIFY(mdEn.contains(QStringLiteral("## Slide 3 — Key SNR Derivation [Bookmark]")));
    QVERIFY(mdEn.contains(QStringLiteral("### Class Chat on This Slide")));
    QVERIFY(mdEn.contains(QStringLiteral("No speech or chat recorded for this slide.")));

    // 3) Persian Markdown formatting + all 5 AI presets in FA and EN
    for (const QString &preset : {QStringLiteral("notes"), QStringLiteral("summary"),
                                  QStringLiteral("exam"), QStringLiteral("formulas"),
                                  QStringLiteral("anki")}) {
        in.language = QStringLiteral("fa");
        const QString pFa = buildAiStudyPrompt(preset, in);
        QVERIFY(pFa.contains(QStringLiteral("CommSys_slides.pdf")));
        QVERIFY(pFa.contains(QStringLiteral("## فهرست اسلایدها")));
        QVERIFY(pFa.contains(QStringLiteral("## اسلاید 1 — FM Threshold Effect")));
        QVERIFY(pFa.contains(QStringLiteral("[نشانک]")));

        in.language = QStringLiteral("en");
        const QString pEn = buildAiStudyPrompt(preset, in);
        QVERIFY(pEn.contains(QStringLiteral("CommSys_slides.pdf")));
        QVERIFY(pEn.contains(QStringLiteral("## Slide Index")));
    }

    // 4) Disabling groupBySlides falls back cleanly to flat transcript + chat layout
    in.groupBySlides = false;
    in.language = QStringLiteral("en");
    const QString mdFlat = formatStudyMarkdown(in);
    QVERIFY(!mdFlat.contains(QStringLiteral("## Slide Index")));
    QVERIFY(mdFlat.contains(QStringLiteral("## Transcript")));
    QVERIFY(mdFlat.contains(QStringLiteral("## Class Chat")));

    // 5) Companion study pack path derivation
    DeckPdfExporter exporter;
    QCOMPARE(QFileInfo(exporter.studyPackPathForPdf(QStringLiteral("/tmp/Lecture01_slides.pdf"))).fileName(),
             QStringLiteral("Lecture01_study.md"));
    QCOMPARE(QFileInfo(exporter.studyPackPathForPdf(QStringLiteral("/tmp/Lecture01.pdf"))).fileName(),
             QStringLiteral("Lecture01_study.md"));

    // 6) Strip .zip from class title and avoid redundant untitled bookmark label ("نشانک" / "Bookmark")
    StudyExportInput polishIn;
    polishIn.classTitle = QStringLiteral("CommSys_Session01.zip");
    polishIn.totalDurationSec = 120.0;
    polishIn.includeTimestamps = true;
    polishIn.groupBySlides = true;
    polishIn.language = QStringLiteral("fa");
    polishIn.segments.append({5.0, 15.0, QStringLiteral("مقدمه"), true});
    polishIn.segments.append({45.0, 60.0, QStringLiteral("محتوای نشانک"), true});
    DeckSlide untitledBm;
    untitledBm.sourceKind = DeckSourceKind::Bookmark;
    untitledBm.startSec = 40.0;
    untitledBm.endSec = 120.0;
    untitledBm.title = QStringLiteral("نشانک");
    untitledBm.hasCustomTitle = true;
    polishIn.slides.append(untitledBm);

    const QString mdPolishFa = formatStudyMarkdown(polishIn);
    QVERIFY(mdPolishFa.startsWith(QStringLiteral("# CommSys_Session01\n")));
    QVERIFY(!mdPolishFa.contains(QStringLiteral("# CommSys_Session01.zip")));
    QVERIFY(mdPolishFa.contains(QStringLiteral("## مقدمه (پیش از اسلاید 1)")));
    QVERIFY(mdPolishFa.contains(QStringLiteral("## اسلاید 1 [نشانک] (00:40 تا 02:00)")));
    QVERIFY(!mdPolishFa.contains(QStringLiteral("اسلاید 1 — نشانک")));

    // 6b) Deduplicate auto-detected screenshare titles ("Detected Slide N" / "اسلاید شناسایی‌شدهٔ N")
    // and close inter-slide timestamp gaps so headings always match assigned speech.
    StudyExportInput detectedIn;
    detectedIn.classTitle = QStringLiteral("CommSys.zip");
    detectedIn.totalDurationSec = 600.0;
    detectedIn.includeTimestamps = true;
    detectedIn.groupBySlides = true;
    detectedIn.language = QStringLiteral("fa");
    detectedIn.segments.append({10.0, 20.0, QStringLiteral("بخش اول"), true});
    detectedIn.segments.append({250.0, 270.0, QStringLiteral("ادامه توضیح روی اسلاید اول"), true});
    detectedIn.segments.append({410.0, 430.0, QStringLiteral("اسلاید بعدی"), true});

    DeckSlide det1;
    det1.sourceKind = DeckSourceKind::ScreenshareAuto;
    det1.startSec = 0.0;
    det1.endSec = 120.0; // Gap before det2 at 400s
    det1.title = QStringLiteral("اسلاید شناسایی‌شدهٔ 21");
    det1.hasCustomTitle = false;

    DeckSlide det2;
    det2.sourceKind = DeckSourceKind::ScreenshareAuto;
    det2.startSec = 400.0;
    det2.endSec = 500.0; // Gap before totalDurationSec at 600s
    det2.title = QStringLiteral("Detected Slide 36");
    det2.hasCustomTitle = false;
    detectedIn.slides = {det1, det2};

    const QString mdDetFa = formatStudyMarkdown(detectedIn);
    QVERIFY(mdDetFa.contains(QStringLiteral("## اسلاید 1 (00:00 تا 06:40)")));
    QVERIFY(mdDetFa.contains(QStringLiteral("## اسلاید 2 (06:40 تا 10:00)")));
    QVERIFY(!mdDetFa.contains(QStringLiteral("اسلاید شناسایی‌شدهٔ 21")));
    QVERIFY(!mdDetFa.contains(QStringLiteral("Detected Slide 36")));

    // 7) Automatic extension enforcement (.md, .srt, .txt) and default filename suggestions
    QTemporaryDir exportDir;
    QVERIFY(exportDir.isValid());
    TranscriptModel exportModel;
    exportModel.setWords({
        {QStringLiteral("Hello"), 1.0, 1.5, true},
        {QStringLiteral("world"), 1.6, 2.2, false},
    });

    const QString bareMd = exportDir.filePath(QStringLiteral("session.1"));
    QVERIFY(exportModel.exportMarkdown(bareMd, nullptr, true, false, QStringLiteral("en")));
    QVERIFY(!QFileInfo::exists(bareMd));
    QVERIFY(QFileInfo::exists(bareMd + QStringLiteral(".md")));

    const QString upperMd = exportDir.filePath(QStringLiteral("notes.MD"));
    QVERIFY(exportModel.exportMarkdown(upperMd, nullptr, true, false, QStringLiteral("en")));
    QVERIFY(QFileInfo::exists(upperMd));
    QVERIFY(!QFileInfo::exists(upperMd + QStringLiteral(".md")));

    const QString bareSrt = exportDir.filePath(QStringLiteral("subs_no_ext"));
    QVERIFY(exportModel.exportSrt(bareSrt, 10.0));
    QVERIFY(QFileInfo::exists(bareSrt + QStringLiteral(".srt")));

    const QString bareTxt = exportDir.filePath(QStringLiteral("plain_no_ext"));
    QVERIFY(exportModel.exportPlainText(bareTxt));
    QVERIFY(QFileInfo::exists(bareTxt + QStringLiteral(".txt")));

    const QUrl suggestedFolder = exportModel.suggestExportFolderUrl(nullptr);
    QVERIFY(suggestedFolder.isLocalFile());
    QVERIFY(!suggestedFolder.toLocalFile().isEmpty());

    const QUrl suggestedMd = exportModel.suggestExportFileUrl(nullptr, QStringLiteral(".md"), QStringLiteral("_study"));
    QVERIFY(suggestedMd.isLocalFile());
    QCOMPARE(QFileInfo(suggestedMd.toLocalFile()).fileName(), QStringLiteral("libreconnect_transcript_study.md"));
}

void PlayerTests::testTranscriptFfmpegPtsAlignmentAndCacheVersion()
{
    using namespace LibreConnect;

    // 1) Verify FFmpeg decode arguments include PTS-preserving async resampling.
    const QStringList args = TranscriptEngine::buildFfmpegDecodeArgs(QStringLiteral("/tmp/cameraVoip_0_1.flv"));
    const qsizetype afIdx = args.indexOf(QStringLiteral("-af"));
    QVERIFY(afIdx >= 0 && afIdx + 1 < args.size());
    QCOMPARE(args.at(afIdx + 1), QStringLiteral("aresample=16000:async=1:first_pts=0"));
    QVERIFY(args.contains(QStringLiteral("-vn")));
    QVERIFY(args.contains(QStringLiteral("f32le")));
    QVERIFY(args.contains(QStringLiteral("pipe:1")));

    // 2) Verify legacy v1 transcript caches (generated without PTS alignment) are rejected.
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString legacyCachePath = tmpDir.filePath(QStringLiteral("legacy_v1.transcript.json"));
    {
        QFile f(legacyCachePath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        const QByteArray v1Json = QByteArrayLiteral(
            R"({"version":1,"model":"en-fa","words":[{"t":"سلام","s":1.0,"e":1.5}]})");
        QCOMPARE(f.write(v1Json), v1Json.size());
    }
    QString loadedModel;
    QVector<TranscriptWord> loadedWords;
    QVERIFY(!TranscriptEngine::loadCacheFile(legacyCachePath, &loadedModel, &loadedWords));
    QVERIFY(loadedWords.isEmpty());

    // 3) End-to-end FFmpeg decode check on synthetic Adobe Connect FLV streams:
    //    (a) mid-stream 5s PTS gap (VoIP DTX / mic mute-unmute)
    //    (b) audio starting 3s after container start_time (webcam on before mic unmute)
    const QString ffmpegExe = FfmpegLocator::findFfmpegExecutable();
    if (ffmpegExe.isEmpty()) {
        QSKIP("FFmpeg executable not found; skipping live PTS-gap decode verification.");
    }

    auto computeWindowRms = [](const QByteArray &pcmBytes, double startSec, double endSec) -> double {
        constexpr int kRate = 16000;
        const qsizetype totalSamples = pcmBytes.size() / static_cast<qsizetype>(sizeof(float));
        const qsizetype s0 = std::clamp(static_cast<qsizetype>(std::llround(startSec * kRate)),
                                        qsizetype{0}, totalSamples);
        const qsizetype s1 = std::clamp(static_cast<qsizetype>(std::llround(endSec * kRate)),
                                        s0, totalSamples);
        if (s1 <= s0) {
            return 0.0;
        }
        double sumSq = 0.0;
        const char *raw = pcmBytes.constData();
        for (qsizetype i = s0; i < s1; ++i) {
            float sample = 0.0f;
            std::memcpy(&sample, raw + i * static_cast<qsizetype>(sizeof(float)), sizeof(float));
            sumSq += static_cast<double>(sample) * static_cast<double>(sample);
        }
        return std::sqrt(sumSq / static_cast<double>(s1 - s0));
    };

    auto decodeWithEngineArgs = [&ffmpegExe](const QString &flvPath) -> QByteArray {
        QProcess proc;
        proc.start(ffmpegExe, TranscriptEngine::buildFfmpegDecodeArgs(flvPath), QIODevice::ReadOnly);
        if (!proc.waitForStarted(5000) || !proc.waitForFinished(15000)) {
            return {};
        }
        if (proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            return {};
        }
        return proc.readAllStandardOutput();
    };

    // (a) Generate 4s AAC-in-FLV tone, then shift FLV audio tags at >= 2000 ms by +5000 ms.
    const QString rawFlv = tmpDir.filePath(QStringLiteral("raw.flv"));
    {
        QProcess gen;
        gen.start(ffmpegExe, {
            QStringLiteral("-y"), QStringLiteral("-v"), QStringLiteral("error"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100:duration=4"),
            QStringLiteral("-c:a"), QStringLiteral("aac"),
            QStringLiteral("-ar"), QStringLiteral("44100"),
            QStringLiteral("-ac"), QStringLiteral("1"),
            rawFlv
        });
        QVERIFY(gen.waitForStarted(5000));
        QVERIFY(gen.waitForFinished(15000));
        if (gen.exitStatus() != QProcess::NormalExit || gen.exitCode() != 0) {
            QSKIP("FFmpeg lavfi/aac FLV synthesis unavailable in this environment.");
        }
    }

    QByteArray flvBytes;
    {
        QFile f(rawFlv);
        QVERIFY(f.open(QIODevice::ReadOnly));
        flvBytes = f.readAll();
    }
    int shiftedTags = 0;
    qsizetype pos = 9 + 4; // FLV header (9 bytes) + PreviousTagSize0 (4 bytes)
    while (pos + 11 <= flvBytes.size()) {
        const auto u8 = [&](qsizetype idx) -> quint32 {
            return static_cast<quint8>(flvBytes.at(idx));
        };
        const quint32 tagType = u8(pos);
        const quint32 dataSize = (u8(pos + 1) << 16) | (u8(pos + 2) << 8) | u8(pos + 3);
        quint32 ts = (u8(pos + 7) << 24) | (u8(pos + 4) << 16) | (u8(pos + 5) << 8) | u8(pos + 6);
        if (tagType == 8u && ts >= 2000u) {
            ts += 5000u;
            flvBytes[pos + 4] = static_cast<char>((ts >> 16) & 0xFFu);
            flvBytes[pos + 5] = static_cast<char>((ts >> 8) & 0xFFu);
            flvBytes[pos + 6] = static_cast<char>(ts & 0xFFu);
            flvBytes[pos + 7] = static_cast<char>((ts >> 24) & 0xFFu);
            ++shiftedTags;
        }
        pos += 11 + static_cast<qsizetype>(dataSize) + 4;
    }
    QVERIFY(shiftedTags > 10);

    const QString gapFlv = tmpDir.filePath(QStringLiteral("gap.flv"));
    {
        QFile f(gapFlv);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(flvBytes), flvBytes.size());
    }

    const QByteArray gapPcm = decodeWithEngineArgs(gapFlv);
    const double gapDurationSec = static_cast<double>(gapPcm.size() / static_cast<qsizetype>(sizeof(float))) / 16000.0;
    QVERIFY2(gapDurationSec >= 8.7 && gapDurationSec <= 9.5,
             qPrintable(QStringLiteral("Expected ~9.0s padded PCM, got %1s").arg(gapDurationSec, 0, 'f', 3)));
    QVERIFY(computeWindowRms(gapPcm, 0.3, 1.7) > 0.03);
    QVERIFY(computeWindowRms(gapPcm, 3.0, 6.5) < 0.005);
    QVERIFY(computeWindowRms(gapPcm, 7.3, 8.7) > 0.03);

    // (b) Generate FLV with video at 0..7s and audio starting at 3..7s.
    const QString lateAudioFlv = tmpDir.filePath(QStringLiteral("late_audio.flv"));
    {
        QProcess gen;
        gen.start(ffmpegExe, {
            QStringLiteral("-y"), QStringLiteral("-v"), QStringLiteral("error"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("color=c=black:s=160x120:r=5:d=7"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100:duration=4"),
            QStringLiteral("-filter_complex"), QStringLiteral("[1:a]asetpts=PTS+3/TB[a]"),
            QStringLiteral("-map"), QStringLiteral("0:v"),
            QStringLiteral("-map"), QStringLiteral("[a]"),
            QStringLiteral("-c:v"), QStringLiteral("flv"),
            QStringLiteral("-c:a"), QStringLiteral("aac"),
            QStringLiteral("-ar"), QStringLiteral("44100"),
            QStringLiteral("-ac"), QStringLiteral("1"),
            lateAudioFlv
        });
        QVERIFY(gen.waitForStarted(5000));
        QVERIFY(gen.waitForFinished(15000));
        QCOMPARE(gen.exitStatus(), QProcess::NormalExit);
        QCOMPARE(gen.exitCode(), 0);
    }

    const QByteArray latePcm = decodeWithEngineArgs(lateAudioFlv);
    const double lateDurationSec = static_cast<double>(latePcm.size() / static_cast<qsizetype>(sizeof(float))) / 16000.0;
    QVERIFY2(lateDurationSec >= 6.7 && lateDurationSec <= 7.5,
             qPrintable(QStringLiteral("Expected ~7.0s padded PCM, got %1s").arg(lateDurationSec, 0, 'f', 3)));
    QVERIFY(computeWindowRms(latePcm, 0.2, 2.5) < 0.005);
    QVERIFY(computeWindowRms(latePcm, 3.5, 6.5) > 0.03);
}

void PlayerTests::testOfflineWebcamSegmentsAndFollowerSync()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    auto makeSyntheticFlv = [](bool withAudio, bool withVideo, quint32 startMs, quint32 endMs) -> QByteArray {
        QByteArray flv;
        flv.append("FLV", 3);
        flv.append(char(1));
        const char flags = static_cast<char>((withVideo ? 0x01 : 0x00) | (withAudio ? 0x04 : 0x00));
        flv.append(flags);
        flv.append(QByteArray::fromHex("00000009")); // data offset = 9
        flv.append(QByteArray::fromHex("00000000")); // PreviousTagSize0

        auto appendTag = [&flv](quint8 tagType, quint32 tsMs, const QByteArray &payload) {
            const quint32 sz = static_cast<quint32>(payload.size());
            flv.append(static_cast<char>(tagType));
            flv.append(static_cast<char>((sz >> 16) & 0xFFu));
            flv.append(static_cast<char>((sz >> 8) & 0xFFu));
            flv.append(static_cast<char>(sz & 0xFFu));
            flv.append(static_cast<char>((tsMs >> 16) & 0xFFu));
            flv.append(static_cast<char>((tsMs >> 8) & 0xFFu));
            flv.append(static_cast<char>(tsMs & 0xFFu));
            flv.append(static_cast<char>((tsMs >> 24) & 0xFFu));
            flv.append(QByteArray(3, '\0')); // StreamID
            flv.append(payload);
            const quint32 prevSize = 11u + sz;
            flv.append(static_cast<char>((prevSize >> 24) & 0xFFu));
            flv.append(static_cast<char>((prevSize >> 16) & 0xFFu));
            flv.append(static_cast<char>((prevSize >> 8) & 0xFFu));
            flv.append(static_cast<char>(prevSize & 0xFFu));
        };

        const QByteArray audioPayload = QByteArray::fromHex("AF010000");
        const QByteArray videoPayload = QByteArray::fromHex("1701000000");
        for (quint32 ts : {startMs, (startMs + endMs) / 2u, endMs}) {
            if (withAudio) {
                appendTag(0x08u, ts, audioPayload);
            }
            if (withVideo) {
                appendTag(0x09u, ts, videoPayload);
            }
        }
        return flv;
    };

    const QByteArray camAvFlv = makeSyntheticFlv(true, true, 0u, 5000u);      // 5s audio+video webcam
    const QByteArray camAudioOnlyFlv = makeSyntheticFlv(true, false, 0u, 4000u); // 4s audio-only
    const QByteArray camVideoOnlyFlv = makeSyntheticFlv(false, true, 0u, 6000u); // 6s video-only webcam
    const QByteArray screenFlv = makeSyntheticFlv(false, true, 0u, 3000u);    // 3s screenshare

    const QByteArray msXml = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root>\n"
        "  <Message time=\"0\"><Date>Tue Dec 22 10:42:30 2026</Date></Message>\n"
        "  <Message time=\"2000\" type=\"data\">\n"
        "    <Method><![CDATA[playEvent]]></Method>\n"
        "    <String><![CDATA[streamAdded]]></String>\n"
        "    <Array><Object>\n"
        "      <startTime><![CDATA[2000]]></startTime>\n"
        "      <streamName><![CDATA[cameraVoip_0_1.flv]]></streamName>\n"
        "    </Object></Array>\n"
        "  </Message>\n"
        "  <Message time=\"4000\" type=\"data\">\n"
        "    <Method><![CDATA[playEvent]]></Method>\n"
        "    <String><![CDATA[streamAdded]]></String>\n"
        "    <Array><Object>\n"
        "      <startTime><![CDATA[4000]]></startTime>\n"
        "      <streamName><![CDATA[screenshare_1_4.flv]]></streamName>\n"
        "    </Object></Array>\n"
        "  </Message>\n"
        "  <Message time=\"10000\" type=\"data\">\n"
        "    <Method><![CDATA[playEvent]]></Method>\n"
        "    <String><![CDATA[streamAdded]]></String>\n"
        "    <Array><Object>\n"
        "      <startTime><![CDATA[10000]]></startTime>\n"
        "      <streamName><![CDATA[cameraVoip_0_2.flv]]></streamName>\n"
        "    </Object></Array>\n"
        "  </Message>\n"
        "  <Message time=\"20000\" type=\"data\">\n"
        "    <Method><![CDATA[playEvent]]></Method>\n"
        "    <String><![CDATA[streamAdded]]></String>\n"
        "    <Array><Object>\n"
        "      <startTime><![CDATA[20000]]></startTime>\n"
        "      <streamName><![CDATA[cameraVoip_0_3.flv]]></streamName>\n"
        "    </Object></Array>\n"
        "  </Message>\n"
        "</root>\n");

    const QByteArray xmlT0 = QByteArrayLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<root><Message time=\"0\"><Date>Tue Dec 22 10:42:30 2026</Date></Message></root>\n");

    const QByteArray zipBytes = LibreConnectTest::makeStoredZip({
        {QByteArrayLiteral("mainstream.xml"), msXml},
        {QByteArrayLiteral("cameraVoip_0_1.flv"), camAvFlv},
        {QByteArrayLiteral("cameraVoip_0_1.xml"), xmlT0},
        {QByteArrayLiteral("cameraVoip_0_2.flv"), camAudioOnlyFlv},
        {QByteArrayLiteral("cameraVoip_0_2.xml"), xmlT0},
        {QByteArrayLiteral("cameraVoip_0_3.flv"), camVideoOnlyFlv},
        {QByteArrayLiteral("cameraVoip_0_3.xml"), xmlT0},
        {QByteArrayLiteral("screenshare_1_4.flv"), screenFlv},
        {QByteArrayLiteral("screenshare_1_4.xml"), xmlT0},
    });

    const QString zipPath = QDir(tmpDir.path()).filePath(QStringLiteral("webcam_session.zip"));
    {
        QFile f(zipPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(zipBytes), zipBytes.size());
    }

    TimelineEngine tl;
    QSignalSpy readySpy(&tl, &TimelineEngine::timelineReady);
    tl.openZip(zipPath);
    QTRY_COMPARE_WITH_TIMEOUT(readySpy.count(), 1, 10000);
    QVERIFY2(tl.loaded(), qPrintable(tl.errorMessage()));

    // Audio tracks: cameraVoip_0_1 (A+V) and cameraVoip_0_2 (A-only)
    QCOMPARE(tl.audioSegmentCount(), 2);
    // Screenshare tracks: screenshare_1_4 only (strictly isolated from webcam!)
    QCOMPARE(tl.videoSegmentCount(), 1);
    QVERIFY(tl.hasScreenshare());
    // Webcam tracks: cameraVoip_0_1 (A+V) and cameraVoip_0_3 (V-only)
    QVERIFY(tl.hasWebcam());
    QCOMPARE(tl.webcamSegmentCount(), 2);
    QCOMPARE(tl.webcamTimelineMarkers().size(), 2);
    QCOMPARE(tl.webcamSegments().at(0).fileName, QStringLiteral("cameraVoip_0_1.flv"));
    QCOMPARE(tl.webcamSegments().at(1).fileName, QStringLiteral("cameraVoip_0_3.flv"));
    QVERIFY(tl.webcamSegments().at(0).isVideo);
    QVERIFY(tl.webcamSegments().at(1).isVideo);

    // Relative mainstream.xml offsets preserved across webcam, audio, and screenshare
    const double cam1Off = tl.webcamSegments().at(0).recordingOffsetSec;
    const double cam3Off = tl.webcamSegments().at(1).recordingOffsetSec;
    const double screenOff = tl.videoSegments().at(0).recordingOffsetSec;
    QVERIFY(qAbs((screenOff - cam1Off) - 2.0) < 0.01);
    QVERIFY(qAbs((cam3Off - cam1Off) - 18.0) < 0.01);
    // Video-only webcam segment extends totalDuration cleanly
    QVERIFY(tl.totalDuration() >= cam3Off + tl.webcamSegments().at(1).durationSec - 0.05);

    // Verify MpvItem videoOnlyFollower lifecycle & external clock sync
    MpvItem follower;
    follower.loadWebcamFromTimeline(&tl);
    QVERIFY(follower.videoOnlyFollower());
    QVERIFY(!follower.playing());
    QVERIFY(qAbs(follower.duration() - tl.totalDuration()) < 0.01);

    // Sync into gap before cam1 -> inactive
    if (cam1Off > 0.5) {
        follower.syncExternalClock(0.1, true, 1.0, true);
        QVERIFY(!follower.videoActive());
    }
    // Sync into cam1 -> active when mpv handle is available
    follower.syncExternalClock(cam1Off + 1.0, true, 1.25, true);
    if (follower.mpvHandle()) {
        QVERIFY(follower.videoActive());
    }
    QVERIFY(qAbs(follower.speed() - 1.25) < 0.01);

    // Sync into gap between cam1 and cam3 -> inactive
    follower.syncExternalClock(cam1Off + 10.0, true, 1.25, true);
    QVERIFY(!follower.videoActive());

    // Loading directly at a resumed position & 4x speed avoids opening at 0s and dropping an early seek
    follower.loadWebcamFromTimeline(&tl, cam1Off + 2.0, true, 4.0);
    QVERIFY(qAbs(follower.position() - (cam1Off + 2.0)) < 0.01);
    QVERIFY(follower.playing());
    QVERIFY(qAbs(follower.speed() - 4.0) < 0.01);
    if (follower.mpvHandle()) {
        QVERIFY(follower.videoActive());
    }

    // Stop cleanly
    follower.stop();
    QVERIFY(!follower.videoActive());
    QVERIFY(!follower.playing());
}

void PlayerTests::testCrossSessionTranscriptSearchAndNormalization()
{
    // 1) Persian/Arabic normalization, timestamp formatting, and snippet extraction
    QCOMPARE(LibraryTranscriptSearchModel::normalizeForSearch(QStringLiteral("ميدان الكتريكي و مي‌شود")),
             QStringLiteral("میدان الکتریکی و می شود"));
    QCOMPARE(LibraryTranscriptSearchModel::normalizeForSearch(QStringLiteral("  Fourier\tTransform  ")),
             QStringLiteral("fourier transform"));
    QCOMPARE(LibraryTranscriptSearchModel::formatTimestamp(0.0), QStringLiteral("00:00"));
    QCOMPARE(LibraryTranscriptSearchModel::formatTimestamp(75.2), QStringLiteral("01:15"));
    QCOMPARE(LibraryTranscriptSearchModel::formatTimestamp(3665.0), QStringLiteral("1:01:05"));

    const QString longText =
        QStringLiteral("In this lecture we start with linear time invariant systems and then derive the continuous Fourier transform properties for energy signals.");
    const QString snippet = LibraryTranscriptSearchModel::buildSnippet(longText, QStringLiteral("Fourier"), 60);
    QVERIFY(snippet.contains(QStringLiteral("Fourier")));
    QVERIFY(snippet.size() <= 72);

    // 2) Set up a temporary library with two courses and 3 ZIP files
    QTemporaryDir dlDir;
    QTemporaryDir cacheDir;
    QVERIFY(dlDir.isValid());
    QVERIFY(cacheDir.isValid());

    const QString signalsDir = QDir(dlDir.path()).filePath(QStringLiteral("Signals"));
    const QString circuitsDir = QDir(dlDir.path()).filePath(QStringLiteral("Circuits"));
    QVERIFY(QDir().mkpath(signalsDir));
    QVERIFY(QDir().mkpath(circuitsDir));

    auto writeDummyZip = [](const QString &path) {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QByteArray payload = QByteArrayLiteral("PK\x03\x04") + QByteArray(2048, 'Z');
        QCOMPARE(f.write(payload), payload.size());
    };

    const QString sigLec1 = QDir(signalsDir).filePath(QStringLiteral("Lec1.zip"));
    const QString sigLec2 = QDir(signalsDir).filePath(QStringLiteral("Lec2.zip"));
    const QString cirLec1 = QDir(circuitsDir).filePath(QStringLiteral("Cir1.zip"));
    writeDummyZip(sigLec1);
    writeDummyZip(sigLec2);
    writeDummyZip(cirLec1);

    // Write cached v2 transcripts for sigLec1 and cirLec1; leave sigLec2 uncached initially
    QVector<LibreConnect::TranscriptWord> sigWords = {
        {QStringLiteral("امروز"), 10.0, 10.4, true},
        {QStringLiteral("درباره"), 10.5, 10.9, false},
        {QStringLiteral("تبدیل"), 11.0, 11.5, false},
        {QStringLiteral("Fourier"), 11.6, 12.1, false},
        {QStringLiteral("صحبت"), 12.2, 12.6, false},
        {QStringLiteral("می‌کنیم"), 12.7, 13.2, false},
        {QStringLiteral("میدان"), 75.0, 75.4, true},
        {QStringLiteral("الکتریکی"), 75.5, 76.2, false},
        {QStringLiteral("یکنواخت"), 76.3, 77.0, false},
    };
    QVERIFY(TranscriptEngine::saveCacheFile(
        TranscriptEngine::cacheFilePathFor(sigLec1, QStringLiteral("en-fa"), cacheDir.path()),
        QStringLiteral("en-fa"),
        sigWords));

    QVector<LibreConnect::TranscriptWord> cirWords = {
        {QStringLiteral("قانون"), 125.0, 125.5, true},
        {QStringLiteral("کیرشهف"), 125.6, 126.2, false},
        {QStringLiteral("و"), 126.3, 126.5, false},
        {QStringLiteral("میدان"), 126.6, 127.0, false},
        {QStringLiteral("الکتریکی"), 127.1, 127.8, false},
    };
    QVERIFY(TranscriptEngine::saveCacheFile(
        TranscriptEngine::cacheFilePathFor(cirLec1, QStringLiteral("en-fa"), cacheDir.path()),
        QStringLiteral("en-fa"),
        cirWords));

    LibraryModel library;
    library.setDownloadsDir(dlDir.path());
    QCOMPARE(library.totalCount(), 3);

    LibraryTranscriptSearchModel search;
    search.setOverrideCacheDirForTest(cacheDir.path());
    search.setLibraryModel(&library);
    QTRY_VERIFY_WITH_TIMEOUT(!search.searching(), 3000);
    QCOMPARE(search.indexedSessionCount(), 2);

    // 3) Case-insensitive English search across all courses
    search.setSearchQuery(QStringLiteral("fourier"));
    search.searchNow();
    QTRY_VERIFY_WITH_TIMEOUT(!search.searching() && search.count() == 1, 3000);
    QCOMPARE(search.matchedSessionCount(), 1);
    QCOMPARE(search.data(search.index(0), LibraryTranscriptSearchModel::FilePathRole).toString(),
             QDir::cleanPath(sigLec1));
    QCOMPARE(search.data(search.index(0), LibraryTranscriptSearchModel::TimestampTextRole).toString(),
             QStringLiteral("00:10"));
    QVERIFY(search.data(search.index(0), LibraryTranscriptSearchModel::SnippetRole).toString()
                .contains(QStringLiteral("Fourier")));

    // 4) Persian search using Arabic Kaf/Yeh should match both sessions
    search.setSearchQuery(QStringLiteral("ميدان الكتريكي"));
    search.searchNow();
    QTRY_VERIFY_WITH_TIMEOUT(!search.searching() && search.count() == 2, 3000);
    QCOMPARE(search.matchedSessionCount(), 2);

    // 5) Scoping to Circuits course filters out Signals hits
    library.setSelectedCourse(QStringLiteral("Circuits"));
    search.searchNow();
    QTRY_VERIFY_WITH_TIMEOUT(!search.searching() && search.indexedSessionCount() == 1, 3000);
    QCOMPARE(search.count(), 1);
    QCOMPARE(search.data(search.index(0), LibraryTranscriptSearchModel::CourseNameRole).toString(),
             QStringLiteral("Circuits"));
    QCOMPARE(search.data(search.index(0), LibraryTranscriptSearchModel::TimestampTextRole).toString(),
             QStringLiteral("02:05"));

    // 6) Invalidate cache after newly transcribing sigLec2
    library.setSelectedCourse(QStringLiteral("All"));
    QVector<LibreConnect::TranscriptWord> lec2Words = {
        {QStringLiteral("Laplace"), 42.0, 42.6, true},
        {QStringLiteral("transform"), 42.7, 43.3, false},
    };
    QVERIFY(TranscriptEngine::saveCacheFile(
        TranscriptEngine::cacheFilePathFor(sigLec2, QStringLiteral("en-fa"), cacheDir.path()),
        QStringLiteral("en-fa"),
        lec2Words));
    search.setSearchQuery(QStringLiteral("laplace"));
    search.invalidateCache();
    QTRY_VERIFY_WITH_TIMEOUT(!search.searching() && search.count() == 1, 3000);
    QCOMPARE(search.indexedSessionCount(), 3);
    QCOMPARE(search.data(search.index(0), LibraryTranscriptSearchModel::FilePathRole).toString(),
             QDir::cleanPath(sigLec2));
    QCOMPARE(search.data(search.index(0), LibraryTranscriptSearchModel::TimestampTextRole).toString(),
             QStringLiteral("00:42"));

    // 7) Single-session TranscriptModel search uses the same Persian/Arabic & ZWNJ normalization
    TranscriptModel singleModel;
    singleModel.setWords(sigWords);
    singleModel.setSearchQuery(QStringLiteral("ميدان الكتريكي"));
    QCOMPARE(singleModel.count(), 1);
    singleModel.setSearchQuery(QStringLiteral("صحبت مي كنيم"));
    QCOMPARE(singleModel.count(), 1);
}

void PlayerTests::testBatchTranscriptQueueSkipCancelAndFailure()
{
    QTemporaryDir dlDir;
    QTemporaryDir cacheDir;
    QVERIFY(dlDir.isValid());
    QVERIFY(cacheDir.isValid());

    auto writeDummyZip = [](const QString &path) {
        QFile f(path);
        QVERIFY(f.open(QIODevice::WriteOnly));
        const QByteArray payload = QByteArrayLiteral("PK\x03\x04") + QByteArray(2048, 'Z');
        QCOMPARE(f.write(payload), payload.size());
    };

    const QString s1 = QDir::cleanPath(QDir(dlDir.path()).filePath(QStringLiteral("S1.zip")));
    const QString s2 = QDir::cleanPath(QDir(dlDir.path()).filePath(QStringLiteral("S2.zip")));
    const QString s3 = QDir::cleanPath(QDir(dlDir.path()).filePath(QStringLiteral("S3.zip")));
    const QString s4 = QDir::cleanPath(QDir(dlDir.path()).filePath(QStringLiteral("S4.zip")));
    writeDummyZip(s1);
    writeDummyZip(s2);
    writeDummyZip(s3);
    writeDummyZip(s4);

    // Pre-cache S1 for "en-fa" (should be skipped) and S2 for "fa" ONLY (must NOT be skipped for "en-fa")
    const QVector<LibreConnect::TranscriptWord> sampleWords = {
        {QStringLiteral("hello"), 1.0, 1.5, true}
    };
    QVERIFY(TranscriptEngine::saveCacheFile(
        TranscriptEngine::cacheFilePathFor(s1, QStringLiteral("en-fa"), cacheDir.path()),
        QStringLiteral("en-fa"),
        sampleWords));
    QVERIFY(TranscriptEngine::saveCacheFile(
        TranscriptEngine::cacheFilePathFor(s2, QStringLiteral("fa"), cacheDir.path()),
        QStringLiteral("fa"),
        sampleWords));

    QVERIFY(TranscriptEngine::hasCachedTranscript(s1, QStringLiteral("en-fa"), cacheDir.path()));
    QVERIFY(!TranscriptEngine::hasCachedTranscript(s2, QStringLiteral("en-fa"), cacheDir.path()));
    QVERIFY(TranscriptEngine::hasCachedTranscript(s2, QStringLiteral("fa"), cacheDir.path()));

    // 1) Test skip, deduplication, sequential execution, failure continuation, and completion signals
    BatchTranscriptQueue queue;
    queue.setOverrideCacheDirForTest(cacheDir.path());

    QStringList executedPaths;
    queue.setRunnerForTest(
        [&](const QString &filePath,
            const QString &modelId,
            BatchTranscriptQueue::ProgressCallback onProgress,
            BatchTranscriptQueue::FinishCallback onFinished) {
            executedPaths.append(filePath);
            QTimer::singleShot(10, &queue, [filePath, modelId, onProgress, onFinished, s3, cachePath = cacheDir.path(), sampleWords]() {
                onProgress(0.5);
                if (filePath == s3) {
                    onFinished(false, QStringLiteral("Simulated decode error"));
                } else {
                    TranscriptEngine::saveCacheFile(
                        TranscriptEngine::cacheFilePathFor(filePath, modelId, cachePath),
                        modelId,
                        sampleWords);
                    onFinished(true, QString());
                }
            });
        });

    QSignalSpy doneSpy(&queue, &BatchTranscriptQueue::queueFinished);
    QSignalSpy transcribedSpy(&queue, &BatchTranscriptQueue::sessionTranscribed);

    // Enqueue with a duplicate S2 to verify deduplication
    const int added = queue.enqueueSessions({s1, s2, s2, s3, s4}, nullptr, QStringLiteral("en-fa"));
    QCOMPARE(added, 4);
    QCOMPARE(queue.totalCount(), 4);
    QVERIFY(queue.running());

    QVERIFY(doneSpy.wait(5000));
    QVERIFY(!queue.running());
    QCOMPARE(queue.skippedCount(), 1);
    QCOMPARE(queue.completedCount(), 2);
    QCOMPARE(queue.failedCount(), 1);
    QCOMPARE(transcribedSpy.count(), 2);
    QCOMPARE(executedPaths, QStringList({s2, s3, s4}));
    QVERIFY(qAbs(queue.overallProgress() - 1.0) < 0.001);
    QCOMPARE(queue.data(queue.index(0), BatchTranscriptQueue::StatusRole).toInt(),
             static_cast<int>(BatchTranscriptQueue::Skipped));
    QCOMPARE(queue.data(queue.index(1), BatchTranscriptQueue::StatusRole).toInt(),
             static_cast<int>(BatchTranscriptQueue::Completed));
    QCOMPARE(queue.data(queue.index(2), BatchTranscriptQueue::StatusRole).toInt(),
             static_cast<int>(BatchTranscriptQueue::Failed));
    QCOMPARE(queue.data(queue.index(3), BatchTranscriptQueue::StatusRole).toInt(),
             static_cast<int>(BatchTranscriptQueue::Completed));

    // 2) Test mid-queue cancellation stops remaining pending items cleanly
    QTemporaryDir freshCacheDir;
    QVERIFY(freshCacheDir.isValid());
    queue.clearFinished();
    queue.setOverrideCacheDirForTest(freshCacheDir.path());

    QStringList cancelRunPaths;
    bool cancelHookCalled = false;
    queue.setRunnerForTest(
        [&](const QString &filePath,
            const QString &,
            BatchTranscriptQueue::ProgressCallback onProgress,
            BatchTranscriptQueue::FinishCallback) {
            cancelRunPaths.append(filePath);
            onProgress(0.25);
            // Intentionally leave in-flight so we can cancel while running
        },
        [&]() { cancelHookCalled = true; });

    QSignalSpy cancelSpy(&queue, &BatchTranscriptQueue::queueCancelled);
    QCOMPARE(queue.enqueueSessions({s2, s3, s4}, nullptr, QStringLiteral("en-fa")), 3);
    QTRY_COMPARE_WITH_TIMEOUT(cancelRunPaths.size(), 1, 2000);
    QCOMPARE(queue.currentTitle(), QStringLiteral("S2"));
    QVERIFY(queue.running());

    queue.cancel();
    QVERIFY(cancelHookCalled);
    QVERIFY(!queue.running());
    QCOMPARE(cancelSpy.count(), 1);
    QCOMPARE(cancelRunPaths, QStringList({s2}));
    QCOMPARE(queue.remainingCount(), 0);
    for (int i = 0; i < queue.rowCount(); ++i) {
        QCOMPARE(queue.data(queue.index(i), BatchTranscriptQueue::StatusRole).toInt(),
                 static_cast<int>(BatchTranscriptQueue::Cancelled));
    }
}

void PlayerTests::testTranscriptCacheMigrationAfterFileMove()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString cacheDir = tmpDir.filePath(QStringLiteral("cache"));
    QVERIFY(QDir().mkpath(cacheDir));

    const QString oldPath = tmpDir.filePath(QStringLiteral("۱۴۰۵-۱۰-۰۶_F۹.zip"));
    {
        QFile f(oldPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write(QByteArray(4096, 'Z'));
    }

    const QVector<LibreConnect::TranscriptWord> words = {
        {QStringLiteral("میدان"), 1.0, 1.5, true},
        {QStringLiteral("مغناطیسی"), 1.6, 2.3, false},
    };
    const QString oldCacheEnFa = TranscriptEngine::cacheFilePathFor(oldPath, QStringLiteral("en-fa"), cacheDir);
    const QString oldCacheFa = TranscriptEngine::cacheFilePathFor(oldPath, QStringLiteral("fa"), cacheDir);
    QVERIFY(TranscriptEngine::saveCacheFile(oldCacheEnFa, QStringLiteral("en-fa"), words));
    QVERIFY(TranscriptEngine::saveCacheFile(oldCacheFa, QStringLiteral("fa"), words));
    QVERIFY(TranscriptEngine::hasCachedTranscript(oldPath, QStringLiteral("en-fa"), cacheDir));

    // Move session into a Persian course subfolder (mimicking LibraryModel::moveSessionToCourse)
    const QString courseDir = tmpDir.filePath(QStringLiteral("میدانها و امواج"));
    QVERIFY(QDir().mkpath(courseDir));
    const QString newPath = QDir(courseDir).filePath(QStringLiteral("۱۴۰۵-۱۰-۰۶_F۹.zip"));
    QVERIFY(QFile::rename(oldPath, newPath));

    QVERIFY(!TranscriptEngine::hasCachedTranscript(newPath, QStringLiteral("en-fa"), cacheDir));
    QVERIFY(TranscriptEngine::migrateCacheFiles(oldPath, newPath, cacheDir));
    QVERIFY(!QFileInfo::exists(oldCacheEnFa));
    QVERIFY(!QFileInfo::exists(oldCacheFa));
    QVERIFY(TranscriptEngine::hasCachedTranscript(newPath, QStringLiteral("en-fa"), cacheDir));
    QVERIFY(TranscriptEngine::hasCachedTranscript(newPath, QStringLiteral("fa"), cacheDir));

    QString loadedModel;
    QVector<LibreConnect::TranscriptWord> loadedWords;
    const QString newCacheEnFa = TranscriptEngine::cacheFilePathFor(newPath, QStringLiteral("en-fa"), cacheDir);
    QVERIFY(TranscriptEngine::loadCacheFile(newCacheEnFa, &loadedModel, &loadedWords));
    QCOMPARE(loadedModel, QStringLiteral("en-fa"));
    QCOMPARE(loadedWords.size(), 2);
    QCOMPARE(loadedWords.at(0).text, QStringLiteral("میدان"));
    QCOMPARE(loadedWords.at(1).text, QStringLiteral("مغناطیسی"));
}

void PlayerTests::testSilenceSkipperVadWordsAndFfmpegParsing()
{
    using namespace LibreConnect;

    // 1) Tier 1: Silero-VAD-gated transcript word timestamps -> silence intervals with guard margins
    QVector<TranscriptWord> words;
    words.append({QStringLiteral("سلام"), 3.0, 4.0});
    words.append({QStringLiteral("بچه‌ها"), 4.8, 5.5}); // 0.8s gap -> too short (< 1.5s)
    words.append({QStringLiteral("ادامه"), 10.5, 11.2}); // 5.0s gap -> silence [5.75, 10.25]
    // Trailing gap [11.2, 16.0] = 4.8s -> silence [11.45, 16.0]

    const QVector<SilenceInterval> wordSilences =
        SilenceSkipper::extractSilencesFromWords(words, 16.0, 1.5, 0.25);
    QCOMPARE(wordSilences.size(), 3);
    // Leading silence [0.0, 2.75]
    QVERIFY(qAbs(wordSilences.at(0).startSec - 0.0) < 0.001);
    QVERIFY(qAbs(wordSilences.at(0).endSec - 2.75) < 0.001);
    // Middle silence [5.75, 10.25]
    QVERIFY(qAbs(wordSilences.at(1).startSec - 5.75) < 0.001);
    QVERIFY(qAbs(wordSilences.at(1).endSec - 10.25) < 0.001);
    // Trailing silence [11.45, 16.0]
    QVERIFY(qAbs(wordSilences.at(2).startSec - 11.45) < 0.001);
    QVERIFY(qAbs(wordSilences.at(2).endSec - 16.0) < 0.001);

    // Binary search checks (guard margins must remain outside silence so speech onsets are never clipped)
    QVERIFY(SilenceSkipper::binarySearchInSilence(wordSilences, 1.0));
    QVERIFY(!SilenceSkipper::binarySearchInSilence(wordSilences, 2.9));
    QVERIFY(!SilenceSkipper::binarySearchInSilence(wordSilences, 5.6));
    QVERIFY(SilenceSkipper::binarySearchInSilence(wordSilences, 8.0));
    QVERIFY(qAbs(SilenceSkipper::findSilenceEnd(wordSilences, 8.0) - 10.25) < 0.001);
    QVERIFY(!SilenceSkipper::binarySearchInSilence(wordSilences, 10.4));
    QVERIFY(SilenceSkipper::findSilenceEnd(wordSilences, 10.4) < 0.0);
    QVERIFY(SilenceSkipper::binarySearchInSilence(wordSilences, 13.0));

    // 2) Tier 2: FFmpeg silencedetect stderr parsing (closed + unclosed EOF silence)
    const QByteArray ffmpegStderr =
        "[silencedetect @ 0x55] silence_start: 2.500\n"
        "[silencedetect @ 0x55] silence_end: 6.000 | silence_duration: 3.500\n"
        "[silencedetect @ 0x55] silence_start: 14.000\n";
    const QVector<SilenceInterval> parsedTrack =
        SilenceSkipper::parseFfmpegSilenceDetectOutput(ffmpegStderr, 10.0, 20.0);
    QCOMPARE(parsedTrack.size(), 2);
    QVERIFY(qAbs(parsedTrack.at(0).startSec - 12.5) < 0.001);
    QVERIFY(qAbs(parsedTrack.at(0).endSec - 16.0) < 0.001);
    QVERIFY(qAbs(parsedTrack.at(1).startSec - 24.0) < 0.001);
    QVERIFY(qAbs(parsedTrack.at(1).endSec - 30.0) < 0.001);

    // 3) Multi-track global silence: speech on Track 2 breaks Track 1's silence
    MediaSegment seg1;
    seg1.recordingOffsetSec = 0.0;
    seg1.durationSec = 30.0;
    MediaSegment seg2;
    seg2.recordingOffsetSec = 10.0;
    seg2.durationSec = 15.0;

    // Track 1 is silent [5, 25]; Track 2 is silent [10, 12] and [18, 25] (speech on [12, 18])
    const QVector<QVector<SilenceInterval>> perTrack = {
        { {5.0, 25.0} },
        { {10.0, 12.0}, {18.0, 25.0} }
    };
    const QVector<SilenceInterval> globalSilences =
        SilenceSkipper::computeGlobalSilencesFromTracks(perTrack, {seg1, seg2}, 30.0, 1.5, 0.25);
    QCOMPARE(globalSilences.size(), 2);
    // Global silence #1: raw [5, 12] -> guarded [5.25, 11.75]
    QVERIFY(qAbs(globalSilences.at(0).startSec - 5.25) < 0.001);
    QVERIFY(qAbs(globalSilences.at(0).endSec - 11.75) < 0.001);
    // Global silence #2: raw [18, 25] -> guarded [18.25, 24.75]
    QVERIFY(qAbs(globalSilences.at(1).startSec - 18.25) < 0.001);
    QVERIFY(qAbs(globalSilences.at(1).endSec - 24.75) < 0.001);
    // Track 2 speech window [12, 18] must NOT be marked silent
    QVERIFY(!SilenceSkipper::binarySearchInSilence(globalSilences, 15.0));
}

void PlayerTests::testTranscriptEngineRealNativeAudio()
{
    const QString modelsDir = qEnvironmentVariable("LIBRECONNECT_TINYASR_TEST_MODELS_DIR");
    const QString testZip = qEnvironmentVariable("LIBRECONNECT_TINYASR_TEST_ZIP");
    if (modelsDir.isEmpty() || testZip.isEmpty()) {
        QSKIP("Set LIBRECONNECT_TINYASR_TEST_MODELS_DIR and LIBRECONNECT_TINYASR_TEST_ZIP to run native end-to-end ASR test.");
    }

    TimelineEngine timeline;
    QSignalSpy readySpy(&timeline, &TimelineEngine::timelineReady);
    timeline.openZip(testZip);
    QVERIFY2(readySpy.wait(15000), qPrintable(timeline.errorMessage()));
    QVERIFY(timeline.loaded());
    QVERIFY(timeline.audioSegmentCount() > 0);

    TinyAsrManager asrMgr;
    QVector<TinyAsrManager::ArtifactSpec> specs;
    specs.append({QStringLiteral("VAD"), QUrl(), QStringLiteral("silero_vad.onnx"), QByteArray(64, '0'), false});
    specs.append({QStringLiteral("Para"), QUrl(), QStringLiteral("tinypar.tpar"), QByteArray(64, '0'), false});
    specs.append({QStringLiteral("Model"), QUrl(), QStringLiteral("en-fa.tzf"), QByteArray(64, '0'), false});
    asrMgr.setOverrideConfigForTest(modelsDir, specs);
    QVERIFY(asrMgr.installed());

    QTemporaryDir cacheDir;
    QVERIFY(cacheDir.isValid());
    TranscriptEngine engine;
    engine.setOverrideCacheDirForTest(cacheDir.path());

    QSignalSpy doneSpy(&engine, &TranscriptEngine::transcriptionCompleted);
    QSignalSpy failSpy(&engine, &TranscriptEngine::transcriptionFailed);
    engine.startTranscription(&timeline, &asrMgr, QStringLiteral("en-fa"));

    // Wait up to 60s for native transcription of the test ZIP (or short clip)
    QVERIFY2(doneSpy.wait(60000), qPrintable(engine.errorMessage()));
    QCOMPARE(failSpy.count(), 0);
    QVERIFY(engine.hasTranscript());
    QVERIFY(engine.model()->wordCount() > 10);
    QVERIFY(engine.realtimeFactor() > 1.0);
    qInfo("Native C++ TinyASR E2E: %d words, %.1fx realtime, sample: %s",
          engine.model()->wordCount(),
          engine.realtimeFactor(),
          qPrintable(engine.model()->fullPlainText().left(160)));

    // Verify cache reload works instantly
    TranscriptEngine reloaded;
    reloaded.setOverrideCacheDirForTest(cacheDir.path());
    reloaded.loadSession(&timeline, QStringLiteral("en-fa"));
    QVERIFY(reloaded.loadedFromCache());
    QCOMPARE(reloaded.model()->wordCount(), engine.model()->wordCount());
}

void PlayerTests::testCustomPromptTemplatesAndTokenEstimation()
{
    using namespace LibreConnect;

    StudyExportInput in;
    in.classTitle = QStringLiteral("مدارهای الکتریکی ۲ - جلسه ۵.zip");
    in.totalDurationSec = 5400.0;
    in.includeTimestamps = true;
    in.includeChat = true;
    in.groupBySlides = true;
    in.language = QStringLiteral("fa");
    in.companionPdfFileName = QStringLiteral("Circuits2_L05_slides.pdf");
    in.segments = {
        {10.0, 25.0, QStringLiteral("در این جلسه تبدیل لاپلاس و تابع تبدیل را بررسی می‌کنیم."), true},
        {40.0, 58.0, QStringLiteral("قطب‌های سیستم پایداری مدار را مشخص می‌کنند."), false}
    };
    ChatEntry sampleMsg;
    sampleMsg.recordingTimeSec = 45.0;
    sampleMsg.sender = QStringLiteral("Reza");
    sampleMsg.text = QStringLiteral("استاد تمرین ۳ تا کی مهلت داره؟");
    in.chatMessages = {sampleMsg};
    DeckSlide s1;
    s1.startSec = 5.0;
    s1.endSec = 60.0;
    s1.title = QStringLiteral("Laplace Transform");
    s1.hasCustomTitle = true;
    in.slides = {s1};

    // 1) All 7 built-in presets render cleanly in FA & EN, including new quarto & bilingual + Anki headers
    const auto presets = builtInAiPromptList();
    QCOMPARE(presets.size(), 7);
    for (const auto &info : presets) {
        in.language = QStringLiteral("fa");
        const QString faPrompt = buildAiStudyPrompt(info.id, in);
        QVERIFY(faPrompt.contains(QStringLiteral("<lecture_material>")));
        QVERIFY(faPrompt.contains(QStringLiteral("Circuits2_L05_slides.pdf")));
        if (info.id == QLatin1String("anki")) {
            QVERIFY(faPrompt.contains(QStringLiteral("#separator:tab")));
            QVERIFY(faPrompt.contains(QStringLiteral("#html:true")));
            QVERIFY(faPrompt.contains(QStringLiteral("#tags column:3")));
        }
        if (info.id == QLatin1String("quarto")) {
            QVERIFY(faPrompt.contains(QStringLiteral("xelatex")));
        }

        in.language = QStringLiteral("en");
        const QString enPrompt = buildAiStudyPrompt(info.id, in);
        QVERIFY(enPrompt.contains(QStringLiteral("<lecture_material>")));
    }

    // 2) Placeholder substitution & smart fallback when {{STUDY_PACK}}/{{TRANSCRIPT}} omitted
    in.language = QStringLiteral("fa");
    const RenderedPromptResult explicitRes = renderAiPromptTemplate(
        QStringLiteral("Title={{TITLE}}|Dur={{DURATION}}|PDF={{COMPANION_PDF}}|Lang={{LANGUAGE}}\n{{SLIDES_INDEX}}\n{{CHAT}}\n{{TRANSCRIPT}}"),
        in);
    QVERIFY(!explicitRes.appendedFallbackMaterial);
    QVERIFY(explicitRes.text.contains(QStringLiteral("Title=مدارهای الکتریکی ۲ - جلسه ۵")));
    QVERIFY(explicitRes.text.contains(QStringLiteral("Dur=1:30:00")));
    QVERIFY(explicitRes.text.contains(QStringLiteral("PDF=Circuits2_L05_slides.pdf")));
    QVERIFY(explicitRes.text.contains(QStringLiteral("Reza")));
    QVERIFY(explicitRes.estimatedTokens > 0);
    QVERIFY(explicitRes.wordCount > 0);

    const RenderedPromptResult fallbackRes = renderAiPromptTemplate(
        QStringLiteral("فقط ۵ نکتهٔ طلایی این جلسه را بولت‌بندی کن."),
        in);
    QVERIFY(fallbackRes.appendedFallbackMaterial);
    QVERIFY(fallbackRes.text.contains(QStringLiteral("<lecture_material>")));
    QVERIFY(fallbackRes.text.contains(QStringLiteral("تبدیل لاپلاس")));

    // 3) Companion file-attachment prompt strips huge study material and references saved file
    const QString attachPrompt = buildFileAttachmentPrompt(
        defaultAiPromptTemplate(QStringLiteral("notes"), QStringLiteral("fa")),
        in,
        QStringLiteral("Circuits2_L05_study_pack.md"));
    QVERIFY(attachPrompt.contains(QStringLiteral("Circuits2_L05_study_pack.md")));
    QVERIFY(!attachPrompt.contains(QStringLiteral("تبدیل لاپلاس")));

    // 4) Script-aware token estimation: Persian text produces more tokens per char than ASCII
    const QString asciiSample(400, QLatin1Char('a'));
    const QString persianSample(400, QChar(0x0627)); // Alef
    QVERIFY(estimatePromptTokens(persianSample) > estimatePromptTokens(asciiSample));
}

QTEST_MAIN(PlayerTests)
#include "PlayerTests.moc"
