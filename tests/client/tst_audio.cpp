// Audio asset tests: QSoundEffect in Qt 6 decodes only PCM WAV, so an Ogg sfx is silently dropped at runtime
// ("Error decoding source"). These checks keep every manifest sfx/ui entry a loadable WAV and every id the code emits present.
#include "AudioManager.h"
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSoundEffect>
#include <QtEndian>
#include <QtTest>
#include <QSignalSpy>

static const QString kAudio = QStringLiteral(BC_SOURCE_DIR "/assets/audio");

class TstAudio : public QObject {
    Q_OBJECT
    QJsonObject sounds_;
    QHash<QString, QUrl> files_;
    // id -> file for every top-level entry and every variant (variants may carry their own id)
    QList<QPair<QString, QString>> allFiles() const {
        QList<QPair<QString, QString>> out;
        for (auto it = sounds_.begin(); it != sounds_.end(); ++it) {
            const QJsonObject o = it.value().toObject();
            out << qMakePair(it.key(), o.value("file").toString());
            for (const auto& v : o.value("variants").toArray())
                out << qMakePair(it.key() + "/" + v.toObject().value("id").toString(), v.toObject().value("file").toString());
        }
        return out;
    }
private slots:
    void initTestCase() {
        QFile f(kAudio + "/manifest.json");
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray json = f.readAll();
        sounds_ = QJsonDocument::fromJson(json).object().value("sounds").toObject();
        QVERIFY(sounds_.size() > 40);
        QStringList problems;
        files_ = AudioManager::parseManifest(json, kAudio, &problems);
        QVERIFY2(problems.isEmpty(), qPrintable(problems.join(',')));
    }

    void sfxFilesArePcmWav() {
        int n = 0;
        for (const auto& [id, rel] : allFiles()) {
            if (id.startsWith("music.")) continue;
            QVERIFY2(rel.endsWith(".wav"), qPrintable(id + " -> " + rel));
            QFile f(kAudio + "/" + rel);
            QVERIFY2(f.open(QIODevice::ReadOnly), qPrintable(rel));
            const QByteArray h = f.read(4096);
            QVERIFY2(h.startsWith("RIFF") && h.mid(8, 4) == "WAVE", qPrintable(rel));
            // walk chunks: fmt must be PCM (1), 16-bit, 48 kHz, 1-2 channels; data must be non-empty and frame-aligned
            int pos = 12; bool fmt = false, data = false; quint16 ch = 0;
            while (pos + 8 <= h.size()) {
                const QByteArray tag = h.mid(pos, 4);
                const quint32 len = qFromLittleEndian<quint32>(h.constData() + pos + 4);
                if (tag == "fmt ") {
                    const char* p = h.constData() + pos + 8;
                    QCOMPARE(qFromLittleEndian<quint16>(p), quint16(1));
                    ch = qFromLittleEndian<quint16>(p + 2);
                    QVERIFY2(ch == 1 || ch == 2, qPrintable(rel));
                    QCOMPARE(qFromLittleEndian<quint32>(p + 4), quint32(48000));
                    QCOMPARE(qFromLittleEndian<quint16>(p + 14), quint16(16));
                    fmt = true;
                } else if (tag == "data") {
                    QVERIFY2(fmt && len > 0 && len % (2u * ch) == 0, qPrintable(rel));
                    QVERIFY2(qint64(pos + 8) + len <= f.size(), qPrintable(rel + " truncated"));
                    data = true; break;
                }
                pos += 8 + int(len + (len & 1));
            }
            QVERIFY2(fmt && data, qPrintable(rel));
            ++n;
        }
        QVERIFY(n >= 52);
    }

    void sfxReachReadyInQSoundEffect() {
        QList<QSoundEffect*> fx;
        QSet<QString> seen;
        for (auto it = files_.cbegin(); it != files_.cend(); ++it) {
            if (it.key().startsWith("music.") || seen.contains(it.value().toString())) continue;
            seen.insert(it.value().toString());
            auto* e = new QSoundEffect(this);
            e->setObjectName(it.key());
            e->setSource(it.value());
            fx << e;
        }
        // I-32: bounded; on timeout the message names every id still loading and its status. Ready/Error is decode
        // only (QSample), so this never depends on a free audio output device.
        auto pending = [&] {
            QStringList out;
            for (auto* e : fx) if (e->status() != QSoundEffect::Ready && e->status() != QSoundEffect::Error)
                out << QStringLiteral("%1(status=%2)").arg(e->objectName()).arg(int(e->status()));
            return out;
        };
        QTRY_VERIFY2_WITH_TIMEOUT(pending().isEmpty(), qPrintable("not settled: " + pending().join(',')), 30000);
        for (auto* e : fx) QVERIFY2(e->status() == QSoundEffect::Ready,
                                    qPrintable(e->objectName() + " status=" + QString::number(int(e->status())) + " " + e->source().toString()));
        qDeleteAll(fx);
    }

    void codeIdsExistInManifest() {
        // every literal "sfx.* / ui.* / music.*" id in client C++/QML; "%1" placeholders must match at least one id
        static const QRegularExpression lit(QStringLiteral("\"((?:sfx|ui|music)\\.[a-z0-9_.%]+)\""));
        QStringList checked, missing;
        for (const QString& dir : {QStringLiteral(BC_SOURCE_DIR "/client/src"), QStringLiteral(BC_SOURCE_DIR "/client/qml")}) {
            QDirIterator di(dir, {"*.cpp", "*.h", "*.qml", "*.js"}, QDir::Files, QDirIterator::Subdirectories);
            while (di.hasNext()) {
                QFile f(di.next());
                QVERIFY(f.open(QIODevice::ReadOnly));
                static const QRegularExpression comment(QStringLiteral("//[^\n]*"));
                const QString src = QString::fromUtf8(f.readAll()).remove(comment);   // ids in comments are examples, not uses
                for (auto m = lit.globalMatch(src); m.hasNext();) {
                    const QString id = m.next().captured(1);
                    if (id.endsWith('.')) continue;   // prefix test such as startsWith("sfx.")
                    checked << id;
                    if (id.contains('%')) {
                        const QRegularExpression re("^" + QRegularExpression::escape(id).replace("\\%1", "[a-z0-9_]+") + "$");
                        if (std::none_of(files_.keyBegin(), files_.keyEnd(), [&](const QString& k) { return re.match(k).hasMatch(); }))
                            missing << id;
                    } else if (!files_.contains(id)) missing << id;
                }
            }
        }
        QVERIFY(checked.size() >= 10);
        for (int i = 1; i <= 4; ++i) QVERIFY(files_.contains(QStringLiteral("sfx.clear%1").arg(i)));
        QVERIFY2(missing.isEmpty(), qPrintable(missing.join(',')));
    }

    // I-28: combo pitch ladder ids (GameSession::comboSoundId clamps to kComboSoundSteps = 8)
    void comboLadderInManifest() {
        for (int i = 1; i <= 8; ++i) QVERIFY2(files_.contains(QStringLiteral("sfx.combo%1").arg(i)), qPrintable(QString::number(i)));
        QVERIFY(!files_.contains(QStringLiteral("sfx.combo9")));   // ladder top is 8: raise kComboSoundSteps with the manifest
    }
    // I-28: sfx.danger (manifest loop:true) is a single looping instance controlled by setLooping/dangerLoop
    void dangerLoopSingleInstance() {
        qputenv("BLOCKCLASH_ASSETS", QByteArray(BC_SOURCE_DIR "/assets"));
        AudioManager am;
        QVERIFY(am.isLoopId("sfx.danger"));
        QVERIFY(!am.isLoopId("sfx.lock"));
        QVERIFY(!am.dangerLoop());
        QSignalSpy changed(&am, &AudioManager::loopsChanged);
        am.setDangerLoop(true); am.setDangerLoop(true); am.setLooping("sfx.danger", true);
        QCOMPARE(changed.count(), 1);
        QCOMPARE(am.loopInstanceCountForTest(), 1);
        AudioManager::LoopInfo e = am.loopInstanceForTest("sfx.danger");
        QVERIFY(e.exists); QCOMPARE(e.loopCount, int(QSoundEffect::Infinite));
        QVERIFY(am.dangerLoop());
        am.play("sfx.danger");   // one-shot play of a looping id is refused: still one instance
        QCOMPARE(am.loopInstanceCountForTest(), 1);
        // bounded; failure names the id and its last status (decode readiness, not device availability)
        QTRY_VERIFY2_WITH_TIMEOUT((e = am.loopInstanceForTest("sfx.danger")).status == QSoundEffect::Ready || e.status == QSoundEffect::Error,
                                  qPrintable("sfx.danger status=" + QString::number(e.status)), 10000);
        QCOMPARE(e.status, int(QSoundEffect::Ready));
        am.setDangerLoop(false);
        QVERIFY(!am.dangerLoop()); QVERIFY(!am.loopInstanceForTest("sfx.danger").playing);
        QCOMPARE(changed.count(), 2);
        am.setDangerLoop(true);
        QCOMPARE(am.loopInstanceForTest("sfx.danger").instance, e.instance);   // reused, not duplicated
        am.reload();                                         // a reload restarts loops that were on, still one instance
        QVERIFY(am.dangerLoop()); QCOMPARE(am.loopInstanceCountForTest(), 1);
        am.setLooping("sfx.lock", true);                     // non-looping id: ignored
        QVERIFY(!am.isLooping("sfx.lock")); QCOMPARE(am.loopInstanceCountForTest(), 1);
    }

    // I-32: destroying an AudioManager while its samples are still loading must settle the loads (bounded) first;
    // Qt 6.5's QSampleCache otherwise deadlocks in its static destructor at process exit when the loader thread is
    // still running (reproduced: hung process, main thread in ~QSampleCache -> QThread::wait -> sendPostedEvents).
    void destroyWhileLoadingSettles() {
        qputenv("BLOCKCLASH_ASSETS", QByteArray(BC_SOURCE_DIR "/assets"));
        for (int round = 0; round < 5; ++round) {
            QElapsedTimer t; t.start();
            {
                AudioManager am;
                am.reload(); am.setDangerLoop(true); am.play("sfx.lock");
            }   // destructor: settle(3000) + sfx thread stop
            QVERIFY2(t.elapsed() < 7000, qPrintable(QStringLiteral("round %1 took %2 ms").arg(round).arg(t.elapsed())));
        }
        AudioManager am;
        QVERIFY2(am.settle(10000), qPrintable("not settled: " + am.unsettledForTest().join(',')));
        QVERIFY(am.unsettledForTest().isEmpty());
    }

    void lockHasPreloadedVariants() {
        for (int i = 1; i <= 3; ++i) QVERIFY(files_.contains(QStringLiteral("sfx.lock_v%1").arg(i)));
    }
};

QTEST_MAIN(TstAudio)
#include "tst_audio.moc"
