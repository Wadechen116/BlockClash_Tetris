// BlockClash wire protocol v1 helpers (see docs/PROTOCOL.md). Qt Core only.
#pragma once
#include <QByteArray>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QString>
#include <QVector>
#include <optional>

namespace blockclash::proto {

constexpr int kVersion = 1;
constexpr int kBoardBytes = 200;          // 10 x 20 visible cells
constexpr quint32 kMaxFrameBytes = 64 * 1024;   // P2P frame size cap
constexpr int kMaxMessageBytes = 256 * 1024;      // any JSON message (except shop_catalog)
constexpr int kMaxShopCatalogBytes = 1024 * 1024; // shop_catalog only: 8-language localized catalog (Codex msg 055)
constexpr int kMaxCatalogName = 96;               // shop item name, Unicode code points (backend bound)
constexpr int kMaxCatalogDescription = 4096;      // shop item description, Unicode code points (backend bound)
// code points in s, or -1 if s holds an unpaired surrogate
int codePointLength(const QString& s);
constexpr int kMaxId = 128;                       // ids, skus, codes
constexpr int kMaxName = 32;                      // display names
constexpr int kMaxText = 1024;                    // tokens, error text

namespace T {  // message type constants ("t" field)
inline constexpr char Error[] = "error";
inline constexpr char Hello[] = "hello";
inline constexpr char Welcome[] = "welcome";
inline constexpr char ShopList[] = "shop_list";
inline constexpr char ShopCatalog[] = "shop_catalog";
inline constexpr char Buy[] = "buy";
inline constexpr char PurchaseOk[] = "purchase_ok";
inline constexpr char Equip[] = "equip";
inline constexpr char Profile[] = "profile";
inline constexpr char Queue[] = "queue";
inline constexpr char Queued[] = "queued";
inline constexpr char QueueCancel[] = "queue_cancel";
inline constexpr char QueueCancelled[] = "queue_cancelled";
inline constexpr char PartyCreate[] = "party_create";
inline constexpr char PartyJoin[] = "party_join";
inline constexpr char PartyLeave[] = "party_leave";
inline constexpr char Party[] = "party";
inline constexpr char MatchFound[] = "match_found";
inline constexpr char Input[] = "input";
inline constexpr char Snap[] = "snap";
inline constexpr char Garbage[] = "garbage";
inline constexpr char MatchEnd[] = "match_end";
inline constexpr char MatchSettled[] = "match_settled";
inline constexpr char Forfeit[] = "forfeit";
inline constexpr char P2pOffer[] = "p2p_offer";
inline constexpr char P2pRoom[] = "p2p_room";
inline constexpr char P2pJoin[] = "p2p_join";
inline constexpr char P2pPeer[] = "p2p_peer";
inline constexpr char P2pHello[] = "p2p_hello";
inline constexpr char P2pInput[] = "p2p_input";
inline constexpr char P2pHash[] = "p2p_hash";
inline constexpr char P2pEnd[] = "p2p_end";
// Client extension, pending server agreement (docs/ISSUES.md): resume a match after reconnect.
inline constexpr char Resume[] = "resume";
inline constexpr char Resumed[] = "resumed";
// Combat items (data-driven; server decides effects): C->S item_use, S->C effect.
inline constexpr char ItemUse[] = "item_use";
inline constexpr char Effect[] = "effect";
}  // namespace T

// ---- generic ----
QString typeOf(const QJsonObject& m);
QByteArray toBytes(const QJsonObject& m);                    // compact JSON
std::optional<QJsonObject> parse(const QByteArray& json);    // nullopt on malformed / non-object / missing "t"
QJsonObject withRid(QJsonObject m, const QString& rid);

// ---- board ----
QString encodeBoard(const QByteArray& cells);                // 200 bytes -> base64
std::optional<QByteArray> decodeBoard(const QString& b64);   // must be exactly 200 bytes, values 0..8

// ---- data structs ----
struct InventoryItem { QString sku; int qty = 0; };
struct Profile {
    QString id, name; qint64 coins = 0, gems = 0; int mmr = 0;
    QList<InventoryItem> inventory; QString theme, skin;
};
// presentation: resource IDs only (never URLs/paths); resolved through the client's bundled asset registry
struct Presentation { int registryVersion = 0; QString iconId, materialId, rarity, previewId; };
struct CatalogItem { QString sku, name, kind, currency; qint64 price = 0; bool stackable = false; QString description; std::optional<Presentation> presentation;
                     QJsonValue localized; };   // raw items[].localized (validated by the client's CatalogText); null/undefined if absent
// catalog `rules`: versioned item-rules document (SKU -> core item id / effect kind)
struct RuleItem { QString sku, kind, target; int itemId = 0; int cooldownFrames = 0, durationFrames = 0; };
struct CatalogRules { QString rulesVersion, contentHash; QList<RuleItem> items; };
std::optional<CatalogRules> parseCatalogRules(const QJsonObject& shopCatalogMsg);   // nullopt if absent or invalid
struct Error { QString rid, code, msg; };
struct MatchPlayer { QString playerId, name; int team = 0, slot = 0; };
struct LoadoutItem { int slot = 0; int itemId = 0; int uses = 0; int cooldown = 0; QString sku; };   // sku optional (empty = older server)
struct MatchFound {
    QString matchId; quint64 seed = 0; int teamSize = 1;
    QString mode; int tickRate = 60; qint64 frame = 0; int rulesVersion = 0; bool resume = false;
    QString rulesDocVersion;   // backend rules document version (e.g. "bc-rules-1"); empty = not sent
    QList<LoadoutItem> items;
    QString youId; int youTeam = 0, youSlot = 0; QList<MatchPlayer> players;
};
struct SnapPlayer {
    QString playerId; QByteArray board; int piece = 0, hold = 0; QVector<int> next;
    qint64 score = 0; int lines = 0, pendingGarbage = 0; bool alive = true;
    bool hasPiecePos = false; int px = 0, py = 0, pr = 0;     // optional active-piece origin/rotation
    bool connected = true; int shield = 0; bool previewHidden = false, holdLocked = false, boardShake = false;
};
struct Snap { QString matchId; qint64 frame = 0; QList<SnapPlayer> players; };
// match_end carries NO rewards; backend-confirmed coins/MMR arrive later in match_settled.
struct MatchEndPlayer { QString playerId; int team = 0; bool forfeited = false; };
struct MatchEnd { QString matchId; int winnerTeam = -1; bool aborted = false; qint64 frames = 0; QString settlement; QList<MatchEndPlayer> results; };
struct MatchResult { QString playerId; qint64 coins = 0; int mmrDelta = 0; };
struct MatchSettled { QString matchId; QList<MatchResult> results; bool rejected = false; };
// matchId/p2pCode/expiresAt are present only when the server registered the match with the backend
// (POST /internal/v1/p2p/matches/register); p2pCode is the code to send to POST /v1/p2p/tickets.
struct P2pPeer { QString addr; quint16 port = 0; quint64 seed = 0; bool host = false; QString peerId, peerName;
                 QString matchId, p2pCode; qint64 expiresAt = 0; };
struct PartyMember { QString playerId, name; bool leader = false; };
struct Party { QString code; QList<PartyMember> members; };

// ---- builders (client -> server) ----
QJsonObject hello(const QString& name, const QString& token = {});
QJsonObject shopList();
QJsonObject buy(const QString& sku, int qty, const QString& purchaseId);
QJsonObject equip(const QString& slot, const QString& sku);
QJsonObject queue(const QString& mode, int teamSize);  // teamSize clamped 1..5
QJsonObject queueCancel();
QJsonObject partyCreate();
QJsonObject partyJoin(const QString& code);
QJsonObject partyLeave();
QJsonObject input(const QString& matchId, qint64 frame, quint16 keys);
QJsonObject forfeit(const QString& matchId);
// sessionPubKey: the P2P session's raw32 Ed25519 public key, canonical unpadded base64url (43 chars).
// Required by servers that register P2P matches with the backend; omitted when empty.
QJsonObject p2pOffer(const QString& code = {}, const QString& sessionPubKey = {});
QJsonObject p2pJoin(const QString& code, const QString& sessionPubKey = {});
// true iff s is canonical unpadded base64url of exactly 32 bytes (backend rawBase64url(...,32))
bool isSessionPubKey(const QString& s);
// ---- builders (server -> client; used by tests / mock servers) ----
QJsonObject error(const QString& code, const QString& msg, const QString& rid = {});
QJsonObject welcome(const QString& playerId, const QString& token, const Profile& p);
QJsonObject profileMsg(const Profile& p);
QJsonObject shopCatalog(const QList<CatalogItem>& items);
QJsonObject purchaseOk(const QString& purchaseId, const Profile& p);
QJsonObject queued(int teamSize, int waiting);
QJsonObject queueCancelled();
QJsonObject party(const Party& p);
QJsonObject matchFound(const MatchFound& m);
QJsonObject snap(const Snap& s);
QJsonObject garbage(const QString& matchId, const QString& from, const QString& to, int lines, qint64 frame, quint32 holeSeed,
                    qint64 readyFrame = -1);   // readyFrame < 0: field omitted (pre-I-31 server)
QJsonObject itemUse(const QString& matchId, qint64 frame, int slot, const QString& target = {});
// effect{frame:f}: applied on the server at frame f BEFORE step f (MatchSim::useItem). lines = InstantGarbage
// magnitude (0 otherwise); rejected = the target's core refused it (ApplyResult::Rejected), nothing changed.
struct EffectMsg { QString matchId, kind, from, to; qint64 frame = 0; int durationFrames = 0; int lines = 0; bool rejected = false; };
QJsonObject effect(const EffectMsg& e);
QJsonObject matchEnd(const MatchEnd& e);
QJsonObject p2pRoom(const QString& code);
QJsonObject p2pPeer(const P2pPeer& p);
// ---- P2P direct ----
QJsonObject p2pHello(const QString& name, int version = kVersion);
QJsonObject p2pInput(qint64 frame, quint16 keys);
QJsonObject p2pHash(qint64 frame, quint32 crc);
QJsonObject p2pEnd();
// p2p_hello with optional extension fields: host sends seed (needed for manual IP:port), both send DAS/ARR
QJsonObject p2pHelloHost(const QString& name, quint64 seed, int das, int arr);
QJsonObject p2pHelloJoin(const QString& name, int das, int arr);
QJsonObject resume(const QString& matchId, qint64 lastFrame);
QJsonObject resumed(const QString& matchId, qint64 frame);

// ---- parsers (return nullopt when required fields missing/wrong type) ----
QJsonObject profileToJson(const Profile& p);
std::optional<Profile> parseProfile(const QJsonObject& o);
std::optional<Error> parseError(const QJsonObject& m);
std::optional<std::pair<QString, Profile>> parseWelcome(const QJsonObject& m, QString* token);
std::optional<QList<CatalogItem>> parseShopCatalog(const QJsonObject& m);
std::optional<std::pair<QString, Profile>> parsePurchaseOk(const QJsonObject& m);
std::optional<std::pair<int, int>> parseQueued(const QJsonObject& m);   // teamSize, waiting
std::optional<Party> parseParty(const QJsonObject& m);
std::optional<MatchFound> parseMatchFound(const QJsonObject& m);
std::optional<Snap> parseSnap(const QJsonObject& m);
// frame = server frame after whose step the garbage is queued; holeSeed feeds Game::receiveGarbage.
// readyFrame (I-31, additive, optional): step count of the RECEIVER at which the garbage is queued on the server, i.e.
// it is applied after the receiver's step readyFrame-1 / before its step readyFrame. MatchSim::step steps players in
// index order, so it is frame when the receiver steps after the attacker and frame+1 when the receiver had already
// stepped in that tick. Must be frame or frame+1; -1 = absent (old server: treat as frame).
struct GarbageMsg { QString matchId, from, to; int lines = 0; qint64 frame = 0; quint32 holeSeed = 0; qint64 readyFrame = -1;
                    qint64 effectiveReadyFrame() const { return readyFrame >= 0 ? readyFrame : frame; } };
std::optional<GarbageMsg> parseGarbage(const QJsonObject& m);
std::optional<MatchEnd> parseMatchEnd(const QJsonObject& m);
std::optional<MatchSettled> parseMatchSettled(const QJsonObject& m);
QJsonObject matchSettled(const MatchSettled& s);
std::optional<QString> parseP2pRoom(const QJsonObject& m);
std::optional<P2pPeer> parseP2pPeer(const QJsonObject& m);
struct P2pHelloMsg { int version = 0; QString name; std::optional<quint64> seed; std::optional<int> das, arr; };
std::optional<P2pHelloMsg> parseP2pHello(const QJsonObject& m);
std::optional<std::pair<qint64, quint16>> parseP2pInput(const QJsonObject& m);
std::optional<std::pair<qint64, quint32>> parseP2pHash(const QJsonObject& m);
// client->server parsers (server side / tests)
struct InputMsg { QString matchId; qint64 frame = 0; quint16 keys = 0; };
std::optional<InputMsg> parseInput(const QJsonObject& m);
// item_rejected arrives as error{code:"item_rejected", msg:<reason>}
QStringList itemRejectReasons();   // cooldown no_uses_left no_such_slot bad_target not_alive stale_frame
QJsonObject ping();
struct ResumedMsg { QString matchId; qint64 frame = 0; };
std::optional<ResumedMsg> parseResumed(const QJsonObject& m);
std::optional<EffectMsg> parseEffect(const QJsonObject& m);
struct ItemUseMsg { QString matchId, target; qint64 frame = 0; int slot = 0; };
std::optional<ItemUseMsg> parseItemUse(const QJsonObject& m);

// ---- P2P input with optional item use (lockstep; validated by both cores) ----
struct P2pItem { int slot = 0; QString target; };   // target: "self" | "enemy" | "ally"
struct P2pInputMsg { qint64 frame = 0; quint16 keys = 0; std::optional<P2pItem> item; };
QJsonObject p2pInput(qint64 frame, quint16 keys, const std::optional<P2pItem>& item);
std::optional<P2pInputMsg> parseP2pInputEx(const QJsonObject& m);

// ---- length-prefixed framing (4-byte big-endian length + compact JSON) ----
QByteArray frame(const QJsonObject& m);
QByteArray frameRaw(const QByteArray& body);   // 4-byte big-endian length + body
class RawFrameReader {
public:
    void append(const QByteArray& data) { if (!overflow_) buf_.append(data); }
    std::optional<QByteArray> next();
    bool overflow() const { return overflow_; }
    void clear() { buf_.clear(); overflow_ = false; }
private:
    QByteArray buf_; bool overflow_ = false;
};
class FrameReader {
public:
    void append(const QByteArray& data);
    // Next complete message. Malformed JSON frames are skipped (counted in badFrames()).
    std::optional<QJsonObject> next();
    bool overflow() const { return overflow_; }   // a declared length > kMaxFrameBytes: stream is poisoned
    int badFrames() const { return bad_; }
    void clear() { buf_.clear(); overflow_ = false; }
private:
    QByteArray buf_; bool overflow_ = false; int bad_ = 0;
};

}  // namespace blockclash::proto
