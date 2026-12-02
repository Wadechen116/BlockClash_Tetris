import QtQuick
import BlockClash

// Status: effect icon inside a remaining-time ring, seconds left, source name, and a
// "可反制" mark when a garbage shield can counter it. Readable with reduced motion (no animation needed).
Item {
    id: chip
    property string kind
    property real progress: -1          // remaining fraction (-1 = until consumed)
    property int seconds: -1
    property string source: ""
    property bool counterable: false
    property real size: 28
    property bool detailed: true        // false: icon + ring only
    width: detailed ? row.implicitWidth : size; height: detailed ? Math.max(size, col.implicitHeight) : size
    readonly property color col: Theme.effectColor(kind)
    Row {
        id: row; spacing: 6
        Item {
            width: chip.size; height: chip.size
            Rectangle { anchors.fill: parent; radius: width / 2; color: "#e00a0f2a"; border.color: Qt.rgba(chip.col.r, chip.col.g, chip.col.b, 0.35); border.width: 1 }
            Canvas {
                anchors.fill: parent
                property real p: chip.progress
                onPChanged: requestPaint()
                onPaint: {
                    const c = getContext("2d"); c.reset()
                    const r = width / 2 - 1.5
                    c.lineWidth = 2.5; c.strokeStyle = chip.col; c.lineCap = "round"
                    c.beginPath()
                    const frac = p < 0 ? 1 : Math.max(0, Math.min(1, p))
                    c.arc(width / 2, height / 2, r, -Math.PI / 2, -Math.PI / 2 + Math.PI * 2 * frac, false)
                    c.stroke()
                }
            }
            EffectIcon { anchors.centerIn: parent; width: chip.size * 0.56; height: width; kind: chip.kind }
        }
        Column {
            id: col
            visible: chip.detailed
            anchors.verticalCenter: parent.verticalCenter
            Text {
                text: Theme.effectLabel(chip.kind) + (chip.seconds >= 0 ? "  " + chip.seconds + qsTr(" 秒") : "")
                color: chip.col; font.pixelSize: 12; font.bold: true
            }
            Text {
                visible: chip.source !== "" || chip.counterable
                text: (chip.source !== "" ? qsTr("來自 %1").arg(chip.source) : "") + (chip.counterable ? (chip.source !== "" ? qsTr("・") : "") + qsTr("可反制") : "")
                color: "#c9d4f2"; font.pixelSize: 11
            }
        }
    }
}
