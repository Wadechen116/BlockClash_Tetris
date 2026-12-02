#include "PerfStats.h"
#include "AudioManager.h"
#include <QAudioOutput>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMediaPlayer>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QSoundEffect>
#include <QDeadlineTimer>
#include <QPointer>
#include <QThread>
#include <functional>
#ifdef Q_OS_WIN
#include <objbase.h>
#endif

#ifndef BC_SOURCE_ASSETS_DIR
#define BC_SOURCE_ASSETS_DIR ""
#endif

// I-32: owns every QSoundEffect and lives on AudioManager::sfxThread_. All methods run on that thread (queued from
// AudioManager), so QSoundEffect's QAudioSink::start (synchronous WASAPI device open inside Qt 6.5) never blocks the
// UI thread. No Q_OBJECT: calls arrive as functor metacalls.
class SfxEngine : public QObject {
public:
    std::function<void(const QString&, const QString&)> warn;   // posts to the UI thread
    struct Preload { QString id; QUrl url; int count; };
    void reset(const QList<Preload>& list) {
        for (auto& l : fx_) qDeleteAll(l);
        fx_.clear();
        for (QSoundEffect* e : std::as_const(loopFx_)) { e->stop(); delete e; }
        loopFx_.clear();
        for (const Preload& p : list) for (int k = 0; k < p.count; ++k) fx_[p.id] << make(p.id, p.url);
    }
    void play(const QString& id, const QUrl& url, float gain) {
        QList<QSoundEffect*>& pool = fx_[id];
        if (pool.isEmpty()) pool << make(id, url);
        QSoundEffect* e = pool.first();   // prefer an idle instance; else restart the first one
        for (QSoundEffect* c : pool) if (!c->isPlaying()) { e = c; break; }
        e->setVolume(gain);
        e->play();
    }
    void setLoop(const QString& id, const QUrl& url, bool on, float gain) {
        QSoundEffect*& e = loopFx_[id];
        if (!on) { if (e) e->stop(); else loopFx_.remove(id); return; }
        if (!e) { e = make(id, url); e->setLoopCount(QSoundEffect::Infinite); }
        e->setVolume(gain);
        e->play();   // QSoundEffect defers until loaded
    }
    void setLoopGain(const QString& id, float gain) { if (QSoundEffect* e = loopFx_.value(id)) e->setVolume(gain); }
    QStringList unsettled() const {
        QStringList out;
        auto check = [&](const QString& id, const QSoundEffect* e) {
            if (e->status() != QSoundEffect::Ready && e->status() != QSoundEffect::Error)
                out << QStringLiteral("%1=%2").arg(id).arg(int(e->status()));
        };
        for (auto it = fx_.cbegin(); it != fx_.cend(); ++it) for (const QSoundEffect* e : it.value()) check(it.key(), e);
        for (auto it = loopFx_.cbegin(); it != loopFx_.cend(); ++it) check(it.key(), it.value());
        return out;
    }
    AudioManager::LoopInfo loopInfo(const QString& id) const {
        AudioManager::LoopInfo i;
        if (const QSoundEffect* e = loopFx_.value(id)) {
            i.exists = true; i.instance = quintptr(e); i.loopCount = e->loopCount(); i.playing = e->isPlaying(); i.status = int(e->status());
        }
        return i;
    }
    int loopCount() const { return int(loopFx_.size()); }
private:
    QSoundEffect* make(const QString& id, const QUrl& src) {
        auto* e = new QSoundEffect(this);
        connect(e, &QSoundEffect::statusChanged, this, [this, id, e] {
            if (e->status() == QSoundEffect::Error && warn) warn(id, QStringLiteral("QSoundEffect decode error"));
        });
        e->setSource(src);
        return e;
    }
    QHash<QString, QList<QSoundEffect*>> fx_;   // preloaded; >1 instance for rapid repeats so a retrigger never cuts the previous hit
    QHash<QString, QSoundEffect*> loopFx_;      // one dedicated instance per looping id (created on first start)
};

AudioManager::AudioManager(QObject* parent) : QObject(parent) {
    sfxThread_ = new QThread;
    sfxThread_->setObjectName(QStringLiteral("BlockClash-Sfx"));
#ifdef Q_OS_WIN
    // QAudioSink talks to WASAPI (COM) from this thread; Qt's QWindowsResampler requires an STA (it warns and
    // fails on an MTA thread). The QThread event loop pumps Windows messages, as an STA needs.
    connect(sfxThread_, &QThread::started, sfxThread_, [] { CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED); }, Qt::DirectConnection);
    connect(sfxThread_, &QThread::finished, sfxThread_, [] { CoUninitialize(); }, Qt::DirectConnection);
#endif
    engine_ = new SfxEngine;
    QPointer<AudioManager> self(this);
    engine_->warn = [self](const QString& id, const QString& why) {
        if (self) QMetaObject::invokeMethod(self.data(), [self, id, why] { if (self) self->warnOnce(id, why); }, Qt::QueuedConnection);
    };
    engine_->moveToThread(sfxThread_);
    sfxThread_->start();
    QSettings s;
    master_ = qBound(0, s.value("audio/master", 80).toInt(), 100);
    music_ = qBound(0, s.value("audio/music", 60).toInt(), 100);
    sfx_ = qBound(0, s.value("audio/sfx", 80).toInt(), 100);
    ui_ = qBound(0, s.value("audio/ui", 70).toInt(), 100);
    for (int i = 0; i < 3; ++i) {
        out_[i] = new QAudioOutput(this);
        layer_[i] = new QMediaPlayer(this);
        layer_[i]->setAudioOutput(out_[i]);
        connect(layer_[i], &QMediaPlayer::errorOccurred, this, [this, i](QMediaPlayer::Error, const QString& e) {
            warnOnce(QStringLiteral("music-layer-%1").arg(i), e);
        });
    }
    fade_.setInterval(50);
    connect(&fade_, &QTimer::timeout, this, [this] {
        shownIntensity_ += (intensity_ - shownIntensity_) * 0.12;   // ~1 s crossfade
        if (duckMs_ > 0) {
            const double t = duckClock_.elapsed() / double(duckMs_);
            duckGain_ = t >= 1 ? 1.0 : 0.45 + 0.55 * t;
            if (t >= 1) duckMs_ = 0;
        }
        applyMusicVolumes();
    });
    fade_.start();
    reload();
}
AudioManager::~AudioManager() {
    // Let every requested sample load finish (bounded) so Qt's sample-cache loading thread is idle before the
    // effects go away and before the process can exit (I-32: ~QSampleCache deadlocks on a still-running loader).
    if (!settle(3000)) qWarning("AudioManager: sample loads still pending at shutdown: %s", qPrintable(unsettledForTest().join(',')));
    SfxEngine* e = engine_;
    engine_ = nullptr;
    QMetaObject::invokeMethod(e, [e] { delete e; QThread::currentThread()->quit(); }, Qt::QueuedConnection);
    if (sfxThread_->wait(QDeadlineTimer(3000))) delete sfxThread_;
    else qWarning("AudioManager: sfx thread did not stop within 3 s (audio device call blocked); leaving it detached");
}

bool AudioManager::settle(int timeoutMs) {
    const QDeadlineTimer dl(timeoutMs);
    for (;;) {
        if (unsettledForTest().isEmpty()) return true;
        if (dl.hasExpired()) return false;
        QThread::msleep(5);
    }
}
QStringList AudioManager::unsettledForTest() const {
    QStringList out;
    if (engine_) QMetaObject::invokeMethod(engine_, [this] { return engine_->unsettled(); }, Qt::BlockingQueuedConnection, &out);
    return out;
}
AudioManager::LoopInfo AudioManager::loopInstanceForTest(const QString& id) const {
    LoopInfo i;
    if (engine_) QMetaObject::invokeMethod(engine_, [this, id] { return engine_->loopInfo(id); }, Qt::BlockingQueuedConnection, &i);
    return i;
}
int AudioManager::loopInstanceCountForTest() const {
    int n = 0;
    if (engine_) QMetaObject::invokeMethod(engine_, [this] { return engine_->loopCount(); }, Qt::BlockingQueuedConnection, &n);
    return n;
}

QHash<QString, QUrl> AudioManager::parseManifest(const QByteArray& json, const QString& baseDir, QStringList* problems, QSet<QString>* loopIds) {
    QHash<QString, QUrl> out;
    const QJsonDocument d = QJsonDocument::fromJson(json);
    auto add = [&](const QString& id, const QString& file) {
        if (id.isEmpty() || file.isEmpty() || file.contains(QLatin1String(".."))) { if (problems) *problems << id; return; }
        const QString path = QDir(baseDir).filePath(file);
        if (!QFileInfo::exists(path)) { if (problems) *problems << id; return; }
        out.insert(id, QUrl::fromLocalFile(path));
    };
    auto fromValue = [&](const QString& id, const QJsonValue& v) {
        if (v.isString()) add(id, v.toString());
        else if (v.isObject()) {
            add(id, v.toObject().value("file").toString(v.toObject().value("path").toString()));
            if (loopIds && !id.startsWith(QLatin1String("music.")) && v.toObject().value("loop").toBool() && out.contains(id)) loopIds->insert(id);
        }
        else if (problems) *problems << id;
    };
    QJsonValue root = d.isObject() ? QJsonValue(d.object()) : QJsonValue(d.array());
    if (d.isObject()) {   // {"sounds": {...}} | {"assets": [...]} | {id: file}
        const QJsonObject o = d.object();
        for (const char* k : {"sounds", "assets", "entries", "items"}) if (o.contains(QLatin1String(k))) root = o.value(QLatin1String(k));
    }
    if (root.isObject()) { const QJsonObject o = root.toObject(); for (auto it = o.begin(); it != o.end(); ++it) if (it.key().contains('.')) fromValue(it.key(), it.value()); }
    else if (root.isArray()) for (const auto& v : root.toArray()) { const QJsonObject o = v.toObject(); fromValue(o.value("id").toString(), o); }
    return out;
}

void AudioManager::reload() {
    QStringList dirs;
    if (qEnvironmentVariableIsSet("BLOCKCLASH_ASSETS")) dirs << qEnvironmentVariable("BLOCKCLASH_ASSETS") + QStringLiteral("/audio");
    dirs << QCoreApplication::applicationDirPath() + QStringLiteral("/assets/audio");
    if (QByteArray(BC_SOURCE_ASSETS_DIR).size()) dirs << QString::fromUtf8(BC_SOURCE_ASSETS_DIR) + QStringLiteral("/audio");
    files_.clear(); missing_.clear(); manifestPath_.clear(); loopIds_.clear();
    QList<SfxEngine::Preload> preload;
    for (const QString& d : dirs) {
        QFile f(d + QStringLiteral("/manifest.json"));
        if (!f.open(QIODevice::ReadOnly)) continue;
        QStringList problems;
        files_ = parseManifest(f.read(4 * 1024 * 1024), d, &problems, &loopIds_);
        manifestPath_ = f.fileName();
        for (const auto& p : problems) warnOnce(p, QStringLiteral("missing or invalid entry in manifest"));
        break;
    }
    if (manifestPath_.isEmpty()) qWarning("AudioManager: no assets/audio/manifest.json found; audio is silent");
    // variant groups + preload every short effect so the first play has no decode latency
    variants_.clear();
    static const QRegularExpression varRe(QStringLiteral("^(.*)[._-](?:v)?(\\d+)$"));
    for (auto it = files_.cbegin(); it != files_.cend(); ++it) {
        const auto m = varRe.match(it.key());
        const QString base = m.hasMatch() ? m.captured(1) : QString();
        if (!base.isEmpty() && base.startsWith(QLatin1String("sfx.")) ) variants_[base] << it.key();
        if (!it.key().startsWith(QLatin1String("music.")) && !loopIds_.contains(it.key())) {
            // QSoundEffect (Qt 6) decodes only PCM WAV; the manifest points sfx/ui at .wav (Ogg would be silent)
            if (!it.value().toLocalFile().endsWith(QLatin1String(".wav"), Qt::CaseInsensitive))
                warnOnce(it.key(), QStringLiteral("not a .wav file; QSoundEffect cannot decode it"));
            static const QRegularExpression rapid(QStringLiteral("^(sfx\\.(lock.*|move|rotate|softdrop|land|harddrop)|ui\\.(hover|click))$"));
            const int n = rapid.match(it.key()).hasMatch() ? 3 : 1;   // samples are shared via Qt's sample cache, so extra instances cost no PCM memory
            preload << SfxEngine::Preload{it.key(), it.value(), n};
        }
    }
    for (auto it = variants_.begin(); it != variants_.end(); ++it) if (files_.contains(it.key())) it.value() << it.key();
    QMetaObject::invokeMethod(engine_, [e = engine_, preload] { e->reset(preload); }, Qt::QueuedConnection);
    emit manifestChanged();
    const QSet<QString> wanted = loopsOn_;   // restart loops that were on before the reload
    loopsOn_.clear();
    for (const QString& id : wanted) setLooping(id, true);
}

void AudioManager::setLooping(const QString& id, bool on) {
    if (on == loopsOn_.contains(id)) return;   // idempotent: never a second instance
    if (!on) {
        loopsOn_.remove(id);
        QMetaObject::invokeMethod(engine_, [e = engine_, id] { e->setLoop(id, QUrl(), false, 0); }, Qt::QueuedConnection);
        emit loopsChanged();
        return;
    }
    if (!loopIds_.contains(id)) { warnOnce(id, files_.contains(id) ? QStringLiteral("not a looping id") : QStringLiteral("not in manifest")); return; }
    loopsOn_.insert(id);
    const QUrl url = files_.value(id);
    const float g = float(busGain(id));
    QMetaObject::invokeMethod(engine_, [e = engine_, id, url, g] { e->setLoop(id, url, true, g); }, Qt::QueuedConnection);
    emit loopsChanged();
}
bool AudioManager::isLooping(const QString& id) const { return loopsOn_.contains(id); }

void AudioManager::warnOnce(const QString& id, const QString& why) {
    if (missing_.contains(id)) return;
    missing_.insert(id);
    qWarning("AudioManager: %s: %s (silent)", qPrintable(id), qPrintable(why));
}

double AudioManager::busGain(const QString& id) const {
    const double m = master_ / 100.0;
    if (id.startsWith(QLatin1String("ui."))) return m * ui_ / 100.0;
    if (id.startsWith(QLatin1String("music."))) return m * music_ / 100.0;
    return m * sfx_ / 100.0;
}

void AudioManager::play(const QString& id) {
    if (id.startsWith(QLatin1String("sfx."))) PerfStats::instance()->markFirstUse(QStringLiteral("audio:") + id.section(QLatin1Char('.'), 0, 1));
    if (id.startsWith(QLatin1String("music."))) {   // stinger
        if (!files_.contains(id)) { warnOnce(id, QStringLiteral("not in manifest")); return; }
        layer_[0]->stop(); layer_[1]->stop();
        startLayer(2, id, false);
        return;
    }
    if (loopIds_.contains(id)) { warnOnce(id, QStringLiteral("looping id played as one-shot; use setLooping")); return; }
    const double g = busGain(id);
    if (g <= 0) return;
    // random variant: "sfx.lock" also matches "sfx.lock.2" / "sfx.lock_3" style ids from the manifest
    const QStringList vars = variants_.value(id);
    const QString pick = vars.isEmpty() ? id : vars.at(int(QRandomGenerator::global()->bounded(vars.size())));
    auto it = files_.constFind(pick);
    if (it == files_.constEnd()) { warnOnce(id, QStringLiteral("not in manifest")); return; }
    const QUrl url = it.value();
    QMetaObject::invokeMethod(engine_, [e = engine_, pick, url, g] { e->play(pick, url, float(g)); }, Qt::QueuedConnection);
    if (id == QLatin1String("sfx.clear4") || id == QLatin1String("sfx.pc") || id == QLatin1String("sfx.tspin")) duck(700);
}

void AudioManager::startLayer(int i, const QString& id, bool loop) {
    auto it = files_.constFind(id);
    if (it == files_.constEnd()) { warnOnce(id, QStringLiteral("not in manifest")); layer_[i]->stop(); return; }
    if (layer_[i]->source() != it.value()) layer_[i]->setSource(it.value());
    layer_[i]->setLoops(loop ? QMediaPlayer::Infinite : 1);
    layer_[i]->setPosition(0);
    layer_[i]->play();
    applyMusicVolumes();
}
void AudioManager::playMenuMusic() { layer_[1]->stop(); layer_[2]->stop(); intensity_ = shownIntensity_ = 0; startLayer(0, QStringLiteral("music.menu"), true); }
void AudioManager::playGameMusic() {
    layer_[2]->stop(); intensity_ = shownIntensity_ = 0;
    startLayer(0, QStringLiteral("music.game.calm"), true);
    startLayer(1, QStringLiteral("music.game.intense"), true);   // layers start together so they stay aligned
}
void AudioManager::stopMusic() { for (auto* l : layer_) l->stop(); }
void AudioManager::duck(int ms) { duckMs_ = qBound(100, ms, 5000); duckClock_.start(); duckGain_ = 0.45; applyMusicVolumes(); }
void AudioManager::applyMusicVolumes() {
    const double g = master_ / 100.0 * music_ / 100.0 * duckGain_;
    const double t = qBound(0.0, shownIntensity_, 1.0);
    out_[0]->setVolume(float(g * std::cos(t * M_PI / 2)));   // equal-power crossfade
    out_[1]->setVolume(float(g * std::sin(t * M_PI / 2)));
    out_[2]->setVolume(float(g));
}
void AudioManager::syncLoopGains() {
    for (const QString& id : std::as_const(loopsOn_)) {
        const float g = float(busGain(id));
        QMetaObject::invokeMethod(engine_, [e = engine_, id, g] { e->setLoopGain(id, g); }, Qt::QueuedConnection);
    }
}
void AudioManager::setIntensity(double v) { v = qBound(0.0, v, 1.0); if (qFuzzyCompare(v + 1, intensity_ + 1)) return; intensity_ = v; emit intensityChanged(); }
#define BUS_SETTER(name, member, key) \
    void AudioManager::name(int v) { v = qBound(0, v, 100); if (v == member) return; member = v; QSettings().setValue(key, v); applyMusicVolumes(); syncLoopGains(); emit volumesChanged(); }
BUS_SETTER(setMaster, master_, "audio/master")
BUS_SETTER(setMusic, music_, "audio/music")
BUS_SETTER(setSfx, sfx_, "audio/sfx")
BUS_SETTER(setUi, ui_, "audio/ui")
