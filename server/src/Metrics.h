// Process metrics rendered in Prometheus text exposition format 0.0.4.
#pragma once
#include <QByteArray>
#include <QString>
#include <array>
#include <map>

namespace bcs {

struct Histogram {
    static constexpr std::array<double, 8> kBounds{0.0005, 0.001, 0.002, 0.004, 0.008, 0.016, 0.033, 0.1};
    std::array<quint64, kBounds.size()> buckets{};
    quint64 count = 0;
    double sum = 0;
    void observe(double seconds);
    void render(QByteArray& out, const char* name, const char* help) const;
};

struct Metrics {
    quint64 connectionsTotal = 0, connectionsRejected = 0, messagesIn = 0, messagesOut = 0;
    quint64 rateLimited = 0, badMessages = 0, matchesStarted = 0, matchesFinished = 0;
    quint64 ticks = 0, tickSlips = 0, inputsLate = 0, inputsRejected = 0, upstreamErrors = 0;
    quint64 replayVerifications = 0, replayRejected = 0;
    quint64 p2pVerified = 0, p2pRejected = 0, p2pUnverifiable = 0;
    Histogram tickSeconds;       // per-tick simulation time
    Histogram tickLagSeconds;    // how late a tick ran relative to its schedule
    Histogram upstreamSeconds;   // backend request latency
};

QByteArray renderGauge(const char* name, const char* help, double v);
QByteArray renderCounter(const char* name, const char* help, double v);

}  // namespace bcs
