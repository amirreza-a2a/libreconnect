#include "RecordingQueueModel.h"
#include "FormatUtils.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QSet>
#include <QUrl>
#include <QtWebEngineCore/QWebEngineDownloadRequest>

#include <algorithm>

namespace {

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
            item.title = tr("جلسه %1 (%2)").arg(item.rowNumber, slug);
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
            it.statusText = tr("موجود (%1)").arg(LibreConnect::FormatUtils::formatBytes(fi.size()));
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
            m_items[i].statusText = tr("در صف دانلود");
            m_items[i].retriedWithSso = false;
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
    m_summaryText = tr("در حال آماده‌سازی صف دانلود (%1 جلسه)...").arg(m_totalInBatch);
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
            m_items[i].statusText = tr("در صف تلاش مجدد");
            m_items[i].retriedWithSso = false;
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
    m_summaryText = tr("تلاش مجدد برای %1 جلسه...").arg(m_totalInBatch);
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
        m_items[m_activeIndex].statusText = tr("لغو شد");
        if (emitSignals) {
            notifyRowChanged(m_activeIndex);
        }
        m_activeIndex = -1;
    }

    for (int idx : m_queue) {
        if (idx >= 0 && idx < m_items.size() && m_items[idx].status == QLatin1String("queued")) {
            m_items[idx].status = m_items[idx].existsOnDisk ? QStringLiteral("exists") : QStringLiteral("pending");
            m_items[idx].statusText = m_items[idx].existsOnDisk ? tr("موجود") : QString();
            if (emitSignals) {
                notifyRowChanged(idx);
            }
        }
    }
    m_queue.clear();

    if (wasRunning) {
        m_summaryText = tr("صف دانلود متوقف شد.");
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
            m_summaryText = tr("صف پایان یافت: %1 جلسه دانلود شد، %2 خطا").arg(m_completedInBatch).arg(errs);
        } else {
            m_summaryText = tr("تمام %1 جلسه با موفقیت دانلود شدند.").arg(m_completedInBatch);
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

    const QUrl dlUrl = LibreConnect::FormatUtils::buildZipDownloadUrl(it.recordingUrl, it.slug);
    if (!dlUrl.isValid()) {
        it.status = QStringLiteral("error");
        it.statusText = tr("آدرس جلسه معتبر نیست");
        notifyRowChanged(idx);
        emit summaryChanged();
        startNextInQueue();
        return;
    }

    QDir().mkpath(m_targetFolder);
    it.status = QStringLiteral("downloading");
    it.progress = 0.0;
    it.statusText = runSsoFirst
                        ? tr("در حال دریافت نشست خودکار از سس...")
                        : tr("در حال اتصال در مرورگر...");
    m_summaryText = tr("در حال دانلود %1 از %2: %3")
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
    it.statusText = tr("شروع دانلود...");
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
            item.statusText = tr("%1 از %2")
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
                QFile::remove(downloadedPath);
                const QFileInfo existingFi(item.filePath);
                item.existsOnDisk = existingFi.exists() && existingFi.size() > LibreConnect::FormatUtils::kMinValidZipBytes;
                item.status = QStringLiteral("error");
                item.progress = 0.0;
                item.statusText = tr("فایل دریافت‌شده یک آرشیو ZIP معتبر نیست");
                notifyRowChanged(idx);
                emit summaryChanged();
                startNextInQueue();
                return;
            }

            const QString finalPath = item.filePath;
            if (downloadedPath != finalPath) {
                if (QFile::exists(finalPath) && !QFile::remove(finalPath)) {
                    QFile::remove(downloadedPath);
                    item.status = QStringLiteral("error");
                    item.progress = 0.0;
                    item.statusText = tr("جایگزینی فایل قبلی ناموفق بود");
                    notifyRowChanged(idx);
                    emit summaryChanged();
                    startNextInQueue();
                    return;
                }
                if (!QFile::rename(downloadedPath, finalPath)) {
                    QFile::remove(downloadedPath);
                    item.status = QStringLiteral("error");
                    item.progress = 0.0;
                    item.statusText = tr("ذخیرهٔ فایل نهایی ناموفق بود");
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
            item.statusText = tr("دانلود شد (%1)").arg(LibreConnect::FormatUtils::formatBytes(fi.size()));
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
            item.statusText = tr("دانلود توسط مرورگر متوقف شد");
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
    if (!m_running || !m_waitingForWebDownload || m_activeIndex < 0 || m_activeIndex >= m_items.size()) {
        return;
    }

    const int idx = m_activeIndex;
    auto &item = m_items[idx];

    // If vc2 returned an HTML page instead of starting a ZIP download, run SESS SSO handshake once!
    // Dispatch via QueuedConnection to avoid re-entrant signal loops.
    if (htmlReturned && !item.retriedWithSso && !m_portalOrigin.isEmpty()) {
        item.retriedWithSso = true;
        QMetaObject::invokeMethod(
            this,
            [this, idx]() { beginItemDownload(idx, true); },
            Qt::QueuedConnection);
        return;
    }

    m_waitingForWebDownload = false;
    item.status = QStringLiteral("error");
    item.progress = 0.0;
    item.statusText = reason.trimmed().isEmpty()
                          ? tr("فایل ZIP برای این جلسه در دسترس نبود")
                          : tr("پاسخ سرور: %1").arg(reason.trimmed().left(64));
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
