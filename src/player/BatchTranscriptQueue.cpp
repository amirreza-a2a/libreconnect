#include "BatchTranscriptQueue.h"

#include "LibraryModel.h"
#include "TimelineEngine.h"
#include "TinyAsrManager.h"
#include "TranscriptEngine.h"

#include <QDir>
#include <QFileInfo>
#include <QMetaObject>

#include <algorithm>

BatchTranscriptQueue::BatchTranscriptQueue(QObject *parent)
    : QAbstractListModel(parent)
{
}

BatchTranscriptQueue::~BatchTranscriptQueue()
{
    ++m_stepGeneration;
    if (m_testCancel) {
        m_testCancel();
    }
    if (m_headlessTranscript) {
        m_headlessTranscript->cancel();
    }
}

int BatchTranscriptQueue::rowCount(const QModelIndex &parent) const
{
    if (parent.isValid()) {
        return 0;
    }
    return static_cast<int>(m_items.size());
}

QVariant BatchTranscriptQueue::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= static_cast<int>(m_items.size())) {
        return {};
    }
    const QueueItem &item = m_items.at(index.row());
    switch (role) {
    case FilePathRole: return item.filePath;
    case TitleRole: return item.title;
    case StatusRole: return static_cast<int>(item.status);
    case ProgressRole: return item.progress;
    case ErrorRole: return item.error;
    default: return {};
    }
}

QHash<int, QByteArray> BatchTranscriptQueue::roleNames() const
{
    return {
        {FilePathRole, "filePath"},
        {TitleRole, "title"},
        {StatusRole, "status"},
        {ProgressRole, "progress"},
        {ErrorRole, "error"}
    };
}

int BatchTranscriptQueue::remainingCount() const
{
    int count = 0;
    for (const QueueItem &item : m_items) {
        if (item.status == Pending || item.status == Running) {
            ++count;
        }
    }
    return count;
}

double BatchTranscriptQueue::overallProgress() const
{
    if (m_items.isEmpty()) {
        return 0.0;
    }
    double sum = 0.0;
    for (const QueueItem &item : m_items) {
        switch (item.status) {
        case Completed:
        case Skipped:
        case Failed:
        case Cancelled:
            sum += 1.0;
            break;
        case Running:
            sum += std::clamp(item.progress, 0.0, 1.0);
            break;
        case Pending:
        default:
            break;
        }
    }
    return std::clamp(sum / static_cast<double>(m_items.size()), 0.0, 1.0);
}

double BatchTranscriptQueue::currentItemProgress() const
{
    if (m_currentIndex < 0 || m_currentIndex >= static_cast<int>(m_items.size())) {
        return 0.0;
    }
    return m_items.at(m_currentIndex).progress;
}

QString BatchTranscriptQueue::currentTitle() const
{
    if (m_currentIndex < 0 || m_currentIndex >= static_cast<int>(m_items.size())) {
        return {};
    }
    return m_items.at(m_currentIndex).title;
}

void BatchTranscriptQueue::setOverrideCacheDirForTest(const QString &cacheDir)
{
    m_overrideCacheDir = cacheDir;
    if (m_headlessTranscript) {
        m_headlessTranscript->setOverrideCacheDirForTest(cacheDir);
    }
}

void BatchTranscriptQueue::setRunnerForTest(TestRunner runner, std::function<void()> onCancel)
{
    m_testRunner = std::move(runner);
    m_testCancel = std::move(onCancel);
}

void BatchTranscriptQueue::ensureHeadlessEngines()
{
    if (!m_headlessTimeline) {
        m_headlessTimeline = std::make_unique<TimelineEngine>();
        connect(m_headlessTimeline.get(), &TimelineEngine::timelineReady, this, [this]() {
            if (!m_running || m_currentIndex < 0 || m_currentIndex >= static_cast<int>(m_items.size())) {
                return;
            }
            if (QDir::cleanPath(m_headlessTimeline->archivePath()) != m_items.at(m_currentIndex).filePath) {
                return;
            }
            const quint64 gen = m_stepGeneration;
            if (m_headlessTimeline->audioSegments().isEmpty()) {
                finishActiveItem(gen, false, tr("No audio segments available in this class."));
                return;
            }
            if (!m_headlessTranscript) {
                finishActiveItem(gen, false, tr("Transcription engine is unavailable."));
                return;
            }
            m_headlessTranscript->startTranscription(
                m_headlessTimeline.get(), m_asrManager.data(), m_activeModelId);
        });
        connect(m_headlessTimeline.get(), &TimelineEngine::errorMessageChanged, this, [this]() {
            if (!m_running || m_currentIndex < 0 || !m_headlessTimeline) {
                return;
            }
            const QString err = m_headlessTimeline->errorMessage();
            if (!err.isEmpty()) {
                finishActiveItem(m_stepGeneration, false, err);
            }
        });
    }

    if (!m_headlessTranscript) {
        m_headlessTranscript = std::make_unique<TranscriptEngine>();
        if (!m_overrideCacheDir.isEmpty()) {
            m_headlessTranscript->setOverrideCacheDirForTest(m_overrideCacheDir);
        }
        connect(m_headlessTranscript.get(), &TranscriptEngine::progressChanged, this, [this]() {
            if (!m_running || m_currentIndex < 0 || m_currentIndex >= static_cast<int>(m_items.size())
                || !m_headlessTranscript) {
                return;
            }
            const double p = std::clamp(m_headlessTranscript->progress(), 0.0, 1.0);
            m_items[m_currentIndex].progress = p;
            const QModelIndex idx = index(m_currentIndex);
            emit dataChanged(idx, idx, {ProgressRole});
            emit progressChanged();
        });
        connect(m_headlessTranscript.get(), &TranscriptEngine::transcriptionCompleted, this, [this]() {
            finishActiveItem(m_stepGeneration, true, QString());
        });
        connect(m_headlessTranscript.get(), &TranscriptEngine::transcriptionFailed, this, [this](const QString &msg) {
            finishActiveItem(m_stepGeneration, false, msg);
        });
    }
}

int BatchTranscriptQueue::enqueueSessions(const QStringList &filePaths,
                                          TinyAsrManager *asrManager,
                                          const QString &modelId)
{
    m_errorMessage.clear();

    const QString effectiveModel = modelId.trimmed().isEmpty()
        ? (asrManager ? asrManager->selectedModel() : QStringLiteral("en-fa"))
        : TinyAsrManager::normalizeModelId(modelId);

    if (!m_testRunner) {
        if (!asrManager || !asrManager->supported()) {
            m_errorMessage = tr("TinyASR offline transcription is not enabled in this build.");
            emit stateChanged();
            return 0;
        }
        if (asrManager->selectedModel() != effectiveModel) {
            asrManager->setSelectedModel(effectiveModel);
        }
        asrManager->refreshStatus();
        if (!asrManager->installed() || asrManager->modelPath().isEmpty() || asrManager->vadPath().isEmpty()) {
            m_errorMessage = tr("Download the TinyASR speech model first in Settings or the Transcript tab.");
            emit stateChanged();
            return 0;
        }
    }

    // If a previous batch already finished, clear it before starting a fresh queue.
    if (!m_running && !m_items.isEmpty()) {
        clearFinished();
    }

    m_asrManager = asrManager;
    m_activeModelId = effectiveModel;

    QVector<QueueItem> toAppend;
    toAppend.reserve(filePaths.size());

    auto alreadyQueued = [this, &toAppend](const QString &cleanPath) {
        for (const QueueItem &item : m_items) {
            if ((item.status == Pending || item.status == Running) && item.filePath == cleanPath) {
                return true;
            }
        }
        for (const QueueItem &item : toAppend) {
            if (item.filePath == cleanPath) {
                return true;
            }
        }
        return false;
    };

    for (const QString &rawPath : filePaths) {
        const QString cleanPath = QDir::cleanPath(rawPath.trimmed());
        if (cleanPath.isEmpty() || !QFileInfo::exists(cleanPath) || alreadyQueued(cleanPath)) {
            continue;
        }
        QueueItem item;
        item.filePath = cleanPath;
        item.title = QFileInfo(cleanPath).completeBaseName();
        item.status = Pending;
        toAppend.push_back(std::move(item));
    }

    if (toAppend.isEmpty()) {
        m_errorMessage = tr("No valid sessions selected for transcription.");
        emit stateChanged();
        return 0;
    }

    const int startRow = static_cast<int>(m_items.size());
    const int endRow = startRow + static_cast<int>(toAppend.size()) - 1;
    beginInsertRows(QModelIndex(), startRow, endRow);
    for (QueueItem &item : toAppend) {
        m_items.push_back(std::move(item));
    }
    endInsertRows();

    const int addedCount = static_cast<int>(toAppend.size());
    if (!m_running) {
        m_running = true;
        updateStatusText();
        emit stateChanged();
        emit progressChanged();
        QMetaObject::invokeMethod(this, [this]() { startNext(); }, Qt::QueuedConnection);
    } else {
        updateStatusText();
        emit stateChanged();
        emit progressChanged();
    }

    return addedCount;
}

int BatchTranscriptQueue::enqueueCourse(LibraryModel *libraryModel,
                                        const QString &courseName,
                                        TinyAsrManager *asrManager,
                                        const QString &modelId)
{
    if (!libraryModel) {
        return 0;
    }
    const QStringList paths = libraryModel->sessionPathsForCourse(courseName);
    if (paths.isEmpty()) {
        m_errorMessage = tr("No sessions found in this course folder.");
        emit stateChanged();
        return 0;
    }
    return enqueueSessions(paths, asrManager, modelId);
}

void BatchTranscriptQueue::startNext()
{
    if (!m_running) {
        return;
    }

    int nextIdx = -1;
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        if (m_items.at(i).status != Pending) {
            continue;
        }
        // Skip sessions already transcribed for the active TinyASR model.
        if (TranscriptEngine::hasCachedTranscript(m_items.at(i).filePath, m_activeModelId, m_overrideCacheDir)) {
            m_items[i].status = Skipped;
            m_items[i].progress = 1.0;
            ++m_skippedCount;
            const QModelIndex idx = index(i);
            emit dataChanged(idx, idx, {StatusRole, ProgressRole});
            continue;
        }
        nextIdx = i;
        break;
    }

    if (nextIdx < 0) {
        m_currentIndex = -1;
        m_running = false;
        updateStatusText();
        emit stateChanged();
        emit progressChanged();
        emit queueFinished(m_completedCount, m_skippedCount, m_failedCount);
        return;
    }

    m_currentIndex = nextIdx;
    m_items[nextIdx].status = Running;
    m_items[nextIdx].progress = 0.0;
    m_items[nextIdx].error.clear();
    const quint64 gen = ++m_stepGeneration;

    const QModelIndex idx = index(nextIdx);
    emit dataChanged(idx, idx, {StatusRole, ProgressRole, ErrorRole});
    updateStatusText();
    emit stateChanged();
    emit progressChanged();

    const QString filePath = m_items.at(nextIdx).filePath;
    const QString modelId = m_activeModelId;

    if (m_testRunner) {
        QPointer<BatchTranscriptQueue> self(this);
        m_testRunner(
            filePath,
            modelId,
            [self, gen](double prog) {
                if (!self || !self->m_running || gen != self->m_stepGeneration) {
                    return;
                }
                if (self->m_currentIndex >= 0 && self->m_currentIndex < static_cast<int>(self->m_items.size())) {
                    self->m_items[self->m_currentIndex].progress = std::clamp(prog, 0.0, 1.0);
                    const QModelIndex rowIdx = self->index(self->m_currentIndex);
                    emit self->dataChanged(rowIdx, rowIdx, {ProgressRole});
                    emit self->progressChanged();
                }
            },
            [self, gen](bool ok, const QString &err) {
                if (!self) {
                    return;
                }
                self->finishActiveItem(gen, ok, err);
            });
        return;
    }

    ensureHeadlessEngines();
    m_headlessTimeline->openZip(filePath);
}

void BatchTranscriptQueue::finishActiveItem(quint64 stepGen, bool ok, const QString &error)
{
    if (!m_running || stepGen != m_stepGeneration
        || m_currentIndex < 0 || m_currentIndex >= static_cast<int>(m_items.size())) {
        return;
    }

    const int finishedIdx = m_currentIndex;
    m_currentIndex = -1;
    ++m_stepGeneration;

    QueueItem &item = m_items[finishedIdx];
    const QString finishedPath = item.filePath;
    if (ok) {
        item.status = Completed;
        item.progress = 1.0;
        item.error.clear();
        ++m_completedCount;
    } else {
        item.status = Failed;
        item.progress = 1.0;
        item.error = error;
        ++m_failedCount;
    }

    const QModelIndex rowIdx = index(finishedIdx);
    emit dataChanged(rowIdx, rowIdx, {StatusRole, ProgressRole, ErrorRole});
    if (ok) {
        emit sessionTranscribed(finishedPath, m_activeModelId);
    }

    updateStatusText();
    emit stateChanged();
    emit progressChanged();

    QMetaObject::invokeMethod(this, [this]() { startNext(); }, Qt::QueuedConnection);
}

void BatchTranscriptQueue::cancel()
{
    if (!m_running) {
        return;
    }

    ++m_stepGeneration;
    m_running = false;
    m_currentIndex = -1;

    if (m_testCancel) {
        m_testCancel();
    }
    if (m_headlessTranscript) {
        m_headlessTranscript->cancel();
    }

    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        if (m_items[i].status == Pending || m_items[i].status == Running) {
            m_items[i].status = Cancelled;
            const QModelIndex rowIdx = index(i);
            emit dataChanged(rowIdx, rowIdx, {StatusRole});
        }
    }

    m_statusText = tr("Batch transcription cancelled");
    emit stateChanged();
    emit progressChanged();
    emit queueCancelled();
}

void BatchTranscriptQueue::clearFinished()
{
    if (m_running) {
        return;
    }
    if (m_items.isEmpty() && m_statusText.isEmpty() && m_errorMessage.isEmpty()) {
        return;
    }
    beginResetModel();
    m_items.clear();
    endResetModel();
    m_currentIndex = -1;
    m_completedCount = 0;
    m_skippedCount = 0;
    m_failedCount = 0;
    m_statusText.clear();
    m_errorMessage.clear();
    emit stateChanged();
    emit progressChanged();
}

void BatchTranscriptQueue::updateStatusText()
{
    const int total = static_cast<int>(m_items.size());
    if (total == 0) {
        m_statusText.clear();
        return;
    }

    if (m_running) {
        const int done = m_completedCount + m_skippedCount + m_failedCount;
        const int currentNum = (std::min)(done + 1, total);
        if (m_currentIndex >= 0 && m_currentIndex < total) {
            m_statusText = tr("Transcribing %1/%2: %3")
                .arg(currentNum)
                .arg(total)
                .arg(m_items.at(m_currentIndex).title);
        } else {
            m_statusText = tr("Preparing batch transcription (%1/%2)...").arg(currentNum).arg(total);
        }
        return;
    }

    if (m_failedCount > 0) {
        m_statusText = tr("Done: %1 transcribed, %2 skipped, %3 failed")
            .arg(m_completedCount)
            .arg(m_skippedCount)
            .arg(m_failedCount);
    } else if (m_skippedCount > 0 && m_completedCount == 0) {
        m_statusText = tr("All %1 sessions already transcribed").arg(m_skippedCount);
    } else if (m_skippedCount > 0) {
        m_statusText = tr("Done: %1 transcribed, %2 skipped")
            .arg(m_completedCount)
            .arg(m_skippedCount);
    } else {
        m_statusText = tr("Done: %1 session(s) transcribed").arg(m_completedCount);
    }
}
