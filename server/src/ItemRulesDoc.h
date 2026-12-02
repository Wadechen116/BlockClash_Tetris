// Binding of the backend's versioned item-rules document (GET /v1/catalog -> rules, and the P2P
// verification queue) to the core ItemRules table. Fail closed: the document must be exactly
// "bc-rules-1" / coreRulesVersion 1 / 60 ticks, its contentHash must equal SHA-256 of the canonical
// payload, and every definition must equal the server's core table (itemRulesForVersion) - a
// document that changes balance without a new core implementation is rejected.
#pragma once
#include "MatchSim.h"
#include <QJsonObject>
#include <QString>
#include <map>
#include <optional>
#include <vector>

namespace bcs {

struct RulesSku { QString sku; uint16_t itemId = 0; blockclash::TargetRule target = blockclash::TargetRule::Self; };

struct ItemRulesBinding {
    QString rulesVersion;         // "bc-rules-1" (string sent to /internal/v1/items/consume)
    int coreRulesVersion = 0;     // 1 (MatchSim / Game rules version)
    QString contentHash;
    std::vector<RulesSku> items;  // document order; online loadout slot = index in this list
    const RulesSku* bySku(const QString& sku) const;
    const RulesSku* byId(uint16_t id) const;
};

std::optional<ItemRulesBinding> parseItemRules(const QJsonObject& doc, QString* err);

}  // namespace bcs
