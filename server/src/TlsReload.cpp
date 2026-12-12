#include "TlsReload.h"
#include "Log.h"
#include <QCryptographicHash>
#include <QEventLoop>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QHostAddress>
#include <QPointer>
#include <QSslServer>
#include <QSslSocket>
#include <QTimer>
#include <memory>

namespace bcs {

QString TlsMaterial::fingerprint() const {
    return chain.isEmpty() ? QString() : QString::fromLatin1(chain.first().digest(QCryptographicHash::Sha256).toHex());
}

namespace {
bool readSmall(const QString& path, QByteArray* out, QString* err) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) { *err = QStringLiteral("cannot read %1: %2").arg(path, f.errorString()); return false; }
    if (f.size() > (1 << 20)) { *err = QStringLiteral("%1 larger than 1 MiB").arg(path); return false; }
    *out = f.readAll();
    return true;
}
}  // namespace

bool loadTlsMaterial(const QString& certPath, const QString& keyPath, const QDateTime& now, TlsMaterial* out, QString* err) {
    QByteArray certPem, keyPem;
    if (!readSmall(certPath, &certPem, err) || !readSmall(keyPath, &keyPem, err)) return false;
    TlsMaterial m;
    m.chain = QSslCertificate::fromData(certPem, QSsl::Pem);
    if (m.chain.isEmpty() || m.chain.first().isNull()) { *err = QStringLiteral("certificate: no PEM certificate"); return false; }
    const QSslCertificate& leaf = m.chain.first();
    const QSsl::KeyAlgorithm alg = leaf.publicKey().algorithm();
    if (alg != QSsl::Rsa && alg != QSsl::Ec) { *err = QStringLiteral("certificate: unsupported public key algorithm"); return false; }
    m.key = QSslKey(keyPem, alg, QSsl::Pem, QSsl::PrivateKey);
    if (m.key.isNull()) { *err = QStringLiteral("key: not a PEM private key of the certificate's algorithm"); return false; }
    if (m.key.length() != leaf.publicKey().length()) { *err = QStringLiteral("key: size differs from the certificate's public key"); return false; }
    if (!leaf.effectiveDate().isValid() || !leaf.expiryDate().isValid()) { *err = QStringLiteral("certificate: unreadable validity"); return false; }
    if (now < leaf.effectiveDate()) { *err = QStringLiteral("certificate: not valid before %1").arg(leaf.effectiveDate().toString(Qt::ISODate)); return false; }
    if (now > leaf.expiryDate()) { *err = QStringLiteral("certificate: expired at %1").arg(leaf.expiryDate().toString(Qt::ISODate)); return false; }
    if (leaf.isBlacklisted()) { *err = QStringLiteral("certificate: blacklisted"); return false; }
    QCryptographicHash h(QCryptographicHash::Sha256);
    h.addData(certPem);
    h.addData(QByteArrayView("\0", 1));
    h.addData(keyPem);
    m.digest = h.result();
    *out = std::move(m);
    return true;
}

QSslConfiguration makeServerTlsConfig(const TlsMaterial& m) {
    QSslConfiguration sc = QSslConfiguration::defaultConfiguration();
    sc.setLocalCertificateChain(m.chain);
    sc.setPrivateKey(m.key);
    sc.setPeerVerifyMode(QSslSocket::VerifyNone);
    sc.setProtocol(QSsl::TlsV1_2OrLater);
    return sc;
}

void probeTlsPair(const TlsMaterial& m, int timeoutMs, QObject* context, std::function<void(bool, QString)> done) {
    // All objects live under one holder; whichever outcome comes first reports and tears it down.
    struct Probe : QObject {
        QSslServer srv;
        QSslSocket client;
        QTimer timer;
        std::function<void(bool, QString)> done;
        bool reported = false;
        void report(bool ok, const QString& e) {
            if (reported) return;
            reported = true;
            auto d = std::move(done);
            deleteLater();
            // not posted to `this`: its deferred delete would drop the call
            QTimer::singleShot(0, [d, ok, e]() { if (d) d(ok, e); });
        }
    };
    auto* p = new Probe;
    if (context) QObject::connect(context, &QObject::destroyed, p, [p]() { p->done = nullptr; p->report(false, {}); });
    p->done = std::move(done);
    p->srv.setSslConfiguration(makeServerTlsConfig(m));
    p->srv.setHandshakeTimeout(timeoutMs);
    const QSslCertificate leaf = m.chain.first();
    if (!p->srv.listen(QHostAddress::LocalHost, 0)) {
        // report() defers the callback, so done never runs inside the caller's frame
        p->report(false, QStringLiteral("probe: cannot listen on loopback: ") + p->srv.errorString());
        return;
    }
    QObject::connect(&p->srv, &QSslServer::errorOccurred, p, [p](QSslSocket* s, QAbstractSocket::SocketError e) {
        // keep the cause: a mismatched key and a TLS backend failure (e.g. macOS keychain import) look alike
        p->report(false, QStringLiteral("probe: server-side handshake failed (key does not match certificate?) [error %1: %2; backend %3]")
                             .arg(int(e)).arg(s ? s->errorString() : QString()).arg(QSslSocket::activeBackend()));
    });
    QObject::connect(&p->srv, &QSslServer::sslErrors, p, [p](QSslSocket*, const QList<QSslError>& errs) {
        p->report(false, QStringLiteral("probe: ") + (errs.isEmpty() ? QString() : errs.first().errorString()));
    });
    QSslConfiguration cc = QSslConfiguration::defaultConfiguration();
    cc.setPeerVerifyMode(QSslSocket::VerifyNone);   // identity is checked below by exact leaf match
    p->client.setSslConfiguration(cc);
    QObject::connect(&p->client, &QSslSocket::encrypted, p, [p, leaf]() {
        if (p->client.peerCertificate() == leaf) p->report(true, {});
        else p->report(false, QStringLiteral("probe: handshake presented a different certificate"));
    });
    QObject::connect(&p->client, &QSslSocket::errorOccurred, p, [p](QAbstractSocket::SocketError) {
        p->report(false, QStringLiteral("probe: handshake failed (%1)").arg(p->client.errorString()));
    });
    p->timer.setSingleShot(true);
    QObject::connect(&p->timer, &QTimer::timeout, p, [p]() { p->report(false, QStringLiteral("probe: handshake timed out")); });
    p->timer.start(timeoutMs);
    p->client.connectToHostEncrypted(QStringLiteral("127.0.0.1"), p->srv.serverPort(), QStringLiteral("localhost"));
}

bool probeTlsPairBlocking(const TlsMaterial& m, int timeoutMs, QString* err) {
    QEventLoop loop;
    bool ok = false, finished = false;
    probeTlsPair(m, timeoutMs, nullptr, [&](bool r, const QString& e) {
        ok = r;
        if (err) *err = e;
        finished = true;
        loop.quit();
    });
    if (!finished) loop.exec(QEventLoop::ExcludeUserInputEvents);
    return ok;
}

TlsReloader::TlsReloader(QSslServer* server, QString certPath, QString keyPath, TlsMaterial current,
                         int pollSec, int debounceMs, QObject* parent)
    : QObject(parent), server_(server), certPath_(std::move(certPath)), keyPath_(std::move(keyPath)),
      current_(std::move(current)), watcher_(new QFileSystemWatcher(this)), debounce_(new QTimer(this)), poll_(new QTimer(this)) {
    debounce_->setSingleShot(true);
    debounce_->setInterval(debounceMs);
    connect(debounce_, &QTimer::timeout, this, [this]() { reload(pendingReason_, false); });
    poll_->setInterval(pollSec * 1000);
    connect(poll_, &QTimer::timeout, this, [this]() { reload(QStringLiteral("poll"), false); });
    connect(watcher_, &QFileSystemWatcher::fileChanged, this, [this]() { rewatch(); scheduleReload(QStringLiteral("file_changed")); });
    connect(watcher_, &QFileSystemWatcher::directoryChanged, this, [this]() { rewatch(); scheduleReload(QStringLiteral("dir_changed")); });
    if (pollSec <= 0) poll_->setInterval(0);
}

void TlsReloader::start() {
    rewatch();
    if (poll_->interval() > 0) poll_->start();
}

QStringList TlsReloader::watchedPaths() const { return watcher_->files() + watcher_->directories(); }

void TlsReloader::rewatch() {
    // Atomic replacement (write temp + rename) drops the old inode from the watch list: re-add
    // the files every time, and watch the directories so a re-created file is noticed.
    QStringList want;
    for (const QString& f : {certPath_, keyPath_}) {
        const QFileInfo fi(f);
        if (fi.exists()) want << fi.absoluteFilePath();
        want << fi.absolutePath();
    }
    want.removeDuplicates();
    const QStringList have = watcher_->files() + watcher_->directories();
    QStringList add;
    for (const QString& w : want) if (!have.contains(w)) add << w;
    if (!add.isEmpty()) watcher_->addPaths(add);
}

void TlsReloader::scheduleReload(const QString& reason) {
    pendingReason_ = reason;
    debounce_->start();   // restarts: a burst of writes yields one reload after it settles
}

void TlsReloader::reload(const QString& reason, bool force, Done done) {
    if (busy_) {   // one validation at a time; coalesce into one follow-up run
        again_ = true;
        againForce_ = againForce_ || force;
        againReason_ = reason;
        if (done) againWaiters_.push_back(std::move(done));
        return;
    }
    if (done) waiters_.push_back(std::move(done));
    TlsMaterial m;
    QString err;
    const QDateTime now = nowForTest ? nowForTest() : QDateTime::currentDateTimeUtc();
    if (!loadTlsMaterial(certPath_, keyPath_, now, &m, &err)) {
        // a half-written pair is retried by the next event/poll; count it only once per content
        QByteArray c, k;
        QString e2;
        QCryptographicHash h(QCryptographicHash::Sha256);
        if (readSmall(certPath_, &c, &e2) && readSmall(keyPath_, &k, &e2)) { h.addData(c); h.addData(QByteArrayView("\0", 1)); h.addData(k); }
        else h.addData(err.toUtf8());
        const QByteArray d = h.result();
        if (!force && d == rejectedDigest_) { finish(false, reason, QString(), nullptr); return; }
        rejectedDigest_ = d;
        finish(false, reason, err, nullptr);
        return;
    }
    if (!force && m.digest == current_.digest) { finish(true, reason, QString(), nullptr); return; }
    if (!force && m.digest == rejectedDigest_) { finish(false, reason, QString(), nullptr); return; }   // already counted
    busy_ = true;
    QPointer<TlsReloader> self(this);
    auto held = std::make_shared<TlsMaterial>(std::move(m));
    probeTlsPair(*held, probeTimeoutMs, this, [self, held, reason](bool ok, const QString& e) {
        if (!self) return;
        self->busy_ = false;
        if (!ok) self->rejectedDigest_ = held->digest;
        self->finish(ok, reason, ok ? QString() : e, ok ? held.get() : nullptr);
    });
}

void TlsReloader::finish(bool ok, const QString& reason, const QString& err, const TlsMaterial* m) {
    // m == nullptr && err empty: nothing to do (unchanged content) - not an event
    if (m) {
        const QString old = current_.fingerprint();
        current_ = *m;
        rejectedDigest_.clear();
        server_->setSslConfiguration(makeServerTlsConfig(current_));   // new handshakes only
        ++ok_;
        lastError_.clear();
        logInfo("tls_reload_ok", {{QStringLiteral("reason"), reason}, {QStringLiteral("fingerprint"), current_.fingerprint()},
                                  {QStringLiteral("previous"), old},
                                  {QStringLiteral("notAfter"), notAfter().toString(Qt::ISODate)}});
    } else if (!ok && !err.isEmpty()) {
        ++failed_;
        lastError_ = err;
        logError("tls_reload_failed", {{QStringLiteral("reason"), reason}, {QStringLiteral("error"), err},
                                       {QStringLiteral("kept"), current_.fingerprint()}});
    }
    const QString reported = (!ok && err.isEmpty()) ? (lastError_.isEmpty() ? QStringLiteral("unchanged") : lastError_) : err;
    std::vector<Done> w;
    w.swap(waiters_);
    for (auto& d : w) d(ok, reported);
    if (again_) {
        again_ = false;
        const bool f = againForce_;
        againForce_ = false;
        waiters_.swap(againWaiters_);
        againWaiters_.clear();
        reload(againReason_, f);
    }
}

}  // namespace bcs
