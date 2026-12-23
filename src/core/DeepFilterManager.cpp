#include "DeepFilterManager.h"
#include "FormatUtils.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>
#include <memory>

namespace {

constexpr int kTransferTimeoutMs = 120000;

#if defined(Q_OS_LINUX) && defined(Q_PROCESSOR_X86_64)
constexpr char kLinuxCliUrl[] =
    "https://github.com/Rikorose/DeepFilterNet/releases/download/v0.5.6/deep-filter-0.5.6-x86_64-unknown-linux-musl";
constexpr char kLinuxCliSha256[] =
    "70775e251eee44c0f2451a1e833326cf8bcbbe304d3e7cd12851e6fce72ef7da";
constexpr char kLinuxLadspaUrl[] =
    "https://github.com/Rikorose/DeepFilterNet/releases/download/v0.5.6/libdeep_filter_ladspa-0.5.6-x86_64-unknown-linux-gnu.so";
constexpr char kLinuxLadspaSha256[] =
    "2ca3205c2911d389604a826a240e745597d50252b5cab81c8248252b335e2236";
#elif defined(Q_OS_WIN) && defined(Q_PROCESSOR_X86_64)
constexpr char kWinCliUrl[] =
    "https://github.com/Rikorose/DeepFilterNet/releases/download/v0.5.6/deep-filter-0.5.6-x86_64-pc-windows-msvc.exe";
constexpr char kWinCliSha256[] =
    "75e11fa16445f560cb6b021521ddb89e89270d13b83089705d98776f58fd7915";
#endif

QString cliBinaryFileName()
{
#ifdef Q_OS_WIN
    return QStringLiteral("deep-filter.exe");
#else
    return QStringLiteral("deep-filter");
#endif
}

} // namespace

DeepFilterManager::DeepFilterManager(QObject *parent)
    : QObject(parent)
{
    refreshStatus();
}

DeepFilterManager::~DeepFilterManager()
{
    cancelInstallInternal(false);
}

bool DeepFilterManager::supported() const
{
#if (defined(Q_OS_LINUX) || defined(Q_OS_WIN)) && defined(Q_PROCESSOR_X86_64)
    return true;
#else
    return false;
#endif
}

bool DeepFilterManager::ladspaPlaybackSupported() const
{
#if defined(Q_OS_LINUX) && defined(Q_PROCESSOR_X86_64)
    return true;
#else
    return false;
#endif
}

QString DeepFilterManager::installBaseDir() const
{
    if (!m_overrideInstallDir.isEmpty()) {
        return m_overrideInstallDir;
    }
    const QString appLocalData = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (appLocalData.isEmpty()) {
        return {};
    }
    return QDir(QDir(appLocalData).filePath(QStringLiteral("plugins"))).filePath(QStringLiteral("deep-filter"));
}

QVector<DeepFilterManager::ArtifactSpec> DeepFilterManager::plannedArtifacts() const
{
    QVector<ArtifactSpec> list;

    if (!m_overrideCliUrl.isEmpty()) {
        list.append(ArtifactSpec{
            tr("DeepFilterNet3 processing core"),
            QUrl(m_overrideCliUrl),
            cliBinaryFileName(),
            m_overrideCliSha256.toLower(),
            true
        });
        if (ladspaPlaybackSupported() && !m_overrideLadspaUrl.isEmpty()) {
            list.append(ArtifactSpec{
                tr("DeepFilterNet3 live LADSPA plugin"),
                QUrl(m_overrideLadspaUrl),
                QStringLiteral("libdeep_filter_ladspa.so"),
                m_overrideLadspaSha256.toLower(),
                false
            });
        }
        return list;
    }

#if defined(Q_OS_LINUX) && defined(Q_PROCESSOR_X86_64)
    list.append(ArtifactSpec{
        tr("DeepFilterNet3 export core (Linux x64)"),
        QUrl(QString::fromLatin1(kLinuxCliUrl)),
        cliBinaryFileName(),
        QByteArray::fromRawData(kLinuxCliSha256, sizeof(kLinuxCliSha256) - 1),
        true
    });
    list.append(ArtifactSpec{
        tr("DeepFilterNet3 live playback LADSPA plugin"),
        QUrl(QString::fromLatin1(kLinuxLadspaUrl)),
        QStringLiteral("libdeep_filter_ladspa.so"),
        QByteArray::fromRawData(kLinuxLadspaSha256, sizeof(kLinuxLadspaSha256) - 1),
        false
    });
#elif defined(Q_OS_WIN) && defined(Q_PROCESSOR_X86_64)
    list.append(ArtifactSpec{
        tr("DeepFilterNet3 export core (Windows x64)"),
        QUrl(QString::fromLatin1(kWinCliUrl)),
        cliBinaryFileName(),
        QByteArray::fromRawData(kWinCliSha256, sizeof(kWinCliSha256) - 1),
        true
    });
#endif
    return list;
}

bool DeepFilterManager::verifyFileSha256(const QString &filePath, const QByteArray &expectedHexLower)
{
    if (filePath.isEmpty() || expectedHexLower.size() != 64) {
        return false;
    }
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        return false;
    }
    QCryptographicHash hasher(QCryptographicHash::Sha256);
    if (!hasher.addData(&f)) {
        return false;
    }
    return hasher.result().toHex() == expectedHexLower.toLower();
}

void DeepFilterManager::refreshStatus()
{
    const QString baseDir = installBaseDir();
    bool newInstalled = false;
    bool newLadspaInstalled = false;
    QString newCliPath;
    QString newLadspaPath;
    qint64 totalBytes = 0;

    if (!baseDir.isEmpty()) {
        const QDir dir(baseDir);
        const QFileInfo cliFi(dir.filePath(cliBinaryFileName()));
        if (cliFi.exists() && cliFi.isFile() && cliFi.size() > 0) {
            newInstalled = true;
            newCliPath = cliFi.absoluteFilePath();
            totalBytes += cliFi.size();
        }
        if (ladspaPlaybackSupported()) {
            const QFileInfo soFi(dir.filePath(QStringLiteral("libdeep_filter_ladspa.so")));
            if (soFi.exists() && soFi.isFile() && soFi.size() > 0) {
                newLadspaInstalled = true;
                newLadspaPath = soFi.absoluteFilePath();
                totalBytes += soFi.size();
            }
        }
    }

    const QString newSizeText = (totalBytes > 0) ? LibreConnect::FormatUtils::formatBytes(totalBytes) : QString();
    if (newInstalled != m_installed
        || newLadspaInstalled != m_ladspaInstalled
        || newCliPath != m_cliExecutablePath
        || newLadspaPath != m_ladspaPluginPath
        || newSizeText != m_installedSizeText) {
        m_installed = newInstalled;
        m_ladspaInstalled = newLadspaInstalled;
        m_cliExecutablePath = newCliPath;
        m_ladspaPluginPath = newLadspaPath;
        m_installedSizeText = newSizeText;
        emit stateChanged();
    }
}

void DeepFilterManager::setOverrideConfigForTest(const QString &installDir,
                                                 const QString &cliUrl,
                                                 const QByteArray &cliSha256Hex,
                                                 const QString &ladspaUrl,
                                                 const QByteArray &ladspaSha256Hex)
{
    cancelInstallInternal(false);
    m_overrideInstallDir = installDir;
    m_overrideCliUrl = cliUrl;
    m_overrideCliSha256 = cliSha256Hex;
    m_overrideLadspaUrl = ladspaUrl;
    m_overrideLadspaSha256 = ladspaSha256Hex;
    refreshStatus();
}

void DeepFilterManager::install()
{
    if (m_downloading) {
        return;
    }

    m_pendingArtifacts = plannedArtifacts();
    if (m_pendingArtifacts.isEmpty()) {
        m_errorMessage = tr("DeepFilterNet3 is not available for your system architecture.");
        emit stateChanged();
        emit installFailed(m_errorMessage);
        return;
    }

    const QString baseDir = installBaseDir();
    if (baseDir.isEmpty() || !QDir().mkpath(baseDir)) {
        m_errorMessage = tr("Failed to create the install folder for DeepFilterNet3.");
        emit stateChanged();
        emit installFailed(m_errorMessage);
        return;
    }

    const int serial = ++m_installSerial;
    m_downloading = true;
    m_progress = 0.0;
    m_errorMessage.clear();
    m_statusText = tr("Connecting to the official DeepFilterNet3 repository...");
    emit stateChanged();
    emit progressChanged();

    startNextArtifact(serial, 0);
}

void DeepFilterManager::startNextArtifact(int serial, int index)
{
    if (serial != m_installSerial || !m_downloading) {
        return;
    }
    if (index >= m_pendingArtifacts.size()) {
        m_downloading = false;
        m_progress = 1.0;
        m_statusText = tr("DeepFilterNet3 installed successfully");
        refreshStatus();
        emit progressChanged();
        emit stateChanged();
        emit installCompleted();
        return;
    }

    const ArtifactSpec spec = m_pendingArtifacts.at(index);
    const QString destPath = QDir(installBaseDir()).filePath(spec.targetFileName);

    auto outFile = std::make_shared<QSaveFile>(destPath);
    if (!outFile->open(QIODevice::WriteOnly)) {
        outFile->cancelWriting();
        m_downloading = false;
        m_progress = 0.0;
        m_statusText.clear();
        m_errorMessage = tr("Failed to open destination path for %1.").arg(spec.targetFileName);
        emit progressChanged();
        emit stateChanged();
        emit installFailed(m_errorMessage);
        return;
    }

    auto hasher = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    auto writeFailed = std::make_shared<bool>(false);

    QNetworkRequest req(spec.url);
    req.setTransferTimeout(kTransferTimeoutMs);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
#ifdef LIBRECONNECT_VERSION
    const QString appVer = QStringLiteral(LIBRECONNECT_VERSION);
#else
    const QString appVer = QStringLiteral("0.9.1");
#endif
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LibreConnect/%1").arg(appVer));

    QNetworkReply *reply = m_nam.get(req);
    m_activeReply = reply;
    const QPointer<QNetworkReply> replyPtr(reply);
    const int totalCount = static_cast<int>(m_pendingArtifacts.size());

    m_statusText = tr("Downloading %1 (%2/%3)...")
                       .arg(spec.label)
                       .arg(index + 1)
                       .arg(totalCount);
    emit progressChanged();

    connect(reply, &QNetworkReply::readyRead, this, [this, replyPtr, outFile, hasher, writeFailed, serial]() {
        if (!replyPtr || m_activeReply != replyPtr || serial != m_installSerial || *writeFailed) {
            return;
        }
        const QByteArray chunk = replyPtr->readAll();
        if (chunk.isEmpty()) {
            return;
        }
        hasher->addData(chunk);
        if (outFile->write(chunk) != chunk.size()) {
            *writeFailed = true;
            replyPtr->abort();
        }
    });

    connect(reply, &QNetworkReply::downloadProgress, this, [this, replyPtr, spec, index, totalCount, serial](qint64 rec, qint64 tot) {
        if (!replyPtr || m_activeReply != replyPtr || serial != m_installSerial) {
            return;
        }
        if (tot > 0) {
            const double part = std::clamp(static_cast<double>(rec) / static_cast<double>(tot), 0.0, 1.0);
            m_progress = (static_cast<double>(index) + part) / static_cast<double>(totalCount);
            m_statusText = tr("Receiving %1 (%2 of %3)")
                               .arg(spec.label,
                                    LibreConnect::FormatUtils::formatBytes(rec),
                                    LibreConnect::FormatUtils::formatBytes(tot));
        } else {
            m_progress = static_cast<double>(index) / static_cast<double>(totalCount);
            m_statusText = tr("Receiving %1 (%2)")
                               .arg(spec.label, LibreConnect::FormatUtils::formatBytes(rec));
        }
        emit progressChanged();
    });

    connect(reply, &QNetworkReply::finished, this, [this, replyPtr, outFile, hasher, writeFailed, spec, destPath, serial, index]() {
        if (!replyPtr) {
            outFile->cancelWriting();
            return;
        }
        const QByteArray rem = replyPtr->readAll();
        if (!rem.isEmpty() && !*writeFailed) {
            hasher->addData(rem);
            if (outFile->write(rem) != rem.size()) {
                *writeFailed = true;
            }
        }

        const auto netErr = replyPtr->error();
        const QString errStr = replyPtr->errorString();
        const int httpStatus = replyPtr->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        replyPtr->deleteLater();

        if (serial != m_installSerial || !m_downloading) {
            outFile->cancelWriting();
            return;
        }
        if (m_activeReply == replyPtr) {
            m_activeReply = nullptr;
        }

        if (netErr == QNetworkReply::OperationCanceledError && !*writeFailed) {
            outFile->cancelWriting();
            m_downloading = false;
            m_progress = 0.0;
            m_statusText.clear();
            emit progressChanged();
            emit stateChanged();
            return;
        }

        if (*writeFailed || netErr != QNetworkReply::NoError || httpStatus >= 400) {
            outFile->cancelWriting();
            m_downloading = false;
            m_progress = 0.0;
            m_statusText.clear();
            m_errorMessage = *writeFailed
                                 ? tr("Failed to write %1 to disk.").arg(spec.targetFileName)
                                 : tr("Failed to download %1 (%2).")
                                       .arg(spec.label, httpStatus > 0 ? QString::number(httpStatus) : errStr);
            emit progressChanged();
            emit stateChanged();
            emit installFailed(m_errorMessage);
            return;
        }

        const QByteArray actualHex = hasher->result().toHex();
        if (!spec.expectedSha256Hex.isEmpty() && actualHex != spec.expectedSha256Hex) {
            outFile->cancelWriting();
            m_downloading = false;
            m_progress = 0.0;
            m_statusText.clear();
            m_errorMessage = tr("SHA-256 checksum verification failed for %1 (file is corrupted or incomplete).").arg(spec.targetFileName);
            emit progressChanged();
            emit stateChanged();
            emit installFailed(m_errorMessage);
            return;
        }

        if (!outFile->commit()) {
            outFile->cancelWriting();
            m_downloading = false;
            m_progress = 0.0;
            m_statusText.clear();
            m_errorMessage = tr("Failed to save final file %1.").arg(spec.targetFileName);
            emit progressChanged();
            emit stateChanged();
            emit installFailed(m_errorMessage);
            return;
        }

        if (spec.executable) {
            QFile f(destPath);
            f.setPermissions(f.permissions() | QFileDevice::ExeOwner | QFileDevice::ReadOwner | QFileDevice::WriteOwner);
        }

        startNextArtifact(serial, index + 1);
    });
}

void DeepFilterManager::cancelInstallInternal(bool emitSignals)
{
    ++m_installSerial;
    if (m_activeReply) {
        disconnect(m_activeReply, nullptr, this, nullptr);
        m_activeReply->abort();
        m_activeReply->deleteLater();
        m_activeReply = nullptr;
    }
    if (m_downloading) {
        m_downloading = false;
        m_progress = 0.0;
        m_statusText.clear();
        if (emitSignals) {
            emit progressChanged();
            emit stateChanged();
        }
    }
}

void DeepFilterManager::cancelInstall()
{
    cancelInstallInternal(true);
}

void DeepFilterManager::uninstall()
{
    cancelInstallInternal(false);
    const QString baseDir = installBaseDir();
    if (!baseDir.isEmpty()) {
        QDir dir(baseDir);
        dir.remove(cliBinaryFileName());
        dir.remove(QStringLiteral("libdeep_filter_ladspa.so"));
        if (dir.entryList(QDir::NoDotAndDotDot | QDir::AllEntries).isEmpty()) {
            QDir parentDir(QFileInfo(baseDir).absolutePath());
            parentDir.rmdir(QFileInfo(baseDir).fileName());
        }
    }
    m_errorMessage.clear();
    m_statusText.clear();
    m_progress = 0.0;
    refreshStatus();
}
