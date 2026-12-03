import QtQuick
import QtQuick.Layouts
import BlockClash

// On-screen controls; bits follow blockclash::InputBits.
// Layout size / vertical offset / opacity are persisted in prefs. Hard drop has accidental-press
// protection (prefs.hardDropGuard: 0 off, 1 short hold, 2 swipe down), configurable in settings.
Item {
    id: root
    implicitHeight: 150
    property bool preview: false        // settings preview: no input sent
    // --touchscale=N overrides for captures only (never persisted)
    readonly property real s: argValue("touchscale") !== "" ? Number(argValue("touchscale")) : prefs.touchScale
    component Pad: Rectangle {
        id: pad
        property int bits: 0
        property string label: ""       // fallback glyph when the icon file is missing
        property string icon: ""
        property string tip: ""
        property bool guarded: false
        property real armProgress: 0
        Layout.fillWidth: true; Layout.fillHeight: true
        radius: 12; color: ma.pressed ? Theme.panelLight : Theme.panel
        border.color: guarded ? Theme.accent : Theme.neon; border.width: 2
        opacity: prefs.touchOpacity
        Accessible.role: Accessible.Button
        Accessible.name: tip
        Rectangle {   // hold-to-arm fill for the guarded hard drop
            visible: pad.guarded && pad.armProgress > 0
            anchors.bottom: parent.bottom; anchors.left: parent.left; anchors.right: parent.right; anchors.margins: 3
            height: (parent.height - 6) * pad.armProgress; radius: 9; color: Theme.accent; opacity: 0.35
        }
        Column {
            anchors.centerIn: parent
            Icon { anchors.horizontalCenter: parent.horizontalCenter; name: pad.icon; fallback: pad.label; color: Theme.text
                   width: Math.max(24, Math.min(pad.width * 0.6, pad.height * 0.5, 30 * root.s)); height: width }
            Text {
                visible: pad.guarded && prefs.hardDropGuard > 0
                anchors.horizontalCenter: parent.horizontalCenter
                text: prefs.hardDropGuard === 1 ? qsTr("長按") : qsTr("下滑")
                color: Theme.accent; font.pixelSize: 11
            }
        }
        Timer {
            id: armTimer; interval: Math.max(16, prefs.hardDropHoldMs)
            onTriggered: { pad.armProgress = 1; pad.fire() }
        }
        NumberAnimation { id: armAnim; target: pad; property: "armProgress"; from: 0; to: 1; duration: Math.max(16, prefs.hardDropHoldMs) }
        property bool sent: false
        property real startY: 0
        function fire() { if (sent || root.preview) return; sent = true; keys.touchPress(bits); fx.vibrate(18) }
        function release() {
            armTimer.stop(); armAnim.stop(); armProgress = 0
            if (sent) keys.touchRelease(bits)
            sent = false
        }
        MultiPointTouchArea {
            id: ma; anchors.fill: parent; maximumTouchPoints: 1
            property bool pressed: false
            onPressed: (pts) => {
                pressed = true
                if (!pad.guarded || prefs.hardDropGuard === 0) { pad.fire(); return }
                fx.vibrate(6)
                pad.startY = pts[0].y
                if (prefs.hardDropGuard === 1) { armTimer.restart(); armAnim.restart() }
            }
            onUpdated: (pts) => {
                if (pad.guarded && prefs.hardDropGuard === 2 && pts.length && pts[0].y - pad.startY > pad.height * 0.35) pad.fire()
            }
            onReleased: { pressed = false; pad.release() }
            onCanceled: { pressed = false; pad.release() }
        }
    }
    // split: landscape phone layout, two 2x2 clusters at the left/right edges so the well keeps the full height
    property bool split: false
    property real sideWidth: 0
    readonly property var pads: [
        { icon: "hold", label: "H", tip: qsTr("暫存"), bits: 128 },
        { icon: "rotate_ccw", label: "↺", tip: qsTr("逆時針旋轉"), bits: 32 },
        { icon: "rotate_cw", label: "↻", tip: qsTr("順時針旋轉"), bits: 16 },
        { icon: "hard_drop", label: "⤓", tip: qsTr("硬降"), bits: 8, guarded: true },
        { icon: "move_left", label: "←", tip: qsTr("左移"), bits: 1 },
        { icon: "soft_drop", label: "↓", tip: qsTr("軟降"), bits: 4 },
        { icon: "move_right", label: "→", tip: qsTr("右移"), bits: 2 },
        { icon: "rotate_180", label: "180°", tip: qsTr("旋轉 180°"), bits: 64 }
    ]
    component PadFor: Pad {
        required property var modelData
        icon: modelData.icon; label: modelData.label; tip: modelData.tip; bits: modelData.bits; guarded: !!modelData.guarded
    }
    GridLayout {
        // never wider than the screen area (edge buttons must not clip); enlargement grows upward only
        visible: !root.split
        width: Math.min(parent.width, parent.width * root.s); height: parent.height * root.s
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: prefs.touchOffset
        columns: 4; rowSpacing: 8; columnSpacing: 8
        Repeater { model: root.split ? [] : root.pads; delegate: PadFor {} }
    }
    // left hand: move / soft drop / hold; right hand: rotations / hard drop
    readonly property real clusterW: Math.min(root.sideWidth, 280 * root.s)
    readonly property real clusterH: Math.min(root.height, root.clusterW * 0.85)
    GridLayout {
        visible: root.split
        width: root.clusterW; height: root.clusterH
        anchors.left: parent.left; anchors.bottom: parent.bottom; anchors.bottomMargin: prefs.touchOffset
        columns: 2; rowSpacing: 8; columnSpacing: 8
        Repeater { model: root.split ? [root.pads[0], root.pads[5], root.pads[4], root.pads[6]] : []; delegate: PadFor {} }
    }
    GridLayout {
        visible: root.split
        width: root.clusterW; height: root.clusterH
        anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.bottomMargin: prefs.touchOffset
        columns: 2; rowSpacing: 8; columnSpacing: 8
        Repeater { model: root.split ? [root.pads[1], root.pads[2], root.pads[7], root.pads[3]] : []; delegate: PadFor {} }
    }
}
