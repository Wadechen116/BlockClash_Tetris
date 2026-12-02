#include <blockclash/Game.h>
#include <blockclash/Sha256.h>
#include <iostream>
#include <vector>

using namespace blockclash;
static std::string hex(const std::vector<uint8_t>& bytes) {
    static const char digits[] = "0123456789abcdef";
    std::string result;
    for (auto b : bytes) { result += digits[b >> 4]; result += digits[b & 15]; }
    return result;
}

int main() {
    Game host(123), guest(456);
    host.setLoadout({{0, 1, 2}}, ItemRules::defaults());
    guest.setLoadout({{0, 2, 2}}, ItemRules::defaults());
    for (int f = 0; f < 120; ++f) {
        if (f == 10) {
            const auto use = host.tryUseItem(0, host.frame());
            if (!use.ok() || guest.applyEffect(use.effect) == ApplyResult::Rejected) return 1;
        }
        host.step(f % 20 == 0 ? InHardDrop : 0);
        guest.step(f % 30 == 0 ? InRotateCW : 0);
    }
    const auto h = host.stateBytes(), g = guest.stateBytes();
    Sha256 digest;
    static const char domain[] = "Tetris/P2P/state/v1";
    digest.update(reinterpret_cast<const uint8_t*>(domain), sizeof domain);
    for (const auto* state : {&h, &g}) {
        const auto n = static_cast<uint32_t>(state->size());
        const uint8_t size[] = {uint8_t(n), uint8_t(n >> 8), uint8_t(n >> 16), uint8_t(n >> 24)};
        digest.update(size, sizeof size); digest.update(*state);
    }
    std::cout << "{\"stateBytesVersion\":" << Game::kStateBytesVersion
              << ",\"hostHex\":\"" << hex(h) << "\",\"guestHex\":\"" << hex(g)
              << "\",\"finalStateHash\":\"" << Sha256::toHex(digest.finish()) << "\"}\n";
}
