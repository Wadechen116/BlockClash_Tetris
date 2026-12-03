#include "GameSession.h"
#include <QCryptographicHash>
#include <QDataStream>
#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QLocale>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QSettings>
#include "PerfStats.h"
#include <blockclash/MatchRules.h>
#include "P2PCrypto.h"
#include <blockclash/Sha256.h>
#include <QJsonArray>
using namespace blockclash;
namespace P = blockclash::proto;

namespace {
constexpr qint64 kFrameNs = 1000000000LL / kTicksPerSecond;
constexpr int kMaxCatchUp = 5;
}

GameSession::GameSession(QObject* parent) : QObject(parent), me_(new PlayerView(this)) {
    timer_.setTimerType(Qt::PreciseTimer);
    timer_.setInterval(4);
    connect(&timer_, &QTimer::timeout, this, &GameSession::onTimer);
    connect(this, &GameSession::modeChanged, this, &GameSession::modeLabelChanged);
    if (qApp) qApp->installEventFilter(this);   // QEvent::LanguageChange -> rebuild cached texts
    connect(me_, &PlayerView::fxChanged, this, &GameSession::updateDangerLoop);
    connect(this, &GameSession::runningChanged, this, &GameSession::updateDangerLoop);
}
// Combo n (n >= 1 consecutive clears after the first) -> "sfx.combo<n>", clamped to the manifest ladder 1..8.
QString GameSession::comboSoundId(int combo) {
    return QStringLiteral("sfx.combo%1").arg(qBound(1, combo, kComboSoundSteps));
}
// sfx.danger is a looping sound (manifest loop:true): on while my stack is in the danger zone during an
// unpaused running game; off on drop below, pause, game end or quit. AudioManager owns the single instance.
void GameSession::updateDangerLoop() {
    const bool on = running_ && !paused_ && me_->danger();
    if (on == dangerLoop_) return;
    dangerLoop_ = on;
    emit dangerLoopChanged();
}
GameSession::~GameSession() = default;

bool GameSession::eventFilter(QObject* o, QEvent* e) {
    if (o == qApp && e->type() == QEvent::LanguageChange) retranslate();
    return QObject::eventFilter(o, e);
}
void GameSession::retranslate() {
    if (titleFn_) resultTitle_ = titleFn_();
    if (detailFn_) resultDetail_ = detailFn_();
    if (tipsFn_ && resultStats_.contains(QStringLiteral("tips"))) resultStats_.insert(QStringLiteral("tips"), tipsFn_());
    emit resultChanged();
    if (settleFn_) { settleState_ = settleFn_(); emit settlementChanged(); }
    if (stallFn_) { stallText_ = stallFn_(); emit stalledChanged(); }
    if (me_->name() == myNameShown_) { myNameShown_ = tr("你"); me_->setIdentity(me_->id(), myNameShown_, me_->team()); }
    emit modeLabelChanged();
}

void GameSession::setKeys(KeyInput* k) {
    if (keys_ == k) return;
    if (keys_) keys_->disconnect(this);
    keys_ = k;
    if (k) connect(k, &KeyInput::timingChanged, this, &GameSession::syncTiming);
    syncTiming();
    emit wiringChanged();
}
void GameSession::syncTiming() { if (p2p_ && keys_) p2p_->setLocalTiming(keys_->das(), keys_->arr()); }
Settings GameSession::mySettings() const {
    Settings s;
    if (keys_) { s.das = keys_->das(); s.arr = keys_->arr(); }
    return s;
}

// block types of a row as it was just before the last step (stack + the piece that locked), for clear dust tint
QVariantList GameSession::clearedRowTypes(int row) const {
    QVariantList out;
    if (row < 0 || row >= kRows || prevBoard_.size() < size_t(kCols * kRows)) return out;
    for (int x = 0; x < kCols; ++x) {
        int t = prevBoard_[size_t(row * kCols + x)];
        for (const auto& c : prevGhost_) if (c.x == x && c.y == row) t = prevType_;
        if (t > 0) out.append(t);
    }
    return out;
}
// Sound / haptic hooks for the local player's field.
void GameSession::capture(const Game& g) {
    const auto& b = g.board();
    prevBoard_.assign(b.begin(), b.begin() + qMin<size_t>(b.size(), size_t(kCols * kRows)));
    prevType_ = int(g.active().type);
    prevGhost_.clear();
    if (g.active().type != PieceType::None) for (const Cell& c : g.ghost().cells()) prevGhost_.append({c.x, c.y});
    prevActive_.clear();
    if (g.active().type != PieceType::None) for (const Cell& c : g.active().cells()) prevActive_.append({c.x, c.y});
}

// Sound / haptic / VFX hooks for the local player's field.
void GameSession::localFeedback(const Game& g, bool locked, uint16_t keys, int pendingBefore) {
    PerfStats::instance()->inputConsumed();   // input -> first simulated frame that saw it
    const uint16_t edge = keys & ~prevKeys_;
    prevKeys_ = keys;
    if (edge & InHold) ++st_.holds;
    if (edge & InHardDrop) ++st_.hardDrops;
    if (locked) {
        ++st_.pieces;
        const ClearEvent& c = g.lastClear();
        st_.maxCombo = qMax(st_.maxCombo, c.combo);
        if (c.lines >= 4) ++st_.quads;
    }
    if (edge & InHardDrop && !prevActive_.isEmpty() && !prevGhost_.isEmpty()) {
        int x0 = 99, x1 = -1, top = -1, bottom = 99;
        for (const auto& c : prevActive_) { x0 = qMin(x0, c.x); x1 = qMax(x1, c.x); top = qMax(top, c.y); }
        for (const auto& c : prevGhost_) bottom = qMin(bottom, c.y);
        if (top > bottom) emit hardDropped(x0, x1, qMin(top, kRows - 1), bottom);
    }
    // "land": the active piece just touched the floor/stack (active == ghost), i.e. lock delay starts
    const bool grounded = !locked && g.alive() && g.active().type != PieceType::None && [&] {
        const auto a = g.active().cells(); const auto gh = g.ghost().cells();
        for (int i = 0; i < 4; ++i) if (a[size_t(i)].x != gh[size_t(i)].x || a[size_t(i)].y != gh[size_t(i)].y) return false;
        return true;
    }();
    if (grounded && !wasGrounded_) emit sound(QStringLiteral("sfx.land"));
    wasGrounded_ = grounded;
    if (locked) {
        const ClearEvent& ce = g.lastClear();
        const int n = ce.lines;
        // the "thud": always on the lock frame, hard drop layered on top
        emit sound(QStringLiteral("sfx.lock"));
        if (edge & InHardDrop) emit sound(QStringLiteral("sfx.harddrop"));
        emit haptic(edge & InHardDrop ? 18 : 10);
        QVariantList cells;
        for (const auto& c : prevGhost_) cells.append(QVariantMap{{"x", c.x}, {"y", c.y}});
        emit pieceLocked(cells);
        if (n > 0) {
            // rows that were full in (board before + landing cells) are the cleared rows
            std::vector<uint8_t> b = prevBoard_;
            for (const auto& c : prevGhost_) if (c.x >= 0 && c.x < kCols && c.y >= 0 && c.y < kRows) b[size_t(c.y * kCols + c.x)] = 1;
            QVariantList rows;
            for (int y = 0; y < kRows && size_t(y * kCols + kCols) <= b.size(); ++y) {
                bool full = true;
                for (int x = 0; x < kCols; ++x) if (!b[size_t(y * kCols + x)]) { full = false; break; }
                if (full) rows.append(y);
            }
            emit cleared(n, rows, ce.tSpin, ce.tSpinMini, ce.backToBack, ce.perfectClear, ce.combo);
            if (ce.perfectClear) { emit sound(QStringLiteral("sfx.pc")); emit haptic(120); }
            else if (ce.tSpin) emit sound(QStringLiteral("sfx.tspin"));
            else emit sound(QStringLiteral("sfx.clear%1").arg(qBound(1, n, 4)));
            if (ce.combo >= 1) emit sound(comboSoundId(ce.combo));   // pitch ladder sfx.combo1..8
            if (n >= 4) emit haptic(60);
        }
    } else if (edge & InHold) emit sound(QStringLiteral("sfx.hold"));
    else if (edge & (InRotateCW | InRotateCCW | InRotate180)) emit sound(QStringLiteral("sfx.rotate"));
    else if (edge & (InLeft | InRight)) emit sound(QStringLiteral("sfx.move"));
    if (g.pendingGarbage() > pendingBefore) { emit sound(QStringLiteral("sfx.garbage")); emit haptic(40); }
}

void GameSession::setNet(NetClient* n) {
    if (net_ == n) return;
    if (net_) net_->disconnect(this);
    net_ = n;
    if (n) {
        connect(n, &NetClient::matchFound, this, &GameSession::onMatchFound);
        connect(n, &NetClient::snapReceived, this, &GameSession::onSnap);
        connect(n, &NetClient::garbageReceived, this, &GameSession::onGarbage);
        connect(n, &NetClient::matchEnded, this, &GameSession::onMatchEnd);
        connect(n, &NetClient::matchSettled, this, &GameSession::onMatchSettled);
        connect(n, &NetClient::effectReceived, this, &GameSession::onEffect);
        connect(n, &NetClient::catalogChanged, this, [this, n] { setCatalogRules(n->catalogRules(), n->rulesVersion()); });
        connect(n, &NetClient::matchConnectionLost, this, [this] {
            if (mode_ == Online && running_) { onlineSuspended_ = true; setStalled(true, [this] { return tr("連線中斷，重新連線中…（15 秒內可恢復）"); }); }
        });
        connect(n, &NetClient::matchResumed, this, [this](qint64) {
            // Our prediction is stale after an outage (server advanced without our inputs): finish the
            // match in authoritative-render mode, i.e. render our field from server snaps only.
            if (mode_ == Online && running_) { onlineSuspended_ = false; setAuthoritative(true); setStalled(false); }
        });
        connect(n, &NetClient::disconnectedDuringMatch, this, [this] {
            if (mode_ == Online && running_) finish([this] { return tr("連線中斷"); }, [this] { return tr("與伺服器的連線中斷，對局結束"); }, false);
        });
        connect(n, &NetClient::p2pPeer, this, [this, n](const QString& addr, int port, const QString& seed, bool host,
                                                         const QString& peerId, const QString&) {
            if (!p2p_) return;
            // Registered (backend) pairing: P2PTicketFlow starts the connection only after our ticket is issued.
            if (!n->p2pCode().isEmpty()) return;
            p2p_->setLocalPlayerId(n->playerId());
            p2p_->startFromSignalStr(addr, port, seed, host, peerId);
        });
    }
    emit wiringChanged();
}
void GameSession::setP2p(P2PSession* p) {
    if (p2p_ == p) return;
    if (p2p_) p2p_->disconnect(this);
    p2p_ = p;
    syncTiming();
    if (p) {
        connect(p, &P2PSession::started, this, &GameSession::onP2pStarted);
        connect(p, &P2PSession::failed, this, [this](const QString& msg) {
            if (mode_ == P2P && running_) finish([this] { return tr("連線錯誤"); }, [msg] { return msg; }, false);
        });
        // p2p_end may arrive before we have simulated the peer's final (top-out) frame: keep consuming the
        // inputs it already sent, so both peers reach the same deterministic result and settlement.
        connect(p, &P2PSession::peerEnded, this, [this] { if (mode_ == P2P && running_) peerEnded_ = true; });
    }
    emit wiringChanged();
}

QVariantList GameSession::opponents() const {
    QVariantList l; for (PlayerView* v : opp_) l.append(QVariant::fromValue(v)); return l;
}
QString GameSession::modeLabel() const {
    switch (mode_) {
    case Solo: return goal_ == GoalSprint ? tr("競速 40 行") : goal_ == GoalUltra ? tr("限時 2 分鐘") : tr("單人");
    case VsCpu: return tr("對戰電腦");
    case Online: return tr("線上對戰");
    case P2P: return tr("點對點");
    case Demo: return tr("展示（電腦對戰）");
    default: return {};
    }
}
void GameSession::clearOpponents() { qDeleteAll(opp_); opp_.clear(); emit opponentsChanged(); }
PlayerView* GameSession::addOpponent(const QString& id, const QString& name, int team) {
    auto* v = new PlayerView(this); v->setIdentity(id, name, team); opp_.append(v); return v;
}

void GameSession::begin(Mode m) {
    mode_ = m; frame_ = 0; paused_ = false; won_ = false; running_ = true; accNs_ = 0;
    prevKeys_ = 0; lastElapsed_ = -1; onlineSuspended_ = false; stallFrames_ = 0;
    // 3-2-1 start (local + P2P; online timing is the server's). Both P2P peers count 180 frames before
    // the first lockstep frame, so the countdown does not affect determinism.
    countdownFrames_ = (countdownEnabled_ && m != Online) ? 3 * kTicksPerSecond : 0;
    countdown_ = countdownFrames_ ? 3 : 0;
    emit countdownChanged();
    resultTitle_.clear(); resultDetail_.clear(); titleFn_ = detailFn_ = {}; tipsFn_ = {};
    if (!settleState_.isEmpty()) { settleFn_ = {}; settleState_.clear(); emit settlementChanged(); }
    setStalled(false);
    if (keys_) keys_->clear();
    emit modeChanged();
    emit runningChanged();
    emit opponentsChanged();
    clock_.start(); lastNs_ = clock_.nsecsElapsed();
    timer_.start();
    emit started();
}

void GameSession::startDemo(int teamSize) {
    quit();
    demoTeam_ = qBound(1, teamSize, 5);
    seed_ = testSeed_ ? testSeed_ : QRandomGenerator::global()->generate64();
    games_.clear(); demoCpu_.clear(); clearOpponents();
    rules_ = ItemRules::defaults();
    for (int i = 0; i < 2 * demoTeam_; ++i) {
        games_.push_back(std::make_unique<Game>(seed_ + uint64_t(i) * 7919));
        std::vector<LoadoutEntry> l;
        int slot = 0;
        for (const ItemDef& d : rules_.items) l.push_back({slot++, d.id, 3});
        games_.back()->setLoadout(l, rules_);
        demoCpu_.push_back(std::make_unique<CpuPlayer>(CpuPlayer::Difficulty(i % 2 ? 2 : 3), seed_ ^ uint64_t(i + 1)));
    }
    myTeam_ = 0;
    { std::vector<int> teams; for (int i = 0; i < 2 * demoTeam_; ++i) teams.push_back(i < demoTeam_ ? 0 : 1); resetRouter(teams); }
    me_->setIdentity(QStringLiteral("p0"), tr("你（電腦代打）"), 0);
    for (int i = 1; i < 2 * demoTeam_; ++i)
        addOpponent(QStringLiteral("p%1").arg(i), (i < demoTeam_ ? tr("隊友 %1") : tr("對手 %1")).arg(i < demoTeam_ ? i : i - demoTeam_ + 1), i < demoTeam_ ? 0 : 1);
    me_->updateFromGame(*games_[0]);
    for (int i = 1; i < 2 * demoTeam_; ++i) opp_[i - 1]->updateFromGame(*games_[size_t(i)]);
    begin(Demo);
}

void GameSession::stepDemo() {
    const int n = int(games_.size());
    auto teamOf = [this](int i) { return i < demoTeam_ ? 0 : 1; };
    // automatic item use: each player every ~4 s, deterministic from seed/frame
    for (int i = 0; i < n; ++i) {
        Game& g = *games_[size_t(i)];
        if (!g.alive() || (frame_ + uint64_t(i) * 37) % 240 != 0 || frame_ < 120) continue;
        const int slot = int((frame_ / 240 + uint64_t(i)) % rules_.items.size());
        const ItemDef* d = rules_.find(g.itemState(slot).itemId);
        if (!d) continue;
        const bool self = d->target == TargetRule::Self || d->target == TargetRule::Ally;
        const ItemUseResult r = g.tryUseItem(slot, g.frame(), self ? TargetRelation::Self : TargetRelation::Enemy);
        if (!r.ok()) continue;
        int t = i;
        if (!self) { for (int k = 1; k <= n; ++k) { const int c = (i + k) % n; if (teamOf(c) != teamOf(i) && games_[size_t(c)]->alive()) { t = c; break; } } }
        Effect eff = r.effect; eff.seed = itemEffectSeed(seed_, g.frame(), i, t);
        games_[size_t(t)]->applyEffect(eff);
        emit itemCast(i == 0 ? -1 : i - 1, t == 0 ? -1 : t - 1, effectKindName(int(r.effect.kind)));
    }
    const int pb = games_[0]->pendingGarbage(); capture(*games_[0]);
    std::vector<int> attack(size_t(n), 0);
    const uint64_t fb = games_[0]->frame();
    for (int i = 0; i < n; ++i) {
        Game& g = *games_[size_t(i)];
        if (!g.alive()) continue;
        const uint16_t k = demoCpu_[size_t(i)]->nextInput(g);
        const bool locked = g.step(k);
        if (i == 0) localFeedback(g, locked, k, pb);
        if (locked) attack[size_t(i)] = g.lastClear().attack;
    }
    routeAttacks(attack, fb);
    ++frame_;
    me_->updateFromGame(*games_[0]);
    for (int i = 1; i < n; ++i) opp_[i - 1]->updateFromGame(*games_[size_t(i)]);
    if (frame_ % 6 == 0) refreshItemSlots();
    bool alive[2] = {false, false};
    for (int i = 0; i < n; ++i) if (games_[size_t(i)]->alive()) alive[teamOf(i)] = true;
    const bool a0 = alive[0];
    if (!alive[0] || !alive[1]) finish([this, a0] { return a0 ? tr("勝利") : tr("落敗"); }, [this] { return tr("展示對局結束"); }, a0);
}

void GameSession::startSolo() { startSoloGoal(GoalNone); }
void GameSession::startSprint() { startSoloGoal(GoalSprint); }
void GameSession::startUltra() { startSoloGoal(GoalUltra); }
void GameSession::replay() {
    if (lastMode_ == VsCpu) startVsCpu(cpuDifficulty_);
    else startSoloGoal(lastGoal_);
}
QVariantMap GameSession::personalBests() {
    QSettings s;
    return {{"sprintMs", s.value(QStringLiteral("pb/sprint40ms"), 0).toLongLong()},
            {"ultraScore", s.value(QStringLiteral("pb/ultra2score"), 0).toLongLong()}};
}
// Results: a few headline numbers + 1-2 actionable tips (no long tables).
void GameSession::finishSolo(const Game& g, bool completed) {
    const qint64 ms = qint64(frame_) * 1000 / kTicksPerSecond;   // exact sim time, independent of render jitter
    QSettings set;
    QVariantMap r{{"goal", goal_}, {"timeMs", ms}, {"score", qint64(g.score())}, {"lines", g.lines()},
                  {"pieces", st_.pieces}, {"maxCombo", st_.maxCombo}, {"holds", st_.holds}, {"quads", st_.quads},
                  {"pps", ms > 0 ? double(st_.pieces) * 1000.0 / double(ms) : 0.0}, {"completed", completed}};
    bool newPb = false; qint64 pb = 0;
    if (goal_ == GoalSprint) {
        pb = set.value(QStringLiteral("pb/sprint40ms"), 0).toLongLong();
        if (completed && (!autoPilot_ || pilotRecordsPb_) && (pb == 0 || ms < pb)) { newPb = true; set.setValue(QStringLiteral("pb/sprint40ms"), ms); }
    } else if (goal_ == GoalUltra) {
        pb = set.value(QStringLiteral("pb/ultra2score"), 0).toLongLong();
        if (completed && (!autoPilot_ || pilotRecordsPb_) && qint64(g.score()) > pb) { newPb = true; set.setValue(QStringLiteral("pb/ultra2score"), qint64(g.score())); }
    }
    r.insert("previousBest", pb); r.insert("newBest", newPb);
    const double pps = r.value("pps").toDouble();
    const SessionStats st = st_; const int goal = goal_, lines = g.lines();
    tipsFn_ = [this, st, goal, lines, pps] {
        QStringList tips;
        if (st.pieces > 10 && st.hardDrops * 2 < st.pieces) tips << tr("多用硬降（⤓）直接落下，可明顯縮短時間");
        if (st.pieces > 10 && st.holds == 0) tips << tr("試著用「暫存」保留 I 方塊，等待四行消除的機會");
        if (goal == GoalUltra && st.quads == 0 && lines >= 8) tips << tr("一次消四行得分最高：先疊高 9 欄，留一欄給 I 方塊");
        if (st.maxCombo < 2 && lines >= 10) tips << tr("連續消行可累積連擊分數，盡量每塊都消一行");
        if (pps > 0 && pps < 1.2 && tips.size() < 2) tips << tr("目前每秒 %1 塊：先看「下一個」預覽，提早決定位置").arg(QLocale().toString(pps, 'f', 2));
        // always at least one concrete next step (fallback when no weakness rule fired)
        if (tips.isEmpty() && goal == GoalSprint) tips << tr("下一步：每秒 %1 塊，目標 %2 塊；盡量平鋪、少留洞").arg(QLocale().toString(pps, 'f', 2)).arg(QLocale().toString(pps + 0.3, 'f', 1));
        if (tips.isEmpty() && goal == GoalUltra) tips << tr("下一步：多做四行消除與連擊，分數成長最快");
        while (tips.size() > 2) tips.removeLast();
        return tips;
    };
    r.insert("tips", tipsFn_());
    r.insert("pbEligible", !autoPilot_ || pilotRecordsPb_);
    resultStats_ = r;
    const qint64 score = qint64(g.score()); const int level = g.level();
    if (goal_ == GoalSprint)
        finish([this, completed] { return completed ? tr("完成！") : tr("挑戰失敗"); },
               [this, completed, ms, lines] { return completed ? tr("40 行 %1 秒").arg(QLocale().toString(double(ms) / 1000.0, 'f', 2)) : tr("消行 %1 / %2").arg(lines).arg(kSprintLines); }, completed && newPb);
    else if (goal_ == GoalUltra)
        finish([this, completed] { return completed ? tr("時間到！") : tr("遊戲結束"); }, [this, score] { return tr("分數 %1").arg(QLocale().toString(score)); }, completed && newPb);
    else
        finish([this] { return tr("遊戲結束"); }, [this, score, lines, level] { return tr("分數 %1・消行 %2・等級 %3").arg(QLocale().toString(score)).arg(lines).arg(level); }, false);
}
void GameSession::startSoloGoal(int goal) {
    quit();
    goal_ = goal; lastGoal_ = goal; lastMode_ = Solo; st_ = {}; resultStats_.clear(); pilot_.reset();
    seed_ = testSeed_ ? testSeed_ : QRandomGenerator::global()->generate64();
    games_.clear(); games_.push_back(std::make_unique<Game>(seed_, mySettings()));
    cpu_.reset(); clearOpponents();
    me_->setIdentity(QString(), myNameShown_ = tr("你"), 0);
    me_->updateFromGame(*games_[0]);
    begin(Solo);
}

void GameSession::startVsCpu(int difficulty) {
    quit();
    goal_ = GoalNone; lastMode_ = VsCpu; st_ = {}; resultStats_.clear();
    cpuDifficulty_ = qBound(0, difficulty, 3);
    seed_ = testSeed_ ? testSeed_ : QRandomGenerator::global()->generate64();
    games_.clear();
    games_.push_back(std::make_unique<Game>(seed_, mySettings()));
    games_.push_back(std::make_unique<Game>(seed_));   // same piece sequence for fairness; CPU uses default timing
    cpu_ = std::make_unique<CpuPlayer>(CpuPlayer::Difficulty(cpuDifficulty_), seed_ ^ 0xA5A5A5A5ULL);
    resetRouter({0, 1});
    clearOpponents();
    const QString names[] = {tr("電腦（簡單）"), tr("電腦（普通）"), tr("電腦（困難）"), tr("電腦（專家）")};
    addOpponent(QStringLiteral("cpu"), names[cpuDifficulty_], 1);
    me_->setIdentity(QString(), myNameShown_ = tr("你"), 0);
    me_->updateFromGame(*games_[0]); opp_[0]->updateFromGame(*games_[1]);
    begin(VsCpu);
}

void GameSession::togglePause() {
    if (!running_ || (mode_ != Solo && mode_ != VsCpu)) return;   // network modes cannot pause
    paused_ = !paused_;
    if (!paused_) { lastNs_ = clock_.nsecsElapsed(); accNs_ = 0; }
    emit runningChanged();
}

void GameSession::quit() {
    if (running_) {
        if (mode_ == Online && net_) net_->sendForfeit(matchId_);
        if (mode_ == P2P && p2p_) p2p_->close();
    }
    timer_.stop();
    mySlot_ = 0; itemsActive_ = false;
    if (!itemSlots_.isEmpty()) { itemSlots_.clear(); emit itemSlotsChanged(); }
    const bool was = running_;
    running_ = false; paused_ = false;
    if (was) emit runningChanged();
    if (mode_ != Idle) { mode_ = Idle; emit modeChanged(); }
}

void GameSession::onTimer() {
    if (!running_) { timer_.stop(); return; }
    const qint64 now = clock_.nsecsElapsed();
    if (paused_) { lastNs_ = now; return; }
    accNs_ += now - lastNs_; lastNs_ = now;
    int steps = 0;
    while (accNs_ >= kFrameNs && running_) {
        accNs_ -= kFrameNs;
        stepOnce();
        if (++steps >= kMaxCatchUp) { accNs_ = 0; break; }   // drop time after long stalls (e.g. window drag)
    }
    if (steps) {
        emit tick();
        const int e = elapsedSeconds();
        if (e != lastElapsed_) { lastElapsed_ = e; emit elapsedChanged(); }
    }
}

// Garbage routing / hole seeds use core MatchRules (identical to the server and the replay verifier).
// `frame` passed to garbageHoleSeed is Game::frame() before the step that produced the attack.
void GameSession::routeAttacks(const std::vector<int>& attack, uint64_t frameBefore) {
    const int n = int(games_.size());
    for (int from = 0; from < n; ++from) {
        if (attack[size_t(from)] <= 0) continue;
        std::vector<bool> can(static_cast<size_t>(n), false);
        for (int i = 0; i < n; ++i) can[size_t(i)] = games_[size_t(i)]->alive();
        const int to = router_ ? router_->pickTarget(from, can) : -1;
        if (to < 0) continue;
        games_[size_t(to)]->receiveGarbage(attack[size_t(from)], garbageHoleSeed(seed_, frameBefore, from, to));
        router_->noteAttack(from, to);
    }
}
void GameSession::resetRouter(const std::vector<int>& teamOf) {
    router_ = std::make_unique<GarbageRouter>(GarbageStrategy::Rotate, seed_, teamOf);
}

// Two-player frame in the exact order of the server's MatchSim::step (server/src/MatchSim.cpp), which the
// live server and the P2P replay verifier both run: canReceive is sampled once before any step; players
// step in index order and each attack is routed + received immediately (so player 0's garbage reaches
// player 1 before player 1 steps in the same frame). `matchFrame` is the match frame being simulated.
bool GameSession::stepLocalPair(uint16_t k0, uint16_t k1, uint64_t matchFrame) {
    const uint16_t keys[2] = {k0, k1};
    std::vector<bool> can{games_[0]->alive(), games_[1]->alive()};
    bool locked[2] = {false, false};
    for (int i = 0; i < 2; ++i) {
        Game& g = *games_[size_t(i)];
        if (!g.alive()) continue;
        locked[i] = g.step(keys[i]);
        if (!locked[i]) continue;
        const int attack = g.lastClear().attack;
        if (attack <= 0 || !router_) continue;
        const int t = router_->pickTarget(i, can);
        if (t < 0) continue;
        games_[size_t(t)]->receiveGarbage(attack, garbageHoleSeed(seed_, matchFrame, i, t));
        router_->noteAttack(i, t);
    }
    return locked[mySlot_ == 0 ? 0 : 1];   // whether *my* piece locked (slot 0 outside P2P)
}

void GameSession::stepOnce() {
    if (countdownFrames_ > 0) {
        --countdownFrames_;
        const int c = (countdownFrames_ + kTicksPerSecond - 1) / kTicksPerSecond;
        if (c != countdown_) { countdown_ = c; emit countdownChanged(); emit sound(c > 0 ? QStringLiteral("ui.click") : QStringLiteral("ui.confirm")); }
        return;
    }
    switch (mode_) {
    case Solo: {
        Game& g = *games_[0];
        if (autoPilot_ && !pilot_) pilot_ = std::make_unique<CpuPlayer>(CpuPlayer::Difficulty(3), seed_ ^ 0x5EED);
        const uint16_t k = autoPilot_ ? pilot_->nextInput(g) : localKeys(); const int pb = g.pendingGarbage(); capture(g);
        const bool locked = g.step(k); ++frame_;
        localFeedback(g, locked, k, pb);
        me_->updateFromGame(g);
        if (goal_ == GoalSprint && g.lines() >= kSprintLines) finishSolo(g, true);
        else if (goal_ == GoalUltra && frame_ >= uint64_t(kUltraFrames)) finishSolo(g, true);
        else if (!g.alive()) finishSolo(g, goal_ == GoalNone);
        break;
    }
    case VsCpu: {
        const uint16_t ck = games_[1]->alive() ? cpu_->nextInput(*games_[1]) : 0;
        const uint16_t k = localKeys(); const int pb = games_[0]->pendingGarbage(); capture(*games_[0]);
        const bool locked = stepLocalPair(k, ck, games_[0]->frame()); ++frame_;
        localFeedback(*games_[0], locked, k, pb);
        me_->updateFromGame(*games_[0]); opp_[0]->updateFromGame(*games_[1]);
        const bool meDead = !games_[0]->alive(), cpuDead = !games_[1]->alive();
        if (meDead || cpuDead) {
            const qint64 sc = qint64(games_[0]->score()); const int ln = games_[0]->lines();
            const TrFn d = [this, sc, ln] { return tr("分數 %1・消行 %2").arg(QLocale().toString(sc)).arg(ln); };
            if (meDead && cpuDead) finish([this] { return tr("平手"); }, d, false);
            else finish([this, cpuDead] { return cpuDead ? tr("勝利") : tr("落敗"); }, d, cpuDead);
        }
        break;
    }
    case Online: stepOnline(); break;
    case P2P: stepP2p(); break;
    case Demo: stepDemo(); break;
    default: break;
    }
}

void GameSession::finish(TrFn title, TrFn detail, bool w) {
    if (!running_) return;
    timer_.stop();
    running_ = false; paused_ = false; won_ = w;
    titleFn_ = std::move(title); detailFn_ = std::move(detail);
    resultTitle_ = titleFn_ ? titleFn_() : QString(); resultDetail_ = detailFn_ ? detailFn_() : QString();
    setStalled(false);
    if (mode_ == P2P && p2p_) { p2p_->sendEnd(); p2p_->markEnded(); }
    if (mode_ == Online && net_) net_->endMatch();
    emit runningChanged();
    emit resultChanged();
    emit finished();
    emit sound(w ? QStringLiteral("music.victory") : QStringLiteral("music.defeat"));
    emit haptic(w ? 80 : 150);
}

// ---------------- online ----------------
void GameSession::onMatchFound(const P::MatchFound& m) {
    if (m.resume && mode_ == Online && running_ && m.matchId == matchId_) {
        // reconnect re-send: our prediction may have diverged while offline -> render from snaps
        setAuthoritative(true);
        onlineSuspended_ = false;
        return;
    }
    quit();
    matchId_ = m.matchId; myId_ = m.youId; myTeam_ = m.youTeam; seed_ = m.seed;
    games_.clear(); games_.push_back(std::make_unique<Game>(seed_, mySettings()));
    cpu_.reset(); clearOpponents();
    QString myName = tr("你");
    for (const auto& p : m.players) {
        if (p.playerId == myId_) { myName = p.name.isEmpty() ? myName : p.name; continue; }
        if (opp_.size() >= 9) break;
        addOpponent(p.playerId, p.name.isEmpty() ? p.playerId.left(8) : p.name, p.team);
    }
    // allies first, then enemies
    confirmed_ = std::make_unique<Game>(*games_[0]); confFrame_ = 0;
    inputLog_.clear(); garbageEvents_.clear(); effectEvents_.clear(); boardHist_.clear(); effects_.clear(); predictedEffects_ = 0;
    lastSnapFrame_ = -1; snapClock_.invalidate(); rollbacks_ = 0; mismatches_ = 0;
    authoritative_ = false; emit authoritativeChanged(); emit effectsChanged();
    std::stable_sort(opp_.begin(), opp_.end(), [this](PlayerView* a, PlayerView* b) {
        return (a->team() == myTeam_) > (b->team() == myTeam_);
    });
    me_->setIdentity(myId_, myName, myTeam_);
    me_->updateFromGame(*games_[0]);
    // server-assigned loadout (items work in all online modes); counts mirror server effect events
    onlineItems_.clear();
    // definitions come from shop_catalog.rules by sku; a different rules document version fails closed
    itemRulesMismatch_ = !m.rulesDocVersion.isEmpty() && !catalogRulesVersion_.isEmpty() && m.rulesDocVersion != catalogRulesVersion_;
    if (itemRulesMismatch_) qWarning() << "items disabled: match rulesDocVersion" << m.rulesDocVersion << "!= catalog" << catalogRulesVersion_;
    for (const auto& li : m.items) {
        if (itemRulesMismatch_) break;
        const ItemDef* d = rules_.find(uint16_t(li.itemId));
        const QVariantMap rule = catalogSkuRule_.value(li.sku);
        if (!rule.isEmpty() && rule.value("itemId").toInt() != li.itemId) {   // sku/itemId disagree -> flag, skip slot
            qWarning() << "items: sku" << li.sku << "maps to" << rule.value("itemId") << "not" << li.itemId; itemRulesMismatch_ = true; continue;
        }
        const QString kind = !rule.isEmpty() ? rule.value("kind").toString()
                           : catalogItemKind_.value(li.itemId, d ? effectKindName(int(d->kind)) : QString());   // older server: by itemId
        const int cdDef = !rule.isEmpty() ? rule.value("cooldownFrames").toInt() : (d ? int(d->cooldownFrames) : 0);
        onlineItems_.append(OnlineItem{li.slot, li.itemId, li.uses, li.cooldown > 0 ? li.cooldown : cdDef, 0, kind, li.sku});
    }
    begin(Online);
    if (m.resume) setAuthoritative(true);   // joined mid-match (app restart) -> snaps are the truth
    refreshItemSlots();
}
// Online model (see client/README notes in docs/ISSUES.md):
//  * frame counts are "steps completed"; input{frame:f} carries the keys for step f (0-based);
//    garbage{frame:f, readyFrame:r} is queued on our field right after our step r-1 completes (count reaches r);
//    r = f, or f+1 when the attacker's player index is higher than ours (MatchSim steps in index order, I-31);
//    snap{frame:S} shows the state after S steps.
//  * Predict mode: we simulate our own field locally from the match seed. Garbage that arrives for a
//    frame we already simulated triggers a rollback to the confirmed copy + replay of logged inputs.
//    Our board is compared with every own snap; any mismatch, or garbage older than the rollback
//    window, switches to authoritative-render mode (field drawn from snaps only) for the rest of the match.
void GameSession::setAuthoritative(bool a) {
    if (a == authoritative_) return;
    authoritative_ = a;
    emit authoritativeChanged();
}
QByteArray GameSession::visibleBoard(const Game& g) {
    const auto& b = g.board();
    return QByteArray(reinterpret_cast<const char*>(b.data()), int(qMin<size_t>(b.size(), size_t(kCols * kRows))));
}
void GameSession::applyGarbageAt(Game& g, qint64 count) {
    const auto range = garbageEvents_.equal_range(count);
    for (auto it = range.first; it != range.second; ++it) g.receiveGarbage(it->second.first, it->second.second);
}
// Server order for frame f (server/src/MatchRoom.cpp tickOnce): item uses -> MatchSim::useItem -> applyEffect on
// the target while every field is at frame f, then step f. Here: effects keyed by count f are applied right
// before step f (garbage keyed by f was already applied after step f-1, as on the server).
void GameSession::applyEffectsAt(Game& g, qint64 count) {
    const auto range = effectEvents_.equal_range(count);
    for (auto it = range.first; it != range.second; ++it) g.applyEffect(it->second);
}
// Rebuild the predicted field from the confirmed copy: replay logged inputs with garbage + effects.
void GameSession::replayPrediction() {
    auto re = std::make_unique<Game>(*confirmed_);
    for (qint64 c = confFrame_; c < qint64(frame_); ++c) {
        applyEffectsAt(*re, c);
        if (re->alive()) re->step(inputLog_.value(c));
        applyGarbageAt(*re, c + 1);
        boardHist_.insert(c + 1, visibleBoard(*re));
    }
    games_[0] = std::move(re);
    ++rollbacks_;
    me_->updateFromGame(*games_[0]);
}
// I-19: an effect on MY field can be predicted only if it is fully determined by the wire message + core rules:
// the message carries kind / frame / durationFrames / lines but not itemId / magnitude / stack, so those come
// from the core table entry of that kind, and the message's durationFrames (and the shop catalog rule of that
// kind, when present) must agree with it. InstantGarbage needs the server's player indices for its hole seed
// (itemEffectSeed), which the protocol does not define -> not predictable. Rejected effects changed nothing.
std::optional<Effect> GameSession::predictableEffect(const P::EffectMsg& e) const {
    if (e.rejected || itemRulesMismatch_) return std::nullopt;
    static const ItemRules core = ItemRules::defaults();
    const ItemDef* def = nullptr;
    for (const auto& d : core.items) if (effectKindName(int(d.kind)) == e.kind) { def = &d; break; }
    if (!def || def->kind == EffectKind::InstantGarbage || def->durationFrames != e.durationFrames) return std::nullopt;
    for (const auto& rule : catalogSkuRule_) {
        if (rule.value("kind").toString() != e.kind) continue;
        if (rule.value("itemId").toInt() != def->id || rule.value("durationFrames").toInt() != def->durationFrames ||
            (rule.contains("magnitude") && rule.value("magnitude").toInt() != def->magnitude))
            return std::nullopt;
    }
    Effect x;
    x.kind = def->kind; x.itemId = def->id; x.startFrame = uint64_t(e.frame); x.durationFrames = e.durationFrames;
    x.magnitude = def->magnitude; x.stack = def->stack; x.seed = 0;   // seed is used by InstantGarbage only
    return x;
}
qint64 GameSession::serverFrameEstimate() const {
    if (lastSnapFrame_ < 0 || !snapClock_.isValid()) return qint64(frame_);
    return lastSnapFrame_ + snapClock_.elapsed() * kTicksPerSecond / 1000;
}
void GameSession::stepOnline() {
    if (onlineSuspended_ || games_.empty()) return;
    const uint16_t k = localKeys();
    if (authoritative_) {
        if (net_) net_->sendInput(matchId_, serverFrameEstimate(), k);
        ++frame_;
        if (frame_ % 6 == 0 && !onlineItems_.isEmpty()) refreshItemSlots();
        return;   // rendering comes from onSnap
    }
    Game& g = *games_[0];
    const int pb = g.pendingGarbage(); capture(g);
    if (net_) net_->sendInput(matchId_, qint64(frame_), k);
    inputLog_.insert(qint64(frame_), k);
    applyEffectsAt(g, qint64(frame_));
    const bool locked = g.alive() && g.step(k);
    ++frame_;
    applyGarbageAt(g, qint64(frame_));
    boardHist_.insert(qint64(frame_), visibleBoard(g));
    boardHist_.remove(qint64(frame_) - kRollbackFrames - 1);
    // keep the confirmed copy kRollbackFrames behind
    while (qint64(frame_) - confFrame_ > kRollbackFrames) {
        applyEffectsAt(*confirmed_, confFrame_);
        if (confirmed_->alive()) confirmed_->step(inputLog_.value(confFrame_));
        inputLog_.remove(confFrame_);
        ++confFrame_;
        applyGarbageAt(*confirmed_, confFrame_);
        garbageEvents_.erase(garbageEvents_.begin(), garbageEvents_.lower_bound(confFrame_));
        effectEvents_.erase(effectEvents_.begin(), effectEvents_.lower_bound(confFrame_));
    }
    localFeedback(g, locked, k, pb);
    me_->updateFromGame(g);
    if (frame_ % 6 == 0 && !onlineItems_.isEmpty()) refreshItemSlots();
}
void GameSession::onSnap(const P::Snap& s) {
    if (mode_ != Online || !running_ || s.matchId != matchId_) return;
    lastSnapFrame_ = s.frame; snapClock_.start();
    for (const auto& p : s.players) {
        if (p.playerId == myId_) {
            if (authoritative_) {
                me_->updateFromSnap(p.board, p.hold, p.next, p.score, p.lines, p.pendingGarbage, p.alive);
                me_->setServerFx(p.previewHidden, p.holdLocked, p.boardShake, p.shield, p.connected);
            } else if (boardHist_.contains(s.frame) && boardHist_.value(s.frame) != p.board) {
                ++mismatches_;
                setAuthoritative(true);
                me_->updateFromSnap(p.board, p.hold, p.next, p.score, p.lines, p.pendingGarbage, p.alive);
            }
            continue;
        }
        for (PlayerView* v : opp_)
            if (v->id() == p.playerId) {
                v->updateFromSnap(p.board, p.hold, p.next, p.score, p.lines, p.pendingGarbage, p.alive);
                v->setServerFx(p.previewHidden, p.holdLocked, p.boardShake, p.shield, p.connected);
                break;
            }
    }
}
void GameSession::onGarbage(const P::GarbageMsg& g) {
    if (mode_ != Online || !running_ || g.matchId != matchId_ || g.to != myId_ || games_.empty() || g.lines <= 0) return;
    if (authoritative_) return;   // shown via snaps
    // I-31: key by the receiver step count at which the server queued it (garbage.readyFrame: frame, or frame+1 when
    // the attacker has a higher player index than us and we had already stepped in that tick); old servers omit it.
    const qint64 ready = g.effectiveReadyFrame();
    if (ready < confFrame_ + 1) { setAuthoritative(true); return; }   // older than our rollback window
    garbageEvents_.emplace(ready, std::make_pair(g.lines, g.holeSeed));
    if (ready > qint64(frame_)) return;   // future: applied when we reach it
    replayPrediction();   // rollback + replay from the confirmed copy
}
void GameSession::onEffect(const P::EffectMsg& e) {
    if (mode_ != Online || !running_ || e.matchId != matchId_) return;
    QVariantMap m{{"kind", e.kind}, {"from", e.from}, {"to", e.to}, {"frame", e.frame}, {"durationFrames", e.durationFrames},
                  {"untilMs", QDateTime::currentMSecsSinceEpoch() + qint64(e.durationFrames) * 1000 / kTicksPerSecond},
                  {"onMe", e.to == myId_}};
    effects_.append(m);
    if (effects_.size() > 16) effects_.removeFirst();
    auto viewIndex = [this](const QString& id) { if (id == myId_) return -1; for (int i = 0; i < opp_.size(); ++i) if (opp_[i]->id() == id) return i; return -2; };
    const int from = viewIndex(e.from), to = viewIndex(e.to);
    if (from == -1) {   // my item was accepted: mirror uses/cooldown for the hotbar
        for (auto& it : onlineItems_) if (it.kind == e.kind && it.uses > 0) {
            --it.uses; it.cooldownUntilFrame = e.frame + it.cooldownMax; break;
        }
        refreshItemSlots();
    }
    if (from > -2 && to > -2) emit itemCast(from, to, e.kind);
    if (to == -1) emit sound(QStringLiteral("sfx.item.%1.hit").arg(e.kind));
    // visual-only status on the target view; simulation-affecting kinds on *my* field cannot be predicted
    // without the effect parameters -> authoritative-render mode (honest, bounded)
    QStringList kinds; const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const auto& v : effects_) { const auto mm = v.toMap(); if (mm.value("to") == e.to && mm.value("untilMs").toLongLong() > now) kinds << mm.value("kind").toString(); }
    if (to == -1) {
        me_->setExternalEffects(kinds);
        // I-19: simulation-affecting effects on my field are applied to the local prediction at the server's
        // frame (rollback if already simulated) and then reconciled by the usual snap comparison; anything not
        // exactly reproducible, or older than the rollback window, falls back to authoritative rendering.
        if (!authoritative_ && !e.rejected) {
            const bool visualOnly = e.kind == QLatin1String("preview_hide") || e.kind == QLatin1String("board_shake");   // never move a cell
            const auto x = predictableEffect(e);
            if (!x || e.frame < confFrame_) { if (!visualOnly) setAuthoritative(true); }
            else {
                effectEvents_.emplace(e.frame, *x);
                ++predictedEffects_;
                if (e.frame < qint64(frame_)) replayPrediction();   // already simulated past f: roll back
            }
        }
    } else if (to >= 0) opp_[to]->setExternalEffects(kinds);
    emit effectsChanged();
    emit effectApplied(m);
}
bool GameSession::useItem(int slot, const QString& target) {
    if (mode_ == P2P && running_ && itemsActive_) {
        const ItemState st = games_[size_t(mySlot_)]->itemState(slot);
        const ItemDef* d = rules_.find(st.itemId);
        if (!st.valid || st.usesLeft <= 0 || st.cooldownRemaining > 0 || !d || pendingItem_) return false;
        const QString rel = (d->target == TargetRule::Self || d->target == TargetRule::Ally) ? QStringLiteral("self") : QStringLiteral("enemy");
        pendingItem_ = blockclash::proto::P2pItem{slot, target.isEmpty() ? rel : target};
        refreshItemSlots();
        return true;
    }
    if (mode_ != Online || !running_ || !net_ || slot < 0 || slot > 7) return false;
    return net_->useItem(matchId_, authoritative_ ? serverFrameEstimate() : qint64(frame_), slot, target);
}
QVariantList GameSession::activeEffects() const {
    QVariantList l; const qint64 now = QDateTime::currentMSecsSinceEpoch();
    for (const auto& v : effects_) if (v.toMap().value("untilMs").toLongLong() > now) l.append(v);
    return l;
}
void GameSession::onMatchSettled(const P::MatchSettled& st) {
    if (st.rejected) { setSettle([this] { return tr("結算未通過，本局無獎勵"); }); return; }
    TrFn f = [this] { return tr("本局無獎勵"); };
    for (const auto& r : st.results)
        if (r.playerId == myId_) {
            const auto coins = r.coins; const auto mmr = r.mmrDelta;
            f = [this, coins, mmr] { return tr("本場獲得 +%1 %2・積分 %3%4").arg(coins).arg(net_ ? net_->currencyName() : tr("遊戲幣")).arg(mmr >= 0 ? "+" : "").arg(mmr); };
        }
    setSettle(f);
}
void GameSession::onMatchEnd(const P::MatchEnd& e) {
    if (mode_ != Online || e.matchId != matchId_) return;
    const bool w = e.winnerTeam == myTeam_;
    // rewards are never inferred locally: shown only after backend-confirmed match_settled
    const bool aborted = e.aborted, awaiting = e.settlement == QLatin1String("awaiting"), draw = e.winnerTeam < 0;
    setSettle([this, aborted, awaiting] { return aborted ? tr("對局中止，不結算") : awaiting ? tr("結算中…") : tr("本局不結算"); });
    if (!running_) { running_ = true; }   // allow finish() even if already stopped locally
    finish([this, w] { return w ? tr("勝利") : tr("落敗"); }, [this, draw] { return draw ? tr("平手") : QString(); }, w);
}

// ---------------- p2p ----------------
static const char* kEffectNames[] = {"none", "gravity_up", "gravity_down", "preview_hide", "garbage_shield", "instant_garbage", "hold_lock", "board_shake"};
QString GameSession::effectKindName(int k) { return (k >= 0 && k < kEffectKindCount) ? QString::fromLatin1(kEffectNames[k]) : QString(); }
// SKU -> core item id for a pinned rules version. P2P peers must simulate identically, so the mapping is
// bundled per rulesVersion (mirrors backend item-rules.ts "bc-rules-1"); unknown versions fail closed
// (items disabled). If the server catalog later publishes a different table for the same version,
// setCatalogRules() detects the conflict and disables P2P items.
static uint16_t itemIdForSku(const QString& rulesVersion, const QString& sku, const QHash<QString, int>& catalogMap) {
    if (rulesVersion != QLatin1String("bc-rules-1")) return 0;
    static const QHash<QString, int> v1{{QStringLiteral("item_haste"), 1}, {QStringLiteral("item_slow"), 2}, {QStringLiteral("item_obscure"), 3}};
    const int id = v1.value(sku, 0);
    if (!catalogMap.isEmpty() && catalogMap.value(sku, id) != id) return 0;   // catalog disagrees -> fail closed
    return uint16_t(id);
}

// Builds the two lockstep fields (host = games_[0]). With verified tickets (items active -> the match is
// settled and replayed by the server's P2P verifier) both fields use core default Settings, because the
// verifier (server/src/P2pVerifier.cpp -> MatchSim) replays with default Settings and DAS/ARR are not part
// of the signed input log; otherwise each field keeps its owner's exchanged DAS/ARR.
void GameSession::setupP2pGames(quint64 seed, bool isHost, const Settings& mine, const Settings& theirs,
                                const bcp2p::Ticket* own, const bcp2p::Ticket* peer) {
    seed_ = seed; mySlot_ = isHost ? 0 : 1; frame_ = 0;
    games_.clear();
    itemsActive_ = false;
    std::vector<LoadoutEntry> lh, lj;
    if (own && peer) {
        // "bc-rules-1" == core ItemRules::defaults() restricted to ids 1..3 (backend item-rules.ts: coreRulesVersion 1).
        // The table is part of stateBytes(), so it must equal the verifier's (server MatchSim itemRulesForVersion(1))
        // exactly: same ids, same order.
        rules_ = ItemRules::defaults();
        { std::vector<ItemDef> keep; for (const auto& d : rules_.items) if (d.id >= 1 && d.id <= 3) keep.push_back(d); rules_.items = keep; }
        bool ok = own->rulesVersion == peer->rulesVersion && own->rulesVersion == QLatin1String("bc-rules-1") && rules_.rulesVersion == 1;
        auto loadout = [&](const bcp2p::Ticket& t) {
            std::vector<LoadoutEntry> l;
            for (const auto& it : t.items) { const uint16_t id = itemIdForSku(t.rulesVersion, it.sku, catalogSkuToItem_); if (!id) ok = false; l.push_back({it.slot, id, it.uses}); }
            return l;
        };
        lh = loadout(isHost ? *own : *peer); lj = loadout(isHost ? *peer : *own);
        if (ok) {
            Game ph(seed_), pj(seed_);
            itemsActive_ = ph.setLoadout(lh, rules_) == LoadoutError::Ok && pj.setLoadout(lj, rules_) == LoadoutError::Ok;
        }
        // NOTE: both peers evaluate the same tickets + rules, so itemsActive_ is identical on both sides.
    }
    if (itemsActive_) {
        games_.push_back(std::make_unique<Game>(seed_, Settings{}));
        games_.push_back(std::make_unique<Game>(seed_, Settings{}));
        games_[0]->setLoadout(lh, rules_); games_[1]->setLoadout(lj, rules_);
    } else {
        games_.push_back(std::make_unique<Game>(seed_, isHost ? mine : theirs));
        games_.push_back(std::make_unique<Game>(seed_, isHost ? theirs : mine));
    }
    resetRouter({0, 1});
    p2pRows_ = QJsonArray(); suspicious_ = 0;
}

void GameSession::onP2pStarted(quint64 seed, bool isHost) {
    quit();
    // each field uses its owner's DAS/ARR as exchanged in p2p_hello (identical on both peers)
    Settings mine, theirs;
    mine.das = p2p_->localDas(); mine.arr = p2p_->localArr();
    theirs.das = p2p_->peerDas(); theirs.arr = p2p_->peerArr();
    const bool tickets = p2p_->itemsEnabled();
    setupP2pGames(seed, isHost, mine, theirs, tickets ? &p2p_->ownTicket() : nullptr, tickets ? &p2p_->peerTicket() : nullptr);
    cpu_.reset(); clearOpponents();
    addOpponent(QStringLiteral("peer"), p2p_ && !p2p_->peerName().isEmpty() ? p2p_->peerName() : tr("對手"), 1);
    me_->setIdentity(QString(), myNameShown_ = tr("你"), 0);
    me_->updateFromGame(*games_[size_t(mySlot_)]); opp_[0]->updateFromGame(*games_[size_t(1 - mySlot_)]);
    localSent_ = P2PSession::kInputDelay;
    localInputs_.clear(); pendingItem_.reset(); p2pRows_ = QJsonArray(); peerEnded_ = false; suspicious_ = 0; settlement_ = {};
    begin(P2P);
    refreshItemSlots();
}

// Item use for player p (0 host, 1 joiner) at the current frame, BEFORE step(). Effects go to target
// games in player-index order. A rejected remote use is counted as suspicious (the honest core ignores it).
// Returns the target player index if the use was accepted (and applied), -1 if rejected.
int GameSession::applyItemUse(int p, const blockclash::proto::P2pItem& item) {
    Game& g = *games_[size_t(p)];
    if (!g.alive()) return -1;   // MatchSim::useItem: NotAlive
    const TargetRelation rel = item.target == QLatin1String("self") ? TargetRelation::Self
                             : item.target == QLatin1String("ally") ? TargetRelation::Ally : TargetRelation::Enemy;
    const ItemUseResult r = g.tryUseItem(item.slot, uint64_t(frame_), rel);
    if (!r.ok()) { if (p != mySlot_) ++suspicious_; return -1; }
    std::vector<int> targets;
    if (r.target == TargetRule::Self || r.target == TargetRule::Ally) targets.push_back(p);
    else targets.push_back(1 - p);
    std::sort(targets.begin(), targets.end());
    for (int t : targets) {
        Effect eff = r.effect; eff.seed = itemEffectSeed(seed_, uint64_t(frame_), p, t);
        const ApplyResult a = games_[size_t(t)]->applyEffect(eff);
        if (a == ApplyResult::Rejected && p != mySlot_) ++suspicious_;
    }
    const QString kind = effectKindName(int(r.effect.kind));
    emit itemCast(p == mySlot_ ? -1 : 0, targets.front() == mySlot_ ? -1 : 0, kind);
    emit sound(QStringLiteral("sfx.item.%1.cast").arg(kind));
    if (targets.front() == mySlot_ && p != mySlot_) { emit sound(QStringLiteral("sfx.item.%1.hit").arg(kind)); emit haptic(50); }
    return targets.front();
}

// One lockstep frame, identical to what the P2P verifier replays (server/src/P2pVerifier.cpp ->
// MatchSim): item uses in player-index order BEFORE step, then MatchSim-ordered step + garbage.
// The settlement log row (backend/P2P_API.md) [frame, hostKeys, guestKeys(, uses)] lists only uses the
// core ACCEPTED, so the verifier never sees a use this peer ignored. Returns whether my piece locked.
bool GameSession::p2pFrame(const P2PSession::InputRec& in0, const P2PSession::InputRec& in1) {
    const uint16_t k0 = in0.keys & 0xFF, k1 = in1.keys & 0xFF;   // the log carries 8 key bits; simulate exactly those
    QJsonArray row{double(frame_), int(k0), int(k1)};
    QJsonArray uses;
    if (itemsActive_) {
        const P2PSession::InputRec* ins[2] = {&in0, &in1};
        for (int pl = 0; pl < 2; ++pl) if (ins[pl]->item) {
            const int t = applyItemUse(pl, *ins[pl]->item);
            if (t >= 0) uses.append(QJsonObject{{"player", pl}, {"slot", ins[pl]->item->slot}, {"target", t}});
        }
    }
    if (!uses.isEmpty()) row.append(uses);
    p2pRows_.append(row);
    const bool locked = stepLocalPair(k0, k1, uint64_t(frame_));
    ++frame_;
    return locked;
}

void GameSession::debugStartP2p(quint64 seed, bool isHost, const bcp2p::Ticket* host, const bcp2p::Ticket* guest) {
    quit();
    setupP2pGames(seed, isHost, Settings{}, Settings{}, isHost ? host : guest, isHost ? guest : host);
    mode_ = P2P;
}
bool GameSession::debugP2pFrame(quint16 k0, const std::optional<blockclash::proto::P2pItem>& i0,
                                quint16 k1, const std::optional<blockclash::proto::P2pItem>& i1) {
    if (games_.size() != 2 || !games_[0]->alive() || !games_[1]->alive()) return false;
    p2pFrame(P2PSession::InputRec{k0, i0}, P2PSession::InputRec{k1, i1});
    return games_[0]->alive() && games_[1]->alive();
}

void GameSession::setCatalogRules(const QVariantList& items, const QString& rulesVersion) {
    catalogSkuToItem_.clear(); catalogItemKind_.clear(); catalogSkuRule_.clear();
    catalogRulesVersion_ = rulesVersion;
    for (const auto& v : items) {
        const auto m = v.toMap();
        catalogSkuRule_.insert(m.value("sku").toString(), m);
        catalogSkuToItem_.insert(m.value("sku").toString(), m.value("itemId").toInt());
        catalogItemKind_.insert(m.value("itemId").toInt(), m.value("kind").toString());
    }
}
void GameSession::refreshItemSlots() {
    QVariantList l;
    QList<std::pair<int, QString>> slotList;   // (slot, sku/name)
    if (mode_ == P2P && itemsActive_) for (const auto& it : p2p_->ownTicket().items) slotList.append({it.slot, it.sku});
    if (mode_ == Demo) for (int i = 0; i < int(rules_.items.size()); ++i) slotList.append({i, QString()});
    if (mode_ == Online) {
        const qint64 now = authoritative_ ? serverFrameEstimate() : qint64(frame_);
        for (const auto& it : onlineItems_) {
            const int cd = int(qMax<qint64>(0, it.cooldownUntilFrame - now));
            l.append(QVariantMap{{"slot", it.slot}, {"name", QString()}, {"sku", it.sku}, {"kind", it.kind}, {"usesLeft", it.uses},
                                 {"cooldown", cd}, {"cooldownMax", it.cooldownMax}, {"ready", it.uses > 0 && cd == 0}, {"queued", false}});
        }
    }
    if (!slotList.isEmpty()) {
        const Game& g = *games_[size_t(mySlot_)];
        for (const auto& sl : slotList) {
            const int slot = sl.first;
            const ItemState st = g.itemState(slot);
            const ItemDef* d = rules_.find(st.itemId);
            l.append(QVariantMap{{"slot", slot}, {"name", sl.second}, {"kind", d ? effectKindName(int(d->kind)) : QString()},
                                 {"usesLeft", st.usesLeft}, {"cooldown", st.cooldownRemaining},
                                 {"cooldownMax", d ? d->cooldownFrames : 0}, {"ready", st.valid && st.usesLeft > 0 && st.cooldownRemaining == 0},
                                 {"queued", pendingItem_ && pendingItem_->slot == slot}});
        }
    }
    if (l != itemSlots_) { itemSlots_ = l; emit itemSlotsChanged(); }
}

void GameSession::stepP2p() {
    if (!p2p_) return;
    if (p2p_->state() != P2PSession::Running) {
        if (!peerEnded_ || p2p_->state() != P2PSession::Ended) return;
        if (!p2p_->hasRemoteInput(qint64(frame_)) && qint64(frame_) >= P2PSession::kInputDelay) {
            peerEnded_ = false;
            finish([this] { return tr("勝利"); }, [this] { return tr("對手已離開對戰"); }, true);   // peer left without a simulated result
            return;
        }
    }
    // 1) schedule our input for frame_ + delay (inputs for frames < delay are implicitly 0)
    const uint16_t k = localKeys();
    while (localSent_ <= qint64(frame_) + P2PSession::kInputDelay) {
        P2PSession::InputRec rec = p2pScript_ ? p2pScript_(localSent_) : P2PSession::InputRec{k, pendingItem_};
        if (!p2pScript_) pendingItem_.reset();
        p2p_->sendInput(localSent_, rec);
        localInputs_.insert(localSent_, rec);
        ++localSent_;
    }
    // 2) advance if the peer's input for this frame is here; catch up one extra frame if far behind
    int budget = (p2p_->remoteBufferedUntil() > qint64(frame_) + P2PSession::kInputDelay + 2) ? 2 : 1;
    bool advanced = false;
    while (budget-- > 0 && p2p_->hasRemoteInput(qint64(frame_))) {
        const P2PSession::InputRec mine = qint64(frame_) < P2PSession::kInputDelay ? P2PSession::InputRec{} : localInputs_.take(qint64(frame_));
        const P2PSession::InputRec theirs = p2p_->takeRemoteInput(qint64(frame_));
        const P2PSession::InputRec& in0 = mySlot_ == 0 ? mine : theirs;
        const P2PSession::InputRec& in1 = mySlot_ == 0 ? theirs : mine;
        const Game& myGame = *games_[size_t(mySlot_)];
        const int pb = myGame.pendingGarbage(); capture(myGame);
        const bool locked = p2pFrame(in0, in1);
        advanced = true;
        localFeedback(myGame, locked, mine.keys, pb);
        if (frame_ % P2PSession::kHashInterval == 0) {
            p2p_->submitHash(qint64(frame_), pairHash());
            if (!running_) return;   // desync -> failed -> finish
        }
        bool d0 = !games_[0]->alive(), d1 = !games_[1]->alive();
        if (frame_ >= kP2pMaxFrames && !d0 && !d1) d0 = d1 = true;   // settlement limit (900 s) -> draw
        if (d0 || d1) {
            me_->updateFromGame(*games_[size_t(mySlot_)]); opp_[0]->updateFromGame(*games_[size_t(1 - mySlot_)]);
            const bool meDead = mySlot_ == 0 ? d0 : d1;
            const bool themDead = mySlot_ == 0 ? d1 : d0;
            buildSettlement(d0 && d1 ? -1 : (d0 ? 1 : 0));
            const qint64 sc = qint64(games_[size_t(mySlot_)]->score()); const int ln = games_[size_t(mySlot_)]->lines();
            const TrFn d = [this, sc, ln] { return tr("分數 %1・消行 %2").arg(QLocale().toString(sc)).arg(ln); };
            if (meDead && themDead) finish([this] { return tr("平手"); }, d, false);
            else finish([this, themDead] { return themDead ? tr("勝利") : tr("落敗"); }, d, themDead);
            return;
        }
    }
    stallFrames_ = advanced ? 0 : stallFrames_ + 1;
    setStalled(stallFrames_ > 20, [this] { return tr("等待對手…"); });
    if (advanced) {
        me_->updateFromGame(*games_[size_t(mySlot_)]); opp_[0]->updateFromGame(*games_[size_t(1 - mySlot_)]);
        if (frame_ % 6 == 0) refreshItemSlots();   // cooldown display at 10 Hz
    }
}

uint32_t GameSession::pairHash() const {
    const uint32_t h1 = games_[1]->stateHash();
    return games_[0]->stateHash() ^ ((h1 << 1) | (h1 >> 31));
}

// Signed result for POST /v1/p2p/settle (backend/P2P_API.md). winner: 0 host, 1 guest, -1 draw.
// finalStateHash = SHA256("Tetris/P2P/state/v1" 0x00 || u32le len || host stateBytes || u32le len || guest stateBytes)
// (core/docs/STATE_BYTES.md; definition pending Codex confirmation, tracked in docs/ISSUES.md).
QString GameSession::finalStateHashHex() const {
    blockclash::Sha256 h;
    static const char dom[] = "Tetris/P2P/state/v1";
    h.update(reinterpret_cast<const uint8_t*>(dom), sizeof dom);   // includes the terminating 0x00
    for (const auto& g : games_) {
        const auto b = g->stateBytes();
        const uint32_t n = uint32_t(b.size());
        const uint8_t le[4] = {uint8_t(n), uint8_t(n >> 8), uint8_t(n >> 16), uint8_t(n >> 24)};
        h.update(le, 4); h.update(b);
    }
    return QString::fromStdString(blockclash::Sha256::toHex(h.finish()));
}
void GameSession::buildSettlement(int winner) {
    if (!itemsActive_ || !p2p_) return;
    const auto logBytes = bcp2p::canonicalJson(p2pRows_, 2 * 1024 * 1024);
    if (!logBytes) { settlement_ = {}; emit settlementFailed(tr("輸入紀錄超過上限，無法結算")); return; }
    const bcp2p::Ticket& host = isHostSide() ? p2p_->ownTicket() : p2p_->peerTicket();
    const bcp2p::Ticket& guest = isHostSide() ? p2p_->peerTicket() : p2p_->ownTicket();
    const QString winnerId = winner == 0 ? host.playerId.toLower() : winner == 1 ? guest.playerId.toLower() : QString();
    QJsonObject summary{{"v", 1}, {"matchId", host.matchId}, {"ticketIds", QJsonArray{host.ticketId, guest.ticketId}},
                        {"finalFrame", double(frame_)}, {"inputLogHash", QString::fromLatin1(bcp2p::sha256(*logBytes).toHex())},
                        {"finalStateHash", finalStateHashHex()},
                        {"winnerId", winnerId.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(winnerId)},
                        {"rulesVersion", host.rulesVersion}};
    const auto canon = bcp2p::canonicalJson(summary);
    if (!canon) { settlement_ = {}; emit settlementFailed(tr("結算資料無效")); return; }
    const QByteArray sig = p2p_->signWithSession(bcp2p::domainSigningBytes(bcp2p::kResultDomain, *canon));
    settlement_ = QJsonObject{{"summary", summary}, {"sessionSig", QString::fromLatin1(bcp2p::b64u(sig))}, {"inputLog", p2pRows_}};
    emit settlementReady(settlement_);
}
