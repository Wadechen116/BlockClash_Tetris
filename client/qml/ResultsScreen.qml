import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Particles
import BlockClash

Item {
    id: res
    objectName: "results"
    property int lastMode: game.mode
    readonly property bool victory: game.won
    readonly property bool neutral: game.resultTitle === qsTr("平手") || game.resultTitle === qsTr("遊戲結束")
    readonly property bool goalDone: !!game.resultStats.completed && game.resultStats.goal > 0
    function num(v, d) { return Number(v).toLocaleString(Qt.locale(), "f", d) }
    readonly property color tone: victory ? Theme.accent : (neutral || goalDone) ? Theme.neon : Theme.danger

    Rectangle { anchors.fill: parent; color: victory ? "#c0100a28" : "#d0050510" }
    Rectangle {   // radial glow
        anchors.centerIn: parent; width: Math.max(parent.width, parent.height) * 0.9; height: width; radius: width / 2
        color: res.tone; opacity: 0.10
    }
    // victory confetti
    ParticleSystem { id: ps; running: res.victory && !Theme.reducedMotion }
    Emitter {
        system: ps; width: parent.width; height: 1; y: -10
        emitRate: res.victory ? 70 : 0; lifeSpan: 3200; size: 12; sizeVariation: 6
        velocity: PointDirection { y: 220; yVariation: 80; xVariation: 80 }
    }
    ItemParticle {
        system: ps
        delegate: Rectangle { width: 10; height: 6; radius: 1; rotation: Math.random() * 180
            color: [Theme.neon, Theme.neon2, Theme.accent, Theme.good][Math.floor(Math.random() * 4)] }
    }

    ColumnLayout {
        // top-weighted on tall screens (no big empty band above the title)
        anchors.horizontalCenter: parent.horizontalCenter
        y: Math.max(20, Math.min((parent.height - implicitHeight) / 2, parent.height * 0.12))
        width: Math.min(parent.width - 40, 460)
        spacing: 18
        Text {
            id: title
            Layout.alignment: Qt.AlignHCenter
            text: game.resultTitle; font.pixelSize: Math.min(96, res.width / 6); font.bold: true
            Layout.maximumWidth: res.width - 24; fontSizeMode: Text.HorizontalFit; minimumPixelSize: 24; horizontalAlignment: Text.AlignHCenter
            color: res.tone; style: Text.Outline; styleColor: Qt.darker(res.tone, 2.5)
            scale: 1
            Component.onCompleted: if (!Theme.reducedMotion) intro.start()
            ParallelAnimation {
                id: intro
                NumberAnimation { target: title; property: "scale"; from: 2.4; to: 1; duration: 520; easing.type: Easing.OutBack }
                NumberAnimation { target: title; property: "opacity"; from: 0; to: 1; duration: 300 }
            }
        }
        GlassPanel {
            Layout.fillWidth: true; implicitHeight: detail.implicitHeight + 40; elevation: 2
            Text {
                id: detail; anchors.centerIn: parent; width: parent.width - 32
                text: game.resultDetail; color: Theme.text; font.pixelSize: 19; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
            }
        }
        // short-session stats: 3 headline numbers + PB + 1-2 actionable tips
        GlassPanel {
            id: statsPanel
            readonly property var st: game.resultStats
            visible: st.goal !== undefined && lastMode === GameSession.Solo
            Layout.fillWidth: true; implicitHeight: statsCol.implicitHeight + 32; elevation: 1
            ColumnLayout {
                id: statsCol; x: 16; y: 16; width: parent.width - 32; spacing: 12   // fixed offset (= centred: panel implicitHeight is statsCol.implicitHeight + 32); anchors.centerIn caused a rearrange loop (I-30)
                RowLayout {
                    Layout.alignment: Qt.AlignHCenter; spacing: 32
                    component Num: ColumnLayout {
                        property string label
                        property string value
                        spacing: 2
                        Text { Layout.alignment: Qt.AlignHCenter; text: parent.value; color: Theme.text; font.pixelSize: 24; font.bold: true }
                        Text { Layout.alignment: Qt.AlignHCenter; text: parent.label; color: Theme.textDim; font.pixelSize: 12 }
                    }
                    Num { label: qsTr("時間"); value: qsTr("%1 秒").arg(res.num((statsPanel.st.timeMs || 0) / 1000, 2)) }
                    Num { label: qsTr("每秒方塊"); value: res.num(statsPanel.st.pps || 0, 2) }
                    Num { label: qsTr("最大連擊"); value: Math.max(0, statsPanel.st.maxCombo || 0) }
                }
                Text {   // PB line: new record / delta vs PB / first record / not eligible (auto-pilot)
                    readonly property var st: statsPanel.st
                    readonly property bool sprint: st.goal === GameSession.GoalSprint
                    readonly property real cur: sprint ? (st.timeMs || 0) : (st.score || 0)
                    readonly property real pb: st.previousBest || 0
                    function fmt(v) { return sprint ? qsTr("%1 秒").arg(res.num(v / 1000, 2)) : qsTr("%1 分").arg(res.num(Math.round(v), 0)) }
                    Layout.fillWidth: true; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                    visible: (sprint || st.goal === GameSession.GoalUltra) && !!st.completed
                    text: st.newBest ? (pb > 0 ? qsTr("★ 新紀錄！%1（舊紀錄 %2，%3）").arg(fmt(cur)).arg(fmt(pb))
                                                   .arg(sprint ? qsTr("快 %1 秒").arg(res.num((pb - cur) / 1000, 2)) : qsTr("多 %1 分").arg(res.num(cur - pb, 0)))
                                             : qsTr("★ 新紀錄！%1（首次完成）").arg(fmt(cur)))
                        : pb > 0 ? qsTr("個人最佳 %1・本次 %2").arg(fmt(pb))
                                     .arg(sprint ? (cur >= pb ? qsTr("慢 %1 秒").arg(res.num((cur - pb) / 1000, 2)) : "")
                                                 : qsTr("少 %1 分").arg(res.num(pb - cur, 0)))
                        : st.pbEligible === false ? qsTr("自動遊玩不列入個人最佳") : ""
                    color: st.newBest ? Theme.accent : Theme.textDim; font.pixelSize: st.newBest ? 18 : 15; font.bold: true
                }
                Repeater {
                    model: statsPanel.st.tips || []
                    delegate: Text {
                        required property string modelData
                        Layout.fillWidth: true; wrapMode: Text.Wrap
                        text: "• " + modelData; color: Theme.text; font.pixelSize: 14
                    }
                }
            }
        }
        Text {   // online rewards: only backend-confirmed values (match_settled)
            visible: lastMode === GameSession.Online && game.settleState !== ""
            Layout.fillWidth: true; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
            text: game.settleState; color: Theme.accent; font.pixelSize: 16; font.bold: true
        }
        Text {   // balance always comes from the authoritative profile (refreshed by the server after match_settled)
            visible: lastMode === GameSession.Online && net.loggedIn
            Layout.fillWidth: true; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
            text: qsTr("目前%1：%2").arg(net.currencyName).arg(net.profile.coins !== undefined ? net.profile.coins : 0)
            color: Theme.text; font.pixelSize: 14
        }
        Text {   // offline results never earn server currency
            visible: lastMode === GameSession.Solo || lastMode === GameSession.VsCpu
            Layout.fillWidth: true; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
            text: qsTr("離線成績不發放遊戲幣"); color: Theme.textDim; font.pixelSize: 13
        }
        Text {
            visible: lastMode === GameSession.P2P && nest.settleState !== qsTr("無需結算")
            Layout.fillWidth: true; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
            text: qsTr("結算：%1").arg(nest.settleState); color: Theme.textDim; font.pixelSize: 14
        }
        IconButton {
            Layout.fillWidth: true; implicitHeight: 52; iconName: "retry"; fallback: "↻"; tip: qsTr("再玩一次"); primary: true; glow: Theme.accent
            visible: lastMode === GameSession.Solo || lastMode === GameSession.VsCpu
            focus: visible
            Keys.onReturnPressed: game.replay()
            onClicked: game.replay()   // same mode / goal / difficulty
        }
        IconButton { Layout.fillWidth: true; implicitHeight: 52; iconName: "home"; fallback: "⌂"; tip: qsTr("回主選單"); glow: Theme.neon2; onClicked: win.goMenu() }
    }
}
