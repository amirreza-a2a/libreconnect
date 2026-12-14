#include "WhiteboardEngine.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMetaObject>
#include <QMutex>
#include <QMutexLocker>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <QVariantMap>
#include <QXmlStreamReader>

#ifdef LIBRECONNECT_HAS_QTPDF
#include <QPdfDocument>
#endif

#include <algorithm>
#include <cmath>

namespace {
constexpr int kMaxCachedPdfPages = 12;
constexpr int kMaxPdfPageDimensionPx = 1920;
constexpr int kMaxPendingPdfPages = 3;

// Qt 6.4.2 PDFium is not safe for concurrent multi-threaded QPdfDocument calls
QMutex &pdfiumMutex()
{
    static QMutex m;
    return m;
}

QSize computeBoundedPageSize(const QSizeF &ptSize)
{
    double w = std::max(1.0, ptSize.width() * 144.0 / 72.0);
    double h = std::max(1.0, ptSize.height() * 144.0 / 72.0);
    const double maxSide = std::max(w, h);
    if (maxSide > static_cast<double>(kMaxPdfPageDimensionPx)) {
        const double scale = static_cast<double>(kMaxPdfPageDimensionPx) / maxSide;
        w *= scale;
        h *= scale;
    }
    return QSize(std::max(1, static_cast<int>(std::lround(w))),
                 std::max(1, static_cast<int>(std::lround(h))));
}
} // namespace

WhiteboardEngine::WhiteboardEngine(QObject *parent)
    : QObject(parent)
{
}

WhiteboardEngine::~WhiteboardEngine()
{
    m_alive->store(false, std::memory_order_release);
    cancelAllPdfProcesses();
}

const LibreConnect::PdfDocSlot *WhiteboardEngine::findSlot(int ctId) const noexcept
{
    if (ctId <= 0) {
        return nullptr;
    }
    const auto it = m_pdfSlots.constFind(ctId);
    return (it != m_pdfSlots.cend()) ? &it.value() : nullptr;
}

void WhiteboardEngine::cancelPdfProcessFor(int ctId)
{
    auto it = m_pdfSlots.find(ctId);
    if (it == m_pdfSlots.end()) {
        return;
    }
    ++it->jobGen;
    if (it->cancelFlag) {
        it->cancelFlag->store(true, std::memory_order_release);
        it->cancelFlag.reset();
    }
    if (it->process) {
        disconnect(it->process, nullptr, this, nullptr);
        if (it->process->state() != QProcess::NotRunning) {
            it->process->kill();
            it->process->waitForFinished(1000);
        }
        it->process->deleteLater();
        it->process = nullptr;
    }
    it->pendingPages.clear();
    it->loading = false;
}

void WhiteboardEngine::cancelAllPdfProcesses()
{
    const auto keys = m_pdfSlots.keys();
    for (int ctId : keys) {
        cancelPdfProcessFor(ctId);
    }
}

void WhiteboardEngine::reset()
{
    cancelAllPdfProcesses();

    m_extractedDir.clear();
    m_sourceZipDir.clear();
    m_systemSearchMessage.clear();
    m_catalog.clear();
    m_events.clear();
    m_contentSections.clear();
    m_pdfCtIds.clear();
    m_pdfSlots.clear();
    m_appliedIndex = -1;
    m_currentCtId = -1;
    m_currentWbPage = 0;
    m_nativeWidth = 800.0;
    m_nativeHeight = 600.0;
    m_currentPdfState = {};
    m_pointerVisible = false;
    m_pointerX = 50.0;
    m_pointerY = 50.0;
    m_pages.clear();
    m_lastWbPagePerCt.clear();
    m_activeShapes.clear();

    emit contentChanged();
    emit pdfStateChanged();
    emit frameChanged();
}

LibreConnect::ParsedWhiteboardData WhiteboardEngine::parseFromDirectory(const QString &extractedDir, const QDateTime &globalT0)
{
    LibreConnect::ParsedWhiteboardData out;
    out.extractedDir = extractedDir;

    QDir dir(extractedDir);
    if (dir.exists(QStringLiteral("indexstream.xml"))) {
        parseContentCatalog(dir.filePath(QStringLiteral("indexstream.xml")), out.catalog);
    }
    if (out.catalog.isEmpty() && dir.exists(QStringLiteral("mainstream.xml"))) {
        parseContentCatalog(dir.filePath(QStringLiteral("mainstream.xml")), out.catalog);
    }

    const QStringList ftFiles = dir.entryList({QStringLiteral("ftcontent*.xml")}, QDir::Files, QDir::Size);
    if (!ftFiles.isEmpty()) {
        parseFtContentXml(dir.filePath(ftFiles.first()),
                          globalT0,
                          out.events,
                          out.pdfEventCount,
                          out.whiteboardEventCount);
    }

    int lastSectionCt = -999;
    for (const auto &ev : out.events) {
        if (ev.kind == LibreConnect::ContentEvent::Kind::SwitchContent && ev.ctId > 0) {
            const auto infoIt = out.catalog.constFind(ev.ctId);
            const bool hasInfo = (infoIt != out.catalog.cend());
            const bool isPdf = hasInfo && (infoIt->type == QStringLiteral("pdf2swf"));
            if (isPdf && !out.pdfCtIds.contains(ev.ctId)) {
                out.pdfCtIds.push_back(ev.ctId);
            }
            if (ev.ctId != lastSectionCt) {
                lastSectionCt = ev.ctId;
                QVariantMap sec;
                sec.insert(QStringLiteral("ctId"), ev.ctId);
                sec.insert(QStringLiteral("timeSec"), ev.timeSec);
                const QString label = (hasInfo && !infoIt->name.isEmpty())
                                          ? infoIt->name
                                          : QObject::tr("محتوای #%1").arg(ev.ctId);
                sec.insert(QStringLiteral("label"), label);
                sec.insert(QStringLiteral("isPdf"), isPdf);
                out.contentSections.push_back(sec);
            }
        }
    }

    return out;
}

void WhiteboardEngine::applyParsedData(LibreConnect::ParsedWhiteboardData &&data, const QString &sourceZipDir)
{
    reset();
    m_extractedDir = std::move(data.extractedDir);
    m_sourceZipDir = sourceZipDir;
    m_catalog = std::move(data.catalog);
    m_events = std::move(data.events);
    m_contentSections = std::move(data.contentSections);
    m_pdfCtIds = std::move(data.pdfCtIds);

    for (int ctId : m_pdfCtIds) {
        LibreConnect::PdfDocSlot slot;
        slot.ctId = ctId;
        const auto infoIt = m_catalog.constFind(ctId);
        if (infoIt != m_catalog.cend()) {
            slot.expectedName = infoIt->name;
            slot.downloadUrl = infoIt->downloadUrl;
        }
        m_pdfSlots.insert(ctId, std::move(slot));
    }

    emit contentChanged();
    emit pdfStateChanged();
    updatePosition(0.0);

    // Privacy-first: ONLY load previously user-approved PDFs; never scan filesystem without explicit consent
    if (!m_pdfCtIds.isEmpty()) {
        loadRememberedPdfsOnly();
        if (hasMissingPdfs()) {
            emit missingPdfsDetected();
        }
    }
}

void WhiteboardEngine::loadRememberedPdfsOnly()
{
    QSettings settings;
    for (int ctId : m_pdfCtIds) {
        const auto *slot = findSlot(ctId);
        if (!slot || slot->expectedName.isEmpty()) {
            continue;
        }
        const QString savedPath = settings.value(QStringLiteral("pdfMappings/%1").arg(slot->expectedName)).toString();
        if (!savedPath.isEmpty() && QFileInfo::exists(savedPath)) {
            loadLocalPdf(savedPath, ctId);
        }
    }
}

bool WhiteboardEngine::searchSystemForPdf(int targetCtId)
{
    const int ctId = resolveTargetPdfCtId(targetCtId);
    const auto *slot = findSlot(ctId);
    if (!slot || slot->expectedName.isEmpty()) {
        return false;
    }
    const QString expected = slot->expectedName;

    QStringList candidateDirs;
    if (!m_sourceZipDir.isEmpty()) {
        candidateDirs.push_back(m_sourceZipDir);
    }
    const QString dlDir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (!dlDir.isEmpty()) {
        if (!candidateDirs.contains(dlDir)) candidateDirs.push_back(dlDir);
        const QString lcDl = QDir(dlDir).filePath(QStringLiteral("LibreConnect"));
        if (!candidateDirs.contains(lcDl)) candidateDirs.push_back(lcDl);
    }
    const QString docDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    if (!docDir.isEmpty() && !candidateDirs.contains(docDir)) {
        candidateDirs.push_back(docDir);
    }

    for (const QString &dirPath : candidateDirs) {
        QDir d(dirPath);
        if (!d.exists()) {
            continue;
        }
        const QString exact = d.filePath(expected);
        if (QFileInfo::exists(exact)) {
            m_systemSearchMessage = tr("فایل %1 پیدا شد و در حال بارگذاری است.").arg(expected);
            emit pdfStateChanged();
            loadLocalPdf(exact, ctId);
            return true;
        }
        const QStringList pdfs = d.entryList({QStringLiteral("*.pdf")}, QDir::Files);
        for (const QString &f : pdfs) {
            if (f.compare(expected, Qt::CaseInsensitive) == 0) {
                m_systemSearchMessage = tr("فایل %1 پیدا شد و در حال بارگذاری است.").arg(f);
                emit pdfStateChanged();
                loadLocalPdf(d.filePath(f), ctId);
                return true;
            }
        }
    }

    m_systemSearchMessage = tr("فایل «%1» در پوشهٔ کلاس، Downloads و Documents پیدا نشد.").arg(expected);
    emit pdfStateChanged();
    return false;
}

bool WhiteboardEngine::hasMissingPdfs() const
{
    return firstMissingPdfCtId() > 0;
}

int WhiteboardEngine::firstMissingPdfCtId() const
{
    for (int ctId : m_pdfCtIds) {
        const auto *slot = findSlot(ctId);
        if (slot && (slot->totalPageCount <= 0 && slot->pageFiles.isEmpty()) && !slot->loading) {
            return ctId;
        }
    }
    return -1;
}

int WhiteboardEngine::promptTargetPdfCtId() const
{
    if (const auto *slot = findSlot(m_currentCtId)) {
        if ((slot->totalPageCount <= 0 && slot->pageFiles.isEmpty()) && !slot->loading) {
            return m_currentCtId;
        }
    }
    return firstMissingPdfCtId();
}

QString WhiteboardEngine::promptTargetPdfName() const
{
    const auto *slot = findSlot(promptTargetPdfCtId());
    return slot ? slot->expectedName : QString();
}

QString WhiteboardEngine::promptTargetPdfDownloadUrl() const
{
    const auto *slot = findSlot(promptTargetPdfCtId());
    return slot ? slot->downloadUrl : QString();
}

int WhiteboardEngine::resolveTargetPdfCtId(int requestedCtId) const
{
    if (requestedCtId > 0 && m_pdfSlots.contains(requestedCtId)) {
        return requestedCtId;
    }
    if (m_currentCtId > 0 && m_pdfSlots.contains(m_currentCtId)) {
        return m_currentCtId;
    }
    if (!m_pdfCtIds.isEmpty()) {
        return m_pdfCtIds.constFirst();
    }
    return -1;
}

QString WhiteboardEngine::findPdftoppmExecutable()
{
    const QString appDir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_WIN
    const QString bundled = QDir(appDir).filePath(QStringLiteral("pdftoppm.exe"));
    if (QFileInfo::exists(bundled)) {
        return bundled;
    }
    const QString inPath = QStandardPaths::findExecutable(QStringLiteral("pdftoppm.exe"));
    return inPath.isEmpty() ? QStringLiteral("pdftoppm.exe") : inPath;
#else
    const QString bundled = QDir(appDir).filePath(QStringLiteral("pdftoppm"));
    if (QFileInfo::exists(bundled)) {
        return bundled;
    }
    const QString inPath = QStandardPaths::findExecutable(QStringLiteral("pdftoppm"));
    return inPath.isEmpty() ? QStringLiteral("pdftoppm") : inPath;
#endif
}

QDateTime WhiteboardEngine::parseStartTime(const QString &xmlPath)
{
    QFile file(xmlPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    const QString head = QString::fromUtf8(file.read(4096));
    static const QRegularExpression re(
        QStringLiteral(R"(([A-Z][a-z]{2}\s+[A-Z][a-z]{2}\s+\d{1,2}\s+\d{2}:\d{2}:\d{2}\s+\d{4}))"));
    const auto match = re.match(head);
    if (!match.hasMatch()) {
        return {};
    }
    const QLocale cLocale(QLocale::C);
    const QString raw = match.captured(1).simplified();
    QDateTime dt = cLocale.toDateTime(raw, QStringLiteral("ddd MMM d HH:mm:ss yyyy"));
    if (!dt.isValid()) {
        dt = cLocale.toDateTime(raw, QStringLiteral("ddd MMM dd HH:mm:ss yyyy"));
    }
    return dt;
}

void WhiteboardEngine::parseContentCatalog(const QString &xmlPath, QHash<int, LibreConnect::ContentInfo> &catalogOut)
{
    QFile file(xmlPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }

    struct CatalogFrame {
        QString ctIdStr;
        QString name;
        QString type;
        QString downloadUrl;
    };

    QVector<CatalogFrame> stack;
    QXmlStreamReader xml(&file);

    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QStringView tag = xml.name();
            if (tag == QLatin1String("Object")) {
                stack.push_back(CatalogFrame{});
            } else if (!stack.isEmpty()) {
                if (tag == QLatin1String("ctID")) {
                    stack.back().ctIdStr = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                } else if (tag == QLatin1String("theName")) {
                    stack.back().name = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                } else if (tag == QLatin1String("theType")) {
                    stack.back().type = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                } else if (tag == QLatin1String("downloadUrl")) {
                    stack.back().downloadUrl = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                }
            }
        } else if (token == QXmlStreamReader::EndElement) {
            if (xml.name() == QLatin1String("Object") && !stack.isEmpty()) {
                const CatalogFrame frame = stack.takeLast();
                bool ok = false;
                const int ctId = frame.ctIdStr.toInt(&ok);
                if (ok && ctId > 0 && !frame.name.isEmpty()) {
                    LibreConnect::ContentInfo info;
                    info.ctId = ctId;
                    info.name = frame.name;
                    info.type = frame.type;
                    info.downloadUrl = frame.downloadUrl;
                    if (info.type.isEmpty() && info.name.contains(QStringLiteral("Whiteboard"), Qt::CaseInsensitive)) {
                        info.type = QStringLiteral("whiteboard");
                    }
                    catalogOut.insert(ctId, std::move(info));
                }
            }
        }
    }

    if (xml.hasError()) {
        qWarning() << "Content catalog XML parse error in" << xmlPath << ":" << xml.errorString();
    }
}

LibreConnect::PdfViewState WhiteboardEngine::parseMemento(const QString &memento)
{
    LibreConnect::PdfViewState st;
    if (memento.isEmpty()) {
        return st;
    }
    bool hasBottomPage = false;
    const QStringList parts = memento.split(QLatin1Char('|'), Qt::SkipEmptyParts);
    for (const QString &p : parts) {
        const qsizetype dash = p.indexOf(QLatin1Char('-'));
        if (dash <= 0) {
            continue;
        }
        const QString key = p.left(dash);
        const QString val = p.mid(dash + 1);
        if (key == QStringLiteral("tPgNum")) {
            st.pageNum = std::max(0, val.toInt());
            st.valid = true;
        } else if (key == QStringLiteral("bPgNum")) {
            st.bottomPageNum = std::max(0, val.toInt());
            hasBottomPage = true;
        } else if (key == QStringLiteral("tPgPct")) {
            st.topPct = val.isEmpty() ? 0.0 : std::clamp(val.toDouble(), 0.0, 1.0);
        } else if (key == QStringLiteral("bPgPct")) {
            st.bottomPct = val.isEmpty() ? 1.0 : std::clamp(val.toDouble(), 0.0, 1.0);
        } else if (key == QStringLiteral("AR")) {
            const double ar = val.toDouble();
            if (ar > 0.2 && ar < 5.0) {
                st.aspectRatio = ar;
            }
        } else if (key == QStringLiteral("zmR")) {
            const double z = val.toDouble();
            if (z > 0.1 && z < 10.0) {
                st.zoomRatio = z;
            }
        } else if (key == QStringLiteral("rotn")) {
            st.rotation = val.toInt();
        }
    }
    if (!hasBottomPage || st.bottomPageNum < st.pageNum) {
        st.bottomPageNum = st.pageNum;
    }
    return st;
}

QColor WhiteboardEngine::colorFromAdobeInt(const QString &str, bool *ok)
{
    bool parsed = false;
    const qint64 val = static_cast<qint64>(std::llround(str.toDouble(&parsed)));
    if (ok) {
        *ok = parsed;
    }
    if (!parsed || val < 0 || val > 0xFFFFFF) {
        return {};
    }
    return QColor((val >> 16) & 0xFF, (val >> 8) & 0xFF, val & 0xFF);
}

void WhiteboardEngine::parseFtContentXml(const QString &xmlPath,
                                         const QDateTime &globalT0,
                                         QVector<LibreConnect::ContentEvent> &eventsOut,
                                         int &pdfEventsOut,
                                         int &wbEventsOut)
{
    QFile file(xmlPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }

    const QDateTime streamStart = parseStartTime(xmlPath);
    double streamBaseOffset = 0.0;
    if (globalT0.isValid() && streamStart.isValid()) {
        streamBaseOffset = std::max(0.0, static_cast<double>(globalT0.msecsTo(streamStart)) / 1000.0);
    }

    QXmlStreamReader xml(&file);
    int parseCtId = -1;

    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement() || xml.name() != QLatin1String("Message")) {
            continue;
        }

        const double msgTimeSec = streamBaseOffset + xml.attributes().value(QLatin1String("time")).toDouble() / 1000.0;
        QString method;
        QString eventName;

        while (!xml.atEnd()) {
            xml.readNext();
            if (xml.isEndElement() && xml.name() == QLatin1String("Message")) {
                break;
            }
            if (!xml.isStartElement()) {
                continue;
            }

            if (xml.name() == QLatin1String("Method")) {
                method = xml.readElementText().trimmed();
            } else if (xml.name() == QLatin1String("String") && eventName.isEmpty()) {
                eventName = xml.readElementText().trimmed();
            } else if (xml.name() == QLatin1String("Array") && method == QLatin1String("playEvent")) {
                const bool isContent = (eventName == QLatin1String("setContentSo"));
                const bool isPdf = (eventName == QLatin1String("setPdfContentSo"));
                const bool isPointer = (eventName == QLatin1String("setPointerSo"));
                const bool isWbMeta = (eventName == QLatin1String("setWBSo"));
                const bool isWbPage = eventName.startsWith(QLatin1String("set_WB_So_"));

                if (isPdf) {
                    ++pdfEventsOut;
                } else if (isWbMeta || isWbPage) {
                    ++wbEventsOut;
                }

                if (!isContent && !isPdf && !isPointer && !isWbMeta && !isWbPage) {
                    xml.skipCurrentElement();
                    continue;
                }

                int wbPageNum = 0;
                if (isWbPage) {
                    wbPageNum = eventName.mid(10).toInt();
                }

                LibreConnect::ContentEvent ptrEv;
                ptrEv.timeSec = msgTimeSec;
                ptrEv.kind = LibreConnect::ContentEvent::Kind::PointerUpdate;

                LibreConnect::ContentEvent wbMetaEv;
                wbMetaEv.timeSec = msgTimeSec;
                wbMetaEv.kind = LibreConnect::ContentEvent::Kind::WbPageChange;
                wbMetaEv.ctId = parseCtId;
                wbMetaEv.pageIdx = -1;
                wbMetaEv.nativeWidth = -1.0;
                wbMetaEv.nativeHeight = -1.0;

                while (!xml.atEnd()) {
                    xml.readNext();
                    if (xml.isEndElement() && xml.name() == QLatin1String("Array")) {
                        break;
                    }
                    if (!xml.isStartElement() || xml.name() != QLatin1String("Object")) {
                        continue;
                    }

                    QString code;
                    QString propName;
                    QString newValueStr;
                    LibreConnect::WbShape shape;
                    bool hasShape = false;

                    while (!xml.atEnd()) {
                        xml.readNext();
                        if (xml.isEndElement() && xml.name() == QLatin1String("Object")) {
                            break;
                        }
                        if (!xml.isStartElement()) {
                            continue;
                        }
                        if (xml.name() == QLatin1String("code")) {
                            code = xml.readElementText().trimmed();
                        } else if (xml.name() == QLatin1String("name")) {
                            propName = xml.readElementText().trimmed();
                        } else if (xml.name() == QLatin1String("newValue")) {
                            if (isWbPage && propName != QLatin1String("lastDepthOnPage") && propName != QLatin1String("tID")) {
                                shape.id = propName;
                                while (!xml.atEnd()) {
                                    xml.readNext();
                                    if (xml.isEndElement() && xml.name() == QLatin1String("newValue")) {
                                        break;
                                    }
                                    if (!xml.isStartElement()) {
                                        continue;
                                    }
                                    const QStringView tag = xml.name();
                                    if (tag == QLatin1String("type")) {
                                        shape.type = xml.readElementText().trimmed();
                                        hasShape = true;
                                    } else if (tag == QLatin1String("x")) {
                                        shape.x = xml.readElementText().toDouble();
                                    } else if (tag == QLatin1String("y")) {
                                        shape.y = xml.readElementText().toDouble();
                                    } else if (tag == QLatin1String("width")) {
                                        shape.width = xml.readElementText().toDouble();
                                    } else if (tag == QLatin1String("height")) {
                                        shape.height = xml.readElementText().toDouble();
                                    } else if (tag == QLatin1String("rotation")) {
                                        shape.rotation = xml.readElementText().toDouble();
                                    } else if (tag == QLatin1String("alpha")) {
                                        shape.alpha = xml.readElementText().toDouble();
                                    } else if (tag == QLatin1String("strokeWeight")) {
                                        shape.strokeWeight = std::max(1.0, xml.readElementText().toDouble());
                                    } else if (tag == QLatin1String("depth")) {
                                        shape.depth = xml.readElementText().toInt();
                                    } else if (tag == QLatin1String("strokeCol")) {
                                        const QColor c = colorFromAdobeInt(xml.readElementText().trimmed());
                                        if (c.isValid()) {
                                            shape.strokeColor = c;
                                        }
                                    } else if (tag == QLatin1String("fillCol")) {
                                        const QColor c = colorFromAdobeInt(xml.readElementText().trimmed());
                                        if (c.isValid()) {
                                            shape.fillColor = c;
                                            shape.hasFill = true;
                                        }
                                    } else if (tag == QLatin1String("htmlText")) {
                                        shape.text = xml.readElementText();
                                    } else if (tag == QLatin1String("pts")) {
                                        while (!xml.atEnd()) {
                                            xml.readNext();
                                            if (xml.isEndElement() && xml.name() == QLatin1String("pts")) {
                                                break;
                                            }
                                            if (xml.isStartElement() && xml.name() == QLatin1String("Object")) {
                                                double px = 0.0;
                                                double py = 0.0;
                                                while (!xml.atEnd()) {
                                                    xml.readNext();
                                                    if (xml.isEndElement() && xml.name() == QLatin1String("Object")) {
                                                        break;
                                                    }
                                                    if (xml.isStartElement()) {
                                                        if (xml.name() == QLatin1String("x")) {
                                                            px = xml.readElementText().toDouble();
                                                        } else if (xml.name() == QLatin1String("y")) {
                                                            py = xml.readElementText().toDouble();
                                                        } else {
                                                            xml.skipCurrentElement();
                                                        }
                                                    }
                                                }
                                                shape.points.push_back(QPointF(px, py));
                                            }
                                        }
                                    } else {
                                        xml.skipCurrentElement();
                                    }
                                }
                            } else {
                                newValueStr = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                            }
                        } else {
                            xml.skipCurrentElement();
                        }
                    }

                    if (isContent && propName == QLatin1String("ctID")) {
                        bool ok = false;
                        const int ct = newValueStr.toInt(&ok);
                        if (ok && ct > 0) {
                            parseCtId = ct;
                            LibreConnect::ContentEvent ev;
                            ev.timeSec = msgTimeSec;
                            ev.kind = LibreConnect::ContentEvent::Kind::SwitchContent;
                            ev.ctId = ct;
                            eventsOut.push_back(ev);
                        }
                    } else if (isPdf && propName == QLatin1String("memento") && !newValueStr.isEmpty()) {
                        const auto pdfSt = parseMemento(newValueStr);
                        if (pdfSt.valid) {
                            LibreConnect::ContentEvent ev;
                            ev.timeSec = msgTimeSec;
                            ev.kind = LibreConnect::ContentEvent::Kind::PdfState;
                            ev.ctId = parseCtId;
                            ev.pdfState = pdfSt;
                            eventsOut.push_back(ev);
                        }
                    } else if (isPointer) {
                        if (propName == QLatin1String("visible")) {
                            ptrEv.pointerVisible = (newValueStr == QLatin1String("true"));
                            ptrEv.hasPointerVisible = true;
                        } else if (propName == QLatin1String("x")) {
                            ptrEv.pointerX = newValueStr.toDouble();
                            ptrEv.hasPointerX = true;
                        } else if (propName == QLatin1String("y")) {
                            ptrEv.pointerY = newValueStr.toDouble();
                            ptrEv.hasPointerY = true;
                        }
                    } else if (isWbMeta) {
                        if (propName == QLatin1String("currentPage")) {
                            wbMetaEv.pageIdx = newValueStr.toInt();
                        } else if (propName == QLatin1String("nativeWidth")) {
                            const double w = newValueStr.toDouble();
                            if (w > 100.0) wbMetaEv.nativeWidth = w;
                        } else if (propName == QLatin1String("nativeHeight")) {
                            const double h = newValueStr.toDouble();
                            if (h > 100.0) wbMetaEv.nativeHeight = h;
                        }
                    } else if (isWbPage && propName != QLatin1String("lastDepthOnPage") && propName != QLatin1String("tID")) {
                        if (code == QLatin1String("delete")) {
                            LibreConnect::ContentEvent ev;
                            ev.timeSec = msgTimeSec;
                            ev.kind = LibreConnect::ContentEvent::Kind::WbShapeDelete;
                            ev.ctId = parseCtId;
                            ev.pageIdx = wbPageNum;
                            ev.shapeId = propName;
                            eventsOut.push_back(ev);
                        } else if (hasShape) {
                            LibreConnect::ContentEvent ev;
                            ev.timeSec = msgTimeSec;
                            ev.kind = LibreConnect::ContentEvent::Kind::WbShapeUpsert;
                            ev.ctId = parseCtId;
                            ev.pageIdx = wbPageNum;
                            ev.shapeId = propName;
                            ev.shape = std::move(shape);
                            eventsOut.push_back(ev);
                        }
                    }
                }

                if (isPointer && (ptrEv.hasPointerVisible || ptrEv.hasPointerX || ptrEv.hasPointerY)) {
                    eventsOut.push_back(ptrEv);
                }
                if (isWbMeta && (wbMetaEv.pageIdx >= 0 || wbMetaEv.nativeWidth > 0.0 || wbMetaEv.nativeHeight > 0.0)) {
                    wbMetaEv.ctId = parseCtId;
                    eventsOut.push_back(wbMetaEv);
                }
            } else {
                xml.skipCurrentElement();
            }
        }
    }

    if (xml.hasError()) {
        qWarning() << "Content XML parse error in" << xmlPath << ":" << xml.errorString();
    }

    std::stable_sort(eventsOut.begin(), eventsOut.end(), [](const auto &a, const auto &b) {
        return a.timeSec < b.timeSec;
    });
}

void WhiteboardEngine::updatePosition(double positionSec)
{
    if (m_events.isEmpty()) {
        return;
    }

    auto it = std::upper_bound(
        m_events.begin(),
        m_events.end(),
        positionSec,
        [](double t, const LibreConnect::ContentEvent &ev) { return t < ev.timeSec; });
    const int targetIdx = static_cast<int>(std::distance(m_events.begin(), it)) - 1;

    if (targetIdx == m_appliedIndex) {
        return;
    }

    const int prevCtId = m_currentCtId;
    if (targetIdx < m_appliedIndex) {
        rebuildStateUpTo(targetIdx);
    } else {
        for (int i = m_appliedIndex + 1; i <= targetIdx; ++i) {
            applyEvent(m_events[i]);
        }
        m_appliedIndex = targetIdx;
        refreshActiveShapesCache();
    }

    if (m_currentCtId != prevCtId) {
        emit pdfStateChanged();
    }
    emit frameChanged();
}

void WhiteboardEngine::rebuildStateUpTo(int eventIndex)
{
    m_currentCtId = -1;
    m_currentWbPage = 0;
    m_nativeWidth = 800.0;
    m_nativeHeight = 600.0;
    m_currentPdfState = {};
    m_pointerVisible = false;
    m_pointerX = 50.0;
    m_pointerY = 50.0;
    m_pages.clear();
    m_lastWbPagePerCt.clear();

    for (int i = 0; i <= eventIndex; ++i) {
        applyEvent(m_events[i]);
    }
    m_appliedIndex = eventIndex;
    refreshActiveShapesCache();
}

void WhiteboardEngine::applyEvent(const LibreConnect::ContentEvent &ev)
{
    switch (ev.kind) {
    case LibreConnect::ContentEvent::Kind::SwitchContent:
        m_currentCtId = ev.ctId;
        m_currentWbPage = m_lastWbPagePerCt.value(m_currentCtId, 0);
        break;
    case LibreConnect::ContentEvent::Kind::PdfState:
        m_currentPdfState = ev.pdfState;
        if (currentContentIsPdf()) {
            m_currentWbPage = m_currentPdfState.pageNum;
            m_lastWbPagePerCt.insert(m_currentCtId, m_currentWbPage);
        }
        break;
    case LibreConnect::ContentEvent::Kind::WbPageChange:
        if (ev.nativeWidth > 100.0) m_nativeWidth = ev.nativeWidth;
        if (ev.nativeHeight > 100.0) m_nativeHeight = ev.nativeHeight;
        if (ev.pageIdx >= 0) {
            m_currentWbPage = ev.pageIdx;
            if (m_currentCtId > 0) {
                m_lastWbPagePerCt.insert(m_currentCtId, m_currentWbPage);
            }
        }
        break;
    case LibreConnect::ContentEvent::Kind::WbShapeUpsert: {
        const int ct = (ev.ctId > 0) ? ev.ctId : m_currentCtId;
        m_pages[{ct, ev.pageIdx}].insert(ev.shapeId, ev.shape);
        break;
    }
    case LibreConnect::ContentEvent::Kind::WbShapeDelete: {
        const int ct = (ev.ctId > 0) ? ev.ctId : m_currentCtId;
        m_pages[{ct, ev.pageIdx}].remove(ev.shapeId);
        break;
    }
    case LibreConnect::ContentEvent::Kind::PointerUpdate:
        if (ev.hasPointerVisible) m_pointerVisible = ev.pointerVisible;
        if (ev.hasPointerX) m_pointerX = ev.pointerX;
        if (ev.hasPointerY) m_pointerY = ev.pointerY;
        break;
    }
}

void WhiteboardEngine::refreshActiveShapesCache()
{
    m_activeShapes = shapesForPage(m_currentCtId, m_currentWbPage);
}

QVector<LibreConnect::WbShape> WhiteboardEngine::shapesForPage(int ctId, int pageIdx) const
{
    QVector<LibreConnect::WbShape> out;
    const auto pageIt = m_pages.constFind({ctId, pageIdx});
    if (pageIt == m_pages.cend()) {
        return out;
    }
    const auto &pageMap = pageIt.value();
    out.reserve(pageMap.size());
    for (auto it = pageMap.cbegin(); it != pageMap.cend(); ++it) {
        out.push_back(it.value());
    }
    std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) {
        return a.depth < b.depth;
    });
    return out;
}

QString WhiteboardEngine::currentContentName() const
{
    if (m_currentCtId <= 0) {
        return tr("وایت‌برد");
    }
    const auto it = m_catalog.constFind(m_currentCtId);
    if (it != m_catalog.cend() && !it->name.isEmpty()) {
        return it->name;
    }
    return tr("وایت‌برد #%1").arg(m_currentCtId);
}

bool WhiteboardEngine::currentContentIsPdf() const
{
    if (m_currentCtId <= 0) {
        return false;
    }
    const auto it = m_catalog.constFind(m_currentCtId);
    return (it != m_catalog.cend()) && (it->type == QStringLiteral("pdf2swf"));
}

QString WhiteboardEngine::expectedPdfName() const
{
    const auto *slot = findSlot(resolveTargetPdfCtId());
    return slot ? slot->expectedName : QString();
}

QString WhiteboardEngine::expectedPdfDownloadUrl() const
{
    const auto *slot = findSlot(resolveTargetPdfCtId());
    return slot ? slot->downloadUrl : QString();
}

bool WhiteboardEngine::pdfLoading() const
{
    const auto *slot = findSlot(resolveTargetPdfCtId());
    return slot && slot->loading;
}

bool WhiteboardEngine::pdfLoaded() const
{
    const auto *slot = findSlot(resolveTargetPdfCtId());
    return slot && (slot->totalPageCount > 0 || !slot->pageFiles.isEmpty());
}

int WhiteboardEngine::pdfPageCount() const
{
    const auto *slot = findSlot(resolveTargetPdfCtId());
    if (!slot) {
        return 0;
    }
    return slot->totalPageCount > 0 ? slot->totalPageCount : static_cast<int>(slot->pageFiles.size());
}

QString WhiteboardEngine::pdfStatusMessage() const
{
    const auto *slot = findSlot(resolveTargetPdfCtId());
    return slot ? slot->statusMessage : QString();
}

int WhiteboardEngine::loadedPdfCount() const
{
    int count = 0;
    for (int ctId : m_pdfCtIds) {
        const auto *slot = findSlot(ctId);
        if (slot && (slot->totalPageCount > 0 || !slot->pageFiles.isEmpty())) {
            ++count;
        }
    }
    return count;
}

void WhiteboardEngine::loadLocalPdf(const QString &pdfPathOrUrl, int targetCtId)
{
    const int ctId = resolveTargetPdfCtId(targetCtId);
    if (ctId <= 0) {
        return;
    }

    QString localPath = pdfPathOrUrl.trimmed();
    if (localPath.startsWith(QStringLiteral("file://"))) {
        localPath = QUrl(localPath).toLocalFile();
    }
    const QFileInfo info(localPath);
    if (!info.exists() || !info.isFile()) {
        m_pdfSlots[ctId].statusMessage = tr("فایل PDF پیدا نشد.");
        emit pdfStateChanged();
        return;
    }
    if (m_extractedDir.isEmpty()) {
        m_pdfSlots[ctId].statusMessage = tr("ابتدا فایل زیپ کلاس را باز کنید.");
        emit pdfStateChanged();
        return;
    }

    cancelPdfProcessFor(ctId);

    auto &slot = m_pdfSlots[ctId];
    const quint64 gen = ++slot.jobGen;
    const QString absPath = info.absoluteFilePath();
    const QString fileName = info.fileName();

    // Remember user's chosen PDF path for this expected PDF filename
    if (!slot.expectedName.isEmpty()) {
        QSettings settings;
        settings.setValue(QStringLiteral("pdfMappings/%1").arg(slot.expectedName), absPath);
        settings.sync();
    }

    slot.sourcePdfPath = absPath;
    slot.totalPageCount = 0;
    slot.pageFiles.clear();
    slot.imageCache.clear();
    slot.imageCacheOrder.clear();
    slot.pendingPages.clear();
    slot.loading = true;
    slot.statusMessage = tr("در حال باز کردن %1...").arg(fileName);
    emit pdfStateChanged();

#ifdef LIBRECONNECT_HAS_QTPDF
    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    slot.cancelFlag = cancelFlag;

    const QPointer<WhiteboardEngine> self(this);
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;
    const int initialPage = std::max(0, m_currentPdfState.pageNum);

    // Lightweight metadata probe + render ONLY the currently visible page (zero full-book PNG dump!)
    QThread *worker = QThread::create([self, alive, cancelFlag, ctId, gen, absPath, fileName, initialPage]() {
        int pageCount = 0;
        QImage firstPageImg;
        int renderedPageIdx = -1;
        QString errMsg;

        {
            QMutexLocker lock(&pdfiumMutex());
            if (!alive->load(std::memory_order_acquire) || cancelFlag->load(std::memory_order_acquire)) {
                return;
            }
            QPdfDocument doc;
            if (doc.load(absPath) != QPdfDocument::Error::None) {
                errMsg = WhiteboardEngine::tr("باز کردن فایل PDF ناموفق بود.");
            } else {
                pageCount = doc.pageCount();
                if (pageCount > 0) {
                    renderedPageIdx = std::clamp(initialPage, 0, pageCount - 1);
                    const QSize pxSize = computeBoundedPageSize(doc.pagePointSize(renderedPageIdx));
                    firstPageImg = doc.render(renderedPageIdx, pxSize);
                }
            }
        }

        if (!alive->load(std::memory_order_acquire) || cancelFlag->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, cancelFlag, ctId, gen, pageCount, renderedPageIdx, firstPageImg, errMsg, fileName]() {
                    if (!alive->load(std::memory_order_acquire) || cancelFlag->load(std::memory_order_acquire) || !self) {
                        return;
                    }
                    auto it = self->m_pdfSlots.find(ctId);
                    if (it == self->m_pdfSlots.end() || it->jobGen != gen) {
                        return;
                    }
                    it->loading = false;
                    it->cancelFlag.reset();
                    if (!errMsg.isEmpty()) {
                        it->statusMessage = errMsg;
                    } else if (pageCount <= 0) {
                        it->statusMessage = WhiteboardEngine::tr("هیچ صفحه‌ای در فایل PDF یافت نشد.");
                    } else {
                        it->totalPageCount = pageCount;
                        it->loadedFileName = fileName;
                        if (renderedPageIdx >= 0 && !firstPageImg.isNull()) {
                            self->cacheRenderedPage(*it, renderedPageIdx, firstPageImg);
                        }
                        it->statusMessage = WhiteboardEngine::tr("%1 (%2 صفحه — بارگذاری هوشمند)").arg(fileName).arg(pageCount);
                    }
                    emit self->pdfStateChanged();
                    emit self->frameChanged();
                },
                Qt::QueuedConnection);
        }
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
#else
    // Async pdftoppm fallback — bounded resolution (-scale-to 1920)
    const QString outDirPath = m_extractedDir + QStringLiteral("/pdf_pages_ct%1_g%2").arg(ctId).arg(gen);
    QDir outDir(outDirPath);
    outDir.mkpath(QStringLiteral("."));

    auto *proc = new QProcess(this);
    slot.process = proc;
    const QString prefix = outDir.filePath(QStringLiteral("page"));

    connect(proc, &QProcess::errorOccurred, this, [this, ctId, gen, proc](QProcess::ProcessError) {
        auto it = m_pdfSlots.find(ctId);
        if (it == m_pdfSlots.end() || it->jobGen != gen || it->process != proc) {
            return;
        }
        it->loading = false;
        it->statusMessage = tr("ابزار pdftoppm پیدا نشد (بستهٔ poppler-utils را نصب کنید).");
        it->process = nullptr;
        proc->deleteLater();
        emit pdfStateChanged();
    });

    connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
            this, [this, ctId, gen, proc, outDirPath, fileName](int exitCode, QProcess::ExitStatus exitStatus) {
        auto it = m_pdfSlots.find(ctId);
        if (it == m_pdfSlots.end() || it->jobGen != gen || it->process != proc) {
            proc->deleteLater();
            return;
        }
        it->process = nullptr;
        it->loading = false;
        proc->deleteLater();

        if (exitStatus != QProcess::NormalExit || exitCode != 0) {
            it->statusMessage = tr("تبدیل PDF ناموفق بود (مطمئن شوید poppler-utils نصب است).");
            emit pdfStateChanged();
            return;
        }

        QDir dir(outDirPath);
        const QStringList pngs = dir.entryList({QStringLiteral("page-*.png")}, QDir::Files, QDir::Name);
        it->pageFiles.clear();
        it->imageCache.clear();
        it->imageCacheOrder.clear();
        for (const QString &f : pngs) {
            it->pageFiles.push_back(dir.filePath(f));
        }
        it->totalPageCount = static_cast<int>(it->pageFiles.size());

        if (it->pageFiles.isEmpty()) {
            it->statusMessage = tr("هیچ صفحه‌ای از فایل PDF استخراج نشد.");
        } else {
            it->loadedFileName = fileName;
            it->statusMessage = tr("%1 (%2 صفحه بارگذاری شد)").arg(fileName).arg(it->pageFiles.size());
        }

        emit pdfStateChanged();
        emit frameChanged();
    });

    proc->start(findPdftoppmExecutable(),
                {QStringLiteral("-png"), QStringLiteral("-scale-to"), QStringLiteral("1920"), absPath, prefix});
#endif
}

void WhiteboardEngine::cacheRenderedPage(LibreConnect::PdfDocSlot &slot, int pageIdx, const QImage &img) const
{
    if (img.isNull()) {
        return;
    }
    slot.imageCache.insert(pageIdx, img);
    slot.imageCacheOrder.removeAll(pageIdx);
    slot.imageCacheOrder.push_back(pageIdx);
    while (slot.imageCache.size() > kMaxCachedPdfPages && !slot.imageCacheOrder.isEmpty()) {
        const int oldest = slot.imageCacheOrder.takeFirst();
        slot.imageCache.remove(oldest);
    }
}

void WhiteboardEngine::requestPdfPageAsync(int ctId, int pageIdx) const
{
#ifdef LIBRECONNECT_HAS_QTPDF
    auto it = m_pdfSlots.find(ctId);
    if (it == m_pdfSlots.end() || it->sourcePdfPath.isEmpty()
        || pageIdx < 0 || pageIdx >= it->totalPageCount
        || it->imageCache.contains(pageIdx) || it->pendingPages.contains(pageIdx)
        || it->pendingPages.size() >= kMaxPendingPdfPages) {
        return;
    }

    it->pendingPages.insert(pageIdx);
    const quint64 gen = it->jobGen;
    const QString pdfPath = it->sourcePdfPath;
    auto *mutableThis = const_cast<WhiteboardEngine *>(this);
    const QPointer<WhiteboardEngine> self(mutableThis);
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;

    QThread *worker = QThread::create([self, alive, ctId, gen, pageIdx, pdfPath]() {
        QImage rendered;
        {
            QMutexLocker lock(&pdfiumMutex());
            if (!alive->load(std::memory_order_acquire)) {
                return;
            }
            QPdfDocument doc;
            if (doc.load(pdfPath) == QPdfDocument::Error::None && pageIdx < doc.pageCount()) {
                const QSize pxSize = computeBoundedPageSize(doc.pagePointSize(pageIdx));
                rendered = doc.render(pageIdx, pxSize);
            }
        }

        if (!alive->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, ctId, gen, pageIdx, rendered]() {
                    if (!alive->load(std::memory_order_acquire) || !self) {
                        return;
                    }
                    auto slotIt = self->m_pdfSlots.find(ctId);
                    if (slotIt == self->m_pdfSlots.end() || slotIt->jobGen != gen) {
                        return;
                    }
                    slotIt->pendingPages.remove(pageIdx);
                    if (!rendered.isNull()) {
                        self->cacheRenderedPage(*slotIt, pageIdx, rendered);
                        emit self->frameChanged();
                    }
                },
                Qt::QueuedConnection);
        }
    });
    QObject::connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
#else
    Q_UNUSED(ctId);
    Q_UNUSED(pageIdx);
#endif
}

QImage WhiteboardEngine::currentPdfPageImage() const
{
    if (!currentContentIsPdf()) {
        return {};
    }
    return pdfPageImage(m_currentPdfState.pageNum);
}

QImage WhiteboardEngine::pdfPageImage(int pageIdx) const
{
    const int ctId = resolveTargetPdfCtId();
    if (ctId <= 0 || pageIdx < 0) {
        return {};
    }
    auto it = m_pdfSlots.find(ctId);
    if (it == m_pdfSlots.end()) {
        return {};
    }
    const int count = it->totalPageCount > 0 ? it->totalPageCount : static_cast<int>(it->pageFiles.size());
    if (count <= 0 || pageIdx >= count) {
        return {};
    }

    const auto cacheIt = it->imageCache.constFind(pageIdx);
    if (cacheIt != it->imageCache.cend()) {
        // Touch LRU order and prefetch immediate next page lazily during playback
        it->imageCacheOrder.removeAll(pageIdx);
        it->imageCacheOrder.push_back(pageIdx);
        if (!m_synchronousPdfRender && pageIdx + 1 < count
            && !it->imageCache.contains(pageIdx + 1) && !it->pendingPages.contains(pageIdx + 1)) {
            requestPdfPageAsync(ctId, pageIdx + 1);
        }
        return cacheIt.value();
    }

    // Legacy file-backed page (pdftoppm fallback)
    if (pageIdx < it->pageFiles.size()) {
        QImage img(it->pageFiles.at(pageIdx));
        if (!img.isNull()) {
            cacheRenderedPage(*it, pageIdx, img);
        }
        return img;
    }

#ifdef LIBRECONNECT_HAS_QTPDF
    if (!it->sourcePdfPath.isEmpty()) {
        if (m_synchronousPdfRender) {
            // Synchronous single-page render strictly for VideoExporter background worker
            QImage rendered;
            {
                QMutexLocker lock(&pdfiumMutex());
                QPdfDocument doc;
                if (doc.load(it->sourcePdfPath) == QPdfDocument::Error::None && pageIdx < doc.pageCount()) {
                    const QSize pxSize = computeBoundedPageSize(doc.pagePointSize(pageIdx));
                    rendered = doc.render(pageIdx, pxSize);
                }
            }
            if (!rendered.isNull()) {
                cacheRenderedPage(*it, pageIdx, rendered);
            }
            return rendered;
        }
        // Non-blocking on-demand async render for interactive GUI playback
        requestPdfPageAsync(ctId, pageIdx);
        if (pageIdx + 1 < count) {
            requestPdfPageAsync(ctId, pageIdx + 1);
        }
    }
#endif
    return {};
}

LibreConnect::WhiteboardExportSnapshot WhiteboardEngine::createExportSnapshot() const
{
    LibreConnect::WhiteboardExportSnapshot snap;
    snap.catalog = m_catalog;
    snap.events = m_events;
    snap.pdfCtIds = m_pdfCtIds;
    for (auto it = m_pdfSlots.constBegin(); it != m_pdfSlots.constEnd(); ++it) {
        if (!it.value().sourcePdfPath.isEmpty()) {
            snap.pdfSourcePaths.insert(it.key(), it.value().sourcePdfPath);
        }
        if (it.value().totalPageCount > 0) {
            snap.pdfPageCounts.insert(it.key(), it.value().totalPageCount);
        }
        if (!it.value().pageFiles.isEmpty()) {
            snap.pdfPageFiles.insert(it.key(), it.value().pageFiles);
        }
        if (!it.value().imageCache.isEmpty()) {
            snap.pdfCachedImages.insert(it.key(), it.value().imageCache);
        }
    }
    return snap;
}

void WhiteboardEngine::loadFromExportSnapshot(const LibreConnect::WhiteboardExportSnapshot &snap)
{
    reset();
    m_synchronousPdfRender = true;
    m_catalog = snap.catalog;
    m_events = snap.events;
    m_pdfCtIds = snap.pdfCtIds;
    for (int ctId : m_pdfCtIds) {
        LibreConnect::PdfDocSlot slot;
        slot.ctId = ctId;
        slot.sourcePdfPath = snap.pdfSourcePaths.value(ctId);
        slot.totalPageCount = snap.pdfPageCounts.value(ctId);
        slot.pageFiles = snap.pdfPageFiles.value(ctId);
        slot.imageCache = snap.pdfCachedImages.value(ctId);
        slot.imageCacheOrder = slot.imageCache.keys();
        m_pdfSlots.insert(ctId, std::move(slot));
    }
    if (!m_events.isEmpty()) {
        updatePosition(0.0);
    }
}
