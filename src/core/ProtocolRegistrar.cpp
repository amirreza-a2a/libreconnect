#include "ProtocolRegistrar.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>

namespace {

#if defined(Q_OS_LINUX)
constexpr int kXdgTimeoutMs = 2000;

QString localDesktopFilePath()
{
    const QString appsDir = QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
    const QString dir = appsDir.isEmpty()
        ? (QDir::homePath() + QStringLiteral("/.local/share/applications"))
        : appsDir;
    return dir + QStringLiteral("/libreconnect.desktop");
}

QString quoteDesktopExec(const QString &execPath)
{
    QString escaped = execPath;
    escaped.replace(QLatin1Char('\\'), QStringLiteral("\\\\"));
    escaped.replace(QLatin1Char('"'), QStringLiteral("\\\""));
    return QStringLiteral("\"%1\" %u").arg(escaped);
}

bool runXdgMime(const QStringList &args, QString *stdOut = nullptr)
{
    QProcess proc;
    proc.start(QStringLiteral("xdg-mime"), args);
    if (!proc.waitForStarted(kXdgTimeoutMs)) {
        return false;
    }
    if (!proc.waitForFinished(kXdgTimeoutMs)) {
        proc.kill();
        proc.waitForFinished(500);
        return false;
    }
    if (stdOut) {
        *stdOut = QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    }
    return proc.exitStatus() == QProcess::NormalExit && proc.exitCode() == 0;
}
#endif

} // namespace

ProtocolRegistrar::ProtocolRegistrar(QObject *parent)
    : QObject(parent)
{
    refreshStatus();
}

bool ProtocolRegistrar::supported() const
{
#if defined(Q_OS_LINUX) || defined(Q_OS_WIN)
    return true;
#else
    return false;
#endif
}

void ProtocolRegistrar::refreshStatus()
{
    m_lastError.clear();
    bool isReg = false;

#if defined(Q_OS_LINUX)
    QString out;
    if (runXdgMime({QStringLiteral("query"), QStringLiteral("default"),
                    QStringLiteral("x-scheme-handler/connectpro")}, &out)) {
        isReg = out.contains(QLatin1String("libreconnect.desktop"), Qt::CaseInsensitive);
    }
#elif defined(Q_OS_WIN)
    QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes"), QSettings::NativeFormat);
    const QString cmd = reg.value(QStringLiteral("connectpro/shell/open/command/.")).toString();
    isReg = cmd.contains(QLatin1String("libreconnect.exe"), Qt::CaseInsensitive);
#endif

    m_registered = isReg;
    if (!supported()) {
        m_statusText = tr("Automatic protocol registration is not supported on this operating system.");
    } else if (m_registered) {
        m_statusText = tr("Active: clicking connectpro:// links in your browser opens LibreConnect directly.");
    } else {
        m_statusText = tr("Not registered: enable registration to open class links directly from your browser.");
    }
    emit statusChanged();
}

bool ProtocolRegistrar::registerHandler()
{
    m_lastError.clear();
    if (!supported()) {
        m_lastError = tr("This operating system is not supported.");
        emit statusChanged();
        return false;
    }

#if defined(Q_OS_LINUX)
    const QString desktopPath = localDesktopFilePath();
    const QFileInfo fi(desktopPath);
    if (!QDir().mkpath(fi.absolutePath())) {
        m_lastError = tr("Unable to create the ~/.local/share/applications directory.");
        emit statusChanged();
        return false;
    }

    const QString appPath = QCoreApplication::applicationFilePath();
    QSaveFile f(desktopPath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        m_lastError = tr("Unable to write libreconnect.desktop.");
        emit statusChanged();
        return false;
    }

    const QString content = QStringLiteral(
        "[Desktop Entry]\n"
        "Version=1.0\n"
        "Type=Application\n"
        "Name=LibreConnect\n"
        "GenericName=Adobe Connect Client & Offline Player\n"
        "Comment=Native desktop client and offline player for Adobe Connect\n"
        "Exec=%1\n"
        "Icon=libreconnect\n"
        "Terminal=false\n"
        "Categories=Education;AudioVideo;Player;Video;\n"
        "MimeType=x-scheme-handler/connectpro;x-scheme-handler/adobeconnect;\n"
        "StartupNotify=true\n"
        "StartupWMClass=libreconnect\n")
        .arg(quoteDesktopExec(appPath));

    f.write(content.toUtf8());
    if (!f.commit()) {
        m_lastError = tr("Failed to save libreconnect.desktop.");
        emit statusChanged();
        return false;
    }

    const bool ok1 = runXdgMime({QStringLiteral("default"), QStringLiteral("libreconnect.desktop"),
                                 QStringLiteral("x-scheme-handler/connectpro")});
    const bool ok2 = runXdgMime({QStringLiteral("default"), QStringLiteral("libreconnect.desktop"),
                                 QStringLiteral("x-scheme-handler/adobeconnect")});

    // Best-effort refresh of desktop MIME cache
    QProcess::startDetached(QStringLiteral("update-desktop-database"), {fi.absolutePath()});

    if (!ok1 || !ok2) {
        m_lastError = tr("Failed to run xdg-mime (check that xdg-utils is installed).");
        emit statusChanged();
        return false;
    }

    refreshStatus();
    return m_registered;

#elif defined(Q_OS_WIN)
    const QString nativeExe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
    QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes"), QSettings::NativeFormat);

    const QStringList schemes = {QStringLiteral("connectpro"), QStringLiteral("adobeconnect")};
    for (const QString &scheme : schemes) {
        reg.setValue(scheme + QStringLiteral("/."), QStringLiteral("URL:Adobe Connect Protocol"));
        reg.setValue(scheme + QStringLiteral("/URL Protocol"), QString());
        reg.setValue(scheme + QStringLiteral("/DefaultIcon/."),
                     QStringLiteral("\"%1\",0").arg(nativeExe));
        reg.setValue(scheme + QStringLiteral("/shell/open/command/."),
                     QStringLiteral("\"%1\" \"%2\"").arg(nativeExe, QStringLiteral("%1")));
    }
    reg.sync();
    if (reg.status() != QSettings::NoError) {
        m_lastError = tr("Failed to write Windows registry keys.");
        emit statusChanged();
        return false;
    }

    refreshStatus();
    return m_registered;
#else
    return false;
#endif
}

bool ProtocolRegistrar::unregisterHandler()
{
    m_lastError.clear();
    if (!supported()) {
        return false;
    }

#if defined(Q_OS_LINUX)
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const QString mimeAppsPath = (configDir.isEmpty()
        ? (QDir::homePath() + QStringLiteral("/.config"))
        : configDir) + QStringLiteral("/mimeapps.list");

    QFile in(mimeAppsPath);
    if (in.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QStringList lines = QString::fromUtf8(in.readAll()).split(QLatin1Char('\n'));
        in.close();

        QStringList kept;
        kept.reserve(lines.size());
        for (const QString &line : lines) {
            const QString trimmed = line.trimmed();
            const bool isOurScheme =
                (trimmed.startsWith(QLatin1String("x-scheme-handler/connectpro="))
                 || trimmed.startsWith(QLatin1String("x-scheme-handler/adobeconnect=")))
                && trimmed.contains(QLatin1String("libreconnect.desktop"), Qt::CaseInsensitive);
            if (!isOurScheme) {
                kept.append(line);
            }
        }

        QSaveFile out(mimeAppsPath);
        if (out.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
            out.write(kept.join(QLatin1Char('\n')).toUtf8());
            out.commit();
        }
    }

    const QString localDesktop = localDesktopFilePath();
    if (QFile::exists(localDesktop)) {
        QFile::remove(localDesktop);
        QProcess::startDetached(QStringLiteral("update-desktop-database"),
                                {QFileInfo(localDesktop).absolutePath()});
    }

    refreshStatus();
    return !m_registered;

#elif defined(Q_OS_WIN)
    QSettings reg(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes"), QSettings::NativeFormat);
    const QStringList schemes = {QStringLiteral("connectpro"), QStringLiteral("adobeconnect")};
    for (const QString &scheme : schemes) {
        const QString cmd = reg.value(scheme + QStringLiteral("/shell/open/command/.")).toString();
        if (cmd.contains(QLatin1String("libreconnect.exe"), Qt::CaseInsensitive)) {
            reg.remove(scheme);
        }
    }
    reg.sync();
    refreshStatus();
    return !m_registered;
#else
    return false;
#endif
}
