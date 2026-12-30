#include "AiPromptStore.h"
#include "TranscriptStudyExport.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>
#include <QUuid>

#include <algorithm>

namespace {

constexpr int kSchemaVersion = 1;

bool isEn(const QString &lang)
{
    const QString l = lang.trimmed().toLower();
    return l == QLatin1String("en") || l.startsWith(QLatin1String("en_")) || l.startsWith(QLatin1String("en-"));
}

} // namespace

AiPromptStore::AiPromptStore(QObject *parent)
    : AiPromptStore(defaultStorageFilePath(), parent)
{
}

AiPromptStore::AiPromptStore(const QString &customStoragePath, QObject *parent)
    : QObject(parent)
    , m_storageFilePath(customStoragePath.trimmed().isEmpty() ? defaultStorageFilePath() : customStoragePath.trimmed())
{
    loadFromDisk();
}

QString AiPromptStore::defaultStorageFilePath()
{
    QString base = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (base.isEmpty()) {
        base = QDir::homePath() + QStringLiteral("/.local/share/LibreConnect");
    }
    return QDir(base).filePath(QStringLiteral("ai_prompts.json"));
}

QString AiPromptStore::toLocalFilePath(const QString &pathOrUrl)
{
    const QString trimmed = pathOrUrl.trimmed();
    if (trimmed.isEmpty()) {
        return {};
    }
    if (trimmed.startsWith(QStringLiteral("file://"), Qt::CaseInsensitive)) {
        return QUrl(trimmed).toLocalFile();
    }
    return trimmed;
}

QString AiPromptStore::normalizePromptLanguage(const QString &raw)
{
    const QString l = raw.trimmed().toLower();
    if (l == QLatin1String("fa") || l == QLatin1String("en") || l == QLatin1String("auto")) {
        return l;
    }
    return QStringLiteral("auto");
}

QString AiPromptStore::generateCustomId()
{
    return QStringLiteral("custom_")
           + QUuid::createUuid().toString(QUuid::Id128).left(12);
}

bool AiPromptStore::isBuiltInId(const QString &id)
{
    const QString norm = id.trimmed().toLower();
    const auto builtIns = LibreConnect::builtInAiPromptList();
    return std::any_of(builtIns.cbegin(), builtIns.cend(), [&](const auto &info) {
        return info.id == norm;
    });
}

QString AiPromptStore::resolveEffectiveLanguage(const QString &uiLanguage) const
{
    if (m_promptLanguage == QLatin1String("fa") || m_promptLanguage == QLatin1String("en")) {
        return m_promptLanguage;
    }
    return isEn(uiLanguage) ? QStringLiteral("en") : QStringLiteral("fa");
}

void AiPromptStore::setPromptLanguage(const QString &language)
{
    const QString norm = normalizePromptLanguage(language);
    if (m_promptLanguage == norm) {
        return;
    }
    m_promptLanguage = norm;
    saveToDisk();
    emit settingsChanged();
    emit promptsChanged();
}

void AiPromptStore::setAutoFileThresholdChars(int chars)
{
    const int clamped = (chars <= 0) ? 0 : std::clamp(chars, 5000, 500000);
    if (m_autoFileThresholdChars == clamped) {
        return;
    }
    m_autoFileThresholdChars = clamped;
    saveToDisk();
    emit settingsChanged();
}

QVariantList AiPromptStore::prompts() const
{
    return promptsForLanguage(m_promptLanguage == QLatin1String("en") ? QStringLiteral("en") : QStringLiteral("fa"));
}

QVariantList AiPromptStore::promptsForLanguage(const QString &effectiveLanguage) const
{
    const bool en = isEn(effectiveLanguage);
    QVariantList list;

    // 1. User custom prompts first so they are immediately reachable in Copy for AI
    for (const CustomPrompt &cp : m_customPrompts) {
        QVariantMap item;
        item.insert(QStringLiteral("id"), cp.id);
        item.insert(QStringLiteral("title"), cp.title);
        item.insert(QStringLiteral("subtitle"), cp.subtitle);
        item.insert(QStringLiteral("body"), cp.body);
        item.insert(QStringLiteral("isBuiltIn"), false);
        item.insert(QStringLiteral("isModified"), false);
        list.append(item);
    }

    // 2. Built-in presets (with user overrides applied if present)
    const auto builtIns = LibreConnect::builtInAiPromptList();
    for (const auto &info : builtIns) {
        const BuiltInOverride ov = m_builtInOverrides.value(info.id);
        const QString defaultTitle = en ? info.titleEn : info.titleFa;
        const QString defaultSub = en ? info.subtitleEn : info.subtitleFa;
        const QString defaultBody = LibreConnect::defaultAiPromptTemplate(info.id, effectiveLanguage);

        const QString titleOverride = en ? ov.titleEn : ov.titleFa;
        const QString subOverride = en ? ov.subtitleEn : ov.subtitleFa;
        const QString bodyOverride = en ? ov.bodyEn : ov.bodyFa;

        const bool modified = !titleOverride.isEmpty() || !subOverride.isEmpty() || !bodyOverride.isEmpty();

        QVariantMap item;
        item.insert(QStringLiteral("id"), info.id);
        item.insert(QStringLiteral("title"), titleOverride.isEmpty() ? defaultTitle : titleOverride);
        item.insert(QStringLiteral("subtitle"), subOverride.isEmpty() ? defaultSub : subOverride);
        item.insert(QStringLiteral("body"), bodyOverride.isEmpty() ? defaultBody : bodyOverride);
        item.insert(QStringLiteral("isBuiltIn"), true);
        item.insert(QStringLiteral("isModified"), modified);
        list.append(item);
    }

    return list;
}

QString AiPromptStore::resolveTemplateBody(const QString &promptId, const QString &effectiveLanguage) const
{
    const QString trimmedId = promptId.trimmed();
    for (const CustomPrompt &cp : m_customPrompts) {
        if (cp.id == trimmedId) {
            return cp.body;
        }
    }

    const QString normBuiltIn = trimmedId.toLower();
    if (m_builtInOverrides.contains(normBuiltIn)) {
        const BuiltInOverride ov = m_builtInOverrides.value(normBuiltIn);
        const QString overrideBody = isEn(effectiveLanguage) ? ov.bodyEn : ov.bodyFa;
        if (!overrideBody.trimmed().isEmpty()) {
            return overrideBody;
        }
    }

    return LibreConnect::defaultAiPromptTemplate(normBuiltIn, effectiveLanguage);
}

QString AiPromptStore::createCustomPrompt(const QString &title,
                                          const QString &subtitle,
                                          const QString &body)
{
    const QString cleanTitle = title.trimmed();
    const QString cleanBody = body.trimmed();
    if (cleanTitle.isEmpty() || cleanBody.isEmpty()) {
        return {};
    }

    CustomPrompt cp;
    cp.id = generateCustomId();
    cp.title = cleanTitle;
    cp.subtitle = subtitle.trimmed();
    cp.body = cleanBody;
    cp.updatedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    m_customPrompts.prepend(cp);

    saveToDisk();
    emit promptsChanged();
    return cp.id;
}

bool AiPromptStore::updatePrompt(const QString &id,
                                 const QString &title,
                                 const QString &subtitle,
                                 const QString &body,
                                 const QString &effectiveLanguage)
{
    const QString trimmedId = id.trimmed();
    const QString cleanTitle = title.trimmed();
    const QString cleanSub = subtitle.trimmed();
    const QString cleanBody = body.trimmed();
    if (trimmedId.isEmpty() || cleanTitle.isEmpty() || cleanBody.isEmpty()) {
        return false;
    }

    // 1. Custom prompt
    for (CustomPrompt &cp : m_customPrompts) {
        if (cp.id == trimmedId) {
            cp.title = cleanTitle;
            cp.subtitle = cleanSub;
            cp.body = cleanBody;
            cp.updatedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
            saveToDisk();
            emit promptsChanged();
            return true;
        }
    }

    // 2. Built-in preset override
    const QString normBuiltIn = trimmedId.toLower();
    if (!isBuiltInId(normBuiltIn)) {
        return false;
    }

    const bool en = isEn(effectiveLanguage);
    BuiltInOverride ov = m_builtInOverrides.value(normBuiltIn);

    const auto builtIns = LibreConnect::builtInAiPromptList();
    QString defaultTitle;
    QString defaultSub;
    for (const auto &info : builtIns) {
        if (info.id == normBuiltIn) {
            defaultTitle = en ? info.titleEn : info.titleFa;
            defaultSub = en ? info.subtitleEn : info.subtitleFa;
            break;
        }
    }
    const QString defaultBody = LibreConnect::defaultAiPromptTemplate(normBuiltIn, effectiveLanguage).trimmed();

    if (en) {
        ov.titleEn = (cleanTitle == defaultTitle) ? QString() : cleanTitle;
        ov.subtitleEn = (cleanSub == defaultSub) ? QString() : cleanSub;
        ov.bodyEn = (cleanBody == defaultBody) ? QString() : cleanBody;
    } else {
        ov.titleFa = (cleanTitle == defaultTitle) ? QString() : cleanTitle;
        ov.subtitleFa = (cleanSub == defaultSub) ? QString() : cleanSub;
        ov.bodyFa = (cleanBody == defaultBody) ? QString() : cleanBody;
    }

    const bool allEmpty = ov.titleFa.isEmpty() && ov.titleEn.isEmpty()
                          && ov.subtitleFa.isEmpty() && ov.subtitleEn.isEmpty()
                          && ov.bodyFa.isEmpty() && ov.bodyEn.isEmpty();
    if (allEmpty) {
        m_builtInOverrides.remove(normBuiltIn);
    } else {
        m_builtInOverrides.insert(normBuiltIn, ov);
    }

    saveToDisk();
    emit promptsChanged();
    return true;
}

QString AiPromptStore::duplicatePrompt(const QString &sourceId, const QString &effectiveLanguage)
{
    const QVariantList list = promptsForLanguage(effectiveLanguage);
    for (const QVariant &v : list) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("id")).toString() == sourceId.trimmed()) {
            const QString copySuffix = isEn(effectiveLanguage)
                                           ? QStringLiteral(" (Copy)")
                                           : QStringLiteral(" (کپی)");
            return createCustomPrompt(
                m.value(QStringLiteral("title")).toString() + copySuffix,
                m.value(QStringLiteral("subtitle")).toString(),
                m.value(QStringLiteral("body")).toString());
        }
    }
    return {};
}

bool AiPromptStore::deleteCustomPrompt(const QString &id)
{
    const QString trimmedId = id.trimmed();
    for (int i = 0; i < m_customPrompts.size(); ++i) {
        if (m_customPrompts.at(i).id == trimmedId) {
            m_customPrompts.removeAt(i);
            saveToDisk();
            emit promptsChanged();
            return true;
        }
    }
    return false;
}

bool AiPromptStore::resetBuiltInPrompt(const QString &id, const QString &effectiveLanguage)
{
    const QString norm = id.trimmed().toLower();
    if (!m_builtInOverrides.contains(norm)) {
        return false;
    }

    if (effectiveLanguage.trimmed().isEmpty()) {
        m_builtInOverrides.remove(norm);
    } else {
        BuiltInOverride ov = m_builtInOverrides.value(norm);
        if (isEn(effectiveLanguage)) {
            ov.titleEn.clear();
            ov.subtitleEn.clear();
            ov.bodyEn.clear();
        } else {
            ov.titleFa.clear();
            ov.subtitleFa.clear();
            ov.bodyFa.clear();
        }
        const bool allEmpty = ov.titleFa.isEmpty() && ov.titleEn.isEmpty()
                              && ov.subtitleFa.isEmpty() && ov.subtitleEn.isEmpty()
                              && ov.bodyFa.isEmpty() && ov.bodyEn.isEmpty();
        if (allEmpty) {
            m_builtInOverrides.remove(norm);
        } else {
            m_builtInOverrides.insert(norm, ov);
        }
    }

    saveToDisk();
    emit promptsChanged();
    return true;
}

QByteArray AiPromptStore::serializeJson(bool includeSettings) const
{
    QJsonObject root;
    root.insert(QStringLiteral("schemaVersion"), kSchemaVersion);
    if (includeSettings) {
        root.insert(QStringLiteral("promptLanguage"), m_promptLanguage);
        root.insert(QStringLiteral("autoFileThresholdChars"), m_autoFileThresholdChars);
    }

    QJsonArray customArr;
    for (const CustomPrompt &cp : m_customPrompts) {
        QJsonObject obj;
        obj.insert(QStringLiteral("id"), cp.id);
        obj.insert(QStringLiteral("title"), cp.title);
        obj.insert(QStringLiteral("subtitle"), cp.subtitle);
        obj.insert(QStringLiteral("body"), cp.body);
        obj.insert(QStringLiteral("updatedAt"), cp.updatedAt);
        customArr.append(obj);
    }
    root.insert(QStringLiteral("customTemplates"), customArr);

    QJsonObject overridesObj;
    for (auto it = m_builtInOverrides.cbegin(); it != m_builtInOverrides.cend(); ++it) {
        QJsonObject ov;
        if (!it.value().titleFa.isEmpty()) ov.insert(QStringLiteral("titleFa"), it.value().titleFa);
        if (!it.value().titleEn.isEmpty()) ov.insert(QStringLiteral("titleEn"), it.value().titleEn);
        if (!it.value().subtitleFa.isEmpty()) ov.insert(QStringLiteral("subtitleFa"), it.value().subtitleFa);
        if (!it.value().subtitleEn.isEmpty()) ov.insert(QStringLiteral("subtitleEn"), it.value().subtitleEn);
        if (!it.value().bodyFa.isEmpty()) ov.insert(QStringLiteral("bodyFa"), it.value().bodyFa);
        if (!it.value().bodyEn.isEmpty()) ov.insert(QStringLiteral("bodyEn"), it.value().bodyEn);
        if (!ov.isEmpty()) {
            overridesObj.insert(it.key(), ov);
        }
    }
    root.insert(QStringLiteral("builtInOverrides"), overridesObj);

    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool AiPromptStore::saveToDisk() const
{
    if (m_storageFilePath.isEmpty()) {
        return false;
    }
    const QFileInfo fi(m_storageFilePath);
    QDir().mkpath(fi.absolutePath());

    QSaveFile file(m_storageFilePath);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    const QByteArray payload = serializeJson(true);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

void AiPromptStore::loadFromDisk()
{
    QFile file(m_storageFilePath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject root = doc.object();
    m_promptLanguage = normalizePromptLanguage(root.value(QStringLiteral("promptLanguage")).toString(QStringLiteral("auto")));
    if (root.contains(QStringLiteral("autoFileThresholdChars"))) {
        const int v = root.value(QStringLiteral("autoFileThresholdChars")).toInt(kDefaultAutoFileThresholdChars);
        m_autoFileThresholdChars = (v <= 0) ? 0 : std::clamp(v, 5000, 500000);
    }

    m_customPrompts.clear();
    const QJsonArray customArr = root.value(QStringLiteral("customTemplates")).toArray();
    for (const QJsonValue &val : customArr) {
        const QJsonObject obj = val.toObject();
        CustomPrompt cp;
        cp.id = obj.value(QStringLiteral("id")).toString().trimmed();
        cp.title = obj.value(QStringLiteral("title")).toString().trimmed();
        cp.subtitle = obj.value(QStringLiteral("subtitle")).toString().trimmed();
        cp.body = obj.value(QStringLiteral("body")).toString().trimmed();
        cp.updatedAt = obj.value(QStringLiteral("updatedAt")).toString().trimmed();
        if (cp.title.isEmpty() || cp.body.isEmpty()) {
            continue;
        }
        if (cp.id.isEmpty() || isBuiltInId(cp.id)) {
            cp.id = generateCustomId();
        }
        m_customPrompts.push_back(std::move(cp));
    }

    m_builtInOverrides.clear();
    const QJsonObject overridesObj = root.value(QStringLiteral("builtInOverrides")).toObject();
    for (auto it = overridesObj.constBegin(); it != overridesObj.constEnd(); ++it) {
        const QString id = it.key().trimmed().toLower();
        if (!isBuiltInId(id) || !it.value().isObject()) {
            continue;
        }
        const QJsonObject ovObj = it.value().toObject();
        BuiltInOverride ov;
        ov.titleFa = ovObj.value(QStringLiteral("titleFa")).toString().trimmed();
        ov.titleEn = ovObj.value(QStringLiteral("titleEn")).toString().trimmed();
        ov.subtitleFa = ovObj.value(QStringLiteral("subtitleFa")).toString().trimmed();
        ov.subtitleEn = ovObj.value(QStringLiteral("subtitleEn")).toString().trimmed();
        ov.bodyFa = ovObj.value(QStringLiteral("bodyFa")).toString().trimmed();
        ov.bodyEn = ovObj.value(QStringLiteral("bodyEn")).toString().trimmed();
        if (!ov.titleFa.isEmpty() || !ov.titleEn.isEmpty()
            || !ov.subtitleFa.isEmpty() || !ov.subtitleEn.isEmpty()
            || !ov.bodyFa.isEmpty() || !ov.bodyEn.isEmpty()) {
            m_builtInOverrides.insert(id, ov);
        }
    }
}

bool AiPromptStore::exportJson(const QString &pathOrUrl) const
{
    QString localPath = toLocalFilePath(pathOrUrl);
    if (localPath.isEmpty()) {
        return false;
    }
    if (!localPath.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive)) {
        localPath.append(QStringLiteral(".json"));
    }
    QDir().mkpath(QFileInfo(localPath).absolutePath());
    QSaveFile file(localPath);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    const QByteArray payload = serializeJson(false);
    if (file.write(payload) != payload.size()) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

int AiPromptStore::importJson(const QString &pathOrUrl)
{
    const QString localPath = toLocalFilePath(pathOrUrl);
    if (localPath.isEmpty()) {
        return -1;
    }
    QFile file(localPath);
    if (!file.open(QIODevice::ReadOnly)) {
        return -1;
    }
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
    if (!doc.isObject()) {
        return -1;
    }

    const QJsonObject root = doc.object();
    int importedCount = 0;

    const QJsonArray customArr = root.value(QStringLiteral("customTemplates")).toArray();
    for (const QJsonValue &val : customArr) {
        const QJsonObject obj = val.toObject();
        const QString title = obj.value(QStringLiteral("title")).toString().trimmed();
        const QString subtitle = obj.value(QStringLiteral("subtitle")).toString().trimmed();
        const QString body = obj.value(QStringLiteral("body")).toString().trimmed();
        QString id = obj.value(QStringLiteral("id")).toString().trimmed();
        if (title.isEmpty() || body.isEmpty()) {
            continue;
        }
        if (id.isEmpty() || isBuiltInId(id)) {
            id = generateCustomId();
        }
        bool updatedExisting = false;
        for (CustomPrompt &existing : m_customPrompts) {
            if (existing.id == id) {
                existing.title = title;
                existing.subtitle = subtitle;
                existing.body = body;
                existing.updatedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
                updatedExisting = true;
                break;
            }
        }
        if (!updatedExisting) {
            CustomPrompt cp;
            cp.id = id;
            cp.title = title;
            cp.subtitle = subtitle;
            cp.body = body;
            cp.updatedAt = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
            m_customPrompts.append(cp);
        }
        ++importedCount;
    }

    const QJsonObject overridesObj = root.value(QStringLiteral("builtInOverrides")).toObject();
    for (auto it = overridesObj.constBegin(); it != overridesObj.constEnd(); ++it) {
        const QString id = it.key().trimmed().toLower();
        if (!isBuiltInId(id) || !it.value().isObject()) {
            continue;
        }
        const QJsonObject ovObj = it.value().toObject();
        BuiltInOverride ov = m_builtInOverrides.value(id);
        bool touched = false;
        auto mergeField = [&](const QString &key, QString &target) {
            const QString val = ovObj.value(key).toString().trimmed();
            if (!val.isEmpty()) {
                target = val;
                touched = true;
            }
        };
        mergeField(QStringLiteral("titleFa"), ov.titleFa);
        mergeField(QStringLiteral("titleEn"), ov.titleEn);
        mergeField(QStringLiteral("subtitleFa"), ov.subtitleFa);
        mergeField(QStringLiteral("subtitleEn"), ov.subtitleEn);
        mergeField(QStringLiteral("bodyFa"), ov.bodyFa);
        mergeField(QStringLiteral("bodyEn"), ov.bodyEn);
        if (touched) {
            m_builtInOverrides.insert(id, ov);
            ++importedCount;
        }
    }

    if (importedCount > 0) {
        saveToDisk();
        emit promptsChanged();
    }
    return importedCount;
}
