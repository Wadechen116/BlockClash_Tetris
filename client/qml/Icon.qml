import QtQuick
import QtQuick.Effects
import BlockClash

// Monochrome UI icon from assets/icons/<name>.svg (24x24 viewBox), tinted with `color`.
// Missing file -> `fallback` text glyph (Icons logs the miss once), so the UI never shows a hole.
Item {
    id: ic
    property string name
    property color color: Theme.text
    property string fallback: ""
    implicitWidth: 24; implicitHeight: 24
    readonly property url src: Icons.url(name)
    readonly property bool ok: src.toString() !== "" && img.status !== Image.Error
    // tint by the icon's ALPHA only: a solid colour rect masked by the rendered SVG (source RGB is ignored)
    Image {
        id: img; anchors.fill: parent; visible: false; layer.enabled: ic.ok
        source: ic.src; fillMode: Image.PreserveAspectFit; smooth: true; asynchronous: false
        sourceSize: Qt.size(Math.ceil(ic.width * Screen.devicePixelRatio), Math.ceil(ic.height * Screen.devicePixelRatio))
    }
    Rectangle { id: tint; anchors.fill: parent; color: ic.color; visible: false; layer.enabled: ic.ok }
    MultiEffect {
        anchors.fill: parent; visible: ic.ok; source: tint
        maskEnabled: true; maskSource: img; maskThresholdMin: 0.0; maskSpreadAtMin: 0.0
    }
    Text {
        anchors.centerIn: parent; visible: !ic.ok
        text: ic.fallback; color: ic.color; font.bold: true
        font.pixelSize: Math.max(8, Math.min(ic.height * 0.8, ic.width * 0.8 / Math.max(1, text.length * 0.6)))
    }
}
