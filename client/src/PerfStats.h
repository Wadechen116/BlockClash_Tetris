#pragma once
#include <QElapsedTimer>
#include <QObject>
#include <QStringList>
#include <QtQml/qqmlregistration.h>
#include <QQmlEngine>
#include <vector>

// Measurement evidence (debug overlay): frame time p50/p99 from real frameSwapped intervals,
// input->simulation latency (key event -> first simulation step that consumes it), input->screen
// (key event -> first frameSwapped after that step; buffer swap, not photons/physical display),
// and first-use hitches (a frame > kHitchMs right after a marked first use of particles/shader/audio).
class PerfStats : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(double frameP50 READ frameP50 NOTIFY updated)
    Q_PROPERTY(double frameP99 READ frameP99 NOTIFY updated)
    Q_PROPERTY(double inputP50 READ inputP50 NOTIFY updated)
    Q_PROPERTY(double inputP99 READ inputP99 NOTIFY updated)
    Q_PROPERTY(int inputSamples READ inputSamples NOTIFY updated)
    Q_PROPERTY(double screenP50 READ screenP50 NOTIFY updated)
    Q_PROPERTY(double screenP99 READ screenP99 NOTIFY updated)
    Q_PROPERTY(int screenSamples READ screenSamples NOTIFY updated)
    Q_PROPERTY(QStringList hitches READ hitches NOTIFY updated)
public:
    static PerfStats* instance();
    static PerfStats* create(QQmlEngine*, QJSEngine*);
    static constexpr double kHitchMs = 25.0;

    void frameSwapped();                         // call from QQuickWindow::frameSwapped
    void inputEvent();                           // key/touch press accepted
    void inputConsumed();                        // first simulation step after an input event
    Q_INVOKABLE void markFirstUse(const QString& what);   // logs the next frame time as that feature's first-use cost
    Q_INVOKABLE void reset();

    double frameP50() const { return fp50_; }
    double frameP99() const { return fp99_; }
    double inputP50() const { return ip50_; }
    double inputP99() const { return ip99_; }
    int inputSamples() const { return int(input_.size()); }
    double screenP50() const { return sp50_; }
    double screenP99() const { return sp99_; }
    int screenSamples() const { return int(screen_.size()); }
    QStringList hitches() const { return hitches_; }
signals:
    void updated();
private:
    explicit PerfStats(QObject* p = nullptr);
    static void pct(std::vector<double> v, double& p50, double& p99);
    QElapsedTimer clock_;
    qint64 lastFrameNs_ = -1, pendingInputNs_ = -1, awaitingSwapNs_ = -1;
    std::vector<double> frames_, input_, screen_;   // ring buffers (ms)
    size_t fi_ = 0, ii_ = 0, si_ = 0;
    double fp50_ = 0, fp99_ = 0, ip50_ = 0, ip99_ = 0, sp50_ = 0, sp99_ = 0;
    QStringList pendingFirstUse_, firstUsesSeen_, hitches_;
    int sinceUpdate_ = 0;
};
