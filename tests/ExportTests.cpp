#include <QtTest/QtTest>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QVector>

#include "AudioFilterChain.h"
#include "FfmpegPlanBuilder.h"
#include "FfmpegProgressParser.h"
#include "SrtSubtitleWriter.h"
#include "TestHelpers.h"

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
    void testDeepFilterExportPrepassPlan();
    void testSrtSubtitleWriterAndFfmpegProgressParser();
    void testSrtSubtitleWriterRapidBurstGroupingAndNonOverlap();
    void testVideoEncoderSelectionAndFallbackPlans();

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

QTEST_MAIN(ExportTests)
#include "ExportTests.moc"
