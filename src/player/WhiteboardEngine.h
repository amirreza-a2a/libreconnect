#pragma once

#include <QColor>
#include <QDateTime>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QPointF>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVector>
#include <QtQml/qqmlregistration.h>

#include <atomic>
#include <memory>

namespace LibreConnect {

struct ContentInfo {
    int ctId = -1;
    QString name;
    QString type; // e.g., "pdf2swf" or "whiteboard"
    QString downloadUrl;
};

struct WbShape {
    QString id;
    QString type; // "pencil", "rectangle", "oval", "ellipse", "line", "text"
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
    double rotation = 0.0;
    double alpha = 1.0;
    double strokeWeight = 2.0;
    int depth = 0;
    QColor strokeColor = Qt::black;
    QColor fillColor; // invalid = transparent
    bool hasFill = false;
    QString text;
    QVector<QPointF> points; // normalized [0..1] inside (x, y, width, height)
};

struct PdfViewState {
    int pageNum = 0;       // tPgNum (0-based top visible page)
    int bottomPageNum = 0; // bPgNum (0-based bottom visible page)
    double topPct = 0.0;   // tPgPct [0..1]
    double bottomPct = 1.0;// bPgPct [0..1]
    double aspectRatio = 1.333333;
    double zoomRatio = 1.0;
    int rotation = 0;
    bool valid = false;
};

struct ContentEvent {
    enum class Kind {
        SwitchContent,
        PdfState,
        WbPageChange,
        WbShapeUpsert,
        WbShapeDelete,
        PointerUpdate
    };

    double timeSec = 0.0;
    Kind kind = Kind::SwitchContent;

    int ctId = -1;
    int pageIdx = 0;
    double nativeWidth = 800.0;
    double nativeHeight = 600.0;

    PdfViewState pdfState;
    WbShape shape;
    QString shapeId;

    bool pointerVisible = false;
    double pointerX = -1.0; // percentage [0..100]
    double pointerY = -1.0;
    bool hasPointerVisible = false;
    bool hasPointerX = false;
    bool hasPointerY = false;
};

struct ParsedWhiteboardData {
    QString extractedDir;
    QHash<int, ContentInfo> catalog;
    QVector<ContentEvent> events;
    QVariantList contentSections;
    QVector<int> pdfCtIds; // distinct ctIds of type pdf2swf used in this recording
    int pdfEventCount = 0;
    int whiteboardEventCount = 0;
};

struct WhiteboardExportSnapshot {
    QHash<int, ContentInfo> catalog;
    QVector<ContentEvent> events;
    QVector<int> pdfCtIds;
    QHash<int, QString> pdfSourcePaths;
    QHash<int, int> pdfPageCounts;
    QHash<int, QStringList> pdfPageFiles;
    QHash<int, QHash<int, QImage>> pdfCachedImages;
};

struct PdfDocSlot {
    int ctId = -1;
    QString expectedName;
    QString downloadUrl;
    QString sourcePdfPath;
    QString loadedFileName;
    int totalPageCount = 0;
    bool loading = false;
    QString statusMessage;
    QStringList pageFiles;
    QHash<int, QImage> imageCache;
    QVector<int> imageCacheOrder;
    QSet<int> pendingPages;
    quint64 jobGen = 0;
    std::shared_ptr<std::atomic<bool>> cancelFlag;
    QPointer<QProcess> process;
};

} // namespace LibreConnect

class WhiteboardEngine : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("WhiteboardEngine is owned by TimelineEngine")

    Q_PROPERTY(bool hasContent READ hasContent NOTIFY contentChanged)
    Q_PROPERTY(int currentCtId READ currentCtId NOTIFY frameChanged)
    Q_PROPERTY(QString currentContentName READ currentContentName NOTIFY frameChanged)
    Q_PROPERTY(bool currentContentIsPdf READ currentContentIsPdf NOTIFY frameChanged)
    Q_PROPERTY(int currentPdfPage READ currentPdfPage NOTIFY frameChanged)
    Q_PROPERTY(int currentWbPage READ currentWbPage NOTIFY frameChanged)
    Q_PROPERTY(int activeShapeCount READ activeShapeCount NOTIFY frameChanged)

    // Active-PDF-aware properties (automatically reflect whichever PDF ctId is currently on screen)
    Q_PROPERTY(QString expectedPdfName READ expectedPdfName NOTIFY pdfStateChanged)
    Q_PROPERTY(QString expectedPdfDownloadUrl READ expectedPdfDownloadUrl NOTIFY pdfStateChanged)
    Q_PROPERTY(bool pdfLoading READ pdfLoading NOTIFY pdfStateChanged)
    Q_PROPERTY(bool pdfLoaded READ pdfLoaded NOTIFY pdfStateChanged)
    Q_PROPERTY(int pdfPageCount READ pdfPageCount NOTIFY pdfStateChanged)
    Q_PROPERTY(QString pdfStatusMessage READ pdfStatusMessage NOTIFY pdfStateChanged)
    Q_PROPERTY(int totalPdfCount READ totalPdfCount NOTIFY contentChanged)
    Q_PROPERTY(int loadedPdfCount READ loadedPdfCount NOTIFY pdfStateChanged)
    Q_PROPERTY(bool hasMissingPdfs READ hasMissingPdfs NOTIFY pdfStateChanged)
    Q_PROPERTY(int firstMissingPdfCtId READ firstMissingPdfCtId NOTIFY pdfStateChanged)
    Q_PROPERTY(int promptTargetPdfCtId READ promptTargetPdfCtId NOTIFY pdfStateChanged)
    Q_PROPERTY(QString promptTargetPdfName READ promptTargetPdfName NOTIFY pdfStateChanged)
    Q_PROPERTY(QString promptTargetPdfDownloadUrl READ promptTargetPdfDownloadUrl NOTIFY pdfStateChanged)
    Q_PROPERTY(QString systemSearchMessage READ systemSearchMessage NOTIFY pdfStateChanged)
    Q_PROPERTY(QVariantList contentSections READ contentSections NOTIFY contentChanged)

public:
    explicit WhiteboardEngine(QObject *parent = nullptr);
    ~WhiteboardEngine() override;

    void reset();
    static LibreConnect::ParsedWhiteboardData parseFromDirectory(const QString &extractedDir, const QDateTime &globalT0);
    void applyParsedData(LibreConnect::ParsedWhiteboardData &&data, const QString &sourceZipDir = QString());
    LibreConnect::WhiteboardExportSnapshot createExportSnapshot() const;
    void loadFromExportSnapshot(const LibreConnect::WhiteboardExportSnapshot &snap);
    int appliedIndex() const { return m_appliedIndex; }

    Q_INVOKABLE void updatePosition(double positionSec);
    Q_INVOKABLE void loadLocalPdf(const QString &pdfPathOrUrl, int targetCtId = -1);
    Q_INVOKABLE bool searchSystemForPdf(int targetCtId = -1);

    bool hasContent() const { return !m_events.isEmpty(); }
    int currentCtId() const { return m_currentCtId; }
    QString currentContentName() const;
    bool currentContentIsPdf() const;
    int currentPdfPage() const { return m_currentPdfState.pageNum + 1; }
    int currentWbPage() const { return m_currentWbPage + 1; }
    int activeShapeCount() const { return static_cast<int>(m_activeShapes.size()); }

    QString expectedPdfName() const;
    QString expectedPdfDownloadUrl() const;
    bool pdfLoading() const;
    bool pdfLoaded() const;
    int pdfPageCount() const;
    QString pdfStatusMessage() const;
    int totalPdfCount() const { return static_cast<int>(m_pdfCtIds.size()); }
    int loadedPdfCount() const;
    bool hasMissingPdfs() const;
    int firstMissingPdfCtId() const;
    int promptTargetPdfCtId() const;
    QString promptTargetPdfName() const;
    QString promptTargetPdfDownloadUrl() const;
    QString systemSearchMessage() const { return m_systemSearchMessage; }
    QVariantList contentSections() const { return m_contentSections; }

    // Frame data consumed by WhiteboardCanvas
    const QVector<LibreConnect::WbShape> &activeShapes() const { return m_activeShapes; }
    QVector<LibreConnect::WbShape> shapesForPage(int ctId, int pageIdx) const;
    double nativeWidth() const { return m_nativeWidth; }
    double nativeHeight() const { return m_nativeHeight; }
    const LibreConnect::PdfViewState &currentPdfState() const { return m_currentPdfState; }
    bool pointerVisible() const { return m_pointerVisible; }
    QPointF pointerPercent() const { return {m_pointerX, m_pointerY}; }
    QImage currentPdfPageImage() const;
    QImage pdfPageImage(int pageIdx) const;

signals:
    void contentChanged();
    void frameChanged();
    void pdfStateChanged();
    void missingPdfsDetected();

private:
    static void parseContentCatalog(const QString &xmlPath, QHash<int, LibreConnect::ContentInfo> &catalogOut);
    static void parseFtContentXml(const QString &xmlPath,
                                  const QDateTime &globalT0,
                                  QVector<LibreConnect::ContentEvent> &eventsOut,
                                  int &pdfEventsOut,
                                  int &wbEventsOut);
    const LibreConnect::PdfDocSlot *findSlot(int ctId) const noexcept;
    void loadRememberedPdfsOnly();
    void cancelAllPdfProcesses();
    void cancelPdfProcessFor(int ctId);
    void requestPdfPageAsync(int ctId, int pageIdx) const;
    void cacheRenderedPage(LibreConnect::PdfDocSlot &slot, int pageIdx, const QImage &img) const;
    int resolveTargetPdfCtId(int requestedCtId = -1) const;
    static QString findPdftoppmExecutable();

    static QDateTime parseStartTime(const QString &xmlPath);
    static LibreConnect::PdfViewState parseMemento(const QString &memento);
    static QColor colorFromAdobeInt(const QString &str, bool *ok = nullptr);

    void rebuildStateUpTo(int eventIndex);
    void applyEvent(const LibreConnect::ContentEvent &ev);
    void refreshActiveShapesCache();

    std::shared_ptr<std::atomic<bool>> m_alive = std::make_shared<std::atomic<bool>>(true);
    QString m_extractedDir;
    QString m_sourceZipDir;
    QString m_systemSearchMessage;
    QHash<int, LibreConnect::ContentInfo> m_catalog;
    QVector<LibreConnect::ContentEvent> m_events;
    QVariantList m_contentSections;
    QVector<int> m_pdfCtIds;
    mutable QHash<int, LibreConnect::PdfDocSlot> m_pdfSlots;

    // Playback replay state
    int m_appliedIndex = -1;
    int m_currentCtId = -1;
    int m_currentWbPage = 0;
    double m_nativeWidth = 800.0;
    double m_nativeHeight = 600.0;
    LibreConnect::PdfViewState m_currentPdfState;
    bool m_pointerVisible = false;
    double m_pointerX = 50.0;
    double m_pointerY = 50.0;

    // Per (ctId, wbPage) -> map of shapeId -> WbShape
    QHash<QPair<int, int>, QHash<QString, LibreConnect::WbShape>> m_pages;
    QHash<int, int> m_lastWbPagePerCt;
    QVector<LibreConnect::WbShape> m_activeShapes;
    bool m_synchronousPdfRender = false;
};
