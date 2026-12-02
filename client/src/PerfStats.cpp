#include "PerfStats.h"
#include <QDebug>
#include <QFile>
#include <algorithm>

static constexpr size_t kRing = 600;

PerfStats::PerfStats(QObject* p) : QObject(p) { clock_.start(); frames_.reserve(kRing); input_.reserve(kRing); }
PerfStats* PerfStats::instance() { static PerfStats* s = new PerfStats; return s; }
PerfStats* PerfStats::create(QQmlEngine*, QJSEngine*) {
    PerfStats* s = instance();
    QJSEngine::setObjectOwnership(s, QJSEngine::CppOwnership);
    return s;
}
void PerfStats::pct(std::vector<double> v, double& p50, double& p99) {
    if (v.empty()) { p50 = p99 = 0; return; }
    std::sort(v.begin(), v.end());
    p50 = v[v.size() / 2];
    p99 = v[std::min(v.size() - 1, size_t(double(v.size()) * 0.99))];
}
void PerfStats::frameSwapped() {
    const qint64 now = clock_.nsecsElapsed();
    if (lastFrameNs_ >= 0) {
        const double ms = double(now - lastFrameNs_) / 1e6;
        if (frames_.size() < kRing) frames_.push_back(ms); else frames_[fi_++ % kRing] = ms;
        if (!pendingFirstUse_.isEmpty()) {
            const QString what = pendingFirstUse_.join(QStringLiteral("+"));
            const QString line = QStringLiteral("%1 first use: %2 ms%3").arg(what).arg(ms, 0, 'f', 1).arg(ms > kHitchMs ? QStringLiteral(" (hitch)") : QString());
            qInfo().noquote() << "perf: first use" << what << QString::number(ms, 'f', 1) << "ms" << (ms > kHitchMs ? "HITCH" : "ok");
            hitches_.prepend(line);
            while (hitches_.size() > 6) hitches_.removeLast();
            pendingFirstUse_.clear();
        }
    }
    if (awaitingSwapNs_ >= 0) {   // first swap after the consuming simulation step
        const double ms = double(now - awaitingSwapNs_) / 1e6;
        if (screen_.size() < kRing) screen_.push_back(ms); else screen_[si_++ % kRing] = ms;
        awaitingSwapNs_ = -1;
    }
    lastFrameNs_ = now;
    if (++sinceUpdate_ >= 30) {   // refresh percentiles twice a second, not per frame
        sinceUpdate_ = 0;
        pct(frames_, fp50_, fp99_);
        pct(input_, ip50_, ip99_);
        pct(screen_, sp50_, sp99_);
        static const QString logPath = qEnvironmentVariable("BC_PERF_LOG");   // measurement runs only: file path
        if (!logPath.isEmpty()) {
            QFile f(logPath);
            if (f.open(QIODevice::Append | QIODevice::Text))
                f.write(QStringLiteral("frame p50 %1 p99 %2 ms n=%3 hitches=%4\n").arg(fp50_, 0, 'f', 2).arg(fp99_, 0, 'f', 2)
                            .arg(frames_.size()).arg(hitches_.size()).toUtf8());
        }
        emit updated();
    }
}
void PerfStats::inputEvent() { if (pendingInputNs_ < 0) pendingInputNs_ = clock_.nsecsElapsed(); }
void PerfStats::inputConsumed() {
    if (pendingInputNs_ < 0) return;
    const double ms = double(clock_.nsecsElapsed() - pendingInputNs_) / 1e6;
    if (awaitingSwapNs_ < 0) awaitingSwapNs_ = pendingInputNs_;
    pendingInputNs_ = -1;
    if (input_.size() < kRing) input_.push_back(ms); else input_[ii_++ % kRing] = ms;
}
void PerfStats::markFirstUse(const QString& what) {
    if (firstUsesSeen_.contains(what)) return;
    firstUsesSeen_ << what; pendingFirstUse_ << what;
}
void PerfStats::reset() { frames_.clear(); input_.clear(); screen_.clear(); fi_ = ii_ = si_ = 0; awaitingSwapNs_ = -1; hitches_.clear(); emit updated(); }
