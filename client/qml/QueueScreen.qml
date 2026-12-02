import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BlockClash

Item {
    id: root
    objectName: "queue"
    property int teamSize: 1
    Component.onCompleted: if (!net.connected) net.connectToServer()
    StackView.onRemoved: if (net.queued) net.cancelQueue()

    Flickable {
        anchors.fill: parent; contentHeight: col.implicitHeight + 40; clip: true
        ColumnLayout {
            id: col
            width: Math.min(parent.width - 40, 440); x: (parent.width - width) / 2; y: 20
            spacing: 12
            Text { text: root.teamSize === 1 ? qsTr("線上對戰 1v1") : qsTr("團隊對戰"); color: Theme.neon; font.pixelSize: 30; font.bold: true }
            Text { text: qsTr("伺服器狀態：%1").arg(net.status); color: net.loggedIn ? Theme.good : Theme.textDim; font.pixelSize: 15 }

            RowLayout {
                visible: root.teamSize > 1 && !net.queued
                Text { text: qsTr("隊伍人數"); color: Theme.text; font.pixelSize: 16 }
                Repeater {
                    model: [2, 3, 4, 5]
                    delegate: NeonButton {
                        required property int modelData
                        text: modelData + "v" + modelData; implicitWidth: 64
                        glow: root.teamSize === modelData ? Theme.accent : Theme.neon
                        onClicked: root.teamSize = modelData
                    }
                }
            }
            // party (team mode)
            Rectangle {
                visible: root.teamSize > 1
                Layout.fillWidth: true; implicitHeight: partyCol.implicitHeight + 20
                color: Theme.panel; radius: Theme.radius; border.color: Theme.panelLight
                ColumnLayout {
                    id: partyCol; anchors.fill: parent; anchors.margins: 10; spacing: 8
                    Text { text: net.partyCode ? qsTr("隊伍代碼：%1").arg(net.partyCode) : qsTr("組隊（可選）"); color: Theme.text; font.pixelSize: 16 }
                    Text { visible: net.partyMembers.length > 0; text: qsTr("成員：%1").arg(net.partyMembers.join(qsTr("、"))); color: Theme.textDim; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    RowLayout {
                        visible: !net.partyCode
                        NeonButton { text: qsTr("建立隊伍"); implicitWidth: 120; enabled: net.loggedIn; onClicked: net.createParty() }
                        NeonField { id: codeField; placeholderText: qsTr("輸入代碼"); Layout.fillWidth: true; implicitHeight: 44 }
                        NeonButton { text: qsTr("加入"); implicitWidth: 80; enabled: net.loggedIn && codeField.text.length > 0; onClicked: net.joinParty(codeField.text) }
                    }
                    NeonButton { visible: !!net.partyCode; text: qsTr("離開隊伍"); glow: Theme.danger; onClicked: net.leaveParty() }
                }
            }

            NeonButton {
                Layout.fillWidth: true; visible: !net.queued
                text: net.loggedIn ? qsTr("開始配對") : qsTr("連線到伺服器")
                onClicked: net.loggedIn ? net.joinQueue(root.teamSize, false) : net.connectToServer()
            }

            // waiting
            ColumnLayout {
                visible: net.queued
                Layout.fillWidth: true; spacing: 10
                BusyIndicator { running: net.queued; Layout.alignment: Qt.AlignHCenter }
                Text {
                    Layout.alignment: Qt.AlignHCenter; color: Theme.text; font.pixelSize: 18
                    text: qsTr("配對中（%1v%1）… 等待人數 %2").arg(net.queueTeamSize).arg(net.queueWaiting)
                }
                Text {
                    Layout.alignment: Qt.AlignHCenter; color: Theme.textDim
                    property int secs: 0
                    text: qsTr("已等待 %1 秒").arg(secs)
                    Timer { running: net.queued; interval: 1000; repeat: true; onTriggered: parent.secs++ }
                    Connections { target: net; function onQueueChanged() { if (!net.queued) parent.secs = 0 } }
                }
                NeonButton { Layout.fillWidth: true; text: qsTr("取消配對"); glow: Theme.danger; onClicked: net.cancelQueue() }
            }
            IconButton { Layout.fillWidth: true; implicitHeight: 50; iconName: "back"; fallback: "‹"; tip: qsTr("返回"); glow: Theme.textDim; onClicked: stack.pop() }
        }
    }
}
