#pragma once
#include <QHash>
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

// Maps keyboard keys / touch buttons to blockclash::InputBits and keeps the held-key mask.
// Bindings are rebindable (two keys per action) and persisted with QSettings, as are DAS/ARR.
// Defaults: arrows move / soft drop, Up or X rotate CW, Z rotate CCW, A rotate 180,
// Space hard drop, C or Shift hold.
class KeyInput : public QObject {
    Q_OBJECT
    QML_ELEMENT
    Q_PROPERTY(int mask READ mask NOTIFY maskChanged)
    Q_PROPERTY(QStringList actions READ actions CONSTANT)
    Q_PROPERTY(int das READ das WRITE setDas NOTIFY timingChanged)
    Q_PROPERTY(int arr READ arr WRITE setArr NOTIFY timingChanged)
    Q_PROPERTY(int bindingsRevision READ bindingsRevision NOTIFY bindingsChanged)
public:
    explicit KeyInput(QObject* parent = nullptr);
    static QStringList actions();
    static int bitsForAction(const QString& action);

    int bitsForKey(int qtKey) const { return keyMap_.value(qtKey, 0); }
    Q_INVOKABLE bool keyPressed(int qtKey, bool autoRepeat = false);   // true if handled
    Q_INVOKABLE bool keyReleased(int qtKey, bool autoRepeat = false);
    Q_INVOKABLE void touchPress(int bits);
    Q_INVOKABLE void touchRelease(int bits);
    Q_INVOKABLE void clear();
    int mask() const;

    // rebinding: slot 0 = primary, 1 = secondary. A key bound elsewhere is moved to this action.
    Q_INVOKABLE bool bind(const QString& action, int slot, int qtKey);
    Q_INVOKABLE void unbind(const QString& action, int slot);
    Q_INVOKABLE void resetBindings();
    Q_INVOKABLE QString bindingText(const QString& action, int slot) const;
    Q_INVOKABLE static QString keyName(int qtKey);
    Q_INVOKABLE static bool isBindable(int qtKey);
    int bindingsRevision() const { return rev_; }

    int das() const { return das_; }
    void setDas(int v);
    int arr() const { return arr_; }
    void setArr(int v);
signals:
    void maskChanged();
    void timingChanged();
    void bindingsChanged();
private:
    void rebuildMap();
    void save() const;
    QHash<QString, QList<int>> bindings_;   // action -> [primary, secondary] (0 = none)
    QHash<int, int> keyMap_;                // qt key -> bits
    QHash<int, int> keys_;                  // held qt key -> bits at press time
    int touch_[16] = {};
    int das_ = 10, arr_ = 2, rev_ = 0;
};
