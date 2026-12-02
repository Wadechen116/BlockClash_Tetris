#include "GarbageRouter.h"

namespace bcs {

std::optional<GarbageStrategy> parseGarbageStrategy(const QString& s) {
    if (s == QLatin1String("rotate")) return GarbageStrategy::Rotate;
    if (s == QLatin1String("target-attacker")) return GarbageStrategy::TargetAttacker;
    if (s == QLatin1String("random")) return GarbageStrategy::RandomSeeded;
    return std::nullopt;
}

QString garbageStrategyName(GarbageStrategy s) {
    switch (s) {
    case GarbageStrategy::Rotate: return QStringLiteral("rotate");
    case GarbageStrategy::TargetAttacker: return QStringLiteral("target-attacker");
    case GarbageStrategy::RandomSeeded: return QStringLiteral("random");
    }
    return QStringLiteral("rotate");
}

}  // namespace bcs
