#pragma once
#include <QHash>
#include <QObject>
#include <QUrl>
#include <QtQml/qqmlregistration.h>
class QSoundEffect;

// Sound effects + haptics hooks.
// Sounds: an asset slot <appDir>/sounds/<name>.wav overrides the built-in tone; built-in tones are
// original, synthesized at first run (sine/square envelopes) into the app data dir. If audio
// output is unavailable, play() is a silent no-op.
// Haptics: Android Vibrator via JNI (needs android.permission.VIBRATE in the manifest); no-op elsewhere.
class Feedback : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(bool soundEnabled READ soundEnabled WRITE setSoundEnabled NOTIFY settingsChanged)
    Q_PROPERTY(int volume READ volume WRITE setVolume NOTIFY settingsChanged)            // 0..100
    Q_PROPERTY(bool hapticsEnabled READ hapticsEnabled WRITE setHapticsEnabled NOTIFY settingsChanged)
    Q_PROPERTY(bool hapticsAvailable READ hapticsAvailable CONSTANT)
    Q_PROPERTY(int playedCount READ playedCount NOTIFY played)
public:
    explicit Feedback(QObject* parent = nullptr);
    ~Feedback() override;
    static QStringList soundNames();
    static QByteArray synthesize(const QString& name);   // WAV bytes (public for tests)

    Q_INVOKABLE void play(const QString& name);
    Q_INVOKABLE void vibrate(int ms);
    bool soundEnabled() const { return sound_; }
    void setSoundEnabled(bool b);
    int volume() const { return volume_; }
    void setVolume(int v);
    bool hapticsEnabled() const { return haptics_; }
    void setHapticsEnabled(bool b);
    bool hapticsAvailable() const;
    int playedCount() const { return played_; }
signals:
    void settingsChanged();
    void played(const QString& name);
private:
    QUrl sourceFor(const QString& name);
    QHash<QString, QSoundEffect*> fx_;
    bool sound_ = true, haptics_ = true;
    int volume_ = 70, played_ = 0;
};
