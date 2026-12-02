#include "ItemRulesDoc.h"
#include "CanonicalJson.h"
#include <QCryptographicHash>
#include <QJsonArray>
#include <set>

namespace bcs {
using namespace blockclash;

const RulesSku* ItemRulesBinding::bySku(const QString& sku) const {
    for (const auto& i : items) if (i.sku == sku) return &i;
    return nullptr;
}
const RulesSku* ItemRulesBinding::byId(uint16_t id) const {
    for (const auto& i : items) if (i.itemId == id) return &i;
    return nullptr;
}

namespace {
bool kindFrom(const QString& s, EffectKind* k) {
    static const std::map<QString, EffectKind> m = {
        {QStringLiteral("gravity_up"), EffectKind::GravityUp}, {QStringLiteral("gravity_down"), EffectKind::GravityDown},
        {QStringLiteral("preview_hide"), EffectKind::PreviewHide}, {QStringLiteral("garbage_shield"), EffectKind::GarbageShield},
        {QStringLiteral("instant_garbage"), EffectKind::InstantGarbage}, {QStringLiteral("hold_lock"), EffectKind::HoldLock},
        {QStringLiteral("board_shake"), EffectKind::BoardShake}};
    auto it = m.find(s);
    if (it == m.end()) return false;
    *k = it->second;
    return true;
}
bool targetFrom(const QString& s, TargetRule* t) {
    if (s == QLatin1String("self")) *t = TargetRule::Self;
    else if (s == QLatin1String("opponent")) *t = TargetRule::Opponent;
    else return false;   // bc-rules-1 defines only self/opponent
    return true;
}
bool isInt(const QJsonValue& v, int* out) {
    if (!v.isDouble()) return false;
    const double d = v.toDouble();
    if (d != static_cast<double>(static_cast<int>(d))) return false;
    *out = static_cast<int>(d);
    return true;
}
}  // namespace

std::optional<ItemRulesBinding> parseItemRules(const QJsonObject& doc, QString* err) {
    auto bad = [err](const char* why) { *err = QLatin1String(why); return std::optional<ItemRulesBinding>(); };
    static const std::set<QString> topKeys = {QStringLiteral("rulesVersion"), QStringLiteral("coreRulesVersion"),
        QStringLiteral("ticksPerSecond"), QStringLiteral("contentVersion"), QStringLiteral("draft"),
        QStringLiteral("items"), QStringLiteral("contentHash")};
    for (auto it = doc.begin(); it != doc.end(); ++it)
        if (!topKeys.count(it.key())) return bad("unknown_field");
    ItemRulesBinding b;
    b.rulesVersion = doc.value(QStringLiteral("rulesVersion")).toString();
    if (b.rulesVersion != QLatin1String("bc-rules-1")) return bad("unsupported_rules_version");
    int tps = 0;
    if (!isInt(doc.value(QStringLiteral("coreRulesVersion")), &b.coreRulesVersion) || b.coreRulesVersion != 1)
        return bad("unsupported_core_rules_version");
    if (!isInt(doc.value(QStringLiteral("ticksPerSecond")), &tps) || tps != kTicksPerSecond) return bad("bad_tick_rate");
    b.contentHash = doc.value(QStringLiteral("contentHash")).toString();
    QJsonObject payload = doc;
    payload.remove(QStringLiteral("contentHash"));
    const auto bytes = canonicalJson(payload);
    if (!bytes) return bad("not_canonical");
    if (QString::fromLatin1(QCryptographicHash::hash(*bytes, QCryptographicHash::Sha256).toHex()) != b.contentHash)
        return bad("content_hash_mismatch");
    const ItemRules* core = itemRulesForVersion(b.coreRulesVersion);
    if (!core) return bad("unknown_core_rules");
    const QJsonArray items = doc.value(QStringLiteral("items")).toArray();
    if (items.size() != static_cast<qsizetype>(core->items.size())) return bad("item_set_mismatch");
    std::set<QString> skus;
    std::set<int> ids;
    for (const auto& v : items) {
        const QJsonObject o = v.toObject();
        if (o.size() != 8) return bad("bad_item_fields");
        RulesSku r;
        r.sku = o.value(QStringLiteral("sku")).toString();
        int id = 0, cd = 0, dur = 0, mag = 0;
        EffectKind kind{};
        if (r.sku.isEmpty() || !isInt(o.value(QStringLiteral("itemId")), &id) || !isInt(o.value(QStringLiteral("cooldownFrames")), &cd) ||
            !isInt(o.value(QStringLiteral("durationFrames")), &dur) || !isInt(o.value(QStringLiteral("magnitude")), &mag) ||
            !kindFrom(o.value(QStringLiteral("kind")).toString(), &kind) ||
            !targetFrom(o.value(QStringLiteral("target")).toString(), &r.target) ||
            o.value(QStringLiteral("stack")).toString() != QLatin1String("refresh_max"))
            return bad("bad_item_definition");
        if (!skus.insert(r.sku).second || !ids.insert(id).second) return bad("duplicate_item");
        r.itemId = static_cast<uint16_t>(id);
        const ItemDef* d = core->find(r.itemId);
        if (!d || d->kind != kind || d->cooldownFrames != cd || d->durationFrames != dur || d->magnitude != mag ||
            d->target != r.target || d->stack != StackRule::RefreshMax)
            return bad("definition_differs_from_core");
        b.items.push_back(r);
    }
    return b;
}

}  // namespace bcs
