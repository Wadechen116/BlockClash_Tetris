#include "Lang.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QLocale>
#include <QQmlEngine>
#include <QSettings>

Lang* Lang::instance() { static Lang* l = new Lang(qApp); return l; }
Lang* Lang::create(QQmlEngine* qml, QJSEngine*) {
    Lang* l = instance();
    QQmlEngine::setObjectOwnership(l, QQmlEngine::CppOwnership);
    if (!l->engine_) l->engine_ = qml;
    return l;
}
QStringList Lang::supported() {
    return {QStringLiteral("zh_TW"), QStringLiteral("zh_CN"), QStringLiteral("en"), QStringLiteral("th"), QStringLiteral("vi"),
            QStringLiteral("ja"), QStringLiteral("ko"), QStringLiteral("ru")};
}
QString Lang::pick(const QStringList& uiLanguages) {
    for (QString t : uiLanguages) {
        t.replace(QLatin1Char('_'), QLatin1Char('-'));
        const QString l = t.toLower();
        if (l == QLatin1String("zh") || l.startsWith(QLatin1String("zh-"))) {
            // script first (zh-Hant-*, zh-Hans-*), then region
            if (l.contains(QLatin1String("hant"))) return QStringLiteral("zh_TW");
            if (l.contains(QLatin1String("hans"))) return QStringLiteral("zh_CN");
            if (l.endsWith(QLatin1String("-tw")) || l.endsWith(QLatin1String("-hk")) || l.endsWith(QLatin1String("-mo"))) return QStringLiteral("zh_TW");
            return QStringLiteral("zh_CN");   // zh, zh-CN, zh-SG, zh-MY
        }
        if (l == QLatin1String("ja") || l.startsWith(QLatin1String("ja-"))) return QStringLiteral("ja");
        if (l == QLatin1String("ko") || l.startsWith(QLatin1String("ko-"))) return QStringLiteral("ko");
        if (l == QLatin1String("th") || l.startsWith(QLatin1String("th-"))) return QStringLiteral("th");
        if (l == QLatin1String("vi") || l.startsWith(QLatin1String("vi-"))) return QStringLiteral("vi");
        if (l == QLatin1String("ru") || l.startsWith(QLatin1String("ru-"))) return QStringLiteral("ru");
        if (l == QLatin1String("en") || l.startsWith(QLatin1String("en-"))) return QStringLiteral("en");
    }
    return QStringLiteral("en");
}
QString Lang::effective() const {
    if (!forced_.isEmpty()) return forced_;
    if (supported().contains(lang_)) return lang_;
    return pick(QLocale::system().uiLanguages());
}
QString Lang::localeName() const {
    const QString e = effective();
    if (e == QLatin1String("en")) return QStringLiteral("en_US");
    if (e == QLatin1String("ja")) return QStringLiteral("ja_JP");
    if (e == QLatin1String("ko")) return QStringLiteral("ko_KR");
    if (e == QLatin1String("th")) return QStringLiteral("th_TH");
    if (e == QLatin1String("vi")) return QStringLiteral("vi_VN");
    if (e == QLatin1String("ru")) return QStringLiteral("ru_RU");
    return e;
}
QVariantList Lang::choices() const {
    // language names stay in their own script (never translated); "follow system" is translated
    return {QVariantMap{{"v", QString()}, {"t", tr("跟隨系統")}},
            QVariantMap{{"v", QStringLiteral("zh_TW")}, {"t", QStringLiteral("繁體中文")}},
            QVariantMap{{"v", QStringLiteral("zh_CN")}, {"t", QStringLiteral("简体中文")}},
            QVariantMap{{"v", QStringLiteral("en")}, {"t", QStringLiteral("English")}},
            QVariantMap{{"v", QStringLiteral("th")}, {"t", QStringLiteral("ไทย")}},
            QVariantMap{{"v", QStringLiteral("vi")}, {"t", QStringLiteral("Tiếng Việt")}},
            QVariantMap{{"v", QStringLiteral("ja")}, {"t", QStringLiteral("日本語")}},
            QVariantMap{{"v", QStringLiteral("ko")}, {"t", QStringLiteral("한국어")}},
            QVariantMap{{"v", QStringLiteral("ru")}, {"t", QStringLiteral("Русский")}}};
}
// The bundled Noto Sans TC (Traditional Chinese glyph forms) is used only for zh_TW. Every other language uses
// the platform UI font, which carries the right script and glyph forms and has OS fallback for Thai, Vietnamese
// stacked diacritics, Cyrillic, Hangul, Kana and Simplified Chinese (Windows: Segoe UI / Leelawadee UI / Malgun
// Gothic / Yu Gothic / Microsoft YaHei; Android: Roboto + Noto). Bundling all scripts would add tens of MB.
void Lang::setFonts(const QFont& bundled, const QFont& platform) { bundled_ = bundled; platform_ = platform; haveFonts_ = true; }
void Lang::applyFont(const QString& e) {
    if (!haveFonts_) return;
    QGuiApplication::setFont(e == QLatin1String("zh_TW") ? bundled_ : platform_);
}
void Lang::applyStored() { lang_ = QSettings().value(QStringLiteral("ui/language")).toString(); install(); }
void Lang::install() {
    if (installed_) { QCoreApplication::removeTranslator(&tr_); installed_ = false; }
    const QString e = effective();
    QLocale::setDefault(QLocale(localeName()));
    applyFont(e);
    if (e != QLatin1String("zh_TW") && tr_.load(QStringLiteral(":/i18n/blockclash_%1.qm").arg(e)))
        installed_ = QCoreApplication::installTranslator(&tr_);
    else if (!installed_) {
        // no translator: still notify C++ caches (LanguageChange is only posted by install/removeTranslator)
        QEvent ev(QEvent::LanguageChange);
        QCoreApplication::sendEvent(qApp, &ev);
    }
    if (engine_) engine_->retranslate();
}
void Lang::setLanguage(const QString& l) {
    if (l == lang_ && forced_.isEmpty()) return;
    forced_.clear();
    lang_ = l; QSettings().setValue(QStringLiteral("ui/language"), l);
    install();
    emit languageChanged();
}
void Lang::forceLanguage(const QString& l) {
    if (!supported().contains(l)) { qWarning("lang: unsupported --lang=%s", qPrintable(l)); return; }
    forced_ = l; install(); emit languageChanged();
}
