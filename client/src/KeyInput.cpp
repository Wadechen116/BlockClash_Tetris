#include "PerfStats.h"
#include "KeyInput.h"
#include <QKeySequence>
#include <QSettings>
#include <blockclash/Game.h>
using namespace blockclash;

namespace {
struct Def { const char* action; int bits; int k1; int k2; };
const Def kDefs[] = {
    {"left", InLeft, Qt::Key_Left, 0},
    {"right", InRight, Qt::Key_Right, 0},
    {"softDrop", InSoftDrop, Qt::Key_Down, 0},
    {"hardDrop", InHardDrop, Qt::Key_Space, 0},
    {"rotateCW", InRotateCW, Qt::Key_Up, Qt::Key_X},
    {"rotateCCW", InRotateCCW, Qt::Key_Z, 0},
    {"rotate180", InRotate180, Qt::Key_A, 0},
    {"hold", InHold, Qt::Key_C, Qt::Key_Shift},
};
}

KeyInput::KeyInput(QObject* parent) : QObject(parent) {
    QSettings s;
    for (const Def& d : kDefs) {
        const QString a = QString::fromLatin1(d.action);
        const QVariant v = s.value(QStringLiteral("keys/") + a);
        QList<int> l{d.k1, d.k2};
        if (v.isValid()) {
            const QStringList parts = v.toString().split(QLatin1Char(','));
            if (parts.size() == 2) {
                bool ok1, ok2; const int a1 = parts[0].toInt(&ok1), a2 = parts[1].toInt(&ok2);
                if (ok1 && ok2 && (a1 == 0 || isBindable(a1)) && (a2 == 0 || isBindable(a2))) l = {a1, a2};
            }
        }
        bindings_.insert(a, l);
    }
    das_ = qBound(0, s.value(QStringLiteral("keys/das"), 10).toInt(), 30);
    arr_ = qBound(0, s.value(QStringLiteral("keys/arr"), 2).toInt(), 10);
    rebuildMap();
}

QStringList KeyInput::actions() {
    QStringList l; for (const Def& d : kDefs) l << QString::fromLatin1(d.action); return l;
}
int KeyInput::bitsForAction(const QString& a) {
    for (const Def& d : kDefs) if (a == QLatin1String(d.action)) return d.bits;
    return 0;
}
bool KeyInput::isBindable(int k) {
    return k != 0 && k != Qt::Key_Escape && k != Qt::Key_P && k != Qt::Key_unknown && k != Qt::Key_Back;
}
QString KeyInput::keyName(int k) {
    switch (k) {
    case 0: return QStringLiteral("—");
    case Qt::Key_Space: return QStringLiteral("Space");
    case Qt::Key_Shift: return QStringLiteral("Shift");
    case Qt::Key_Control: return QStringLiteral("Ctrl");
    case Qt::Key_Alt: return QStringLiteral("Alt");
    case Qt::Key_Left: return QStringLiteral("←");
    case Qt::Key_Right: return QStringLiteral("→");
    case Qt::Key_Up: return QStringLiteral("↑");
    case Qt::Key_Down: return QStringLiteral("↓");
    default: return QKeySequence(k).toString(QKeySequence::NativeText);
    }
}
void KeyInput::rebuildMap() {
    keyMap_.clear();
    for (const Def& d : kDefs)
        for (int k : bindings_.value(QString::fromLatin1(d.action))) if (k) keyMap_.insert(k, d.bits);
    ++rev_;
    clear();
    emit bindingsChanged();
}
void KeyInput::save() const {
    QSettings s;
    for (auto it = bindings_.cbegin(); it != bindings_.cend(); ++it)
        s.setValue(QStringLiteral("keys/") + it.key(), QStringLiteral("%1,%2").arg(it.value().value(0)).arg(it.value().value(1)));
    s.setValue(QStringLiteral("keys/das"), das_);
    s.setValue(QStringLiteral("keys/arr"), arr_);
}
bool KeyInput::bind(const QString& action, int slot, int qtKey) {
    if (!bindings_.contains(action) || slot < 0 || slot > 1 || !isBindable(qtKey)) return false;
    for (auto it = bindings_.begin(); it != bindings_.end(); ++it)   // a key maps to one action only
        for (int& k : it.value()) if (k == qtKey) k = 0;
    bindings_[action][slot] = qtKey;
    save(); rebuildMap();
    return true;
}
void KeyInput::unbind(const QString& action, int slot) {
    if (!bindings_.contains(action) || slot < 0 || slot > 1) return;
    bindings_[action][slot] = 0; save(); rebuildMap();
}
void KeyInput::resetBindings() {
    for (const Def& d : kDefs) bindings_[QString::fromLatin1(d.action)] = {d.k1, d.k2};
    das_ = 10; arr_ = 2; emit timingChanged();
    save(); rebuildMap();
}
QString KeyInput::bindingText(const QString& action, int slot) const { return keyName(bindings_.value(action).value(slot)); }
void KeyInput::setDas(int v) { v = qBound(0, v, 30); if (v == das_) return; das_ = v; save(); emit timingChanged(); }
void KeyInput::setArr(int v) { v = qBound(0, v, 10); if (v == arr_) return; arr_ = v; save(); emit timingChanged(); }

bool KeyInput::keyPressed(int k, bool autoRepeat) {
    const int b = bitsForKey(k);
    if (!b) return false;
    if (autoRepeat) return true;   // engine does its own DAS/ARR
    const int before = mask(); keys_.insert(k, b);
    if (mask() != before) { PerfStats::instance()->inputEvent(); emit maskChanged(); }
    return true;
}
bool KeyInput::keyReleased(int k, bool autoRepeat) {
    if (autoRepeat) return bitsForKey(k) != 0;
    if (!keys_.contains(k)) return bitsForKey(k) != 0;
    const int before = mask(); keys_.remove(k);
    if (mask() != before) emit maskChanged();
    return true;
}
void KeyInput::touchPress(int bits) {
    const int before = mask();
    for (int i = 0; i < 16; ++i) if (bits & (1 << i)) ++touch_[i];
    if (mask() != before) { PerfStats::instance()->inputEvent(); emit maskChanged(); }
}
void KeyInput::touchRelease(int bits) {
    const int before = mask();
    for (int i = 0; i < 16; ++i) if ((bits & (1 << i)) && touch_[i] > 0) --touch_[i];
    if (mask() != before) emit maskChanged();
}
void KeyInput::clear() {
    const int before = mask(); keys_.clear(); for (int& t : touch_) t = 0;
    if (before) emit maskChanged();
}
int KeyInput::mask() const {
    int m = 0;
    for (auto it = keys_.cbegin(); it != keys_.cend(); ++it) m |= it.value();
    for (int i = 0; i < 16; ++i) if (touch_[i] > 0) m |= 1 << i;
    return m;
}
