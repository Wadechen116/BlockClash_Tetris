#pragma once
#include <QFont>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QTranslator>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <QQmlEngine>
class QJSEngine;

// UI language. Source strings are Traditional Chinese (zh_TW); other languages come from
// i18n/blockclash_<lang>.ts compiled into :/i18n. "" = follow the system locale (default).
// Switching installs the translator and calls QQmlEngine::retranslate() (no restart); C++ objects that
// cache translated text listen for QEvent::LanguageChange on qApp and rebuild it.
class Lang : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString language READ language WRITE setLanguage NOTIFY languageChanged)
    Q_PROPERTY(QString effective READ effective NOTIFY languageChanged)
    Q_PROPERTY(QString localeName READ localeName NOTIFY languageChanged)
    Q_PROPERTY(QVariantList choices READ choices NOTIFY languageChanged)
public:
    static Lang* instance();
    static Lang* create(QQmlEngine* qml, QJSEngine*);
    void attach(QQmlEngine* e) { engine_ = e; }
    void applyStored();
    QString language() const { return lang_; }
    void setLanguage(const QString& l);
    // one-off override for captures/tests (--lang=xx); not persisted
    void forceLanguage(const QString& l);
    QString effective() const;          // one of supported()
    QString localeName() const;         // name for Qt.locale(): zh_TW, zh_CN, en_US, th_TH, vi_VN, ja_JP, ko_KR, ru_RU
    QVariantList choices() const;       // [{v:"", t:"Follow system"}...] language names in their own script
    static QStringList supported();     // zh_TW, zh_CN, en, th, vi, ja, ko, ru
    // bundled = Noto Sans TC (zh_TW only); platform = the OS default UI font (all other languages)
    void setFonts(const QFont& bundled, const QFont& platform);
    // Maps a list of UI languages (QLocale::uiLanguages() order) to a supported language; fallback en.
    static QString pick(const QStringList& uiLanguages);
signals:
    void languageChanged();
private:
    explicit Lang(QObject* parent = nullptr) : QObject(parent) {}
    void install();
    void applyFont(const QString& effective);
    QFont bundled_, platform_;
    bool haveFonts_ = false;
    QString lang_, forced_;
    QTranslator tr_;
    bool installed_ = false;
    QPointer<QQmlEngine> engine_;
};
