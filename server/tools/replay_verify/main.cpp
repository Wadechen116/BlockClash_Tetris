// blockclash-replay-verify <log.json> [--require-claims]
// Re-simulates a server replay or P2P input log and prints the verification result as JSON.
// Exit code: 0 valid, 1 invalid/tampered, 2 usage/IO error.
#include "Log.h"
#include "Replay.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#include <cstdio>

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    const QStringList a = app.arguments();
    if (a.size() < 2 || a.contains(QStringLiteral("--help"))) {
        fputs("usage: blockclash-replay-verify <log.json> [--require-claims]\n", stderr);
        return 2;
    }
    QFile f(a[1]);
    if (!f.open(QIODevice::ReadOnly)) { fputs("cannot open file\n", stderr); return 2; }
    const bcs::ReplayLimits lim;
    if (f.size() > lim.maxBytes) { fputs("file too large\n", stderr); return 2; }
    QByteArray data = f.readAll();
    if (!data.startsWith('{')) data = qUncompress(QByteArray::fromBase64(data.trimmed()));  // stored replay blob
    const bcs::ReplayCheck c = bcs::verifyReplay(data, a.contains(QStringLiteral("--require-claims")), lim);
    fputs(QJsonDocument(c.toJson()).toJson(QJsonDocument::Indented).constData(), stdout);
    return c.ok ? 0 : 1;
}
