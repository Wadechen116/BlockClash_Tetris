#include "Feedback.h"
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QSoundEffect>
#include <QStandardPaths>
#include <QtEndian>
#include <cmath>
#ifdef Q_OS_ANDROID
#include <QJniObject>
#include <QtCore/qnativeinterface.h>
#endif

namespace {
struct Note { double freq; double ms; int wave; };   // wave 0 sine, 1 square, 2 noise
QVector<Note> recipe(const QString& n) {
    if (n == "move") return {{620, 18, 1}};
    if (n == "rotate") return {{880, 25, 0}};
    if (n == "hold") return {{520, 40, 0}, {700, 40, 0}};
    if (n == "harddrop") return {{140, 60, 2}};
    if (n == "lock") return {{220, 45, 1}};
    if (n == "clear") return {{660, 60, 0}, {880, 90, 0}};
    if (n == "clear4") return {{523, 70, 0}, {659, 70, 0}, {784, 70, 0}, {1047, 160, 0}};
    if (n == "garbage") return {{110, 120, 1}};
    if (n == "win") return {{523, 120, 0}, {659, 120, 0}, {784, 120, 0}, {1047, 300, 0}};
    if (n == "lose") return {{392, 160, 0}, {330, 160, 0}, {262, 340, 0}};
    if (n == "ui") return {{1000, 20, 0}};
    return {};
}
}  // namespace

QStringList Feedback::soundNames() {
    return {"move", "rotate", "hold", "harddrop", "lock", "clear", "clear4", "garbage", "win", "lose", "ui"};
}

QByteArray Feedback::synthesize(const QString& name) {
    constexpr int rate = 44100;
    QVector<qint16> pcm;
    quint32 noise = 0x1234567u;
    for (const Note& nt : recipe(name)) {
        const int n = int(rate * nt.ms / 1000.0);
        for (int i = 0; i < n; ++i) {
            const double t = double(i) / rate;
            const double env = std::min(1.0, i / 200.0) * std::exp(-3.0 * i / n);   // click-free attack, decay
            double v;
            if (nt.wave == 0) v = std::sin(2 * M_PI * nt.freq * t);
            else if (nt.wave == 1) v = std::sin(2 * M_PI * nt.freq * t) >= 0 ? 0.6 : -0.6;
            else { noise = noise * 1664525u + 1013904223u; v = (int(noise >> 16) % 2000 - 1000) / 1000.0; }
            pcm.append(qint16(v * env * 0.5 * 32767));
        }
    }
    QByteArray out;
    auto u32 = [&](quint32 v) { char b[4]; qToLittleEndian(v, b); out.append(b, 4); };
    auto u16 = [&](quint16 v) { char b[2]; qToLittleEndian(v, b); out.append(b, 2); };
    const quint32 dataBytes = quint32(pcm.size() * 2);
    out.append("RIFF"); u32(36 + dataBytes); out.append("WAVE");
    out.append("fmt "); u32(16); u16(1); u16(1); u32(rate); u32(rate * 2); u16(2); u16(16);
    out.append("data"); u32(dataBytes);
    for (qint16 s : pcm) u16(quint16(s));
    return out;
}

Feedback::Feedback(QObject* parent) : QObject(parent) {
    QSettings s;
    sound_ = s.value(QStringLiteral("fx/sound"), true).toBool();
    volume_ = qBound(0, s.value(QStringLiteral("fx/volume"), 70).toInt(), 100);
    haptics_ = s.value(QStringLiteral("fx/haptics"), true).toBool();
}
Feedback::~Feedback() = default;

QUrl Feedback::sourceFor(const QString& name) {
    const QString asset = QCoreApplication::applicationDirPath() + QStringLiteral("/sounds/") + name + QStringLiteral(".wav");
    if (QFile::exists(asset)) return QUrl::fromLocalFile(asset);
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/sfx");
    const QString path = dir + QStringLiteral("/gen1_") + name + QStringLiteral(".wav");
    if (!QFile::exists(path)) {
        QDir().mkpath(dir);
        QFile f(path + QStringLiteral(".tmp"));
        if (!f.open(QIODevice::WriteOnly) || f.write(synthesize(name)) <= 0) return {};
        f.close();
        QFile::remove(path);
        if (!f.rename(path)) return {};
    }
    return QUrl::fromLocalFile(path);
}

void Feedback::play(const QString& name) {
    if (!sound_ || volume_ == 0 || !soundNames().contains(name)) return;
    QSoundEffect* e = fx_.value(name);
    if (!e) {
        const QUrl src = sourceFor(name);
        if (src.isEmpty()) return;   // silent fallback
        e = new QSoundEffect(this);
        e->setSource(src);
        fx_.insert(name, e);
    }
    e->setVolume(volume_ / 100.0f);
    e->play();
    ++played_;
    emit played(name);
}

bool Feedback::hapticsAvailable() const {
#ifdef Q_OS_ANDROID
    return true;
#else
    return false;
#endif
}

void Feedback::vibrate(int ms) {
    if (!haptics_ || ms <= 0) return;
#ifdef Q_OS_ANDROID
    QJniObject ctx = QNativeInterface::QAndroidApplication::context();
    if (!ctx.isValid()) return;
    QJniObject vib = ctx.callObjectMethod("getSystemService", "(Ljava/lang/String;)Ljava/lang/Object;",
                                          QJniObject::fromString(QStringLiteral("vibrator")).object<jstring>());
    if (vib.isValid()) vib.callMethod<void>("vibrate", "(J)V", jlong(qBound(1, ms, 500)));
#else
    Q_UNUSED(ms);
#endif
}

void Feedback::setSoundEnabled(bool b) { if (b == sound_) return; sound_ = b; QSettings().setValue(QStringLiteral("fx/sound"), b); emit settingsChanged(); }
void Feedback::setVolume(int v) { v = qBound(0, v, 100); if (v == volume_) return; volume_ = v; QSettings().setValue(QStringLiteral("fx/volume"), v); emit settingsChanged(); }
void Feedback::setHapticsEnabled(bool b) { if (b == haptics_) return; haptics_ = b; QSettings().setValue(QStringLiteral("fx/haptics"), b); emit settingsChanged(); }
