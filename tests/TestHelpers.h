#pragma once

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QList>
#include <QPair>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QSettings>
#include <QStandardPaths>
#include <QString>
#include <QTemporaryDir>
#include <QtTest/QtTest>

#include <clocale>
#include <cstdio>

namespace LibreConnectTest {

inline void initMainCommon()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::setlocale(LC_NUMERIC, "C");
#ifdef Q_OS_WIN
    if (qEnvironmentVariableIsEmpty("QT_QUICK_BACKEND")
        && qEnvironmentVariable("QT_QPA_PLATFORM") == QLatin1String("offscreen")) {
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Software);
    }
#endif
}

class IsolatedTestEnv
{
public:
    void init(const QString &uniqueAppName)
    {
        std::setlocale(LC_NUMERIC, "C");
        QVERIFY(m_testConfigDir.isValid());

        m_prevTestMode = QStandardPaths::isTestModeEnabled();
        m_prevSettingsFormat = QSettings::defaultFormat();
        m_prevOrg = QCoreApplication::organizationName();
        m_prevApp = QCoreApplication::applicationName();

        QStandardPaths::setTestModeEnabled(true);
        QCoreApplication::setOrganizationName(QStringLiteral("LibreConnectTest"));
        QCoreApplication::setApplicationName(uniqueAppName);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, m_testConfigDir.path());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_testConfigDir.path());

        QSettings settings;
        settings.clear();
        settings.sync();
        QVERIFY(QDir::cleanPath(settings.fileName()).startsWith(QDir::cleanPath(m_testConfigDir.path())));
    }

    void cleanup()
    {
        {
            QSettings settings;
            if (QDir::cleanPath(settings.fileName()).startsWith(QDir::cleanPath(m_testConfigDir.path()))) {
                settings.clear();
                settings.sync();
            }
        }

        if (QStandardPaths::isTestModeEnabled()) {
            const QString localBase = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
            if (!localBase.isEmpty()) {
                QDir(QDir(localBase).filePath(QStringLiteral("models"))).removeRecursively();
                QDir(QDir(localBase).filePath(QStringLiteral("plugins"))).removeRecursively();
            }
        }

        QSettings::setDefaultFormat(m_prevSettingsFormat);
        QCoreApplication::setOrganizationName(m_prevOrg);
        QCoreApplication::setApplicationName(m_prevApp);
        QStandardPaths::setTestModeEnabled(m_prevTestMode);
    }

    QString configDirPath() const { return m_testConfigDir.path(); }

private:
    QTemporaryDir m_testConfigDir;
    bool m_prevTestMode = false;
    QSettings::Format m_prevSettingsFormat = QSettings::NativeFormat;
    QString m_prevOrg;
    QString m_prevApp;
};

inline quint32 crc32Ieee(const QByteArray &data)
{
    quint32 crc = 0xFFFFFFFFU;
    for (unsigned char b : data) {
        crc ^= b;
        for (int k = 0; k < 8; ++k) {
            crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

inline void appendLE16(QByteArray &out, quint16 v)
{
    out.append(static_cast<char>(v & 0xFF));
    out.append(static_cast<char>((v >> 8) & 0xFF));
}

inline void appendLE32(QByteArray &out, quint32 v)
{
    out.append(static_cast<char>(v & 0xFF));
    out.append(static_cast<char>((v >> 8) & 0xFF));
    out.append(static_cast<char>((v >> 16) & 0xFF));
    out.append(static_cast<char>((v >> 24) & 0xFF));
}

inline QByteArray makeStoredZip(const QList<QPair<QByteArray, QByteArray>> &entries)
{
    struct CdEntry {
        QByteArray name;
        quint32 crc = 0;
        quint32 size = 0;
        quint32 localOffset = 0;
    };

    QByteArray out;
    QList<CdEntry> cdEntries;
    cdEntries.reserve(entries.size());

    for (const auto &entry : entries) {
        const QByteArray &name = entry.first;
        const QByteArray &content = entry.second;
        const quint32 crc = crc32Ieee(content);
        const quint32 sz = static_cast<quint32>(content.size());
        const quint16 nameLen = static_cast<quint16>(name.size());
        const quint32 localOffset = static_cast<quint32>(out.size());

        appendLE32(out, 0x04034B50U);
        appendLE16(out, 20);
        appendLE16(out, 0);
        appendLE16(out, 0); // stored
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE32(out, crc);
        appendLE32(out, sz);
        appendLE32(out, sz);
        appendLE16(out, nameLen);
        appendLE16(out, 0);
        out.append(name);
        out.append(content);

        cdEntries.push_back({name, crc, sz, localOffset});
    }

    const quint32 cdOffset = static_cast<quint32>(out.size());
    for (const auto &cd : cdEntries) {
        const quint16 nameLen = static_cast<quint16>(cd.name.size());
        appendLE32(out, 0x02014B50U);
        appendLE16(out, 20);
        appendLE16(out, 20);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE32(out, cd.crc);
        appendLE32(out, cd.size);
        appendLE32(out, cd.size);
        appendLE16(out, nameLen);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE32(out, 0);
        appendLE32(out, cd.localOffset);
        out.append(cd.name);
    }

    const quint32 cdSize = static_cast<quint32>(out.size()) - cdOffset;
    appendLE32(out, 0x06054B50U);
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE16(out, static_cast<quint16>(cdEntries.size()));
    appendLE16(out, static_cast<quint16>(cdEntries.size()));
    appendLE32(out, cdSize);
    appendLE32(out, cdOffset);
    appendLE16(out, 0);
    return out;
}

inline QByteArray makeSingleFileStoredZip(const QByteArray &fileName, const QByteArray &content)
{
    return makeStoredZip({{fileName, content}});
}

} // namespace LibreConnectTest
