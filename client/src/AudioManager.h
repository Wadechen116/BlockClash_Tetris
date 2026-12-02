#pragma once
#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
class QSoundEffect;
class QMediaPlayer;
class QThread;
class SfxEngine;
class QAudioOutput;

// Audio by id from assets/audio/manifest.json (produced by the audio pipeline; read-only here).
// Buses: master / music / sfx / ui (0..100, persisted). SFX use QSoundEffect (low latency),
// music uses two QMediaPlayer layers (calm / intense) crossfaded by intensity (stack height / danger).
// Ducking lowers music briefly on big events. A missing manifest entry or file is silent and logged
// once; it never crashes.
// I-32: every QSoundEffect lives on a dedicated worker thread (SfxEngine), so opening the audio endpoint
// (QAudioSink::start -> IMMDevice::Activate / IAudioClient::Initialize, synchronous inside Qt) never runs on the
// UI thread; the UI thread only posts requests. The destructor lets pending sample loads settle (bounded) before the
// process can exit: Qt 6.5's QSampleCache deadlocks in its static destructor if its loading thread is still running.
class AudioManager : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int master READ master WRITE setMaster NOTIFY volumesChanged)
    Q_PROPERTY(int music READ music WRITE setMusic NOTIFY volumesChanged)
    Q_PROPERTY(int sfx READ sfx WRITE setSfx NOTIFY volumesChanged)
    Q_PROPERTY(int ui READ ui WRITE setUi NOTIFY volumesChanged)
    Q_PROPERTY(double intensity READ intensity WRITE setIntensity NOTIFY intensityChanged)
    Q_PROPERTY(QString manifestPath READ manifestPath NOTIFY manifestChanged)
    Q_PROPERTY(int loadedIds READ loadedIds NOTIFY manifestChanged)
    Q_PROPERTY(QStringList missing READ missing NOTIFY manifestChanged)
    // looping sfx.danger (manifest loop:true): bind to GameSession.dangerLoop; one instance, never duplicated
    Q_PROPERTY(bool dangerLoop READ dangerLoop WRITE setDangerLoop NOTIFY loopsChanged)
public:
    explicit AudioManager(QObject* parent = nullptr);
    ~AudioManager() override;

    Q_INVOKABLE void play(const QString& id);          // sfx.* / ui.* / music.* (stingers)
    Q_INVOKABLE void playMenuMusic();
    Q_INVOKABLE void playGameMusic();                  // calm + intense layers
    Q_INVOKABLE void stopMusic();
    Q_INVOKABLE void duck(int ms = 600);
    Q_INVOKABLE void reload();
    Q_INVOKABLE bool has(const QString& id) const { return files_.contains(id); }
    // Looping sfx/ui ids (manifest "loop": true) are started/stopped only here; play() ignores them so an
    // event-driven play can never stack endless copies. Idempotent: on twice = one instance.
    Q_INVOKABLE void setLooping(const QString& id, bool on);
    bool isLooping(const QString& id) const;
    bool isLoopId(const QString& id) const { return loopIds_.contains(id); }
    bool dangerLoop() const { return isLooping(QStringLiteral("sfx.danger")); }
    void setDangerLoop(bool on) { setLooping(QStringLiteral("sfx.danger"), on); }
    // Test hooks: snapshot of the worker-owned looping instance (blocking round trip to the sfx thread).
    struct LoopInfo { bool exists = false; quintptr instance = 0; int loopCount = 0; bool playing = false; int status = 0; };
    LoopInfo loopInstanceForTest(const QString& id) const;
    int loopInstanceCountForTest() const;
    // Test hook: ids whose QSoundEffect status is not yet Ready/Error ("id=status"), empty when all settled.
    QStringList unsettledForTest() const;
    // Waits (bounded) until every sample load requested by this manager has settled; true when settled in time.
    bool settle(int timeoutMs);

    int master() const { return master_; }  void setMaster(int v);
    int music() const { return music_; }    void setMusic(int v);
    int sfx() const { return sfx_; }        void setSfx(int v);
    int ui() const { return ui_; }          void setUi(int v);
    double intensity() const { return intensity_; }
    void setIntensity(double v);
    QString manifestPath() const { return manifestPath_; }
    int loadedIds() const { return int(files_.size()); }
    QStringList missing() const { return QStringList(missing_.begin(), missing_.end()); }

    static QHash<QString, QUrl> parseManifest(const QByteArray& json, const QString& baseDir, QStringList* problems,
                                              QSet<QString>* loopIds = nullptr);   // public for tests
signals:
    void volumesChanged();
    void intensityChanged();
    void manifestChanged();
    void loopsChanged();
private:
    void warnOnce(const QString& id, const QString& why);
    void applyMusicVolumes();
    void syncLoopGains();                       // bus change -> worker-owned looping instances
    void startLayer(int i, const QString& id, bool loop);
    double busGain(const QString& id) const;
    QHash<QString, QUrl> files_;
    QHash<QString, QStringList> variants_;   // base id -> variant ids
    QSet<QString> missing_;
    QSet<QString> loopIds_;                     // sfx/ui ids with manifest "loop": true
    QSet<QString> loopsOn_;                     // ids currently requested on
    QString manifestPath_;
    QThread* sfxThread_ = nullptr;
    SfxEngine* engine_ = nullptr;               // lives on sfxThread_; touched only through queued calls
    QMediaPlayer* layer_[3] = {};      // 0 calm/menu, 1 intense, 2 stinger
    QAudioOutput* out_[3] = {};
    int master_ = 80, music_ = 60, sfx_ = 80, ui_ = 70;
    double intensity_ = 0, shownIntensity_ = 0, duckGain_ = 1.0;
    QTimer fade_;
    QElapsedTimer duckClock_; int duckMs_ = 0;
};
