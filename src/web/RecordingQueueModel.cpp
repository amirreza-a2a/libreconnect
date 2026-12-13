#include "RecordingQueueModel.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <QtWebEngineCore/QWebEngineDownloadRequest>

#include <algorithm>

RecordingQueueModel::RecordingQueueModel(QNetworkAccessManager *nam, QObject *parent)
    : QAbstractListModel(parent)
    , m_nam(nam)
{
}

RecordingQueueModel::~RecordingQueueModel()
{
    cancelAllDownloads();
}

void RecordingQueueModel::setBaseDownloadsDir(const QString &dir)
{
    if (m_baseDownloadsDir == dir) {
        return;
    }
    m_baseDownloadsDir = dir;
    if (!m_items.isEmpty() && !m_running) {
        recomputePathsAndDiskStatus();
        emit dataChanged(index(0), index(m_items.size() - 1));
        emit metadataChanged();
        emit summaryChanged();
    }
}

int RecordingQueueModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return m_items.size();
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
    QString s = raw.trimmed();
    s.replace(QChar(0x064A), QChar(0x06CC));
    s.replace(QChar(0x0643), QChar(0x06A9));
    static const QRegularExpression illegalRe(QStringLiteral(R"([\\/:*?"<>|\r\n\t]+)"));
    s.replace(illegalRe, QStringLiteral("-"));
    static const QRegularExpression multiSpaceRe(QStringLiteral(R"(\s+)"));
    s.replace(multiSpaceRe, QStringLiteral(" "));
    s = s.trimmed();
    while (s.endsWith(QLatin1Char('.')) || s.endsWith(QLatin1Char('-'))) {
        s.chop(1);
        s = s.trimmed();
    }
    if (s.size() > 96) {
        s = s.left(96).trimmed();
    }
    return s.isEmpty() ? fallback : s;
}

QString RecordingQueueModel::extractRecordingSlug(const QString &urlStr)
{
    const QUrl u(urlStr.trimmed());
    if (!u.isValid()) {
        return {};
    }
    const QStringList segs = u.path().split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (segs.isEmpty()) {
        return {};
    }
    static const QRegularExpression slugRe(QStringLiteral(R"(^p[a-z0-9]{6,20}$)"),
                                           QRegularExpression::CaseInsensitiveOption);
    if (slugRe.match(segs.constFirst()).hasMatch()) {
        return segs.constFirst();
    }
    return {};
}

QUrl RecordingQueueModel::buildZipDownloadUrl(const QString &recordingUrl, const QString &fileName)
{
    const QUrl base(recordingUrl.trimmed());
    if (!base.isValid() || base.host().isEmpty()) {
        return {};
    }
    const QString slug = extractRecordingSlug(recordingUrl);
    if (slug.isEmpty()) {
        return {};
    }
    const QString safeAscii = fileName.isEmpty() ? QStringLiteral("recording") : slug;
    QString origin = base.scheme() + QStringLiteral("://") + base.host();
    if (base.port() > 0) {
        origin += QStringLiteral(":%1").arg(base.port());
    }
    return QUrl(QStringLiteral("%1/%2/output/%3.zip?download=zip").arg(origin, slug, safeAscii));
}

QString RecordingQueueModel::buildZipDownloadUrlString(const QString &recordingUrl) const
{
    return buildZipDownloadUrl(recordingUrl, QStringLiteral("recording")).toString();
}

QString RecordingQueueModel::formatBytes(qint64 bytes)
{
    QString raw;
    if (bytes < 1024) {
        raw = QStringLiteral("%1 B").arg(bytes);
    } else if (bytes < 1024 * 1024) {
        raw = QStringLiteral("%1 KB").arg(QString::number(static_cast<double>(bytes) / 1024.0, 'f', 1));
    } else {
        raw = QStringLiteral("%1 MB").arg(QString::number(static_cast<double>(bytes) / (1024.0 * 1024.0), 'f', 2));
    }
    return QStringLiteral("\u2066%1\u2069").arg(raw);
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
        const QString slug = extractRecordingSlug(url);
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
                                   : sanitizeFileComponent(m_courseName, QStringLiteral("Recordings"));
    m_targetFolder = QDir(m_baseDownloadsDir).filePath(folderLeaf);

    const QDir dir(m_targetFolder);
    QSet<QString> usedLowerNames;

    for (int i = 0; i < m_items.size(); ++i) {
        auto &it = m_items[i];
        QString baseName = sanitizeFileComponent(it.title, it.slug);
        if (!it.date.isEmpty()) {
            const QString cleanDate = sanitizeFileComponent(it.date, QString());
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
        it.filePath = dir.filePath(it.fileName);

        const QFileInfo fi(it.filePath);
        it.existsOnDisk = fi.exists() && fi.size() > 1024;
        if (it.existsOnDisk) {
            it.status = QStringLiteral("exists");
            it.progress = 1.0;
            it.statusText = tr("موجود (%1)").arg(formatBytes(fi.size()));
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
    emit dataChanged(index(0), index(m_items.size() - 1), {SelectedRole});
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
    emit dataChanged(index(0), index(m_items.size() - 1), {SelectedRole});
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
    emit dataChanged(index(0), index(m_items.size() - 1), {SelectedRole});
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
    m_totalInBatch = m_queue.size();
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
    m_totalInBatch = m_queue.size();
    m_completedInBatch = 0;
    m_summaryText = tr("تلاش مجدد برای %1 جلسه...").arg(m_totalInBatch);
    emit summaryChanged();

    startNextInQueue();
}

void RecordingQueueModel::cancelAllDownloads()
{
    const bool wasRunning = m_running;
    m_running = false;
    m_waitingForWebDownload = false;

    if (m_activeWebDownload) {
        disconnect(m_activeWebDownload, nullptr, this, nullptr);
        m_activeWebDownload->cancel();
        m_activeWebDownload = nullptr;
    }

    if (wasRunning) {
        emit browserTransferCancelled();
    }

    if (m_activeIndex >= 0 && m_activeIndex < m_items.size()) {
        m_items[m_activeIndex].status = QStringLiteral("cancelled");
        m_items[m_activeIndex].progress = 0.0;
        m_items[m_activeIndex].statusText = tr("لغو شد");
        notifyRowChanged(m_activeIndex);
        m_activeIndex = -1;
    }

    for (int idx : m_queue) {
        if (idx >= 0 && idx < m_items.size() && m_items[idx].status == QLatin1String("queued")) {
            m_items[idx].status = m_items[idx].existsOnDisk ? QStringLiteral("exists") : QStringLiteral("pending");
            m_items[idx].statusText = m_items[idx].existsOnDisk ? tr("موجود") : QString();
            notifyRowChanged(idx);
        }
    }
    m_queue.clear();

    if (wasRunning) {
        m_summaryText = tr("صف دانلود متوقف شد.");
        emit summaryChanged();
    }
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

    const QUrl dlUrl = buildZipDownloadUrl(it.recordingUrl, it.fileName);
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
    // Remove pre-existing file so Chromium saves cleanly under exact target filename
    QFile::remove(it.filePath);
    dl->setDownloadDirectory(m_targetFolder);
    dl->setDownloadFileName(it.fileName);

    it.status = QStringLiteral("downloading");
    it.progress = 0.0;
    it.statusText = tr("شروع دانلود...");
    notifyRowChanged(idx);
    emit summaryChanged();

    auto updateProgress = [this, dl, idx]() {
        if (m_activeWebDownload != dl || !m_running || idx < 0 || idx >= m_items.size()) {
            return;
        }
        const qint64 rec = dl->receivedBytes();
        const qint64 tot = dl->totalBytes();
        auto &item = m_items[idx];
        if (tot > 0) {
            item.progress = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            item.statusText = tr("%1 از %2").arg(formatBytes(rec), formatBytes(tot));
        } else {
            item.progress = -1.0;
            item.statusText = formatBytes(rec);
        }
        notifyRowChanged(idx);
        emit summaryChanged();
    };

    connect(dl, &QWebEngineDownloadRequest::receivedBytesChanged, this, updateProgress);
    connect(dl, &QWebEngineDownloadRequest::totalBytesChanged, this, updateProgress);

    connect(dl, &QWebEngineDownloadRequest::stateChanged, this, [this, dl, idx](QWebEngineDownloadRequest::DownloadState state) {
        if (m_activeWebDownload != dl) {
            return;
        }
        if (state == QWebEngineDownloadRequest::DownloadCompleted) {
            m_activeWebDownload = nullptr;
            if (!m_running || idx < 0 || idx >= m_items.size()) {
                return;
            }
            auto &item = m_items[idx];
            const QString actualPath = QDir(dl->downloadDirectory()).filePath(dl->downloadFileName());
            item.filePath = actualPath;
            const QFileInfo fi(actualPath);
            item.existsOnDisk = fi.exists() && fi.size() > 1024;
            item.selected = false;
            item.status = QStringLiteral("done");
            item.progress = 1.0;
            item.statusText = tr("دانلود شد (%1)").arg(formatBytes(fi.size()));
            ++m_completedInBatch;
            notifyRowChanged(idx);
            emit summaryChanged();
            emit itemDownloadCompleted(actualPath);

            startNextInQueue();
        } else if (state == QWebEngineDownloadRequest::DownloadCancelled ||
                   state == QWebEngineDownloadRequest::DownloadInterrupted) {
            m_activeWebDownload = nullptr;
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
    if (htmlReturned && !item.retriedWithSso && !m_portalOrigin.isEmpty()) {
        item.retriedWithSso = true;
        beginItemDownload(idx, true);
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
