import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BlockClash

Item {
    id: root
    objectName: "menu"
    readonly property bool narrow: width < 640

    // code-native animated backdrop: slow falling translucent blocks
    Repeater {
        model: Theme.reducedMotion ? 0 : 14
        delegate: Rectangle {
            required property int index
            readonly property real sz: 18 + (index * 7) % 26
            width: sz; height: sz; radius: 3
            color: [Theme.neon, Theme.neon2, Theme.accent, Theme.good][index % 4]
            opacity: 0.07
            x: (index * 137) % Math.max(1, root.width)
            NumberAnimation on y { from: -60; to: root.height + 60; duration: 9000 + index * 900; loops: Animation.Infinite; running: true }
        }
    }

    component ModeCard: Item {
        id: card
        property string title
        property string subtitle
        property string glyph: ""      // text fallback when the mode icon file is missing
        property string icon: ""
        property color glow: Theme.neon
        property bool needsServer: false
        signal activated()
        Layout.fillWidth: true
        implicitHeight: root.narrow ? 84 : 116
        activeFocusOnTab: true
        Keys.onReturnPressed: activated()
        Keys.onSpacePressed: activated()
        scale: ma.pressed ? 0.97 : ma.containsMouse ? 1.025 : 1
        Behavior on scale { NumberAnimation { duration: Theme.fast; easing.type: Easing.OutBack } }
        GlassPanel {
            anchors.fill: parent; elevation: ma.containsMouse ? 3 : 2
            borderColor: ma.containsMouse || card.activeFocus ? card.glow : Theme.glassBorder
            Rectangle {   // accent glow strip
                width: 4; height: parent.height - 28; radius: 2; x: 14; anchors.verticalCenter: parent.verticalCenter
                gradient: Gradient { GradientStop { position: 0; color: Qt.lighter(card.glow, 1.3) } GradientStop { position: 1; color: card.glow } }
            }
            Rectangle {   // glyph tile
                id: glyphTile
                width: root.narrow ? 44 : 52; height: width; radius: 10
                x: 30; anchors.verticalCenter: parent.verticalCenter
                gradient: Gradient { GradientStop { position: 0; color: Qt.rgba(card.glow.r, card.glow.g, card.glow.b, 0.35) } GradientStop { position: 1; color: Qt.rgba(card.glow.r, card.glow.g, card.glow.b, 0.08) } }
                border.color: card.glow; border.width: 1
                Icon { anchors.centerIn: parent; width: parent.width * 0.62; height: width; name: card.icon; fallback: card.glyph; color: Theme.text }
            }
            Column {
                anchors.verticalCenter: parent.verticalCenter; anchors.left: glyphTile.right; anchors.leftMargin: 16; anchors.right: parent.right; anchors.rightMargin: 16
                spacing: 4
                Text { text: card.title; color: Theme.text; font.pixelSize: root.narrow ? 19 : 21; font.bold: true; wrapMode: Text.Wrap; width: parent.width }
                Text { text: card.subtitle + (card.needsServer && !net.loggedIn ? qsTr("・需連線") : ""); color: "#b8c4e6"; font.pixelSize: 13; wrapMode: Text.Wrap; width: parent.width }
            }
        }
        MouseArea {
            id: ma; anchors.fill: parent; hoverEnabled: true; cursorShape: Qt.PointingHandCursor
            onClicked: { audio.play("ui.confirm"); card.activated() }
            onContainsMouseChanged: if (containsMouse) audio.play("ui.hover")
        }
    }

    Flickable {
        anchors.fill: parent
        contentHeight: col.implicitHeight + 60
        clip: true
        // colBox owns the position; the layout itself stays at y 0, so its rearrange cannot feed back into y (binding loop)
        Item {
            id: colBox
            width: Math.min(parent.width - 32, 760)
            height: col.implicitHeight
            x: (parent.width - width) / 2
            y: Math.max(root.narrow ? 24 : 40, (root.height - col.implicitHeight) / 2 - 16)
        ColumnLayout {
            id: col
            width: parent.width
            spacing: 16

            // hero: blocks fall into place behind the title, then the title fades in
            Item {
                id: hero
                Layout.fillWidth: true
                implicitHeight: root.narrow ? 190 : 236
                readonly property real u: root.narrow ? 16 : 22
                // stack silhouette: [col,row,colorIndex]
                readonly property var cells: [[0,0,1],[1,0,1],[2,0,1],[1,1,1],  [3,0,0],[4,0,0],[4,1,0],[5,1,0],
                                              [6,0,2],[7,0,2],[6,1,2],[7,1,2],  [8,0,3],[9,0,3],[10,0,3],[11,0,3],
                                              [12,0,0],[12,1,0],[13,1,0],[13,2,0], [14,0,1],[15,0,1],[15,1,1],[15,2,1]]
                readonly property real stackW: 16 * u
                Repeater {
                    model: hero.cells
                    delegate: Rectangle {
                        id: blk
                        required property var modelData
                        required property int index
                        readonly property real tx: (hero.width - hero.stackW) / 2 + modelData[0] * hero.u
                        readonly property real ty: hero.height - (modelData[1] + 1) * hero.u
                        x: tx; y: Theme.reducedMotion ? ty : -hero.u * 3
                        width: hero.u - 2; height: width; radius: 4
                        opacity: 0.30
                        gradient: Gradient {
                            GradientStop { position: 0; color: Qt.lighter([Theme.neon, Theme.neon2, Theme.accent, Theme.good][blk.modelData[2]], 1.3) }
                            GradientStop { position: 1; color: [Theme.neon, Theme.neon2, Theme.accent, Theme.good][blk.modelData[2]] }
                        }
                        SequentialAnimation on y {
                            running: !Theme.reducedMotion
                            PauseAnimation { duration: 80 + Math.floor(blk.index / 4) * 170 }
                            NumberAnimation { to: blk.ty; duration: 420; easing.type: Easing.OutBounce }
                        }
                    }
                }
                Rectangle {   // soft glow under the title
                    anchors.centerIn: titleCol; width: titleCol.width * 1.2; height: titleCol.height * 1.4; radius: height / 2
                    color: Theme.neon; opacity: 0.06
                }
                Column {
                    id: titleCol
                    anchors.horizontalCenter: parent.horizontalCenter; anchors.top: parent.top; anchors.topMargin: root.narrow ? 8 : 4
                    spacing: 4
                    opacity: Theme.reducedMotion ? 1 : 0
                    NumberAnimation on opacity { running: !Theme.reducedMotion; from: 0; to: 1; duration: 600; easing.type: Easing.OutCubic }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: Theme.appName; font.pixelSize: root.narrow ? 48 : 76; font.bold: true; font.letterSpacing: 1
                        color: Theme.neon; style: Text.Raised; styleColor: "#6a2cff"
                    }
                    Text { anchors.horizontalCenter: parent.horizontalCenter; text: qsTr("落塊消行・即時對戰"); color: "#b8c4e6"; font.pixelSize: 16; font.letterSpacing: 4 }
                }
            }
            // profile chip: only real server data, nothing invented
            Rectangle {
                Layout.alignment: Qt.AlignHCenter
                implicitWidth: chipRow.implicitWidth + 24; implicitHeight: 48; radius: 24
                color: "#c0101838"; border.color: net.loggedIn ? Theme.good : Theme.glassBorder
                Row {
                    id: chipRow; anchors.centerIn: parent; spacing: 12
                    Rectangle {
                        width: 32; height: 32; radius: 16; anchors.verticalCenter: parent.verticalCenter
                        gradient: Gradient { GradientStop { position: 0; color: Theme.neon } GradientStop { position: 1; color: Theme.neon2 } }
                        Text { anchors.centerIn: parent; text: (net.playerName || "?").charAt(0).toUpperCase(); color: Theme.bg; font.bold: true; font.pixelSize: 16 }
                    }
                    Text { anchors.verticalCenter: parent.verticalCenter; text: net.playerName; color: Theme.text; font.pixelSize: 15; font.bold: true }
                    Rectangle { width: 8; height: 8; radius: 4; anchors.verticalCenter: parent.verticalCenter; color: net.loggedIn ? Theme.good : "#7d8bb3" }
                    Text {
                        anchors.verticalCenter: parent.verticalCenter
                        text: net.loggedIn ? qsTr("%1 %2・積分 %3").arg(net.currencyName).arg(net.profile.coins).arg(net.profile.mmr) : qsTr("離線遊玩")
                        color: net.loggedIn ? Theme.accent : "#b8c4e6"; font.pixelSize: 13
                    }
                }
            }

            Text {   // currency rules: only backend walletPolicy metadata, never hard-coded numbers
                Layout.alignment: Qt.AlignHCenter; Layout.fillWidth: true; Layout.maximumWidth: 520
                horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                text: net.walletInfoText; color: "#b8c4e6"; font.pixelSize: 12
            }
            Text { text: qsTr("離線"); color: "#b8c4e6"; font.pixelSize: 13; font.letterSpacing: 2; Layout.topMargin: 8 }
            GridLayout {
                Layout.fillWidth: true; columns: root.narrow ? 1 : 2; columnSpacing: 16; rowSpacing: 16
                ModeCard { title: qsTr("單人"); subtitle: qsTr("練習與挑戰高分"); glyph: "1"; icon: "mode_solo"; onActivated: game.startSolo() }
                ModeCard {
                    readonly property var pb: { game.resultStats; return game.personalBests() }
                    title: qsTr("競速 40 行"); glow: Theme.accent; glyph: "40"; icon: "mode_sprint"
                    subtitle: pb.sprintMs > 0 ? qsTr("個人最佳 %1 秒").arg(Number(pb.sprintMs / 1000).toLocaleString(Qt.locale(), "f", 2)) : qsTr("最快消 40 行")
                    onActivated: game.startSprint()
                }
                ModeCard {
                    readonly property var pb: { game.resultStats; return game.personalBests() }
                    title: qsTr("限時 2 分鐘"); glow: Theme.good; glyph: "2:00"; icon: "mode_ultra"
                    subtitle: pb.ultraScore > 0 ? qsTr("個人最佳 %1 分").arg(Number(pb.ultraScore).toLocaleString(Qt.locale(), "f", 0)) : qsTr("2 分鐘內拿最高分")
                    onActivated: game.startUltra()
                }
                ModeCard {
                    title: qsTr("對戰電腦"); subtitle: qsTr("難度：%1").arg(diff.displayText); glow: Theme.neon2; glyph: "AI"; icon: "mode_cpu"
                    onActivated: game.startVsCpu(diff.currentIndex)
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Text { text: qsTr("電腦難度"); color: Theme.textDim }
                NeonCombo {
                    id: diff; model: [qsTr("簡單"), qsTr("普通"), qsTr("困難"), qsTr("專家")]
                    currentIndex: prefs.cpuDifficulty; onActivated: prefs.cpuDifficulty = currentIndex
                    Layout.preferredWidth: 160
                }
            }

            Text { text: qsTr("連線"); color: "#b8c4e6"; font.pixelSize: 13; font.letterSpacing: 2; Layout.topMargin: 8 }
            GridLayout {
                Layout.fillWidth: true; columns: root.narrow ? 1 : 3; columnSpacing: 16; rowSpacing: 16
                ModeCard { title: qsTr("線上對戰 1v1"); subtitle: qsTr("系統配對"); glyph: "VS"; icon: "mode_online"; needsServer: true; onActivated: win.open("queue", { teamSize: 1 }) }
                ModeCard { title: qsTr("團隊對戰"); subtitle: qsTr("2v2 – 5v5・可組隊"); glow: Theme.good; glyph: "5v5"; icon: "mode_team"; needsServer: true; onActivated: win.open("queue", { teamSize: 2 }) }
                ModeCard { title: qsTr("點對點連線"); subtitle: qsTr("區網直連 1v1"); glow: Theme.accent; glyph: "P2P"; icon: "mode_p2p"; onActivated: win.open("p2p") }
            }

            GridLayout {
                Layout.fillWidth: true; Layout.topMargin: 6; columns: root.narrow ? 2 : 3; columnSpacing: 16; rowSpacing: 16
                IconButton { iconName: "shop"; fallback: "$"; tip: qsTr("商店"); glow: Theme.accent; Layout.fillWidth: true; implicitHeight: 50; onClicked: win.open("shop") }
                IconButton { iconName: "settings"; fallback: "⚙"; tip: qsTr("設定"); glow: Theme.textDim; Layout.fillWidth: true; implicitHeight: 50; onClicked: win.open("settings") }
                IconButton { iconName: "tutorial"; fallback: "?"; tip: qsTr("新手教學"); glow: Theme.textDim; Layout.fillWidth: true; implicitHeight: 50; onClicked: win.open("tutorial") }
            }
            Text {
                Layout.alignment: Qt.AlignHCenter; Layout.topMargin: 8
                color: net.loggedIn ? Theme.good : Theme.textDim; font.pixelSize: 12
                text: qsTr("伺服器：%1").arg(net.status)
            }
        }
        } // colBox
    }
}
