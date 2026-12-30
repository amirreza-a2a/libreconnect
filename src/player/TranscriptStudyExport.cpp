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

QString formatSlidesIndexBody(const StudyExportInput &input, bool en)
{
    if (!input.groupBySlides || input.slides.isEmpty()) {
        return {};
    }
    const AlignedStudySections aligned = alignStudyContentToSlides(input);
    QString out;
    for (const AlignedStudySlide &item : aligned.slides) {
        if (!out.isEmpty()) {
            out.append(QLatin1Char('\n'));
        }
        out.append(QStringLiteral("- "));
        out.append(formatSlideHeading(item, input.includeTimestamps, en));
    }
    return out;
}

QString buildDynamicContextNotes(const StudyExportInput &input, bool en)
{
    const bool hasChat = input.includeChat && !input.chatMessages.isEmpty();
    const bool hasSlides = input.groupBySlides && !input.slides.isEmpty();
    const QString pdfName = input.companionPdfFileName.trimmed();

    QStringList notes;
    if (en) {
        if (input.includeTimestamps) {
            notes << QStringLiteral("- Cite exact `[MM:SS]` timestamps from the transcript next to major headings, worked examples, and key takeaways.");
        }
        if (hasChat) {
            notes << QStringLiteral("- Integrate relevant student questions, instructor clarifications, and administrative deadlines from the Class Chat section.");
        }
        if (hasSlides) {
            if (pdfName.isEmpty()) {
                notes << QStringLiteral("- Preserve the slide/bookmark numbering and sequence from the source material, cross-referencing page numbers if the companion slides PDF is attached.");
            } else {
                notes << QStringLiteral("- The transcript is aligned 1-to-1 with `%1`; keep slide numbering in order and reference each section to its corresponding PDF page.").arg(pdfName);
            }
        }
    } else {
        if (input.includeTimestamps) {
            notes << QStringLiteral("- در کنار هر سرفصل، مثال حل‌شده و نکتهٔ کلیدی، زمان دقیق آن را به شکل `[MM:SS]` از روی متن ذکر کن.");
        }
        if (hasChat) {
            notes << QStringLiteral("- پرسش‌های دانشجویان، توضیحات تکمیلی استاد و ددلاین‌های بخش «چت کلاس» را در جای مناسب ادغام کن.");
        }
        if (hasSlides) {
            if (pdfName.isEmpty()) {
                notes << QStringLiteral("- ساختار خروجی را دقیقاً با شماره و ترتیب اسلایدها/نشانک‌ها هم‌تراز نگه دار و اگر فایل PDF اسلایدها پیوست شده، هر بخش را به صفحهٔ متناظر آن ارجاع بده.");
            } else {
                notes << QStringLiteral("- متن جلسه دقیقاً با صفحات فایل `%1` هم‌تراز است؛ ترتیب اسلایدها را حفظ کن و هر بخش را به صفحهٔ متناظر در PDF ارجاع بده.").arg(pdfName);
            }
        }
    }
    return notes.join(QLatin1Char('\n'));
}

QString defaultTemplateBodyFa(const QString &presetId)
{
    const QString asrRules = QStringLiteral(
        "### قوانین پردازش متن خام (ASR)\n"
        "- این متن خروجی آفلاین تبدیل گفتار به متن است و ممکن است خطای شنیداری یا شکست جمله داشته باشد؛ خطاها را با تکیه بر بافت علمی درس اصلاح کن.\n"
        "- اصطلاحات تخصصی انگلیسی را با املای صحیح لاتین بنویس (مثلاً `Transfer Function` یا `Bode Plot`) و روابط گفتاری را به LaTeX تمیز (`$...$` و `$$...$$`) تبدیل کن.\n"
        "- **قانون ضدتوهم:** هیچ فرمول، عدد، تاریخ یا نکته‌ای را که در متن جلسه یا اسلایدها نیامده اختراع نکن؛ اگر عددی یا بخشی نامفهوم بود، صریحاً با `[نامشخص در صدا]` علامت بزن.\n"
        "{{CONTEXT_NOTES}}");

    const QString dataBlock = QStringLiteral("\n\n<lecture_material>\n{{STUDY_PACK}}\n</lecture_material>");

    if (presetId == QLatin1String("summary")) {
        return QStringLiteral(
            "تو یک دستیار آموزشی دقیق هستی. بر اساس محتوای جلسهٔ «{{TITLE}}» (مدت: {{DURATION}})، یک **خلاصهٔ اجرایی و نقشهٔ مرور سریع** بنویس:\n\n"
            "### ساختار خروجی\n"
            "۱. **چکیدهٔ یک‌صفحه‌ای:** هدف اصلی جلسه، مسائلی که حل شد و ۳ تا ۵ دستاورد کلیدی.\n"
            "۲. **جدول نقشهٔ زمانی مباحث:** جدول با ستون‌های `زمان | مبحث | نکتهٔ کلیدی` برای پرش سریع هنگام مرور.\n"
            "۳. **تکالیف، ددلاین‌ها و منابع:** تمام تاریخ‌های تحویل، رفرنس‌ها، تمرین‌ها و تذکرات اجرایی استاد در یک فهرست جداگانه (اگر موردی نبود بنویس «موردی مطرح نشد»).\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("exam")) {
        return QStringLiteral(
            "تو یک استاد دانشگاه و طراح سوال امتحانی هستی. بر اساس محتوای جلسهٔ «{{TITLE}}»، یک **بستهٔ آمادگی امتحان** تهیه کن:\n\n"
            "### ساختار خروجی\n"
            "۱. **تأکیدها و تله‌های امتحانی استاد:** تمام مقایسه‌ها، شروط برقراری روابط، نکات پرتکرار و مثال‌هایی که استاد رویشان مکث یا تأکید کرده است.\n"
            "۲. **۵ سوال مفهومی/تشریحی** (با برچسب سطح: پایه / متوسط / چالشی) که درک عمیق و چرایی را بسنجد.\n"
            "۳. **۳ سوال تحلیلی یا محاسباتی** استاندارد در سطح میان‌ترم/پایان‌ترم.\n"
            "۴. **پاسخ‌نامهٔ کلیدی و اشتباهات رایج:** در انتهای متن، پاسخ کوتاه و کلیدی هر سوال را همراه با دامِ رایج دانشجوها بنویس.\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("formulas")) {
        return QStringLiteral(
            "تو یک تدوین‌گر فنی فرمول‌نامه هستی. از جلسهٔ «{{TITLE}}» یک **فرمول‌نامه و واژه‌نامهٔ دوزبانهٔ استاندارد** استخراج کن:\n\n"
            "### ساختار خروجی\n"
            "۱. **جدول فرمول‌ها و روابط کلیدی** (دسته‌بندی‌شده بر اساس مبحث) با ستون‌های:\n"
            "   `نام رابطه | فرمول (LaTeX) | تعریف نمادها و واحدها | شرط اعتبار و فرضیات`\n"
            "۲. **قواعد طراحی، تقریب‌ها و حالات حدی:** اگر تقریب یا شرط مرزی خاصی گفته شده، در بولت‌های کوتاه و دقیق بیاور.\n"
            "۳. **جدول واژه‌نامهٔ دوزبانه:** `اصطلاح فارسی | English Term | توضیح دقیق یک‌خطی`.\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("anki")) {
        return QStringLiteral(
            "تو متخصص طراحی فلش‌کارت یادگیری فعال (Anki) هستی. از جلسهٔ «{{TITLE}}» بین **۱۵ تا ۲۵ فلش‌کارت اتمی** بساز.\n\n"
            "### قوانین فرمت Import مستقیم Anki\n"
            "- خروجی را داخل **یک بلوک کد واحد** با هدرهای رسمی Anki 2.1.54+ بنویس:\n"
            "  ```text\n"
            "  #separator:tab\n"
            "  #html:true\n"
            "  #tags column:3\n"
            "  ```\n"
            "- هر سطر دقیقاً ۳ ستون با `<TAB>` داشته باشد: `Front<TAB>Back<TAB>Tags` (تگ‌ها با فاصله و بدون فاصلهٔ داخل هر تگ، مثلاً `lecture_notes formula`).\n"
            "- داخل `Front` و `Back` هرگز از خط جدید خام (Enter) یا کاراکتر Tab استفاده نکن؛ برای شکست خط از `<br>` استفاده کن.\n"
            "- فرمول‌ها را حتماً با سینتکس MathJax بنویس: `\\(...\\)` برای درون‌خطی و `\\[...\\]` برای نمایشی.\n"
            "- ترکیب کارت‌ها در ۳ لایه باشد: **یادآوری تعریف/فرمول**، **شهود و اثر تغییر پارامترها**، و **شروط مرزی / تلهٔ امتحانی**.\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("quarto")) {
        return QStringLiteral(
            "تو نویسندهٔ حرفه‌ای جزوه‌های دانشگاهی با **Quarto (`.qmd`) و XeLaTeX/XePersian** هستی. جلسهٔ «{{TITLE}}» را به یک فایل `.qmd` تمیز و آمادهٔ کامپایل تبدیل کن:\n\n"
            "### ساختار خروجی\n"
            "۱. با یک هدر YAML استاندارد Quarto شروع کن (`title`، `lang: fa`، `dir: rtl`، `format: pdf` با `pdf-engine: xelatex`).\n"
            "۲. متن را با سرفصل‌های `##` و `###` به فارسی علمی روان (با رعایت نیم‌فاصله و نگارش استاندارد) تنظیم کن و هیچ مثال یا نکتهٔ علمی را حذف نکن.\n"
            "۳. برای نکات کلیدی، تله‌های امتحانی و مثال‌های حل‌شده از Calloutهای رسمی Quarto استفاده کن (`::: {.callout-note}`، `::: {.callout-tip}`، `::: {.callout-warning}`).\n"
            "۴. تمام معادلات را با LaTeX تمیز بنویس و جدول‌های مقایسه‌ای را با Markdown استاندارد تنظیم کن.\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("bilingual")) {
        return QStringLiteral(
            "تو مترجم تخصصی و مدرس دوزبانهٔ دانشگاهی هستی. بر اساس محتوای جلسهٔ «{{TITLE}}»، یک **جزوهٔ تطبیقی و ترجمهٔ علمی دوزبانه** تولید کن:\n\n"
            "### ساختار خروجی\n"
            "۱. اگر متن جلسه انگلیسی است، آن را به **فارسی علمی روان و دقیق** برگردان و اصطلاحات کلیدی انگلیسی را در اولین تکرار داخل پرانتز حفظ کن (و اگر متن فارسی است، مفاهیم کلیدی را با معادل دقیق انگلیسی و استاندارد کتاب درسی تطبیق بده).\n"
            "۲. هر بخش را با سرفصل دوزبانه تنظیم کن (مثلاً `## تحلیل پاسخ فرکانسی (Frequency Response Analysis)`).\n"
            "۳. در پایان هر بخش، یک باکس **تطبیق اصطلاحات** شامل کلمات کلیدی همان بخش (`فارسی ↔ English`) قرار بده تا دانشجو هنگام خواندن منبع اصلی یا امتحان انگلیسی کاملاً مسلط باشد.\n\n")
            + asrRules + dataBlock;
    }

    // Default: "notes" (Structured Lecture Notes)
    return QStringLiteral(
        "تو یک نویسندهٔ حرفه‌ای جزوهٔ دانشگاهی هستی. بر اساس محتوای جلسهٔ «{{TITLE}}» (مدت: {{DURATION}})، یک **جزوهٔ کامل، منسجم و استاندارد** به فارسی روان و علمی بنویس:\n\n"
        "### ساختار خروجی\n"
        "۱. **نمای کلی جلسه (۳ تا ۴ خط):** این جلسه چه مسئله‌ای را حل می‌کند و جایگاهش در درس چیست.\n"
        "۲. **بدنهٔ درس به تفکیک سرفصل‌ها:** لحن محاوره‌ای را به نثر علمی دقیق و خوانا تبدیل کن بدون آنکه هیچ نکتهٔ فنی، شرط یا مثالی حذف شود.\n"
        "۳. **مثال‌های حل‌شده:** هر مثال کلاس را به شکل «صورت مسئله → فرضیات → گام‌های حل → نتیجه» مرتب کن.\n"
        "۴. **جمع‌بندی و شهود مهندسی:** در انتهای هر بخش مهم، یک باکس کوتاه «نکتهٔ کلیدی / تلهٔ رایج» بگذار.\n\n")
        + asrRules + dataBlock;
}

QString defaultTemplateBodyEn(const QString &presetId)
{
    const QString asrRules = QStringLiteral(
        "### Raw ASR Transcript Rules\n"
        "- The input is an offline speech-to-text transcript and may contain minor recognition errors or broken spoken phrasing; repair them using technical context.\n"
        "- Preserve exact domain terminology and format all spoken equations in clean LaTeX (`$...$` and `$$...$$`).\n"
        "- **Anti-hallucination rule:** Never invent equations, numbers, dates, or claims absent from the lecture material; mark unclear spoken values explicitly as `[unclear in audio]`.\n"
        "{{CONTEXT_NOTES}}");

    const QString dataBlock = QStringLiteral("\n\n<lecture_material>\n{{STUDY_PACK}}\n</lecture_material>");

    if (presetId == QLatin1String("summary")) {
        return QStringLiteral(
            "You are a precise academic assistant. Based on \"{{TITLE}}\" (Duration: {{DURATION}}), produce an **Executive Summary & Rapid Review Map**:\n\n"
            "### Output Structure\n"
            "1. **One-Page Executive Summary:** Core objective of the session, main problems addressed, and 3–5 key takeaways.\n"
            "2. **Chronological Topic Table:** `Timestamp | Topic | Core Takeaway` for rapid navigation and review.\n"
            "3. **Assignments, Deadlines & References:** Separate checklist of all homework, dates, textbooks/papers, and instructor announcements (write \"None mentioned\" if absent).\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("exam")) {
        return QStringLiteral(
            "You are a university instructor and exam writer. Based on \"{{TITLE}}\", build an **Exam Preparation Pack**:\n\n"
            "### Output Structure\n"
            "1. **Instructor Emphasis & Exam Traps:** Every comparison, validity assumption, recurring warning, and worked example emphasized in class.\n"
            "2. **5 Conceptual Questions** (tagged Basic / Medium / Challenging) testing deep understanding.\n"
            "3. **3 Analytical or Calculation Questions** at midterm/final exam rigor.\n"
            "4. **Answer Key & Common Pitfalls:** Concise step-by-step solutions and typical student mistakes at the end.\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("formulas")) {
        return QStringLiteral(
            "You are a technical reference editor. Extract a publication-clean **Formula Sheet & Glossary** from \"{{TITLE}}\":\n\n"
            "### Output Structure\n"
            "1. **Categorized Formula Table:** `Name | Equation (LaTeX) | Symbols & Units | Validity Conditions & Assumptions`.\n"
            "2. **Design Rules, Approximations & Limiting Cases:** Concise bullets for every rule of thumb or boundary condition discussed.\n"
            "3. **Technical Glossary Table:** `Term | Exact Spelling / Symbol | One-line Definition`.\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("anki")) {
        return QStringLiteral(
            "You are an expert in spaced-repetition active recall (Anki). Generate **15 to 25 atomic flashcards** from \"{{TITLE}}\".\n\n"
            "### Direct Anki Import Format Rules\n"
            "- Output everything inside **one single code block** starting with official Anki 2.1.54+ headers:\n"
            "  ```text\n"
            "  #separator:tab\n"
            "  #html:true\n"
            "  #tags column:3\n"
            "  ```\n"
            "- Every card line must have exactly 3 `<TAB>`-separated columns: `Front<TAB>Back<TAB>Tags` (space-separated tags with no spaces inside a tag).\n"
            "- Never put raw newlines or tabs inside `Front` or `Back`; use `<br>` for line breaks.\n"
            "- Use MathJax syntax for formulas: `\\(...\\)` inline and `\\[...\\]` display.\n"
            "- Balance cards across 3 layers: **Core Recall**, **Intuition / Parameter Scaling**, and **Boundary Conditions / Exam Traps**.\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("quarto")) {
        return QStringLiteral(
            "You are an expert author of **Quarto (`.qmd`) / XeLaTeX** university lecture booklets. Convert \"{{TITLE}}\" into a clean, ready-to-render `.qmd` document:\n\n"
            "### Output Structure\n"
            "1. Start with a valid Quarto YAML frontmatter (`title`, `format: pdf`, `pdf-engine: xelatex`, `toc: true`).\n"
            "2. Structure sections cleanly with `##` / `###` headings in crisp academic prose without omitting technical details or worked examples.\n"
            "3. Use native Quarto callouts (`::: {.callout-note}`, `::: {.callout-tip}`, `::: {.callout-warning}`) for key takeaways, derivations, and exam traps.\n"
            "4. Format all mathematics in clean LaTeX and comparisons in standard Markdown tables.\n\n")
            + asrRules + dataBlock;
    }

    if (presetId == QLatin1String("bilingual")) {
        return QStringLiteral(
            "You are a bilingual technical educator and translator. Create a **Bilingual Study & Terminology Adaptation** from \"{{TITLE}}\":\n\n"
            "### Output Structure\n"
            "1. Produce clear academic study notes in the target language while preserving exact original technical terms in parentheses on first mention.\n"
            "2. Use bilingual headings (e.g. `## Frequency Response Analysis (تحلیل پاسخ فرکانسی)`).\n"
            "3. End each major section with a compact **Terminology Bridge** table mapping native phrasing to canonical textbook terminology.\n\n")
            + asrRules + dataBlock;
    }

    // Default: "notes"
    return QStringLiteral(
        "You are an expert university lecture-note writer. Turn \"{{TITLE}}\" (Duration: {{DURATION}}) into **complete, structured, publication-grade lecture notes**:\n\n"
        "### Output Structure\n"
        "1. **Session Overview (3–4 lines):** Core problem solved in this lecture and how it fits into the course.\n"
        "2. **Structured Sections:** Convert spoken delivery into crisp academic prose under clear headings without dropping any technical detail, condition, or example.\n"
        "3. **Worked Examples:** Present each class example as `Problem → Assumptions → Step-by-Step Solution → Result`.\n"
        "4. **Key Intuition & Pitfalls:** Add a brief takeaway/pitfall callout at the end of each major topic.\n\n")
        + asrRules + dataBlock;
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

QString collapseExcessBlankLines(QString text)
{
    static const QRegularExpression multiBlank(QStringLiteral(R"(\n{3,})"));
    text.replace(multiBlank, QStringLiteral("\n\n"));
    return text.trimmed();
}

} // namespace

QVector<BuiltInAiPromptInfo> builtInAiPromptList()
{
    return {
        {
            QStringLiteral("notes"),
            QStringLiteral("Structured Lecture Notes"),
            QStringLiteral("جزوهٔ ساختاریافتهٔ کلاس"),
            QStringLiteral("Clean headings, LaTeX equations, worked examples & intuition"),
            QStringLiteral("سرفصل‌بندی، فرمول‌های LaTeX، مثال‌های گام‌به‌گام و شهود")
        },
        {
            QStringLiteral("summary"),
            QStringLiteral("Executive Summary & Timeline"),
            QStringLiteral("خلاصهٔ اجرایی و نقشهٔ زمانی"),
            QStringLiteral("1-page overview, timestamped topic table & deadlines"),
            QStringLiteral("چکیدهٔ یک‌صفحه‌ای، جدول زمانی مباحث و تکالیف")
        },
        {
            QStringLiteral("exam"),
            QStringLiteral("Exam Hints & Practice Questions"),
            QStringLiteral("نکات امتحانی و بانک سوال"),
            QStringLiteral("Instructor traps + 8 tiered conceptual & problem Q&A"),
            QStringLiteral("تله‌های امتحانی + ۸ سوال مفهومی و تحلیلی با پاسخ")
        },
        {
            QStringLiteral("formulas"),
            QStringLiteral("Formula Sheet & Glossary"),
            QStringLiteral("فرمول‌نامه و واژه‌نامهٔ دوزبانه"),
            QStringLiteral("LaTeX equations, units, assumptions & terminology table"),
            QStringLiteral("جدول فرمول‌ها، واحدها، شروط اعتبار و واژه‌نامه")
        },
        {
            QStringLiteral("anki"),
            QStringLiteral("Anki Flashcards (TSV)"),
            QStringLiteral("فلش‌کارت آنکی (TSV)"),
            QStringLiteral("Anki 2.1.54+ headers, 3-layer atomic cards & MathJax"),
            QStringLiteral("هدر رسمی آنکی، کارت‌های اتمی ۳ لایه و MathJax")
        },
        {
            QStringLiteral("quarto"),
            QStringLiteral("Quarto / XeLaTeX Booklet (.qmd)"),
            QStringLiteral("جزوهٔ Quarto / XeLaTeX"),
            QStringLiteral("Ready-to-compile .qmd with YAML, callouts & LaTeX"),
            QStringLiteral("فایل .qmd آمادهٔ کامپایل با YAML، باکس نکته و LaTeX")
        },
        {
            QStringLiteral("bilingual"),
            QStringLiteral("Bilingual Study & Terminology"),
            QStringLiteral("ترجمه و تطبیق دوزبانه"),
            QStringLiteral("Academic adaptation preserving exact technical terms"),
            QStringLiteral("برگردان علمی دوزبانه با حفظ اصطلاحات دقیق کتاب درسی")
        }
    };
}

QString defaultAiPromptTemplate(const QString &presetId, const QString &language)
{
    const QString normPreset = presetId.trimmed().toLower();
    return isEnglishLanguage(language)
        ? defaultTemplateBodyEn(normPreset)
        : defaultTemplateBodyFa(normPreset);
}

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

int countPromptWords(const QString &text)
{
    int words = 0;
    bool inWord = false;
    for (const QChar ch : text) {
        if (ch.isSpace()) {
            inWord = false;
        } else if (!inWord) {
            inWord = true;
            ++words;
        }
    }
    return words;
}

int estimatePromptTokens(const QString &text)
{
    if (text.isEmpty()) {
        return 0;
    }
    int asciiChars = 0;
    int nonAsciiChars = 0;
    for (const QChar ch : text) {
        if (ch.unicode() <= 0x007F) {
            ++asciiChars;
        } else {
            ++nonAsciiChars;
        }
    }
    const double estimated = (static_cast<double>(asciiChars) / 4.0)
                             + (static_cast<double>(nonAsciiChars) / 2.3);
    return std::max(1, static_cast<int>(std::ceil(estimated)));
}

AlignedStudySections alignStudyContentToSlides(const StudyExportInput &input)
{
    AlignedStudySections result;
    if (input.slides.isEmpty()) {
        return result;
    }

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

    const double totalDur = sanitizeTimeSec(input.totalDurationSec);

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

    out.append(en ? QStringLiteral("\n## Slide Index\n\n") : QStringLiteral("\n## فهرست اسلایدها\n\n"));
    for (const AlignedStudySlide &item : aligned.slides) {
        out.append(QStringLiteral("- "));
        out.append(formatSlideHeading(item, input.includeTimestamps, en));
        out.append(QLatin1Char('\n'));
    }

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

RenderedPromptResult renderAiPromptTemplate(const QString &templateBody,
                                            const StudyExportInput &input)
{
    RenderedPromptResult res;
    const QString studyMarkdown = formatStudyMarkdown(input);
    if (studyMarkdown.isEmpty()) {
        return res;
    }

    const bool en = isEnglishLanguage(input.language);
    const QString title = sanitizeClassTitle(input.classTitle, en);
    const QString durationStr = (std::isfinite(input.totalDurationSec) && input.totalDurationSec > 0.0)
                                    ? formatStudyTimestamp(input.totalDurationSec)
                                    : (en ? QStringLiteral("Unknown") : QStringLiteral("نامشخص"));
    const QString flatTranscript = formatTranscriptBody(input.segments, input.includeTimestamps);
    const QString flatChat = input.includeChat
                                 ? formatChatBody(input.chatMessages, input.includeTimestamps)
                                 : QString();
    const QString slidesIndex = formatSlidesIndexBody(input, en);
    const QString contextNotes = buildDynamicContextNotes(input, en);
    const QString companionPdf = input.companionPdfFileName.trimmed();
    const QString wordCountStr = QString::number(countPromptWords(flatTranscript));
    const QString langLabel = en ? QStringLiteral("English") : QStringLiteral("فارسی");

    QString body = templateBody.trimmed();
    if (body.isEmpty()) {
        body = defaultAiPromptTemplate(QStringLiteral("notes"), input.language);
    }

    const bool referencesMaterial = body.contains(QStringLiteral("{{STUDY_PACK}}"))
                                    || body.contains(QStringLiteral("{{TRANSCRIPT}}"));

    QString rendered = body;
    rendered.replace(QStringLiteral("{{TITLE}}"), title);
    rendered.replace(QStringLiteral("{{DURATION}}"), durationStr);
    rendered.replace(QStringLiteral("{{COMPANION_PDF}}"), companionPdf);
    rendered.replace(QStringLiteral("{{WORD_COUNT}}"), wordCountStr);
    rendered.replace(QStringLiteral("{{LANGUAGE}}"), langLabel);
    rendered.replace(QStringLiteral("{{CONTEXT_NOTES}}"), contextNotes);
    rendered.replace(QStringLiteral("{{SLIDES_INDEX}}"), slidesIndex);
    rendered.replace(QStringLiteral("{{CHAT}}"), flatChat);
    rendered.replace(QStringLiteral("{{TRANSCRIPT}}"), flatTranscript);
    rendered.replace(QStringLiteral("{{STUDY_PACK}}"), studyMarkdown);

    if (!referencesMaterial) {
        rendered = collapseExcessBlankLines(rendered);
        rendered.append(QStringLiteral("\n\n---\n\n<lecture_material>\n"));
        rendered.append(studyMarkdown.trimmed());
        rendered.append(QStringLiteral("\n</lecture_material>"));
        res.appendedFallbackMaterial = true;
    } else {
        rendered = collapseExcessBlankLines(rendered);
    }

    res.text = rendered;
    res.instructionOnly = buildFileAttachmentPrompt(body, input, QString());
    res.charCount = static_cast<int>(res.text.size());
    res.wordCount = countPromptWords(res.text);
    res.estimatedTokens = estimatePromptTokens(res.text);
    return res;
}

QString buildFileAttachmentPrompt(const QString &templateBody,
                                  const StudyExportInput &input,
                                  const QString &savedFileName)
{
    const bool en = isEnglishLanguage(input.language);
    const QString title = sanitizeClassTitle(input.classTitle, en);
    const QString durationStr = (std::isfinite(input.totalDurationSec) && input.totalDurationSec > 0.0)
                                    ? formatStudyTimestamp(input.totalDurationSec)
                                    : (en ? QStringLiteral("Unknown") : QStringLiteral("نامشخص"));
    const QString flatTranscript = formatTranscriptBody(input.segments, input.includeTimestamps);
    const QString slidesIndex = formatSlidesIndexBody(input, en);
    const QString contextNotes = buildDynamicContextNotes(input, en);
    const QString companionPdf = input.companionPdfFileName.trimmed();
    const QString wordCountStr = QString::number(countPromptWords(flatTranscript));
    const QString langLabel = en ? QStringLiteral("English") : QStringLiteral("فارسی");

    QString body = templateBody.trimmed();
    if (body.isEmpty()) {
        body = defaultAiPromptTemplate(QStringLiteral("notes"), input.language);
    }

    const QString cleanFile = savedFileName.trimmed();
    const QString attachmentPointer = en
        ? (cleanFile.isEmpty()
               ? QStringLiteral("[Full lecture transcript, slides, and class chat are provided in the attached Markdown file.]")
               : QStringLiteral("[Full lecture transcript, slides, and class chat are provided in the attached file `%1`. Read the attached file carefully and follow all instructions above.]").arg(cleanFile))
        : (cleanFile.isEmpty()
               ? QStringLiteral("[متن کامل گفتار جلسه، فهرست اسلایدها و چت کلاس در فایل Markdown پیوست‌شده قرار دارد.]")
               : QStringLiteral("[متن کامل گفتار جلسه، فهرست اسلایدها و چت کلاس در فایل پیوست‌شده `%1` قرار دارد. لطفاً فایل پیوست‌شده را کامل بخوان و دقیقاً طبق دستورالعمل بالا عمل کن.]").arg(cleanFile));

    // Remove enclosing <lecture_material>...</lecture_material> wrapper if it only wraps {{STUDY_PACK}} or {{TRANSCRIPT}}
    static const QRegularExpression wrappedMaterialRe(
        QStringLiteral(R"(<lecture_material>\s*\{\{(?:STUDY_PACK|TRANSCRIPT)\}\}\s*</lecture_material>)"));
    QString out = body;
    bool replacedMaterial = false;
    if (wrappedMaterialRe.match(out).hasMatch()) {
        out.replace(wrappedMaterialRe, attachmentPointer);
        replacedMaterial = true;
    }

    if (out.contains(QStringLiteral("{{STUDY_PACK}}"))) {
        out.replace(QStringLiteral("{{STUDY_PACK}}"), attachmentPointer);
        replacedMaterial = true;
    }
    if (out.contains(QStringLiteral("{{TRANSCRIPT}}"))) {
        out.replace(QStringLiteral("{{TRANSCRIPT}}"), attachmentPointer);
        replacedMaterial = true;
    }
    out.replace(QStringLiteral("{{CHAT}}"), QString());
    out.replace(QStringLiteral("{{SLIDES_INDEX}}"), slidesIndex);
    out.replace(QStringLiteral("{{TITLE}}"), title);
    out.replace(QStringLiteral("{{DURATION}}"), durationStr);
    out.replace(QStringLiteral("{{COMPANION_PDF}}"), companionPdf);
    out.replace(QStringLiteral("{{WORD_COUNT}}"), wordCountStr);
    out.replace(QStringLiteral("{{LANGUAGE}}"), langLabel);
    out.replace(QStringLiteral("{{CONTEXT_NOTES}}"), contextNotes);

    out = collapseExcessBlankLines(out);
    if (!replacedMaterial) {
        out.append(QStringLiteral("\n\n"));
        out.append(attachmentPointer);
    }
    return out;
}

QString buildAiStudyPrompt(const QString &presetId, const StudyExportInput &input)
{
    const QString tmpl = defaultAiPromptTemplate(presetId, input.language);
    return renderAiPromptTemplate(tmpl, input).text;
}

} // namespace LibreConnect
