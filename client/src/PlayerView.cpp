#include <cmath>
#include "PlayerView.h"
using namespace blockclash;

void PlayerView::commit(qint64 score, int lines, int level, int pending, bool alive, int hold, bool holdUsed, const QVector<int>& next) {
    if (score != score_ || lines != lines_ || level != level_ || pending != pending_ || alive != alive_) {
        score_ = score; lines_ = lines; level_ = level; pending_ = pending; alive_ = alive;
        emit statsChanged();
        boardDirty_ = true;   // alive affects the dim overlay
    }
    if (hold != hold_ || holdUsed != holdUsed_) { hold_ = hold; holdUsed_ = holdUsed; emit holdChanged(); }
    if (next != next_) { next_ = next; emit nextChanged(); }
    if (boardDirty_) { boardDirty_ = false; emit boardChanged(); }
}

QString PlayerView::effectName(int k) {
    static const char* n[] = {"none", "gravity_up", "gravity_down", "preview_hide", "garbage_shield", "instant_garbage", "hold_lock", "board_shake"};
    return (k >= 0 && k < 8) ? QString::fromLatin1(n[k]) : QString();
}
int PlayerView::computeStackHeight() const {
    for (int y = kRows - 1; y >= 0; --y)
        for (int x = 0; x < kCols; ++x) if (cells_[size_t(y * kCols + x)]) return y + 1;
    return 0;
}
void PlayerView::commitFx(bool ph, bool hl, bool sh, int shield, const QStringList& eff) {
    const int h = computeStackHeight();
    if (ph != fxPreviewHidden_ || hl != fxHoldLocked_ || sh != fxShake_ || shield != fxShield_ || eff != fxEffects_ || h != stackHeight_) {
        fxPreviewHidden_ = ph; fxHoldLocked_ = hl; fxShake_ = sh; fxShield_ = shield; fxEffects_ = eff; stackHeight_ = h;
        emit fxChanged();
    }
}
void PlayerView::setServerFx(bool ph, bool hl, bool sh, int shield, bool connected) {
    QStringList k = fxEffects_;
    auto tog = [&k](bool on, const char* n) { const QString s = QString::fromLatin1(n); if (on && !k.contains(s)) k << s; if (!on) k.removeAll(s); };
    tog(ph, "preview_hide"); tog(hl, "hold_lock"); tog(sh, "board_shake"); tog(shield > 0, "garbage_shield");
    if (connected != connected_) { connected_ = connected; emit fxChanged(); }
    commitFx(ph, hl, sh, shield, k);
}
void PlayerView::setExternalEffects(const QStringList& k) {
    commitFx(k.contains("preview_hide"), k.contains("hold_lock"), k.contains("board_shake"), k.contains("garbage_shield") ? 1 : 0, k);
}

void PlayerView::updateFromGame(const Game& g) {
    const auto& b = g.board();
    for (int y = 0; y < kRows; ++y)
        for (int x = 0; x < kCols; ++x) {
            const size_t i = size_t(y * kCols + x);
            const uint8_t v = i < b.size() ? b[i] : 0;
            if (cells_[i] != v) { cells_[i] = v; boardDirty_ = true; }
        }
    QVector<Pt> act, gh;
    const ActivePiece& a = g.active();
    if (a.type != PieceType::None && g.alive()) {
        for (const Cell& c : a.cells()) act.append({c.x, c.y});
        for (const Cell& c : g.ghost().cells()) gh.append({c.x, c.y});
    }
    auto same = [](const QVector<Pt>& p, const QVector<Pt>& q) {
        if (p.size() != q.size()) return false;
        for (int i = 0; i < p.size(); ++i) if (p[i].x != q[i].x || p[i].y != q[i].y) return false;
        return true;
    };
    if (int(a.type) != activeType_ || !same(act, active_) || !same(gh, ghost_)) {
        activeType_ = int(a.type); active_ = act; ghost_ = gh; boardDirty_ = true;
    }
    QVector<int> nx; for (PieceType t : g.preview(5)) nx.append(int(t));
    commit(qint64(g.score()), g.lines(), g.level(), g.pendingGarbage(), g.alive(), int(g.hold()), g.holdUsed(), nx);
    QStringList eff; QVariantList prog, secs;
    for (const ActiveEffect& e : g.activeEffects()) {
        eff << effectName(int(e.kind));
        if (e.endFrame == UINT64_MAX || e.endFrame <= e.startFrame) { prog << -1.0; secs << -1; }
        else {
            const uint64_t left = e.endFrame >= g.frame() ? e.endFrame - g.frame() : 0;
            secs << int((left + 59) / 60);
            const double f = double(e.endFrame >= g.frame() ? e.endFrame - g.frame() : 0) / double(e.endFrame - e.startFrame);
            prog << std::round(f * 20.0) / 20.0;   // quantized: at most ~20 UI updates per effect
        }
    }
    if (prog != fxProgress_ || secs != fxSeconds_) { fxProgress_ = prog; fxSeconds_ = secs; emit fxChanged(); }
    commitFx(g.previewHidden(), g.holdLocked(), g.boardShake(), g.shieldRemaining(), eff);
}

void PlayerView::updateFromSnap(const QByteArray& board, int hold, const QVector<int>& next, qint64 score, int lines,
                                int pending, bool alive) {
    if (board.size() == kCols * kRows)
        for (int i = 0; i < board.size(); ++i) {
            const uint8_t v = uint8_t(board[i]) <= 8 ? uint8_t(board[i]) : 0;
            if (cells_[size_t(i)] != v) { cells_[size_t(i)] = v; boardDirty_ = true; }
        }
    if (!active_.isEmpty() || !ghost_.isEmpty()) { active_.clear(); ghost_.clear(); boardDirty_ = true; }
    activeType_ = 0;
    commit(score, lines, level_, qMax(0, pending), alive, (hold >= 0 && hold <= 7) ? hold : 0, false, next.mid(0, 5));
    commitFx(fxPreviewHidden_, fxHoldLocked_, fxShake_, fxShield_, fxEffects_);   // refresh stack height
}

QVariantList PlayerView::next() const {
    QVariantList l; for (int t : next_) l.append(t); return l;
}
