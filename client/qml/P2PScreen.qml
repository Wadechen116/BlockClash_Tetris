import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BlockClash

Item {
    objectName: "p2p"
    StackView.onRemoved: if (p2p.state !== P2PSession.Running) { if (p2pFlow.phase !== P2PTicketFlow.Idle) p2pFlow.cancel(); p2p.close() }
    Connections { target: net; function onP2pRoom(code) { roomCode.text = code } }

    Flickable {
        anchors.fill: parent; contentHeight: col.implicitHeight + 40; clip: true
        ColumnLayout {
            id: col
            width: Math.min(parent.width - 40, 460); x: (parent.width - width) / 2; y: 20
            spacing: 12
            Text { text: qsTr("點對點連線"); color: Theme.neon; font.pixelSize: 30; font.bold: true }
            // Registered pairing: item loadout -> ticket -> connect (P2PTicketFlow). Signaling errors shown here too.
            Rectangle {
                id: ticketPanel
                visible: p2pFlow.phase !== P2PTicketFlow.Idle
                Layout.fillWidth: true; implicitHeight: tCol.implicitHeight + 20; radius: Theme.radius
                color: Theme.panel; border.width: 2
                border.color: p2pFlow.phase === P2PTicketFlow.Failed ? Theme.danger : Theme.neon
                readonly property var names: ({ item_haste: qsTr("加速對手"), item_slow: qsTr("減速自己"), item_obscure: qsTr("遮蔽預覽") })
                ColumnLayout {
                    id: tCol; anchors.fill: parent; anchors.margins: 10; spacing: 8
                    RowLayout {
                        Layout.fillWidth: true; spacing: 8
                        Icon { name: p2pFlow.phase === P2PTicketFlow.Failed ? "warning" : "mode_p2p"; color: p2pFlow.phase === P2PTicketFlow.Failed ? Theme.danger : Theme.neon; implicitWidth: 28; implicitHeight: 28 }
                        Text {
                            Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 18; color: Theme.accent
                            text: p2pFlow.phase === P2PTicketFlow.Choosing ? qsTr("選擇本場道具")
                                : p2pFlow.phase === P2PTicketFlow.Requesting ? qsTr("申請道具票證中…")
                                : p2pFlow.phase === P2PTicketFlow.Connecting ? qsTr("已取得票證，連線對手中…")
                                : qsTr("無法開始道具對戰")
                        }
                        Icon { visible: p2pFlow.phase === P2PTicketFlow.Choosing; name: "timer"; color: Theme.textDim; implicitWidth: 22; implicitHeight: 22 }
                        Text {
                            visible: p2pFlow.phase === P2PTicketFlow.Choosing
                            text: p2pFlow.secondsLeft; font.pixelSize: 22; font.bold: true
                            color: p2pFlow.secondsLeft <= 5 ? Theme.danger : Theme.text
                            Accessible.name: qsTr("剩餘 %1 秒").arg(p2pFlow.secondsLeft)
                        }
                    }
                    Text {
                        visible: p2pFlow.message !== ""; text: p2pFlow.message
                        color: Theme.danger; wrapMode: Text.Wrap; Layout.fillWidth: true; font.pixelSize: 15
                    }
                    Repeater {
                        model: p2pFlow.canEdit ? p2pFlow.loadout : []
                        delegate: RowLayout {
                            required property var modelData
                            Layout.fillWidth: true; spacing: 8
                            opacity: modelData.owned > 0 ? 1 : 0.45
                            Icon {
                                name: modelData.sku; implicitWidth: 34; implicitHeight: 34
                                color: modelData.uses > 0 ? Theme.neon : Theme.textDim
                                Accessible.name: ticketPanel.names[modelData.sku] || modelData.sku
                            }
                            Text {
                                Layout.fillWidth: true; elide: Text.ElideRight; color: Theme.text; font.pixelSize: 15
                                text: ticketPanel.names[modelData.sku] || modelData.sku
                            }
                            Text { text: "×" + modelData.owned; color: Theme.textDim; font.pixelSize: 13; Accessible.name: qsTr("擁有 %1").arg(modelData.owned) }
                            IconButton {
                                iconName: "move_left"; fallback: "−"; tip: qsTr("減少"); implicitWidth: 44
                                enabled: modelData.uses > 0; onClicked: p2pFlow.setUses(modelData.sku, modelData.uses - 1)
                            }
                            Text { text: modelData.uses; color: Theme.accent; font.pixelSize: 20; font.bold: true; horizontalAlignment: Text.AlignHCenter; Layout.preferredWidth: 28 }
                            IconButton {
                                iconName: "move_right"; fallback: "+"; tip: qsTr("增加"); implicitWidth: 44
                                enabled: modelData.uses < Math.min(modelData.owned, 99); onClicked: p2pFlow.setUses(modelData.sku, modelData.uses + 1)
                            }
                        }
                    }
                    Text {
                        visible: p2pFlow.canEdit
                        text: p2pFlow.totalUses === 0 ? qsTr("未選道具：本場仍會申請空票證（雙方必須都有票證）") : qsTr("時間到會自動以目前選擇申請票證")
                        color: Theme.textDim; font.pixelSize: 13; wrapMode: Text.Wrap; Layout.fillWidth: true
                    }
                    RowLayout {
                        Layout.fillWidth: true; spacing: 8
                        IconButton {
                            visible: p2pFlow.canEdit; Layout.fillWidth: true; iconName: "confirm"; fallback: "✓"; tip: qsTr("確認道具")
                            showText: true; primary: true; onClicked: p2pFlow.confirm()
                        }
                        IconButton {
                            visible: p2pFlow.canEdit && p2pFlow.totalUses > 0; iconName: "cancel"; fallback: "∅"; tip: qsTr("清空道具")
                            onClicked: p2pFlow.clearLoadout()
                        }
                        IconButton {
                            visible: p2pFlow.canRetry; Layout.fillWidth: true; iconName: "retry"; fallback: "↻"; tip: qsTr("重試")
                            showText: true; primary: true; onClicked: p2pFlow.retry()
                        }
                        IconButton {
                            visible: p2pFlow.phase !== P2PTicketFlow.Connecting; iconName: "exit"; fallback: "×"; tip: qsTr("放棄配對"); glow: Theme.danger
                            onClicked: p2pFlow.cancel()
                        }
                    }
                }
            }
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
                        NeonButton { text: net.loggedIn ? qsTr("建立房間") : qsTr("連線伺服器"); implicitWidth: 130; onClicked: net.loggedIn ? net.p2pOffer("", p2p.sessionPublicKey) : net.connectToServer() }
                        NeonField { id: roomCode; placeholderText: qsTr("房間代碼"); Layout.fillWidth: true; implicitHeight: 44 }
                        NeonButton { text: qsTr("加入"); implicitWidth: 80; enabled: net.loggedIn && roomCode.text.length > 0; onClicked: net.p2pJoin(roomCode.text, p2p.sessionPublicKey) }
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
