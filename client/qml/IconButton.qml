import QtQuick
import QtQuick.Controls
import BlockClash

// Icon-only action button (same neon look as NeonButton). `tip` is the translated action name: it is the
// accessible name, the desktop hover tooltip and the touch long-press hint.
NeonButton {
    id: b
    property string iconName
    property string tip
    property string fallback: ""
    property real iconSize: Math.max(24, Math.min(width, height) * 0.56)
    implicitWidth: 48; implicitHeight: 44
    text: tip   // keeps keyboard/a11y semantics of Button; visual is the icon
    Accessible.name: tip
    Accessible.description: tip
    display: AbstractButton.IconOnly
    property bool hinting: false
    onPressAndHold: hinting = true
    onReleased: hintReset.restart()
    Timer { id: hintReset; interval: 1200; onTriggered: b.hinting = false }
    ToolTip.visible: tip !== "" && ((hovered && !down) || hinting)
    ToolTip.delay: hinting ? 0 : 500
    ToolTip.text: tip
    property bool showText: false   // icon + words, for confirmations where the wording matters
    contentItem: Item {
        Row {
            anchors.centerIn: parent; spacing: 8
            Icon {
                id: glyph
                anchors.verticalCenter: parent.verticalCenter; width: b.iconSize; height: b.iconSize
                name: b.iconName; fallback: b.fallback
                color: b.enabled ? (b.primary ? Theme.bg : Theme.text) : Theme.textDim
            }
            Text {
                visible: b.showText; anchors.verticalCenter: parent.verticalCenter
                width: Math.min(implicitWidth, Math.max(0, b.availableWidth - glyph.width - 8))
                text: b.tip; font: b.font; elide: Text.ElideRight
                color: b.enabled ? (b.primary ? Theme.bg : Theme.text) : Theme.textDim
            }
        }
    }
}
