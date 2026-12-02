#include <blockclash/Game.h>
#include <iostream>

int main() {
    const auto rules = blockclash::ItemRules::defaults();
    std::cout << "{\"coreRulesVersion\":" << rules.rulesVersion
              << ",\"ticksPerSecond\":" << blockclash::kTicksPerSecond << ",\"items\":[";
    bool first = true;
    for (const auto& item : rules.items) {
        if (!first) std::cout << ',';
        first = false;
        std::cout << "{\"itemId\":" << item.id << ",\"kind\":" << static_cast<int>(item.kind)
                  << ",\"cooldownFrames\":" << item.cooldownFrames << ",\"durationFrames\":" << item.durationFrames
                  << ",\"magnitude\":" << item.magnitude << ",\"target\":" << static_cast<int>(item.target)
                  << ",\"stack\":" << static_cast<int>(item.stack) << '}';
    }
    std::cout << "]}\n";
}
