import QtQuick
import BlockClash

// Opponent / teammate field with name plate, garbage meter and status visuals.
Item {
    id: mb
    property var player
    property real cell: 8
    property bool ally: false
    implicitWidth: cell * 10 + 6
    implicitHeight: plate.height + 4 + cell * 20 + 6 + scoreChip.height
    readonly property alias boardItem: board

    Rectangle {
        id: plate
        width: mb.cell * 10; x: 6; height: Math.max(18, mb.cell * 1.5); radius: 5
        gradient: Gradient {
            orientation: Gradient.Horizontal
            GradientStop { position: 0; color: mb.ally ? "#cc124a34" : "#cc4a1240" }
            GradientStop { position: 1; color: "#00000000" }
        }
        Rectangle { width: 3; height: parent.height; color: mb.ally ? Theme.ally : Theme.enemy; radius: 1 }
        Text {
            anchors.fill: parent; anchors.leftMargin: 7; anchors.rightMargin: 4
            verticalAlignment: Text.AlignVCenter; fontSizeMode: Text.HorizontalFit; minimumPixelSize: 9
            text: mb.player ? mb.player.name : ""
            color: mb.ally ? Theme.ally : Theme.enemy; font.pixelSize: Math.max(10, mb.cell * 0.9); font.bold: true
        }
    }
    Rectangle {   // garbage strip
        x: 0; y: plate.height + 4 + mb.cell * 20 - height
        width: Math.max(3, mb.cell * 0.4); radius: 1
        height: Math.min(20, mb.player ? mb.player.pendingGarbage : 0) * mb.cell
        color: Theme.danger
        Behavior on height { enabled: !Theme.reducedMotion; NumberAnimation { duration: 150 } }
    }
    Item {
        id: boardWrap
        x: 6; y: plate.height + 4
        width: mb.cell * 10; height: mb.cell * 20
        Rectangle {   // frame / danger glow
            anchors.fill: parent; anchors.margins: -2; radius: 4; color: "transparent"
            border.color: mb.player && mb.player.danger ? Theme.danger : (mb.ally ? "#553dff9a" : "#55ff5fd2"); border.width: 2
        }
        BoardItem {
            id: board
            anchors.fill: parent
            player: mb.player; theme: win.boardTheme; showGrid: false; symbols: prefs.colorblind
            SequentialAnimation on x {
                running: mb.player && mb.player.shaking && !Theme.reducedMotion; loops: Animation.Infinite
                NumberAnimation { to: mb.cell * 0.3; duration: 50 } NumberAnimation { to: -mb.cell * 0.3; duration: 100 } NumberAnimation { to: 0; duration: 50 }
            }
        }
        StatusFx { anchors.fill: parent; player: mb.player; cell: mb.cell; compact: true }
        Rectangle { anchors.fill: parent; color: "#c0000010"; visible: !!mb.player && !mb.player.connected
            Text { anchors.centerIn: parent; text: qsTr("斷線中"); color: Theme.textDim; font.pixelSize: Math.max(11, mb.cell) } }
    }
    Rectangle {
        id: scoreChip
        x: 6; y: plate.height + 4 + mb.cell * 20 + 6
        width: mb.cell * 10; height: Math.max(18, mb.cell * 1.6); radius: height / 2
        color: "#c0101838"; border.color: mb.ally ? "#663dff9a" : "#66ff5fd2"; border.width: 1
        Text {
            anchors.centerIn: parent
            text: mb.player ? Number(mb.player.score).toLocaleString(Qt.locale("en_US"), "f", 0) : ""
            color: Theme.text; font.pixelSize: Math.max(10, Math.min(16, mb.cell * 0.95)); font.bold: true
        }
    }
}
