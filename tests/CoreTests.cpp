#include <QtTest/QtTest>

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QScopeGuard>
#include <QSettings>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>
#include <atomic>
#include <memory>
#include <QUrl>
#include <QUuid>
#include <QVariantList>
#include <QVariantMap>

#include "AccessibilityAnnouncer.h"
#include "AiPromptStore.h"
#include "AppSettings.h"
#include "ExportPathUtils.h"
#include "AudioFilterChain.h"
#include "DeepFilterManager.h"
#include "TinyAsrManager.h"
#ifdef LIBRECONNECT_HAS_TINYASR
#include <tinyasr.h>
#endif
#include "DeepLinkParser.h"
#include "FfmpegLocator.h"
#include "FormatUtils.h"
#include "LibraryModel.h"
#include "LiveSessionRecorder.h"
#include "SingleInstanceGuard.h"
#include "TestHelpers.h"
#include "TranslationManager.h"
#include "WebSessionManager.h"

class CoreTests : public QObject
{
    Q_OBJECT

public:
    static void initMain() { LibreConnectTest::initMainCommon(); }

private slots:
    void initTestCase();
    void cleanupTestCase();

    void testAudioFilterChainAndEscaping();
    void testBundledModelExtraction();
    void testAppSettingsVoiceEnhanceMigration();
    void testDeepFilterManagerDownloadVerifyUninstall();
    void testAppSettingsAutoRecordLiveSessions();
    void testAppSettingsSmartSilenceSkip();
    void testTranslationManagerAndLanguageSettings();
    void testLibraryCourseManagementAndRouting();
    void testDeepLinkParserEdgeCases();
    void testMultiUniversityUrlAndSlugHandling();
    void testSingleInstanceGuard();
    void testFfmpegLocator();
    void testTinyAsrManagerAndCAbi();
    void testAccessibilityAnnouncer();
    void testExportPathUtilsDirectories();
    void testAiPromptStoreCrudOverridesAndJson();

private:
    LibreConnectTest::IsolatedTestEnv m_env;
};

void CoreTests::initTestCase()
{
    m_env.init(QStringLiteral("LibreConnectCoreTests"));
}

void CoreTests::cleanupTestCase()
{
    m_env.cleanup();
}

void CoreTests::testAudioFilterChainAndEscaping()
{
    using namespace LibreConnect;

    QCOMPARE(clampVoiceEnhanceMode(-5), VoiceEnhanceMode::Off);
    QCOMPARE(clampVoiceEnhanceMode(1), VoiceEnhanceMode::Clear);
    QCOMPARE(clampVoiceEnhanceMode(99), VoiceEnhanceMode::Studio);

    // Cross-platform 2-level avfilter path escaping (Windows drive colon, space, apostrophe, brackets)
    const QString winPath = QStringLiteral(R"(C:\Users\Ali's [Lab]\AppData\Local\LibreConnect\bd.rnnn)");
    const QString escaped = escapeAvFilterPath(winPath);
    QVERIFY(!escaped.contains(QStringLiteral(R"(\Users)")));
    QVERIFY(escaped.contains(QStringLiteral(R"(C\\\:/Users/)")));
    QVERIFY(escaped.contains(QStringLiteral(R"(Ali\\\'s\ \\\[Lab\\\])")));

    // Off -> empty chain
    AudioFilterOptions offOpts;
    offOpts.mode = VoiceEnhanceMode::Off;
    const AudioFilterResult offRes = buildVoiceFilterChain(offOpts);
    QVERIFY(offRes.filterExpression.isEmpty());
    QCOMPARE(offRes.activeBackend, StudioBackend::None);

    // Clear -> highpass=100, lowpass=7500, clarity EQ, acompressor, capped dynaudnorm (m=4:r=0.5), alimiter
    AudioFilterOptions clearOpts;
    clearOpts.mode = VoiceEnhanceMode::Clear;
    const AudioFilterResult clearPlay = buildVoiceFilterChain(clearOpts);
    QVERIFY(clearPlay.filterExpression.startsWith(QStringLiteral("highpass=f=100,lowpass=f=7500,")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("equalizer=f=300:t=q:w=1.2:g=-3")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("equalizer=f=3000:t=q:w=1.2:g=3.5")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("acompressor=threshold=-20dB:ratio=3:attack=15:release=150")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("dynaudnorm=f=150:g=13:m=4:r=0.5:p=0.92")));
    QVERIFY(clearPlay.filterExpression.contains(QStringLiteral("alimiter=limit=0.95")));
    QVERIFY(!clearPlay.filterExpression.contains(QStringLiteral("loudnorm")));

    clearOpts.forExport = true;
    const AudioFilterResult clearExport = buildVoiceFilterChain(clearOpts);
    QVERIFY(clearExport.filterExpression.endsWith(QStringLiteral(",loudnorm=I=-16:TP=-1.5:LRA=11")));

    // Studio with missing model -> automatic afftdn fallback, highpass=100 before, lowpass=10000 after
    AudioFilterOptions studioMissing;
    studioMissing.mode = VoiceEnhanceMode::Studio;
    studioMissing.rnnModelPath = QStringLiteral("/nonexistent/bd.rnnn");
    const AudioFilterResult fb1 = buildVoiceFilterChain(studioMissing);
    QCOMPARE(fb1.activeBackend, StudioBackend::SpectralAfftdn);
    QVERIFY(fb1.filterExpression.startsWith(QStringLiteral("highpass=f=100,afftdn=nr=12:nf=-35:tn=1,lowpass=f=10000,")));
    QVERIFY(fb1.filterExpression.contains(QStringLiteral("dynaudnorm=f=150:g=13:m=4:r=0.5:p=0.92")));
    QVERIFY(!fb1.filterExpression.contains(QStringLiteral("lowpass=f=7500")));

    // Studio with real extracted bd.rnnn -> no lowpass=7500 before arnndn; gentle lowpass=10000 after arnndn
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString extracted = ensureBundledRnnoiseModel(tmpDir.path());
    QVERIFY(isValidRnnoiseModelFile(extracted));

    AudioFilterOptions studioOk;
    studioOk.mode = VoiceEnhanceMode::Studio;
    studioOk.rnnModelPath = extracted;
    const AudioFilterResult stOk = buildVoiceFilterChain(studioOk);
    QCOMPARE(stOk.activeBackend, StudioBackend::NeuralArnndn);
    QVERIFY(stOk.filterExpression.startsWith(QStringLiteral("highpass=f=100,aresample=48000,arnndn=m=")));
    QVERIFY(stOk.filterExpression.contains(QStringLiteral(":mix=0.82,lowpass=f=10000,")));
    QVERIFY(stOk.filterExpression.contains(QStringLiteral("dynaudnorm=f=150:g=13:m=4:r=0.5:p=0.92")));
    QVERIFY(!stOk.filterExpression.contains(QStringLiteral("lowpass=f=7500")));

    // allowArnndn=false forces fallback to afftdn
    studioOk.allowArnndn = false;
    QCOMPARE(buildVoiceFilterChain(studioOk).activeBackend, StudioBackend::SpectralAfftdn);

    // Linux LADSPA path forces mono (aresample=48000,aformat=channel_layouts=mono) before ladspa
    const QString fakeSo = tmpDir.filePath(QStringLiteral("libdeep_filter_ladspa.so"));
    QFile soFile(fakeSo);
    QVERIFY(soFile.open(QIODevice::WriteOnly));
    soFile.write("ELF");
    soFile.close();

    AudioFilterOptions ladspaOpts;
    ladspaOpts.mode = VoiceEnhanceMode::Studio;
    ladspaOpts.rnnModelPath = extracted;
    ladspaOpts.deepFilterLadspaPath = fakeSo;
    ladspaOpts.allowLadspa = true;
    const AudioFilterResult ladRes = buildVoiceFilterChain(ladspaOpts);
    QCOMPARE(ladRes.activeBackend, StudioBackend::DeepFilterLadspa);
    QVERIFY(ladRes.filterExpression.startsWith(
        QStringLiteral("highpass=f=100,aresample=48000,aformat=channel_layouts=mono,ladspa=f=")));
    QVERIFY(ladRes.filterExpression.contains(QStringLiteral(":p=deep_filter_mono:c=c0=100,lowpass=f=10000,")));
    QVERIFY(ladRes.filterExpression.contains(QStringLiteral("dynaudnorm=f=100:g=5:m=2.5:r=0.5:p=0.92")));
}

void CoreTests::testBundledModelExtraction()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QString modelPath = LibreConnect::ensureBundledRnnoiseModel(tmpDir.path());
    QVERIFY(!modelPath.isEmpty());
    QVERIFY(LibreConnect::isValidRnnoiseModelFile(modelPath));

    // Corrupt model on disk -> ensureBundledRnnoiseModel must re-extract clean copy automatically
    {
        QFile f(modelPath);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write("corrupted");
    }
    QVERIFY(!LibreConnect::isValidRnnoiseModelFile(modelPath));

    const QString repairedPath = LibreConnect::ensureBundledRnnoiseModel(tmpDir.path());
    QCOMPARE(repairedPath, modelPath);
    QVERIFY(LibreConnect::isValidRnnoiseModelFile(repairedPath));

    // Verify default extraction targets test-isolated AppLocalDataLocation/models/bd.rnnn cleanly
    QVERIFY(QStandardPaths::isTestModeEnabled());
    const QString expectedLocalBase = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const QString defaultExtracted = LibreConnect::ensureBundledRnnoiseModel();
    auto removeDefaultExtracted = qScopeGuard([&defaultExtracted]() {
        if (!defaultExtracted.isEmpty()) {
            const QFileInfo fi(defaultExtracted);
            QDir(fi.absolutePath()).remove(fi.fileName());
        }
    });
    QVERIFY(!defaultExtracted.isEmpty());
    QCOMPARE(QFileInfo(defaultExtracted).absolutePath(), QDir(expectedLocalBase).filePath(QStringLiteral("models")));
    QVERIFY(LibreConnect::isValidRnnoiseModelFile(defaultExtracted));
}

void CoreTests::testAppSettingsVoiceEnhanceMigration()
{
    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QString prevOrg = QCoreApplication::organizationName();
    const QString prevApp = QCoreApplication::applicationName();
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, cfgDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, cfgDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("LibreConnectTest"));
    QCoreApplication::setApplicationName(QStringLiteral("SettingsMigrationTest"));
    auto restore = qScopeGuard([this, prevOrg, prevApp]() {
        {
            QSettings cleanup;
            cleanup.clear();
            cleanup.sync();
        }
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_env.configDirPath());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_env.configDirPath());
        QCoreApplication::setOrganizationName(prevOrg);
        QCoreApplication::setApplicationName(prevApp);
    });

    {
        QSettings seed;
        seed.clear();
        seed.setValue(QStringLiteral("player/defaultVoiceBoost"), true);
        seed.sync();
    }

    // Legacy boolean defaultVoiceBoost=true must migrate cleanly to VoiceClear (1) and bump app/settingsVersion to 1
    AppSettings migrated;
    QCOMPARE(migrated.settingsVersion(), 1);
    QCOMPARE(migrated.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceClear));
    QCOMPARE(migrated.deepFilterEnabled(), false);
    QCOMPARE(QSettings().value(QStringLiteral("app/settingsVersion")).toInt(), 1);

    // Once at settingsVersion >= 1, deleting defaultVoiceEnhanceMode does not re-trigger legacy migration
    {
        QSettings s;
        s.remove(QStringLiteral("player/defaultVoiceEnhanceMode"));
        s.setValue(QStringLiteral("player/defaultVoiceBoost"), true);
        s.sync();
    }
    AppSettings alreadyMigrated;
    QCOMPARE(alreadyMigrated.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceOff));

    // Clamping & persistence check
    migrated.setDefaultVoiceEnhanceMode(99);
    QCOMPARE(migrated.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceStudio));
    migrated.setDeepFilterEnabled(true);
    QCOMPARE(migrated.deepFilterEnabled(), true);

    AppSettings reloaded;
    QCOMPARE(reloaded.settingsVersion(), 1);
    QCOMPARE(reloaded.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceStudio));
    QCOMPARE(reloaded.deepFilterEnabled(), true);

    // resetToDefaults resets values and preserves app/settingsVersion == 1
    reloaded.resetToDefaults();
    QCOMPARE(reloaded.defaultVoiceEnhanceMode(), static_cast<int>(AppSettings::VoiceOff));
    QCOMPARE(reloaded.deepFilterEnabled(), false);
    QCOMPARE(QSettings().value(QStringLiteral("app/settingsVersion")).toInt(), 1);
}

void CoreTests::testDeepFilterManagerDownloadVerifyUninstall()
{
    const QByteArray mockCliPayload = QByteArrayLiteral("#!/bin/sh\necho mock-deep-filter\n") + QByteArray(1024, 'A');
    const QByteArray mockCliSha = QCryptographicHash::hash(mockCliPayload, QCryptographicHash::Sha256).toHex();
    const QByteArray mockSoPayload = QByteArrayLiteral("ELF-MOCK-LADSPA") + QByteArray(1024, 'B');
    const QByteArray mockSoSha = QCryptographicHash::hash(mockSoPayload, QCryptographicHash::Sha256).toHex();

    QTcpServer srv;
    QVERIFY(srv.listen(QHostAddress::LocalHost, 0));
    QObject::connect(&srv, &QTcpServer::newConnection, &srv, [&srv, mockCliPayload, mockSoPayload]() {
        while (srv.hasPendingConnections()) {
            QTcpSocket *sock = srv.nextPendingConnection();
            QObject::connect(sock, &QTcpSocket::readyRead, sock, [sock, mockCliPayload, mockSoPayload]() {
                const QByteArray req = sock->readAll();
                const QByteArray body = req.contains("/ladspa.so") ? mockSoPayload : mockCliPayload;
                const QByteArray resp =
                    "HTTP/1.1 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: "
                    + QByteArray::number(body.size())
                    + "\r\nConnection: close\r\n\r\n" + body;
                sock->write(resp);
                sock->flush();
                sock->disconnectFromHost();
            });
        }
    });

    QTemporaryDir pluginDir;
    QVERIFY(pluginDir.isValid());
    const QString baseUrl = QStringLiteral("http://127.0.0.1:%1").arg(srv.serverPort());

    // 1) Mismatched SHA-256 must fail cleanly and leave installed=false
    DeepFilterManager badMgr;
    badMgr.setOverrideConfigForTest(
        pluginDir.path(),
        baseUrl + QStringLiteral("/deep-filter"),
        QByteArray(64, '0'),
        baseUrl + QStringLiteral("/ladspa.so"),
        mockSoSha);
    QSignalSpy failSpy(&badMgr, &DeepFilterManager::installFailed);
    badMgr.install();
    QVERIFY(failSpy.wait(4000));
    QVERIFY(!badMgr.installed());
    QVERIFY(!badMgr.errorMessage().isEmpty());

    // 2) Valid SHA-256 installs CLI (+ LADSPA on Linux), sets executable permission on Unix, then uninstalls cleanly
    DeepFilterManager okMgr;
    okMgr.setOverrideConfigForTest(
        pluginDir.path(),
        baseUrl + QStringLiteral("/deep-filter"),
        mockCliSha,
        baseUrl + QStringLiteral("/ladspa.so"),
        mockSoSha);
    QSignalSpy doneSpy(&okMgr, &DeepFilterManager::installCompleted);
    okMgr.install();
    QVERIFY(doneSpy.wait(4000));
    QVERIFY(okMgr.installed());
    QVERIFY(!okMgr.cliExecutablePath().isEmpty());
    QVERIFY(DeepFilterManager::verifyFileSha256(okMgr.cliExecutablePath(), mockCliSha));
#ifndef Q_OS_WIN
    QVERIFY(QFileInfo(okMgr.cliExecutablePath()).isExecutable());
    if (okMgr.ladspaPlaybackSupported()) {
        QVERIFY(okMgr.ladspaInstalled());
        QVERIFY(DeepFilterManager::verifyFileSha256(okMgr.ladspaPluginPath(), mockSoSha));
    }
#endif

    const QString installedCli = okMgr.cliExecutablePath();
    okMgr.uninstall();
    QVERIFY(!okMgr.installed());
    QVERIFY(okMgr.cliExecutablePath().isEmpty());
    QVERIFY(!QFileInfo::exists(installedCli));
}

void CoreTests::testAppSettingsAutoRecordLiveSessions()
{
    QVERIFY(QStandardPaths::isTestModeEnabled());

    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QString prevOrg = QCoreApplication::organizationName();
    const QString prevApp = QCoreApplication::applicationName();
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, cfgDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, cfgDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("LibreConnectTest"));
    QCoreApplication::setApplicationName(QStringLiteral("AutoRecordSettingsTest"));
    auto restore = qScopeGuard([this, prevOrg, prevApp]() {
        {
            QSettings cleanup;
            cleanup.clear();
            cleanup.sync();
        }
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_env.configDirPath());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_env.configDirPath());
        QCoreApplication::setOrganizationName(prevOrg);
        QCoreApplication::setApplicationName(prevApp);
    });

    {
        QSettings s;
        s.clear();
        s.sync();
    }

    AppSettings settings;
    QCOMPARE(settings.autoRecordLiveSessions(), false);

    QSignalSpy spy(&settings, &AppSettings::autoRecordLiveSessionsChanged);
    settings.setAutoRecordLiveSessions(true);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(settings.autoRecordLiveSessions(), true);
    QCOMPARE(QSettings().value(QStringLiteral("live/autoRecordSessions")).toBool(), true);

    AppSettings reloaded;
    QCOMPARE(reloaded.autoRecordLiveSessions(), true);

    reloaded.resetToDefaults();
    QCOMPARE(reloaded.autoRecordLiveSessions(), false);
    QCOMPARE(QSettings().value(QStringLiteral("live/autoRecordSessions")).toBool(), false);
}

void CoreTests::testTranslationManagerAndLanguageSettings()
{
    QVERIFY(QStandardPaths::isTestModeEnabled());

    QTemporaryDir cfgDir;
    QVERIFY(cfgDir.isValid());
    const QString prevOrg = QCoreApplication::organizationName();
    const QString prevApp = QCoreApplication::applicationName();
    const Qt::LayoutDirection prevDir = QGuiApplication::layoutDirection();
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, cfgDir.path());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, cfgDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("LibreConnectTest"));
    QCoreApplication::setApplicationName(QStringLiteral("LanguageSettingsTest"));
    auto restore = qScopeGuard([this, prevOrg, prevApp, prevDir]() {
        QGuiApplication::setLayoutDirection(prevDir);
        {
            QSettings cleanup;
            cleanup.clear();
            cleanup.sync();
        }
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_env.configDirPath());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_env.configDirPath());
        QCoreApplication::setOrganizationName(prevOrg);
        QCoreApplication::setApplicationName(prevApp);
    });

    {
        QSettings s;
        s.clear();
        s.sync();
    }

    // 1) Normalization edge cases
    QCOMPARE(AppSettings::normalizeLanguage(QStringLiteral("en")), QStringLiteral("en"));
    QCOMPARE(AppSettings::normalizeLanguage(QStringLiteral(" EN_US ")), QStringLiteral("en"));
    QCOMPARE(AppSettings::normalizeLanguage(QStringLiteral("en-GB")), QStringLiteral("en"));
    QCOMPARE(AppSettings::normalizeLanguage(QStringLiteral("fa")), QStringLiteral("fa"));
    QCOMPARE(AppSettings::normalizeLanguage(QStringLiteral("FA_IR.UTF-8")), QStringLiteral("fa"));
    QCOMPARE(AppSettings::normalizeLanguage(QStringLiteral("fa-IR")), QStringLiteral("fa"));
    QCOMPARE(AppSettings::normalizeLanguage(QString()), QString());
    QCOMPARE(AppSettings::normalizeLanguage(QStringLiteral("fr")), QString());
    QCOMPARE(AppSettings::normalizeLanguage(QStringLiteral("english")), QString());

    // 2) Unset ui/language -> defaults to "fa" with languagePromptNeeded == true, without writing to QSettings
    {
        AppSettings fresh;
        QCOMPARE(fresh.uiLanguage(), QStringLiteral("fa"));
        QCOMPARE(fresh.languagePromptNeeded(), true);
        QVERIFY(!QSettings().contains(QStringLiteral("ui/language")));

        // Selecting "fa" explicitly while prompt is needed must still persist, clear prompt, and emit signal
        QSignalSpy spy(&fresh, &AppSettings::uiLanguageChanged);
        fresh.selectInitialLanguage(QStringLiteral("fa"));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(fresh.uiLanguage(), QStringLiteral("fa"));
        QCOMPARE(fresh.languagePromptNeeded(), false);
        QCOMPARE(QSettings().value(QStringLiteral("ui/language")).toString(), QStringLiteral("fa"));

        // Redundant set to same language with prompt already cleared must not emit
        fresh.setUiLanguage(QStringLiteral("fa-IR"));
        QCOMPARE(spy.count(), 1);

        // Invalid setUiLanguage is ignored
        fresh.setUiLanguage(QStringLiteral("de"));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(fresh.uiLanguage(), QStringLiteral("fa"));

        // Switching to en-US normalizes, persists, and emits
        fresh.setUiLanguage(QStringLiteral("en-US"));
        QCOMPARE(spy.count(), 2);
        QCOMPARE(fresh.uiLanguage(), QStringLiteral("en"));
        QCOMPARE(fresh.languagePromptNeeded(), false);
        QCOMPARE(QSettings().value(QStringLiteral("ui/language")).toString(), QStringLiteral("en"));

        // resetToDefaults must not erase chosen language or re-open prompt
        fresh.resetToDefaults();
        QCOMPARE(fresh.uiLanguage(), QStringLiteral("en"));
        QCOMPARE(fresh.languagePromptNeeded(), false);
        QCOMPARE(QSettings().value(QStringLiteral("ui/language")).toString(), QStringLiteral("en"));
    }

    // 3) Reloaded AppSettings remembers "en"
    {
        AppSettings reloaded;
        QCOMPARE(reloaded.uiLanguage(), QStringLiteral("en"));
        QCOMPARE(reloaded.languagePromptNeeded(), false);
    }

    // 4) Invalid stored value re-triggers prompt; selectInitialLanguage("fr") falls back to "fa"
    {
        QSettings s;
        s.setValue(QStringLiteral("ui/language"), QStringLiteral("invalid_locale"));
        s.sync();

        AppSettings badStored;
        QCOMPARE(badStored.uiLanguage(), QStringLiteral("fa"));
        QCOMPARE(badStored.languagePromptNeeded(), true);

        badStored.selectInitialLanguage(QStringLiteral("fr"));
        QCOMPARE(badStored.uiLanguage(), QStringLiteral("fa"));
        QCOMPARE(badStored.languagePromptNeeded(), false);
        QCOMPARE(QSettings().value(QStringLiteral("ui/language")).toString(), QStringLiteral("fa"));
    }

    // 5) TranslationManager loads embedded :/i18n/libreconnect_fa.qm, switches fa <-> en, updates layoutDirection
    {
        TranslationManager tm;
        QSignalSpy spy(&tm, &TranslationManager::languageChanged);

        QVERIFY(!tm.applyLanguage(QStringLiteral("fr")));
        QCOMPARE(spy.count(), 0);

        QVERIFY(tm.applyLanguage(QStringLiteral("fa")));
        QCOMPARE(spy.count(), 1);
        QCOMPARE(tm.currentLanguage(), QStringLiteral("fa"));
        QCOMPARE(tm.isRtl(), true);
        QCOMPARE(QGuiApplication::layoutDirection(), Qt::RightToLeft);
        QCOMPARE(QCoreApplication::translate("LanguagePickerDialog", "You can change this later in Settings."),
                 QStringLiteral("می‌توانید این گزینه را هر زمان در تنظیمات تغییر دهید."));
        QCOMPARE(QCoreApplication::translate("SettingsDialog", "Language"),
                 QStringLiteral("زبان برنامه"));
        QCOMPARE(QCoreApplication::translate("SettingsDialog", "Change the interface language and layout direction immediately."),
                 QStringLiteral("زبان رابط کاربری و جهت چیدمان را بی‌درنگ تغییر می‌دهد."));
        QCOMPARE(QCoreApplication::translate("SettingsDialog", "Failed to switch language."),
                 QStringLiteral("تغییر زبان برنامه انجام نشد."));
        QCOMPARE(QCoreApplication::translate("SettingsDialog", "Language changed to %1.").arg(QStringLiteral("English")),
                 QStringLiteral("زبان برنامه به English تغییر کرد."));

        // Re-applying active language is a no-op
        QVERIFY(tm.applyLanguage(QStringLiteral("fa_IR")));
        QCOMPARE(spy.count(), 1);

        // Invalid input while active preserves current language and translator
        QVERIFY(!tm.applyLanguage(QStringLiteral("xx")));
        QCOMPARE(tm.currentLanguage(), QStringLiteral("fa"));
        QCOMPARE(tm.isRtl(), true);
        QCOMPARE(QCoreApplication::translate("SettingsDialog", "Language"),
                 QStringLiteral("زبان برنامه"));

        // Switch to English -> translator removed, LTR restored
        QVERIFY(tm.applyLanguage(QStringLiteral("en")));
        QCOMPARE(spy.count(), 2);
        QCOMPARE(tm.currentLanguage(), QStringLiteral("en"));
        QCOMPARE(tm.isRtl(), false);
        QCOMPARE(QGuiApplication::layoutDirection(), Qt::LeftToRight);
        QCOMPARE(QCoreApplication::translate("SettingsDialog", "Language"),
                 QStringLiteral("Language"));

        // Re-apply Persian before leaving scope to verify destructor cleans up QTranslator
        QVERIFY(tm.applyLanguage(QStringLiteral("fa")));
        QCOMPARE(spy.count(), 3);
        QCOMPARE(QCoreApplication::translate("SettingsDialog", "Language"),
                 QStringLiteral("زبان برنامه"));
    }

    QCOMPARE(QCoreApplication::translate("SettingsDialog", "Language"),
             QStringLiteral("Language"));
}

void CoreTests::testLibraryCourseManagementAndRouting()
{
    QTemporaryDir dlDir;
    QVERIFY(dlDir.isValid());

    auto createDummyZip = [](const QString &path, const QDateTime &mtime = QDateTime()) {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile f(path);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            return false;
        }
        const QByteArray payload = QByteArrayLiteral("PK\x03\x04") + QByteArray(2048, 'A');
        const bool ok = (f.write(payload) == payload.size());
        f.flush();
        if (ok && mtime.isValid()) {
            f.setFileTime(mtime, QFileDevice::FileModificationTime);
        }
        f.close();
        return ok;
    };

    // Create a hidden dot-directory like LiveSessionRecorder staging dir (must be ignored)
    QVERIFY(QDir(dlDir.path()).mkdir(QStringLiteral(".lc_rec_hidden")));

    AppSettings settings;
    LibraryModel library;
    library.setDownloadsDir(dlDir.path());

    // 1) Folder name validation & empty folder visibility in courseChips
    QVERIFY(!library.createCourseFolder(QStringLiteral("")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("../escape")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("a/b")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("a\\b")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("bad:name")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("bad*name")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("عمومی")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.createCourseFolder(QStringLiteral("همه")).value(QStringLiteral("ok")).toBool());

    const QVariantMap createRes = library.createCourseFolder(QStringLiteral("میدانها و امواج"));
    QVERIFY2(createRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(createRes.value(QStringLiteral("error")).toString()));
    QVERIFY(!library.createCourseFolder(QStringLiteral("میدانها و امواج")).value(QStringLiteral("ok")).toBool());

    QCOMPARE(library.totalCount(), 0);
    const QVariantList emptyChips = library.courseChips();
    QCOMPARE(emptyChips.size(), 2);
    QCOMPARE(emptyChips.at(0).toMap().value(QStringLiteral("isAll")).toBool(), true);
    QCOMPARE(emptyChips.at(0).toMap().value(QStringLiteral("count")).toInt(), 0);
    QCOMPARE(emptyChips.at(1).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("میدانها و امواج"));
    QCOMPARE(emptyChips.at(1).toMap().value(QStringLiteral("count")).toInt(), 0);

    // 2) Populate sessions with distinct modification times & resume progress
    const QDateTime now = QDateTime::currentDateTime();
    const QString rootPath = QDir(dlDir.path()).filePath(QStringLiteral("BetaRoot.zip"));
    const QString s1Path = QDir(dlDir.path()).filePath(QStringLiteral("میدانها و امواج/AlphaSession.zip"));
    const QString s2Path = QDir(dlDir.path()).filePath(QStringLiteral("میدانها و امواج/GammaSession.zip"));
    QVERIFY(createDummyZip(rootPath, now.addSecs(-3600)));
    QVERIFY(createDummyZip(s1Path, now.addSecs(-120)));
    QVERIFY(createDummyZip(s2Path, now));

    settings.saveResumePosition(s1Path, 95.0, 100.0); // >= 0.90 -> watched
    settings.saveResumePosition(s2Path, 35.0, 100.0); // < 0.90 -> unwatched
    settings.addBookmark(s1Path, 42.0, QStringLiteral("نکته مهم"));

    {
        QSettings rawSettings;
        rawSettings.setValue(QStringLiteral("pdfMappings/slides.pdf"),
                             QDir(dlDir.path()).filePath(QStringLiteral("میدانها و امواج/slides.pdf")));
        rawSettings.sync();
    }

    library.refresh();
    QCOMPARE(library.totalCount(), 3);
    QCOMPARE(library.courseChips().size(), 3); // همه, عمومی, میدانها و امواج
    QCOMPARE(library.courseChips().at(0).toMap().value(QStringLiteral("count")).toInt(), 3);
    QCOMPARE(library.courseChips().at(1).toMap().value(QStringLiteral("isGeneral")).toBool(), true);
    QCOMPARE(library.courseChips().at(1).toMap().value(QStringLiteral("count")).toInt(), 1);
    QCOMPARE(library.courseChips().at(2).toMap().value(QStringLiteral("count")).toInt(), 2);

    // 3) Sort modes & new metadata roles
    library.setSortMode(LibraryModel::SortNewest);
    QCOMPARE(library.data(library.index(0), LibraryModel::TitleRole).toString(), QStringLiteral("GammaSession"));
    QVERIFY(!library.data(library.index(0), LibraryModel::ModifiedDateTextRole).toString().isEmpty());
    QCOMPARE(library.data(library.index(0), LibraryModel::IsWatchedRole).toBool(), false);
    QCOMPARE(library.data(library.index(1), LibraryModel::IsWatchedRole).toBool(), true);

    library.setSortMode(LibraryModel::SortName);
    QCOMPARE(library.data(library.index(0), LibraryModel::TitleRole).toString(), QStringLiteral("AlphaSession"));
    QCOMPARE(library.data(library.index(1), LibraryModel::TitleRole).toString(), QStringLiteral("BetaRoot"));
    QCOMPARE(library.data(library.index(2), LibraryModel::TitleRole).toString(), QStringLiteral("GammaSession"));
    {
        QSettings rawSettings;
        QCOMPARE(rawSettings.value(QStringLiteral("library/sortMode")).toInt(),
                 static_cast<int>(LibraryModel::SortName));
    }

    library.setSortMode(LibraryModel::SortUnwatchedFirst);
    // AlphaSession (watched 95%) must be placed last after unwatched GammaSession & BetaRoot
    QCOMPARE(library.data(library.index(2), LibraryModel::TitleRole).toString(), QStringLiteral("AlphaSession"));

    // 4) Rename session (refuses invalid/duplicate, migrates resumeProgress & bookmarks, updates currentFilePath)
    library.setCurrentFilePath(s1Path);
    QVERIFY(!library.renameSession(s1Path, QStringLiteral("../evil")).value(QStringLiteral("ok")).toBool());
    QVERIFY(!library.renameSession(s1Path, QStringLiteral("GammaSession")).value(QStringLiteral("ok")).toBool());

    QSignalSpy migratedSpy(&library, &LibraryModel::sessionPathMigrated);
    const QVariantMap renameRes = library.renameSession(s1Path, QStringLiteral("جلسه اول"));
    QVERIFY2(renameRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(renameRes.value(QStringLiteral("error")).toString()));
    const QString renamedS1Path = renameRes.value(QStringLiteral("filePath")).toString();
    QVERIFY(renamedS1Path.endsWith(QStringLiteral("/جلسه اول.zip")));
    QVERIFY(!QFileInfo::exists(s1Path));
    QVERIFY(QFileInfo::exists(renamedS1Path));
    QCOMPARE(QDir::cleanPath(library.currentFilePath()), renamedS1Path);
    QCOMPARE(migratedSpy.count(), 1);
    QVERIFY(settings.loadResumeProgress(renamedS1Path) >= 0.94);
    QCOMPARE(settings.loadBookmarks(renamedS1Path).size(), 1);

    // 5) Move session to new course folder and back to عمومی
    const QVariantMap moveNewRes = library.moveSessionToCourse(renamedS1Path, QStringLiteral("فیزیک جدید"));
    QVERIFY2(moveNewRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(moveNewRes.value(QStringLiteral("error")).toString()));
    const QString movedCoursePath = moveNewRes.value(QStringLiteral("filePath")).toString();
    QVERIFY(movedCoursePath.endsWith(QStringLiteral("/فیزیک جدید/جلسه اول.zip")));
    QVERIFY(QFileInfo::exists(movedCoursePath));
    QVERIFY(settings.loadResumeProgress(movedCoursePath) >= 0.94);

    const QVariantMap moveRootRes = library.moveSessionToCourse(movedCoursePath, QStringLiteral("عمومی"));
    QVERIFY(moveRootRes.value(QStringLiteral("ok")).toBool());
    const QString movedRootPath = moveRootRes.value(QStringLiteral("filePath")).toString();
    QCOMPARE(QDir::cleanPath(QFileInfo(movedRootPath).absolutePath()), QDir::cleanPath(dlDir.path()));
    QVERIFY(settings.loadResumeProgress(movedRootPath) >= 0.94);

    // 6) Rename & delete course folders (non-empty refused, empty succeeds, selectedCourse + metadata migrated)
    const QVariantMap nonEmptyDel = library.deleteCourseFolder(QStringLiteral("میدانها و امواج"));
    QVERIFY(!nonEmptyDel.value(QStringLiteral("ok")).toBool());
    QVERIFY(!nonEmptyDel.value(QStringLiteral("error")).toString().isEmpty());

    library.setSelectedCourse(QStringLiteral("میدانها و امواج"));
    const QVariantMap renameDirRes =
        library.renameCourseFolder(QStringLiteral("میدانها و امواج"), QStringLiteral("الکترومغناطیس"));
    QVERIFY2(renameDirRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(renameDirRes.value(QStringLiteral("error")).toString()));
    QCOMPARE(library.selectedCourse(), QStringLiteral("الکترومغناطیس"));
    const QString migratedS2Path = QDir(dlDir.path()).filePath(QStringLiteral("الکترومغناطیس/GammaSession.zip"));
    QVERIFY(QFileInfo::exists(migratedS2Path));
    QVERIFY(qAbs(settings.loadResumeProgress(migratedS2Path) - 0.35) < 0.02);
    {
        QSettings rawSettings;
        QCOMPARE(rawSettings.value(QStringLiteral("pdfMappings/slides.pdf")).toString(),
                 QDir::cleanPath(QDir(dlDir.path()).filePath(QStringLiteral("الکترومغناطیس/slides.pdf"))));
    }

    // Empty folder deletion
    QVERIFY(library.createCourseFolder(QStringLiteral("پوشه خالی")).value(QStringLiteral("ok")).toBool());
    const QVariantMap emptyDelRes = library.deleteCourseFolder(QStringLiteral("پوشه خالی"));
    QVERIFY2(emptyDelRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(emptyDelRes.value(QStringLiteral("error")).toString()));
    QVERIFY(!QFileInfo::exists(QDir(dlDir.path()).filePath(QStringLiteral("پوشه خالی"))));

    // 7) Trash session (non-destructive)
    const QVariantMap trashRes = library.trashSession(movedRootPath);
    QVERIFY2(trashRes.value(QStringLiteral("ok")).toBool(),
             qPrintable(trashRes.value(QStringLiteral("error")).toString()));
    QVERIFY(!QFileInfo::exists(movedRootPath));

    // 8) LiveSessionRecorder course auto-routing
    QVERIFY(library.createCourseFolder(QStringLiteral("میدانها")).value(QStringLiteral("ok")).toBool());
    QVERIFY(library.createCourseFolder(QStringLiteral("میدانها و امواج")).value(QStringLiteral("ok")).toBool());
    QVERIFY(library.createCourseFolder(QStringLiteral("فیزیک")).value(QStringLiteral("ok")).toBool());
    QVERIFY(library.createCourseFolder(QStringLiteral("فیزیک\u200Cکوانتوم")).value(QStringLiteral("ok")).toBool());

    const QDateTime recDt = QDateTime::currentDateTime();
    // Longest matching prefix wins ("میدانها و امواج" over "میدانها")
    const QString routed1 = LibreConnect::LiveSessionRecorder::buildUniqueZipPath(
        dlDir.path(), QStringLiteral("میدانها و امواج-s14051-290232031-1"), recDt);
    QCOMPARE(QFileInfo(routed1).dir().dirName(), QStringLiteral("میدانها و امواج"));

    // ZWNJ + Arabic yeh/kaf normalization
    const QString routed2 = LibreConnect::LiveSessionRecorder::buildUniqueZipPath(
        dlDir.path(), QStringLiteral("فيزيك كوانتوم-s1405"), recDt);
    QCOMPARE(QFileInfo(routed2).dir().dirName(), QStringLiteral("فیزیک\u200Cکوانتوم"));

    // Word boundary prevents partial-word match ("فیزیک" must not match "فیزیکال")
    const QString unrouted = LibreConnect::LiveSessionRecorder::buildUniqueZipPath(
        dlDir.path(), QStringLiteral("فیزیکال-s999"), recDt);
    QCOMPARE(QDir::cleanPath(QFileInfo(unrouted).absolutePath()), QDir::cleanPath(dlDir.path()));

    // Full recorder round-trip routes finalized ZIP into matching course folder
    {
        LibreConnect::LiveSessionRecorder recorder;
        QString startErr;
        QVERIFY2(recorder.start(dlDir.path(), QStringLiteral("میدانها و امواج-s14051-290232031-1"), &startErr),
                 qPrintable(startErr));
        recorder.pushAudioTag(QStringLiteral("ns1"), 1000, QByteArrayLiteral("\x62\xAA\xBB\xCC"));
        QSignalSpy savedSpy(&recorder, &LibreConnect::LiveSessionRecorder::finishedSaved);
        recorder.stopAsync();
        QTRY_COMPARE_WITH_TIMEOUT(savedSpy.count(), 1, 5000);
        const QString savedPath = savedSpy.at(0).at(0).toString();
        QCOMPARE(QFileInfo(savedPath).dir().dirName(), QStringLiteral("میدانها و امواج"));
        QVERIFY(QFileInfo::exists(savedPath));
    }
}

void CoreTests::testDeepLinkParserEdgeCases()
{
    // 1) connectpro:// deep link with proto=false, launcher/html-view stripping, guestName, and session token
    const QString deepRaw = QStringLiteral(
        "  connectpro://VC2.Shirazu.AC.IR/r123?session=breez123456&proto=false&launcher=false&html-view=false&guestName=Ali  ");
    QVERIFY(DeepLinkParser::isConnectDeepLink(deepRaw));
    QVERIFY(DeepLinkParser::isSupportedUrlInput(deepRaw));

    const ParsedDeepLink deep = DeepLinkParser::parse(deepRaw);
    QVERIFY2(deep.valid, qPrintable(deep.errorMessage));
    QVERIFY(deep.isDeepLinkScheme);
    QVERIFY(!deep.useHttps);
    QCOMPARE(deep.scheme, QStringLiteral("connectpro"));
    QCOMPARE(deep.host, QStringLiteral("vc2.shirazu.ac.ir"));
    QCOMPARE(deep.originUrl, QStringLiteral("http://vc2.shirazu.ac.ir"));
    QCOMPARE(deep.sessionToken, QStringLiteral("breez123456"));
    QCOMPARE(deep.guestName, QStringLiteral("Ali"));
    QVERIFY(!deep.roomUrl.contains(QStringLiteral("session="), Qt::CaseInsensitive));
    QVERIFY(!deep.roomUrl.contains(QStringLiteral("launcher="), Qt::CaseInsensitive));
    QVERIFY(deep.roomUrl.contains(QStringLiteral("html-view=true")));

    // 2) adobeconnect:// deep link with explicit port and HTTPS default
    const ParsedDeepLink adobeDeep = DeepLinkParser::parse(
        QStringLiteral("adobeconnect://connect.example.edu:8443/room1?session=tok_abcd_1234"));
    QVERIFY2(adobeDeep.valid, qPrintable(adobeDeep.errorMessage));
    QVERIFY(adobeDeep.isDeepLinkScheme);
    QVERIFY(adobeDeep.useHttps);
    QCOMPARE(adobeDeep.port, 8443);
    QCOMPARE(adobeDeep.originUrl, QStringLiteral("https://connect.example.edu:8443"));
    QCOMPARE(adobeDeep.sessionToken, QStringLiteral("tok_abcd_1234"));
    QVERIFY(adobeDeep.roomUrl.contains(QStringLiteral("html-view=true")));
    QVERIFY(!adobeDeep.roomUrl.contains(QStringLiteral("session=")));

    // 3) Standard https://vc2.shirazu.ac.ir/... URL with html-view=true & session=
    const ParsedDeepLink httpsRes = DeepLinkParser::parse(
        QStringLiteral("https://vc2.shirazu.ac.ir/math101?html-view=true&session=sess998877"));
    QVERIFY2(httpsRes.valid, qPrintable(httpsRes.errorMessage));
    QVERIFY(!httpsRes.isDeepLinkScheme);
    QVERIFY(httpsRes.useHttps);
    QCOMPARE(httpsRes.host, QStringLiteral("vc2.shirazu.ac.ir"));
    QCOMPARE(httpsRes.originUrl, QStringLiteral("https://vc2.shirazu.ac.ir"));
    QCOMPARE(httpsRes.sessionToken, QStringLiteral("sess998877"));
    QCOMPARE(httpsRes.roomUrl, QStringLiteral("https://vc2.shirazu.ac.ir/math101?html-view=true"));

    // 4) Bare host/path input defaults to https://
    QVERIFY(DeepLinkParser::isSupportedUrlInput(QStringLiteral("vc2.shirazu.ac.ir/myroom")));
    const ParsedDeepLink bare = DeepLinkParser::parse(QStringLiteral("vc2.shirazu.ac.ir/myroom"));
    QVERIFY2(bare.valid, qPrintable(bare.errorMessage));
    QVERIFY(bare.useHttps);
    QCOMPARE(bare.roomUrl, QStringLiteral("https://vc2.shirazu.ac.ir/myroom"));

    QVERIFY(DeepLinkParser::isSupportedUrlInput(QStringLiteral("vc2.shirazu.ac.ir:8443/room")));
    const ParsedDeepLink barePort = DeepLinkParser::parse(QStringLiteral("vc2.shirazu.ac.ir:8443/room"));
    QVERIFY2(barePort.valid, qPrintable(barePort.errorMessage));
    QCOMPARE(barePort.port, 8443);
    QCOMPARE(barePort.originUrl, QStringLiteral("https://vc2.shirazu.ac.ir:8443"));

    const ParsedDeepLink rootPathDeep = DeepLinkParser::parse(QStringLiteral("connectpro://vc2.shirazu.ac.ir"));
    QVERIFY2(rootPathDeep.valid, qPrintable(rootPathDeep.errorMessage));
    QCOMPARE(rootPathDeep.roomUrl, QStringLiteral("https://vc2.shirazu.ac.ir/?html-view=true"));

    // 5) Invalid session tokens are rejected from sessionToken and still stripped from roomUrl
    QVERIFY(!DeepLinkParser::isValidSessionToken(QStringLiteral("abc")));
    QVERIFY(!DeepLinkParser::isValidSessionToken(QStringLiteral("bad;token")));
    QVERIFY(!DeepLinkParser::isValidSessionToken(QStringLiteral("has space")));
    const ParsedDeepLink badSess = DeepLinkParser::parse(
        QStringLiteral("https://vc2.shirazu.ac.ir/r5?session=abc&html-view=true"));
    QVERIFY(badSess.valid);
    QVERIFY(badSess.sessionToken.isEmpty());
    QVERIFY(!badSess.roomUrl.contains(QStringLiteral("session=")));
    QVERIFY(badSess.roomUrl.contains(QStringLiteral("html-view=true")));

    // 6) Persian room slugs (both https:// and connectpro://)
    const ParsedDeepLink persianHttps = DeepLinkParser::parse(
        QStringLiteral("https://vc2.shirazu.ac.ir/کلاس-فیزیک?html-view=true"));
    QVERIFY2(persianHttps.valid, qPrintable(persianHttps.errorMessage));
    QCOMPARE(QUrl(persianHttps.roomUrl).path(), QStringLiteral("/کلاس-فیزیک"));
    QVERIFY(persianHttps.roomUrl.contains(QStringLiteral("html-view=true")));

    const ParsedDeepLink persianDeep = DeepLinkParser::parse(
        QStringLiteral("connectpro://vc2.shirazu.ac.ir/جلسه-اول"));
    QVERIFY2(persianDeep.valid, qPrintable(persianDeep.errorMessage));
    QCOMPARE(QUrl(persianDeep.roomUrl).path(), QStringLiteral("/جلسه-اول"));
    QVERIFY(persianDeep.roomUrl.contains(QStringLiteral("html-view=true")));

    // 7) Invalid, empty, and dangerous inputs
    const QStringList invalidInputs = {
        QString(),
        QStringLiteral("   "),
        QStringLiteral("javascript:alert(1)"),
        QStringLiteral("file:///etc/passwd"),
        QStringLiteral("data:text/html,hello"),
        QStringLiteral("ftp://vc2.shirazu.ac.ir/room"),
        QStringLiteral("connectpro://trusted.edu@evil.com/room"),
        QStringLiteral("https://vc2.shirazu.ac.ir/room\nsecond"),
        QStringLiteral("https://vc2.shirazu.ac.ir/ro\x01om"),
        QStringLiteral("https://-bad.com/room"),
        QStringLiteral("https://bad..com/room"),
        QStringLiteral("https://bad_host.com/room"),
        QStringLiteral("mailto:user@vc2.shirazu.ac.ir"),
        QStringLiteral("https://vc2.shirazu.ac.ir/") + QString(4100, QLatin1Char('a')),
    };
    for (const QString &bad : invalidInputs) {
        const ParsedDeepLink res = DeepLinkParser::parse(bad);
        QVERIFY2(!res.valid, qPrintable(QStringLiteral("Expected invalid for: %1").arg(bad)));
        QVERIFY(!res.errorMessage.isEmpty());
    }
    QVERIFY(!DeepLinkParser::isSupportedUrlInput(QString()));
    QVERIFY(!DeepLinkParser::isSupportedUrlInput(QStringLiteral("javascript:alert(1)")));
    QVERIFY(!DeepLinkParser::isSupportedUrlInput(QStringLiteral("file:///etc/passwd")));
    QVERIFY(!DeepLinkParser::isSupportedUrlInput(QStringLiteral("mailto:user@vc2.shirazu.ac.ir")));
    QVERIFY(!DeepLinkParser::isValidHost(QStringLiteral("bad_host.com")));
}

void CoreTests::testMultiUniversityUrlAndSlugHandling()
{
    using namespace LibreConnect::FormatUtils;

    // 1) Shiraz-style root URLs
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc2.shirazu.ac.ir/p6h4d0r5t9z/")),
             QStringLiteral("p6h4d0r5t9z"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc2.shirazu.ac.ir/p6h4d0r5t9z/"),
                                 QStringLiteral("p6h4d0r5t9z")).toString(),
             QStringLiteral("https://vc2.shirazu.ac.ir/p6h4d0r5t9z/output/p6h4d0r5t9z.zip?download=zip"));

    // 2) Non-Shiraz university hosts (Shahid Beheshti University)
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/p1234567/")),
             QStringLiteral("p1234567"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/p1234567/"),
                                 QStringLiteral("p1234567")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/p1234567/output/p1234567.zip?download=zip"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://azadac.sbu.ac.ir/pabcdef12/?proto=true")),
             QStringLiteral("pabcdef12"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://azadac.sbu.ac.ir/pabcdef12/?proto=true"),
                                 QStringLiteral("pabcdef12")).toString(),
             QStringLiteral("https://azadac.sbu.ac.ir/pabcdef12/output/pabcdef12.zip?download=zip"));

    // 3) Subpath deployments preserve path prefix before <slug> and offer fallback candidates
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/")),
             QStringLiteral("p123456"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/"),
                                 QStringLiteral("p123456")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/output/p123456.zip?download=zip"));
    const QList<QUrl> subpathCandidates = buildZipDownloadCandidates(
        QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/"), QStringLiteral("p123456"));
    QCOMPARE(subpathCandidates.size(), 4);
    QCOMPARE(subpathCandidates.at(0).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/output/p123456.zip?download=zip"));
    QCOMPARE(subpathCandidates.at(1).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/adobeconnect/p123456/output/p123456.zip"));
    QCOMPARE(subpathCandidates.at(2).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/p123456/output/p123456.zip?download=zip"));
    QCOMPARE(subpathCandidates.at(3).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/p123456/output/p123456.zip"));

    // 4) Non-p slugs preceded by known recording/meeting markers
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/recording/math-101/")),
             QStringLiteral("math-101"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/recording/math-101/"),
                                 QStringLiteral("math-101")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/recording/math-101/output/math-101.zip?download=zip"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/ac/meetings/algo_s1/")),
             QStringLiteral("algo_s1"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/ac/meetings/algo_s1/"),
                                 QStringLiteral("algo_s1")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/ac/meetings/algo_s1/output/algo_s1.zip?download=zip"));

    // 5) Direct /output/*.zip URLs preserve path and ensure ?download=zip
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/p123456/output/custom_rec.zip")),
             QStringLiteral("p123456"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/p123456/output/custom_rec.zip"),
                                 QStringLiteral("p123456")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/p123456/output/custom_rec.zip?download=zip"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip")),
             QStringLiteral("lecture01"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip"),
                                 QStringLiteral("lecture01")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip?download=zip"));
    QCOMPARE(buildZipDownloadUrl(QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip?download=zip"),
                                 QStringLiteral("lecture01")).toString(),
             QStringLiteral("https://vc.sbu.ac.ir/output/lecture01.zip?download=zip"));

    // 6) LMS wrapper URLs & Adobe internal PDF URLs must not be treated as recording slugs
    const QString moodleUrl = QStringLiteral("https://lms.sbu.ac.ir/mod/adobeconnect/view.php?id=456");
    QVERIFY(isLikelyLmsWrapperUrl(moodleUrl));
    QVERIFY(!isLikelyAdobeConnectUrl(moodleUrl));
    QVERIFY(extractRecordingSlug(moodleUrl).isEmpty());
    QVERIFY(!buildZipDownloadUrl(moodleUrl, QStringLiteral("p123456")).isValid());

    const QString courseUrl = QStringLiteral("https://elearn.sbu.ac.ir/course/view.php?id=12");
    QVERIFY(isLikelyLmsWrapperUrl(courseUrl));
    QVERIFY(!isLikelyAdobeConnectUrl(courseUrl));
    QVERIFY(extractRecordingSlug(courseUrl).isEmpty());

    const QString pdfAssetUrl = QStringLiteral("https://vc.sbu.ac.ir/_a7/p1234567/source/slides.pdf");
    QVERIFY(!isLikelyLmsWrapperUrl(pdfAssetUrl));
    QVERIFY(isLikelyAdobeConnectUrl(pdfAssetUrl));
    QVERIFY(extractRecordingSlug(pdfAssetUrl).isEmpty());

    // 6b) Ordinary LMS/portal path words and PATH_INFO PHP scripts must NOT false-positive as recording slugs
    QVERIFY(extractRecordingSlug(QStringLiteral("https://lms.sbu.ac.ir/user/profile.php?id=5")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://lms.sbu.ac.ir/programs/")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/playback/")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://elearn.sbu.ac.ir/course/class/123")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/class/10/students")).isEmpty());
    QVERIFY(isLikelyLmsWrapperUrl(QStringLiteral("https://lms.sbu.ac.ir/pluginfile.php/1234/mod_resource/content/1/slides.pdf")));
    QVERIFY(!isLikelyAdobeConnectUrl(QStringLiteral("https://elearn.sbu.ac.ir/course/class/123")));
    QVERIFY(WebSessionManager::isGenericPortalHost(QStringLiteral("https://elearn.sbu.ac.ir/course/view.php")));
    QVERIFY(WebSessionManager::isGenericPortalHost(QStringLiteral("https://sso.sbu.ac.ir/login")));

    // 6c) Direct /<prefix>/output/<name>.zip URLs yield distinct file stems instead of colliding on <prefix>
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/ac/output/lec1.zip")),
             QStringLiteral("lec1"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc.sbu.ac.ir/ac/output/lec2.zip")),
             QStringLiteral("lec2"));

    // 7) Redacted diagnostics helper strips userinfo and sensitive tokens (including percent-encoded inside swfUrl)
    const QString sensitive = QStringLiteral(
        "https://alice:hunter2@vc.sbu.ac.ir/p1234567/?ticket=sec_tkt&session=breez123&BREEZESESSION=bs456&token=abc"
        "&swfUrl=https%3A%2F%2Fvc.sbu.ac.ir%2Fcommon%2Fshell.swf%3Fticket%3Denc_secret_99%26appInstance%3D7%2F1");
    const QString redacted = redactUrlForDebug(sensitive);
    QVERIFY(!redacted.contains(QStringLiteral("hunter2")));
    QVERIFY(!redacted.contains(QStringLiteral("sec_tkt")));
    QVERIFY(!redacted.contains(QStringLiteral("breez123")));
    QVERIFY(!redacted.contains(QStringLiteral("bs456")));
    QVERIFY(!redacted.contains(QStringLiteral("=abc")));
    QVERIFY(!redacted.contains(QStringLiteral("enc_secret_99")));
    QVERIFY(redacted.contains(QStringLiteral("<REDACTED>")));
    QVERIFY(redacted.contains(QStringLiteral("vc.sbu.ac.ir/p1234567/")));

    // 8) Shahid Beheshti University (SBU, Issue #1) Moodle mod/onlineclass & single-segment ?session= URLs
    const QString sbuMoodleList = QStringLiteral(
        "https://lms2.sbu.ac.ir/mod/onlineclass/view.php?id=789&action=recording.list");
    QVERIFY(isLikelyLmsWrapperUrl(sbuMoodleList));
    QVERIFY(!isLikelyAdobeConnectUrl(sbuMoodleList));
    QVERIFY(extractRecordingSlug(sbuMoodleList).isEmpty());
    QVERIFY(!buildZipDownloadUrl(sbuMoodleList, QStringLiteral("rec99")).isValid());

    const QString sbuLiveClass = QStringLiteral("https://vc1.sbu.ac.ir/class-12345/?html-view=true");
    QVERIFY(!isLikelyLmsWrapperUrl(sbuLiveClass));
    QVERIFY(isLikelyAdobeConnectUrl(sbuLiveClass));
    QVERIFY(extractRecordingSlug(sbuLiveClass).isEmpty());

    // Combined ?html-view=true&session=... suppressed for single-segment non-p live rooms (Decision #1)
    const QString sbuLiveWithSession = QStringLiteral(
        "https://vc1.sbu.ac.ir/class-12345/?html-view=true&session=breezlive99");
    QVERIFY(isLikelyAdobeConnectUrl(sbuLiveWithSession));
    QVERIFY(extractRecordingSlug(sbuLiveWithSession).isEmpty());

    // Combined ?html-view=true&pbmode=...&session=... IS treated as a recording
    const QString sbuPbWithHtmlView = QStringLiteral(
        "https://vc1.sbu.ac.ir/12345rec/?html-view=true&pbmode=offline&session=breezpb99");
    QVERIFY(isLikelyAdobeConnectUrl(sbuPbWithHtmlView));
    QCOMPARE(extractRecordingSlug(sbuPbWithHtmlView), QStringLiteral("12345rec"));

    // Single-segment recording slugs with ?session= / ?BREEZESESSION= / ?pbmode=
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc1.sbu.ac.ir/p9876543/?session=breez12345")),
             QStringLiteral("p9876543"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc1.sbu.ac.ir/r9876543/?session=sbu_tok_1234")),
             QStringLiteral("r9876543"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc1.sbu.ac.ir/class-12345/?session=sbu_tok_1234")),
             QStringLiteral("class-12345"));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://vc1.sbu.ac.ir/ab12cd34/?BREEZESESSION=bs_tok_5678")),
             QStringLiteral("ab12cd34"));
    QVERIFY(isLikelyAdobeConnectUrl(QStringLiteral("https://custom.uni.edu/?BREEZESESSION=bs_tok_5678")));
    QCOMPARE(extractRecordingSlug(QStringLiteral("https://custom.uni.edu/rec-42/?pbmode=offline")),
             QStringLiteral("rec-42"));
    QCOMPARE(extractSessionTokenFromUrl(QUrl(QStringLiteral("https://vc1.sbu.ac.ir/ab12cd34/?session=tok%5F1234"))),
             QStringLiteral("tok_1234"));
    QCOMPARE(extractSessionTokenFromUrl(QUrl(QStringLiteral("https://vc1.sbu.ac.ir/ab12cd34/?BREEZESESSION=bs_9988"))),
             QStringLiteral("bs_9988"));
    QVERIFY(extractSessionTokenFromUrl(QUrl(QStringLiteral("https://vc1.sbu.ac.ir/ab12cd34/?session=bad;tok"))).isEmpty());
    QVERIFY(extractSessionTokenFromUrl(QUrl(QStringLiteral("https://vc1.sbu.ac.ir/ab12cd34/?session=ab"))).isEmpty());

    // ZIP candidates propagate session= only and drop proto=true; redaction masks session tokens
    const QList<QUrl> sbuCandidates = buildZipDownloadCandidates(
        QStringLiteral("https://vc1.sbu.ac.ir/rec98765/?proto=true&session=breezsecret99"));
    QCOMPARE(sbuCandidates.size(), 2);
    QCOMPARE(sbuCandidates.at(0).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec98765/output/rec98765.zip?download=zip&session=breezsecret99"));
    QCOMPARE(sbuCandidates.at(1).toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec98765/output/rec98765.zip?session=breezsecret99"));
    for (const QUrl &cand : sbuCandidates) {
        QVERIFY(!cand.toString().contains(QStringLiteral("proto=")));
        const QString red = redactUrlForDebug(cand.toString());
        QVERIFY(!red.contains(QStringLiteral("breezsecret99")));
        QVERIFY(red.contains(QStringLiteral("<REDACTED>")));
    }

    // Direct /output/*.zip strips proto=true while keeping session= and adding download=zip
    const QUrl directSbu = buildZipDownloadUrl(
        QStringLiteral("https://vc1.sbu.ac.ir/rec98765/output/rec98765.zip?proto=true&session=breezsecret99"),
        QStringLiteral("rec98765"));
    QCOMPARE(directSbu.toString(),
             QStringLiteral("https://vc1.sbu.ac.ir/rec98765/output/rec98765.zip?session=breezsecret99&download=zip"));
    QVERIFY(!directSbu.toString().contains(QStringLiteral("proto=")));

    // False-positive guards for single-segment session URLs (including generic portal host prefixes)
    QVERIFY(extractRecordingSlug(QStringLiteral("https://example.com/item123/?session=plain_tok_1234")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://vc1.sbu.ac.ir/playback/?session=breezsecret99")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://vc1.sbu.ac.ir/ac/?session=breezsecret99")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://vc1.sbu.ac.ir/system/?session=breezsecret99")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://lms.sbu.ac.ir/mod/onlineclass/view.php?session=breezsecret99")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://lms2.sbu.ac.ir/myroom/?session=breezsecret99")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://sso.sbu.ac.ir/samlsso/?session=breezsecret99")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://moodle.sbu.ac.ir/room1/?BREEZESESSION=bs_9999")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://golestan.sbu.ac.ir/portal/?pbmode=offline")).isEmpty());
    QVERIFY(extractRecordingSlug(QStringLiteral("https://vc1.sbu.ac.ir/class-12345/?html-view=true")).isEmpty());

    // DeepLinkParser strips BREEZESESSION= from roomUrl while extracting sessionToken and prefers BREEZESESSION=
    const ParsedDeepLink bsParsed = DeepLinkParser::parse(
        QStringLiteral("https://vc1.sbu.ac.ir/class-12345/?BREEZESESSION=bs_sbu_7788&pbmode=offline"));
    QVERIFY2(bsParsed.valid, qPrintable(bsParsed.errorMessage));
    QCOMPARE(bsParsed.sessionToken, QStringLiteral("bs_sbu_7788"));
    QVERIFY(!bsParsed.roomUrl.contains(QStringLiteral("BREEZESESSION="), Qt::CaseInsensitive));
    QVERIFY(bsParsed.roomUrl.contains(QStringLiteral("pbmode=offline")));

    const ParsedDeepLink bsPreferred = DeepLinkParser::parse(
        QStringLiteral("https://vc1.sbu.ac.ir/class-12345/?BREEZESESSION=bs_pref_11&session=sess_other_22"));
    QVERIFY2(bsPreferred.valid, qPrintable(bsPreferred.errorMessage));
    QCOMPARE(bsPreferred.sessionToken, QStringLiteral("bs_pref_11"));
    QVERIFY(!bsPreferred.roomUrl.contains(QStringLiteral("BREEZESESSION="), Qt::CaseInsensitive));
    QVERIFY(!bsPreferred.roomUrl.contains(QStringLiteral("session="), Qt::CaseInsensitive));
}

void CoreTests::testSingleInstanceGuard()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QString uniqueSuffix = QUuid::createUuid().toString(QUuid::Id128).left(12);
    const QString serverName = QStringLiteral("lc-test-ipc-") + uniqueSuffix;

    // 1) Primary instance acquisition
    SingleInstanceGuard primary(nullptr, serverName);
    QCOMPARE(primary.serverName(), serverName);
    QVERIFY(!primary.tryActivateExisting(QString()));

    QSignalSpy urlSpy(&primary, &SingleInstanceGuard::externalUrlReceived);
    QSignalSpy zipSpy(&primary, &SingleInstanceGuard::externalZipReceived);
    QSignalSpy raiseSpy(&primary, &SingleInstanceGuard::raiseWindowRequested);

    auto forwardFromWorker = [&](const QString &payloadArg, QSignalSpy &spy) {
        std::atomic<bool> activated{false};
        std::unique_ptr<QThread> worker(QThread::create([&serverName, payloadArg, &activated]() {
            SingleInstanceGuard secondary(nullptr, serverName);
            activated.store(secondary.tryActivateExisting(payloadArg));
        }));
        auto joinGuard = qScopeGuard([&worker]() {
            if (worker && worker->isRunning()) {
                worker->wait(3000);
            }
        });
        worker->start();
        QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);
        QVERIFY(worker->wait(3000));
        QVERIFY(activated.load());
    };

    // 2) Secondary forwarding: connectpro:// deep link -> externalUrlReceived
    {
        const QString deepUrl = QStringLiteral("connectpro://vc2.shirazu.ac.ir/r123?session=tok123456");
        forwardFromWorker(deepUrl, urlSpy);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(urlSpy.at(0).at(0).toString(), deepUrl);
    }

    // 3) Secondary forwarding: local .zip path -> externalZipReceived with absolute path
    const QString zipPath = QDir(tmpDir.path()).filePath(QStringLiteral("recording.zip"));
    {
        QFile f(zipPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("PK\x03\x04");
    }
    {
        forwardFromWorker(zipPath, zipSpy);
        QVERIFY(!QTest::currentTestFailed());
        QCOMPARE(zipSpy.at(0).at(0).toString(), QFileInfo(zipPath).absoluteFilePath());
    }

    // 4) Secondary forwarding: empty argument -> raiseWindowRequested
    {
        forwardFromWorker(QStringLiteral("   "), raiseSpy);
        QVERIFY(!QTest::currentTestFailed());
    }

#ifndef Q_OS_WIN
    // 5) Stale Unix socket file recovery
    const QString staleSocketPath = QDir(tmpDir.path()).filePath(QStringLiteral("stale_ipc.sock"));
    {
        QFile stale(staleSocketPath);
        QVERIFY(stale.open(QIODevice::WriteOnly));
        stale.write("stale");
    }
    QVERIFY(QFileInfo::exists(staleSocketPath));

    SingleInstanceGuard recovered(nullptr, staleSocketPath);
    QSignalSpy recoveredRaiseSpy(&recovered, &SingleInstanceGuard::raiseWindowRequested);
    QVERIFY(!recovered.tryActivateExisting(QString()));

    std::atomic<bool> recoveredActivated{false};
    std::unique_ptr<QThread> recoveryWorker(QThread::create([&staleSocketPath, &recoveredActivated]() {
        SingleInstanceGuard clientAfterRecovery(nullptr, staleSocketPath);
        recoveredActivated.store(clientAfterRecovery.tryActivateExisting(QString()));
    }));
    auto recoveryJoin = qScopeGuard([&recoveryWorker]() {
        if (recoveryWorker && recoveryWorker->isRunning()) {
            recoveryWorker->wait(3000);
        }
    });
    recoveryWorker->start();
    QTRY_COMPARE_WITH_TIMEOUT(recoveredRaiseSpy.count(), 1, 3000);
    QVERIFY(recoveryWorker->wait(3000));
    QVERIFY(recoveredActivated.load());
#endif
}

void CoreTests::testFfmpegLocator()
{
    using namespace LibreConnect;

    // 1) hasInputDeviceInOutput
    const QString devicesOut = QStringLiteral(
        "Devices:\n"
        " D. = Demuxing supported\n"
        " .E = Muxing supported\n"
        " --\n"
        " D  alsa            ALSA audio output\n"
        " D  pulse           PulseAudio input\n"
        " DE video4linux2,v4l2 Video4Linux2 output device\n"
        " D  dshow           DirectShow capture\n");
    QVERIFY(FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("pulse")));
    QVERIFY(FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("v4l2")));
    QVERIFY(FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("VIDEO4LINUX2")));
    QVERIFY(FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("dshow")));
    QVERIFY(!FfmpegLocator::hasInputDeviceInOutput(devicesOut, QStringLiteral("jack")));
    QVERIFY(!FfmpegLocator::hasInputDeviceInOutput(QString(), QStringLiteral("pulse")));
    QVERIFY(!FfmpegLocator::hasInputDeviceInOutput(devicesOut, QString()));

    // 2) hasEncoderInOutput
    const QString encodersOut = QStringLiteral(
        "Encoders:\n"
        " ------\n"
        " V....D libx264              libx264 H.264 / AVC / MPEG-4 AVC\n"
        " A....D aac                  AAC (Advanced Audio Coding)\n"
        " A....D nellymoser           Nellymoser Asao\n");
    QVERIFY(FfmpegLocator::hasEncoderInOutput(encodersOut, QStringLiteral("libx264")));
    QVERIFY(FfmpegLocator::hasEncoderInOutput(encodersOut, QStringLiteral("LIBX264")));
    QVERIFY(FfmpegLocator::hasEncoderInOutput(encodersOut, QStringLiteral("nellymoser")));
    QVERIFY(!FfmpegLocator::hasEncoderInOutput(encodersOut, QStringLiteral("libopus")));
    QVERIFY(!FfmpegLocator::hasEncoderInOutput(QString(), QStringLiteral("libx264")));

    // 3) parseSourcesOutput (Pulse ordering: defaults -> regular -> .monitor; ALSA virtual filtering)
    const QString pulseSources = QStringLiteral(
        "Auto-detected sources for pulse:\n"
        "Cannot list something\n"
        "  alsa_output.pci.analog-stereo.monitor [Monitor of Built-in Audio]\n"
        "  alsa_input.usb-Blue_Mic [Blue Yeti]\n"
        "* alsa_input.pci.analog-stereo [Built-in Mic]\n"
        "  bare_source_id\n");
    const QList<MediaDeviceInfo> pulseParsed = FfmpegLocator::parseSourcesOutput(pulseSources, QStringLiteral("pulse"));
    QCOMPARE(pulseParsed.size(), 4);
    QCOMPARE(pulseParsed.at(0).id, QStringLiteral("alsa_input.pci.analog-stereo"));
    QCOMPARE(pulseParsed.at(0).label, QStringLiteral("Built-in Mic"));
    QCOMPARE(pulseParsed.at(0).isDefault, true);
    QCOMPARE(pulseParsed.at(1).id, QStringLiteral("alsa_input.usb-Blue_Mic"));
    QCOMPARE(pulseParsed.at(2).id, QStringLiteral("bare_source_id"));
    QCOMPARE(pulseParsed.at(2).label, QStringLiteral("bare_source_id"));
    QCOMPARE(pulseParsed.at(3).id, QStringLiteral("alsa_output.pci.analog-stereo.monitor"));

    const QString alsaSources = QStringLiteral(
        "  null [Discard all samples]\n"
        "  lavrate [Rate Converter]\n"
        "  samplerate [Rate Converter]\n"
        "  speexrate [Rate Converter]\n"
        "  upmix [Upmix]\n"
        "  vdownmix [Downmix]\n"
        "  usbstream:CARD=PCH [USB Stream]\n"
        "* default [Default ALSA Device]\n"
        "  hw:CARD=PCH,DEV=0 [HDA Intel PCH]\n");
    const QList<MediaDeviceInfo> alsaParsed = FfmpegLocator::parseSourcesOutput(alsaSources, QStringLiteral("alsa"));
    QCOMPARE(alsaParsed.size(), 2);
    QCOMPARE(alsaParsed.at(0).id, QStringLiteral("default"));
    QCOMPARE(alsaParsed.at(1).id, QStringLiteral("hw:CARD=PCH,DEV=0"));

    // 4) parseDshowDevicesOutput
    const QString dshowOut = QStringLiteral(
        "[dshow @ 000001] DirectShow video devices (some may be both video and audio devices)\n"
        "[dshow @ 000001]  \"Integrated Webcam\" (video)\n"
        "[dshow @ 000001]     Alternative name \"@device_pnp_\\\\?\\usb#vid_01\"\n"
        "[dshow @ 000001]  \"Broken Device\" (none)\n"
        "[dshow @ 000001] DirectShow audio devices\n"
        "[dshow @ 000001]  \"Microphone Array\" (audio)\n"
        "[dshow @ 000001]     Alternative name \"@device_cm_{33D9A762}\"\n");
    const QList<MediaDeviceInfo> dshowVideo = FfmpegLocator::parseDshowDevicesOutput(dshowOut, true);
    QCOMPARE(dshowVideo.size(), 1);
    QCOMPARE(dshowVideo.at(0).label, QStringLiteral("Integrated Webcam"));
    QCOMPARE(dshowVideo.at(0).id, QStringLiteral("@device_pnp_\\\\?\\usb#vid_01"));
    QCOMPARE(dshowVideo.at(0).format, QStringLiteral("dshow"));
    QCOMPARE(dshowVideo.at(0).isDefault, true);

    const QList<MediaDeviceInfo> dshowAudio = FfmpegLocator::parseDshowDevicesOutput(dshowOut, false);
    QCOMPARE(dshowAudio.size(), 1);
    QCOMPARE(dshowAudio.at(0).label, QStringLiteral("Microphone Array"));
    QCOMPARE(dshowAudio.at(0).id, QStringLiteral("@device_cm_{33D9A762}"));
    QCOMPARE(dshowAudio.at(0).isDefault, true);
    QVERIFY(FfmpegLocator::parseDshowDevicesOutput(QString(), true).isEmpty());

    // 5) parseAlsaPcmOutput
    const QString procPcm = QStringLiteral(
        "00-00: ALC256 Analog : ALC256 Analog : playback 1 : capture 1\n"
        "00-03: HDMI 0 : HDMI 0 : playback 1\n"
        "01-00: USB Audio : USB Audio : capture 1\n");
    const QList<MediaDeviceInfo> alsaPcm = FfmpegLocator::parseAlsaPcmOutput(procPcm);
    QCOMPARE(alsaPcm.size(), 2);
    QCOMPARE(alsaPcm.at(0).id, QStringLiteral("plughw:0,0"));
    QCOMPARE(alsaPcm.at(0).label, QStringLiteral("ALC256 Analog (plughw:0,0)"));
    QCOMPARE(alsaPcm.at(1).id, QStringLiteral("plughw:1,0"));

    // 6) v4l2OutputHasCaptureFormats (including MJPEG flag)
    bool hasMjpeg = false;
    const QString v4l2Mjpeg = QStringLiteral(
        "[video4linux2,v4l2 @ 0x1] Raw       :     yuyv422 :           YUYV 4:2:2 : 640x480\n"
        "[video4linux2,v4l2 @ 0x1] Compressed:       mjpeg :          Motion-JPEG : 1280x720\n");
    QVERIFY(FfmpegLocator::v4l2OutputHasCaptureFormats(v4l2Mjpeg, &hasMjpeg));
    QVERIFY(hasMjpeg);

    const QString v4l2RawOnly = QStringLiteral(
        "[video4linux2,v4l2 @ 0x1] Raw       :     yuyv422 :           YUYV 4:2:2 : 640x480\n");
    QVERIFY(FfmpegLocator::v4l2OutputHasCaptureFormats(v4l2RawOnly, &hasMjpeg));
    QVERIFY(!hasMjpeg);
    QVERIFY(FfmpegLocator::v4l2OutputHasCaptureFormats(v4l2Mjpeg, nullptr));
    QVERIFY(!FfmpegLocator::v4l2OutputHasCaptureFormats(QStringLiteral("ioctl error"), &hasMjpeg));
    QVERIFY(!hasMjpeg);

    // 7) clearCacheForTest & empty-executable safety
    FfmpegLocator::clearCacheForTest();
    QVERIFY(FfmpegLocator::queryDevicesOutput(QString()).isEmpty());
    QVERIFY(!FfmpegLocator::hasInputDevice(QString(), QStringLiteral("pulse")));
    QVERIFY(!FfmpegLocator::hasEncoder(QString(), QStringLiteral("libx264")));
}


void CoreTests::testTinyAsrManagerAndCAbi()
{
    TinyAsrManager mgr;
#ifdef LIBRECONNECT_HAS_TINYASR
    QVERIFY(mgr.supported());
    QCOMPARE(mgr.apiVersion(), static_cast<int>(tinyasr_version()));
    QVERIFY(mgr.apiVersion() >= 10);
    QCOMPARE(tinyasr_chunk_ms(nullptr), 0u);
    QVERIFY(tinyasr_file_progress(nullptr) < 0.0f);
#else
    QVERIFY(!mgr.supported());
    QCOMPARE(mgr.apiVersion(), 0);
#endif

    QCOMPARE(TinyAsrManager::normalizeModelId(QStringLiteral("FA")), QStringLiteral("fa"));
    QCOMPARE(TinyAsrManager::normalizeModelId(QStringLiteral("unknown")), QStringLiteral("en-fa"));

    // Verify AppSettings persistence for TinyASR properties across instances & resetToDefaults
    {
        AppSettings settings;
        settings.setTinyAsrModel(QStringLiteral("fa"));
        QCOMPARE(settings.tinyAsrModel(), QStringLiteral("fa"));
        settings.setShowSpeechSubtitles(false);
        QCOMPARE(settings.showSpeechSubtitles(), false);
    }
    {
        AppSettings reloaded;
        QCOMPARE(reloaded.tinyAsrModel(), QStringLiteral("fa"));
        QCOMPARE(reloaded.showSpeechSubtitles(), false);
        reloaded.resetToDefaults();
        QCOMPARE(reloaded.tinyAsrModel(), QStringLiteral("en-fa"));
        QCOMPARE(reloaded.showSpeechSubtitles(), true);
        reloaded.setTinyAsrModel(QStringLiteral("invalid-model"));
        QCOMPARE(reloaded.tinyAsrModel(), QStringLiteral("en-fa"));
    }

    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QByteArray plainPayload = QByteArrayLiteral("hello tinyasr\n");
    const QByteArray expectedSha = QCryptographicHash::hash(plainPayload, QCryptographicHash::Sha256).toHex();
    const QByteArray validGzip = QByteArray::fromHex(
        "1f8b0800a4a8326b02ffcb48cdc9c95728c9ccab4c2c2ee2020070b791700e000000");

    const QString srcGz = tmpDir.filePath(QStringLiteral("sample.tzf.gz"));
    {
        QFile f(srcGz);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(validGzip), static_cast<qint64>(validGzip.size()));
    }

    const QString outFile = tmpDir.filePath(QStringLiteral("out.tzf"));
    QString err;
    QVERIFY2(TinyAsrManager::decompressGzipFile(srcGz, outFile, &err), qPrintable(err));
    QVERIFY(TinyAsrManager::verifyFileSha256(outFile, expectedSha));

    // Multi-member concatenated gzip stream test
    const QString multiGz = tmpDir.filePath(QStringLiteral("multi.tzf.gz"));
    {
        QFile f(multiGz);
        QVERIFY(f.open(QIODevice::WriteOnly));
        QCOMPARE(f.write(validGzip + validGzip), static_cast<qint64>(validGzip.size() * 2));
    }
    const QString multiOut = tmpDir.filePath(QStringLiteral("multi.out"));
    const QByteArray multiSha = QCryptographicHash::hash(plainPayload + plainPayload, QCryptographicHash::Sha256).toHex();
    QVERIFY2(TinyAsrManager::decompressGzipFile(multiGz, multiOut, &err), qPrintable(err));
    QVERIFY(TinyAsrManager::verifyFileSha256(multiOut, multiSha));

    const QString badGz = tmpDir.filePath(QStringLiteral("bad.gz"));
    {
        QFile f(badGz);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("not-a-gzip");
    }
    QVERIFY(!TinyAsrManager::decompressGzipFile(badGz, tmpDir.filePath(QStringLiteral("bad.out")), &err));

    const QString installDir = tmpDir.filePath(QStringLiteral("install"));
    QVector<TinyAsrManager::ArtifactSpec> artifacts;
    artifacts.append(TinyAsrManager::ArtifactSpec{
        QStringLiteral("Test VAD"),
        QUrl::fromLocalFile(srcGz),
        QStringLiteral("silero_vad.onnx"),
        expectedSha,
        true
    });
    artifacts.append(TinyAsrManager::ArtifactSpec{
        QStringLiteral("Test Para"),
        QUrl::fromLocalFile(srcGz),
        QStringLiteral("tinypar.tpar"),
        expectedSha,
        true
    });
    artifacts.append(TinyAsrManager::ArtifactSpec{
        QStringLiteral("Test Model"),
        QUrl::fromLocalFile(srcGz),
        QStringLiteral("en-fa.tzf"),
        expectedSha,
        true
    });

    mgr.setOverrideConfigForTest(installDir, artifacts);
    QVERIFY(!mgr.installed());

    QSignalSpy doneSpy(&mgr, &TinyAsrManager::installCompleted);
    QSignalSpy failSpy(&mgr, &TinyAsrManager::installFailed);
    mgr.install();
    QVERIFY(doneSpy.wait(5000));
    QCOMPARE(failSpy.count(), 0);
    QVERIFY(mgr.installed());
    QVERIFY(QFileInfo::exists(mgr.vadPath()));
    QVERIFY(QFileInfo::exists(mgr.paraPath()));
    QVERIFY(QFileInfo::exists(mgr.modelPath()));

    mgr.uninstall();
    QVERIFY(!mgr.installed());
    QVERIFY(!QFileInfo::exists(installDir));
}


void CoreTests::testAccessibilityAnnouncer()
{
    AccessibilityAnnouncer announcer;
    QCOMPARE(announcer.lastAnnouncement(), QString());
    QCOMPARE(announcer.announcementCount(), 0);
    QCOMPARE(announcer.minIntervalMs(), 250);
    QCOMPARE(announcer.liveRegionTarget(), nullptr);

    QSignalSpy announcedSpy(&announcer, &AccessibilityAnnouncer::announced);
    QSignalSpy changedSpy(&announcer, &AccessibilityAnnouncer::announcedChanged);
    QSignalSpy intervalSpy(&announcer, &AccessibilityAnnouncer::minIntervalMsChanged);
    QSignalSpy targetSpy(&announcer, &AccessibilityAnnouncer::liveRegionTargetChanged);

    // Clamping minIntervalMs
    announcer.setMinIntervalMs(-50);
    QCOMPARE(announcer.minIntervalMs(), 0);
    QCOMPARE(intervalSpy.count(), 1);
    announcer.setMinIntervalMs(99999);
    QCOMPARE(announcer.minIntervalMs(), 10000);
    QCOMPARE(intervalSpy.count(), 2);
    announcer.setMinIntervalMs(250);
    QCOMPARE(announcer.minIntervalMs(), 250);

    // Live region target binding
    QObject dummyTarget;
    announcer.setLiveRegionTarget(&dummyTarget);
    QCOMPARE(announcer.liveRegionTarget(), &dummyTarget);
    QCOMPARE(targetSpy.count(), 1);

    // Empty / whitespace-only messages are ignored
    announcer.announcePolite(QStringLiteral("   \n\t  "));
    QCOMPARE(announcedSpy.count(), 0);
    QCOMPARE(announcer.announcementCount(), 0);

    // Polite announcement normalizes whitespace
    announcer.announcePolite(QStringLiteral("  Playback   paused  "));
    QCOMPARE(announcedSpy.count(), 1);
    QCOMPARE(changedSpy.count(), 1);
    QCOMPARE(announcer.lastAnnouncement(), QStringLiteral("Playback paused"));
    QCOMPARE(announcer.announcementCount(), 1);
    QCOMPARE(announcedSpy.at(0).at(0).toString(), QStringLiteral("Playback paused"));
    QCOMPARE(announcedSpy.at(0).at(1).toBool(), false);

    // Duplicate polite announcement within minIntervalMs is suppressed
    announcer.announcePolite(QStringLiteral("Playback paused"));
    QCOMPARE(announcedSpy.count(), 1);
    QCOMPARE(announcer.announcementCount(), 1);

    // Assertive announcement bypasses duplicate suppression
    announcer.announceAssertive(QStringLiteral("Playback paused"));
    QCOMPARE(announcedSpy.count(), 2);
    QCOMPARE(announcer.announcementCount(), 2);
    QCOMPARE(announcedSpy.at(1).at(1).toBool(), true);

    // Different polite announcement is delivered immediately
    announcer.announcePolite(QStringLiteral("Volume 80 percent"));
    QCOMPARE(announcedSpy.count(), 3);
    QCOMPARE(announcer.lastAnnouncement(), QStringLiteral("Volume 80 percent"));

    // Zero interval allows immediate repeat
    announcer.setMinIntervalMs(0);
    announcer.announcePolite(QStringLiteral("Volume 80 percent"));
    QCOMPARE(announcedSpy.count(), 4);

    // Spoken duration formatting
    QCOMPARE(announcer.formatDurationSpoken(-10.0), QStringLiteral("0 seconds"));
    QCOMPARE(announcer.formatDurationSpoken(0.0), QStringLiteral("0 seconds"));
    QCOMPARE(announcer.formatDurationSpoken(45.2), QStringLiteral("45 seconds"));
    QCOMPARE(announcer.formatDurationSpoken(60.0), QStringLiteral("1 minutes, 0 seconds"));
    QCOMPARE(announcer.formatDurationSpoken(125.0), QStringLiteral("2 minutes, 5 seconds"));
    QCOMPARE(announcer.formatDurationSpoken(3665.0), QStringLiteral("1 hours, 1 minutes, 5 seconds"));

    // Spoken position formatting
    QCOMPARE(announcer.formatTimePositionSpoken(75.0, 0.0),
             QStringLiteral("1 minutes, 15 seconds"));
    QCOMPARE(announcer.formatTimePositionSpoken(75.0, 300.0),
             QStringLiteral("1 minutes, 15 seconds of 5 minutes, 0 seconds"));

    // Focus introspection helpers
    QVERIFY(!announcer.itemConsumesTextInput(nullptr));
    QVERIFY(!announcer.itemConsumesSpaceKey(nullptr));
    QVERIFY(!announcer.itemConsumesArrowKeys(nullptr));

    QObject plainObj;
    QVERIFY(!announcer.itemConsumesTextInput(&plainObj));
    QVERIFY(!announcer.itemConsumesSpaceKey(&plainObj));
    QVERIFY(!announcer.itemConsumesArrowKeys(&plainObj));

    QObject spaceObj;
    spaceObj.setProperty("consumesSpaceKey", true);
    QVERIFY(!announcer.itemConsumesTextInput(&spaceObj));
    QVERIFY(announcer.itemConsumesSpaceKey(&spaceObj));
    QVERIFY(!announcer.itemConsumesArrowKeys(&spaceObj));

    QObject arrowObj;
    arrowObj.setProperty("consumesArrowKeys", true);
    QVERIFY(!announcer.itemConsumesTextInput(&arrowObj));
    QVERIFY(!announcer.itemConsumesSpaceKey(&arrowObj));
    QVERIFY(announcer.itemConsumesArrowKeys(&arrowObj));

    QObject textObj;
    textObj.setProperty("consumesTextInput", true);
    QVERIFY(announcer.itemConsumesTextInput(&textObj));
    QVERIFY(announcer.itemConsumesSpaceKey(&textObj));
    QVERIFY(announcer.itemConsumesArrowKeys(&textObj));
}

void CoreTests::testAppSettingsSmartSilenceSkip()
{
    AppSettings settings;
    settings.resetToDefaults();

    // Strictly opt-in by default
    QCOMPARE(settings.smartSilenceSkip(), false);
    QVERIFY(qAbs(settings.silenceSkipSpeed() - 2.5) < 0.001);
    QCOMPARE(settings.silenceSoftJump(), false);

    QSignalSpy skipSpy(&settings, &AppSettings::smartSilenceSkipChanged);
    QSignalSpy speedSpy(&settings, &AppSettings::silenceSkipSpeedChanged);
    QSignalSpy jumpSpy(&settings, &AppSettings::silenceSoftJumpChanged);

    settings.setSmartSilenceSkip(true);
    QCOMPARE(settings.smartSilenceSkip(), true);
    QCOMPARE(skipSpy.count(), 1);

    settings.setSilenceSkipSpeed(2.0);
    QVERIFY(qAbs(settings.silenceSkipSpeed() - 2.0) < 0.001);
    QCOMPARE(speedSpy.count(), 1);

    settings.setSilenceSoftJump(true);
    QCOMPARE(settings.silenceSoftJump(), true);
    QCOMPARE(jumpSpy.count(), 1);

    // Clamping bounds [1.5, 4.0]
    settings.setSilenceSkipSpeed(0.5);
    QVERIFY(qAbs(settings.silenceSkipSpeed() - 1.5) < 0.001);
    settings.setSilenceSkipSpeed(6.0);
    QVERIFY(qAbs(settings.silenceSkipSpeed() - 4.0) < 0.001);

    // Persistence across instances
    {
        AppSettings reloaded;
        QCOMPARE(reloaded.smartSilenceSkip(), true);
        QVERIFY(qAbs(reloaded.silenceSkipSpeed() - 4.0) < 0.001);
        QCOMPARE(reloaded.silenceSoftJump(), true);
    }

    settings.resetToDefaults();
    QCOMPARE(settings.smartSilenceSkip(), false);
    QVERIFY(qAbs(settings.silenceSkipSpeed() - 2.5) < 0.001);
    QCOMPARE(settings.silenceSoftJump(), false);
}

void CoreTests::testExportPathUtilsDirectories()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());

    const QString zipPath = QDir(tmpDir.path()).filePath(QStringLiteral("Lecture01.zip"));
    {
        QFile f(zipPath);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.write("PK");
    }

    const QString mediaDir = LibreConnect::resolveExportDirectory(
        zipPath, QString(), LibreConnect::ExportCategory::Media, false);
    const QString slidesDir = LibreConnect::resolveExportDirectory(
        zipPath, QString(), LibreConnect::ExportCategory::Slides, false);
    const QString studyDir = LibreConnect::resolveExportDirectory(
        zipPath, QString(), LibreConnect::ExportCategory::Study, false);

    QCOMPARE(mediaDir, QDir::cleanPath(QDir(tmpDir.path()).filePath(QStringLiteral("Exports/Media"))));
    QCOMPARE(slidesDir, QDir::cleanPath(QDir(tmpDir.path()).filePath(QStringLiteral("Exports/Slides"))));
    QCOMPARE(studyDir, QDir::cleanPath(QDir(tmpDir.path()).filePath(QStringLiteral("Exports/Study"))));

    // Must not create folders eagerly when createIfMissing == false
    QVERIFY(!QFileInfo::exists(mediaDir));
    QVERIFY(!QFileInfo::exists(slidesDir));
    QVERIFY(!QFileInfo::exists(studyDir));

    // Creates lazily when createIfMissing == true
    const QString createdStudy = LibreConnect::resolveExportDirectory(
        zipPath, QString(), LibreConnect::ExportCategory::Study, true);
    QCOMPARE(createdStudy, studyDir);
    QVERIFY(QFileInfo(createdStudy).isDir());
}

void CoreTests::testAiPromptStoreCrudOverridesAndJson()
{
    QTemporaryDir tmpDir;
    QVERIFY(tmpDir.isValid());
    const QString storePath = QDir(tmpDir.path()).filePath(QStringLiteral("ai_prompts.json"));
    const QString exportPath = QDir(tmpDir.path()).filePath(QStringLiteral("shared_pack.json"));

    QString customId;
    {
        AiPromptStore store(storePath);
        QCOMPARE(store.promptLanguage(), QStringLiteral("auto"));
        QCOMPARE(store.autoFileThresholdChars(), AiPromptStore::kDefaultAutoFileThresholdChars);
        QCOMPARE(store.resolveEffectiveLanguage(QStringLiteral("fa")), QStringLiteral("fa"));
        QCOMPARE(store.resolveEffectiveLanguage(QStringLiteral("en")), QStringLiteral("en"));

        // 7 built-in presets available
        const QVariantList faList = store.promptsForLanguage(QStringLiteral("fa"));
        QCOMPARE(faList.size(), 7);
        QVERIFY(AiPromptStore::isBuiltInId(QStringLiteral("quarto")));
        QVERIFY(AiPromptStore::isBuiltInId(QStringLiteral("bilingual")));

        // Settings persistence
        store.setPromptLanguage(QStringLiteral("en"));
        QCOMPARE(store.resolveEffectiveLanguage(QStringLiteral("fa")), QStringLiteral("en"));
        store.setAutoFileThresholdChars(30000);
        QCOMPARE(store.autoFileThresholdChars(), 30000);

        // Edit built-in preset for Persian only
        QVERIFY(store.updatePrompt(
            QStringLiteral("notes"),
            QStringLiteral("جزوهٔ سفارشی"),
            QStringLiteral("توضیح سفارشی"),
            QStringLiteral("دستورالعمل سفارشی برای {{TITLE}}"),
            QStringLiteral("fa")));
        QCOMPARE(store.resolveTemplateBody(QStringLiteral("notes"), QStringLiteral("fa")),
                 QStringLiteral("دستورالعمل سفارشی برای {{TITLE}}"));
        QVERIFY(store.resolveTemplateBody(QStringLiteral("notes"), QStringLiteral("en"))
                    .contains(QStringLiteral("{{STUDY_PACK}}")));

        // Custom prompt create + duplicate + export
        customId = store.createCustomPrompt(
            QStringLiteral("MATLAB Code Extractor"),
            QStringLiteral("Extract all formulas into MATLAB scripts"),
            QStringLiteral("Convert equations in {{TITLE}} into MATLAB:\n{{TRANSCRIPT}}"));
        QVERIFY(!customId.isEmpty());
        QCOMPARE(store.promptsForLanguage(QStringLiteral("en")).size(), 8);

        const QString dupId = store.duplicatePrompt(QStringLiteral("anki"), QStringLiteral("en"));
        QVERIFY(!dupId.isEmpty());
        QCOMPARE(store.promptsForLanguage(QStringLiteral("en")).size(), 9);
        QVERIFY(store.deleteCustomPrompt(dupId));
        QCOMPARE(store.promptsForLanguage(QStringLiteral("en")).size(), 8);

        QVERIFY(store.exportJson(exportPath));
    }

    // Reload from disk and verify persistence + reset
    {
        AiPromptStore reloaded(storePath);
        QCOMPARE(reloaded.promptLanguage(), QStringLiteral("en"));
        QCOMPARE(reloaded.autoFileThresholdChars(), 30000);
        QCOMPARE(reloaded.resolveTemplateBody(QStringLiteral("notes"), QStringLiteral("fa")),
                 QStringLiteral("دستورالعمل سفارشی برای {{TITLE}}"));
        QVERIFY(reloaded.resolveTemplateBody(customId, QStringLiteral("en")).contains(QStringLiteral("MATLAB")));

        QVERIFY(reloaded.resetBuiltInPrompt(QStringLiteral("notes"), QStringLiteral("fa")));
        QVERIFY(reloaded.resolveTemplateBody(QStringLiteral("notes"), QStringLiteral("fa"))
                    .contains(QStringLiteral("{{STUDY_PACK}}")));
    }

    // Import exported JSON into a brand-new store
    {
        const QString store2Path = QDir(tmpDir.path()).filePath(QStringLiteral("ai_prompts_2.json"));
        AiPromptStore imported(store2Path);
        const int count = imported.importJson(exportPath);
        QCOMPARE(count, 2); // 1 custom template + 1 built-in override
        QCOMPARE(imported.resolveTemplateBody(QStringLiteral("notes"), QStringLiteral("fa")),
                 QStringLiteral("دستورالعمل سفارشی برای {{TITLE}}"));
        QVERIFY(imported.resolveTemplateBody(customId, QStringLiteral("en")).contains(QStringLiteral("MATLAB")));
    }
}

QTEST_MAIN(CoreTests)
#include "CoreTests.moc"
