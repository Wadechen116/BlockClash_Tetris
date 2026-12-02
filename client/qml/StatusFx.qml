import QtQuick
import BlockClash

// Persistent status visuals for one field, driven by PlayerView.effects / flags.
Item {
    id: fx
    property var player
    property real cell: 20
    readonly property var effects: player ? player.effects : []
    property bool compact: false     // mini boards: icon badges + tinted border only
    function has(k) { return effects.indexOf(k) >= 0 }
    clip: true

    // compact mode (mini boards)
    Rectangle {
        anchors.fill: parent; visible: fx.compact && fx.effects.length > 0; color: "transparent"; radius: 3
        border.width: 2; border.color: fx.effects.length ? Theme.effectColor(fx.effects[0]) : "transparent"
        opacity: 0.85
    }
    Row {
        visible: fx.compact; spacing: 2
        anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 3
        Repeater {
            model: fx.compact ? fx.effects : []
            delegate: Rectangle {
                required property string modelData
                width: Math.max(14, fx.cell * 1.5); height: width; radius: width / 2
                color: "#e00a0f2a"; border.color: Theme.effectColor(modelData); border.width: 1
                EffectIcon { anchors.centerIn: parent; width: parent.width * 0.62; height: width; kind: parent.modelData }
            }
        }
    }

    // gravity_up: speed lines streaming downward
    Item {
        anchors.fill: parent; visible: !fx.compact && fx.has("gravity_up")
        Repeater {
            model: 9
            delegate: Rectangle {
                required property int index
                width: Math.max(1, fx.cell * 0.08); height: fx.cell * (2 + (index % 3))
                x: (index * 0.113 + 0.05) % 1 * fx.width
                color: "#ffb36b"; opacity: 0.55; radius: width / 2
                NumberAnimation on y { from: -fx.cell * 4; to: fx.height; duration: 420 + index * 47; loops: Animation.Infinite; running: parent.visible && !Theme.reducedMotion }
            }
        }
    }
    // gravity_down: slow-motion blue tint + slow ripples
    Item {
        anchors.fill: parent; visible: !fx.compact && fx.has("gravity_down")
        Rectangle { anchors.fill: parent; color: "#4da6ff"; opacity: 0.08 }
        Rectangle {   // edge vignette (left/right)
            anchors.fill: parent; opacity: 0.15
            gradient: Gradient { orientation: Gradient.Horizontal
                GradientStop { position: 0; color: "#4da6ff" } GradientStop { position: 0.18; color: "transparent" }
                GradientStop { position: 0.82; color: "transparent" } GradientStop { position: 1; color: "#4da6ff" } }
        }
        Rectangle {
            anchors.centerIn: parent; width: parent.width * 0.6; height: width; radius: width / 2
            color: "transparent"; border.color: "#404da6ff"; border.width: 1.5
            SequentialAnimation on scale { running: parent.visible && !Theme.reducedMotion; loops: Animation.Infinite
                NumberAnimation { from: 0.4; to: 1.6; duration: 2200; easing.type: Easing.OutQuad } }
            SequentialAnimation on opacity { running: parent.visible && !Theme.reducedMotion; loops: Animation.Infinite
                NumberAnimation { from: 1; to: 0; duration: 2200 } }
        }
    }
    // garbage_shield: hexagon energy shield with absorb counter
    Item {
        id: shield
        anchors.fill: parent; visible: !fx.compact && player && player.shield > 0
        Canvas {
            anchors.fill: parent
            property real phase: 0
            NumberAnimation on phase { from: 0; to: 1; duration: 1800; loops: Animation.Infinite; running: shield.visible && !Theme.reducedMotion }
            onPhaseChanged: requestPaint()
            onVisibleChanged: requestPaint()
            onPaint: {
                const ctx = getContext("2d"); ctx.reset()
                const r = Math.max(6, fx.cell * 0.9), h = r * Math.sqrt(3)
                ctx.lineWidth = Math.max(1, fx.cell * 0.06)
                for (let row = 0; row * h * 0.5 < height + h; ++row)
                    for (let col = 0; col * r * 3 < width + r * 3; ++col) {
                        const cx = col * r * 3 + (row % 2 ? r * 1.5 : 0), cy = row * h * 0.5
                        const a = 0.12 + 0.18 * Math.max(0, Math.sin((cy / height - phase) * Math.PI * 2))
                        ctx.strokeStyle = Qt.rgba(0.24, 1.0, 0.94, a)
                        ctx.beginPath()
                        for (let k = 0; k < 6; ++k) { const t = Math.PI / 3 * k; const px = cx + r * Math.cos(t) * 0.92, py = cy + r * Math.sin(t) * 0.92; k ? ctx.lineTo(px, py) : ctx.moveTo(px, py) }
                        ctx.closePath(); ctx.stroke()
                    }
            }
        }
        Rectangle { anchors.fill: parent; color: "transparent"; border.color: "#3dfff0"; border.width: 2; radius: 4; opacity: 0.8 }
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: fx.cell * 0.4
            width: shieldText.implicitWidth + 16; height: Math.max(18, fx.cell * 1.1); radius: height / 2
            color: "#c0062a2e"; border.color: "#3dfff0"
            Text { id: shieldText; anchors.centerIn: parent; text: "⬡ " + (player ? player.shield : 0); color: "#3dfff0"; font.bold: true; font.pixelSize: Math.max(10, fx.cell * 0.65) }
        }
    }
    // board_shake handled by the parent (translation); edge flash here
    Rectangle { anchors.fill: parent; visible: !fx.compact && fx.has("board_shake"); color: "transparent"; border.color: "#ff5fd2"; border.width: 2; opacity: 0.7 }
}
