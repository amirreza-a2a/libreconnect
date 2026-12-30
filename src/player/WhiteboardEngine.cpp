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
#include <QJSEngine>
#include <QJSValue>
#include <QPainter>
#include <QPainterPath>
#include <QPolygonF>
#include <QProcessEnvironment>
#include <QTransform>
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

struct PresenterFillOp {
    int kind = 0; // 1 = solid color, 3 = image
    QColor color;
    QString imagePath;
    QTransform transform;
    QVector<QPolygonF> polygons;
    QRectF bounds;
};

struct PresenterSlidePlan {
    double width = 960.0;
    double height = 720.0;
    QVector<PresenterFillOp> ops;
};

QColor parsePresenterRgba(const QString &raw)
{
    const QStringList parts = raw.split(QLatin1Char(','));
    if (parts.size() < 3) {
        return {};
    }
    const int r = std::clamp(parts[0].trimmed().toInt(), 0, 255);
    const int g = std::clamp(parts[1].trimmed().toInt(), 0, 255);
    const int b = std::clamp(parts[2].trimmed().toInt(), 0, 255);
    double a = 1.0;
    if (parts.size() >= 4) {
        bool ok = false;
        const double parsedA = parts[3].trimmed().toDouble(&ok);
        if (ok) {
            a = std::clamp(parsedA, 0.0, 1.0);
        }
    }
    QColor c(r, g, b);
    c.setAlphaF(static_cast<float>(a));
    return c;
}

void collectPresenterNodeOps(const QJSValue &slideObj,
                             const QJSValue &nodeObj,
                             const QHash<int, QString> &imgMap,
                             QVector<PresenterFillOp> &opsOut,
                             int depth = 0)
{
    if (depth > 8 || !nodeObj.isObject()) {
        return;
    }

    QRectF nodeBounds;
    const QJSValue bw = nodeObj.property(QStringLiteral("bw"));
    if (bw.isArray() && bw.property(QStringLiteral("length")).toInt() >= 4) {
        const double x1 = bw.property(0).toNumber();
        const double y1 = bw.property(1).toNumber();
        const double x2 = bw.property(2).toNumber();
        const double y2 = bw.property(3).toNumber();
        if (x2 > x1 && y2 > y1) {
            nodeBounds = QRectF(x1, y1, x2 - x1, y2 - y1);
        }
    }

    QVector<QPolygonF> nodePolys;
    const QJSValue bq = nodeObj.property(QStringLiteral("bq"));
    if (bq.isArray()) {
        const int bqLen = bq.property(QStringLiteral("length")).toInt();
        for (int i = 0; i < bqLen; ++i) {
            const QJSValue bp = bq.property(i).property(QStringLiteral("bp"));
            if (!bp.isArray()) {
                continue;
            }
            const int bpLen = bp.property(QStringLiteral("length")).toInt();
            QPolygonF poly;
            for (int j = 0; j < bpLen; ++j) {
                const QJSValue cmd = bp.property(j);
                if (!cmd.isArray()) {
                    continue;
                }
                const int cmdLen = cmd.property(QStringLiteral("length")).toInt();
                if (cmdLen >= 3) {
                    const int op = cmd.property(0).toInt();
                    if (op == 0 || op == 1) {
                        poly.push_back(QPointF(cmd.property(1).toNumber(), cmd.property(2).toNumber()));
                    } else if (op == 2 && cmdLen >= 5) {
                        poly.push_back(QPointF(cmd.property(3).toNumber(), cmd.property(4).toNumber()));
                    }
                }
            }
            if (poly.size() >= 3) {
                nodePolys.push_back(std::move(poly));
            }
        }
    }

    const QJSValue bk = nodeObj.property(QStringLiteral("bk"));
    if (bk.isArray()) {
        const int bkLen = bk.property(QStringLiteral("length")).toInt();
        for (int i = 0; i < bkLen; ++i) {
            const QJSValue fill = bk.property(i);
            const int bl = fill.property(QStringLiteral("bl")).toInt();
            if (bl == 3) {
                const int ca = fill.property(QStringLiteral("ca")).toInt();
                const auto imgIt = imgMap.constFind(ca);
                const QJSValue cb = fill.property(QStringLiteral("cb"));
                if (imgIt != imgMap.cend() && cb.isArray() && cb.property(QStringLiteral("length")).toInt() >= 6) {
                    PresenterFillOp op;
                    op.kind = 3;
                    op.imagePath = imgIt.value();
                    op.transform = QTransform(cb.property(0).toNumber(),
                                              cb.property(3).toNumber(),
                                              cb.property(2).toNumber(),
                                              cb.property(1).toNumber(),
                                              cb.property(4).toNumber(),
                                              cb.property(5).toNumber());
                    op.bounds = nodeBounds;
                    opsOut.push_back(std::move(op));
                }
            } else if (bl == 1) {
                const QColor col = parsePresenterRgba(fill.property(QStringLiteral("bf")).toString());
                if (col.isValid() && col.alpha() > 0) {
                    PresenterFillOp op;
                    op.kind = 1;
                    op.color = col;
                    op.polygons = nodePolys;
                    op.bounds = nodeBounds;
                    opsOut.push_back(std::move(op));
                }
            }
        }
    }

    const QJSValue ax = nodeObj.property(QStringLiteral("ax"));
    if (ax.isArray()) {
        const int axLen = ax.property(QStringLiteral("length")).toInt();
        for (int i = 0; i < axLen; ++i) {
            const QString childName = ax.property(i).toString();
            if (!childName.isEmpty()) {
                collectPresenterNodeOps(slideObj, slideObj.property(childName), imgMap, opsOut, depth + 1);
            }
        }
    }
}

void collectPresenterSlideOps(const QJSValue &projectData,
                              const QString &slideKey,
                              const QString &resourcesDir,
                              QVector<PresenterFillOp> &opsOut,
                              double &widthOut,
                              double &heightOut,
                              int depth = 0)
{
    if (depth > 3 || slideKey.isEmpty()) {
        return;
    }
    const QJSValue slideObj = projectData.property(slideKey);
    if (!slideObj.isObject()) {
        return;
    }

    // Render master / layout slide underneath first
    const QString masterKey = slideObj.property(QStringLiteral("dj")).toString();
    if (!masterKey.isEmpty() && masterKey != slideKey) {
        collectPresenterSlideOps(projectData, masterKey, resourcesDir, opsOut, widthOut, heightOut, depth + 1);
    }

    const double de = slideObj.property(QStringLiteral("de")).toNumber();
    const double df = slideObj.property(QStringLiteral("df")).toNumber();
    if (de > 100.0 && df > 100.0) {
        widthOut = de;
        heightOut = df;
    }

    QHash<int, QString> imgMap;
    const QJSValue pxi = slideObj.property(QStringLiteral("pxi_"));
    if (pxi.isArray()) {
        const int pxiLen = pxi.property(QStringLiteral("length")).toInt();
        const QDir resDir(resourcesDir);
        for (int i = 0; i < pxiLen; ++i) {
            const QJSValue item = pxi.property(i);
            const int ca = item.property(QStringLiteral("ca")).toInt();
            const QString ip = item.property(QStringLiteral("ip_")).toString();
            if (ca > 0 && !ip.isEmpty()) {
                imgMap.insert(ca, resDir.filePath(ip));
            }
        }
    }

    const QJSValue bg = slideObj.property(QStringLiteral("bg_"));
    if (bg.isObject()) {
        collectPresenterNodeOps(slideObj, bg, imgMap, opsOut);
    }

    const QJSValue az = slideObj.property(QStringLiteral("az"));
    if (az.isArray()) {
        const int azLen = az.property(QStringLiteral("length")).toInt();
        for (int i = 0; i < azLen; ++i) {
            const QString elemKey = az.property(i).property(QStringLiteral("ba")).toString();
            if (!elemKey.isEmpty()) {
                collectPresenterNodeOps(slideObj, slideObj.property(elemKey), imgMap, opsOut);
            }
        }
    }
}

bool extractZipToDirectory(const QString &zipPath, const QString &destDir)
{
    if (!QDir().mkpath(destDir)) {
        return false;
    }
#ifdef Q_OS_WIN
    const QString nativeZip = QDir::toNativeSeparators(zipPath);
    const QString nativeDest = QDir::toNativeSeparators(destDir);
    QProcess tarProc;
    tarProc.start(QStringLiteral("tar"), {QStringLiteral("-xf"), nativeZip, QStringLiteral("-C"), nativeDest});
    if (tarProc.waitForFinished(45000)
        && tarProc.exitStatus() == QProcess::NormalExit
        && tarProc.exitCode() == 0
        && !QDir(destDir).entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot).isEmpty()) {
        return true;
    }
    QProcess psProc;
    QString psExe = QStandardPaths::findExecutable(QStringLiteral("powershell"));
    if (psExe.isEmpty()) {
        const QString sysRoot = qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows"));
        const QString sysPs = QDir(sysRoot).filePath(QStringLiteral("System32/WindowsPowerShell/v1.0/powershell.exe"));
        psExe = QFileInfo::exists(sysPs) ? sysPs : QStringLiteral("powershell");
    }
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("LC_ZIP_PATH"), nativeZip);
    env.insert(QStringLiteral("LC_DEST_DIR"), nativeDest);
    psProc.setProcessEnvironment(env);
    const QString psScript = QStringLiteral(
        "$ErrorActionPreference='Stop'; Add-Type -AssemblyName System.IO.Compression.FileSystem; "
        "[System.IO.Compression.ZipFile]::ExtractToDirectory($env:LC_ZIP_PATH, $env:LC_DEST_DIR)");
    const QByteArray utf16le(reinterpret_cast<const char *>(psScript.utf16()),
                             static_cast<qsizetype>(psScript.size() * sizeof(char16_t)));
    psProc.start(psExe, {QStringLiteral("-NoProfile"), QStringLiteral("-EncodedCommand"), QString::fromLatin1(utf16le.toBase64())});
    return psProc.waitForFinished(45000) && psProc.exitStatus() == QProcess::NormalExit && psProc.exitCode() == 0;
#else
    QProcess proc;
    proc.start(QStringLiteral("unzip"), {QStringLiteral("-oq"), zipPath, QStringLiteral("-d"), destDir});
    return proc.waitForFinished(45000) && proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
#endif
}

QImage renderPresenterSlideImage(const PresenterSlidePlan &plan)
{
    const double srcW = std::max(100.0, plan.width);
    const double srcH = std::max(100.0, plan.height);
    const double scale = std::min(static_cast<double>(kMaxPdfPageDimensionPx) / std::max(srcW, srcH), 2.0);
    const int outW = std::max(1, static_cast<int>(std::lround(srcW * scale)));
    const int outH = std::max(1, static_cast<int>(std::lround(srcH * scale)));

    QImage canvas(outW, outH, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::white);

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.scale(static_cast<double>(outW) / srcW, static_cast<double>(outH) / srcH);

    for (const auto &op : plan.ops) {
        painter.save();
        if (op.kind == 1 && op.color.isValid()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(op.color);
            if (!op.polygons.isEmpty()) {
                for (const QPolygonF &poly : op.polygons) {
                    painter.drawPolygon(poly);
                }
            } else if (op.bounds.isValid()) {
                painter.drawRect(op.bounds);
            }
        } else if (op.kind == 3 && !op.imagePath.isEmpty()) {
            QImage layerImg(op.imagePath);
            if (!layerImg.isNull()) {
                painter.setTransform(op.transform, true);
                painter.drawImage(0, 0, layerImg);
            }
        }
        painter.restore();
    }

    painter.end();
    return canvas;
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

bool WhiteboardEngine::isPowerPointFileName(const QString &fileName)
{
    const QString lower = fileName.trimmed().toLower();
    return lower.endsWith(QLatin1String(".pptx")) || lower.endsWith(QLatin1String(".ppt"));
}

bool WhiteboardEngine::isPowerPointContent(const LibreConnect::ContentInfo &info)
{
    return info.type.compare(QLatin1String("producer-hybrid"), Qt::CaseInsensitive) == 0
        || isPowerPointFileName(info.name);
}

bool WhiteboardEngine::isSlideDocumentContent(const LibreConnect::ContentInfo &info)
{
    if (info.type.compare(QLatin1String("pdf2swf"), Qt::CaseInsensitive) == 0) {
        return true;
    }
    if (isPowerPointContent(info)) {
        return true;
    }
    return info.name.trimmed().toLower().endsWith(QLatin1String(".pdf"));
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
    m_currentSlideTitle.clear();
    m_pointerVisible = false;
    m_pointerX = 50.0;
    m_pointerY = 50.0;
    m_pages.clear();
    m_lastWbPagePerCt.clear();
    m_lastPdfStatePerCt.clear();
    m_lastSlideTitlePerCt.clear();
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

    // Parse ALL ftcontent*.xml files in chronological order: when an instructor pauses and
    // resumes recording in Adobe Connect, each recording segment produces its own ftcontentN.xml.
    const QStringList ftFiles = dir.entryList({QStringLiteral("ftcontent*.xml")}, QDir::Files);
    if (!ftFiles.isEmpty()) {
        struct FtEntry {
            QString path;
            QDateTime startTime;
            int numericSuffix = 0;
            QString fileName;
        };
        QVector<FtEntry> ordered;
        ordered.reserve(ftFiles.size());
        static const QRegularExpression suffixRe(QStringLiteral(R"((\d+)\.xml$)"));
        for (const QString &fileName : ftFiles) {
            FtEntry entry;
            entry.path = dir.filePath(fileName);
            entry.startTime = parseStartTime(entry.path);
            entry.fileName = fileName;
            const auto m = suffixRe.match(fileName);
            if (m.hasMatch()) {
                entry.numericSuffix = m.captured(1).toInt();
            }
            ordered.push_back(std::move(entry));
        }
        std::stable_sort(ordered.begin(), ordered.end(), [](const FtEntry &a, const FtEntry &b) {
            if (a.startTime.isValid() && b.startTime.isValid() && a.startTime != b.startTime) {
                return a.startTime < b.startTime;
            }
            if (a.startTime.isValid() != b.startTime.isValid()) {
                return a.startTime.isValid();
            }
            if (a.numericSuffix != b.numericSuffix) {
                return a.numericSuffix < b.numericSuffix;
            }
            return a.fileName < b.fileName;
        });

        for (const FtEntry &entry : ordered) {
            parseFtContentXml(entry.path,
                              globalT0,
                              out.events,
                              out.pdfEventCount,
                              out.whiteboardEventCount);
        }
        std::stable_sort(out.events.begin(), out.events.end(), [](const auto &a, const auto &b) {
            return a.timeSec < b.timeSec;
        });
    }

    int lastSectionCt = -999;
    for (const auto &ev : out.events) {
        if (ev.kind == LibreConnect::ContentEvent::Kind::SwitchContent && ev.ctId > 0) {
            const auto infoIt = out.catalog.constFind(ev.ctId);
            const bool hasInfo = (infoIt != out.catalog.cend());
            const bool isSlideDoc = hasInfo && isSlideDocumentContent(*infoIt);
            const bool isPpt = hasInfo && isPowerPointContent(*infoIt);
            if (isSlideDoc && !out.pdfCtIds.contains(ev.ctId)) {
                out.pdfCtIds.push_back(ev.ctId);
            }
            if (ev.ctId != lastSectionCt) {
                lastSectionCt = ev.ctId;
                QVariantMap sec;
                sec.insert(QStringLiteral("ctId"), ev.ctId);
                sec.insert(QStringLiteral("timeSec"), ev.timeSec);
                const QString label = (hasInfo && !infoIt->name.isEmpty())
                                          ? infoIt->name
                                          : WhiteboardEngine::tr("Content #%1").arg(ev.ctId);
                sec.insert(QStringLiteral("label"), label);
                sec.insert(QStringLiteral("isPdf"), isSlideDoc);
                sec.insert(QStringLiteral("isPowerPoint"), isPpt);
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

    const QString expectedPdfAlt = isPowerPointFileName(expected)
                                       ? (QFileInfo(expected).completeBaseName() + QStringLiteral(".pdf"))
                                       : QString();

    for (const QString &dirPath : candidateDirs) {
        QDir d(dirPath);
        if (!d.exists()) {
            continue;
        }
        const QString exact = d.filePath(expected);
        if (QFileInfo::exists(exact)) {
            m_systemSearchMessage = tr("Found %1 and loading...").arg(expected);
            emit pdfStateChanged();
            loadLocalPdf(exact, ctId);
            return true;
        }
        if (!expectedPdfAlt.isEmpty()) {
            const QString exactAlt = d.filePath(expectedPdfAlt);
            if (QFileInfo::exists(exactAlt)) {
                m_systemSearchMessage = tr("Found %1 and loading...").arg(expectedPdfAlt);
                emit pdfStateChanged();
                loadLocalPdf(exactAlt, ctId);
                return true;
            }
        }
        const QStringList candidates = d.entryList(
            {QStringLiteral("*.pdf"), QStringLiteral("*.pptx"), QStringLiteral("*.ppt")},
            QDir::Files);
        for (const QString &f : candidates) {
            if (f.compare(expected, Qt::CaseInsensitive) == 0) {
                m_systemSearchMessage = tr("Found %1 and loading...").arg(f);
                emit pdfStateChanged();
                loadLocalPdf(d.filePath(f), ctId);
                return true;
            }
        }
        if (!expectedPdfAlt.isEmpty()) {
            for (const QString &f : candidates) {
                if (f.compare(expectedPdfAlt, Qt::CaseInsensitive) == 0) {
                    m_systemSearchMessage = tr("Found %1 and loading...").arg(f);
                    emit pdfStateChanged();
                    loadLocalPdf(d.filePath(f), ctId);
                    return true;
                }
            }
        }
    }

    m_systemSearchMessage = tr("\"%1\" was not found in the session folder, Downloads, or Documents.").arg(expected);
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

bool WhiteboardEngine::promptTargetIsPowerPoint() const
{
    const int ctId = promptTargetPdfCtId();
    if (ctId <= 0) {
        return false;
    }
    const auto it = m_catalog.constFind(ctId);
    return (it != m_catalog.cend()) && isPowerPointContent(*it);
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

QString WhiteboardEngine::findLibreOfficeExecutable()
{
#ifdef Q_OS_WIN
    const QString sofficeInPath = QStandardPaths::findExecutable(QStringLiteral("soffice.exe"));
    if (!sofficeInPath.isEmpty()) {
        return sofficeInPath;
    }
    const QStringList candidates = {
        QStringLiteral("C:/Program Files/LibreOffice/program/soffice.exe"),
        QStringLiteral("C:/Program Files (x86)/LibreOffice/program/soffice.exe")
    };
    for (const QString &cand : candidates) {
        if (QFileInfo::exists(cand)) {
            return cand;
        }
    }
    return {};
#else
    const QString sofficeInPath = QStandardPaths::findExecutable(QStringLiteral("soffice"));
    if (!sofficeInPath.isEmpty()) {
        return sofficeInPath;
    }
    return QStandardPaths::findExecutable(QStringLiteral("libreoffice"));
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
        QString theUrl;
        double contentWidth = 0.0;
        double contentHeight = 0.0;
    };

    QVector<CatalogFrame> stack;
    QXmlStreamReader xml(&file);

    while (!xml.atEnd()) {
        const auto token = xml.readNext();
        if (token == QXmlStreamReader::StartElement) {
            const QStringView tag = xml.name();
            if (tag == QLatin1String("oldValue")) {
                xml.skipCurrentElement();
                continue;
            }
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
                } else if (tag == QLatin1String("theUrl")) {
                    stack.back().theUrl = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed();
                } else if (tag == QLatin1String("contentW")) {
                    const double w = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed().toDouble();
                    if (w > 100.0) {
                        stack.back().contentWidth = w;
                    }
                } else if (tag == QLatin1String("contentH")) {
                    const double h = xml.readElementText(QXmlStreamReader::SkipChildElements).trimmed().toDouble();
                    if (h > 100.0) {
                        stack.back().contentHeight = h;
                    }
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
                    if (info.downloadUrl.isEmpty() && isPowerPointContent(info) && !frame.theUrl.isEmpty()) {
                        const qsizetype defIdx = frame.theUrl.indexOf(QLatin1String("/default/"));
                        if (defIdx > 0) {
                            const QString scoPrefix = frame.theUrl.left(defIdx);
                            const QString encodedName = QString::fromUtf8(QUrl::toPercentEncoding(frame.name));
                            info.downloadUrl = scoPrefix + QStringLiteral("/output/") + encodedName + QStringLiteral("?download=zip");
                        }
                    }
                    info.contentWidth = frame.contentWidth;
                    info.contentHeight = frame.contentHeight;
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
        // Preserve negative offsets so a content stream opened slightly before globalT0
        // aligns subsequent slide transitions accurately instead of shifting them late.
        streamBaseOffset = static_cast<double>(globalT0.msecsTo(streamStart)) / 1000.0;
    }

    QXmlStreamReader xml(&file);
    int parseCtId = -1;

    while (!xml.atEnd()) {
        xml.readNext();
        if (!xml.isStartElement() || xml.name() != QLatin1String("Message")) {
            continue;
        }

        const double msgTimeSec =
            std::max(0.0, streamBaseOffset + xml.attributes().value(QLatin1String("time")).toDouble() / 1000.0);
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
                const bool isPpt = (eventName == QLatin1String("setPptLoaderSo"));
                const bool isPointer = (eventName == QLatin1String("setPointerSo"));
                const bool isWbMeta = (eventName == QLatin1String("setWBSo"));
                const bool isWbPage = eventName.startsWith(QLatin1String("set_WB_So_"));

                if (isPdf || isPpt) {
                    ++pdfEventsOut;
                } else if (isWbMeta || isWbPage) {
                    ++wbEventsOut;
                }

                if (!isContent && !isPdf && !isPpt && !isPointer && !isWbMeta && !isWbPage) {
                    xml.skipCurrentElement();
                    continue;
                }

                int pptSlideIndex = -1;
                int pptFallbackSlideIndex = -1;
                QString pptSlideTitle;
                bool hasPptSlideTitle = false;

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
                    } else if (isPpt) {
                        if (propName == QLatin1String("slideIndex")) {
                            bool ok = false;
                            const int idx = newValueStr.toInt(&ok);
                            if (ok && idx >= 0) {
                                pptSlideIndex = idx;
                            }
                        } else if (propName == QLatin1String("anyChangeSlideIndex")) {
                            bool ok = false;
                            const int idx = newValueStr.toInt(&ok);
                            if (ok && idx >= 0) {
                                pptFallbackSlideIndex = idx;
                            }
                        } else if (propName == QLatin1String("slideTitle")) {
                            pptSlideTitle = newValueStr;
                            hasPptSlideTitle = true;
                        }
                        // Note: animationState is "<playing_0_or_1>_<ms>" (e.g. "0_1200"), NOT a slide index.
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

                if (isPpt) {
                    const int resolvedSlide = (pptSlideIndex >= 0) ? pptSlideIndex : pptFallbackSlideIndex;
                    if (resolvedSlide >= 0 || hasPptSlideTitle) {
                        LibreConnect::ContentEvent pptEv;
                        pptEv.timeSec = msgTimeSec;
                        pptEv.kind = LibreConnect::ContentEvent::Kind::PdfState;
                        pptEv.ctId = parseCtId;
                        if (resolvedSlide >= 0) {
                            pptEv.pdfState.pageNum = resolvedSlide;
                            pptEv.pdfState.bottomPageNum = resolvedSlide;
                            pptEv.pdfState.topPct = 0.0;
                            pptEv.pdfState.bottomPct = 1.0;
                            pptEv.pdfState.zoomRatio = 1.0;
                            pptEv.pdfState.aspectRatio = 0.0; // resolved from catalog contentW/contentH in applyEvent
                            pptEv.pdfState.valid = true;
                        }
                        if (hasPptSlideTitle) {
                            pptEv.slideTitle = pptSlideTitle;
                            pptEv.hasSlideTitle = true;
                        }
                        eventsOut.push_back(std::move(pptEv));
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
    m_currentSlideTitle.clear();
    m_pointerVisible = false;
    m_pointerX = 50.0;
    m_pointerY = 50.0;
    m_pages.clear();
    m_lastWbPagePerCt.clear();
    m_lastPdfStatePerCt.clear();
    m_lastSlideTitlePerCt.clear();

    for (int i = 0; i <= eventIndex; ++i) {
        applyEvent(m_events[i]);
    }
    m_appliedIndex = eventIndex;
    refreshActiveShapesCache();
}

void WhiteboardEngine::applyEvent(const LibreConnect::ContentEvent &ev)
{
    switch (ev.kind) {
    case LibreConnect::ContentEvent::Kind::SwitchContent: {
        m_currentCtId = ev.ctId;
        m_currentWbPage = m_lastWbPagePerCt.value(m_currentCtId, 0);
        m_currentPdfState = m_lastPdfStatePerCt.value(m_currentCtId);
        m_currentSlideTitle = m_lastSlideTitlePerCt.value(m_currentCtId);
        const auto catIt = m_catalog.constFind(m_currentCtId);
        if (catIt != m_catalog.cend() && catIt->contentWidth > 100.0 && catIt->contentHeight > 100.0) {
            m_nativeWidth = catIt->contentWidth;
            m_nativeHeight = catIt->contentHeight;
        }
        break;
    }
    case LibreConnect::ContentEvent::Kind::PdfState:
        if (ev.pdfState.valid) {
            LibreConnect::PdfViewState st = ev.pdfState;
            if (st.aspectRatio <= 0.2) {
                const auto catIt = m_catalog.constFind(m_currentCtId);
                if (catIt != m_catalog.cend() && catIt->contentWidth > 100.0 && catIt->contentHeight > 100.0) {
                    st.aspectRatio = catIt->contentWidth / catIt->contentHeight;
                } else {
                    st.aspectRatio = 4.0 / 3.0;
                }
            }
            m_currentPdfState = st;
            if (m_currentCtId > 0) {
                m_lastPdfStatePerCt.insert(m_currentCtId, m_currentPdfState);
            }
            if (currentContentIsPdf()) {
                m_currentWbPage = m_currentPdfState.pageNum;
                m_lastWbPagePerCt.insert(m_currentCtId, m_currentWbPage);
            }
        }
        if (ev.hasSlideTitle) {
            m_currentSlideTitle = ev.slideTitle;
            if (m_currentCtId > 0) {
                m_lastSlideTitlePerCt.insert(m_currentCtId, m_currentSlideTitle);
            }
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
        return tr("Whiteboard");
    }
    const auto it = m_catalog.constFind(m_currentCtId);
    if (it != m_catalog.cend() && !it->name.isEmpty()) {
        return it->name;
    }
    return tr("Whiteboard #%1").arg(m_currentCtId);
}

bool WhiteboardEngine::currentContentIsPdf() const
{
    if (m_currentCtId <= 0) {
        return false;
    }
    const auto it = m_catalog.constFind(m_currentCtId);
    return (it != m_catalog.cend()) && isSlideDocumentContent(*it);
}

bool WhiteboardEngine::currentContentIsPowerPoint() const
{
    if (m_currentCtId <= 0) {
        return false;
    }
    const auto it = m_catalog.constFind(m_currentCtId);
    return (it != m_catalog.cend()) && isPowerPointContent(*it);
}

QString WhiteboardEngine::expectedPdfName() const
{
    const auto *slot = findSlot(resolveTargetPdfCtId());
    return slot ? slot->expectedName : QString();
}

bool WhiteboardEngine::expectedPdfIsPowerPoint() const
{
    const int ctId = resolveTargetPdfCtId();
    if (ctId <= 0) {
        return false;
    }
    const auto it = m_catalog.constFind(ctId);
    return (it != m_catalog.cend()) && isPowerPointContent(*it);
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
        m_pdfSlots[ctId].statusMessage = tr("Slide file not found.");
        emit pdfStateChanged();
        return;
    }
    if (m_extractedDir.isEmpty()) {
        m_pdfSlots[ctId].statusMessage = tr("Open a session ZIP file first.");
        emit pdfStateChanged();
        return;
    }

    cancelPdfProcessFor(ctId);

    auto &slot = m_pdfSlots[ctId];
    const quint64 gen = ++slot.jobGen;
    const QString absPath = info.absoluteFilePath();
    const QString fileName = info.fileName();

    // Remember user's chosen slide file path for this expected document filename
    if (!slot.expectedName.isEmpty()) {
        QSettings settings;
        settings.setValue(QStringLiteral("pdfMappings/%1").arg(slot.expectedName), absPath);
        settings.sync();
    }

    slot.sourcePdfPath.clear();
    slot.totalPageCount = 0;
    slot.pageFiles.clear();
    slot.imageCache.clear();
    slot.imageCacheOrder.clear();
    slot.pendingPages.clear();
    slot.loading = true;

    if (fileName.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive)) {
        loadPresenterZipIntoSlot(ctId, gen, absPath, fileName);
        return;
    }

    if (isPowerPointFileName(fileName)) {
        const QString loExe = findLibreOfficeExecutable();
        if (loExe.isEmpty()) {
            slot.loading = false;
            slot.statusMessage = tr("PowerPoint conversion requires LibreOffice. Install LibreOffice, or export the presentation to PDF and load the PDF.");
            emit pdfStateChanged();
            return;
        }

        const QString outDirPath = m_extractedDir + QStringLiteral("/ppt_convert_ct%1_g%2").arg(ctId).arg(gen);
        const QString profileDirPath = outDirPath + QStringLiteral("/lo_profile");
        QDir(profileDirPath).mkpath(QStringLiteral("."));

        slot.statusMessage = tr("Converting PowerPoint %1 to PDF...").arg(fileName);
        emit pdfStateChanged();

        auto *proc = new QProcess(this);
        slot.process = proc;
        const QString expectedBaseName = info.completeBaseName();

        connect(proc, &QProcess::errorOccurred, this, [this, ctId, gen, proc](QProcess::ProcessError) {
            auto it = m_pdfSlots.find(ctId);
            if (it == m_pdfSlots.end() || it->jobGen != gen || it->process != proc) {
                return;
            }
            it->loading = false;
            it->statusMessage = tr("Failed to start LibreOffice for PowerPoint conversion.");
            it->process = nullptr;
            proc->deleteLater();
            emit pdfStateChanged();
        });

        connect(proc, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                this, [this, ctId, gen, proc, outDirPath, expectedBaseName, fileName](int exitCode, QProcess::ExitStatus exitStatus) {
            auto it = m_pdfSlots.find(ctId);
            if (it == m_pdfSlots.end() || it->jobGen != gen || it->process != proc) {
                proc->deleteLater();
                return;
            }
            it->process = nullptr;
            proc->deleteLater();

            if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                it->loading = false;
                it->statusMessage = tr("PowerPoint conversion failed. Export the file to PDF and load the PDF instead.");
                emit pdfStateChanged();
                return;
            }

            QDir outDir(outDirPath);
            QString convertedPdf = outDir.filePath(expectedBaseName + QStringLiteral(".pdf"));
            if (!QFileInfo::exists(convertedPdf)) {
                const QStringList pdfs = outDir.entryList({QStringLiteral("*.pdf")}, QDir::Files);
                if (!pdfs.isEmpty()) {
                    convertedPdf = outDir.filePath(pdfs.first());
                }
            }
            if (!QFileInfo::exists(convertedPdf)) {
                it->loading = false;
                it->statusMessage = tr("PowerPoint conversion produced no PDF output.");
                emit pdfStateChanged();
                return;
            }

            loadPdfFileIntoSlot(ctId, gen, convertedPdf, fileName);
        });

        const QString profileArg = QStringLiteral("-env:UserInstallation=") + QUrl::fromLocalFile(profileDirPath).toString();
        proc->start(loExe, {
            profileArg,
            QStringLiteral("--headless"),
            QStringLiteral("--norestore"),
            QStringLiteral("--nolockcheck"),
            QStringLiteral("--convert-to"),
            QStringLiteral("pdf"),
            QStringLiteral("--outdir"),
            outDirPath,
            absPath
        });
        return;
    }

    loadPdfFileIntoSlot(ctId, gen, absPath, fileName);
}


void WhiteboardEngine::loadPresenterZipIntoSlot(int ctId, quint64 gen, const QString &zipPath, const QString &displayFileName)
{
    auto slotIt = m_pdfSlots.find(ctId);
    if (slotIt == m_pdfSlots.end() || slotIt->jobGen != gen) {
        return;
    }
    auto &slot = slotIt.value();
    slot.loading = true;
    slot.statusMessage = tr("Extracting slides from %1...").arg(displayFileName);
    emit pdfStateChanged();

    const QString workDir = m_extractedDir + QStringLiteral("/ppt_pkg_ct%1_g%2").arg(ctId).arg(gen);
    const QString pkgDir = workDir + QStringLiteral("/pkg");
    const QString outPngDir = workDir + QStringLiteral("/slides");
    QDir().mkpath(outPngDir);

    auto cancelFlag = std::make_shared<std::atomic<bool>>(false);
    slot.cancelFlag = cancelFlag;

    const QPointer<WhiteboardEngine> self(this);
    const std::shared_ptr<std::atomic<bool>> alive = m_alive;

    // Step 1: Extract ZIP in background thread so UI stays responsive
    QThread *extractWorker = QThread::create([self, alive, cancelFlag, ctId, gen, zipPath, pkgDir, outPngDir, displayFileName]() {
        const bool ok = extractZipToDirectory(zipPath, pkgDir);
        QString projectJsPath = QDir(pkgDir).filePath(QStringLiteral("data/html/Project.js"));
        QString resourcesDir = QDir(pkgDir).filePath(QStringLiteral("data/resources/ha"));
        QByteArray projectJsBytes;
        if (ok && QFileInfo::exists(projectJsPath)) {
            QFile f(projectJsPath);
            if (f.open(QIODevice::ReadOnly)) {
                projectJsBytes = f.readAll();
            }
        }

        if (!alive->load(std::memory_order_acquire) || cancelFlag->load(std::memory_order_acquire)) {
            return;
        }
        if (QCoreApplication *app = QCoreApplication::instance()) {
            QMetaObject::invokeMethod(
                app,
                [self, alive, cancelFlag, ctId, gen, ok, projectJsBytes, resourcesDir, outPngDir, displayFileName]() {
                    if (!alive->load(std::memory_order_acquire) || cancelFlag->load(std::memory_order_acquire) || !self) {
                        return;
                    }
                    auto it = self->m_pdfSlots.find(ctId);
                    if (it == self->m_pdfSlots.end() || it->jobGen != gen) {
                        return;
                    }
                    if (!ok || projectJsBytes.isEmpty()) {
                        it->loading = false;
                        it->cancelFlag.reset();
                        it->statusMessage = WhiteboardEngine::tr("No slides were found in the presentation package.");
                        emit self->pdfStateChanged();
                        return;
                    }

                    // Step 2: Evaluate Project.js on main thread with QJSEngine (~5ms)
                    QString jsSrc = QString::fromUtf8(projectJsBytes);
                    const qsizetype vcfgIdx = jsSrc.indexOf(QLatin1String("var vconfigdata"));
                    if (vcfgIdx > 0) {
                        jsSrc.truncate(vcfgIdx);
                    }

                    QJSEngine jsEngine;
                    const QJSValue projectData = jsEngine.evaluate(
                        QStringLiteral("(function(){\n") + jsSrc + QStringLiteral("\nreturn typeof projectdata !== 'undefined' ? projectdata : null;\n})()"));
                    if (projectData.isError() || !projectData.isObject()) {
                        it->loading = false;
                        it->cancelFlag.reset();
                        it->statusMessage = WhiteboardEngine::tr("Failed to parse presentation slide metadata.");
                        emit self->pdfStateChanged();
                        return;
                    }

                    const QJSValue dx = projectData.property(QStringLiteral("dx"));
                    const int slideCount = dx.isArray() ? dx.property(QStringLiteral("length")).toInt() : 0;
                    if (slideCount <= 0) {
                        it->loading = false;
                        it->cancelFlag.reset();
                        it->statusMessage = WhiteboardEngine::tr("No slides were found in the presentation package.");
                        emit self->pdfStateChanged();
                        return;
                    }

                    const double defaultW = projectData.property(QStringLiteral("de")).toNumber();
                    const double defaultH = projectData.property(QStringLiteral("df")).toNumber();

                    QVector<PresenterSlidePlan> plans;
                    plans.reserve(slideCount);
                    for (int i = 0; i < slideCount; ++i) {
                        const QString slideKey = dx.property(i).toString();
                        PresenterSlidePlan plan;
                        plan.width = (defaultW > 100.0) ? defaultW : 960.0;
                        plan.height = (defaultH > 100.0) ? defaultH : 720.0;
                        collectPresenterSlideOps(projectData, slideKey, resourcesDir, plan.ops, plan.width, plan.height);
                        plans.push_back(std::move(plan));
                    }

                    it->statusMessage = WhiteboardEngine::tr("Rendering %1 slides...").arg(slideCount);
                    emit self->pdfStateChanged();

                    // Step 3: Composite all slides to PNGs in background thread (pure QImage + QPainter)
                    QThread *renderWorker = QThread::create([self, alive, cancelFlag, ctId, gen, plans, outPngDir, displayFileName]() {
                        QStringList renderedFiles;
                        renderedFiles.reserve(plans.size());
                        const QDir outDir(outPngDir);
                        for (int i = 0; i < plans.size(); ++i) {
                            if (!alive->load(std::memory_order_acquire) || cancelFlag->load(std::memory_order_acquire)) {
                                return;
                            }
                            const QImage img = renderPresenterSlideImage(plans[i]);
                            const QString pngPath = outDir.filePath(
                                QStringLiteral("slide-%1.png").arg(i + 1, 4, 10, QLatin1Char('0')));
                            if (img.save(pngPath, "PNG")) {
                                renderedFiles.push_back(pngPath);
                            }
                        }

                        if (!alive->load(std::memory_order_acquire) || cancelFlag->load(std::memory_order_acquire)) {
                            return;
                        }
                        if (QCoreApplication *app2 = QCoreApplication::instance()) {
                            QMetaObject::invokeMethod(
                                app2,
                                [self, alive, cancelFlag, ctId, gen, renderedFiles, displayFileName]() {
                                    if (!alive->load(std::memory_order_acquire) || cancelFlag->load(std::memory_order_acquire) || !self) {
                                        return;
                                    }
                                    auto slotIt2 = self->m_pdfSlots.find(ctId);
                                    if (slotIt2 == self->m_pdfSlots.end() || slotIt2->jobGen != gen) {
                                        return;
                                    }
                                    slotIt2->loading = false;
                                    slotIt2->cancelFlag.reset();
                                    slotIt2->pageFiles = renderedFiles;
                                    slotIt2->totalPageCount = static_cast<int>(renderedFiles.size());
                                    slotIt2->imageCache.clear();
                                    slotIt2->imageCacheOrder.clear();
                                    if (renderedFiles.isEmpty()) {
                                        slotIt2->statusMessage = WhiteboardEngine::tr("No slides were found in the presentation package.");
                                    } else {
                                        slotIt2->loadedFileName = displayFileName;
                                        slotIt2->statusMessage = WhiteboardEngine::tr("%1 (%2 slides loaded)")
                                                                     .arg(displayFileName)
                                                                     .arg(renderedFiles.size());
                                    }
                                    emit self->pdfStateChanged();
                                    emit self->frameChanged();
                                },
                                Qt::QueuedConnection);
                        }
                    });
                    QObject::connect(renderWorker, &QThread::finished, renderWorker, &QObject::deleteLater);
                    renderWorker->start();
                },
                Qt::QueuedConnection);
        }
    });
    connect(extractWorker, &QThread::finished, extractWorker, &QObject::deleteLater);
    extractWorker->start();
}

void WhiteboardEngine::loadPdfFileIntoSlot(int ctId, quint64 gen, const QString &pdfPath, const QString &displayFileName)
{
    auto slotIt = m_pdfSlots.find(ctId);
    if (slotIt == m_pdfSlots.end() || slotIt->jobGen != gen) {
        return;
    }
    auto &slot = slotIt.value();
    const QString absPath = pdfPath;
    const QString fileName = displayFileName;

    slot.sourcePdfPath = absPath;
    slot.loading = true;
    slot.statusMessage = tr("Opening %1...").arg(fileName);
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
                errMsg = WhiteboardEngine::tr("Failed to open PDF file.");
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
                        it->statusMessage = WhiteboardEngine::tr("No pages found in PDF file.");
                    } else {
                        it->totalPageCount = pageCount;
                        it->loadedFileName = fileName;
                        if (renderedPageIdx >= 0 && !firstPageImg.isNull()) {
                            self->cacheRenderedPage(*it, renderedPageIdx, firstPageImg);
                        }
                        it->statusMessage = WhiteboardEngine::tr("%1 (%2 pages, smart loading)").arg(fileName).arg(pageCount);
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
        it->statusMessage = tr("pdftoppm not found (install poppler-utils).");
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
            it->statusMessage = tr("PDF conversion failed (make sure poppler-utils is installed).");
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
            it->statusMessage = tr("No pages were extracted from the PDF file.");
        } else {
            it->loadedFileName = fileName;
            it->statusMessage = tr("%1 (%2 pages loaded)").arg(fileName).arg(it->pageFiles.size());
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
