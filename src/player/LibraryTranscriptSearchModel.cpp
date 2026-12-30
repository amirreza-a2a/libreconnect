#include "LibraryTranscriptSearchModel.h"

#include "LibraryModel.h"
#include "SrtSubtitleWriter.h"
#include "TinyAsrManager.h"
#include "TranscriptEngine.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QFileInfo>
#include <QMetaObject>
#include <QMutexLocker>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kDebounceMs = 120;
constexpr int kMaxHitsPerSession = 5;
constexpr int kMaxTotalHits = 200;

struct SessionScanTarget {
    QString title;
    QString courseName;
    QString filePath;
};

QString resolveExistingCachePath(const QString &archivePath,
                                 const QString &preferredModel,
                                 const QString &overrideCacheDir,
                                 QString *resolvedModelOut)
{
    const QString norm = TinyAsrManager::normalizeModelId(preferredModel);
    const QStringList candidates = (norm == QLatin1String("fa"))
        ? QStringList{QStringLiteral("fa"), QStringLiteral("en-fa")}
        : QStringList{QStringLiteral("en-fa"), QStringLiteral("fa")};

    for (const QString &cand : candidates) {
        const QString path = TranscriptEngine::cacheFilePathFor(archivePath, cand, overrideCacheDir);
        if (!path.isEmpty() && QFileInfo::exists(path)) {
            if (resolvedModelOut) {
                *resolvedModelOut = cand;
            }
            return path;
        }
    }
    return {};
}

} // namespace

LibraryTranscriptSearchModel::LibraryTranscriptSearchModel(QObject *parent)
    : QAbstractListModel(parent)
{
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(kDebounceMs);
    connect(&m_debounceTimer, &QTimer::timeout, this, [this]() {
        scheduleSearch(true);
    });
}

LibraryTranscriptSearchModel::~LibraryTranscriptSearchModel()
{
    m_alive->store(false, std::memory_order_release);
    m_debounceTimer.stop();
    cancelWorker();
}

int LibraryTranscriptSearchModel::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(m_hits.size());
}

QVariant LibraryTranscriptSearchModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_hits.size())) {
        return {};
    }
    const SearchHit &hit = m_hits.at(index.row());
    switch (role) {
    case SessionTitleRole: return hit.sessionTitle;
    case CourseNameRole: return hit.courseName;
    case FilePathRole: return hit.filePath;
    case StartSecRole: return hit.startSec;
    case EndSecRole: return hit.endSec;
    case TimestampTextRole: return hit.timestampText;
    case SnippetRole: return hit.snippet;
    case ModelIdRole: return hit.modelId;
    case MatchCountInSessionRole: return hit.matchCountInSession;
    default: return {};
    }
}

QHash<int, QByteArray> LibraryTranscriptSearchModel::roleNames() const
{
    return {
        {SessionTitleRole, "sessionTitle"},
        {CourseNameRole, "courseName"},
        {FilePathRole, "filePath"},
        {StartSecRole, "startSec"},
        {EndSecRole, "endSec"},
        {TimestampTextRole, "timestampText"},
        {SnippetRole, "snippet"},
        {ModelIdRole, "modelId"},
        {MatchCountInSessionRole, "matchCountInSession"}
    };
}

LibraryModel *LibraryTranscriptSearchModel::libraryModel() const
{
    return m_libraryModel.data();
}

void LibraryTranscriptSearchModel::setLibraryModel(LibraryModel *model)
{
    if (m_libraryModel == model) {
        return;
    }
    if (m_libraryModel) {
        disconnect(m_libraryModel, nullptr, this, nullptr);
    }
    m_libraryModel = model;
    if (m_libraryModel) {
        connect(m_libraryModel, &LibraryModel::libraryChanged, this, [this]() {
            scheduleSearch(false);
        });
        connect(m_libraryModel, &LibraryModel::filterChanged, this, [this]() {
            scheduleSearch(false);
        });
    }
    emit libraryModelChanged();
    scheduleSearch(true);
}

void LibraryTranscriptSearchModel::setSearchQuery(const QString &query)
{
    const QString trimmed = query.trimmed();
    if (m_searchQuery == trimmed) {
        return;
    }
    m_searchQuery = trimmed;
    emit searchQueryChanged();
    if (m_searchQuery.isEmpty()) {
        m_debounceTimer.stop();
        if (!m_hits.isEmpty() || m_matchedSessionCount != 0) {
            beginResetModel();
            m_hits.clear();
            m_matchedSessionCount = 0;
            endResetModel();
            emit resultsChanged();
        }
        scheduleSearch(true);
    } else {
        scheduleSearch(false);
    }
}

void LibraryTranscriptSearchModel::setActiveModelId(const QString &modelId)
{
    const QString norm = TinyAsrManager::normalizeModelId(modelId);
    if (m_activeModelId == norm) {
        return;
    }
    m_activeModelId = norm;
    emit activeModelIdChanged();
    scheduleSearch(true);
}

void LibraryTranscriptSearchModel::setOverrideCacheDirForTest(const QString &cacheDir)
{
    m_overrideCacheDir = cacheDir;
    invalidateCache();
}

void LibraryTranscriptSearchModel::searchNow()
{
    m_debounceTimer.stop();
    scheduleSearch(true);
}

void LibraryTranscriptSearchModel::invalidateCache()
{
    {
        QMutexLocker locker(&m_cacheStore->mutex);
        m_cacheStore->entries.clear();
    }
    scheduleSearch(true);
}

void LibraryTranscriptSearchModel::clear()
{
    m_debounceTimer.stop();
    cancelWorker();
    const bool hadQuery = !m_searchQuery.isEmpty();
    const bool hadHits = !m_hits.isEmpty() || m_matchedSessionCount != 0;
    const bool wasSearching = m_searching;
    m_searchQuery.clear();
    m_searching = false;
    if (hadHits) {
        beginResetModel();
        m_hits.clear();
        m_matchedSessionCount = 0;
        endResetModel();
        emit resultsChanged();
    }
    if (hadQuery) {
        emit searchQueryChanged();
    }
    if (wasSearching) {
        emit stateChanged();
    }
}

QString LibraryTranscriptSearchModel::normalizeForSearch(const QString &text)
{
    QString out;
    out.reserve(text.size());
    bool lastWasSpace = true;

    for (const QChar ch : text) {
        const ushort code = ch.unicode();
        // Strip Arabic harakat/diacritics and tatweel
        if ((code >= 0x064B && code <= 0x065F) || code == 0x0670 || code == 0x0640) {
            continue;
        }
        QChar mapped = ch;
        if (code == 0x0643) {
            // Arabic Kaf -> Persian Kaf
            mapped = QChar(0x06A9);
        } else if (code == 0x064A || code == 0x0649) {
            // Arabic Yeh / Alef Maksura -> Persian Yeh
            mapped = QChar(0x06CC);
        } else if (code == 0x0629) {
            // Teh Marbuta -> Heh
            mapped = QChar(0x0647);
        } else if (code == 0x200C || ch.isSpace()) {
            // Treat ZWNJ and all whitespace uniformly as a single space
            if (!lastWasSpace) {
                out.append(QLatin1Char(' '));
                lastWasSpace = true;
            }
            continue;
        } else {
            mapped = ch.toLower();
        }
        out.append(mapped);
        lastWasSpace = false;
    }

    if (out.endsWith(QLatin1Char(' '))) {
        out.chop(1);
    }
    return out;
}

QString LibraryTranscriptSearchModel::formatTimestamp(double sec)
{
    if (!std::isfinite(sec) || sec < 0.0) {
        sec = 0.0;
    }
    const qint64 total = static_cast<qint64>(std::floor(sec + 0.5));
    const qint64 h = total / 3600;
    const qint64 m = (total % 3600) / 60;
    const qint64 s = total % 60;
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

QString LibraryTranscriptSearchModel::buildSnippet(const QString &text, const QString &query, int maxChars)
{
    const QString clean = text.simplified();
    if (clean.size() <= maxChars || maxChars < 24) {
        return clean;
    }

    qsizetype matchPos = -1;
    qsizetype matchLen = 0;

    const QString trimmedQuery = query.trimmed();
    if (!trimmedQuery.isEmpty()) {
        matchPos = clean.indexOf(trimmedQuery, 0, Qt::CaseInsensitive);
        if (matchPos >= 0) {
            matchLen = trimmedQuery.size();
        } else {
            // Map normalized match position back to approximate offset in original text
            const QString normText = normalizeForSearch(clean);
            const QString normQuery = normalizeForSearch(trimmedQuery);
            const qsizetype normPos = normQuery.isEmpty() ? -1 : normText.indexOf(normQuery);
            if (normPos >= 0 && !normText.isEmpty()) {
                matchPos = (normPos * clean.size()) / normText.size();
                matchLen = (std::min)(normQuery.size(), clean.size() - matchPos);
            }
        }
    }

    if (matchPos < 0) {
        qsizetype cut = maxChars;
        const qsizetype spaceIdx = clean.lastIndexOf(QLatin1Char(' '), cut);
        if (spaceIdx > maxChars / 2) {
            cut = spaceIdx;
        }
        return clean.left(cut).trimmed() + QStringLiteral("…");
    }

    const qsizetype contextBefore = (std::max)(qsizetype{12}, (maxChars - matchLen) / 2);
    qsizetype start = (std::max)(qsizetype{0}, matchPos - contextBefore);
    qsizetype end = (std::min)(clean.size(), start + maxChars);
    if (end - start < maxChars && start > 0) {
        start = (std::max)(qsizetype{0}, end - maxChars);
    }

    if (start > 0) {
        const qsizetype nextSpace = clean.indexOf(QLatin1Char(' '), start);
        if (nextSpace > start && nextSpace < matchPos && (nextSpace - start) < 16) {
            start = nextSpace + 1;
        }
    }
    if (end < clean.size()) {
        const qsizetype prevSpace = clean.lastIndexOf(QLatin1Char(' '), end);
        if (prevSpace > matchPos + matchLen && (end - prevSpace) < 16) {
            end = prevSpace;
        }
    }

    QString snippet = clean.mid(start, end - start).trimmed();
    if (start > 0) {
        snippet.prepend(QStringLiteral("…"));
    }
    if (end < clean.size()) {
        snippet.append(QStringLiteral("…"));
    }
    return snippet;
}

void LibraryTranscriptSearchModel::cancelWorker()
{
    ++m_searchGeneration;
    if (m_cancelToken) {
        m_cancelToken->store(true, std::memory_order_release);
    }
    if (m_worker && m_worker->isRunning()) {
        m_worker->wait(2000);
    }
}

void LibraryTranscriptSearchModel::scheduleSearch(bool immediate)
{
    if (!immediate) {
        m_debounceTimer.start();
        return;
    }

    cancelWorker();

    if (!m_libraryModel) {
        const bool changedState = m_searching || m_indexedSessionCount != 0;
        m_searching = false;
        m_indexedSessionCount = 0;
        if (!m_hits.isEmpty() || m_matchedSessionCount != 0) {
            beginResetModel();
            m_hits.clear();
            m_matchedSessionCount = 0;
            endResetModel();
            emit resultsChanged();
        }
        if (changedState) {
            emit stateChanged();
        }
        return;
    }

    const QVector<LibreConnect::LibraryEntry> scopedEntries =
        m_libraryModel->entriesForCourse(m_libraryModel->selectedCourse());

    QVector<SessionScanTarget> targets;
    targets.reserve(scopedEntries.size());
    for (const LibreConnect::LibraryEntry &entry : scopedEntries) {
        targets.push_back(SessionScanTarget{entry.title, entry.courseName, entry.filePath});
    }

    const QString query = m_searchQuery;
    const QString normQuery = normalizeForSearch(query);
    const QString activeModel = m_activeModelId;
    const QString overrideCacheDir = m_overrideCacheDir;

    const quint64 gen = ++m_searchGeneration;
    auto cancelToken = std::make_shared<std::atomic<bool>>(false);
    m_cancelToken = cancelToken;
    auto alive = m_alive;
    auto cacheStore = m_cacheStore;
    QPointer<LibraryTranscriptSearchModel> self(this);

    m_searching = true;
    emit stateChanged();

    QThread *worker = QThread::create([self, alive, cancelToken, cacheStore, gen,
                                       targets = std::move(targets),
                                       query, normQuery, activeModel, overrideCacheDir]() {
        QVector<SearchHit> results;
        int matchedSessions = 0;
        int indexedSessions = 0;

        for (const SessionScanTarget &target : targets) {
            if (cancelToken->load(std::memory_order_acquire) || !alive->load(std::memory_order_acquire)) {
                return;
            }

            QString resolvedModel;
            const QString cachePath = resolveExistingCachePath(
                target.filePath, activeModel, overrideCacheDir, &resolvedModel);
            if (cachePath.isEmpty()) {
                continue;
            }

            const QFileInfo fi(cachePath);
            const qint64 fSize = fi.size();
            const qint64 fMtime = fi.lastModified().isValid() ? fi.lastModified().toMSecsSinceEpoch() : 0;

            CachedTranscript cached;
            bool cacheHit = false;
            {
                QMutexLocker locker(&cacheStore->mutex);
                const auto it = cacheStore->entries.constFind(cachePath);
                if (it != cacheStore->entries.constEnd()
                    && it->fileSize == fSize
                    && it->modifiedMs == fMtime) {
                    cached = *it;
                    cacheHit = true;
                }
            }

            if (!cacheHit) {
                QString loadedModel;
                QVector<LibreConnect::TranscriptWord> words;
                if (!TranscriptEngine::loadCacheFile(cachePath, &loadedModel, &words)) {
                    continue;
                }
                const QVector<LibreConnect::TranscriptSegment> segs = LibreConnect::groupWordsIntoSegments(words);
                cached.fileSize = fSize;
                cached.modifiedMs = fMtime;
                cached.modelId = loadedModel.isEmpty() ? resolvedModel : loadedModel;
                cached.segments.reserve(segs.size());
                for (const LibreConnect::TranscriptSegment &seg : segs) {
                    IndexedSegment iseg;
                    iseg.startSec = seg.startSec;
                    iseg.endSec = seg.endSec;
                    iseg.text = seg.text;
                    iseg.normalizedText = normalizeForSearch(seg.text);
                    cached.segments.push_back(std::move(iseg));
                }
                {
                    QMutexLocker locker(&cacheStore->mutex);
                    cacheStore->entries.insert(cachePath, cached);
                }
            }

            if (cached.segments.isEmpty()) {
                continue;
            }
            ++indexedSessions;

            if (normQuery.isEmpty() || results.size() >= kMaxTotalHits) {
                continue;
            }

            // First count all matching segments in this session, keeping up to kMaxHitsPerSession hits
            QVector<SearchHit> sessionHits;
            int totalSessionMatches = 0;
            for (const IndexedSegment &seg : cached.segments) {
                if (cancelToken->load(std::memory_order_acquire) || !alive->load(std::memory_order_acquire)) {
                    return;
                }
                if (seg.normalizedText.contains(normQuery)) {
                    ++totalSessionMatches;
                    if (sessionHits.size() < kMaxHitsPerSession) {
                        SearchHit hit;
                        hit.sessionTitle = target.title;
                        hit.courseName = target.courseName;
                        hit.filePath = target.filePath;
                        hit.startSec = seg.startSec;
                        hit.endSec = seg.endSec;
                        hit.timestampText = formatTimestamp(seg.startSec);
                        hit.snippet = buildSnippet(seg.text, query);
                        hit.modelId = cached.modelId;
                        sessionHits.push_back(std::move(hit));
                    }
                }
            }

            if (totalSessionMatches > 0) {
                ++matchedSessions;
                for (SearchHit &hit : sessionHits) {
                    hit.matchCountInSession = totalSessionMatches;
                    results.push_back(std::move(hit));
                    if (results.size() >= kMaxTotalHits) {
                        break;
                    }
                }
            }
        }

        if (cancelToken->load(std::memory_order_acquire) || !alive->load(std::memory_order_acquire)) {
            return;
        }

        QCoreApplication *app = QCoreApplication::instance();
        if (!app) {
            return;
        }
        QMetaObject::invokeMethod(
            app,
            [self, alive, gen, results = std::move(results), matchedSessions, indexedSessions]() mutable {
                if (!alive->load(std::memory_order_acquire) || !self || gen != self->m_searchGeneration) {
                    return;
                }
                self->beginResetModel();
                self->m_hits = std::move(results);
                self->m_matchedSessionCount = matchedSessions;
                self->endResetModel();

                self->m_indexedSessionCount = indexedSessions;
                self->m_searching = false;
                emit self->resultsChanged();
                emit self->stateChanged();
            },
            Qt::QueuedConnection);
    });

    m_worker = worker;
    connect(worker, &QThread::finished, worker, &QObject::deleteLater);
    connect(worker, &QThread::finished, this, [this, worker]() {
        if (m_worker == worker) {
            m_worker = nullptr;
        }
    });
    worker->start();
}
