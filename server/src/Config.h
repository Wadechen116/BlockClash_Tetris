// Server configuration. Precedence: built-in defaults < JSON file (--config) < env (BC_*) < CLI.
#pragma once
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <map>

namespace bcs {

struct Config {
    // network
    QString bind = QStringLiteral("0.0.0.0");
    quint16 port = 7650;
    QString opsBind = QStringLiteral("127.0.0.1");
    quint16 opsPort = 7651;            // 0 disables /healthz + /metrics
    bool dev = false;                  // allows ws:// (no TLS) and the mock backend
    QString tlsCert, tlsKey;           // PEM files; required unless dev
    int tlsReloadPollSec = 60;         // periodic cert/key content check (0: watcher + SIGHUP/ops only)
    int tlsReloadDebounceMs = 1000;    // file-change events settle this long before a reload
    int handshakeTimeoutMs = 10000;
    int listenBacklog = 1024;          // TCP accept backlog (OS may cap: somaxconn)
    int maxConnections = 20000;
    int maxConnectionsPerIp = 64;
    // per-connection limits
    int maxMessageBytes = 8192;
    double rateMsgsPerSec = 90.0;      // token bucket refill
    double rateBurst = 180.0;          // token bucket capacity
    int maxViolations = 20;            // rate/schema violations before disconnect
    int idleTimeoutSec = 60;
    // business backend (NestJS REST)
    // Backend origin only (scheme://host[:port]); a trailing "/v1" is accepted and stripped so
    // routes are never doubled. No userinfo, query or fragment. http:// only for loopback hosts.
    QString nestUrl = QStringLiteral("http://127.0.0.1:3000");
    QString nestToken;                 // backend INTERNAL_API_KEY (env BC_NEST_TOKEN), >= 32 chars
    int p2pVerifyPollMs = 5000;        // P2P verification queue poll interval; 0 disables
    QString p2pIssuerKeys;             // trusted ticket issuer keys: "kid=<raw32 base64url>[,kid=...]"
    int nestTimeoutMs = 5000;
    int presenceIntervalMs = 5000;     // live-presence heartbeat period (backend TTL 30 s); 0 disables
    int presenceDebounceMs = 250;      // extra report at most this long after login/disconnect/queue/match changes
    bool nestMock = false;             // in-memory mock backend (dev only; tests/stress)
    QString spoolDir = QStringLiteral("spool");  // durable outbox for match settlements
    // backend/ONLINE_RESERVATIONS_V1.md: reserve at start, durable use journal, commit/release.
    // Default off (legacy consume/settle). Never auto-downgrades: a failing reservation route
    // refuses the match (fail closed). Requires match-max-seconds <= 900 (startup gate).
    bool itemReservations = false;
    // backend/P2P_VERIFIER_LEASE_V1.md: claim/renew/relinquish + token-bound verdicts. Default off
    // (legacy GET pending queue). Fails closed when the claim API is unavailable.
    bool p2pVerifyLease = false;
    // backend/P2P_API.md "Registration": on p2p_join the edge registers the pair with the backend
    // (POST /internal/v1/p2p/matches/register) before sending p2p_peer, so item tickets work.
    // Default on: p2p_offer/p2p_join must then carry sessionPubKey. Off = legacy signaling only
    // (no matchId/p2pCode in p2p_peer, tickets impossible); only allowed with --nest-mock
    // (validate()): with a real backend a registration failure is reported, never downgraded.
    bool p2pRegister = true;
    // gameplay
    QString garbageStrategy = QStringLiteral("rotate");  // rotate | target-attacker | random
    int reconnectGraceMs = 15000;
    int matchMaxSeconds = 900;
    int inputWindowFrames = 120;       // max frames ahead of server a client may submit
    int maxInputsPerSec = 90;
    int maxCatchUpTicks = 5;
    int shutdownTimeoutSec = 600;
    int p2pCodeTtlSec = 120;
    // ops
    QString logLevel = QStringLiteral("info");

    // Set one key (kebab-case, as in CLI/file). Returns false with *err on bad key/value.
    bool set(const QString& key, const QString& value, QString* err);
    // Full load from args (args[0] = program), environment. Returns false with *err.
    // *helpRequested set when --help given.
    static bool load(const QStringList& args, const QProcessEnvironment& env, Config* out,
                     QString* err, bool* helpRequested = nullptr);
    bool loadFile(const QString& path, QString* err);
    QString validate() const;  // empty when OK
    static QString helpText();
    static QStringList keys();
};

// Parses and normalizes a backend base URL (see Config::nestUrl). Returns false with *err.
bool normalizeNestUrl(const QString& raw, QString* out, QString* err);
// True when `host` (as returned by QUrl::host()) is exactly "localhost" or a loopback IP literal.
bool isLoopbackHost(const QString& host);
// Parses p2p-issuer-keys into kid -> raw 32-byte key. Returns false on any malformed entry.
bool parseIssuerKeys(const QString& spec, std::map<QString, QByteArray>* out);

}  // namespace bcs
