#pragma once

#include <memory>

#include <QObject>
#include <QPointer>
#include <QString>
#include <QtQml/qqmlregistration.h>

class QQmlEngine;
class QTranslator;

class TranslationManager : public QObject
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString currentLanguage READ currentLanguage NOTIFY languageChanged)
    Q_PROPERTY(bool isRtl READ isRtl NOTIFY languageChanged)

public:
    explicit TranslationManager(QObject *parent = nullptr);
    ~TranslationManager() override;

    QString currentLanguage() const { return m_currentLanguage; }
    bool isRtl() const { return m_currentLanguage == QLatin1String("fa"); }

    Q_INVOKABLE bool applyLanguage(const QString &lang);
    void attachEngine(QQmlEngine *engine);

signals:
    void languageChanged();

private:
    QString m_currentLanguage = QStringLiteral("fa");
    bool m_applied = false;
    std::unique_ptr<QTranslator> m_translator;
    QPointer<QQmlEngine> m_engine;
};
