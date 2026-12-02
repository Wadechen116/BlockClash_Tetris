import QtQuick
import QtQuick.Controls
import BlockClash

Button {
    id: b
    property color glow: Theme.neon
    property bool primary: false
    implicitHeight: 50
    implicitWidth: 220
    font.pixelSize: 17
    font.bold: true
    hoverEnabled: true
    scale: !enabled ? 1 : down ? 0.96 : hovered ? 1.03 : 1
    Behavior on scale { NumberAnimation { duration: Theme.fast; easing.type: Easing.OutBack } }
    onHoveredChanged: if (hovered && enabled) audio.play("ui.hover")
    onClicked: audio.play("ui.click")
    contentItem: Text {
        text: b.text; font: b.font; color: b.enabled ? (b.primary ? Theme.bg : Theme.text) : Theme.textDim
        horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; fontSizeMode: Text.HorizontalFit; minimumPixelSize: 9
    }
    background: Item {
        Rectangle {   // outer glow
            anchors.fill: parent; anchors.margins: -4; radius: Theme.radius + 4
            color: "transparent"; border.color: b.glow; border.width: 2
            opacity: b.enabled && (b.hovered || b.activeFocus) ? 0.35 : 0
            Behavior on opacity { NumberAnimation { duration: Theme.fast } }
        }
        Rectangle {
            anchors.fill: parent; radius: Theme.radius
            gradient: Gradient {
                GradientStop { position: 0; color: b.primary ? Qt.lighter(b.glow, 1.15) : (b.down ? "#1c2766" : (b.hovered ? "#22306f" : "#161f55")) }
                GradientStop { position: 1; color: b.primary ? Qt.darker(b.glow, 1.25) : (b.down ? "#10173f" : "#0f1640") }
            }
            border.color: b.enabled ? b.glow : Theme.cardBorder
            border.width: b.activeFocus ? 2.5 : 1.5
            Rectangle { x: Theme.radius * 0.6; y: 1; width: parent.width - Theme.radius * 1.2; height: 1; color: "#40ffffff" }
        }
    }
}
