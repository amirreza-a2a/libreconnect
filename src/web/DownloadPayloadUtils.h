#pragma once

#include <QByteArray>
#include <QNetworkReply>
#include <QSaveFile>
#include <QString>
#include <QUrl>

#include <memory>

namespace LibreConnect::DownloadPayloadUtils {

inline constexpr int kMaxNonZipSnippetBytes = 65536;

struct DownloadFormSubmission
{
    bool found = false;
    bool isPost = false;
    QUrl targetUrl;
    QByteArray postBody;
};

struct FailureInfo
{
    QString message;
    bool needsLogin = false;
};

enum class ProgressVerb
{
    Download, // "در حال دانلود ..."
    Receive   // "در حال دریافت ..."
};

struct ProgressUpdate
{
    double progress = 0.0;
    QString statusText;
};

QString unescapeHtmlAttr(QString s);
DownloadFormSubmission parseDownloadFormHtml(const QString &html,
                                             const QUrl &responseUrl,
                                             const QString &host);
bool extractPdfFromZipBytes(const QByteArray &zipBytes, QByteArray &pdfBytesOut);

class ZipStreamWriter
{
public:
    enum class AppendResult
    {
        Ok,
        AbortNonZipFull,
        AbortWriteError
    };

    ZipStreamWriter() = default;
    ~ZipStreamWriter();

    ZipStreamWriter(const ZipStreamWriter &) = delete;
    ZipStreamWriter &operator=(const ZipStreamWriter &) = delete;

    bool open(const QString &finalPath);
    AppendResult appendChunk(const QByteArray &chunk);
    void finalizePendingMagic();
    bool commit();
    void cancel();

    bool isOpen() const { return m_file && m_file->isOpen(); }
    bool isMagicChecked() const { return m_magicChecked; }
    bool isValidZip() const { return m_magicChecked && m_magicValid; }
    bool hasWriteError() const { return m_writeError; }
    const QByteArray &nonZipSnippet() const { return m_nonZipSnippet; }

private:
    std::unique_ptr<QSaveFile> m_file;
    bool m_magicChecked = false;
    bool m_magicValid = false;
    bool m_writeError = false;
    QByteArray m_magicBuf;
    QByteArray m_nonZipSnippet;
};

FailureInfo classifyZipFailure(int httpStatus,
                               QNetworkReply::NetworkError netErr,
                               const QString &errStr,
                               const QString &finalUrl,
                               const QString &contentType,
                               const QByteArray &rawSnippet,
                               const QString &slug);

FailureInfo classifyPdfFailure(int httpStatus,
                               QNetworkReply::NetworkError netErr,
                               const QString &errStr,
                               const QString &finalUrl,
                               const QString &contentType,
                               const QByteArray &rawData);

QString buildSafePdfOutputPath(const QString &downloadsDir,
                               const QString &fileName,
                               QString *safeFileNameOut = nullptr);

ProgressUpdate formatDownloadProgress(qint64 receivedBytes,
                                      qint64 totalBytes,
                                      const QString &fileName,
                                      ProgressVerb verb);

} // namespace LibreConnect::DownloadPayloadUtils
