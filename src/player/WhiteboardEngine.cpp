#include "WhiteboardEngine.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QMetaObject>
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

WhiteboardEngine::WhiteboardEngine(QObject *parent)
    : QObject(parent)
{
}

WhiteboardEngine::~WhiteboardEngine()
{
    cancelAllPdfProcesses();
}

void WhiteboardEngine::cancelPdfProcessFor(int ctId)
{
    auto it = m_pdfSlots.find(ctId);
    if (it == m_pdfSlots.end()) {
        return;
    }
    ++it->jobGen;
    if (it->process) {
        disconnect(it->process, nullptr, this, nullptr);
        if (it->process->state() != QProcess::NotRunning) {
            it->process->kill();
            it->process->waitForFinished(1000);
        }
        it->process->deleteLater();
        it->process = nullptr;
    }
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
        parseFtContentXml(dir.filePath(ftFiles.first()), globalT0, out.events);
    }

    int lastSectionCt = -999;
    for (const auto &ev : out.events) {
        if (ev.kind == LibreConnect::ContentEvent::Kind::SwitchContent && ev.ctId > 0) {
            const auto info = out.catalog.value(ev.ctId);
            if (info.type == QStringLiteral("pdf2swf") && !out.pdfCtIds.contains(ev.ctId)) {
                out.pdfCtIds.push_back(ev.ctId);
            }
            if (ev.ctId != lastSectionCt) {
                lastSectionCt = ev.ctId;
                QVariantMap sec;
                sec.insert(QStringLiteral("ctId"), ev.ctId);
                sec.insert(QStringLiteral("timeSec"), ev.timeSec);
                const QString label = info.name.isEmpty()
                                          ? QObject::tr("محتوای #%1").arg(ev.ctId)
                                          : info.name;
                sec.insert(QStringLiteral("label"), label);
                sec.insert(QStringLiteral("isPdf"), info.type == QStringLiteral("pdf2swf"));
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
        const auto info = m_catalog.value(ctId);
        slot.expectedName = info.name;
        slot.downloadUrl = info.downloadUrl;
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
        const QString expected = m_pdfSlots.value(ctId).expectedName;
        if (expected.isEmpty()) {
            continue;
        }
        const QString savedPath = settings.value(QStringLiteral("pdfMappings/%1").arg(expected)).toString();
        if (!savedPath.isEmpty() && QFileInfo::exists(savedPath)) {
            loadLocalPdf(savedPath, ctId);
        }
    }
}

bool WhiteboardEngine::searchSystemForPdf(int targetCtId)
{
    const int ctId = resolveTargetPdfCtId(targetCtId);
    if (ctId <= 0) {
        return false;
    }
    const QString expected = m_pdfSlots.value(ctId).expectedName;
    if (expected.isEmpty()) {
        return false;
    }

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
        const auto &slot = m_pdfSlots.value(ctId);
        if (slot.pageFiles.isEmpty() && !slot.loading) {
            return ctId;
        }
    }
    return -1;
}

int WhiteboardEngine::promptTargetPdfCtId() const
{
    if (m_currentCtId > 0 && m_pdfSlots.contains(m_currentCtId)) {
        const auto &slot = m_pdfSlots.value(m_currentCtId);
        if (slot.pageFiles.isEmpty() && !slot.loading) {
            return m_currentCtId;
        }
    }
    return firstMissingPdfCtId();
}

QString WhiteboardEngine::promptTargetPdfName() const
{
    const int ctId = promptTargetPdfCtId();
    return (ctId > 0) ? m_pdfSlots.value(ctId).expectedName : QString();
}

QString WhiteboardEngine::promptTargetPdfDownloadUrl() const
{
    const int ctId = promptTargetPdfCtId();
    return (ctId > 0) ? m_pdfSlots.value(ctId).downloadUrl : QString();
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
    const QString text = QString::fromUtf8(file.readAll());

    static const QRegularExpression objRe(
        QStringLiteral(R"(<Object>(?:(?!<Object>).)*?<theName>.*?</Object>)"),
        QRegularExpression::DotMatchesEverythingOption);

    auto extractTag = [](const QString &block, const QString &tag) -> QString {
        const QRegularExpression tagRe(
            QStringLiteral(R"(<%1>(?:<!\[CDATA\[)?(.*?)(?:\]\]>)?</%1>)").arg(tag),
            QRegularExpression::DotMatchesEverythingOption);
        const auto m = tagRe.match(block);
        return m.hasMatch() ? m.captured(1).trimmed() : QString();
    };

    auto it = objRe.globalMatch(text);
    while (it.hasNext()) {
        const QString block = it.next().captured(0);
        const QString ctStr = extractTag(block, QStringLiteral("ctID"));
        bool ok = false;
        const int ctId = ctStr.toInt(&ok);
        if (!ok || ctId <= 0) {
            continue;
        }
        LibreConnect::ContentInfo info;
        info.ctId = ctId;
        info.name = extractTag(block, QStringLiteral("theName"));
        info.type = extractTag(block, QStringLiteral("theType"));
        info.downloadUrl = extractTag(block, QStringLiteral("downloadUrl"));
        if (info.type.isEmpty() && info.name.contains(QStringLiteral("Whiteboard"), Qt::CaseInsensitive)) {
            info.type = QStringLiteral("whiteboard");
        }
        if (!info.name.isEmpty()) {
            catalogOut.insert(ctId, info);
        }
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
        const int dash = p.indexOf(QLatin1Char('-'));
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

void WhiteboardEngine::parseFtContentXml(const QString &xmlPath, const QDateTime &globalT0, QVector<LibreConnect::ContentEvent> &eventsOut)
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
    const auto &pageMap = m_pages.value({ctId, pageIdx});
    out.reserve(pageMap.size());
    for (auto it = pageMap.cbegin(); it != pageMap.cend(); ++it) {
        out.push_back(it.value());
    }
    std::sort(out.begin(), out.end(), [](const auto &a, const auto &b) {
        return a.depth < b.depth;
    });
    return out;
}

QString WhiteboardEngine::currentContentName() const
{
    if (m_currentCtId <= 0) {
        return tr("وایت‌برد");
    }
    const auto info = m_catalog.value(m_currentCtId);
    if (!info.name.isEmpty()) {
        return info.name;
    }
    return tr("وایت‌برد #%1").arg(m_currentCtId);
}

bool WhiteboardEngine::currentContentIsPdf() const
{
    if (m_currentCtId <= 0) {
        return false;
    }
    return m_catalog.value(m_currentCtId).type == QStringLiteral("pdf2swf");
}

QString WhiteboardEngine::expectedPdfName() const
{
    const int ctId = resolveTargetPdfCtId();
    return (ctId > 0) ? m_pdfSlots.value(ctId).expectedName : QString();
}

QString WhiteboardEngine::expectedPdfDownloadUrl() const
{
    const int ctId = resolveTargetPdfCtId();
    return (ctId > 0) ? m_pdfSlots.value(ctId).downloadUrl : QString();
}

bool WhiteboardEngine::pdfLoading() const
{
    const int ctId = resolveTargetPdfCtId();
    return (ctId > 0) && m_pdfSlots.value(ctId).loading;
}

bool WhiteboardEngine::pdfLoaded() const
{
    const int ctId = resolveTargetPdfCtId();
    return (ctId > 0) && !m_pdfSlots.value(ctId).pageFiles.isEmpty();
}

int WhiteboardEngine::pdfPageCount() const
{
    const int ctId = resolveTargetPdfCtId();
    return (ctId > 0) ? m_pdfSlots.value(ctId).pageFiles.size() : 0;
}

QString WhiteboardEngine::pdfStatusMessage() const
{
    const int ctId = resolveTargetPdfCtId();
    return (ctId > 0) ? m_pdfSlots.value(ctId).statusMessage : QString();
}

int WhiteboardEngine::loadedPdfCount() const
{
    int count = 0;
    for (int ctId : m_pdfCtIds) {
        if (!m_pdfSlots.value(ctId).pageFiles.isEmpty()) {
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
    QFileInfo info(localPath);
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
    const QString fileName = info.fileName();
    const QString outDirPath = m_extractedDir + QStringLiteral("/pdf_pages_ct%1").arg(ctId);

    // Remember user's chosen PDF path for this expected PDF filename
    if (!slot.expectedName.isEmpty()) {
        QSettings settings;
        settings.setValue(QStringLiteral("pdfMappings/%1").arg(slot.expectedName), info.absoluteFilePath());
        settings.sync();
    }

    QDir outDir(outDirPath);
    if (outDir.exists()) {
        outDir.removeRecursively();
    }
    outDir.mkpath(QStringLiteral("."));

    slot.loading = true;
    slot.statusMessage = tr("در حال تبدیل صفحات %1...").arg(fileName);
    emit pdfStateChanged();

#ifdef LIBRECONNECT_HAS_QTPDF
    // Native cross-platform PDFium renderer (works out-of-the-box on Windows & Linux without external binaries!)
    QThread *worker = QThread::create([this, ctId, gen, localPath, outDirPath, fileName]() {
        QStringList renderedFiles;
        QString errMsg;

        QPdfDocument doc;
        if (doc.load(localPath) != QPdfDocument::Error::None) {
            errMsg = tr("باز کردن فایل PDF ناموفق بود.");
        } else {
            const int count = doc.pageCount();
            QDir dir(outDirPath);
            for (int i = 0; i < count; ++i) {
                const QSizeF ptSize = doc.pagePointSize(i);
                const QSize pxSize(
                    std::max(1, static_cast<int>(std::lround(ptSize.width() * 150.0 / 72.0))),
                    std::max(1, static_cast<int>(std::lround(ptSize.height() * 150.0 / 72.0))));
                const QImage img = doc.render(i, pxSize);
                if (!img.isNull()) {
                    const QString outFile = dir.filePath(QStringLiteral("page-%1.png").arg(i + 1, 3, 10, QLatin1Char('0')));
                    if (img.save(outFile, "PNG")) {
                        renderedFiles.push_back(outFile);
                    }
                }
            }
        }

        QMetaObject::invokeMethod(
            this,
            [this, ctId, gen, renderedFiles, errMsg, fileName]() {
                auto it = m_pdfSlots.find(ctId);
                if (it == m_pdfSlots.end() || it->jobGen != gen) {
                    return;
                }
                it->loading = false;
                if (!errMsg.isEmpty()) {
                    it->statusMessage = errMsg;
                } else if (renderedFiles.isEmpty()) {
                    it->statusMessage = tr("هیچ صفحه‌ای از فایل PDF استخراج نشد.");
                } else {
                    it->pageFiles = renderedFiles;
                    it->imageCache.clear();
                    it->loadedFileName = fileName;
                    it->statusMessage = tr("%1 (%2 صفحه بارگذاری شد)").arg(fileName).arg(renderedFiles.size());
                }
                emit pdfStateChanged();
                emit frameChanged();
            },
            Qt::QueuedConnection);
    });
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    worker->start();
#else
    // Async pdftoppm fallback (poppler-utils on Linux or bundled pdftoppm.exe on Windows)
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
        for (const QString &f : pngs) {
            it->pageFiles.push_back(dir.filePath(f));
        }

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
                {QStringLiteral("-png"), QStringLiteral("-r"), QStringLiteral("150"), localPath, prefix});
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
    if (ctId <= 0) {
        return {};
    }
    auto it = m_pdfSlots.find(ctId);
    if (it == m_pdfSlots.end() || it->pageFiles.isEmpty() || pageIdx < 0 || pageIdx >= it->pageFiles.size()) {
        return {};
    }
    if (it->imageCache.contains(pageIdx)) {
        return it->imageCache.value(pageIdx);
    }
    QImage img(it->pageFiles.at(pageIdx));
    if (!img.isNull()) {
        it->imageCache.insert(pageIdx, img);
    }
    return img;
}

LibreConnect::WhiteboardExportSnapshot WhiteboardEngine::createExportSnapshot() const
{
    LibreConnect::WhiteboardExportSnapshot snap;
    snap.catalog = m_catalog;
    snap.events = m_events;
    snap.pdfCtIds = m_pdfCtIds;
    for (auto it = m_pdfSlots.constBegin(); it != m_pdfSlots.constEnd(); ++it) {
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
    m_catalog = snap.catalog;
    m_events = snap.events;
    m_pdfCtIds = snap.pdfCtIds;
    for (int ctId : m_pdfCtIds) {
        LibreConnect::PdfDocSlot slot;
        slot.ctId = ctId;
        slot.pageFiles = snap.pdfPageFiles.value(ctId);
        slot.imageCache = snap.pdfCachedImages.value(ctId);
        m_pdfSlots.insert(ctId, std::move(slot));
    }
    if (!m_events.isEmpty()) {
        updatePosition(0.0);
    }
}
