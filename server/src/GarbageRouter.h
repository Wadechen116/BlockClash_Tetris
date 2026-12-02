// Garbage routing lives in core (blockclash/MatchRules.h) so the server, P2P peers and the
// replay verifier share one implementation. This header only adds config-string mapping.
#pragma once
#include <QString>
#include <blockclash/MatchRules.h>
#include <optional>

namespace bcs {

using blockclash::GarbageRouter;
using blockclash::GarbageStrategy;
std::optional<GarbageStrategy> parseGarbageStrategy(const QString& s);
QString garbageStrategyName(GarbageStrategy s);

}  // namespace bcs
