// TLS certificate hot reload (I-11). The game listener's certificate/key pair can be replaced
// on disk and picked up without a restart:
//   * triggers: QFileSystemWatcher on the files and their directories (debounced), a periodic
//     content check (catches missed watcher events, e.g. network mounts), SIGHUP on POSIX and
//     POST /internal/v1/tls/reload on the ops port (bearer auth) - the last two force a reload;
//   * validation before any swap: both files readable, PEM parses, a private key of the leaf's
//     algorithm, leaf inside its validity window, and a loopback TLS handshake with the new pair
//     that must present the new leaf (proves the key belongs to the certificate);
//   * the new pair only goes to QSslServer::setSslConfiguration, which is read when a socket is
//     accepted: established connections keep the session they negotiated;
//   * on any failure the running pair stays, a structured log line is written and
//     blockclash_tls_reload_failures_total is incremented. The same broken content is not
//     re-counted by the periodic check until it changes (a forced trigger always retries).
#pragma once
#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QObject>
#include <QSslCertificate>
#include <QStringList>
#include <QSslConfiguration>
#include <QSslKey>
#include <QString>
#include <functional>
#include <vector>

class QFileSystemWatcher;
class QSslServer;
class QTimer;

namespace bcs {

struct TlsMaterial {
    QList<QSslCertificate> chain;   // leaf first
    QSslKey key;
    QByteArray digest;              // sha256 over cert file bytes + key file bytes (change detection)
    QString fingerprint() const;    // sha256 of the leaf (hex), for logs/metrics
};

// Synchronous checks (everything except the key/cert match). `now` is injectable for tests.
bool loadTlsMaterial(const QString& certPath, const QString& keyPath, const QDateTime& now, TlsMaterial* out, QString* err);
QSslConfiguration makeServerTlsConfig(const TlsMaterial& m);

// Proves the key belongs to the certificate with a loopback handshake (127.0.0.1, ephemeral
// port). Calls done exactly once, asynchronously, within timeoutMs.
void probeTlsPair(const TlsMaterial& m, int timeoutMs, QObject* context, std::function<void(bool ok, QString err)> done);
// Blocking variant for start-up (runs a local event loop).
bool probeTlsPairBlocking(const TlsMaterial& m, int timeoutMs, QString* err);

class TlsReloader : public QObject {
    Q_OBJECT
public:
    using Done = std::function<void(bool ok, const QString& err)>;
    // server: borrowed; receives the new configuration. current: the pair already installed.
    TlsReloader(QSslServer* server, QString certPath, QString keyPath, TlsMaterial current,
                int pollSec, int debounceMs, QObject* parent = nullptr);
    void start();
    // force=false: skipped when the file content equals the installed pair or the last rejected one.
    void reload(const QString& reason, bool force, Done done = {});
    void scheduleReload(const QString& reason);   // debounced, not forced

    quint64 reloads() const { return ok_; }
    quint64 failures() const { return failed_; }
    QString fingerprint() const { return current_.fingerprint(); }
    QDateTime notAfter() const { return current_.chain.isEmpty() ? QDateTime() : current_.chain.first().expiryDate(); }
    QString lastError() const { return lastError_; }
    QStringList watchedPaths() const;   // diagnostics: what the file watcher currently holds
    std::function<QDateTime()> nowForTest;        // validity-window clock override
    int probeTimeoutMs = 5000;

private:
    void rewatch();
    void finish(bool ok, const QString& reason, const QString& err, const TlsMaterial* m);
    QSslServer* server_;
    QString certPath_, keyPath_;
    TlsMaterial current_;
    QByteArray rejectedDigest_;
    QFileSystemWatcher* watcher_;
    QTimer* debounce_;
    QTimer* poll_;
    QString pendingReason_;
    bool busy_ = false, again_ = false, againForce_ = false;
    QString againReason_;
    std::vector<Done> waiters_, againWaiters_;
    quint64 ok_ = 0, failed_ = 0;
    QString lastError_;
};

}  // namespace bcs
