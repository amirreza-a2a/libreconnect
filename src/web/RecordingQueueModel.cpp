#include "RecordingQueueModel.h"
#include "FormatUtils.h"

#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QtWebEngineCore/QWebEngineDownloadRequest>

#include <algorithm>

namespace {

bool isLiveDebugEnabled()
{
    return qEnvironmentVariableIntValue("LIBRECONNECT_LIVE_DEBUG") > 0;
}

bool isShirazSessOrigin(const QString &portalOrigin)
{
    const QUrl u(portalOrigin.trimmed());
    if (!u.isValid()) {
        return false;
    }
    const QString firstLabel = u.host().trimmed().toLower().section(QLatin1Char('.'), 0, 0);
    static const QRegularExpression sessLabelRe(QStringLiteral(R"(^sess\d*$)"));
    return sessLabelRe.match(firstLabel).hasMatch()
        || u.path().contains(QLatin1String("/sess/"), Qt::CaseInsensitive);
}

bool isValidZipFile(const QString &filePath)
{
    const QFileInfo fi(filePath);
    if (!fi.exists() || fi.size() <= LibreConnect::FormatUtils::kMinValidZipBytes) {
        return false;
    }
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    return f.read(4) == QByteArray("\x50\x4B\x03\x04", 4);
}

} // namespace

RecordingQueueModel::RecordingQueueModel(QObject *parent)
    : QAbstractListModel(parent)
{
}

RecordingQueueModel::~RecordingQueueModel()
{
    cancelAllDownloadsInternal(false);
}

void RecordingQueueModel::setBaseDownloadsDir(const QString &dir)
{
    if (m_baseDownloadsDir == dir) {
        return;
    }
    m_baseDownloadsDir = dir;
    if (!m_items.isEmpty() && !m_running) {
        recomputePathsAndDiskStatus();
        emit dataChanged(index(0), index(static_cast<int>(m_items.size()) - 1));
        emit metadataChanged();
        emit summaryChanged();
    }
}

int RecordingQueueModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(m_items.size());
}

QVariant RecordingQueueModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size()) {
        return {};
    }
    const auto &it = m_items.at(index.row());
    switch (role) {
    case RowNumberRole: return it.rowNumber;
    case DateRole: return it.date;
    case TimeRole: return it.time;
    case TitleRole: return it.title;
    case UrlRole: return it.recordingUrl;
    case SlugRole: return it.slug;
    case FileNameRole: return it.fileName;
    case FilePathRole: return it.filePath;
    case SelectedRole: return it.selected;
    case ExistsOnDiskRole: return it.existsOnDisk;
    case StatusRole: return it.status;
    case ProgressRole: return it.progress;
    case StatusTextRole: return it.statusText;
    default: return {};
    }
}

QHash<int, QByteArray> RecordingQueueModel::roleNames() const
{
    return {
        {RowNumberRole, "rowNumber"},
        {DateRole, "date"},
        {TimeRole, "time"},
        {TitleRole, "title"},
        {UrlRole, "url"},
        {SlugRole, "slug"},
        {FileNameRole, "fileName"},
        {FilePathRole, "filePath"},
        {SelectedRole, "selected"},
        {ExistsOnDiskRole, "existsOnDisk"},
        {StatusRole, "status"},
        {ProgressRole, "progress"},
        {StatusTextRole, "statusText"},
    };
}

QString RecordingQueueModel::sanitizeFileComponent(const QString &raw, const QString &fallback)
{
    return LibreConnect::FormatUtils::sanitizeFileComponent(raw, fallback);
}

QString RecordingQueueModel::extractRecordingSlug(const QString &urlStr)
{
    return LibreConnect::FormatUtils::extractRecordingSlug(urlStr);
}

QUrl RecordingQueueModel::buildZipDownloadUrl(const QString &recordingUrl, const QString &fileName)
{
    Q_UNUSED(fileName);
    const QString slug = LibreConnect::FormatUtils::extractRecordingSlug(recordingUrl);
    return LibreConnect::FormatUtils::buildZipDownloadUrl(recordingUrl, slug);
}

bool RecordingQueueModel::isRecordingUrl(const QString &urlStr) const
{
    return !LibreConnect::FormatUtils::extractRecordingSlug(urlStr).isEmpty();
}

QString RecordingQueueModel::buildZipDownloadUrlString(const QString &recordingUrl) const
{
    const QString slug = LibreConnect::FormatUtils::extractRecordingSlug(recordingUrl);
    return LibreConnect::FormatUtils::buildZipDownloadUrl(recordingUrl, slug).toString();
}

int RecordingQueueModel::selectedCount() const
{
    int count = 0;
    for (const auto &it : m_items) {
        if (it.selected) {
            ++count;
        }
    }
    return count;
}

int RecordingQueueModel::failedCount() const
{
    int count = 0;
    for (const auto &it : m_items) {
        if (it.status == QLatin1String("error")) {
            ++count;
        }
    }
    return count;
}

double RecordingQueueModel::overallProgress() const
{
    if (m_totalInBatch <= 0) {
        return 0.0;
    }
    double activeFrac = 0.0;
    if (m_activeIndex >= 0 && m_activeIndex < m_items.size()) {
        const double p = m_items.at(m_activeIndex).progress;
        if (p > 0.0) {
            activeFrac = p;
        }
    }
    return std::clamp((static_cast<double>(m_completedInBatch) + activeFrac) / static_cast<double>(m_totalInBatch), 0.0, 1.0);
}

void RecordingQueueModel::loadDetectedSessions(const QVariantMap &payload)
{
    if (m_running) {
        return;
    }

    const QVariantList rawSessions = payload.value(QStringLiteral("sessions")).toList();
    if (rawSessions.isEmpty()) {
        return;
    }

    beginResetModel();
    m_items.clear();
    m_queue.clear();
    m_activeIndex = -1;
    m_waitingForWebDownload = false;
    m_totalInBatch = 0;
    m_completedInBatch = 0;
    m_summaryText.clear();

    m_courseName = payload.value(QStringLiteral("courseName")).toString().trimmed();
    m_teacherName = payload.value(QStringLiteral("teacherName")).toString().trimmed();
    m_semester = payload.value(QStringLiteral("semester")).toString().trimmed();
    m_portalOrigin = payload.value(QStringLiteral("portalOrigin")).toString().trimmed();

    QSet<QString> seenSlugs;
    int seq = 0;
    for (const QVariant &v : rawSessions) {
        const QVariantMap map = v.toMap();
        const QString url = map.value(QStringLiteral("url")).toString().trimmed();
        const QString slug = LibreConnect::FormatUtils::extractRecordingSlug(url);
        if (slug.isEmpty() || seenSlugs.contains(slug)) {
            continue;
        }
        seenSlugs.insert(slug);
        ++seq;

        LibreConnect::RecordingItem item;
        item.rowNumber = map.value(QStringLiteral("rowNumber")).toString().trimmed();
        if (item.rowNumber.isEmpty()) {
            item.rowNumber = QString::number(seq);
        }
        item.date = map.value(QStringLiteral("date")).toString().trimmed();
        item.time = map.value(QStringLiteral("time")).toString().trimmed();
        item.title = map.value(QStringLiteral("title")).toString().trimmed();
        if (item.title.isEmpty()) {
            item.title = tr("Session %1 (%2)").arg(item.rowNumber, slug);
        }
        item.recordingUrl = url;
        item.slug = slug;
        m_items.push_back(std::move(item));
    }

    recomputePathsAndDiskStatus();
    endResetModel();

    for (const auto &it : std::as_const(m_items)) {
        emit detectedRecordingUrl(it.recordingUrl);
    }

    emit metadataChanged();
    emit summaryChanged();
}

void RecordingQueueModel::clearSessions()
{
    if (m_running || m_items.isEmpty()) {
        return;
    }
    beginResetModel();
    m_items.clear();
    m_courseName.clear();
    m_teacherName.clear();
    m_semester.clear();
    m_portalOrigin.clear();
    m_targetFolder.clear();
    m_summaryText.clear();
    endResetModel();
    emit metadataChanged();
    emit summaryChanged();
}

void RecordingQueueModel::recomputePathsAndDiskStatus()
{
    const QString folderLeaf = m_courseName.isEmpty()
                                   ? QStringLiteral("Recordings")
                                   : LibreConnect::FormatUtils::sanitizeFileComponent(m_courseName, QStringLiteral("Recordings"));
    m_targetFolder = QDir::cleanPath(QDir(m_baseDownloadsDir).filePath(folderLeaf));

    const QDir dir(m_targetFolder);
    QSet<QString> usedLowerNames;

    for (int i = 0; i < m_items.size(); ++i) {
        auto &it = m_items[i];
        QString baseName = LibreConnect::FormatUtils::sanitizeFileComponent(it.title, it.slug);
        if (!it.date.isEmpty()) {
            const QString cleanDate = LibreConnect::FormatUtils::sanitizeFileComponent(it.date, QString());
            if (!cleanDate.isEmpty() && !baseName.contains(cleanDate)) {
                baseName = QStringLiteral("%1_%2").arg(cleanDate, baseName);
            }
        }
        QString candidate = baseName + QStringLiteral(".zip");
        if (usedLowerNames.contains(candidate.toLower())) {
            candidate = QStringLiteral("%1_%2.zip").arg(baseName, it.slug);
        }
        usedLowerNames.insert(candidate.toLower());

        it.fileName = candidate;
        it.filePath = QDir::cleanPath(dir.filePath(it.fileName));

        const QFileInfo fi(it.filePath);
        it.existsOnDisk = fi.exists() && fi.size() > LibreConnect::FormatUtils::kMinValidZipBytes;
        if (it.existsOnDisk) {
            it.status = QStringLiteral("exists");
            it.progress = 1.0;
            it.statusText = tr("Available (%1)").arg(LibreConnect::FormatUtils::formatBytes(fi.size()));
            it.selected = false;
        } else {
            it.status = QStringLiteral("pending");
            it.progress = 0.0;
            it.statusText.clear();
            it.selected = true;
        }
    }
}

void RecordingQueueModel::openTargetFolder()
{
    const QString folder = m_targetFolder.isEmpty() ? m_baseDownloadsDir : m_targetFolder;
    if (folder.isEmpty()) {
        return;
    }
    QDir().mkpath(folder);
    QDesktopServices::openUrl(QUrl::fromLocalFile(folder));
}

void RecordingQueueModel::toggleSelected(int index)
{
    if (m_running || index < 0 || index >= m_items.size()) {
        return;
    }
    m_items[index].selected = !m_items[index].selected;
    notifyRowChanged(index);
    emit summaryChanged();
}

void RecordingQueueModel::selectAll()
{
    if (m_running || m_items.isEmpty()) {
        return;
    }
    for (auto &it : m_items) {
        it.selected = true;
    }
    emit dataChanged(index(0), index(static_cast<int>(m_items.size()) - 1), {SelectedRole});
    emit summaryChanged();
}

void RecordingQueueModel::selectNone()
{
    if (m_running || m_items.isEmpty()) {
        return;
    }
    for (auto &it : m_items) {
        it.selected = false;
    }
    emit dataChanged(index(0), index(static_cast<int>(m_items.size()) - 1), {SelectedRole});
    emit summaryChanged();
}

void RecordingQueueModel::selectNotDownloaded()
{
    if (m_running || m_items.isEmpty()) {
        return;
    }
    for (auto &it : m_items) {
        it.selected = !it.existsOnDisk && it.status != QLatin1String("done");
    }
    emit dataChanged(index(0), index(static_cast<int>(m_items.size()) - 1), {SelectedRole});
    emit summaryChanged();
}

void RecordingQueueModel::startSelectedDownloads()
{
    if (m_running) {
        return;
    }

    m_queue.clear();
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].selected) {
            m_items[i].status = QStringLiteral("queued");
            m_items[i].progress = 0.0;
            m_items[i].statusText = tr("Queued");
            m_items[i].retriedWithSso = false;
            m_items[i].candidateIndex = 0;
            m_items[i].downloadCandidates.clear();
            m_queue.push_back(i);
            notifyRowChanged(i);
        }
    }

    if (m_queue.isEmpty()) {
        return;
    }

    QDir().mkpath(m_targetFolder);
    m_running = true;
    m_waitingForWebDownload = false;
    m_totalInBatch = static_cast<int>(m_queue.size());
    m_completedInBatch = 0;
    m_summaryText = tr("Preparing download queue (%1 sessions)...").arg(m_totalInBatch);
    emit summaryChanged();

    startNextInQueue();
}

void RecordingQueueModel::retryFailed()
{
    if (m_running) {
        return;
    }
    m_queue.clear();
    for (int i = 0; i < m_items.size(); ++i) {
        if (m_items[i].status == QLatin1String("error")) {
            m_items[i].selected = true;
            m_items[i].status = QStringLiteral("queued");
            m_items[i].progress = 0.0;
            m_items[i].statusText = tr("Queued for retry");
            m_items[i].retriedWithSso = false;
            m_items[i].candidateIndex = 0;
            m_items[i].downloadCandidates.clear();
            m_queue.push_back(i);
            notifyRowChanged(i);
        }
    }
    if (m_queue.isEmpty()) {
        return;
    }

    QDir().mkpath(m_targetFolder);
    m_running = true;
    m_waitingForWebDownload = false;
    m_totalInBatch = static_cast<int>(m_queue.size());
    m_completedInBatch = 0;
    m_summaryText = tr("Retrying %1 sessions...").arg(m_totalInBatch);
    emit summaryChanged();

    startNextInQueue();
}

void RecordingQueueModel::cancelAllDownloadsInternal(bool emitSignals)
{
    const bool wasRunning = m_running;
    m_running = false;
    m_waitingForWebDownload = false;

    if (m_activeWebDownload) {
        disconnect(m_activeWebDownload, nullptr, this, nullptr);
        m_activeWebDownload->cancel();
        m_activeWebDownload = nullptr;
    }

    if (!m_activePartPath.isEmpty()) {
        QFile::remove(m_activePartPath);
        m_activePartPath.clear();
    }

    if (wasRunning && emitSignals) {
        emit browserTransferCancelled();
    }

    if (m_activeIndex >= 0 && m_activeIndex < m_items.size()) {
        m_items[m_activeIndex].status = QStringLiteral("cancelled");
        m_items[m_activeIndex].progress = 0.0;
        m_items[m_activeIndex].statusText = tr("Canceled");
        if (emitSignals) {
            notifyRowChanged(m_activeIndex);
        }
        m_activeIndex = -1;
    }

    for (int idx : m_queue) {
        if (idx >= 0 && idx < m_items.size() && m_items[idx].status == QLatin1String("queued")) {
            m_items[idx].status = m_items[idx].existsOnDisk ? QStringLiteral("exists") : QStringLiteral("pending");
            m_items[idx].statusText = m_items[idx].existsOnDisk ? tr("Available") : QString();
            if (emitSignals) {
                notifyRowChanged(idx);
            }
        }
    }
    m_queue.clear();

    if (wasRunning) {
        m_summaryText = tr("Download queue stopped.");
        if (emitSignals) {
            emit summaryChanged();
        }
    }
}

void RecordingQueueModel::cancelAllDownloads()
{
    cancelAllDownloadsInternal(true);
}

void RecordingQueueModel::startNextInQueue()
{
    if (!m_running) {
        return;
    }
    if (m_queue.isEmpty()) {
        m_running = false;
        m_waitingForWebDownload = false;
        m_activeIndex = -1;
        const int errs = failedCount();
        if (errs > 0) {
            m_summaryText = tr("Queue finished: %1 downloaded, %2 failed").arg(m_completedInBatch).arg(errs);
        } else {
            m_summaryText = tr("All %1 sessions downloaded successfully.").arg(m_completedInBatch);
        }
        emit summaryChanged();
        return;
    }

    const int nextIdx = m_queue.takeFirst();
    beginItemDownload(nextIdx, false);
}

void RecordingQueueModel::beginItemDownload(int idx, bool runSsoFirst)
{
    if (!m_running || idx < 0 || idx >= m_items.size()) {
        return;
    }

    m_activeIndex = idx;
    auto &it = m_items[idx];

    if (it.downloadCandidates.isEmpty()) {
        it.downloadCandidates = LibreConnect::FormatUtils::buildZipDownloadCandidates(it.recordingUrl, it.slug);
        it.candidateIndex = 0;
    }

    const QUrl dlUrl = (it.candidateIndex >= 0 && it.candidateIndex < it.downloadCandidates.size())
                           ? it.downloadCandidates.at(it.candidateIndex)
                           : QUrl();
    if (!dlUrl.isValid()) {
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Queue] invalid recordingUrl idx=%1 url=%2")
                                     .arg(idx)
                                     .arg(LibreConnect::FormatUtils::redactUrlForDebug(it.recordingUrl));
        }
        it.status = QStringLiteral("error");
        it.statusText = tr("Invalid session URL");
        notifyRowChanged(idx);
        emit summaryChanged();
        startNextInQueue();
        return;
    }

    if (isLiveDebugEnabled()) {
        const QUrl recParsed(it.recordingUrl);
        QString recOrigin = QStringLiteral("%1://%2").arg(recParsed.scheme().toLower(), recParsed.host().toLower());
        if (recParsed.port() > 0) {
            recOrigin += QStringLiteral(":%1").arg(recParsed.port());
        }
        qInfo().noquote() << QStringLiteral(
            "[LiveDebug Queue] begin idx=%1 slug=%2 targetOrigin=%3 targetPath=%4 dlUrl=%5 attempt=%6/%7 runSso=%8 portal=%9")
            .arg(idx)
            .arg(it.slug)
            .arg(recOrigin)
            .arg(recParsed.path().isEmpty() ? QStringLiteral("/") : recParsed.path())
            .arg(LibreConnect::FormatUtils::redactUrlForDebug(dlUrl.toString()))
            .arg(it.candidateIndex + 1)
            .arg(it.downloadCandidates.size())
            .arg(runSsoFirst ? 1 : 0)
            .arg(LibreConnect::FormatUtils::redactUrlForDebug(m_portalOrigin));
    }

    QDir().mkpath(m_targetFolder);
    it.status = QStringLiteral("downloading");
    it.progress = 0.0;
    it.statusText = runSsoFirst
                        ? tr("Acquiring automatic SESS session...")
                        : tr("Connecting in browser...");
    m_summaryText = tr("Downloading %1 of %2: %3")
                        .arg(m_completedInBatch + 1)
                        .arg(m_totalInBatch)
                        .arg(it.title);
    m_waitingForWebDownload = true;
    notifyRowChanged(idx);
    emit summaryChanged();

    emit browserDownloadRequested(dlUrl.toString(), it.recordingUrl, m_portalOrigin, runSsoFirst);
}

bool RecordingQueueModel::tryHandleWebDownload(QObject *downloadObj)
{
    if (!m_running || !m_waitingForWebDownload || m_activeIndex < 0 || m_activeIndex >= m_items.size()) {
        return false;
    }

    auto *dl = qobject_cast<QWebEngineDownloadRequest *>(downloadObj);
    if (!dl) {
        return false;
    }

    m_waitingForWebDownload = false;
    m_activeWebDownload = dl;

    const int idx = m_activeIndex;
    auto &it = m_items[idx];

    QDir().mkpath(m_targetFolder);
    // Download to a staging .part file so any existing it.filePath is preserved until verification succeeds
    const QString partFileName = it.fileName + QStringLiteral(".part");
    const QString partPath = QDir(m_targetFolder).filePath(partFileName);
    QFile::remove(partPath);
    m_activePartPath = partPath;

    dl->setDownloadDirectory(m_targetFolder);
    dl->setDownloadFileName(partFileName);

    it.status = QStringLiteral("downloading");
    it.progress = 0.0;
    it.statusText = tr("Starting download...");
    notifyRowChanged(idx);
    emit summaryChanged();

    const QPointer<QWebEngineDownloadRequest> dlPtr(dl);

    auto updateProgress = [this, dlPtr, idx]() {
        if (!dlPtr || m_activeWebDownload != dlPtr || !m_running || idx < 0 || idx >= m_items.size()) {
            return;
        }
        const qint64 rec = dlPtr->receivedBytes();
        const qint64 tot = dlPtr->totalBytes();
        auto &item = m_items[idx];
        if (tot > 0) {
            item.progress = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            item.statusText = tr("%1 of %2")
                                  .arg(LibreConnect::FormatUtils::formatBytes(rec),
                                       LibreConnect::FormatUtils::formatBytes(tot));
        } else {
            item.progress = -1.0;
            item.statusText = LibreConnect::FormatUtils::formatBytes(rec);
        }
        notifyRowChanged(idx);
        emit summaryChanged();
    };

    connect(dl, &QWebEngineDownloadRequest::receivedBytesChanged, this, updateProgress);
    connect(dl, &QWebEngineDownloadRequest::totalBytesChanged, this, updateProgress);

    connect(dl, &QWebEngineDownloadRequest::stateChanged, this, [this, dlPtr, idx, partPath](QWebEngineDownloadRequest::DownloadState state) {
        if (!dlPtr || m_activeWebDownload != dlPtr) {
            return;
        }
        if (state == QWebEngineDownloadRequest::DownloadCompleted) {
            m_activeWebDownload = nullptr;
            m_activePartPath.clear();
            if (!m_running || idx < 0 || idx >= m_items.size()) {
                return;
            }
            auto &item = m_items[idx];
            const QString downloadedPath = QDir(dlPtr->downloadDirectory()).filePath(dlPtr->downloadFileName());

            // Verify ZIP magic bytes (PK\x03\x04) and minimum size before marking "done"
            if (!isValidZipFile(downloadedPath)) {
                const qint64 badSize = QFileInfo(downloadedPath).size();
                QByteArray badBytes;
                {
                    QFile badFile(downloadedPath);
                    if (badFile.open(QIODevice::ReadOnly)) {
                        badBytes = badFile.read(65536);
                    }
                }
                const bool looksText = !badBytes.isEmpty() && !badBytes.left(512).contains('\0');
                const QString snippet = looksText ? QString::fromUtf8(badBytes) : QString();
                if (isLiveDebugEnabled()) {
                    qInfo().noquote() << QStringLiteral(
                        "[LiveDebug Queue] invalid ZIP payload idx=%1 slug=%2 bytes=%3 looksText=%4 dlUrl=%5")
                        .arg(idx)
                        .arg(item.slug)
                        .arg(badSize)
                        .arg(looksText ? 1 : 0)
                        .arg(LibreConnect::FormatUtils::redactUrlForDebug(
                            (item.candidateIndex >= 0 && item.candidateIndex < item.downloadCandidates.size())
                                ? item.downloadCandidates.at(item.candidateIndex).toString()
                                : item.recordingUrl));
                }
                QFile::remove(downloadedPath);
                const QFileInfo existingFi(item.filePath);
                item.existsOnDisk = existingFi.exists() && existingFi.size() > LibreConnect::FormatUtils::kMinValidZipBytes;
                handleItemDownloadFailure(idx,
                                          looksText ? QString() : tr("The downloaded file is not a valid ZIP archive"),
                                          looksText,
                                          dlPtr->url().toString(),
                                          snippet);
                return;
            }

            const QString finalPath = item.filePath;
            if (downloadedPath != finalPath) {
                if (QFile::exists(finalPath) && !QFile::remove(finalPath)) {
                    QFile::remove(downloadedPath);
                    item.status = QStringLiteral("error");
                    item.progress = 0.0;
                    item.statusText = tr("Failed to replace existing file");
                    notifyRowChanged(idx);
                    emit summaryChanged();
                    startNextInQueue();
                    return;
                }
                if (!QFile::rename(downloadedPath, finalPath)) {
                    QFile::remove(downloadedPath);
                    item.status = QStringLiteral("error");
                    item.progress = 0.0;
                    item.statusText = tr("Failed to save final file");
                    notifyRowChanged(idx);
                    emit summaryChanged();
                    startNextInQueue();
                    return;
                }
            }

            const QFileInfo fi(finalPath);
            item.existsOnDisk = fi.exists() && fi.size() > LibreConnect::FormatUtils::kMinValidZipBytes;
            item.selected = false;
            item.status = QStringLiteral("done");
            item.progress = 1.0;
            item.statusText = tr("Downloaded (%1)").arg(LibreConnect::FormatUtils::formatBytes(fi.size()));
            ++m_completedInBatch;
            notifyRowChanged(idx);
            emit summaryChanged();
            emit itemDownloadCompleted(finalPath);

            startNextInQueue();
        } else if (state == QWebEngineDownloadRequest::DownloadCancelled ||
                   state == QWebEngineDownloadRequest::DownloadInterrupted) {
            m_activeWebDownload = nullptr;
            m_activePartPath.clear();
            QFile::remove(partPath);
            if (!m_running || idx < 0 || idx >= m_items.size()) {
                return;
            }
            auto &item = m_items[idx];
            item.status = QStringLiteral("error");
            item.progress = 0.0;
            item.statusText = tr("Download interrupted by browser");
            notifyRowChanged(idx);
            emit summaryChanged();

            startNextInQueue();
        }
    });

    dl->accept();
    return true;
}

void RecordingQueueModel::notifyBrowserDownloadFailed(const QString &reason, bool htmlReturned)
{
    notifyBrowserDownloadFailedDetailed(reason, htmlReturned, QString(), QString());
}

void RecordingQueueModel::notifyBrowserDownloadFailedDetailed(const QString &reason,
                                                              bool htmlReturned,
                                                              const QString &finalUrl,
                                                              const QString &bodySnippet)
{
    if (!m_running || !m_waitingForWebDownload || m_activeIndex < 0 || m_activeIndex >= m_items.size()) {
        return;
    }

    handleItemDownloadFailure(m_activeIndex, reason, htmlReturned, finalUrl, bodySnippet);
}

void RecordingQueueModel::handleItemDownloadFailure(int idx,
                                                    const QString &reason,
                                                    bool htmlReturned,
                                                    const QString &finalUrl,
                                                    const QString &bodySnippet)
{
    if (!m_running || idx < 0 || idx >= m_items.size()) {
        return;
    }

    auto &item = m_items[idx];

    const QString cleanReason = reason.trimmed();
    const QString cleanFinalUrl = finalUrl.trimmed();
    const QString combinedLower = (cleanReason + QLatin1Char(' ') + bodySnippet).toLower();
    const QString finalLower = cleanFinalUrl.toLower();
    const QString finalHost = QUrl(cleanFinalUrl).host().trimmed().toLower();
    const QString firstHostLabel = finalHost.section(QLatin1Char('.'), 0, 0);

    static const QRegularExpression pwdInputRe(QStringLiteral(R"(type\s*=\s*["']?password\b)"));
    const bool isLogin = combinedLower.contains(QStringLiteral("[lc_pwd_input]"))
        || pwdInputRe.match(combinedLower).hasMatch()
        || finalLower.contains(QLatin1String("/system/login"))
        || finalLower.contains(QLatin1String("/cas/login"))
        || finalLower.contains(QLatin1String("/cas/"))
        || finalLower.contains(QLatin1String("/login/index.php"))
        || finalLower.contains(QLatin1String("/saml/"))
        || finalLower.contains(QLatin1String("/oauth2/"))
        || finalLower.contains(QLatin1String("/openid-connect/"))
        || finalLower.contains(QLatin1String("/auth/realms/"))
        || finalLower.contains(QLatin1String("/sso/"))
        || firstHostLabel == QLatin1String("sso")
        || firstHostLabel == QLatin1String("cas")
        || firstHostLabel == QLatin1String("auth")
        || firstHostLabel == QLatin1String("login")
        || combinedLower.contains(QLatin1String("401"))
        || combinedLower.contains(QLatin1String("no-login"))
        || combinedLower.contains(QLatin1String("samlrequest"))
        || combinedLower.contains(QLatin1String("samlresponse"))
        || combinedLower.contains(QLatin1String("adobe connect login"))
        || combinedLower.contains(QLatin1String("adobe connect central login"))
        || (combinedLower.contains(QLatin1String("login")) && combinedLower.contains(QLatin1String("password")))
        || (combinedLower.contains(QLatin1String("username")) && combinedLower.contains(QLatin1String("password")))
        || (combinedLower.contains(QLatin1String("adobe connect")) && combinedLower.contains(QLatin1String("login")))
        || (combinedLower.contains(QStringLiteral("نام کاربری"))
            && (combinedLower.contains(QStringLiteral("رمز"))
                || combinedLower.contains(QStringLiteral("کلمه عبور"))
                || combinedLower.contains(QStringLiteral("گذرواژه"))))
        || combinedLower.contains(QStringLiteral("ورود"));

    const bool isForbidden = !isLogin && (
        combinedLower.contains(QLatin1String("403"))
        || combinedLower.contains(QLatin1String("access denied"))
        || combinedLower.contains(QLatin1String("forbidden"))
        || combinedLower.contains(QLatin1String("not authorized"))
        || combinedLower.contains(QLatin1String("no-access")));

    static const QRegularExpression word404Re(
        QStringLiteral(R"((?:^|\b)(?:http\s+|error\s+|status\s*[:/]?\s*)?404(?:\b|$))"));
    const bool isNotFound = !isLogin && !isForbidden && (
        combinedLower.contains(QLatin1String("not found"))
        || combinedLower.contains(QLatin1String("no-such-item"))
        || combinedLower.contains(QLatin1String("cannot find"))
        || combinedLower.contains(QLatin1String("does not exist"))
        || combinedLower.contains(QStringLiteral("یافت نشد"))
        || combinedLower.contains(QStringLiteral("پیدا نشد"))
        || word404Re.match(combinedLower).hasMatch());

    const bool isSessPortal = isShirazSessOrigin(m_portalOrigin);

    // If a Shiraz SESS portal returned an HTML login/auth page on vc*, run SESS SSO handshake once.
    if (htmlReturned && !item.retriedWithSso && isSessPortal && (isLogin || isForbidden || !isNotFound)) {
        item.retriedWithSso = true;
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral("[LiveDebug Queue] retrying with Shiraz SESS SSO idx=%1 slug=%2")
                                     .arg(idx)
                                     .arg(item.slug);
        }
        QMetaObject::invokeMethod(
            this,
            [this, idx]() { beginItemDownload(idx, true); },
            Qt::QueuedConnection);
        return;
    }

    // Try fallback ZIP candidate (e.g. without ?download=zip or without subpath prefix) on 404 or non-login HTML.
    if ((isNotFound || (htmlReturned && !isLogin && !isForbidden))
        && item.candidateIndex + 1 < item.downloadCandidates.size()) {
        ++item.candidateIndex;
        if (isLiveDebugEnabled()) {
            qInfo().noquote() << QStringLiteral(
                "[LiveDebug Queue] fallback attempt idx=%1 slug=%2 nextCandidate=%3/%4 url=%5 prevReason=%6")
                .arg(idx)
                .arg(item.slug)
                .arg(item.candidateIndex + 1)
                .arg(item.downloadCandidates.size())
                .arg(LibreConnect::FormatUtils::redactUrlForDebug(item.downloadCandidates.at(item.candidateIndex).toString()))
                .arg(cleanReason.left(64));
        }
        QMetaObject::invokeMethod(
            this,
            [this, idx]() { beginItemDownload(idx, false); },
            Qt::QueuedConnection);
        return;
    }

    if (isLiveDebugEnabled()) {
        const QString curDlUrl = (item.candidateIndex >= 0 && item.candidateIndex < item.downloadCandidates.size())
                                     ? item.downloadCandidates.at(item.candidateIndex).toString()
                                     : item.recordingUrl;
        qInfo().noquote() << QStringLiteral(
            "[LiveDebug Queue] failed idx=%1 slug=%2 dlUrl=%3 finalUrl=%4 html=%5 reason=%6")
            .arg(idx)
            .arg(item.slug)
            .arg(LibreConnect::FormatUtils::redactUrlForDebug(curDlUrl))
            .arg(LibreConnect::FormatUtils::redactUrlForDebug(cleanFinalUrl))
            .arg(htmlReturned ? 1 : 0)
            .arg(cleanReason.left(80));
    }

    m_waitingForWebDownload = false;
    item.status = QStringLiteral("error");
    item.progress = 0.0;

    if (isNotFound) {
        item.statusText = tr("ZIP not found on server (404): /output/%1.zip is unavailable").arg(item.slug);
    } else if (isForbidden) {
        item.statusText = tr("Access to recording denied (403): check permissions or session");
    } else if (isLogin) {
        item.statusText = tr("Session expired or sign-in required in Web View");
    } else if (LibreConnect::FormatUtils::isLikelyLmsWrapperUrl(cleanFinalUrl)
               || (htmlReturned && !cleanReason.isEmpty())) {
        item.statusText = tr("Unsupported page instead of ZIP: %1").arg(cleanReason.left(48));
    } else if (htmlReturned) {
        item.statusText = tr("Server returned a web page instead of a ZIP file (likely unsupported)");
    } else if (!cleanReason.isEmpty()) {
        item.statusText = cleanReason.left(80);
    } else {
        item.statusText = tr("ZIP file was not available for this session");
    }

    notifyRowChanged(idx);
    emit summaryChanged();

    startNextInQueue();
}

void RecordingQueueModel::notifyRowChanged(int idx)
{
    if (idx < 0 || idx >= m_items.size()) {
        return;
    }
    const QModelIndex mi = index(idx);
    emit dataChanged(mi, mi);
}
