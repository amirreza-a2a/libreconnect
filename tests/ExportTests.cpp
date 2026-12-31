#include <QtTest/QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QVector>

#include <QImage>
#include <QPainter>
#include <QProcess>
#include <QSignalSpy>
#ifdef LIBRECONNECT_HAS_QTPDF
#include <QPdfDocument>
#endif

#include "AppSettings.h"
#include "AudioFilterChain.h"
#include "DeckPdfExporter.h"
#include "TranscriptModel.h"
#include "DeckSlideExtractor.h"
#include "FfmpegLocator.h"
#include "FfmpegPlanBuilder.h"
#include "FfmpegProgressParser.h"
#include "ScreenshareSlideDetector.h"
#include "SlidePostProcessor.h"
#include "SrtSubtitleWriter.h"
#include "TestHelpers.h"
#include "TimelineEngine.h"
#include "WhiteboardEngine.h"
#include "WhiteboardRenderer.h"

namespace {

struct ParsedSrtCue {
    int index = 0;
    qint64 startMs = 0;
    qint64 endMs = 0;
    QStringList lines;
};

qint64 parseSrtTimestampMs(const QString &ts, bool *ok)
{
    static const QRegularExpression re(QStringLiteral(R"(^(\d{2}):(\d{2}):(\d{2}),(\d{3})$)"));
    const QRegularExpressionMatch m = re.match(ts.trimmed());
    if (!m.hasMatch()) {
        *ok = false;
        return 0;
    }
    *ok = true;
    const qint64 h = m.captured(1).toLongLong();
    const qint64 min = m.captured(2).toLongLong();
    const qint64 s = m.captured(3).toLongLong();
    const qint64 ms = m.captured(4).toLongLong();
    return ((h * 3600 + min * 60 + s) * 1000) + ms;
}

QVector<ParsedSrtCue> parseSrtBlocks(const QString &srtText, bool *valid)
{
    *valid = true;
    QVector<ParsedSrtCue> out;
    const QString normalized = QString(srtText).replace(QStringLiteral("\r\n"), QStringLiteral("\n")).trimmed();
    if (normalized.isEmpty()) {
        return out;
    }
    const QStringList blocks = normalized.split(QStringLiteral("\n\n"), Qt::SkipEmptyParts);
    for (const QString &block : blocks) {
        const QStringList rawLines = block.split(QLatin1Char('\n'));
        if (rawLines.size() < 3) {
            *valid = false;
            return {};
        }
        bool okIdx = false;
        const int idx = rawLines.at(0).trimmed().toInt(&okIdx);
        const QStringList times = rawLines.at(1).split(QStringLiteral(" --> "));
        if (!okIdx || times.size() != 2) {
            *valid = false;
            return {};
        }
        bool okStart = false;
        bool okEnd = false;
        const qint64 startMs = parseSrtTimestampMs(times.at(0), &okStart);
        const qint64 endMs = parseSrtTimestampMs(times.at(1), &okEnd);
        if (!okStart || !okEnd) {
            *valid = false;
            return {};
        }
        ParsedSrtCue cue;
        cue.index = idx;
        cue.startMs = startMs;
        cue.endMs = endMs;
        cue.lines = rawLines.mid(2);
        out.append(cue);
    }
    return out;
}

void verifySrtInvariants(const QVector<ParsedSrtCue> &cues, qint64 maxDurationMs, int maxLinesPerCue = 4)
{
    QVERIFY(!cues.isEmpty());
    for (int i = 0; i < cues.size(); ++i) {
        const ParsedSrtCue &c = cues.at(i);
        QCOMPARE(c.index, i + 1);
        QVERIFY2(c.startMs >= 0, qPrintable(QStringLiteral("Negative startMs at cue %1").arg(i + 1)));
        QVERIFY2(c.startMs < c.endMs,
                 qPrintable(QStringLiteral("Zero/inverted duration at cue %1: %2 -> %3")
                                .arg(i + 1).arg(c.startMs).arg(c.endMs)));
        QVERIFY2(c.lines.size() <= maxLinesPerCue,
                 qPrintable(QStringLiteral("Cue %1 exceeded %2 lines: %3")
                                .arg(i + 1).arg(maxLinesPerCue).arg(c.lines.size())));
        if (maxDurationMs > 0) {
            QVERIFY2(c.endMs <= maxDurationMs,
                     qPrintable(QStringLiteral("Cue %1 exceeded totalDuration %2ms: %3ms")
                                    .arg(i + 1).arg(maxDurationMs).arg(c.endMs)));
        }
        if (i > 0) {
            const ParsedSrtCue &prev = cues.at(i - 1);
            QVERIFY2(prev.startMs < c.startMs,
                     qPrintable(QStringLiteral("Start not strictly increasing at cue %1: %2 vs %3")
                                    .arg(i + 1).arg(prev.startMs).arg(c.startMs)));
            QVERIFY2(prev.endMs <= c.startMs,
                     qPrintable(QStringLiteral("Overlap between cue %1 (%2) and cue %3 (%4)")
                                    .arg(i).arg(prev.endMs).arg(i + 1).arg(c.startMs)));
        }
    }
}

} // namespace

class ExportTests : public QObject
{
    Q_OBJECT

public:
    static void initMain() { LibreConnectTest::initMainCommon(); }

private slots:
    void initTestCase();
    void cleanupTestCase();

    void testFfmpegPlanBuilderVoiceModes();
    void testFfmpegPlanBuilderTrimAndAudioReviewPreset();
    void testWebcamExportPipMainStageAndDeduplication();
    void testFastExportVfrConcatAndWhiteboardKeyframes();
    void testDeepFilterExportPrepassPlan();
    void testSrtSubtitleWriterAndFfmpegProgressParser();
    void testSrtSubtitleWriterRapidBurstGroupingAndNonOverlap();
    void testVideoEncoderSelectionAndFallbackPlans();
    void testSpeechSrtFormattingAndPlanBuilder();
    void testDeckSlideExtractorNativeBookmarksAndMerge();
    void testDeckPdfExporterCleanAnnotatedAndScreenshare();
    void testScreenshareSlideDetectorAlgorithm();
    void testScreenshareSlideDetectorFfmpegAndPdfEndToEnd();
    void testScreenshareCropRegionAndAdaptivePdf();
    void testSlidePostProcessorNonContentFilter();
    void testSlidePostProcessorEnhancementModes();
    void testSlidePostProcessorVerticalStitchAndRepaginate();

private:
    LibreConnectTest::IsolatedTestEnv m_env;
};

void ExportTests::initTestCase()
{
    m_env.init(QStringLiteral("LibreConnectExportTests"));
}

void ExportTests::cleanupTestCase()
{
    m_env.cleanup();
}

void ExportTests::testFfmpegPlanBuilderVoiceModes()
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

    // Verify extended probe limits precede media -i inputs so late-audio webcam FLVs are not misprobed
    const int audioInputIdx = audioPlan.arguments.indexOf(twoSegs.at(0).filePath);
    QVERIFY(audioInputIdx >= 5);
    QCOMPARE(audioPlan.arguments.at(audioInputIdx - 1), QStringLiteral("-i"));
    QCOMPARE(audioPlan.arguments.at(audioInputIdx - 3), QStringLiteral("-probesize"));
    QCOMPARE(audioPlan.arguments.at(audioInputIdx - 2), QStringLiteral("20M"));
    QCOMPARE(audioPlan.arguments.at(audioInputIdx - 5), QStringLiteral("-analyzeduration"));
    QCOMPARE(audioPlan.arguments.at(audioInputIdx - 4), QStringLiteral("20M"));

    ExportPlanInput screenIn;
    screenIn.preset = ExportPreset::Telegram;
    screenIn.hasScreenshare = true;
    screenIn.totalDuration = 60.0;
    MediaSegment v0;
    v0.filePath = QStringLiteral("/tmp/screen0.flv");
    v0.recordingOffsetSec = 0.0;
    v0.durationSec = 60.0;
    screenIn.videoSegments = {v0};
    screenIn.audioSegments = twoSegs.mid(0, 1);
    screenIn.outputPath = tmpDir.filePath(QStringLiteral("screen.mp4"));
    const FfmpegPlan screenPlan = buildFfmpegPlan(screenIn);
    const int videoInputIdx = screenPlan.arguments.indexOf(v0.filePath);
    QVERIFY(videoInputIdx >= 5);
    QCOMPARE(screenPlan.arguments.at(videoInputIdx - 1), QStringLiteral("-i"));
    QCOMPARE(screenPlan.arguments.at(videoInputIdx - 3), QStringLiteral("-probesize"));
    QCOMPARE(screenPlan.arguments.at(videoInputIdx - 2), QStringLiteral("20M"));
    QCOMPARE(screenPlan.arguments.at(videoInputIdx - 5), QStringLiteral("-analyzeduration"));
    QCOMPARE(screenPlan.arguments.at(videoInputIdx - 4), QStringLiteral("20M"));

    // 5) Studio with allowArnndn=false -> afftdn fallback + loudnorm
    const QString fallbackGraph = buildAudioFilterGraph(0, twoSegs.mid(0, 1), VoiceEnhanceMode::Studio, modelPath, false);
    QVERIFY(fallbackGraph.contains(QStringLiteral("afftdn=nr=12:nf=-35:tn=1,lowpass=f=10000,")));
    QVERIFY(fallbackGraph.endsWith(QStringLiteral(",loudnorm=I=-16:TP=-1.5:LRA=11[aout]")));
}

void ExportTests::testDeepFilterExportPrepassPlan()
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

void ExportTests::testSrtSubtitleWriterAndFfmpegProgressParser()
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

void ExportTests::testSrtSubtitleWriterRapidBurstGroupingAndNonOverlap()
{
    // 1) Two rapid messages within < 1.5s stack into one multi-line cue without overlapping
    {
        const QVector<LibreConnect::ChatEntry> msgs = {
            {10.0, QStringLiteral("سارا"), QStringLiteral("سلام"), QString()},
            {10.6, QStringLiteral("علی"), QStringLiteral("سلام به همه"), QString()},
            {20.0, QStringLiteral("استاد"), QStringLiteral("شروع می‌کنیم"), QString()}
        };
        const QString srt = LibreConnect::formatChatSrt(msgs, 30.0);
        bool valid = false;
        const QVector<ParsedSrtCue> cues = parseSrtBlocks(srt, &valid);
        QVERIFY(valid);
        verifySrtInvariants(cues, 30000);
        QCOMPARE(cues.size(), 2);
        QCOMPARE(cues.at(0).lines, (QStringList{QStringLiteral("سارا: سلام"), QStringLiteral("علی: سلام به همه")}));
        QCOMPARE(cues.at(0).startMs, 10000);
        QCOMPARE(cues.at(0).endMs, 15000);
        QCOMPARE(cues.at(1).startMs, 20000);
    }

    // 2) Same-timestamp 6-message burst splits cleanly at max 4 lines per cue with readable minimum duration
    {
        const QVector<LibreConnect::ChatEntry> msgs = {
            {10.0, QStringLiteral("U1"), QStringLiteral("Msg 1"), QString()},
            {10.0, QStringLiteral("U2"), QStringLiteral("Msg 2"), QString()},
            {10.0, QStringLiteral("U3"), QStringLiteral("Msg 3"), QString()},
            {10.0, QStringLiteral("U4"), QStringLiteral("Msg 4"), QString()},
            {10.0, QStringLiteral("U5"), QStringLiteral("Msg 5"), QString()},
            {10.0, QStringLiteral("U6"), QStringLiteral("Msg 6"), QString()}
        };
        const QString srt = LibreConnect::formatChatSrt(msgs, 40.0);
        bool valid = false;
        const QVector<ParsedSrtCue> cues = parseSrtBlocks(srt, &valid);
        QVERIFY(valid);
        verifySrtInvariants(cues, 40000);
        QCOMPARE(cues.size(), 2);
        QCOMPARE(cues.at(0).lines.size(), 4);
        QCOMPARE(cues.at(1).lines.size(), 2);
        QVERIFY(cues.at(0).endMs - cues.at(0).startMs >= 1000);
        QVERIFY(cues.at(1).endMs - cues.at(1).startMs >= 1000);
    }

    // 3) Unsorted inputs are ordered chronologically before grouping
    {
        const QVector<LibreConnect::ChatEntry> msgs = {
            {15.0, QStringLiteral("C"), QStringLiteral("Third"), QString()},
            {10.4, QStringLiteral("B"), QStringLiteral("Second"), QString()},
            {10.0, QStringLiteral("A"), QStringLiteral("First"), QString()}
        };
        const QString srt = LibreConnect::formatChatSrt(msgs, 30.0);
        bool valid = false;
        const QVector<ParsedSrtCue> cues = parseSrtBlocks(srt, &valid);
        QVERIFY(valid);
        verifySrtInvariants(cues, 30000);
        QCOMPARE(cues.size(), 2);
        QCOMPARE(cues.at(0).lines, (QStringList{QStringLiteral("A: First"), QStringLiteral("B: Second")}));
        QCOMPARE(cues.at(1).lines, (QStringList{QStringLiteral("C: Third")}));
    }

    // 4) End-of-video burst compresses within totalDuration (never extends past 60.0s)
    {
        const QVector<LibreConnect::ChatEntry> msgs = {
            {58.5, QStringLiteral("U1"), QStringLiteral("Tail 1"), QString()},
            {58.6, QStringLiteral("U2"), QStringLiteral("Tail 2"), QString()},
            {58.7, QStringLiteral("U3"), QStringLiteral("Tail 3"), QString()},
            {58.8, QStringLiteral("U4"), QStringLiteral("Tail 4"), QString()},
            {58.9, QStringLiteral("U5"), QStringLiteral("Tail 5"), QString()},
            {59.0, QStringLiteral("U6"), QStringLiteral("Tail 6"), QString()}
        };
        const QString srt = LibreConnect::formatChatSrt(msgs, 60.0);
        bool valid = false;
        const QVector<ParsedSrtCue> cues = parseSrtBlocks(srt, &valid);
        QVERIFY(valid);
        verifySrtInvariants(cues, 60000);
        QCOMPARE(cues.size(), 2);
        QVERIFY(srt.contains(QStringLiteral("Tail 6")));
    }

    // 5) Extreme tail burst at the very last 0.3s merges/caps cleanly inside totalDuration
    {
        QVector<LibreConnect::ChatEntry> msgs;
        for (int i = 1; i <= 10; ++i) {
            msgs.append({59.7, QStringLiteral("U%1").arg(i), QStringLiteral("Burst %1").arg(i), QString()});
        }
        const QString srt = LibreConnect::formatChatSrt(msgs, 60.0);
        bool valid = false;
        const QVector<ParsedSrtCue> cues = parseSrtBlocks(srt, &valid);
        QVERIFY(valid);
        verifySrtInvariants(cues, 60000);
    }

    // 6) Non-positive totalDuration still produces strictly increasing non-overlapping cues
    {
        const QVector<LibreConnect::ChatEntry> msgs = {
            {5.0, QStringLiteral("U1"), QStringLiteral("L1"), QString()},
            {5.0, QStringLiteral("U2"), QStringLiteral("L2"), QString()},
            {5.0, QStringLiteral("U3"), QStringLiteral("L3"), QString()},
            {5.0, QStringLiteral("U4"), QStringLiteral("L4"), QString()},
            {5.0, QStringLiteral("U5"), QStringLiteral("L5"), QString()}
        };
        const QString srt = LibreConnect::formatChatSrt(msgs, 0.0);
        bool valid = false;
        const QVector<ParsedSrtCue> cues = parseSrtBlocks(srt, &valid);
        QVERIFY(valid);
        verifySrtInvariants(cues, 0);
        QCOMPARE(cues.size(), 2);
    }

    // 7) Sub-second totalDuration (0.4s) & non-finite/negative timestamps stay strictly within [0, totalDuration]
    {
        const QVector<LibreConnect::ChatEntry> msgs = {
            {-2.0, QStringLiteral("Neg"), QStringLiteral("First"), QString()},
            {qQNaN(), QStringLiteral("NaN"), QStringLiteral("Second"), QString()},
            {999.0, QStringLiteral("Late"), QStringLiteral("Third"), QString()},
            {0.3, QStringLiteral("Four"), QStringLiteral("Fourth"), QString()},
            {0.35, QStringLiteral("Five"), QStringLiteral("Fifth"), QString()}
        };
        const QString srt = LibreConnect::formatChatSrt(msgs, 0.4);
        bool valid = false;
        const QVector<ParsedSrtCue> cues = parseSrtBlocks(srt, &valid);
        QVERIFY(valid);
        verifySrtInvariants(cues, 400);
    }
}

void ExportTests::testVideoEncoderSelectionAndFallbackPlans()
{
    using namespace LibreConnect;

    // 1) Encoder selection from `ffmpeg -encoders` output
    const QString fullEncoders = QStringLiteral(
        " V....D libx264              libx264 H.264 / AVC\n"
        " V....D libopenh264          OpenH264 H.264 / AVC\n"
        " V.S... mpeg4                MPEG-4 part 2\n");
    const QString fedoraFreeEncoders = QStringLiteral(
        " V....D libopenh264          OpenH264 H.264 / AVC\n"
        " V.S... mpeg4                MPEG-4 part 2\n");
    const QString minimalEncoders = QStringLiteral(
        " V.S... mpeg4                MPEG-4 part 2\n");

    QCOMPARE(selectVideoEncoderFromOutput(fullEncoders), VideoEncoderKind::Libx264);
    QCOMPARE(selectVideoEncoderFromOutput(fedoraFreeEncoders), VideoEncoderKind::Libopenh264);
    QCOMPARE(selectVideoEncoderFromOutput(minimalEncoders), VideoEncoderKind::Mpeg4);
    QCOMPARE(selectVideoEncoderFromOutput(QString()), VideoEncoderKind::Libx264);

    // 2) Fallback chain step-down
    {
        const auto fb1 = nextFallbackVideoEncoder(VideoEncoderKind::Libx264, fedoraFreeEncoders);
        QVERIFY(fb1.has_value());
        QCOMPARE(*fb1, VideoEncoderKind::Libopenh264);

        const auto fb2 = nextFallbackVideoEncoder(VideoEncoderKind::Libx264, minimalEncoders);
        QVERIFY(fb2.has_value());
        QCOMPARE(*fb2, VideoEncoderKind::Mpeg4);

        const auto fb3 = nextFallbackVideoEncoder(VideoEncoderKind::Libopenh264, fedoraFreeEncoders);
        QVERIFY(fb3.has_value());
        QCOMPARE(*fb3, VideoEncoderKind::Mpeg4);

        const auto fb4 = nextFallbackVideoEncoder(VideoEncoderKind::Mpeg4, fedoraFreeEncoders);
        QVERIFY(!fb4.has_value());
    }

    // 3) Encoder error detection (including real Fedora 44 ffmpeg-free stderr)
    QVERIFY(isVideoEncoderError(QStringLiteral(
        "[vost#0:0 @ 0x5595b9f6b380] Unknown encoder 'libx264'\n"
        "Error selecting an encoder\n"
        "Error opening output files: Encoder not found")));
    QVERIFY(isVideoEncoderError(QStringLiteral("libopenh264: Incorrect library version loaded")));
    QVERIFY(isVideoEncoderError(QStringLiteral("Error while opening encoder for output stream #0:0")));
    QVERIFY(!isVideoEncoderError(QStringLiteral("No such filter: 'arnndn'")));

    // 4) Plan arguments per encoder kind
    MediaSegment seg;
    seg.filePath = QStringLiteral("/tmp/audio0.flv");
    seg.recordingOffsetSec = 0.0;
    seg.durationSec = 30.0;

    ExportPlanInput in;
    in.preset = ExportPreset::Telegram;
    in.hasScreenshare = false;
    in.totalDuration = 30.0;
    in.audioSegments = {seg};
    in.outputPath = QStringLiteral("/tmp/out.mp4.libreconnect.part");

    // 4a) libx264 -> keeps preset/tune/crf/pix_fmt
    in.videoEncoder = VideoEncoderKind::Libx264;
    const FfmpegPlan x264Plan = buildFfmpegPlan(in);
    QCOMPARE(x264Plan.videoEncoder, VideoEncoderKind::Libx264);
    QVERIFY(x264Plan.arguments.contains(QStringLiteral("libx264")));
    QVERIFY(x264Plan.arguments.contains(QStringLiteral("-preset")));
    QVERIFY(x264Plan.arguments.contains(QStringLiteral("-tune")));
    QVERIFY(x264Plan.arguments.contains(QStringLiteral("-crf")));
    QVERIFY(x264Plan.arguments.contains(QStringLiteral("yuv420p")));

    // 4b) libopenh264 -> uses -b:v + yuv420p, NEVER passes -preset/-tune/-crf
    in.videoEncoder = VideoEncoderKind::Libopenh264;
    const FfmpegPlan openH264Plan = buildFfmpegPlan(in);
    QCOMPARE(openH264Plan.videoEncoder, VideoEncoderKind::Libopenh264);
    QVERIFY(openH264Plan.arguments.contains(QStringLiteral("libopenh264")));
    QVERIFY(openH264Plan.arguments.contains(QStringLiteral("-b:v")));
    QVERIFY(openH264Plan.arguments.contains(QStringLiteral("1200k")));
    QVERIFY(openH264Plan.arguments.contains(QStringLiteral("yuv420p")));
    QVERIFY(!openH264Plan.arguments.contains(QStringLiteral("-preset")));
    QVERIFY(!openH264Plan.arguments.contains(QStringLiteral("-tune")));
    QVERIFY(!openH264Plan.arguments.contains(QStringLiteral("-crf")));

    // 4c) mpeg4 (HD preset) -> uses -q:v 4 + yuv420p, NEVER passes -preset/-tune/-crf
    in.preset = ExportPreset::Hd;
    in.videoEncoder = VideoEncoderKind::Mpeg4;
    const FfmpegPlan mpeg4Plan = buildFfmpegPlan(in);
    QCOMPARE(mpeg4Plan.videoEncoder, VideoEncoderKind::Mpeg4);
    QVERIFY(mpeg4Plan.arguments.contains(QStringLiteral("mpeg4")));
    const int qIdx = mpeg4Plan.arguments.indexOf(QStringLiteral("-q:v"));
    QVERIFY(qIdx >= 0 && qIdx + 1 < mpeg4Plan.arguments.size());
    QCOMPARE(mpeg4Plan.arguments.at(qIdx + 1), QStringLiteral("4"));
    QVERIFY(mpeg4Plan.arguments.contains(QStringLiteral("yuv420p")));
    QVERIFY(!mpeg4Plan.arguments.contains(QStringLiteral("-preset")));
    QVERIFY(!mpeg4Plan.arguments.contains(QStringLiteral("-tune")));
    QVERIFY(!mpeg4Plan.arguments.contains(QStringLiteral("-crf")));
}


void ExportTests::testSpeechSrtFormattingAndPlanBuilder()
{
    using namespace LibreConnect;

    QVector<TranscriptWord> words = {
        {QStringLiteral("مقاومت"), 0.20, 0.65, false},
        {QStringLiteral("ورودی"), 0.66, 1.10, false},
        {QStringLiteral("کامان"), 1.12, 1.55, false},
        {QStringLiteral("امیتر"), 1.56, 2.00, false},
        {QStringLiteral("مهمه."), 2.02, 2.45, false},
        {QStringLiteral("حالا"), 4.20, 4.60, true},
        {QStringLiteral("مثال"), 4.62, 5.05, false},
        {QStringLiteral("بعدی."), 5.06, 5.50, false}
    };

    const QVector<TranscriptSegment> segs = groupWordsIntoSegments(words);
    QCOMPARE(segs.size(), 2);
    QVERIFY(segs.at(0).text.contains(QStringLiteral("کامان امیتر")));
    QVERIFY(segs.at(1).paragraphStart);

    const QString srt = formatSpeechSrt(words, 10.0);
    QVERIFY(srt.contains(QStringLiteral("1\n00:00:00,200 --> 00:00:02,450")));
    QVERIFY(srt.contains(QStringLiteral("2\n00:00:04,200 --> 00:00:05,500")));

    // Out-of-order words + totalDuration overrun tail clamp must never emit overlapping/duplicate cues
    QVector<TranscriptWord> overrunWords = {
        {QStringLiteral("دیرتر"), 10.60, 10.90, true},
        {QStringLiteral("عادی"), 1.00, 1.80, false},
        {QStringLiteral("اضافی"), 10.20, 10.50, true}
    };
    const QString clampedSrt = formatSpeechSrt(overrunWords, 10.0);
    QVERIFY(clampedSrt.contains(QStringLiteral("1\n00:00:01,000 --> 00:00:10,000")));
    QVERIFY(!clampedSrt.contains(QStringLiteral("2\n00:00:09,900 --> 00:00:10,000")));

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString speechSrtPath = tmpDir.filePath(QStringLiteral("speech.srt"));
    QVERIFY(writeSpeechSrtFile(words, 10.0, speechSrtPath));
    QVERIFY(QFileInfo::exists(speechSrtPath));

    ExportPlanInput planIn;
    planIn.preset = ExportPreset::Telegram;
    planIn.hasScreenshare = true;
    planIn.totalDuration = 10.0;
    planIn.audioSegments = {{QStringLiteral("/tmp/a.flv"), QStringLiteral("a.flv"), false, QDateTime(), 0.0, 10.0}};
    planIn.videoSegments = {{QStringLiteral("/tmp/v.flv"), QStringLiteral("v.flv"), true, QDateTime(), 0.0, 10.0}};
    planIn.srtPath = QStringLiteral("/tmp/chat.srt");
    planIn.speechSrtPath = speechSrtPath;
    planIn.outputPath = QStringLiteral("/tmp/out.mp4");

    const FfmpegPlan plan = buildFfmpegPlan(planIn);
    QVERIFY(plan.arguments.contains(QStringLiteral("title=Chat")));
    QVERIFY(plan.arguments.contains(QStringLiteral("title=Speech")));
    QVERIFY(plan.arguments.contains(QStringLiteral("-metadata:s:s:0")));
    QVERIFY(plan.arguments.contains(QStringLiteral("-metadata:s:s:1")));
}

void ExportTests::testDeckSlideExtractorNativeBookmarksAndMerge()
{
    using namespace LibreConnect;

    WhiteboardExportSnapshot snap;
    ContentInfo pdfInfo;
    pdfInfo.ctId = 1;
    pdfInfo.name = QStringLiteral("Lecture01.pdf");
    pdfInfo.type = QStringLiteral("pdf2swf");
    snap.catalog.insert(1, pdfInfo);
    snap.pdfCtIds.append(1);

    ContentInfo wbInfo;
    wbInfo.ctId = 2;
    wbInfo.name = QStringLiteral("Class Board");
    wbInfo.type = QStringLiteral("whiteboard");
    snap.catalog.insert(2, wbInfo);

    auto addSwitch = [&](double t, int ctId) {
        ContentEvent ev;
        ev.timeSec = t;
        ev.kind = ContentEvent::Kind::SwitchContent;
        ev.ctId = ctId;
        snap.events.push_back(ev);
    };
    auto addPdfPage = [&](double t, int ctId, int pageIdx, const QString &title = QString()) {
        ContentEvent ev;
        ev.timeSec = t;
        ev.kind = ContentEvent::Kind::PdfState;
        ev.ctId = ctId;
        ev.pdfState.valid = true;
        ev.pdfState.pageNum = pageIdx;
        ev.slideTitle = title;
        snap.events.push_back(ev);
    };
    auto addShape = [&](double t, int ctId, int pageIdx) {
        ContentEvent ev;
        ev.timeSec = t;
        ev.kind = ContentEvent::Kind::WbShapeUpsert;
        ev.ctId = ctId;
        ev.pageIdx = pageIdx;
        ev.shapeId = QStringLiteral("s_%1").arg(static_cast<int>(t * 10));
        ev.shape.type = QStringLiteral("rectangle");
        ev.shape.x = 100.0;
        ev.shape.y = 100.0;
        ev.shape.width = 200.0;
        ev.shape.height = 120.0;
        ev.shape.strokeColor = QColor(Qt::red);
        ev.shape.strokeWeight = 4.0;
        snap.events.push_back(ev);
    };

    // Slide 1 (0..15s) with professor ink at 12s
    addSwitch(0.0, 1);
    addPdfPage(0.0, 1, 0, QStringLiteral("Intro"));
    addShape(12.0, 1, 0);
    // Rapid transient flip through Slide 2 (15.0..15.2s, no ink) -> should be filtered out
    addPdfPage(15.0, 1, 1);
    // Slide 3 (15.2..40.0s) with an extra scroll event at 20.0s on the same page -> merged into 1 slide
    addPdfPage(15.2, 1, 2, QStringLiteral("Maxwell Equations"));
    addPdfPage(20.0, 1, 2);
    // Switch to Whiteboard (40.0..60.0s) with drawing at 55.0s
    addSwitch(40.0, 2);
    addShape(55.0, 2, 0);

    const QVector<DeckSlide> native = extractNativeSlides(snap, 60.0);
    QCOMPARE(native.size(), 3);

    // Slide 1 captured right before switching at 15.0s so 12.0s ink is complete
    QCOMPARE(native.at(0).ctId, 1);
    QCOMPARE(native.at(0).pageIndex, 0);
    QVERIFY(native.at(0).captureSec > 14.5 && native.at(0).captureSec < 15.0);
    QVERIFY(native.at(0).title.contains(QStringLiteral("Intro")));
    QVERIFY(!native.at(0).isWhiteboard);

    // Slide 3 merged
    QCOMPARE(native.at(1).ctId, 1);
    QCOMPARE(native.at(1).pageIndex, 2);
    QVERIFY(native.at(1).captureSec > 39.5 && native.at(1).captureSec < 40.0);
    QVERIFY(native.at(1).title.contains(QStringLiteral("Maxwell Equations")));

    // Whiteboard page
    QCOMPARE(native.at(2).ctId, 2);
    QCOMPARE(native.at(2).pageIndex, 0);
    QVERIFY(native.at(2).isWhiteboard);
    QVERIFY(native.at(2).captureSec > 59.0 && native.at(2).captureSec <= 60.0);

    // Bookmarks: unsorted + near-duplicate within 0.25s + empty label
    QVariantList bookmarks;
    bookmarks << QVariantMap{{QStringLiteral("timeSec"), 45.0}, {QStringLiteral("label"), QStringLiteral("نکته امتحانی")}};
    bookmarks << QVariantMap{{QStringLiteral("timeSec"), 14.8}, {QStringLiteral("label"), QStringLiteral("مقدمه مهم")}};
    bookmarks << QVariantMap{{QStringLiteral("timeSec"), 14.9}, {QStringLiteral("label"), QString()}};
    bookmarks << QVariantMap{{QStringLiteral("timeSec"), 5.0}, {QStringLiteral("label"), QString()}};

    const QVector<DeckSlide> bmSlides = extractBookmarkSlides(bookmarks, 60.0, true);
    QCOMPARE(bmSlides.size(), 3);
    QCOMPARE(bmSlides.at(0).captureSec, 5.0);
    QVERIFY(bmSlides.at(0).isScreenshare);
    QVERIFY(!bmSlides.at(0).title.isEmpty());
    QCOMPARE(bmSlides.at(1).captureSec, 14.8);
    QCOMPARE(bmSlides.at(1).title, QStringLiteral("مقدمه مهم"));
    QCOMPARE(bmSlides.at(2).captureSec, 45.0);

    // Merge native + bookmarks: 14.8s is within 1s of Slide 1 capture (14.95s) so it adopts custom title without duplicating
    const QVector<DeckSlide> merged = mergeDeckSlides(native, bmSlides);
    QCOMPARE(merged.size(), 5);
    QCOMPARE(merged.at(0).captureSec, 5.0);
    QCOMPARE(merged.at(1).title, QStringLiteral("مقدمه مهم"));
    QCOMPARE(merged.at(3).captureSec, 45.0);

    // Screenshare segment lookup
    QVector<MediaSegment> segs;
    segs.push_back({QStringLiteral("/tmp/s0.flv"), QStringLiteral("s0.flv"), true, QDateTime(), 10.0, 20.0});
    segs.push_back({QStringLiteral("/tmp/s1.flv"), QStringLiteral("s1.flv"), true, QDateTime(), 35.0, 25.0});

    const auto hit0 = resolveVideoSegmentAt(segs, 15.0);
    QVERIFY(hit0.has_value());
    QCOMPARE(hit0->first, QStringLiteral("/tmp/s0.flv"));
    QCOMPARE(hit0->second, 5.0);

    const auto hit1 = resolveVideoSegmentAt(segs, 40.0);
    QVERIFY(hit1.has_value());
    QCOMPARE(hit1->first, QStringLiteral("/tmp/s1.flv"));
    QCOMPARE(hit1->second, 5.0);

    const auto preStart = resolveVideoSegmentAt(segs, 2.0);
    QVERIFY(preStart.has_value());
    QCOMPARE(preStart->first, QStringLiteral("/tmp/s0.flv"));
    QCOMPARE(preStart->second, 0.0);
}

void ExportTests::testDeckPdfExporterCleanAnnotatedAndScreenshare()
{
    using namespace LibreConnect;

    // 1) Verify WhiteboardRenderer::paintSlidePage distinguishes Clean vs Annotated PDF slides at pixel level
    WhiteboardExportSnapshot snap;
    ContentInfo pdfInfo;
    pdfInfo.ctId = 1;
    pdfInfo.name = QStringLiteral("Slides.pdf");
    pdfInfo.type = QStringLiteral("pdf2swf");
    snap.catalog.insert(1, pdfInfo);
    snap.pdfCtIds.append(1);

    QImage blankSlide(800, 600, QImage::Format_ARGB32);
    blankSlide.fill(Qt::white);
    snap.pdfCachedImages[1].insert(0, blankSlide);
    snap.pdfPageCounts.insert(1, 1);

    ContentEvent swEv;
    swEv.timeSec = 0.0;
    swEv.kind = ContentEvent::Kind::SwitchContent;
    swEv.ctId = 1;
    snap.events.push_back(swEv);

    ContentEvent pgEv;
    pgEv.timeSec = 0.0;
    pgEv.kind = ContentEvent::Kind::PdfState;
    pgEv.ctId = 1;
    pgEv.pdfState.valid = true;
    pgEv.pdfState.pageNum = 0;
    snap.events.push_back(pgEv);

    ContentEvent inkEv;
    inkEv.timeSec = 5.0;
    inkEv.kind = ContentEvent::Kind::WbShapeUpsert;
    inkEv.ctId = 1;
    inkEv.pageIdx = 0;
    inkEv.shapeId = QStringLiteral("ink_1");
    inkEv.shape.type = QStringLiteral("rectangle");
    inkEv.shape.x = 100.0;
    inkEv.shape.y = 100.0;
    inkEv.shape.width = 600.0;
    inkEv.shape.height = 400.0;
    inkEv.shape.hasFill = true;
    inkEv.shape.fillColor = QColor(220, 38, 38);
    inkEv.shape.strokeColor = QColor(220, 38, 38);
    inkEv.shape.strokeWeight = 8.0;
    snap.events.push_back(inkEv);

    WhiteboardEngine wb;
    wb.loadFromExportSnapshot(snap);
    wb.updatePosition(10.0);

    QImage cleanImg(400, 300, QImage::Format_ARGB32);
    {
        QPainter p(&cleanImg);
        WhiteboardRenderer::paintSlidePage(&p, QRectF(0, 0, 400, 300), &wb, false, /*includeAnnotations=*/false);
    }
    QImage annotatedImg(400, 300, QImage::Format_ARGB32);
    {
        QPainter p(&annotatedImg);
        WhiteboardRenderer::paintSlidePage(&p, QRectF(0, 0, 400, 300), &wb, false, /*includeAnnotations=*/true);
    }

    const QColor cleanCenter = cleanImg.pixelColor(200, 150);
    const QColor annotatedCenter = annotatedImg.pixelColor(200, 150);
    QVERIFY2(cleanCenter.red() > 240 && cleanCenter.green() > 240 && cleanCenter.blue() > 240,
             "Clean slide should remain white without professor annotation");
    QVERIFY2(annotatedCenter.red() > 180 && annotatedCenter.green() < 80 && annotatedCenter.blue() < 80,
             "Annotated slide must render professor red ink overlay");

    // 2) End-to-end DeckPdfExporter test with synthetic Type A screenshare ZIP + Bookmarks (if FFmpeg is available)
    const QString ffmpegExe = FfmpegLocator::findFfmpegExecutable();
    if (!ffmpegExe.isEmpty()) {
        QTemporaryDir tmpDir;
        QVERIFY(tmpDir.isValid());

        const QString flvPath = tmpDir.filePath(QStringLiteral("screenshare_0_1.flv"));
        QProcess mkFlv;
        mkFlv.start(ffmpegExe, {
            QStringLiteral("-y"),
            QStringLiteral("-hide_banner"),
            QStringLiteral("-loglevel"), QStringLiteral("error"),
            QStringLiteral("-f"), QStringLiteral("lavfi"),
            QStringLiteral("-i"), QStringLiteral("color=c=blue:s=320x180:d=4:r=5"),
            QStringLiteral("-c:v"), QStringLiteral("flv1"),
            flvPath
        });
        QVERIFY(mkFlv.waitForFinished(15000));
        QCOMPARE(mkFlv.exitCode(), 0);

        QFile flvFile(flvPath);
        QVERIFY(flvFile.open(QIODevice::ReadOnly));
        const QByteArray flvBytes = flvFile.readAll();
        QVERIFY(!flvBytes.isEmpty());

        const QByteArray indexStreamXml = QByteArrayLiteral(
            "<root><Message time=\"0\" type=\"string\"><String><![CDATA[screenshare_0_1.flv]]></String></Message>"
            "<Message time=\"4000\" type=\"string\"><String><![CDATA[done]]></String></Message></root>");

        const QByteArray zipBytes = LibreConnectTest::makeStoredZip({
            {QByteArrayLiteral("indexstream.xml"), indexStreamXml},
            {QByteArrayLiteral("screenshare_0_1.flv"), flvBytes}
        });
        const QString zipPath = tmpDir.filePath(QStringLiteral("جلسه_اسکرین.zip"));
        {
            QFile zf(zipPath);
            QVERIFY(zf.open(QIODevice::WriteOnly));
            QCOMPARE(zf.write(zipBytes), zipBytes.size());
        }

        TimelineEngine engine;
        engine.openZip(zipPath);
        QTRY_VERIFY_WITH_TIMEOUT(engine.loaded(), 10000);
        QVERIFY(engine.hasScreenshare());

        AppSettings settings;
        DeckPdfExporter emptyExporter;
        QSignalSpy emptyFailSpy(&emptyExporter, &DeckPdfExporter::exportFailed);
        const QString missingOutPdf = tmpDir.filePath(QStringLiteral("empty_fail.pdf"));
        emptyExporter.startExport(&engine, &settings, missingOutPdf, QStringLiteral("bookmarks"), true, true, false);
        QCOMPARE(emptyFailSpy.count(), 1);
        QVERIFY(!emptyExporter.errorMessage().isEmpty());
        QVERIFY(!QFileInfo::exists(missingOutPdf));

        settings.addBookmark(zipPath, 0.5, QStringLiteral("اسلاید اول"));
        settings.addBookmark(zipPath, 3.0, QStringLiteral("اسلاید دوم"));

        DeckPdfExporter exporter;
        QCOMPARE(exporter.countAvailableSlides(&engine, &settings, QStringLiteral("bookmarks")), 2);

        const QString outPdf = tmpDir.filePath(QStringLiteral("خروجی_اسلایدها.pdf"));
        QSignalSpy finishedSpy(&exporter, &DeckPdfExporter::exportFinished);
        QSignalSpy failedSpy(&exporter, &DeckPdfExporter::exportFailed);

        exporter.startExport(&engine, &settings, outPdf, QStringLiteral("bookmarks"), true, true, false);
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == 1 || failedSpy.count() == 1, 15000);
        QVERIFY2(failedSpy.isEmpty(), qPrintable(exporter.errorMessage()));
        QCOMPARE(finishedSpy.count(), 1);
        QCOMPARE(exporter.exportedSlideCount(), 2);
        QVERIFY(exporter.completed());

        QFile pdfFile(outPdf);
        QVERIFY(pdfFile.open(QIODevice::ReadOnly));
        const QByteArray pdfBytes = pdfFile.readAll();
        QVERIFY(pdfBytes.startsWith("%PDF-"));
        QVERIFY(pdfBytes.size() > 1000);
#ifdef LIBRECONNECT_HAS_QTPDF
        QPdfDocument pdfDoc;
        QCOMPARE(pdfDoc.load(outPdf), QPdfDocument::Error::None);
        QCOMPARE(pdfDoc.pageCount(), 2);
        const QSizeF pagePts = pdfDoc.pagePointSize(0);
        QVERIFY2(pagePts.width() > pagePts.height(),
                 qPrintable(QStringLiteral("Expected widescreen PDF page, got %1x%2").arg(pagePts.width()).arg(pagePts.height())));
        const double aspect = pagePts.width() / std::max(1.0, pagePts.height());
        QVERIFY2(std::abs(aspect - (16.0 / 9.0)) < 0.05,
                 qPrintable(QStringLiteral("Expected ~16:9 aspect ratio, got %1").arg(aspect)));
#endif

        // 3) Companion slide-aligned Markdown Study Pack exported alongside PDF
        TranscriptModel transcriptModel;
        transcriptModel.setWords({
            {QStringLiteral("First"), 0.6, 1.2, true},
            {QStringLiteral("slide"), 1.2, 1.8, false},
            {QStringLiteral("Second"), 3.2, 3.7, true},
            {QStringLiteral("slide"), 3.7, 4.1, false},
        });
        const QString outStudyPdf = tmpDir.filePath(QStringLiteral("session_slides.pdf"));
        finishedSpy.clear();
        failedSpy.clear();
        exporter.startExport(
            &engine, &settings, outStudyPdf, QStringLiteral("bookmarks"),
            true, true, false,
            QStringLiteral("balanced"), true, -1.0, -1.0, -1, QRectF(0.0, 0.0, 1.0, 1.0),
            QStringLiteral("original"), false, true,
            &transcriptModel, true, true, true, QStringLiteral("en"));
        QTRY_VERIFY_WITH_TIMEOUT(finishedSpy.count() == 1 || failedSpy.count() == 1, 15000);
        QVERIFY2(failedSpy.isEmpty(), qPrintable(exporter.errorMessage()));
        QCOMPARE(finishedSpy.count(), 1);
        QVERIFY(!exporter.lastExportedStudyPath().isEmpty());
        QVERIFY(QFileInfo::exists(exporter.lastExportedStudyPath()));
        QCOMPARE(exporter.slidesForStudyAlignment(zipPath).size(), 2);
        QVERIFY(exporter.slidesForStudyAlignment(QStringLiteral("/nonexistent/other.zip")).isEmpty());

        QFile mdFile(exporter.lastExportedStudyPath());
        QVERIFY(mdFile.open(QIODevice::ReadOnly | QIODevice::Text));
        const QString mdText = QString::fromUtf8(mdFile.readAll());
        QVERIFY(mdText.contains(QStringLiteral("`session_slides.pdf`")));
        QVERIFY(mdText.contains(QStringLiteral("## Slide Index")));
        QVERIFY(mdText.contains(QStringLiteral("First slide")));
        QVERIFY(mdText.contains(QStringLiteral("Second slide")));

        const QString promptEn = transcriptModel.buildAiPrompt(
            QStringLiteral("notes"), &engine, true, true, QStringLiteral("en"), &settings, &exporter, true);
        QVERIFY(promptEn.contains(QStringLiteral("session_slides.pdf")));
        QVERIFY(promptEn.contains(QStringLiteral("## Slide 1")));
        QVERIFY(promptEn.contains(QStringLiteral("## Slide 2")));
    }
}


void ExportTests::testScreenshareSlideDetectorAlgorithm()
{
    using namespace LibreConnect;

    constexpr int W = 160;
    constexpr int H = 90;

    auto makeCanvas = [&](std::uint8_t bg) {
        return std::vector<std::uint8_t>(static_cast<std::size_t>(W * H), bg);
    };

    auto fillRect = [&](std::vector<std::uint8_t> &pix, int x0, int y0, int rw, int rh, std::uint8_t val) {
        for (int y = std::max(0, y0); y < std::min(H, y0 + rh); ++y) {
            for (int x = std::max(0, x0); x < std::min(W, x0 + rw); ++x) {
                pix[static_cast<std::size_t>(y * W + x)] = val;
            }
        }
    };

    auto makeSlide = [&](int variant) {
        std::vector<std::uint8_t> pix;
        if (variant == 1) {
            // Light slide with top dark header and 3 horizontal bullet bars on left
            pix = makeCanvas(240);
            fillRect(pix, 0, 0, W, 18, 35);
            fillRect(pix, 12, 28, 90, 8, 50);
            fillRect(pix, 12, 44, 110, 8, 55);
            fillRect(pix, 12, 60, 80, 8, 60);
        } else if (variant == 2) {
            // Dark-left / light-right two-column diagram slide
            pix = makeCanvas(220);
            fillRect(pix, 0, 0, 72, H, 30);
            fillRect(pix, 82, 14, 64, 28, 45);
            fillRect(pix, 82, 52, 64, 24, 90);
        } else if (variant == 3) {
            // Dark theme code/terminal slide with bright bottom band
            pix = makeCanvas(25);
            fillRect(pix, 10, 12, 130, 10, 210);
            fillRect(pix, 10, 30, 95, 8, 180);
            fillRect(pix, 10, 46, 115, 8, 170);
            fillRect(pix, 0, 68, W, 22, 235);
        } else {
            // Alt-Tab flash (completely different mid-gray window)
            pix = makeCanvas(120);
            fillRect(pix, 20, 10, 120, 70, 20);
        }
        return pix;
    };

    auto addMovingWebcamPip = [&](std::vector<std::uint8_t> &pix, int tick) {
        // 36x24 corner webcam (~6% of screen, <= 4 blocks out of 48) changing every second
        const std::uint8_t base = static_cast<std::uint8_t>((tick * 53) % 240);
        fillRect(pix, W - 36, H - 24, 36, 24, base);
        fillRect(pix, W - 28, H - 18, 18, 12, static_cast<std::uint8_t>(255 - base));
    };

    auto addProfessorInk = [&](std::vector<std::uint8_t> &pix, int strokeLevel) {
        // Gradual handwriting strokes added to Slide 1 without replacing the slide
        if (strokeLevel >= 1) {
            fillRect(pix, 106, 28, 22, 3, 20);
            fillRect(pix, 106, 34, 18, 3, 20);
        }
        if (strokeLevel >= 2) {
            fillRect(pix, 100, 56, 28, 3, 15);
            fillRect(pix, 100, 62, 24, 3, 15);
            fillRect(pix, 100, 68, 26, 3, 15);
        }
    };

    // Build a 32-second synthetic lecture at 1 fps:
    // t=0..7:   Slide 1 with moving webcam PiP + gradual ink at t=4,6 (must NOT split, capture near t=7)
    // t=8..14:  Slide 2 with moving webcam PiP + 1-second Alt-Tab flash at t=11 (must NOT split!)
    // t=15..16: Smooth scroll transition from Slide 2 -> Slide 3
    // t=17..22: Slide 3 with moving webcam PiP
    // t=23..26: Revisit Slide 1 with NO new ink (deduplicated)
    // t=27..31: Revisit Slide 1 with HEAVY new ink (deduplicated, upgrades Slide 1 captureSec!)
    QVector<GrayFrame> frames;
    for (int t = 0; t <= 31; ++t) {
        std::vector<std::uint8_t> pix;
        if (t <= 7) {
            pix = makeSlide(1);
            if (t >= 4) {
                addProfessorInk(pix, 1);
            }
            addMovingWebcamPip(pix, t);
        } else if (t <= 14) {
            if (t == 11) {
                pix = makeSlide(4); // 1-second Alt-Tab flash
            } else {
                pix = makeSlide(2);
                addMovingWebcamPip(pix, t);
            }
        } else if (t == 15 || t == 16) {
            // Smooth blend / scroll transition between Slide 2 and Slide 3
            auto s2 = makeSlide(2);
            auto s3 = makeSlide(3);
            const double alpha = (t == 15) ? 0.35 : 0.70;
            pix.resize(static_cast<std::size_t>(W * H));
            for (std::size_t i = 0; i < pix.size(); ++i) {
                pix[i] = static_cast<std::uint8_t>(std::round((1.0 - alpha) * s2[i] + alpha * s3[i]));
            }
        } else if (t <= 22) {
            pix = makeSlide(3);
            addMovingWebcamPip(pix, t);
        } else if (t <= 26) {
            pix = makeSlide(1);
            addProfessorInk(pix, 1);
            addMovingWebcamPip(pix, t);
        } else {
            pix = makeSlide(1);
            addProfessorInk(pix, 2);
            // Add crisp margin underline strokes (2 blocks) so edge density clearly increases (>1.08x)
            fillRect(pix, 102, 42, 24, 2, 15);
            fillRect(pix, 102, 47, 24, 2, 15);
            addMovingWebcamPip(pix, t);
        }
        frames.push_back(buildGrayFrame(static_cast<double>(t), W, H, std::move(pix)));
    }

    // 1) Balanced with deduplication ON -> exactly 3 unique slides, sorted chronologically with sequential titles
    const ScreenshareDetectConfig cfgDedup = makeScreenshareDetectConfig(ScreenshareSensitivity::Balanced, true, 32.0);
    const QVector<DetectedSlideCandidate> dedupSlides = detectSlidesFromGrayFrames(frames, 32.0, cfgDedup);
    QCOMPARE(dedupSlides.size(), 3);
    QVERIFY2(dedupSlides.at(0).slide.captureSec >= 12.0 && dedupSlides.at(0).slide.captureSec <= 14.0,
             qPrintable(QStringLiteral("Expected first chronological slide (12..14s), got %1").arg(dedupSlides.at(0).slide.captureSec)));
    QVERIFY2(dedupSlides.at(1).slide.captureSec >= 20.0 && dedupSlides.at(1).slide.captureSec <= 22.0,
             qPrintable(QStringLiteral("Expected second chronological slide (20..22s), got %1").arg(dedupSlides.at(1).slide.captureSec)));
    QVERIFY2(dedupSlides.at(2).slide.captureSec >= 27.0,
             qPrintable(QStringLiteral("Expected upgraded annotated revisit (>=27s) sorted last, got %1").arg(dedupSlides.at(2).slide.captureSec)));
    QVERIFY(dedupSlides.at(0).slide.captureSec < dedupSlides.at(1).slide.captureSec);
    QVERIFY(dedupSlides.at(1).slide.captureSec < dedupSlides.at(2).slide.captureSec);
    QVERIFY(dedupSlides.at(0).slide.startSec <= dedupSlides.at(1).slide.startSec);
    QVERIFY(dedupSlides.at(1).slide.startSec <= dedupSlides.at(2).slide.startSec);
    QVERIFY(dedupSlides.at(0).slide.title.endsWith(QStringLiteral("1")));
    QVERIFY(dedupSlides.at(1).slide.title.endsWith(QStringLiteral("2")));
    QVERIFY(dedupSlides.at(2).slide.title.endsWith(QStringLiteral("3")));

    // 1b) Small vertical PDF scroll merging + custom calibration overrides
    auto makeScrolledPdfFrame = [&](int shiftY) {
        auto pix = makeCanvas(245);
        // Simulate static browser gray margins + top toolbar
        fillRect(pix, 0, 0, W, 12, 210);
        fillRect(pix, 0, 12, 24, H - 12, 225);
        fillRect(pix, W - 24, 12, 24, H - 12, 225);
        // Draw 8 horizontal handwritten text rows inside the central white page shifted by shiftY
        for (int line = 0; line < 8; ++line) {
            const int y = 16 + line * 9 - shiftY;
            if (y >= 13 && y + 3 < H - 4) {
                fillRect(pix, 30, y, 96, 3, 30);
            }
        }
        return pix;
    };
    QVector<GrayFrame> scrollFrames;
    for (int t = 0; t < 4; ++t) {
        scrollFrames.push_back(buildGrayFrame(static_cast<double>(t), W, H, makeScrolledPdfFrame(0)));
    }
    for (int t = 4; t < 8; ++t) {
        scrollFrames.push_back(buildGrayFrame(static_cast<double>(t), W, H, makeScrolledPdfFrame(5)));
    }
    const ScreenshareDetectConfig cfgMergeOn = makeScreenshareDetectConfig(
        ScreenshareSensitivity::Balanced, true, 8.0, 0.14, 1.5, 1);
    const ScreenshareDetectConfig cfgMergeOff = makeScreenshareDetectConfig(
        ScreenshareSensitivity::Balanced, true, 8.0, 0.14, 1.5, 0);
    QVERIFY(qAbs(cfgMergeOn.changedBlockRatioThreshold - 0.14) < 0.0001);
    QVERIFY(qAbs(cfgMergeOn.minSlideDurationSec - 1.5) < 0.0001);
    QCOMPARE(detectSlidesFromGrayFrames(scrollFrames, 8.0, cfgMergeOn).size(), 1);
    QCOMPARE(detectSlidesFromGrayFrames(scrollFrames, 8.0, cfgMergeOff).size(), 2);

    // 1c) Cropped continuous-scroll PDF: 20px (~22%) wheel scroll merges, while cumulative downward
    // scrolling across >50% of frame height stays split thanks to anchor-preserving merge.
    auto makeCroppedLongPdfFrame = [&](int shiftY) {
        auto pix = makeCanvas(245);
        // Distinct non-periodic formula/diagram bands along a tall virtual page (0..180px).
        struct Band { int y; int x; int w; int h; std::uint8_t val; };
        const Band bands[] = {
            {  6,  14,  88, 5, 25 },
            { 16,  24, 112, 4, 30 },
            { 28,  18,  60, 8, 20 },
            { 42,  40, 100, 5, 35 },
            { 54,  12, 128, 4, 25 },
            { 66,  32,  76, 7, 20 },
            { 80,  16, 118, 5, 30 },
            { 94,  48,  84, 6, 25 },
            {108,  14, 130, 5, 20 },
            {122,  26,  70, 8, 35 },
            {136,  18, 116, 5, 25 },
            {150,  36,  92, 6, 30 }
        };
        for (const Band &b : bands) {
            const int y = b.y - shiftY;
            if (y + b.h > 0 && y < H) {
                fillRect(pix, b.x, y, b.w, b.h, b.val);
            }
        }
        return pix;
    };

    QVector<GrayFrame> wheelNotchFrames;
    for (int t = 0; t < 4; ++t) {
        wheelNotchFrames.push_back(buildGrayFrame(static_cast<double>(t), W, H, makeCroppedLongPdfFrame(0)));
    }
    for (int t = 4; t < 8; ++t) {
        wheelNotchFrames.push_back(buildGrayFrame(static_cast<double>(t), W, H, makeCroppedLongPdfFrame(20)));
    }
    const ScreenshareDetectConfig cfgBalancedMerge = makeScreenshareDetectConfig(
        ScreenshareSensitivity::Balanced, true, 8.0, 0.14, 1.5, 1);
    const ScreenshareDetectConfig cfgBalancedNoMerge = makeScreenshareDetectConfig(
        ScreenshareSensitivity::Balanced, true, 8.0, 0.14, 1.5, 0);
    QCOMPARE(detectSlidesFromGrayFrames(wheelNotchFrames, 8.0, cfgBalancedMerge).size(), 1);
    QCOMPARE(detectSlidesFromGrayFrames(wheelNotchFrames, 8.0, cfgBalancedNoMerge).size(), 2);

    // Continuous 5-step downward scroll (0, 14, 28, 42, 56 px): anchor-preserving merge keeps
    // multiple distinct slides (anchor 0 absorbs 14, anchor 28 absorbs 42, anchor 56 starts slide 3).
    QVector<GrayFrame> continuousScrollFrames;
    const int scrollSteps[] = { 0, 14, 28, 42, 56 };
    for (int s = 0; s < 5; ++s) {
        for (int k = 0; k < 4; ++k) {
            const double t = static_cast<double>(s * 4 + k);
            continuousScrollFrames.push_back(buildGrayFrame(t, W, H, makeCroppedLongPdfFrame(scrollSteps[s])));
        }
    }
    const ScreenshareDetectConfig cfgContinuous = makeScreenshareDetectConfig(
        ScreenshareSensitivity::Balanced, true, 20.0, 0.14, 1.5, 1);
    const QVector<DetectedSlideCandidate> continuousSlides =
        detectSlidesFromGrayFrames(continuousScrollFrames, 20.0, cfgContinuous);
    QVERIFY2(continuousSlides.size() >= 2 && continuousSlides.size() <= 3,
             qPrintable(QStringLiteral("Expected 2-3 slides for 56px continuous scroll, got %1")
                            .arg(continuousSlides.size())));
    QVERIFY2(continuousSlides.at(0).slide.captureSec <= 3.5,
             qPrintable(QStringLiteral("Anchor slide should keep its initial captureSec (<=3.5s) instead of drifting, got %1")
                            .arg(continuousSlides.at(0).slide.captureSec)));

    // 2) Deduplication OFF -> revisit is preserved as a 4th slide
    const ScreenshareDetectConfig cfgNoDedup = makeScreenshareDetectConfig(ScreenshareSensitivity::Balanced, false, 32.0);
    const QVector<DetectedSlideCandidate> noDedupSlides = detectSlidesFromGrayFrames(frames, 32.0, cfgNoDedup);
    QVERIFY2(noDedupSlides.size() >= 4,
             qPrintable(QStringLiteral("Expected >=4 slides with deduplication disabled, got %1").arg(noDedupSlides.size())));
}

void ExportTests::testScreenshareSlideDetectorFfmpegAndPdfEndToEnd()
{
    using namespace LibreConnect;

    const QString ffmpegExe = FfmpegLocator::findFfmpegExecutable();
    if (ffmpegExe.isEmpty()) {
        QSKIP("FFmpeg not available on PATH; skipping screenshare FFmpeg end-to-end test.");
    }

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    // Generate a real 12-second 3-slide synthetic FLV (4s each with visually distinct layouts)
    const QString flvPath = tmpDir.filePath(QStringLiteral("screenshare_0_1.flv"));
    QProcess mkFlv;
    mkFlv.start(ffmpegExe, {
        QStringLiteral("-y"),
        QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"), QStringLiteral("error"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("color=c=white:s=320x180:d=4:r=5,drawbox=x=0:y=0:w=320:h=36:color=navy:t=fill,drawbox=x=24:y=60:w=180:h=16:color=black:t=fill"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("color=c=black:s=320x180:d=4:r=5,drawbox=x=160:y=0:w=160:h=180:color=white:t=fill,drawbox=x=20:y=40:w=120:h=80:color=yellow:t=fill"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("color=c=0x1e293b:s=320x180:d=4:r=5,drawbox=x=0:y=130:w=320:h=50:color=white:t=fill,drawbox=x=30:y=20:w=260:h=24:color=cyan:t=fill"),
        QStringLiteral("-filter_complex"), QStringLiteral("[0:v][1:v][2:v]concat=n=3:v=1:a=0[v]"),
        QStringLiteral("-map"), QStringLiteral("[v]"),
        QStringLiteral("-c:v"), QStringLiteral("flv1"),
        flvPath
    });
    QVERIFY(mkFlv.waitForFinished(20000));
    QCOMPARE(mkFlv.exitCode(), 0);

    QFile flvFile(flvPath);
    QVERIFY(flvFile.open(QIODevice::ReadOnly));
    const QByteArray flvBytes = flvFile.readAll();
    QVERIFY(!flvBytes.isEmpty());

    const QByteArray indexStreamXml = QByteArrayLiteral(
        "<root><Message time=\"0\" type=\"string\"><String><![CDATA[screenshare_0_1.flv]]></String></Message>"
        "<Message time=\"12000\" type=\"string\"><String><![CDATA[done]]></String></Message></root>");

    const QByteArray zipBytes = LibreConnectTest::makeStoredZip({
        {QByteArrayLiteral("indexstream.xml"), indexStreamXml},
        {QByteArrayLiteral("screenshare_0_1.flv"), flvBytes}
    });
    const QString zipPath = tmpDir.filePath(QStringLiteral("جلسه_اسلاید_خودکار.zip"));
    {
        QFile zf(zipPath);
        QVERIFY(zf.open(QIODevice::WriteOnly));
        QCOMPARE(zf.write(zipBytes), zipBytes.size());
    }

    TimelineEngine engine;
    engine.openZip(zipPath);
    QTRY_VERIFY_WITH_TIMEOUT(engine.loaded(), 10000);
    QVERIFY(engine.hasScreenshare());

    AppSettings settings;
    DeckPdfExporter exporter;

    // 1) Scan screenshare slides & verify preview thumbnails
    QSignalSpy scanFinishedSpy(&exporter, &DeckPdfExporter::scanFinished);
    QSignalSpy scanFailedSpy(&exporter, &DeckPdfExporter::scanFailed);
    exporter.scanScreenshareSlides(&engine, QStringLiteral("balanced"), true);
    QTRY_VERIFY_WITH_TIMEOUT(scanFinishedSpy.count() == 1 || scanFailedSpy.count() == 1, 20000);
    QVERIFY2(scanFailedSpy.isEmpty(), qPrintable(exporter.scanErrorMessage()));
    QCOMPARE(scanFinishedSpy.count(), 1);

    const QVariantList detected = exporter.detectedSlides();
    QCOMPARE(detected.size(), 3);
    QCOMPARE(exporter.selectedDetectedSlideCount(), 3);
    QCOMPARE(exporter.countAvailableSlides(&engine, &settings, QStringLiteral("auto")), 3);

    for (const QVariant &v : detected) {
        const QVariantMap row = v.toMap();
        const QString thumbLocal = exporter.urlToLocalPath(row.value(QStringLiteral("thumbnailUrl")).toString());
        QVERIFY2(QFileInfo::exists(thumbLocal), qPrintable(QStringLiteral("Missing thumbnail: %1").arg(thumbLocal)));
        QImage img(thumbLocal);
        QVERIFY(!img.isNull());
        QVERIFY(img.width() > 0 && img.width() <= 320);
    }

    // 2) Uncheck Slide #2 -> export only 2 selected slides to PDF
    exporter.toggleDetectedSlide(1);
    QCOMPARE(exporter.selectedDetectedSlideCount(), 2);
    QCOMPARE(exporter.countAvailableSlides(&engine, &settings, QStringLiteral("auto")), 2);

    const QString selectedPdf = tmpDir.filePath(QStringLiteral("خروجی_انتخابی.pdf"));
    QSignalSpy exportFinishedSpy(&exporter, &DeckPdfExporter::exportFinished);
    QSignalSpy exportFailedSpy(&exporter, &DeckPdfExporter::exportFailed);
    exporter.startExport(&engine, &settings, selectedPdf, QStringLiteral("auto"), true, true, false, QStringLiteral("balanced"), true);
    QTRY_VERIFY_WITH_TIMEOUT(exportFinishedSpy.count() == 1 || exportFailedSpy.count() == 1, 20000);
    QVERIFY2(exportFailedSpy.isEmpty(), qPrintable(exporter.errorMessage()));
    QCOMPARE(exportFinishedSpy.count(), 1);
    QCOMPARE(exporter.exportedSlideCount(), 2);
#ifdef LIBRECONNECT_HAS_QTPDF
    {
        QPdfDocument pdfDoc;
        QCOMPARE(pdfDoc.load(selectedPdf), QPdfDocument::Error::None);
        QCOMPARE(pdfDoc.pageCount(), 2);
    }
#endif

    // 2b) Deselecting all slides must fail cleanly without creating an empty PDF
    exporter.setAllDetectedSlidesSelected(false);
    QCOMPARE(exporter.selectedDetectedSlideCount(), 0);
    {
        const QString zeroPdf = tmpDir.filePath(QStringLiteral("empty_selected.pdf"));
        QSignalSpy zeroFailSpy(&exporter, &DeckPdfExporter::exportFailed);
        exporter.startExport(&engine, &settings, zeroPdf, QStringLiteral("auto"), true, true, false, QStringLiteral("balanced"), true);
        QCOMPARE(zeroFailSpy.count(), 1);
        QVERIFY(!QFileInfo::exists(zeroPdf));
    }

    // 3) Clear scan cache & run one-click direct export (auto-detect inside worker) -> 3-page PDF
    exporter.clearDetectedSlides();
    QCOMPARE(exporter.detectedSlides().size(), 0);
    const QString directPdf = tmpDir.filePath(QStringLiteral("خروجی_مستقیم.pdf"));
    exportFinishedSpy.clear();
    exportFailedSpy.clear();
    exporter.startExport(&engine, &settings, directPdf, QStringLiteral("auto"), true, true, false, QStringLiteral("balanced"), true);
    QTRY_VERIFY_WITH_TIMEOUT(exportFinishedSpy.count() == 1 || exportFailedSpy.count() == 1, 20000);
    QVERIFY2(exportFailedSpy.isEmpty(), qPrintable(exporter.errorMessage()));
    QCOMPARE(exportFinishedSpy.count(), 1);
    QCOMPARE(exporter.exportedSlideCount(), 3);
#ifdef LIBRECONNECT_HAS_QTPDF
    {
        QPdfDocument pdfDoc;
        QCOMPARE(pdfDoc.load(directPdf), QPdfDocument::Error::None);
        QCOMPARE(pdfDoc.pageCount(), 3);
    }
#endif
}

void ExportTests::testScreenshareCropRegionAndAdaptivePdf()
{
    using namespace LibreConnect;

    // 1) Normalization & boundary invariants
    QVERIFY(!hasActiveCropRect(QRectF()));
    QVERIFY(!hasActiveCropRect(QRectF(0.0, 0.0, 1.0, 1.0)));
    QVERIFY(!hasActiveCropRect(QRectF(0.0005, 0.0005, 0.9995, 0.9995)));
    QVERIFY(hasActiveCropRect(QRectF(0.15, 0.12, 0.65, 0.80)));

    const QRectF clampedTiny = normalizeCropRect(QRectF(0.95, 0.95, 0.01, 0.01));
    QVERIFY(clampedTiny.width() >= 0.0999 && clampedTiny.height() >= 0.0999);
    QVERIFY(clampedTiny.right() <= 1.0001 && clampedTiny.bottom() <= 1.0001);

    // 2) Exact pixel crop on QImage
    QImage sample(200, 100, QImage::Format_RGB32);
    sample.fill(Qt::black);
    for (int y = 20; y < 80; ++y) {
        for (int x = 40; x < 160; ++x) {
            sample.setPixelColor(x, y, QColor(0x22, 0x88, 0xee));
        }
    }
    const QImage cropped = DeckPdfExporter::applyNormalizedCrop(sample, QRectF(0.20, 0.20, 0.60, 0.60));
    QCOMPARE(cropped.width(), 120);
    QCOMPARE(cropped.height(), 60);
    QCOMPARE(cropped.pixelColor(60, 30), QColor(0x22, 0x88, 0xee));
    QCOMPARE(cropped.pixelColor(0, 0), QColor(0x22, 0x88, 0xee));

    const QString ffmpegExe = FfmpegLocator::findFfmpegExecutable();
    if (ffmpegExe.isEmpty()) {
        QSKIP("FFmpeg not available on PATH; skipping FFmpeg crop preview and PDF integration test.");
    }

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    // Build an 8s 320x180 video: top/center slide is static white with blue title, while bottom 20% flashes heavily between 4s-8s.
    // Cropping to top 75% (h=0.75) must ignore the flashing bottom taskbar and detect 1 slide; full-frame detects 2.
    const QString flvPath = tmpDir.filePath(QStringLiteral("screenshare_0_1.flv"));
    QProcess mkFlv;
    mkFlv.start(ffmpegExe, {
        QStringLiteral("-y"),
        QStringLiteral("-hide_banner"),
        QStringLiteral("-loglevel"), QStringLiteral("error"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("color=c=white:s=320x180:d=4:r=5,drawbox=x=40:y=20:w=240:h=80:color=navy:t=fill,drawbox=x=0:y=144:w=320:h=36:color=black:t=fill"),
        QStringLiteral("-f"), QStringLiteral("lavfi"),
        QStringLiteral("-i"), QStringLiteral("color=c=white:s=320x180:d=4:r=5,drawbox=x=40:y=20:w=240:h=80:color=navy:t=fill,drawbox=x=0:y=144:w=320:h=36:color=yellow:t=fill"),
        QStringLiteral("-filter_complex"), QStringLiteral("[0:v][1:v]concat=n=2:v=1:a=0[v]"),
        QStringLiteral("-map"), QStringLiteral("[v]"),
        QStringLiteral("-c:v"), QStringLiteral("flv1"),
        flvPath
    });
    QVERIFY(mkFlv.waitForFinished(20000));
    QCOMPARE(mkFlv.exitCode(), 0);

    QFile flvFile(flvPath);
    QVERIFY(flvFile.open(QIODevice::ReadOnly));
    const QByteArray flvBytes = flvFile.readAll();

    const QByteArray indexStreamXml = QByteArrayLiteral(
        "<root><Message time=\"0\" type=\"string\"><String><![CDATA[screenshare_0_1.flv]]></String></Message>"
        "<Message time=\"8000\" type=\"string\"><String><![CDATA[done]]></String></Message></root>");

    const QByteArray zipBytes = LibreConnectTest::makeStoredZip({
        {QByteArrayLiteral("indexstream.xml"), indexStreamXml},
        {QByteArrayLiteral("screenshare_0_1.flv"), flvBytes}
    });
    const QString zipPath = tmpDir.filePath(QStringLiteral("crop_test.zip"));
    {
        QFile zf(zipPath);
        QVERIFY(zf.open(QIODevice::WriteOnly));
        QCOMPARE(zf.write(zipBytes), zipBytes.size());
    }

    TimelineEngine engine;
    engine.openZip(zipPath);
    QTRY_VERIFY_WITH_TIMEOUT(engine.loaded(), 10000);

    AppSettings settings;
    DeckPdfExporter exporter;

    // 3) Sample frame extraction for the interactive crop picker
    QSignalSpy previewSpy(&exporter, &DeckPdfExporter::cropPreviewChanged);
    exporter.loadCropPreviewFrame(&engine, 2.0);
    QTRY_VERIFY_WITH_TIMEOUT(!exporter.cropPreviewLoading() && !exporter.cropPreviewUrl().isEmpty(), 15000);
    QVERIFY2(exporter.cropPreviewError().isEmpty(), qPrintable(exporter.cropPreviewError()));
    const QString previewLocal = exporter.urlToLocalPath(exporter.cropPreviewUrl());
    QVERIFY(QFileInfo::exists(previewLocal));
    QVERIFY(!QImage(previewLocal).isNull());

    // 4) Cropped scan ignores bottom taskbar flash -> 1 slide, and thumbnail is cropped
    const QRectF cropRect(0.10, 0.05, 0.80, 0.72);
    QSignalSpy scanDoneSpy(&exporter, &DeckPdfExporter::scanFinished);
    QSignalSpy scanFailSpy(&exporter, &DeckPdfExporter::scanFailed);
    exporter.scanScreenshareSlides(&engine, QStringLiteral("sensitive"), true, -1.0, -1.0, -1, cropRect);
    QTRY_VERIFY_WITH_TIMEOUT(scanDoneSpy.count() == 1 || scanFailSpy.count() == 1, 20000);
    QVERIFY2(scanFailSpy.isEmpty(), qPrintable(exporter.scanErrorMessage()));
    QCOMPARE(exporter.detectedSlides().size(), 1);

    // 5) Export cropped PDF -> valid 1-page PDF
    const QString croppedPdf = tmpDir.filePath(QStringLiteral("cropped_slides.pdf"));
    QSignalSpy expDoneSpy(&exporter, &DeckPdfExporter::exportFinished);
    QSignalSpy expFailSpy(&exporter, &DeckPdfExporter::exportFailed);
    exporter.startExport(&engine, &settings, croppedPdf, QStringLiteral("auto"),
                         true, true, false, QStringLiteral("sensitive"), true, -1.0, -1.0, -1, cropRect,
                         QStringLiteral("crisp"), true, true);
    QTRY_VERIFY_WITH_TIMEOUT(expDoneSpy.count() == 1 || expFailSpy.count() == 1, 20000);
    QVERIFY2(expFailSpy.isEmpty(), qPrintable(exporter.errorMessage()));
    QCOMPARE(exporter.exportedSlideCount(), 1);
#ifdef LIBRECONNECT_HAS_QTPDF
    {
        QPdfDocument pdfDoc;
        QCOMPARE(pdfDoc.load(croppedPdf), QPdfDocument::Error::None);
        QCOMPARE(pdfDoc.pageCount(), 1);
    }
#endif
}

void ExportTests::testSlidePostProcessorNonContentFilter()
{
    using namespace LibreConnect;

    // 1) Pure blank white and pure blank dark canvases are non-content
    QImage blankWhite(640, 360, QImage::Format_RGB32);
    blankWhite.fill(QColor(250, 250, 250));
    QVERIFY(isLikelyNonContentFrame(blankWhite));

    QImage blankDark(640, 360, QImage::Format_RGB32);
    blankDark.fill(QColor(18, 22, 28));
    QVERIFY(isLikelyNonContentFrame(blankDark));

    // 2) Adobe Connect "Your screen is being shared / Stop Sharing" mid-gray canvas
    //    WITH a dense right-side Attendees/Chat sidebar must still be detected as non-content
    QImage stopSharing(640, 360, QImage::Format_RGB32);
    stopSharing.fill(QColor(138, 138, 138));
    {
        QPainter painter(&stopSharing);
        painter.fillRect(QRect(175, 145, 110, 24), QColor(36, 36, 36));
        painter.setPen(Qt::white);
        painter.drawText(QRect(175, 145, 110, 24), Qt::AlignCenter, QStringLiteral("Stop Sharing"));
        painter.fillRect(QRect(525, 0, 115, 360), QColor(245, 245, 245));
        painter.setPen(QColor(30, 30, 30));
        for (int y = 12; y < 350; y += 14) {
            painter.drawLine(534, y, 630, y);
            painter.drawLine(534, y + 4, 610, y + 4);
        }
    }
    QVERIFY(isLikelyNonContentFrame(stopSharing));

    // 3) Real handwritten/text white slide must NOT be filtered
    QImage realSlide(640, 360, QImage::Format_RGB32);
    realSlide.fill(QColor(242, 242, 240));
    {
        QPainter painter(&realSlide);
        painter.setPen(QPen(QColor(20, 20, 25), 3));
        for (int y = 40; y <= 300; y += 45) {
            painter.drawLine(45, y, 540, y);
            painter.drawEllipse(QRect(70, y - 14, 24, 18));
            painter.drawLine(140, y - 12, 480, y + 8);
        }
    }
    QVERIFY(!isLikelyNonContentFrame(realSlide));

    // 4) Dark-mode code/terminal slide must NOT be filtered
    QImage darkSlide(640, 360, QImage::Format_RGB32);
    darkSlide.fill(QColor(24, 28, 36));
    {
        QPainter painter(&darkSlide);
        painter.setPen(QPen(QColor(130, 200, 255), 3));
        for (int y = 30; y <= 320; y += 26) {
            painter.drawLine(36, y, 420 + (y % 90), y);
        }
    }
    QVERIFY(!isLikelyNonContentFrame(darkSlide));
}

void ExportTests::testSlidePostProcessorEnhancementModes()
{
    using namespace LibreConnect;

    QCOMPARE(parseSlideEnhancementMode(QStringLiteral("original")), SlideEnhancementMode::Original);
    QCOMPARE(parseSlideEnhancementMode(QStringLiteral("crisp")), SlideEnhancementMode::CrispDocument);
    QCOMPARE(parseSlideEnhancementMode(QStringLiteral("print_bw")), SlideEnhancementMode::PrintBw);
    QCOMPARE(slideEnhancementModeToString(SlideEnhancementMode::CrispDocument), QStringLiteral("crisp"));

    QImage raw(320, 240, QImage::Format_RGB32);
    for (int y = 0; y < raw.height(); ++y) {
        auto *row = reinterpret_cast<QRgb *>(raw.scanLine(y));
        const int bg = 216 + (y * 14) / raw.height();
        for (int x = 0; x < raw.width(); ++x) {
            row[x] = qRgb(bg, bg, bg - 4);
        }
    }
    {
        QPainter painter(&raw);
        painter.fillRect(QRect(24, 30, 260, 8), QColor(32, 32, 34));
        painter.fillRect(QRect(24, 80, 120, 12), QColor(24, 82, 224));
        painter.fillRect(QRect(24, 140, 220, 26), QColor(250, 246, 70));
        painter.fillRect(QRect(40, 150, 180, 6), QColor(25, 25, 25));
    }

    const QImage orig = enhanceSlideImage(raw, SlideEnhancementMode::Original);
    QCOMPARE(orig, raw);

    const QImage crisp = enhanceSlideImage(raw, SlideEnhancementMode::CrispDocument);
    QCOMPARE(crisp.size(), raw.size());
    const QRgb crispPaper = crisp.pixel(200, 12);
    QVERIFY2(qRed(crispPaper) >= 248 && qGreen(crispPaper) >= 248 && qBlue(crispPaper) >= 248,
             qPrintable(QStringLiteral("Expected whitened paper >= 248, got (%1,%2,%3)")
                            .arg(qRed(crispPaper)).arg(qGreen(crispPaper)).arg(qBlue(crispPaper))));
    const QRgb crispBlue = crisp.pixel(60, 86);
    QVERIFY2(qBlue(crispBlue) > qRed(crispBlue) + 120,
             qPrintable(QStringLiteral("Expected vivid blue pen preserved, got (%1,%2,%3)")
                            .arg(qRed(crispBlue)).arg(qGreen(crispBlue)).arg(qBlue(crispBlue))));
    const QRgb crispYellow = crisp.pixel(230, 152);
    QVERIFY2(qRed(crispYellow) >= 235 && qGreen(crispYellow) >= 235 && qBlue(crispYellow) <= 120,
             qPrintable(QStringLiteral("Expected yellow highlighter preserved, got (%1,%2,%3)")
                            .arg(qRed(crispYellow)).arg(qGreen(crispYellow)).arg(qBlue(crispYellow))));

    const QImage bw = enhanceSlideImage(raw, SlideEnhancementMode::PrintBw);
    QCOMPARE(bw.size(), raw.size());
    const QRgb bwPaper = bw.pixel(200, 12);
    QCOMPARE(qRed(bwPaper), 255);
    const QRgb bwBlue = bw.pixel(60, 86);
    QVERIFY2(qRed(bwBlue) < 85, qPrintable(QStringLiteral("Expected blue pen dark in PrintBw, got %1").arg(qRed(bwBlue))));
    const QRgb bwYellowBg = bw.pixel(230, 152);
    QVERIFY2(qRed(bwYellowBg) >= 220,
             qPrintable(QStringLiteral("Expected bright yellow highlighter clean in PrintBw, got %1").arg(qRed(bwYellowBg))));
    const QRgb bwInkOverYellow = bw.pixel(100, 153);
    QVERIFY2(qRed(bwInkOverYellow) < 60,
             qPrintable(QStringLiteral("Expected black ink over yellow crisp in PrintBw, got %1").arg(qRed(bwInkOverYellow))));

    QImage darkSlide(320, 240, QImage::Format_RGB32);
    darkSlide.fill(QColor(22, 26, 34));
    {
        QPainter painter(&darkSlide);
        painter.fillRect(QRect(30, 50, 220, 10), QColor(235, 240, 245));
    }
    const QImage darkCrisp = enhanceSlideImage(darkSlide, SlideEnhancementMode::CrispDocument);
    QVERIFY(qRed(darkCrisp.pixel(10, 10)) < 50);
    const QImage darkBw = enhanceSlideImage(darkSlide, SlideEnhancementMode::PrintBw);
    QVERIFY(qRed(darkBw.pixel(10, 10)) >= 230);
    QVERIFY(qRed(darkBw.pixel(100, 55)) <= 40);
}

void ExportTests::testSlidePostProcessorVerticalStitchAndRepaginate()
{
    using namespace LibreConnect;

    QImage tallDoc(420, 500, QImage::Format_RGB32);
    tallDoc.fill(QColor(246, 246, 246));
    {
        QPainter painter(&tallDoc);
        struct LineSpec { int y; int x; int w; int h; };
        const LineSpec specs[] = {
            {  20,  28, 310, 10 },
            {  44,  48, 220,  8 },
            {  78,  24, 350, 12 },
            { 118,  60, 180, 10 },
            { 160,  30, 340,  9 },
            { 204,  80, 250, 12 },
            { 246,  24, 290, 10 },
            { 305,  40, 320, 11 },
            { 346,  28, 210, 10 },
            { 388,  52, 330, 12 },
            { 434,  34, 280, 10 },
            { 468,  70, 240,  9 }
        };
        for (int i = 0; i < 12; ++i) {
            const auto &s = specs[i];
            painter.fillRect(QRect(s.x, s.y, s.w, s.h), QColor(24, 24, 28));
            painter.drawRect(QRect(s.x + (i * 19) % 140, s.y - 4, 18, s.h + 8));
        }
    }

    const QImage frameA = tallDoc.copy(0, 0, 420, 300);
    QImage frameB = tallDoc.copy(0, 190, 420, 300);
    {
        QPainter painter(&frameB);
        painter.fillRect(QRect(340, 40, 40, 10), QColor(20, 75, 230));
    }

    double zncc = 0.0;
    const std::optional<int> overlap = findVerticalOverlapPx(frameA, frameB, &zncc);
    QVERIFY2(overlap.has_value(), "Expected vertical overlap to be detected");
    QVERIFY2(std::abs(*overlap - 110) <= 3,
             qPrintable(QStringLiteral("Expected overlap ~110px, got %1px (zncc=%2)").arg(*overlap).arg(zncc)));
    QVERIFY2(zncc >= 0.70, qPrintable(QStringLiteral("Expected high ZNCC >= 0.70, got %1").arg(zncc)));

    QImage unrelated(420, 300, QImage::Format_RGB32);
    unrelated.fill(QColor(245, 245, 245));
    {
        QPainter painter(&unrelated);
        painter.setPen(QPen(QColor(20, 20, 20), 4));
        painter.drawEllipse(QRect(90, 60, 220, 160));
    }
    QVERIFY(!findVerticalOverlapPx(frameB, unrelated).has_value());

    QImage blank(420, 300, QImage::Format_RGB32);
    blank.fill(QColor(140, 140, 140));

    QVector<SlidePostProcessInput> inputs;
    inputs.push_back(SlidePostProcessInput{frameA, QStringLiteral("Slide 1"), 10.0, 20.0, true});
    inputs.push_back(SlidePostProcessInput{frameB, QStringLiteral("Slide 2"), 25.0, 35.0, true});
    inputs.push_back(SlidePostProcessInput{unrelated, QStringLiteral("Slide 3"), 40.0, 50.0, true});
    inputs.push_back(SlidePostProcessInput{blank, QStringLiteral("Slide 4"), 55.0, 60.0, true});

    SlidePostProcessOptions cfg;
    cfg.enhancementMode = SlideEnhancementMode::CrispDocument;
    cfg.stitchScrollingPages = true;
    cfg.filterNonContentFrames = true;

    const QVector<StitchedSlidePage> out = postProcessSlideDeck(inputs, cfg);
    QVERIFY2(out.size() == 3, qPrintable(QStringLiteral("Expected 3 clean output pages (2 stitched + 1 unrelated), got %1").arg(out.size())));
    QCOMPARE(out.at(0).mergedSourceCount, 2);
    QCOMPARE(out.at(1).mergedSourceCount, 2);
    QCOMPARE(out.at(2).mergedSourceCount, 1);
    QVERIFY2(std::abs((out.at(0).image.height() + out.at(1).image.height()) - 490) <= 3,
             qPrintable(QStringLiteral("Expected stitched total height ~490px, got %1").arg(out.at(0).image.height() + out.at(1).image.height())));

    QVector<SlidePostProcessInput> onlyBlank;
    onlyBlank.push_back(SlidePostProcessInput{blank, QStringLiteral("Blank"), 1.0, 2.0, true});
    const QVector<StitchedSlidePage> safeOut = postProcessSlideDeck(onlyBlank, cfg);
    QCOMPARE(safeOut.size(), 1);

    // 3) Bidirectional upward-then-downward scroll stitching (mid -> scroll UP -> scroll DOWN)
    QImage tallBidir(420, 560, QImage::Format_RGB32);
    tallBidir.fill(QColor(246, 246, 246));
    {
        QPainter painter(&tallBidir);
        struct BidirLine { int y; int x; int w; int h; int boxX; };
        const BidirLine lines[] = {
            {  18,  26, 290, 10,  60 },
            {  52,  90, 210, 12, 240 },
            {  92,  24, 340,  9, 130 },
            { 138, 110, 180, 14, 150 },
            { 176,  30, 310,  8,  44 },
            { 218,  70, 260, 11, 290 },
            { 252,  24, 190, 10,  95 },
            { 298, 130, 240, 13, 180 },
            { 336,  28, 320,  9,  70 },
            { 382,  60, 200, 12, 220 },
            { 420,  24, 350, 10, 310 },
            { 464, 100, 190, 11, 125 },
            { 502,  36, 280,  9, 250 },
            { 534,  80, 230, 10, 160 }
        };
        for (const auto &ln : lines) {
            painter.fillRect(QRect(ln.x, ln.y, ln.w, ln.h), QColor(24, 24, 28));
            painter.drawRect(QRect(ln.boxX, ln.y - 4, 22, ln.h + 8));
        }
    }
    const QImage bidirMid = tallBidir.copy(0, 120, 420, 300);
    const QImage bidirTop = tallBidir.copy(0, 0, 420, 300);
    const QImage bidirBot = tallBidir.copy(0, 260, 420, 300);

    QVector<SlidePostProcessInput> bidirInputs;
    bidirInputs.push_back(SlidePostProcessInput{bidirMid, QStringLiteral("Mid"), 10.0, 20.0, true});
    bidirInputs.push_back(SlidePostProcessInput{bidirTop, QStringLiteral("Up"), 25.0, 35.0, true});
    bidirInputs.push_back(SlidePostProcessInput{bidirBot, QStringLiteral("Down"), 40.0, 50.0, true});

    const QVector<StitchedSlidePage> bidirOut = postProcessSlideDeck(bidirInputs, cfg);
    QVERIFY2(bidirOut.size() == 2,
             qPrintable(QStringLiteral("Expected 2 repaginated pages from upward+downward stitch, got %1").arg(bidirOut.size())));
    QCOMPARE(bidirOut.at(0).mergedSourceCount, 3);
    QCOMPARE(bidirOut.at(1).mergedSourceCount, 3);
    const int bidirTotalH = bidirOut.at(0).image.height() + bidirOut.at(1).image.height();
    QVERIFY2(std::abs(bidirTotalH - 560) <= 4,
             qPrintable(QStringLiteral("Expected bidirectional stitched height ~560px, got %1").arg(bidirTotalH)));

    // 4) Non-adjacent shifted duplicate suppression (A -> unrelated -> A shifted 18px with extra blue pen)
    QImage shiftedRevisit = tallDoc.copy(0, 18, 420, 300);
    {
        QPainter painter(&shiftedRevisit);
        painter.fillRect(QRect(330, 80, 36, 12), QColor(20, 75, 230));
    }
    QVector<SlidePostProcessInput> revisitInputs;
    revisitInputs.push_back(SlidePostProcessInput{frameA, QStringLiteral("First"), 10.0, 20.0, true});
    revisitInputs.push_back(SlidePostProcessInput{unrelated, QStringLiteral("Other"), 30.0, 40.0, true});
    revisitInputs.push_back(SlidePostProcessInput{shiftedRevisit, QStringLiteral("Revisit"), 50.0, 60.0, true});

    const QVector<StitchedSlidePage> revisitOut = postProcessSlideDeck(revisitInputs, cfg);
    QVERIFY2(revisitOut.size() == 2,
             qPrintable(QStringLiteral("Expected non-adjacent shifted revisit to be suppressed (2 pages), got %1").arg(revisitOut.size())));
    QCOMPARE(revisitOut.at(0).mergedSourceCount, 2);
    QCOMPARE(revisitOut.at(1).mergedSourceCount, 1);
    const QColor compositedBlue = revisitOut.at(0).image.pixelColor(348, 104);
    QVERIFY2(compositedBlue.blue() > compositedBlue.red() + 60,
             qPrintable(QStringLiteral("Expected revisit blue annotation to be preserved, got rgb(%1,%2,%3)")
                            .arg(compositedBlue.red()).arg(compositedBlue.green()).arg(compositedBlue.blue())));
}

void ExportTests::testFfmpegPlanBuilderTrimAndAudioReviewPreset()
{
    using namespace LibreConnect;

    // 1) Preset parsing & AudioReview spec
    QCOMPARE(parseExportPreset(QStringLiteral("audio_review")), ExportPreset::AudioReview);
    QCOMPARE(parseExportPreset(QStringLiteral("podcast")), ExportPreset::AudioReview);
    QCOMPARE(parseExportPreset(QStringLiteral("review")), ExportPreset::AudioReview);
    QVERIFY(isAudioOnlyPreset(ExportPreset::Audio));
    QVERIFY(isAudioOnlyPreset(ExportPreset::AudioReview));
    QVERIFY(!isAudioOnlyPreset(ExportPreset::Telegram));

    const PresetSpec reviewSpec = presetSpec(ExportPreset::AudioReview);
    QCOMPARE(reviewSpec.audioBitrate, QStringLiteral("48k"));
    QCOMPARE(reviewSpec.audioChannels, 1);
    QCOMPARE(reviewSpec.extension, QStringLiteral(".m4a"));

    // 2) Timestamp parsing (ASCII + Persian/Arabic digits) & formatting
    double parsed = -1.0;
    QVERIFY(parseTimestampSeconds(QStringLiteral("00:00"), &parsed));
    QCOMPARE(parsed, 0.0);
    QVERIFY(parseTimestampSeconds(QStringLiteral("01:23"), &parsed));
    QCOMPARE(parsed, 83.0);
    QVERIFY(parseTimestampSeconds(QStringLiteral("1:02:03"), &parsed));
    QCOMPARE(parsed, 3723.0);
    QVERIFY(parseTimestampSeconds(QStringLiteral("90"), &parsed));
    QCOMPARE(parsed, 90.0);
    QVERIFY(parseTimestampSeconds(QStringLiteral("۰۵:۳۰"), &parsed));
    QCOMPARE(parsed, 330.0);
    QVERIFY(parseTimestampSeconds(QStringLiteral("٠٢:١٥"), &parsed));
    QCOMPARE(parsed, 135.0);
    QVERIFY(!parseTimestampSeconds(QStringLiteral(""), &parsed));
    QVERIFY(!parseTimestampSeconds(QStringLiteral("-5"), &parsed));
    QVERIFY(!parseTimestampSeconds(QStringLiteral("01:75"), &parsed));
    QVERIFY(!parseTimestampSeconds(QStringLiteral("abc"), &parsed));

    QCOMPARE(formatTimestampSeconds(83.0), QStringLiteral("01:23"));
    QCOMPARE(formatTimestampSeconds(3723.0), QStringLiteral("01:02:03"));

    // 3) Trim range normalization
    const ExportTrimRange fullRange = normalizeTrimRange(0.0, 0.0, 120.0);
    QVERIFY(!fullRange.isTrimmed);
    QCOMPARE(fullRange.startSec, 0.0);
    QCOMPARE(fullRange.endSec, 120.0);
    QCOMPARE(fullRange.durationSec, 120.0);

    const ExportTrimRange subRange = normalizeTrimRange(15.0, 75.0, 120.0);
    QVERIFY(subRange.isTrimmed);
    QCOMPARE(subRange.startSec, 15.0);
    QCOMPARE(subRange.endSec, 75.0);
    QCOMPARE(subRange.durationSec, 60.0);

    const ExportTrimRange clampedEnd = normalizeTrimRange(10.0, 500.0, 120.0);
    QVERIFY(clampedEnd.isTrimmed);
    QCOMPARE(clampedEnd.endSec, 120.0);
    QCOMPARE(clampedEnd.durationSec, 110.0);

    const ExportTrimRange inverted = normalizeTrimRange(80.0, 20.0, 120.0);
    QVERIFY(!inverted.isTrimmed);
    QCOMPARE(inverted.startSec, 0.0);
    QCOMPARE(inverted.endSec, 120.0);

    MediaSegment audioSeg;
    audioSeg.filePath = QStringLiteral("/tmp/audio0.flv");
    audioSeg.recordingOffsetSec = 0.0;
    audioSeg.durationSec = 120.0;

    MediaSegment videoSeg;
    videoSeg.filePath = QStringLiteral("/tmp/screen0.flv");
    videoSeg.recordingOffsetSec = 0.0;
    videoSeg.durationSec = 120.0;

    // 4) AudioReview preset auto-enables silenceremove and uses 48k mono M4A
    ExportPlanInput reviewIn;
    reviewIn.preset = ExportPreset::AudioReview;
    reviewIn.voiceEnhanceMode = VoiceEnhanceMode::Clear;
    reviewIn.totalDuration = 120.0;
    reviewIn.audioSegments = {audioSeg};
    reviewIn.outputPath = QStringLiteral("/tmp/lecture_review.m4a");

    const FfmpegPlan reviewPlan = buildFfmpegPlan(reviewIn);
    QCOMPARE(reviewPlan.pipeline, ExportPipelineKind::AudioOnly);
    const int revFcIdx = reviewPlan.arguments.indexOf(QStringLiteral("-filter_complex"));
    QVERIFY(revFcIdx >= 0 && revFcIdx + 1 < reviewPlan.arguments.size());
    const QString revFc = reviewPlan.arguments.at(revFcIdx + 1);
    QVERIFY(revFc.contains(QStringLiteral("silenceremove=")));
    QVERIFY(revFc.contains(QStringLiteral("loudnorm=")));
    const int revBaIdx = reviewPlan.arguments.indexOf(QStringLiteral("-b:a"));
    QVERIFY(revBaIdx >= 0 && revBaIdx + 1 < reviewPlan.arguments.size());
    QCOMPARE(reviewPlan.arguments.at(revBaIdx + 1), QStringLiteral("48k"));
    const int revAcIdx = reviewPlan.arguments.indexOf(QStringLiteral("-ac"));
    QVERIFY(revAcIdx >= 0 && revAcIdx + 1 < reviewPlan.arguments.size());
    QCOMPARE(reviewPlan.arguments.at(revAcIdx + 1), QStringLiteral("1"));
    const int revFmtIdx = reviewPlan.arguments.indexOf(QStringLiteral("-f"));
    QVERIFY(revFmtIdx >= 0 && revFmtIdx + 1 < reviewPlan.arguments.size());
    QCOMPARE(reviewPlan.arguments.at(revFmtIdx + 1), QStringLiteral("ipod"));

    // 5) Trimmed AudioOnly + explicit trimSilence
    ExportPlanInput trimAudioIn = reviewIn;
    trimAudioIn.preset = ExportPreset::Audio;
    trimAudioIn.trimStartSec = 30.0;
    trimAudioIn.trimEndSec = 90.0;
    trimAudioIn.trimSilence = true;
    const FfmpegPlan trimAudioPlan = buildFfmpegPlan(trimAudioIn);
    const QString trimAudioFc = trimAudioPlan.arguments.at(trimAudioPlan.arguments.indexOf(QStringLiteral("-filter_complex")) + 1);
    QVERIFY(trimAudioFc.contains(QStringLiteral("atrim=start=30.000:end=90.000,asetpts=PTS-STARTPTS")));
    QVERIFY(trimAudioFc.contains(QStringLiteral("silenceremove=")));
    const int trimAudioTIdx = trimAudioPlan.arguments.indexOf(QStringLiteral("-t"));
    QVERIFY(trimAudioTIdx >= 0 && trimAudioTIdx + 1 < trimAudioPlan.arguments.size());
    QCOMPARE(trimAudioPlan.arguments.at(trimAudioTIdx + 1), QStringLiteral("60.000"));

    // 6) Trimmed Screenshare pipeline -> direct trimmed VFR [v0] (no overlay/fps dup) + audio atrim + -t 60.000
    ExportPlanInput screenIn;
    screenIn.preset = ExportPreset::Telegram;
    screenIn.hasScreenshare = true;
    screenIn.totalDuration = 120.0;
    screenIn.trimStartSec = 20.0;
    screenIn.trimEndSec = 80.0;
    screenIn.audioSegments = {audioSeg};
    screenIn.videoSegments = {videoSeg};
    screenIn.outputPath = QStringLiteral("/tmp/screen_trim.mp4");

    const FfmpegPlan screenPlan = buildFfmpegPlan(screenIn);
    QCOMPARE(screenPlan.pipeline, ExportPipelineKind::Screenshare);
    const QString screenFc = screenPlan.arguments.at(screenPlan.arguments.indexOf(QStringLiteral("-filter_complex")) + 1);
    QVERIFY(screenFc.contains(QStringLiteral("[0:v]trim=start=20.000:end=80.000,scale=1280:720:force_original_aspect_ratio=decrease:flags=fast_bilinear")));
    QVERIFY(!screenFc.contains(QStringLiteral("overlay=")));
    QVERIFY(screenFc.contains(QStringLiteral("atrim=start=20.000:end=80.000,asetpts=PTS-STARTPTS")));
    QVERIFY(screenPlan.arguments.contains(QStringLiteral("[v0]")));
    QVERIFY(screenPlan.arguments.contains(QStringLiteral("-vsync")));
    QVERIFY(screenPlan.arguments.contains(QStringLiteral("vfr")));
    const int screenTIdx = screenPlan.arguments.indexOf(QStringLiteral("-t"));
    QVERIFY(screenTIdx >= 0 && screenTIdx + 1 < screenPlan.arguments.size());
    QCOMPARE(screenPlan.arguments.at(screenTIdx + 1), QStringLiteral("60.000"));

    // 7) Trimmed WhiteboardPipe pipeline -> audio atrim + -t 40.000
    ExportPlanInput wbIn;
    wbIn.preset = ExportPreset::Telegram;
    wbIn.hasScreenshare = false;
    wbIn.totalDuration = 120.0;
    wbIn.trimStartSec = 10.0;
    wbIn.trimEndSec = 50.0;
    wbIn.audioSegments = {audioSeg};
    wbIn.outputPath = QStringLiteral("/tmp/wb_trim.mp4");

    const FfmpegPlan wbPlan = buildFfmpegPlan(wbIn);
    QCOMPARE(wbPlan.pipeline, ExportPipelineKind::WhiteboardPipe);
    const QString wbFc = wbPlan.arguments.at(wbPlan.arguments.indexOf(QStringLiteral("-filter_complex")) + 1);
    QVERIFY(wbFc.contains(QStringLiteral("atrim=start=10.000:end=50.000,asetpts=PTS-STARTPTS")));
    const int wbTIdx = wbPlan.arguments.indexOf(QStringLiteral("-t"));
    QVERIFY(wbTIdx >= 0 && wbTIdx + 1 < wbPlan.arguments.size());
    QCOMPARE(wbPlan.arguments.at(wbTIdx + 1), QStringLiteral("40.000"));
}

void ExportTests::testWebcamExportPipMainStageAndDeduplication()
{
    using namespace LibreConnect;

    // 1) Layout parser
    QCOMPARE(parseWebcamExportLayout(QStringLiteral("off")), WebcamExportLayout::Off);
    QCOMPARE(parseWebcamExportLayout(QStringLiteral("pip_br")), WebcamExportLayout::PipBottomRight);
    QCOMPARE(parseWebcamExportLayout(QStringLiteral("auto")), WebcamExportLayout::PipBottomRight);
    QCOMPARE(parseWebcamExportLayout(QStringLiteral("pip_tr")), WebcamExportLayout::PipTopRight);
    QCOMPARE(parseWebcamExportLayout(QStringLiteral("pip_bl")), WebcamExportLayout::PipBottomLeft);
    QCOMPARE(parseWebcamExportLayout(QStringLiteral("pip_tl")), WebcamExportLayout::PipTopLeft);
    QCOMPARE(parseWebcamExportLayout(QStringLiteral("unknown")), WebcamExportLayout::Off);

    MediaSegment screenSeg;
    screenSeg.filePath = QStringLiteral("/tmp/screenshare_0.flv");
    screenSeg.recordingOffsetSec = 0.0;
    screenSeg.durationSec = 120.0;

    MediaSegment camAvSeg;
    camAvSeg.filePath = QStringLiteral("/tmp/cameraVoip_av.flv");
    camAvSeg.recordingOffsetSec = 10.0;
    camAvSeg.durationSec = 40.0;

    MediaSegment camVideoOnlySeg;
    camVideoOnlySeg.filePath = QStringLiteral("/tmp/cameraVoip_vonly.flv");
    camVideoOnlySeg.recordingOffsetSec = 60.0;
    camVideoOnlySeg.durationSec = 30.0;

    // 2) Screenshare + Webcam PiP: shared A+V file must be deduplicated (single -i),
    //    video-only webcam adds one -i, PiP overlays appear before [vtrimmed]
    {
        ExportPlanInput in;
        in.preset = ExportPreset::Telegram;
        in.hasScreenshare = true;
        in.webcamLayout = WebcamExportLayout::PipBottomRight;
        in.totalDuration = 120.0;
        in.trimStartSec = 5.0;
        in.trimEndSec = 100.0;
        in.videoSegments = {screenSeg};
        in.audioSegments = {camAvSeg};
        in.webcamSegments = {camAvSeg, camVideoOnlySeg};
        in.outputPath = QStringLiteral("/tmp/screen_pip.mp4");

        const FfmpegPlan plan = buildFfmpegPlan(in);
        QCOMPARE(plan.pipeline, ExportPipelineKind::Screenshare);
        QCOMPARE(plan.arguments.count(camAvSeg.filePath), 1);
        QCOMPARE(plan.arguments.count(camVideoOnlySeg.filePath), 1);

        const QString fc = plan.arguments.at(plan.arguments.indexOf(QStringLiteral("-filter_complex")) + 1);
        // Input 0: screenshare (trimmed 5..100 -> [v0] -> [vpipbase]), Input 1: camAvSeg (rel 5..45), Input 2: camVideoOnlySeg (rel 55..85)
        QVERIFY(fc.contains(QStringLiteral("[0:v]trim=start=5.000:end=100.000,scale=1280:720:force_original_aspect_ratio=decrease:flags=fast_bilinear")));
        QVERIFY(fc.contains(QStringLiteral("[v0]fps=15[vpipbase]")));
        QVERIFY(fc.contains(QStringLiteral("[1:v]scale=280:210:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=fast_bilinear,pad=iw+4:ih+4:2:2:color=#1e293b,fps=15,setpts=PTS-STARTPTS+5.000/TB[wc0]")));
        QVERIFY(fc.contains(QStringLiteral("[vpipbase][wc0]overlay=x=W-w-16:y=H-h-16:eof_action=pass:enable='between(t,5.000,45.000)'[wcbase1]")));
        QVERIFY(fc.contains(QStringLiteral("[2:v]scale=280:210:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=fast_bilinear,pad=iw+4:ih+4:2:2:color=#1e293b,fps=15,setpts=PTS-STARTPTS+55.000/TB[wc1]")));
        QVERIFY(fc.contains(QStringLiteral("[wcbase1][wc1]overlay=x=W-w-16:y=H-h-16:eof_action=pass:enable='between(t,55.000,85.000)'[wcbase2]")));
        QVERIFY(!plan.arguments.contains(QStringLiteral("-vsync")));
        QVERIFY(plan.arguments.contains(QStringLiteral("-tune")));
    }

    // 3) All 4 PiP corners on HD preset (1920x1080 -> margin 24)
    {
        auto checkCorner = [&](WebcamExportLayout layout, const QString &expectedCoords) {
            ExportPlanInput in;
            in.preset = ExportPreset::Hd;
            in.hasScreenshare = true;
            in.webcamLayout = layout;
            in.totalDuration = 120.0;
            in.videoSegments = {screenSeg};
            in.audioSegments = {camAvSeg};
            in.webcamSegments = {camAvSeg};
            in.outputPath = QStringLiteral("/tmp/corner.mp4");
            const FfmpegPlan plan = buildFfmpegPlan(in);
            const QString fc = plan.arguments.at(plan.arguments.indexOf(QStringLiteral("-filter_complex")) + 1);
            QVERIFY2(fc.contains(expectedCoords), qPrintable(fc));
        };
        checkCorner(WebcamExportLayout::PipBottomRight, QStringLiteral("overlay=x=W-w-24:y=H-h-24:"));
        checkCorner(WebcamExportLayout::PipTopRight, QStringLiteral("overlay=x=W-w-24:y=24:"));
        checkCorner(WebcamExportLayout::PipBottomLeft, QStringLiteral("overlay=x=24:y=H-h-24:"));
        checkCorner(WebcamExportLayout::PipTopLeft, QStringLiteral("overlay=x=24:y=24:"));
    }

    // 4) WhiteboardPipe + Webcam PiP with trim: culls out-of-range webcam, clips straddling webcam, shifts offsets
    {
        MediaSegment camBefore;
        camBefore.filePath = QStringLiteral("/tmp/cam_before.flv");
        camBefore.recordingOffsetSec = 0.0;
        camBefore.durationSec = 5.0;

        MediaSegment camStraddle;
        camStraddle.filePath = QStringLiteral("/tmp/cam_straddle.flv");
        camStraddle.recordingOffsetSec = 5.0;
        camStraddle.durationSec = 20.0; // 5..25 -> overlaps [10,40] as clip 5..20 at rel 0..15

        MediaSegment camInside;
        camInside.filePath = QStringLiteral("/tmp/cam_inside.flv");
        camInside.recordingOffsetSec = 20.0;
        camInside.durationSec = 10.0; // 20..30 -> rel 10..20

        ExportPlanInput in;
        in.preset = ExportPreset::Telegram;
        in.hasScreenshare = false;
        in.hasWhiteboard = true;
        in.webcamLayout = WebcamExportLayout::PipTopLeft;
        in.totalDuration = 60.0;
        in.trimStartSec = 10.0;
        in.trimEndSec = 40.0;
        in.audioSegments = {camStraddle};
        in.webcamSegments = {camBefore, camStraddle, camInside};
        in.outputPath = QStringLiteral("/tmp/wb_pip.mp4");

        const FfmpegPlan plan = buildFfmpegPlan(in);
        QCOMPARE(plan.pipeline, ExportPipelineKind::WhiteboardPipe);
        QCOMPARE(plan.arguments.count(camBefore.filePath), 0);
        QCOMPARE(plan.arguments.count(camStraddle.filePath), 1);
        QCOMPARE(plan.arguments.count(camInside.filePath), 1);

        const QString fc = plan.arguments.at(plan.arguments.indexOf(QStringLiteral("-filter_complex")) + 1);
        // Input 0: pipe:0, Input 1: camStraddle (audio+webcam0), Input 2: camInside (webcam1)
        QVERIFY(fc.contains(QStringLiteral("[1:v]trim=start=5.000:end=20.000,scale=280:210:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=fast_bilinear,pad=iw+4:ih+4:2:2:color=#1e293b,fps=10,setpts=PTS-STARTPTS+0.000/TB[wc0]")));
        QVERIFY(fc.contains(QStringLiteral("[0:v][wc0]overlay=x=16:y=16:eof_action=pass:enable='between(t,0.000,15.000)'[wcbase1]")));
        QVERIFY(fc.contains(QStringLiteral("[2:v]scale=280:210:force_original_aspect_ratio=decrease:force_divisible_by=2:flags=fast_bilinear,pad=iw+4:ih+4:2:2:color=#1e293b,fps=10,setpts=PTS-STARTPTS+10.000/TB[wc1]")));
        QVERIFY(fc.contains(QStringLiteral("[wcbase1][wc1]overlay=x=16:y=16:eof_action=pass:enable='between(t,10.000,20.000)'[wcbase2]")));

        const int mapIdx = plan.arguments.indexOf(QStringLiteral("-map"));
        QVERIFY(mapIdx >= 0 && mapIdx + 1 < plan.arguments.size());
        QCOMPARE(plan.arguments.at(mapIdx + 1), QStringLiteral("[wcbase2]"));
    }

    // 5) Webcam-only class (no screenshare, no whiteboard) promotes to main-stage FFmpeg pipeline without -tune stillimage
    {
        ExportPlanInput in;
        in.preset = ExportPreset::Telegram;
        in.hasScreenshare = false;
        in.hasWhiteboard = false;
        in.webcamLayout = WebcamExportLayout::PipBottomRight;
        in.totalDuration = 120.0;
        in.audioSegments = {camAvSeg};
        in.webcamSegments = {camAvSeg};
        in.outputPath = QStringLiteral("/tmp/webcam_only.mp4");

        const FfmpegPlan plan = buildFfmpegPlan(in);
        QCOMPARE(plan.pipeline, ExportPipelineKind::Screenshare);
        QCOMPARE(plan.fps, 15);
        QCOMPARE(plan.arguments.count(camAvSeg.filePath), 1);
        QVERIFY(!plan.arguments.contains(QStringLiteral("-tune")));
        const QString fc = plan.arguments.at(plan.arguments.indexOf(QStringLiteral("-filter_complex")) + 1);
        QVERIFY(fc.contains(QStringLiteral("[0:v]scale=1280:720:force_original_aspect_ratio=decrease,pad=1280:720:(ow-iw)/2:(oh-ih)/2:color=#0b0e14,fps=15,setpts=PTS-STARTPTS+10.000/TB[wc0]")));
        QVERIFY(fc.contains(QStringLiteral("[base0][wc0]overlay=eof_action=pass:enable='between(t,10.000,50.000)'[base1]")));
    }

    // 6) WebcamExportLayout::Off omits webcam completely
    {
        ExportPlanInput in;
        in.preset = ExportPreset::Telegram;
        in.hasScreenshare = false;
        in.hasWhiteboard = true;
        in.webcamLayout = WebcamExportLayout::Off;
        in.totalDuration = 120.0;
        in.audioSegments = {camAvSeg};
        in.webcamSegments = {camVideoOnlySeg};
        in.outputPath = QStringLiteral("/tmp/wb_nowebcam.mp4");

        const FfmpegPlan plan = buildFfmpegPlan(in);
        QCOMPARE(plan.pipeline, ExportPipelineKind::WhiteboardPipe);
        QCOMPARE(plan.arguments.count(camVideoOnlySeg.filePath), 0);
        const int mapIdx = plan.arguments.indexOf(QStringLiteral("-map"));
        QCOMPARE(plan.arguments.at(mapIdx + 1), QStringLiteral("0:v"));
    }
}


void ExportTests::testFastExportVfrConcatAndWhiteboardKeyframes()
{
    using namespace LibreConnect;

    // 1) Multi-segment screenshare with lead gap, middle gap, overlap, and out-of-range segment:
    //    uses concat=n=M:v=1:a=0 + r=1 gap fills + -vsync vfr, zero overlay filters, and culls out-of-range inputs.
    {
        MediaSegment beforeTrim{QStringLiteral("/tmp/ss_before.flv"), QStringLiteral("ss_before.flv"), true, QDateTime(), 0.0, 5.0};
        MediaSegment segA{QStringLiteral("/tmp/ss_a.flv"), QStringLiteral("ss_a.flv"), true, QDateTime(), 15.0, 25.0}; // 15..40
        MediaSegment segOverlap{QStringLiteral("/tmp/ss_overlap.flv"), QStringLiteral("ss_overlap.flv"), true, QDateTime(), 35.0, 15.0}; // overlaps 35..40 -> clamped 40..50
        MediaSegment segB{QStringLiteral("/tmp/ss_b.flv"), QStringLiteral("ss_b.flv"), true, QDateTime(), 60.0, 30.0}; // 60..90 -> clipped to 80
        MediaSegment audioSeg{QStringLiteral("/tmp/a0.flv"), QStringLiteral("a0.flv"), false, QDateTime(), 0.0, 100.0};

        ExportPlanInput in;
        in.preset = ExportPreset::Telegram;
        in.hasScreenshare = true;
        in.totalDuration = 100.0;
        in.trimStartSec = 10.0;
        in.trimEndSec = 80.0;
        in.videoSegments = {segB, beforeTrim, segOverlap, segA}; // intentionally unsorted
        in.audioSegments = {audioSeg};
        in.outputPath = QStringLiteral("/tmp/fast_ss.mp4");

        const FfmpegPlan plan = buildFfmpegPlan(in);
        QCOMPARE(plan.pipeline, ExportPipelineKind::Screenshare);
        QCOMPARE(plan.arguments.count(beforeTrim.filePath), 0); // culled before opening -i
        QCOMPARE(plan.arguments.count(segA.filePath), 1);
        QCOMPARE(plan.arguments.count(segOverlap.filePath), 1);
        QCOMPARE(plan.arguments.count(segB.filePath), 1);
        QVERIFY(plan.arguments.contains(QStringLiteral("-vsync")));
        QVERIFY(plan.arguments.contains(QStringLiteral("vfr")));
        QVERIFY(plan.arguments.contains(QStringLiteral("-g")));

        const QString fc = plan.arguments.at(plan.arguments.indexOf(QStringLiteral("-filter_complex")) + 1);
        // Slots: gap(10..15=5s), segA(15..40), segOverlap(40..50, trim 5..15), gap(50..60=10s), segB(60..80, trim 0..20) => 5 slots
        QVERIFY2(fc.contains(QStringLiteral("color=c=#0b0e14:s=1280x720:r=1:d=5.000")), qPrintable(fc));
        QVERIFY2(fc.contains(QStringLiteral("trim=start=5.000:end=15.000,scale=1280:720")), qPrintable(fc));
        QVERIFY2(fc.contains(QStringLiteral("color=c=#0b0e14:s=1280x720:r=1:d=10.000")), qPrintable(fc));
        QVERIFY2(fc.contains(QStringLiteral("trim=start=0.000:end=20.000,scale=1280:720")), qPrintable(fc));
        QVERIFY2(fc.contains(QStringLiteral("[v0][v1][v2][v3][v4]concat=n=5:v=1:a=0[vmain]")), qPrintable(fc));
        QVERIFY(!fc.contains(QStringLiteral("overlay=")));
        QVERIFY(!fc.contains(QStringLiteral("fps=15")));
        QVERIFY(plan.arguments.contains(QStringLiteral("[vmain]")));
    }

    // 2) WhiteboardConcat pipeline when whiteboardConcatPath is provided (no webcam PiP)
    {
        MediaSegment audioSeg{QStringLiteral("/tmp/a0.flv"), QStringLiteral("a0.flv"), false, QDateTime(), 0.0, 60.0};
        ExportPlanInput in;
        in.preset = ExportPreset::Telegram;
        in.hasScreenshare = false;
        in.hasWhiteboard = true;
        in.totalDuration = 60.0;
        in.trimStartSec = 5.0;
        in.trimEndSec = 45.0;
        in.whiteboardConcatPath = QStringLiteral("/tmp/slides.ffconcat");
        in.audioSegments = {audioSeg};
        in.outputPath = QStringLiteral("/tmp/wb_fast.mp4");

        const FfmpegPlan plan = buildFfmpegPlan(in);
        QCOMPARE(plan.pipeline, ExportPipelineKind::WhiteboardConcat);
        QVERIFY(plan.arguments.contains(QStringLiteral("-f")));
        QVERIFY(plan.arguments.contains(QStringLiteral("concat")));
        QVERIFY(plan.arguments.contains(QStringLiteral("-safe")));
        QVERIFY(plan.arguments.contains(QStringLiteral("/tmp/slides.ffconcat")));
        QVERIFY(plan.arguments.contains(QStringLiteral("-progress")));
        QVERIFY(plan.arguments.contains(QStringLiteral("-vsync")));
        QVERIFY(plan.arguments.contains(QStringLiteral("vfr")));
        const int mapIdx = plan.arguments.indexOf(QStringLiteral("-map"));
        QCOMPARE(plan.arguments.at(mapIdx + 1), QStringLiteral("0:v"));
    }

    // 3) buildWhiteboardKeyframeSpans: empty events (Audio Title Card) -> 1 span
    {
        const auto spans = buildWhiteboardKeyframeSpans({}, 10.0, 70.0, 10);
        QCOMPARE(spans.size(), 1);
        QVERIFY(qAbs(spans.at(0).sampleTimeSec - 10.0) < 1e-6);
        QVERIFY(qAbs(spans.at(0).durationSec - 60.0) < 1e-6);
    }

    // 4) buildWhiteboardKeyframeSpans: rapid pen-stroke burst coalescing preserves final stroke & exact duration
    {
        QVector<double> events = {2.0, 100.0}; // outside [10, 50]
        for (int i = 0; i < 20; ++i) {
            events.push_back(20.0 + i * 0.0125); // 20 events in 0.2375s
        }
        events.push_back(35.0);
        const auto spans = buildWhiteboardKeyframeSpans(events, 10.0, 50.0, 10);
        QVERIFY(spans.size() >= 4 && spans.size() <= 6);
        QVERIFY(qAbs(spans.first().sampleTimeSec - 10.0) < 1e-6);
        double totalDur = 0.0;
        for (const auto &sp : spans) {
            QVERIFY(sp.durationSec > 0.0);
            totalDur += sp.durationSec;
        }
        QVERIFY(qAbs(totalDur - 40.0) < 1e-4);
        // Final stroke in the burst (20.2375s) must be captured before the 35.0s slide change
        bool hasBurstEnd = false;
        for (const auto &sp : spans) {
            if (qAbs(sp.sampleTimeSec - 20.2375) < 1e-3) {
                hasBurstEnd = true;
            }
        }
        QVERIFY(hasBurstEnd);
    }

    // 5) formatFfconcatManifest: escapes single quotes, normalizes Windows separators, repeats last file
    {
        const QVector<WhiteboardConcatEntry> entries = {
            {QStringLiteral("C:\\tmp\\O'Reilly\\kf_000000.png"), 12.5},
            {QStringLiteral("/tmp/kf_000001.png"), 47.5}
        };
        const QString manifest = formatFfconcatManifest(entries);
        QVERIFY(manifest.startsWith(QStringLiteral("ffconcat version 1.0\n")));
        QVERIFY(manifest.contains(QStringLiteral("file 'C:/tmp/O'\\''Reilly/kf_000000.png'\nduration 12.500\n")));
        QVERIFY(manifest.endsWith(QStringLiteral("file '/tmp/kf_000001.png'\nduration 47.500\nfile '/tmp/kf_000001.png'\n")));
    }
}

QTEST_MAIN(ExportTests)
#include "ExportTests.moc"
