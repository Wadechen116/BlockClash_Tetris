import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BlockClash

Item {
    objectName: "p2p"
    StackView.onRemoved: if (p2p.state !== P2PSession.Running) p2p.close()
    Connections { target: net; function onP2pRoom(code) { roomCode.text = code } }

    Flickable {
        anchors.fill: parent; contentHeight: col.implicitHeight + 40; clip: true
        ColumnLayout {
            id: col
            width: Math.min(parent.width - 40, 460); x: (parent.width - width) / 2; y: 20
            spacing: 12
            Text { text: qsTr("點對點連線"); color: Theme.neon; font.pixelSize: 30; font.bold: true }
            Text { text: p2p.statusText; color: p2p.state === P2PSession.Error ? Theme.danger : Theme.text; font.pixelSize: 16; wrapMode: Text.Wrap; Layout.fillWidth: true }

            Rectangle {
                Layout.fillWidth: true; implicitHeight: hostCol.implicitHeight + 20; radius: Theme.radius; color: Theme.panel
                ColumnLayout {
                    id: hostCol; anchors.fill: parent; anchors.margins: 10; spacing: 8
                    Text { text: qsTr("建立主機"); color: Theme.accent; font.pixelSize: 18 }
                    RowLayout {
                        Text { text: qsTr("埠"); color: Theme.text }
                        NeonField { id: portField; text: "7651"; validator: IntValidator { bottom: 1; top: 65535 } implicitWidth: 100; implicitHeight: 44 }
                        NeonButton { text: qsTr("開始等待"); implicitWidth: 130; enabled: p2p.state !== P2PSession.Listening; onClicked: p2p.host(parseInt(portField.text)) }
                    }
                    Text {
                        visible: p2p.state === P2PSession.Listening
                        text: qsTr("請對手輸入：%1").arg(p2p.localAddresses.length ? p2p.localAddresses.map(a => a + ":" + p2p.listenPort).join(qsTr("  或  ")) : qsTr("(找不到區網位址)"))
                        color: Theme.textDim; wrapMode: Text.Wrap; Layout.fillWidth: true
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true; implicitHeight: joinCol.implicitHeight + 20; radius: Theme.radius; color: Theme.panel
                ColumnLayout {
                    id: joinCol; anchors.fill: parent; anchors.margins: 10; spacing: 8
                    Text { text: qsTr("加入主機（IP:埠）"); color: Theme.accent; font.pixelSize: 18 }
                    RowLayout {
                        NeonField { id: addrField; placeholderText: "192.168.1.5:7651"; Layout.fillWidth: true; implicitHeight: 44 }
                        NeonButton { text: qsTr("連線"); implicitWidth: 100; enabled: addrField.text.length > 0; onClicked: p2p.joinHostPort(addrField.text) }
                    }
                }
            }
            Rectangle {
                Layout.fillWidth: true; implicitHeight: sigCol.implicitHeight + 20; radius: Theme.radius; color: Theme.panel
                ColumnLayout {
                    id: sigCol; anchors.fill: parent; anchors.margins: 10; spacing: 8
                    Text { text: qsTr("透過伺服器配對房間"); color: Theme.accent; font.pixelSize: 18 }
                    Text { text: net.loggedIn ? qsTr("已登入") : qsTr("需要先連線伺服器"); color: Theme.textDim }
                    RowLayout {
                        NeonButton { text: net.loggedIn ? qsTr("建立房間") : qsTr("連線伺服器"); implicitWidth: 130; onClicked: net.loggedIn ? net.p2pOffer() : net.connectToServer() }
                        NeonField { id: roomCode; placeholderText: qsTr("房間代碼"); Layout.fillWidth: true; implicitHeight: 44 }
                        NeonButton { text: qsTr("加入"); implicitWidth: 80; enabled: net.loggedIn && roomCode.text.length > 0; onClicked: net.p2pJoin(roomCode.text) }
                    }
                }
            }
            // v1: ticketed (item) P2P is verified by replay with default DAS/ARR (not in the signed record)
            Text { text: qsTr("P2P 道具對戰使用標準 DAS/ARR，你的自訂設定僅用於其他模式"); color: Theme.accent; font.pixelSize: 13; wrapMode: Text.Wrap; Layout.fillWidth: true }
            Text { text: qsTr("註：目前不支援穿越對稱型 NAT，跨網路需開放埠。"); color: Theme.textDim; font.pixelSize: 13; wrapMode: Text.Wrap; Layout.fillWidth: true }
            RowLayout {
                NeonButton { text: qsTr("取消"); glow: Theme.danger; Layout.fillWidth: true; onClicked: p2p.close() }
                IconButton { Layout.fillWidth: true; implicitHeight: 50; iconName: "back"; fallback: "‹"; tip: qsTr("返回"); glow: Theme.textDim; onClicked: stack.pop() }
            }
        }
    }
}
