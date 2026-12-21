#include "TranslationManager.h"

#include "AppSettings.h"

#include <QCoreApplication>
#include <QGuiApplication>
#include <QQmlEngine>
#include <QTranslator>

static void initI18nResource()
{
    Q_INIT_RESOURCE(app_i18n);
}

TranslationManager::TranslationManager(QObject *parent)
    : QObject(parent)
{
}

TranslationManager::~TranslationManager()
{
    if (m_translator && QCoreApplication::instance()) {
        QCoreApplication::removeTranslator(m_translator.get());
    }
}

void TranslationManager::attachEngine(QQmlEngine *engine)
{
    m_engine = engine;
}

bool TranslationManager::applyLanguage(const QString &lang)
{
    initI18nResource();

    const QString norm = AppSettings::normalizeLanguage(lang);
    if (norm.isEmpty()) {
        return false;
    }
    if (m_applied && m_currentLanguage == norm) {
        return true;
    }

    if (norm == QLatin1String("fa")) {
        auto nextTranslator = std::make_unique<QTranslator>();
        const QString resPath = QStringLiteral(":/i18n/libreconnect_fa.qm");
        if (!nextTranslator->load(resPath) || nextTranslator->isEmpty()) {
            return false;
        }
        if (QCoreApplication::instance()) {
            if (m_translator) {
                QCoreApplication::removeTranslator(m_translator.get());
            }
            QCoreApplication::installTranslator(nextTranslator.get());
        }
        m_translator = std::move(nextTranslator);
    } else if (m_translator) {
        if (QCoreApplication::instance()) {
            QCoreApplication::removeTranslator(m_translator.get());
        }
        m_translator.reset();
    }

    m_currentLanguage = norm;
    m_applied = true;

    if (qobject_cast<QGuiApplication *>(QCoreApplication::instance()) != nullptr) {
        QGuiApplication::setLayoutDirection(isRtl() ? Qt::RightToLeft : Qt::LeftToRight);
    }

    if (m_engine) {
        m_engine->retranslate();
    }

    emit languageChanged();
    return true;
}
