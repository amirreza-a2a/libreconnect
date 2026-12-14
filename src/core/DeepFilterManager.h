#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QUrl>
#include <QVector>
#include <QtQml/qqmlregistration.h>

class QNetworkReply;

class DeepFilterManager : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(bool supported READ supported CONSTANT)
    Q_PROPERTY(bool ladspaPlaybackSupported READ ladspaPlaybackSupported CONSTANT)
    Q_PROPERTY(bool installed READ installed NOTIFY stateChanged)
    Q_PROPERTY(bool ladspaInstalled READ ladspaInstalled NOTIFY stateChanged)
    Q_PROPERTY(bool downloading READ downloading NOTIFY stateChanged)
    Q_PROPERTY(double progress READ progress NOTIFY progressChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY progressChanged)
    Q_PROPERTY(QString errorMessage READ errorMessage NOTIFY stateChanged)
    Q_PROPERTY(QString installedSizeText READ installedSizeText NOTIFY stateChanged)
    Q_PROPERTY(QString cliExecutablePath READ cliExecutablePath NOTIFY stateChanged)
    Q_PROPERTY(QString ladspaPluginPath READ ladspaPluginPath NOTIFY stateChanged)

public:
    explicit DeepFilterManager(QObject *parent = nullptr);
    ~DeepFilterManager() override;

    bool supported() const;
    bool ladspaPlaybackSupported() const;
    bool installed() const { return m_installed; }
    bool ladspaInstalled() const { return m_ladspaInstalled; }
    bool downloading() const { return m_downloading; }
    double progress() const { return m_progress; }
    QString statusText() const { return m_statusText; }
    QString errorMessage() const { return m_errorMessage; }
    QString installedSizeText() const { return m_installedSizeText; }
    QString cliExecutablePath() const { return m_cliExecutablePath; }
    QString ladspaPluginPath() const { return m_ladspaPluginPath; }

    Q_INVOKABLE void refreshStatus();
    Q_INVOKABLE void install();
    Q_INVOKABLE void cancelInstall();
    Q_INVOKABLE void uninstall();

    static bool verifyFileSha256(const QString &filePath, const QByteArray &expectedHexLower);

    void setOverrideConfigForTest(const QString &installDir,
                                  const QString &cliUrl,
                                  const QByteArray &cliSha256Hex,
                                  const QString &ladspaUrl = QString(),
                                  const QByteArray &ladspaSha256Hex = QByteArray());

signals:
    void stateChanged();
    void progressChanged();
    void installCompleted();
    void installFailed(const QString &message);

private:
    struct ArtifactSpec {
        QString label;
        QUrl url;
        QString targetFileName;
        QByteArray expectedSha256Hex;
        bool executable = false;
    };

    QString installBaseDir() const;
    QVector<ArtifactSpec> plannedArtifacts() const;
    void startNextArtifact(int serial, int index);
    void cancelInstallInternal(bool emitSignals);

    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_activeReply;
    QVector<ArtifactSpec> m_pendingArtifacts;
    int m_installSerial = 0;

    bool m_installed = false;
    bool m_ladspaInstalled = false;
    bool m_downloading = false;
    double m_progress = 0.0;
    QString m_statusText;
    QString m_errorMessage;
    QString m_installedSizeText;
    QString m_cliExecutablePath;
    QString m_ladspaPluginPath;

    QString m_overrideInstallDir;
    QString m_overrideCliUrl;
    QByteArray m_overrideCliSha256;
    QString m_overrideLadspaUrl;
    QByteArray m_overrideLadspaSha256;
};
