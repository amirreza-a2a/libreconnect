#include "TranscriptStudyExport.h"

#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace LibreConnect {

namespace {

bool isEnglishLanguage(const QString &lang)
{
    const QString l = lang.trimmed().toLower();
    return l == QLatin1String("en") || l.startsWith(QLatin1String("en_")) || l.startsWith(QLatin1String("en-"));
}

double sanitizeTimeSec(double sec)
{
    return (std::isfinite(sec) && sec > 0.0) ? sec : 0.0;
}

double segmentAnchorSec(const TranscriptSegment &seg)
{
    const double s = sanitizeTimeSec(seg.startSec);
    const double e = sanitizeTimeSec(seg.endSec);
    if (e > s) {
        return 0.5 * (s + e);
    }
    return s;
}

bool isGenericSlideTitle(const QString &title)
{
    static const QRegularExpression re(
        QStringLiteral(R"(^(?:detected\s+slide|slide|page|bookmark|اسلاید\s+شناسایی[\s\x{200c}]*شده[\x{0654}ی]?|اسلاید|صفحه|نشانک)(?:\s*#?\s*\d+)?$)"),
        QRegularExpression::CaseInsensitiveOption);
    return re.match(title.trimmed()).hasMatch();
}

QString sanitizeClassTitle(const QString &rawTitle, bool en)
{
    QString title = rawTitle.trimmed();
    if (title.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive)) {
        title.chop(4);
        title = title.trimmed();
    }
    if (title.isEmpty()) {
        return en ? QStringLiteral("Class Transcript") : QStringLiteral("متن جلسهٔ کلاس");
    }
    return title;
}

QString formatSlideHeading(const AlignedStudySlide &item, bool includeTimestamps, bool en)
{
    QString title = item.slide.title.trimmed();
    if ((!item.slide.hasCustomTitle && isGenericSlideTitle(title))
        || (item.slide.sourceKind == DeckSourceKind::Bookmark && isGenericSlideTitle(title))) {
        title.clear();
    }

    QString heading = en
        ? QStringLiteral("Slide %1").arg(item.pageNumber)
        : QStringLiteral("اسلاید %1").arg(item.pageNumber);

    if (!title.isEmpty()) {
        heading.append(QStringLiteral(" — "));
        heading.append(title);
    }

    if (item.slide.sourceKind == DeckSourceKind::Bookmark) {
        const QString tag = en ? QStringLiteral("Bookmark") : QStringLiteral("نشانک");
        if (!heading.contains(tag, Qt::CaseInsensitive)) {
            heading.append(QStringLiteral(" ["));
            heading.append(tag);
            heading.append(QLatin1Char(']'));
        }
    }

    if (includeTimestamps) {
        const QString startStr = formatStudyTimestamp(item.effectiveStartSec);
        const QString endStr = formatStudyTimestamp(item.effectiveEndSec);
        if (item.effectiveEndSec > item.effectiveStartSec + 0.5) {
            heading.append(en
                               ? QStringLiteral(" (%1 – %2)").arg(startStr, endStr)
                               : QStringLiteral(" (%1 تا %2)").arg(startStr, endStr));
        } else {
            heading.append(QStringLiteral(" (%1)").arg(startStr));
        }
    }

    return heading;
}

QString formatTranscriptBody(const QVector<TranscriptSegment> &segments, bool includeTimestamps)
{
    if (segments.isEmpty()) {
        return {};
    }

    QString out;
    out.reserve(segments.size() * 96);
    for (qsizetype i = 0; i < segments.size(); ++i) {
        const TranscriptSegment &seg = segments.at(i);
        const QString text = seg.text.trimmed();
        if (text.isEmpty()) {
            continue;
        }
        if (!out.isEmpty()) {
            out.append(seg.paragraphStart ? QStringLiteral("\n\n") : QStringLiteral("\n"));
        }
        if (includeTimestamps) {
            out.append(QLatin1Char('['));
            out.append(formatStudyTimestamp(seg.startSec));
            out.append(QStringLiteral("] "));
        }
        out.append(text);
    }
    return out;
}

QString formatChatBody(const QVector<ChatEntry> &chatMessages, bool includeTimestamps)
{
    if (chatMessages.isEmpty()) {
        return {};
    }

    QVector<ChatEntry> sorted = chatMessages;
    std::stable_sort(sorted.begin(), sorted.end(), [](const ChatEntry &a, const ChatEntry &b) {
        const double ta = std::isfinite(a.recordingTimeSec) ? a.recordingTimeSec : 0.0;
        const double tb = std::isfinite(b.recordingTimeSec) ? b.recordingTimeSec : 0.0;
        return ta < tb;
    });

    QString out;
    out.reserve(sorted.size() * 64);
    for (const ChatEntry &entry : sorted) {
        const QString msg = entry.text.trimmed();
        if (msg.isEmpty()) {
            continue;
        }
        if (!out.isEmpty()) {
            out.append(QLatin1Char('\n'));
        }
        out.append(QStringLiteral("- "));
        if (includeTimestamps) {
            out.append(QLatin1Char('['));
            out.append(formatStudyTimestamp(entry.recordingTimeSec));
            out.append(QStringLiteral("] "));
        }
        const QString sender = entry.sender.trimmed();
        if (!sender.isEmpty()) {
            out.append(QStringLiteral("**"));
            out.append(sender);
            out.append(QStringLiteral(":** "));
        }
        out.append(msg);
    }
    return out;
}

QString promptInstructionFa(const QString &presetId,
                            bool includeTimestamps,
                            bool hasChat,
                            bool hasSlides,
                            const QString &companionPdfFileName)
{
    const QString tsNote = includeTimestamps
        ? QStringLiteral("در کنار هر سرفصل یا نکتهٔ کلیدی، زمان دقیق آن را به شکل `[MM:SS]` از روی متن ذکر کن.")
        : QStringLiteral("مطالب را با نظم منطقی و پیوستگی آموزشی تنظیم کن.");
    const QString chatNote = hasChat
        ? QStringLiteral("سوالات، نکات تکمیلی، ددلاین‌ها و پاسخ‌های موجود در بخش «چت کلاس» را هم در جای مناسب ادغام کن.")
        : QString();

    QString slideNote;
    if (hasSlides) {
        slideNote = companionPdfFileName.trimmed().isEmpty()
            ? QStringLiteral("متن زیر بر اساس اسلایدها و نشانک‌های کلاس بخش‌بندی شده است؛ ساختار خروجی را دقیقاً با شماره و ترتیب اسلایدها هم‌تراز نگه دار و اگر فایل PDF اسلایدها هم پیوست شده، هر بخش را به صفحهٔ متناظر آن ارجاع بده.")
            : QStringLiteral("متن زیر بر اساس اسلایدهای کلاس بخش‌بندی شده و با صفحات فایل `%1` هم‌تراز است؛ ساختار خروجی را دقیقاً با شمارهٔ اسلایدها هم‌تراز نگه دار و هر بخش را به صفحهٔ متناظر در PDF ارجاع بده.")
                  .arg(companionPdfFileName.trimmed());
    }

    const QString extraNotes = QStringList{chatNote, slideNote}.join(QLatin1Char(' ')).trimmed();

    if (presetId == QLatin1String("summary")) {
        return QStringLiteral(
            "تو یک دستیار آموزشی دقیق هستی. بر اساس متن تبدیل‌شدهٔ گفتار کلاس زیر:\n"
            "۱. یک خلاصهٔ اجرایی یک‌صفحه‌ای و شفاف از هدف و مباحث اصلی جلسه بنویس.\n"
            "۲. فهرست موضوعی کامل جلسه را به ترتیب زمانی استخراج کن تا برای مرور سریع و پرش به هر بخش کلاس کاربردی باشد. %1\n"
            "۳. تمام تکالیف، ددلاین‌ها، منابع معرفی‌شده و نکات اجرایی استاد را در یک بخش جداگانه فهرست کن.\n"
            "۴. خطاهای احتمالی تبدیل گفتار به متن (ASR) را اصلاح کن و اصطلاحات تخصصی انگلیسی را با املای صحیح لاتین بنویس. %2")
            .arg(tsNote, extraNotes).trimmed();
    }

    if (presetId == QLatin1String("exam")) {
        return QStringLiteral(
            "تو یک طراح سوال و مدرس دانشگاهی هستی. بر اساس متن گفتار کلاس زیر:\n"
            "۱. تمام بخش‌هایی را که استاد رویشان تأکید کرده (تله‌های امتحانی، مقایسه‌ها، شروط برقراری روابط و مثال‌های حل‌شده) استخراج کن. %1\n"
            "۲. ۵ سوال مفهومی/تشریحی و ۳ سوال محاسباتی یا تحلیلی استاندارد در سطح امتحان میان‌ترم/پایان‌ترم همراه با پاسخ کوتاه و کلیدی طراحی کن.\n"
            "۳. اگر خطای گفتار به متن در اصطلاحات علمی وجود دارد، آن را اصلاح کن و معادل دقیق انگلیسی اصطلاحات را بیاور. %2")
            .arg(tsNote, extraNotes).trimmed();
    }

    if (presetId == QLatin1String("formulas")) {
        return QStringLiteral(
            "تو یک مهندس و تدوین‌گر جزوهٔ فنی هستی. از متن گفتار کلاس زیر یک «فرمول‌نامه و واژه‌نامهٔ دوزبانه» استخراج کن:\n"
            "۱. تمام روابط، معادلات و قواعد مطرح‌شده را با نگارش استاندارد LaTeX (`$...$` و `$$...$$`) همراه با تعریف هر نماد، واحد اندازه‌گیری و شرط اعتبار بنویس. %1\n"
            "۲. یک جدول واژه‌نامهٔ دوزبانه (اصطلاح فارسی | معادل دقیق انگلیسی | توضیح کوتاه یک‌خطی) از مفاهیم کلیدی جلسه بساز.\n"
            "۳. غلط‌های تبدیل گفتار به متن را بر اساس بافت علمی اصلاح کن و هیچ فرمولی را که در کلاس مطرح نشده اختراع نکن. %2")
            .arg(tsNote, extraNotes).trimmed();
    }

    if (presetId == QLatin1String("anki")) {
        return QStringLiteral(
            "تو متخصص طراحی فلش‌کارت یادگیری فعال (Anki) هستی. بر اساس متن گفتار کلاس زیر:\n"
            "۱. بین ۱۵ تا ۲۵ فلش‌کارت اتمی، دقیق و بدون ابهام (هر کارت فقط یک مفهوم، مقایسه، شرط یا فرمول) تولید کن.\n"
            "۲. خروجی را در یک بلوک کد با فرمت Tab-Separated (`Front<TAB>Back`) بنویس تا مستقیماً قابل Import در Anki باشد.\n"
            "۳. فرمول‌ها را با سینتکس MathJax (`\\(...\\)`) بنویس و اصطلاحات تخصصی انگلیسی را با املای صحیح لاتین اصلاح کن. %1 %2")
            .arg(tsNote, extraNotes).trimmed();
    }

    // Default: "notes" (Structured Lecture Notes)
    return QStringLiteral(
        "تو یک نویسندهٔ حرفه‌ای جزوهٔ دانشگاهی هستی. متن زیر خروجی آفلاین تبدیل گفتار به متن (ASR) یک کلاس درسی است و ممکن است خطاهای جزئی شنیداری یا شکسته شدن جملات داشته باشد. لطفاً بر اساس آن یک **جزوهٔ کامل، منسجم و استاندارد** به فارسی روان و علمی بنویس:\n"
        "۱. متن را به سرفصل‌ها و زیربخش‌های منطقی تقسیم کن و لحن محاوره‌ای را به نثر علمی دقیق و خوانا تبدیل کن بدون اینکه هیچ نکتهٔ علمی یا مثالی حذف شود.\n"
        "۲. خطاهای ASR را با توجه به بافت درس اصلاح کن و اصطلاحات تخصصی انگلیسی را با املای صحیح لاتین (مثلاً `Common Emitter` به جای «کامان امیتر») بیاور.\n"
        "۳. تمام فرمول‌ها و روابط را با نگارش تمیز LaTeX (`$...$` و `$$...$$`) بنویس و مثال‌های کلاس را گام‌به‌گام مرتب کن.\n"
        "۴. %1 %2")
        .arg(tsNote, extraNotes).trimmed();
}

QString promptInstructionEn(const QString &presetId,
                            bool includeTimestamps,
                            bool hasChat,
                            bool hasSlides,
                            const QString &companionPdfFileName)
{
    const QString tsNote = includeTimestamps
        ? QStringLiteral("Include exact `[MM:SS]` timestamp references from the transcript next to major headings and key points.")
        : QStringLiteral("Organize the content in a clear, logical study order.");
    const QString chatNote = hasChat
        ? QStringLiteral("Integrate relevant student questions, instructor clarifications, and deadlines from the Class Chat section.")
        : QString();

    QString slideNote;
    if (hasSlides) {
        slideNote = companionPdfFileName.trimmed().isEmpty()
            ? QStringLiteral("The transcript below is organized by class slides/bookmarks; preserve slide numbering and order in your output, and cross-reference corresponding pages if the companion slides PDF is attached.")
            : QStringLiteral("The transcript below is aligned 1-to-1 with the pages of `%1`; preserve slide numbering and order in your output and cross-reference each section with its corresponding PDF page.")
                  .arg(companionPdfFileName.trimmed());
    }

    const QString extraNotes = QStringList{chatNote, slideNote}.join(QLatin1Char(' ')).trimmed();

    if (presetId == QLatin1String("summary")) {
        return QStringLiteral(
            "You are a precise academic assistant. Based on the lecture transcript below:\n"
            "1. Write a concise one-page executive summary of the session's main goals and conclusions.\n"
            "2. Build a chronological topic outline for fast review and navigation. %1\n"
            "3. List all homework assignments, deadlines, references, and administrative announcements separately.\n"
            "4. Silently fix minor ASR transcription errors and preserve exact technical terminology. %2")
            .arg(tsNote, extraNotes).trimmed();
    }

    if (presetId == QLatin1String("exam")) {
        return QStringLiteral(
            "You are a university instructor and exam writer. Based on the lecture transcript below:\n"
            "1. Extract every concept the instructor emphasized (exam traps, comparisons, assumptions, and worked examples). %1\n"
            "2. Create 5 conceptual questions and 3 analytical/problem-solving exam questions with concise answer keys.\n"
            "3. Fix minor ASR typos in technical terms using the surrounding context. %2")
            .arg(tsNote, extraNotes).trimmed();
    }

    if (presetId == QLatin1String("formulas")) {
        return QStringLiteral(
            "You are a technical note editor. Extract a clean Formula Sheet & Glossary from the lecture transcript below:\n"
            "1. List all equations, laws, and design rules in clean LaTeX (`$...$` / `$$...$$`) with symbol definitions, units, and validity conditions. %1\n"
            "2. Build a concise glossary table (Term | Exact Technical Spelling | One-line Definition).\n"
            "3. Fix minor ASR misrecognitions from context without inventing equations not covered in class. %2")
            .arg(tsNote, extraNotes).trimmed();
    }

    if (presetId == QLatin1String("anki")) {
        return QStringLiteral(
            "You are an expert in spaced-repetition active recall (Anki). Based on the lecture transcript below:\n"
            "1. Generate 15 to 25 atomic, unambiguous flashcards (one concept, comparison, condition, or formula per card).\n"
            "2. Output them inside a single code block in Tab-Separated (`Front<TAB>Back`) format ready for direct Anki import.\n"
            "3. Use MathJax (`\\(...\\)`) for formulas and correct any ASR typos in technical terms. %1 %2")
            .arg(tsNote, extraNotes).trimmed();
    }

    // Default: "notes"
    return QStringLiteral(
        "You are an expert university lecture-note writer. The text below is an offline ASR transcript of a class and may contain minor speech-recognition typos or spoken filler. Turn it into **complete, structured, publication-grade lecture notes**:\n"
        "1. Organize into clear headings and subheadings, converting spoken delivery into crisp academic prose without dropping any technical detail or worked example.\n"
        "2. Fix ASR misrecognitions using technical context and preserve exact terminology.\n"
        "3. Format all equations cleanly in LaTeX (`$...$` / `$$...$$`) and structure class examples step-by-step.\n"
        "4. %1 %2")
        .arg(tsNote, extraNotes).trimmed();
}

int assignSlideBucket(double timeSec, const QVector<AlignedStudySlide> &slides)
{
    if (slides.isEmpty()) {
        return -1;
    }
    const double t = sanitizeTimeSec(timeSec);
    constexpr double kIntroToleranceSec = 0.5;
    if (t + kIntroToleranceSec < slides.first().effectiveStartSec) {
        return -1;
    }

    constexpr double kBoundaryLeadSec = 0.25;
    int chosen = 0;
    for (int i = 0; i < slides.size(); ++i) {
        if (slides.at(i).effectiveStartSec <= t + kBoundaryLeadSec) {
            chosen = i;
        } else {
            break;
        }
    }
    return chosen;
}

} // namespace

QString formatStudyTimestamp(double sec)
{
    if (!std::isfinite(sec) || sec < 0.0) {
        sec = 0.0;
    }
    const int total = static_cast<int>(std::floor(sec));
    const int h = total / 3600;
    const int m = (total % 3600) / 60;
    const int s = total % 60;
    if (h > 0) {
        return QStringLiteral("%1:%2:%3")
            .arg(h)
            .arg(m, 2, 10, QLatin1Char('0'))
            .arg(s, 2, 10, QLatin1Char('0'));
    }
    return QStringLiteral("%1:%2")
        .arg(m, 2, 10, QLatin1Char('0'))
        .arg(s, 2, 10, QLatin1Char('0'));
}

AlignedStudySections alignStudyContentToSlides(const StudyExportInput &input)
{
    AlignedStudySections result;
    if (input.slides.isEmpty()) {
        return result;
    }

    // Build ordered slide entries preserving original 1-based page numbers while ensuring monotonic start times.
    result.slides.reserve(input.slides.size());
    for (int i = 0; i < input.slides.size(); ++i) {
        AlignedStudySlide item;
        item.pageNumber = i + 1;
        item.slide = input.slides.at(i);
        item.effectiveStartSec = sanitizeTimeSec(item.slide.startSec);
        item.effectiveEndSec = sanitizeTimeSec(item.slide.endSec);
        result.slides.push_back(std::move(item));
    }

    std::stable_sort(result.slides.begin(), result.slides.end(),
                     [](const AlignedStudySlide &a, const AlignedStudySlide &b) {
                         return a.effectiveStartSec < b.effectiveStartSec;
                     });

    // Re-number sequentially only if input slides were already out of chronological order;
    // when slides are already chronological (the normal PDF export order), pageNumber remains 1..N.
    const double totalDur = sanitizeTimeSec(input.totalDurationSec);

    // Split identical [startSec, endSec] spans produced by re-paginating a tall stitched strip
    // proportionally across those pages so speech distributes naturally across split pages.
    for (int i = 0; i < result.slides.size();) {
        int j = i + 1;
        while (j < result.slides.size()
               && std::abs(result.slides.at(j).effectiveStartSec - result.slides.at(i).effectiveStartSec) < 0.05
               && std::abs(result.slides.at(j).effectiveEndSec - result.slides.at(i).effectiveEndSec) < 0.05) {
            ++j;
        }
        const int runCount = j - i;
        if (runCount > 1) {
            const double spanStart = result.slides.at(i).effectiveStartSec;
            double spanEnd = result.slides.at(i).effectiveEndSec;
            double nextBoundary = spanEnd;
            if (j < result.slides.size() && result.slides.at(j).effectiveStartSec > spanStart) {
                nextBoundary = result.slides.at(j).effectiveStartSec;
            } else if (totalDur > spanStart) {
                nextBoundary = totalDur;
            }
            if (nextBoundary > spanEnd) {
                spanEnd = nextBoundary;
            }
            if (spanEnd > spanStart + 0.5) {
                const double step = (spanEnd - spanStart) / static_cast<double>(runCount);
                for (int k = 0; k < runCount; ++k) {
                    result.slides[i + k].effectiveStartSec = spanStart + step * static_cast<double>(k);
                    result.slides[i + k].effectiveEndSec = spanStart + step * static_cast<double>(k + 1);
                }
            }
        }
        i = j;
    }

    // Normalize slide end times to be contiguous and non-overlapping so every slide heading
    // matches the exact [start, nextStart) span of speech/chat assigned to it.
    for (int i = 0; i < result.slides.size(); ++i) {
        AlignedStudySlide &cur = result.slides[i];
        if (i + 1 < result.slides.size() && result.slides.at(i + 1).effectiveStartSec > cur.effectiveStartSec) {
            cur.effectiveEndSec = result.slides.at(i + 1).effectiveStartSec;
        } else if (i + 1 == result.slides.size() && totalDur > cur.effectiveStartSec) {
            if (cur.effectiveEndSec < totalDur) {
                cur.effectiveEndSec = totalDur;
            }
        } else if (cur.effectiveEndSec < cur.effectiveStartSec) {
            cur.effectiveEndSec = cur.effectiveStartSec;
        }
    }

    // Assign every non-empty transcript segment.
    for (const TranscriptSegment &seg : input.segments) {
        if (seg.text.trimmed().isEmpty()) {
            continue;
        }
        const int idx = assignSlideBucket(segmentAnchorSec(seg), result.slides);
        if (idx < 0) {
            result.introSegments.push_back(seg);
        } else {
            result.slides[idx].segments.push_back(seg);
        }
    }

    // Assign every non-empty chat message (when includeChat is enabled).
    if (input.includeChat) {
        QVector<ChatEntry> sortedChat = input.chatMessages;
        std::stable_sort(sortedChat.begin(), sortedChat.end(), [](const ChatEntry &a, const ChatEntry &b) {
            return sanitizeTimeSec(a.recordingTimeSec) < sanitizeTimeSec(b.recordingTimeSec);
        });
        for (const ChatEntry &entry : sortedChat) {
            if (entry.text.trimmed().isEmpty()) {
                continue;
            }
            const int idx = assignSlideBucket(entry.recordingTimeSec, result.slides);
            if (idx < 0) {
                result.introChat.push_back(entry);
            } else {
                result.slides[idx].chatMessages.push_back(entry);
            }
        }
    }

    return result;
}

QString formatStudyMarkdown(const StudyExportInput &input)
{
    const QString flatTranscript = formatTranscriptBody(input.segments, input.includeTimestamps);
    const QString flatChat = input.includeChat
        ? formatChatBody(input.chatMessages, input.includeTimestamps)
        : QString();

    if (flatTranscript.isEmpty() && flatChat.isEmpty()) {
        return {};
    }

    const bool en = isEnglishLanguage(input.language);
    const QString title = sanitizeClassTitle(input.classTitle, en);

    const bool useSlideAlignment = input.groupBySlides && !input.slides.isEmpty();

    QString out;
    out.reserve(flatTranscript.size() + flatChat.size() + 512 + input.slides.size() * 96);

    out.append(QStringLiteral("# "));
    out.append(title);
    out.append(QStringLiteral("\n\n"));

    if (std::isfinite(input.totalDurationSec) && input.totalDurationSec > 0.0) {
        out.append(en ? QStringLiteral("- **Duration:** ") : QStringLiteral("- **مدت جلسه:** "));
        out.append(formatStudyTimestamp(input.totalDurationSec));
        out.append(QLatin1Char('\n'));
    }
    if (useSlideAlignment) {
        out.append(en ? QStringLiteral("- **Slides / Bookmarks:** ") : QStringLiteral("- **تعداد اسلایدها / نشانک‌ها:** "));
        out.append(QString::number(input.slides.size()));
        out.append(QLatin1Char('\n'));
    }
    if (!input.companionPdfFileName.trimmed().isEmpty()) {
        out.append(en ? QStringLiteral("- **Companion Slides PDF:** `") : QStringLiteral("- **فایل PDF اسلایدها:** `"));
        out.append(input.companionPdfFileName.trimmed());
        out.append(QStringLiteral("`\n"));
    }
    out.append(en ? QStringLiteral("- **Transcript segments:** ") : QStringLiteral("- **تعداد بخش‌های گفتار:** "));
    out.append(QString::number(input.segments.size()));
    out.append(QLatin1Char('\n'));
    if (input.includeChat && !flatChat.isEmpty()) {
        out.append(en ? QStringLiteral("- **Class chat messages:** ") : QStringLiteral("- **تعداد پیام‌های چت کلاس:** "));
        out.append(QString::number(input.chatMessages.size()));
        out.append(QLatin1Char('\n'));
    }

    if (!useSlideAlignment) {
        if (!flatTranscript.isEmpty()) {
            out.append(en ? QStringLiteral("\n## Transcript\n\n") : QStringLiteral("\n## متن گفتار کلاس\n\n"));
            out.append(flatTranscript);
            out.append(QLatin1Char('\n'));
        }

        if (!flatChat.isEmpty()) {
            out.append(en ? QStringLiteral("\n## Class Chat\n\n") : QStringLiteral("\n## چت کلاس\n\n"));
            out.append(flatChat);
            out.append(QLatin1Char('\n'));
        }
        return out;
    }

    const AlignedStudySections aligned = alignStudyContentToSlides(input);

    // Compact slide outline at the top for quick human & LLM navigation.
    out.append(en ? QStringLiteral("\n## Slide Index\n\n") : QStringLiteral("\n## فهرست اسلایدها\n\n"));
    for (const AlignedStudySlide &item : aligned.slides) {
        out.append(QStringLiteral("- "));
        out.append(formatSlideHeading(item, input.includeTimestamps, en));
        out.append(QLatin1Char('\n'));
    }

    // Optional intro section before Slide 1.
    const QString introTranscript = formatTranscriptBody(aligned.introSegments, input.includeTimestamps);
    const QString introChat = formatChatBody(aligned.introChat, input.includeTimestamps);
    if (!introTranscript.isEmpty() || !introChat.isEmpty()) {
        out.append(en
                       ? QStringLiteral("\n## Introduction (Before Slide 1)\n\n")
                       : QStringLiteral("\n## مقدمه (پیش از اسلاید 1)\n\n"));
        if (!introTranscript.isEmpty()) {
            out.append(introTranscript);
            out.append(QLatin1Char('\n'));
        }
        if (!introChat.isEmpty()) {
            if (!introTranscript.isEmpty()) {
                out.append(QLatin1Char('\n'));
            }
            out.append(en ? QStringLiteral("### Class Chat\n\n") : QStringLiteral("### چت کلاس\n\n"));
            out.append(introChat);
            out.append(QLatin1Char('\n'));
        }
    }

    // Slide-by-slide aligned sections.
    for (const AlignedStudySlide &item : aligned.slides) {
        out.append(QStringLiteral("\n## "));
        out.append(formatSlideHeading(item, input.includeTimestamps, en));
        out.append(QStringLiteral("\n\n"));

        const QString slideTranscript = formatTranscriptBody(item.segments, input.includeTimestamps);
        const QString slideChat = formatChatBody(item.chatMessages, input.includeTimestamps);

        if (slideTranscript.isEmpty() && slideChat.isEmpty()) {
            out.append(en
                           ? QStringLiteral("*(No speech or chat recorded for this slide.)*\n")
                           : QStringLiteral("*(در این اسلاید گفتار یا پیامی ثبت نشده است.)*\n"));
            continue;
        }

        if (!slideTranscript.isEmpty()) {
            out.append(slideTranscript);
            out.append(QLatin1Char('\n'));
        }

        if (!slideChat.isEmpty()) {
            if (!slideTranscript.isEmpty()) {
                out.append(QLatin1Char('\n'));
            }
            out.append(en
                           ? QStringLiteral("### Class Chat on This Slide\n\n")
                           : QStringLiteral("### چت کلاس در این اسلاید\n\n"));
            out.append(slideChat);
            out.append(QLatin1Char('\n'));
        }
    }

    return out;
}

QString buildAiStudyPrompt(const QString &presetId, const StudyExportInput &input)
{
    const QString studyMarkdown = formatStudyMarkdown(input);
    if (studyMarkdown.isEmpty()) {
        return {};
    }

    const bool en = isEnglishLanguage(input.language);
    const bool hasChat = input.includeChat && !input.chatMessages.isEmpty();
    const bool hasSlides = input.groupBySlides && !input.slides.isEmpty();
    const QString normPreset = presetId.trimmed().toLower();
    const QString instruction = en
        ? promptInstructionEn(normPreset, input.includeTimestamps, hasChat, hasSlides, input.companionPdfFileName)
        : promptInstructionFa(normPreset, input.includeTimestamps, hasChat, hasSlides, input.companionPdfFileName);

    QString out;
    out.reserve(instruction.size() + studyMarkdown.size() + 32);
    out.append(instruction);
    out.append(QStringLiteral("\n\n---\n\n"));
    out.append(studyMarkdown);
    return out;
}

} // namespace LibreConnect
