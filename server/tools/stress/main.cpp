// blockclash-stress: opens N WebSocket connections, authenticates each (hello), then sends
// shop_list/ping requests at a fixed rate and reports round-trip latency percentiles.
// Usage: blockclash-stress --url ws://127.0.0.1:7650 --connections 1000 --duration 30 --rate 1 --ramp 200
//        [--queue N]  (N connections also enter the casual 1v1 queue and play until match_end)
#include <map>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimer>
#include <QWebSocket>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

namespace {
struct Stats {
    std::vector<double> connectMs, helloMs, rttMs;
    int connected = 0, authed = 0, failures = 0, errors = 0, matches = 0, matchEnds = 0, snaps = 0;
    std::map<QString, int> errorCodes;   // code[/msg] -> count
    qint64 sent = 0, received = 0;
};

double pct(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    const size_t i = std::min(v.size() - 1, static_cast<size_t>(p * static_cast<double>(v.size() - 1) + 0.5));
    return v[i];
}

class Client : public QObject {
public:
    Client(int idx, const QUrl& url, double rate, bool queue, Stats* st, QElapsedTimer* clock)
        : idx_(idx), url_(url), rate_(rate), queue_(queue), st_(st), clock_(clock) {
        connect(&ws_, &QWebSocket::connected, this, [this]() {
            ++st_->connected;
            t0_ = clock_->nsecsElapsed();
            st_->connectMs.push_back((t0_ - tOpen_) / 1e6);
            sendJson({{"t", "hello"}, {"name", QStringLiteral("Stress%1").arg(idx_)}, {"rid", "h"}});
        });
        connect(&ws_, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
            if (!failed_) { failed_ = true; ++st_->failures; }
        });
        connect(&ws_, &QWebSocket::textMessageReceived, this, [this](const QString& s) { onMsg(s); });
        timer_.setTimerType(Qt::CoarseTimer);
        connect(&timer_, &QTimer::timeout, this, [this]() {
            pending_[nextRid_ % 64] = clock_->nsecsElapsed();
            sendJson({{"t", (nextRid_ % 2) ? "ping" : "shop_list"}, {"rid", QString::number(nextRid_)}});
            ++nextRid_;
        });
        inputTimer_.setInterval(100);
        connect(&inputTimer_, &QTimer::timeout, this, [this]() {
            // alternate hard drop / release every 100 ms: the board fills and the match ends
            keys_ = keys_ ? 0 : 8;
            sendJson({{"t", "input"}, {"matchId", matchId_}, {"frame", frame_ + 6}, {"keys", keys_}});
            frame_ += 6;
        });
    }
    void open() { tOpen_ = clock_->nsecsElapsed(); ws_.open(url_); }
    void close() { ws_.close(); }

private:
    void sendJson(const QJsonObject& o) {
        ++st_->sent;
        ws_.sendTextMessage(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
    }
    void onMsg(const QString& s) {
        ++st_->received;
        const QJsonObject o = QJsonDocument::fromJson(s.toUtf8()).object();
        const QString t = o.value("t").toString();
        const QString rid = o.value("rid").toString();
        if (t == "welcome") {
            ++st_->authed;
            st_->helloMs.push_back((clock_->nsecsElapsed() - t0_) / 1e6);
            if (rate_ > 0) { timer_.start(static_cast<int>(1000.0 / rate_)); }
            if (queue_) sendJson({{"t", "queue"}, {"mode", "casual"}, {"teamSize", 1}});
        } else if (t == "error") {
            ++st_->errors;
            ++st_->errorCodes[o.value("code").toString() + QLatin1Char('/') + o.value("msg").toString()];
        } else if (t == "match_found") {
            ++st_->matches;
            matchId_ = o.value("matchId").toString();
            frame_ = o.value("frame").toInteger();
            inputTimer_.start();
        } else if (t == "snap") {
            ++st_->snaps;
            frame_ = std::max(frame_, o.value("frame").toInteger());
        } else if (t == "match_end") {
            ++st_->matchEnds;
            inputTimer_.stop();
        }
        if (!rid.isEmpty() && rid != "h" && (t == "pong" || t == "shop_catalog")) {
            bool ok = false;
            const int r = rid.toInt(&ok);
            if (ok) st_->rttMs.push_back((clock_->nsecsElapsed() - pending_[r % 64]) / 1e6);
        }
    }
    int idx_;
    QUrl url_;
    double rate_;
    bool queue_;
    Stats* st_;
    QElapsedTimer* clock_;
    QWebSocket ws_;
    QTimer timer_, inputTimer_;
    qint64 t0_ = 0, tOpen_ = 0, pending_[64] = {}, frame_ = 0;
    int nextRid_ = 0, keys_ = 0;
    bool failed_ = false;
    QString matchId_;
};
}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCommandLineParser p;
    p.addHelpOption();
    p.addOption({"url", "server url", "url", "ws://127.0.0.1:7650"});
    p.addOption({"connections", "number of connections", "n", "1000"});
    p.addOption({"duration", "seconds after ramp-up", "s", "30"});
    p.addOption({"rate", "requests per second per connection", "r", "1"});
    p.addOption({"ramp", "new connections per second", "n", "200"});
    p.addOption({"queue", "connections that also queue for 1v1 matches", "n", "0"});
    p.process(app);
    const int n = p.value("connections").toInt();
    const int ramp = std::max(1, p.value("ramp").toInt());
    const int queueN = p.value("queue").toInt();
    const double rate = p.value("rate").toDouble();
    const int duration = p.value("duration").toInt();
    Stats st;
    QElapsedTimer clock;
    clock.start();
    std::vector<std::unique_ptr<Client>> clients;
    for (int i = 0; i < n; ++i) clients.push_back(std::make_unique<Client>(i, QUrl(p.value("url")), rate, i < queueN, &st, &clock));
    int opened = 0;
    QTimer rampT;
    rampT.setInterval(50);
    QObject::connect(&rampT, &QTimer::timeout, [&]() {
        const int target = std::min(n, static_cast<int>(clock.elapsed() * ramp / 1000) + 1);
        while (opened < target) clients[static_cast<size_t>(opened++)]->open();
        if (opened >= n) rampT.stop();
    });
    rampT.start();
    const int totalMs = (n * 1000 / ramp) + duration * 1000;
    QTimer::singleShot(totalMs, [&]() {
        const double secs = clock.elapsed() / 1000.0;
        printf("STRESS connections=%d connected=%d authed=%d failures=%d errors=%d\n", n, st.connected, st.authed, st.failures, st.errors);
    for (const auto& kv : st.errorCodes) printf("STRESS error %s count=%d\n", qPrintable(kv.first), kv.second);
        printf("STRESS connect_ms p50=%.2f p95=%.2f p99=%.2f max=%.2f\n", pct(st.connectMs, .5), pct(st.connectMs, .95), pct(st.connectMs, .99), pct(st.connectMs, 1));
        printf("STRESS hello_ms p50=%.2f p95=%.2f p99=%.2f max=%.2f\n", pct(st.helloMs, .5), pct(st.helloMs, .95), pct(st.helloMs, .99), pct(st.helloMs, 1));
        printf("STRESS rtt_ms samples=%zu p50=%.2f p95=%.2f p99=%.2f max=%.2f\n", st.rttMs.size(), pct(st.rttMs, .5), pct(st.rttMs, .95), pct(st.rttMs, .99), pct(st.rttMs, 1));
        printf("STRESS msgs sent=%lld received=%lld elapsed_s=%.1f matches=%d match_ends=%d snaps=%d\n",
               static_cast<long long>(st.sent), static_cast<long long>(st.received), secs, st.matches, st.matchEnds, st.snaps);
        fflush(stdout);
        for (auto& c : clients) c->close();
        QTimer::singleShot(500, &app, &QCoreApplication::quit);
    });
    return app.exec();
}
