#pragma once

#include <QMap>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVector>
#include <QtQml/qqmlregistration.h>

class AiPromptStore : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QVariantList prompts READ prompts NOTIFY promptsChanged)
    Q_PROPERTY(QString promptLanguage READ promptLanguage WRITE setPromptLanguage NOTIFY settingsChanged)
    Q_PROPERTY(int autoFileThresholdChars READ autoFileThresholdChars WRITE setAutoFileThresholdChars NOTIFY settingsChanged)
    Q_PROPERTY(QString storageFilePath READ storageFilePath CONSTANT)

public:
    static constexpr int kDefaultAutoFileThresholdChars = 50000;

    struct CustomPrompt {
        QString id;
        QString title;
        QString subtitle;
        QString body;
        QString updatedAt;
    };

    struct BuiltInOverride {
        QString titleFa;
        QString titleEn;
        QString subtitleFa;
        QString subtitleEn;
        QString bodyFa;
        QString bodyEn;
    };

    explicit AiPromptStore(QObject *parent = nullptr);
    explicit AiPromptStore(const QString &customStoragePath, QObject *parent = nullptr);

    QVariantList prompts() const;

    QString promptLanguage() const { return m_promptLanguage; }
    void setPromptLanguage(const QString &language);

    int autoFileThresholdChars() const { return m_autoFileThresholdChars; }
    void setAutoFileThresholdChars(int chars);

    QString storageFilePath() const { return m_storageFilePath; }

    /// Resolves effective language ("fa" or "en") given UI language and user's promptLanguage preference.
    Q_INVOKABLE QString resolveEffectiveLanguage(const QString &uiLanguage) const;

    /// Returns the effective template body for any built-in or custom prompt ID.
    Q_INVOKABLE QString resolveTemplateBody(const QString &promptId, const QString &effectiveLanguage) const;

    /// Returns all prompts localized for the given effective language ("fa" or "en") as QVariantList.
    Q_INVOKABLE QVariantList promptsForLanguage(const QString &effectiveLanguage) const;

    /// Creates a new custom prompt template and returns its generated ID.
    Q_INVOKABLE QString createCustomPrompt(const QString &title,
                                           const QString &subtitle,
                                           const QString &body);

    /// Updates either a custom prompt or saves a localized override for a built-in preset.
    Q_INVOKABLE bool updatePrompt(const QString &id,
                                  const QString &title,
                                  const QString &subtitle,
                                  const QString &body,
                                  const QString &effectiveLanguage);

    /// Duplicates any built-in or custom prompt into a new custom prompt and returns the new ID.
    Q_INVOKABLE QString duplicatePrompt(const QString &sourceId, const QString &effectiveLanguage);

    /// Deletes a custom prompt by ID. Built-in presets cannot be deleted.
    Q_INVOKABLE bool deleteCustomPrompt(const QString &id);

    /// Resets a built-in preset back to factory defaults (for the given language, or both if empty).
    Q_INVOKABLE bool resetBuiltInPrompt(const QString &id, const QString &effectiveLanguage = QString());

    /// Exports custom prompts and built-in overrides to a JSON file.
    Q_INVOKABLE bool exportJson(const QString &pathOrUrl) const;

    /// Imports custom prompts and built-in overrides from a JSON file.
    /// Returns the number of imported/updated entries, or -1 on error.
    Q_INVOKABLE int importJson(const QString &pathOrUrl);

    static bool isBuiltInId(const QString &id);

signals:
    void promptsChanged();
    void settingsChanged();

private:
    static QString defaultStorageFilePath();
    static QString toLocalFilePath(const QString &pathOrUrl);
    static QString normalizePromptLanguage(const QString &raw);
    static QString generateCustomId();

    void loadFromDisk();
    bool saveToDisk() const;
    QByteArray serializeJson(bool includeSettings) const;

    QString m_storageFilePath;
    QString m_promptLanguage = QStringLiteral("auto"); // "auto", "fa", "en"
    int m_autoFileThresholdChars = kDefaultAutoFileThresholdChars;
    QVector<CustomPrompt> m_customPrompts;
    QMap<QString, BuiltInOverride> m_builtInOverrides;
};
