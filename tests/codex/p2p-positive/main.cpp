// Test-only V3 export and independent production verifier entry point. No networking.
#include "MatchSim.h"
#include "P2pVerifier.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <blockclash/Game.h>
#include <cstdio>

static int output(const QJsonObject& object) {
    const QByteArray bytes = QJsonDocument(object).toJson(QJsonDocument::Compact);
    return std::fwrite(bytes.constData(), 1, size_t(bytes.size()), stdout) == size_t(bytes.size()) ? 0 : 1;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    if (app.arguments().size() == 2 && app.arguments()[1] == QLatin1String("export")) {
        const bcs::Loadout lo{{0, 2, 2}, {1, 1, 2}, {2, 3, 1}};
        bcs::MatchSim sim(4242, {0, 1}, blockclash::GarbageStrategy::Rotate, {lo, lo}, 1);
        if (!sim.valid()) return 2;
        blockclash::CpuPlayer host(blockclash::CpuPlayer::Difficulty::Expert, 11);
        blockclash::CpuPlayer guest(blockclash::CpuPlayer::Difficulty::Easy, 22);
        QJsonArray log;
        for (int f = 0; f < 54000 && !sim.finished(); ++f) {
            const auto hk = host.nextInput(sim.game(0)), gk = guest.nextInput(sim.game(1));
            QJsonArray row{f, int(hk), int(gk)}, uses;
            int p = -1, slot = -1;
            if (f == 120 || f == 1200) { p = 0; slot = 1; }
            if (f == 240) { p = 1; slot = 0; }
            if (f == 400) { p = 0; slot = 2; }
            if (p >= 0) {
                const int target = slot == 0 ? p : 1 - p;
                if (sim.useItem(p, slot, target, nullptr) != blockclash::ItemUseError::Ok) return 3;
                uses.append(QJsonObject{{"player", p}, {"slot", slot}, {"target", target}});
                row.append(uses);
            }
            log.append(row);
            sim.step({hk, gk}, nullptr);
        }
        const QString digest = bcs::p2pFinalStateHash(sim.game(0).stateBytes(), sim.game(1).stateBytes());
        if (sim.frame() != 5586 || sim.winnerTeam() != 0 || digest != QLatin1String("efc4564e3a6543493596b5311b7ca834c69b20bd95c9d32951ee7a65c6a2b921")) return 4;
        return output({{"seed", "4242"}, {"finalFrame", int(sim.frame())}, {"winner", sim.winnerTeam()},
                       {"finalStateHash", digest}, {"inputLog", log}});
    }
    if (app.arguments().size() == 3 && app.arguments()[1] == QLatin1String("verify")) {
        QFile file(app.arguments()[2]);
        if (!file.open(QIODevice::ReadOnly) || file.size() > 3 * 1024 * 1024) return 5;
        const auto root = QJsonDocument::fromJson(file.readAll()).object();
        const auto issuer = root.value("issuer").toObject();
        const auto key = QByteArray::fromBase64(issuer.value("publicKey").toString().toLatin1(), QByteArray::Base64UrlEncoding);
        const auto d = bcs::verifyP2pMatch(root.value("entry").toObject(), {{issuer.value("kid").toString(), key}});
        const int status = output({{"kind", int(d.kind)}, {"reason", d.reason}, {"detail", d.detail}, {"verdict", d.verdict}});
        return status ? status : d.kind == bcs::P2pDecision::Verified ? 0 : 6;
    }
    std::fprintf(stderr, "Usage: bc-positive-replay export | verify <test-artifact.json>\n");
    return 1;
}
