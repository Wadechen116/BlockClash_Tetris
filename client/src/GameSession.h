#pragma once
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonObject>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>
#include <functional>
#include <map>
#include <memory>
#include <QMap>
#include <vector>
#include <blockclash/Game.h>
#include <blockclash/MatchRules.h>
#include <blockclash/Protocol.h>
#include "KeyInput.h"
#include "NetClient.h"
#include "P2PSession.h"
#include "PlayerView.h"

// Drives local blockclash::Game instances at a fixed 60 Hz (QTimer + accumulator).
// Modes: Solo, VsCpu (CpuPlayer, garbage both ways), Online (server-authoritative: sends input,
// renders snaps; own field is a local prediction), P2P (lockstep through P2PSession, both peers
// simulate both games, slot 0 = host).
class GameSession : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(KeyInput* keys READ keys WRITE setKeys NOTIFY wiringChanged)
    Q_PROPERTY(NetClient* net READ net WRITE setNet NOTIFY wiringChanged)
    Q_PROPERTY(P2PSession* p2p READ p2p WRITE setP2p NOTIFY wiringChanged)
    Q_PROPERTY(int mode READ mode NOTIFY modeChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    Q_PROPERTY(bool dangerLoop READ dangerLoop NOTIFY dangerLoopChanged)   // drive AudioManager.dangerLoop
    Q_PROPERTY(bool paused READ paused NOTIFY runningChanged)
    Q_PROPERTY(bool stalled READ stalled NOTIFY stalledChanged)
    Q_PROPERTY(PlayerView* me READ me CONSTANT)
    Q_PROPERTY(QVariantList opponents READ opponents NOTIFY opponentsChanged)
    Q_PROPERTY(QString resultTitle READ resultTitle NOTIFY resultChanged)
    Q_PROPERTY(QString resultDetail READ resultDetail NOTIFY resultChanged)
    Q_PROPERTY(bool won READ won NOTIFY finished)
    Q_PROPERTY(int elapsedSeconds READ elapsedSeconds NOTIFY elapsedChanged)
    Q_PROPERTY(QString stallText READ stallText NOTIFY stalledChanged)
    Q_PROPERTY(QString modeLabel READ modeLabel NOTIFY modeLabelChanged)
    Q_PROPERTY(bool authoritative READ authoritative NOTIFY authoritativeChanged)
    Q_PROPERTY(QVariantList activeEffects READ activeEffects NOTIFY effectsChanged)
    Q_PROPERTY(int myTeam READ myTeam NOTIFY opponentsChanged)
    Q_PROPERTY(QVariantList itemSlots READ itemSlots NOTIFY itemSlotsChanged)
    Q_PROPERTY(bool itemsActive READ itemsActive NOTIFY modeChanged)
    Q_PROPERTY(int countdown READ countdown NOTIFY countdownChanged)
    // short-session goals on Solo: 0 free play, 1 Sprint 40 lines, 2 Ultra 2 minutes
    Q_PROPERTY(int goal READ goal NOTIFY modeChanged)
    Q_PROPERTY(QString settleState READ settleState NOTIFY settlementChanged)   // online: 結算中 until match_settled
    Q_PROPERTY(QVariantMap resultStats READ resultStats NOTIFY resultChanged)
    Q_PROPERTY(int frame READ frameCount NOTIFY elapsedChanged)
public:
    enum Mode { Idle, Solo, VsCpu, Online, P2P, Demo };
    Q_ENUM(Mode)

    explicit GameSession(QObject* parent = nullptr);
    ~GameSession() override;

    KeyInput* keys() const { return keys_; }
    void setKeys(KeyInput* k);
    NetClient* net() const { return net_; }
    void setNet(NetClient* n);
    P2PSession* p2p() const { return p2p_; }
    void setP2p(P2PSession* p);

    int mode() const { return mode_; }
    bool running() const { return running_; }
    bool paused() const { return paused_; }
    bool stalled() const { return stalled_; }
    PlayerView* me() const { return me_; }
    QVariantList opponents() const;
    QString resultTitle() const { return resultTitle_; }
    QString resultDetail() const { return resultDetail_; }
    bool won() const { return won_; }
    int elapsedSeconds() const { return int(frame_ / blockclash::kTicksPerSecond); }
    QString modeLabel() const;
    QString stallText() const { return stallText_; }

    static constexpr int kRollbackFrames = 240;   // 4 s of local prediction can be corrected
    int predictedEffects() const { return predictedEffects_; }   // effects on my field applied by local prediction (I-19)
    bool authoritative() const { return authoritative_; }
    QVariantList activeEffects() const;
    int myTeam() const { return myTeam_; }
    int rollbacks() const { return rollbacks_; }
    int mismatches() const { return mismatches_; }
    Q_INVOKABLE bool useItem(int slot, const QString& target = {});
    QVariantList itemSlots() const { return itemSlots_; }
    // catalog `rules` items [{sku,itemId,kind,cooldownFrames,durationFrames,target}] from NetClient
    Q_INVOKABLE void setCatalogRules(const QVariantList& items, const QString& rulesVersion = QString());
    // online: match_found.rulesDocVersion differs from the shop_catalog rules document -> items disabled
    Q_PROPERTY(bool itemRulesMismatch READ itemRulesMismatch NOTIFY itemSlotsChanged)
    bool itemRulesMismatch() const { return itemRulesMismatch_; }
    bool itemsActive() const { return itemsActive_; }
    int countdown() const { return countdown_; }
    void setCountdownEnabled(bool b) { countdownEnabled_ = b; }
    int suspiciousEvents() const { return suspicious_; }
    QJsonObject settlement() const { return settlement_; }
    uint32_t pairHash() const;
    static QString effectKindName(int kind);
    // Spectator demo: every field (yours included) is CPU-driven, items used automatically; labelled as a demo.
    Q_INVOKABLE void startDemo(int teamSize);
    Q_INVOKABLE void startSolo();
    Q_INVOKABLE void startSprint();   // 40 lines, time attack, PB saved locally
    Q_INVOKABLE void startUltra();    // 2-minute score attack, PB saved locally
    Q_INVOKABLE void replay();
    Q_INVOKABLE QVariantList clearedRowTypes(int row) const;   // valid inside the cleared() handler
    // screenshot/demo aid: an Expert CPU plays the local Solo field (never used for scored PBs)
    Q_INVOKABLE void setAutoPilot(bool on) { autoPilot_ = on; }
    // test-only: fixed seed for the next local start (0 = random); allow the auto-pilot to record PBs
    void debugSetup(quint64 seed, bool pilotRecordsPb) { testSeed_ = seed; pilotRecordsPb_ = pilotRecordsPb; }   // C++ only (not Q_INVOKABLE, not a slot): unreachable from QML
    // test-only (C++ only): deterministic P2P lockstep without a network session. host/guest tickets (both or
    // neither) enable items exactly as onP2pStarted does; debugP2pFrame runs one lockstep frame and returns
    // false once a field has topped out. p2pRowsForTest() is the settlement input log built so far.
    void debugStartP2p(quint64 seed, bool isHost, const bcp2p::Ticket* host, const bcp2p::Ticket* guest);
    bool debugP2pFrame(quint16 k0, const std::optional<blockclash::proto::P2pItem>& i0,
                       quint16 k1, const std::optional<blockclash::proto::P2pItem>& i1);
    QJsonArray p2pRowsForTest() const { return p2pRows_; }
    // test-only (C++ only): replace the local P2P input (keys + item) scheduled for each lockstep frame with a
    // pure function of that frame number, so a live two-peer match is deterministic regardless of network
    // timing. Empty (default) = keyboard/touch input and useItem(), unchanged.
    void setP2pInputScriptForTest(std::function<P2PSession::InputRec(qint64 frame)> f) { p2pScript_ = std::move(f); }
    QString finalStateHashForTest() const { return finalStateHashHex(); }
    QByteArray stateBytesForTest(int p) const { const auto b = games_[size_t(p)]->stateBytes(); return QByteArray(reinterpret_cast<const char*>(b.data()), qsizetype(b.size())); }
    Q_INVOKABLE static QVariantMap personalBests();
    enum Goal { GoalNone = 0, GoalSprint = 1, GoalUltra = 2 };
    Q_ENUM(Goal)
    static constexpr int kSprintLines = 40;
    static constexpr int kUltraFrames = 120 * 60;
    int goal() const { return goal_; }
    QString settleState() const { return settleState_; }
    QVariantMap resultStats() const { return resultStats_; }
    int frameCount() const { return int(frame_); }
    bool dangerLoop() const { return dangerLoop_; }
    static constexpr int kComboSoundSteps = 8;   // assets/audio/manifest.json sfx.combo1..sfx.combo8
    static QString comboSoundId(int combo);
    Q_INVOKABLE void startVsCpu(int difficulty);   // 0 Easy .. 3 Expert
    Q_INVOKABLE void togglePause();
    Q_INVOKABLE void quit();                        // forfeit / leave

    // headless test hook: advance n frames immediately
    Q_INVOKABLE void advanceFrames(int n) { for (int i = 0; i < n && running_ && !paused_; ++i) stepOnce(); }   // respects pause

signals:
    void wiringChanged();
    void modeChanged();
    void runningChanged();
    void stalledChanged();
    void opponentsChanged();
    void tick();
    void started();
    void finished();
    void resultChanged();      // result texts (also re-emitted after a language switch)
    void modeLabelChanged();
    void errorMessage(const QString& message);
    void elapsedChanged();
    void sound(const QString& name);   // hook for Feedback::play
    void haptic(int ms);               // hook for Feedback::vibrate
    void authoritativeChanged();
    void cleared(int lines, const QVariantList& rows, bool tSpin, bool tSpinMini, bool backToBack, bool perfectClear, int combo);
    void hardDropped(int x0, int x1, int fromRow, int toRow);
    void pieceLocked(const QVariantList& cells);   // landing cells {x,y} for the lock flash
    void itemCast(int fromView, int toView, const QString& kind);   // view: -1 = me, >=0 opponent index
    void countdownChanged();
    void effectsChanged();
    void effectApplied(const QVariantMap& effect);
    void itemSlotsChanged();
    void settlementFailed(const QString& reason);
    void settlementChanged();
    void settlementReady(const QJsonObject& payload);
    void dangerLoopChanged();

private:
    void begin(Mode m);
    void onTimer();
    void stepOnce();
    bool stepLocalPair(uint16_t k0, uint16_t k1, uint64_t matchFrame);
    void routeAttacks(const std::vector<int>& attack, uint64_t frameBefore);
    void resetRouter(const std::vector<int>& teamOf);
    // Translated texts are kept as generators so a language switch (QEvent::LanguageChange) rebuilds them.
    using TrFn = std::function<QString()>;
    void finish(TrFn title, TrFn detail, bool won);
    void finish(const QString& title, const QString& detail, bool won) { finish([title] { return title; }, [detail] { return detail; }, won); }
    void setSettle(TrFn f) { settleFn_ = std::move(f); settleState_ = settleFn_ ? settleFn_() : QString(); emit settlementChanged(); }
    void retranslate();
protected:
    bool eventFilter(QObject* o, QEvent* e) override;
private:
    void clearOpponents();
    PlayerView* addOpponent(const QString& id, const QString& name, int team);
    uint16_t localKeys() const { return keys_ ? uint16_t(keys_->mask()) : 0; }
    void setStalled(bool s, TrFn f = {}) { const QString text = f ? f() : QString(); if (s != stalled_ || text != stallText_) { stalled_ = s; stallText_ = text; stallFn_ = std::move(f); emit stalledChanged(); } }
    blockclash::Settings mySettings() const;
    void syncTiming();
    void localFeedback(const blockclash::Game& g, bool locked, uint16_t keys, int pendingBefore);
    void capture(const blockclash::Game& g);

    // online
    void onMatchFound(const blockclash::proto::MatchFound& m);
    void onSnap(const blockclash::proto::Snap& s);
    void onGarbage(const blockclash::proto::GarbageMsg& g);
    void onMatchEnd(const blockclash::proto::MatchEnd& e);
    void onMatchSettled(const blockclash::proto::MatchSettled& st);
    void onEffect(const blockclash::proto::EffectMsg& e);
    void stepOnline();
    void setAuthoritative(bool a);
    static QByteArray visibleBoard(const blockclash::Game& g);
    void applyGarbageAt(blockclash::Game& g, qint64 count);
    qint64 serverFrameEstimate() const;
    // p2p
    void onP2pStarted(quint64 seed, bool isHost);
    void stepP2p();
    void stepDemo();
    int applyItemUse(int player, const blockclash::proto::P2pItem& item);
    bool p2pFrame(const P2PSession::InputRec& in0, const P2PSession::InputRec& in1);
    void setupP2pGames(quint64 seed, bool isHost, const blockclash::Settings& mine, const blockclash::Settings& theirs,
                       const bcp2p::Ticket* own, const bcp2p::Ticket* peer);
    void refreshItemSlots();
    void buildSettlement(int winner);

    QPointer<KeyInput> keys_;
    QPointer<NetClient> net_;
    QPointer<P2PSession> p2p_;
    QTimer timer_;
    QElapsedTimer clock_;
    qint64 lastNs_ = 0, accNs_ = 0;
    Mode mode_ = Idle;
    bool running_ = false, paused_ = false, stalled_ = false, won_ = false;
    QString resultTitle_, resultDetail_, stallText_;
    int goal_ = GoalNone;
    QString settleState_;
    TrFn titleFn_, detailFn_, settleFn_, stallFn_;
    std::function<QStringList()> tipsFn_;
    QString myNameShown_;   // the translated "you" label currently on me_ (re-translated on language switch)
    bool autoPilot_ = false, pilotRecordsPb_ = false;
    quint64 testSeed_ = 0;
    bool dangerLoop_ = false;
    int predictedEffects_ = 0;
    void updateDangerLoop();
    std::unique_ptr<blockclash::CpuPlayer> pilot_;
    int lastMode_ = 0, lastGoal_ = GoalNone;
    QVariantMap resultStats_;
    struct SessionStats { int pieces = 0, holds = 0, maxCombo = 0, quads = 0, tspins = 0, hardDrops = 0, softDropFrames = 0; } st_;
    void startSoloGoal(int goal);
    void finishSolo(const blockclash::Game& g, bool completed);
    uint16_t prevKeys_ = 0;
    bool wasGrounded_ = false;
    std::vector<uint8_t> prevBoard_;
    QVector<PlayerView::Pt> prevGhost_, prevActive_;
    int prevType_ = 0;
    int countdown_ = 0, countdownFrames_ = 0;
    bool countdownEnabled_ = true;
    int lastElapsed_ = -1;
    bool onlineSuspended_ = false;
    PlayerView* me_ = nullptr;
    QList<PlayerView*> opp_;
    std::vector<std::unique_ptr<blockclash::Game>> games_;   // [0]=me (Solo/VsCpu/Online) or host (P2P)
    std::unique_ptr<blockclash::CpuPlayer> cpu_;
    std::unique_ptr<blockclash::GarbageRouter> router_;
    std::vector<std::unique_ptr<blockclash::CpuPlayer>> demoCpu_;
    int demoTeam_ = 1;
    uint64_t seed_ = 0, frame_ = 0;
    int cpuDifficulty_ = 1;
    // online
    QString matchId_, myId_;
    int myTeam_ = 0;
    bool authoritative_ = false;
    std::unique_ptr<blockclash::Game> confirmed_;
    qint64 confFrame_ = 0, lastSnapFrame_ = -1;
    QElapsedTimer snapClock_;
    QMap<qint64, uint16_t> inputLog_;
    std::multimap<qint64, std::pair<int, uint32_t>> garbageEvents_;
    std::multimap<qint64, blockclash::Effect> effectEvents_;   // effects on MY field, keyed by count (apply before step)
    void applyEffectsAt(blockclash::Game& g, qint64 count);
    void replayPrediction();
    std::optional<blockclash::Effect> predictableEffect(const blockclash::proto::EffectMsg& e) const;
    QHash<qint64, QByteArray> boardHist_;
    QVariantList effects_;
    int rollbacks_ = 0, mismatches_ = 0;
    // p2p
    int mySlot_ = 0;
    qint64 localSent_ = 0;
    int stallFrames_ = 0;
    QHash<qint64, P2PSession::InputRec> localInputs_;
    std::optional<blockclash::proto::P2pItem> pendingItem_;
    blockclash::ItemRules rules_;
    bool itemsActive_ = false;
    int suspicious_ = 0;
    QHash<QString, int> catalogSkuToItem_;
    QHash<QString, QVariantMap> catalogSkuRule_;   // sku -> rules.items entry (online hotbar definitions)
    QString catalogRulesVersion_;
    QHash<int, QString> catalogItemKind_;   // from catalog `rules` (online hotbar + P2P cross-check)
    QJsonArray p2pRows_;
    std::function<P2PSession::InputRec(qint64)> p2pScript_;   // test-only, see setP2pInputScriptForTest
    bool peerEnded_ = false;   // canonical input log rows
    static constexpr quint64 kP2pMaxFrames = 54000;
    QString finalStateHashHex() const;
    bool isHostSide() const { return mySlot_ == 0; }
    QJsonObject settlement_;
    QVariantList itemSlots_;
    struct OnlineItem { int slot; int itemId; int uses; int cooldownMax; qint64 cooldownUntilFrame; QString kind; QString sku; };
    bool itemRulesMismatch_ = false;
    QList<OnlineItem> onlineItems_;
};
