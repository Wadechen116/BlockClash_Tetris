#pragma once
#include <QObject>
#include <QByteArray>
#include <QVariantList>
#include <QVector>
#include <QtQml/qqmlregistration.h>
#include <blockclash/Game.h>

// Render-side snapshot of one player's field; fed from a local blockclash::Game or a server snap.
class PlayerView : public QObject {
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("provided by GameSession")
    // Each property group has its own NOTIFY signal that fires only on an actual change, so QML
    // bindings are not re-evaluated every frame; BoardItem repaints on boardChanged only.
    Q_PROPERTY(QString name READ name NOTIFY identityChanged)
    Q_PROPERTY(int team READ team NOTIFY identityChanged)
    Q_PROPERTY(qint64 score READ score NOTIFY statsChanged)
    Q_PROPERTY(int lines READ lines NOTIFY statsChanged)
    Q_PROPERTY(int level READ level NOTIFY statsChanged)
    Q_PROPERTY(int pendingGarbage READ pendingGarbage NOTIFY statsChanged)
    Q_PROPERTY(bool alive READ alive NOTIFY statsChanged)
    Q_PROPERTY(int hold READ hold NOTIFY holdChanged)
    Q_PROPERTY(bool holdUsed READ holdUsed NOTIFY holdChanged)
    Q_PROPERTY(QVariantList next READ next NOTIFY nextChanged)
    // combat effect / danger state for VFX (changes only when the value changes)
    Q_PROPERTY(bool previewHidden READ previewHidden NOTIFY fxChanged)
    Q_PROPERTY(bool holdLocked READ holdLocked NOTIFY fxChanged)
    Q_PROPERTY(bool shaking READ shaking NOTIFY fxChanged)
    Q_PROPERTY(int shield READ shield NOTIFY fxChanged)
    Q_PROPERTY(QStringList effects READ effects NOTIFY fxChanged)
    Q_PROPERTY(int stackHeight READ stackHeight NOTIFY fxChanged)
    Q_PROPERTY(QVariantList effectProgress READ effectProgress NOTIFY fxChanged)   // remaining fraction per effects[i] (-1 = until consumed)
    Q_PROPERTY(bool connected READ connected NOTIFY fxChanged)
    Q_PROPERTY(QVariantList effectSeconds READ effectSeconds NOTIFY fxChanged)   // whole seconds left per effects[i] (-1 = until consumed)
    Q_PROPERTY(bool danger READ danger NOTIFY fxChanged)
    // active piece row span (0 = bottom row), -1 when none; lets overlays avoid covering the piece
    Q_PROPERTY(int activeTop READ activeTop NOTIFY boardChanged)
    Q_PROPERTY(int activeBottom READ activeBottom NOTIFY boardChanged)
public:
    struct Pt { int x, y; };
    explicit PlayerView(QObject* parent = nullptr) : QObject(parent), cells_(blockclash::kCols * blockclash::kRows, 0) {}
    void setIdentity(const QString& id, const QString& name, int team) { id_ = id; name_ = name; team_ = team; emit identityChanged(); }
    void updateFromGame(const blockclash::Game& g);
    void updateFromSnap(const QByteArray& board, int hold, const QVector<int>& next, qint64 score, int lines, int pending, bool alive);

    QString id() const { return id_; }
    QString name() const { return name_; }
    int team() const { return team_; }
    qint64 score() const { return score_; }
    int lines() const { return lines_; }
    int level() const { return level_; }
    int pendingGarbage() const { return pending_; }
    bool alive() const { return alive_; }
    int hold() const { return hold_; }
    bool holdUsed() const { return holdUsed_; }
    QVariantList next() const;
    Q_INVOKABLE int nextAt(int i) const { return i >= 0 && i < next_.size() ? next_[i] : 0; }
    uint8_t cellAt(int x, int y) const { return cells_[size_t(y * blockclash::kCols + x)]; }  // y=0 bottom, visible rows only
    const QVector<Pt>& active() const { return active_; }
    int activeTop() const { int t = -1; for (const auto& c : active_) t = qMax(t, int(c.y)); return t; }
    int activeBottom() const { if (active_.isEmpty()) return -1; int b = 1 << 20; for (const auto& c : active_) b = qMin(b, int(c.y)); return b; }
    const QVector<Pt>& ghost() const { return ghost_; }
    int activeType() const { return activeType_; }
    bool previewHidden() const { return fxPreviewHidden_; }
    bool holdLocked() const { return fxHoldLocked_; }
    bool shaking() const { return fxShake_; }
    int shield() const { return fxShield_; }
    QStringList effects() const { return fxEffects_; }
    int stackHeight() const { return stackHeight_; }
    bool danger() const { return stackHeight_ >= kDangerRows; }
    static constexpr int kDangerRows = 15;
    void setExternalEffects(const QStringList& kinds);   // online: from server effect events
    void setExternalProgress(const QVariantList& p) { if (p != fxProgress_) { fxProgress_ = p; emit fxChanged(); } }
    // server snap flags (PROTOCOL snap: shield/previewHidden/holdLocked/boardShake/connected)
    void setServerFx(bool ph, bool hl, bool sh, int shield, bool connected);
    QVariantList effectProgress() const { return fxProgress_; }
    QVariantList effectSeconds() const { return fxSeconds_; }
    bool connected() const { return connected_; }
    static QString effectName(int kind);
signals:
    void identityChanged();
    void boardChanged();
    void statsChanged();
    void holdChanged();
    void nextChanged();
    void fxChanged();
private:
    void commit(qint64 score, int lines, int level, int pending, bool alive, int hold, bool holdUsed, const QVector<int>& next);
private:
    QString id_, name_; int team_ = 0;
    std::vector<uint8_t> cells_;
    bool boardDirty_ = true;
    QVector<Pt> active_, ghost_; int activeType_ = 0;
    qint64 score_ = 0; int lines_ = 0, level_ = 1, pending_ = 0, hold_ = 0; bool holdUsed_ = false, alive_ = true;
    QVector<int> next_;
    bool fxPreviewHidden_ = false, fxHoldLocked_ = false, fxShake_ = false;
    int fxShield_ = 0, stackHeight_ = 0;
    QStringList fxEffects_;
    void commitFx(bool ph, bool hl, bool sh, int shield, const QStringList& eff);
    QVariantList fxProgress_, fxSeconds_;
    bool connected_ = true;
    int computeStackHeight() const;
};
