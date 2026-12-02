import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BlockClash

Item {
    id: root
    objectName: "settings"
    property string capturing: ""   // action being rebound
    property int captureSlot: 0

    function actionLabel(a) {
        switch (a) {
        case "left": return qsTr("左移")
        case "right": return qsTr("右移")
        case "softDrop": return qsTr("軟降")
        case "hardDrop": return qsTr("硬降")
        case "rotateCW": return qsTr("順時針旋轉")
        case "rotateCCW": return qsTr("逆時針旋轉")
        case "rotate180": return qsTr("旋轉 180°")
        case "hold": return qsTr("暫存")
        }
        return a
    }

    // key capture overlay
    FocusScope {
        id: capture
        anchors.fill: parent; z: 10; visible: root.capturing !== ""
        focus: visible
        onVisibleChanged: if (visible) forceActiveFocus()
        Keys.onPressed: (e) => {
            e.accepted = true
            if (e.key === Qt.Key_Escape) { root.capturing = ""; return }
            if (!keys.bind(root.capturing, root.captureSlot, e.key)) toast.show(qsTr("此按鍵無法指定"))
            root.capturing = ""
        }
        Rectangle { anchors.fill: parent; color: "#d0000000" }
        MouseArea { anchors.fill: parent; onClicked: root.capturing = "" }
        Text {
            anchors.centerIn: parent; width: parent.width - 40; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
            color: Theme.neon; font.pixelSize: 22
            text: qsTr("請按下「%1」的新按鍵（Esc 取消）").arg(root.actionLabel(root.capturing))
        }
    }

    Flickable {
        anchors.fill: parent; contentHeight: col.implicitHeight + 40; clip: true
        ColumnLayout {
            id: col
            width: Math.min(parent.width - 40, 520); x: (parent.width - width) / 2; y: 20
            spacing: 10
            RowLayout {
                Layout.fillWidth: true
                IconButton { iconName: "back"; fallback: "‹"; tip: qsTr("返回"); glow: Theme.textDim; implicitWidth: 44; implicitHeight: 40; onClicked: stack.pop() }
                Text { text: qsTr("設定"); color: Theme.neon; font.pixelSize: 30; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
            }

            RowLayout {
                spacing: 8
                Icon { name: "language"; fallback: "Aa"; color: Theme.accent; width: 24; height: 24 }
                Text { text: qsTr("語言"); color: Theme.accent; font.pixelSize: 18 }
            }
            NeonCombo {   // "follow system" (default) + each language in its own script; applies immediately
                id: langCombo
                Layout.fillWidth: true
                model: Lang.choices
                textRole: "t"; valueRole: "v"
                function sync() { currentIndex = Math.max(0, indexOfValue(Lang.language)) }
                Component.onCompleted: sync()
                onModelChanged: Qt.callLater(sync)
                onActivated: Lang.language = currentValue
                Accessible.name: qsTr("語言")
            }

            Text { text: qsTr("帳號與伺服器"); color: Theme.accent; font.pixelSize: 18; Layout.topMargin: 8 }
            Text { text: qsTr("玩家名稱"); color: Theme.text }
            NeonField { Layout.fillWidth: true; text: net.playerName; implicitHeight: 44; maximumLength: 24; onEditingFinished: net.playerName = text }
            Text { text: qsTr("伺服器網址"); color: Theme.text }
            NeonField { Layout.fillWidth: true; text: net.serverUrl; implicitHeight: 44; onEditingFinished: net.serverUrl = text; inputMethodHints: Qt.ImhUrlCharactersOnly }
            Text {
                text: net.devMode ? qsTr("開發模式：允許未加密的 ws://") : qsTr("僅允許加密連線（wss://）")
                color: net.devMode ? Theme.danger : Theme.textDim; font.pixelSize: 13
            }
            RowLayout {
                NeonButton { text: net.connected ? qsTr("中斷連線") : qsTr("連線"); Layout.fillWidth: true; onClicked: net.connected ? net.disconnectFromServer() : net.connectToServer() }
                NeonButton { text: qsTr("清除登入憑證"); glow: Theme.danger; Layout.fillWidth: true; onClicked: { net.forgetToken(); toast.show(qsTr("已清除此伺服器的憑證")) } }
            }
            Text { text: qsTr("狀態：%1").arg(net.status); color: Theme.textDim }

            Text { text: qsTr("按鍵"); color: Theme.accent; font.pixelSize: 18; Layout.topMargin: 8 }
            Repeater {
                model: keys.actions
                delegate: RowLayout {
                    required property string modelData
                    Layout.fillWidth: true
                    Icon {
                        width: 24; height: 24; color: Theme.neon
                        name: ({ left: "move_left", right: "move_right", softDrop: "soft_drop", hardDrop: "hard_drop", rotateCW: "rotate_cw",
                                 rotateCCW: "rotate_ccw", rotate180: "rotate_180", hold: "hold" })[modelData] || ""
                    }
                    Text { text: root.actionLabel(modelData); color: Theme.text; Layout.fillWidth: true; font.pixelSize: 15; elide: Text.ElideRight }
                    Repeater {
                        model: 2
                        delegate: NeonButton {
                            required property int index
                            implicitWidth: 96; implicitHeight: 38; font.pixelSize: 15
                            text: { keys.bindingsRevision; return keys.bindingText(modelData, index) }
                            onClicked: { root.captureSlot = index; root.capturing = modelData }
                        }
                    }
                }
            }
            RowLayout {
                Text { text: qsTr("DAS（延遲自動移動）：%1 幀").arg(keys.das); color: Theme.text; Layout.preferredWidth: 260; wrapMode: Text.Wrap }
                Slider { Layout.fillWidth: true; from: 0; to: 30; stepSize: 1; value: keys.das; onMoved: keys.das = value }
            }
            RowLayout {
                Text { text: qsTr("ARR（自動重複速率）：%1 幀").arg(keys.arr); color: Theme.text; Layout.preferredWidth: 260; wrapMode: Text.Wrap }
                Slider { Layout.fillWidth: true; from: 0; to: 10; stepSize: 1; value: keys.arr; onMoved: keys.arr = value }
            }
            Text { text: qsTr("註：P2P 道具對戰固定使用標準 DAS/ARR，此處設定不受影響"); color: Theme.textDim; font.pixelSize: 12; wrapMode: Text.Wrap; Layout.fillWidth: true }
            NeonButton { text: qsTr("恢復預設按鍵"); glow: Theme.textDim; Layout.fillWidth: true; onClicked: keys.resetBindings() }

            Text { text: qsTr("音效與震動"); color: Theme.accent; font.pixelSize: 18; Layout.topMargin: 8 }
            component Check: CheckBox {
                contentItem: Text { text: parent.text; color: Theme.text; leftPadding: parent.indicator.width + 8; verticalAlignment: Text.AlignVCenter }
            }
            component Bus: RowLayout {
                property string label
                property int value
                signal moved(int v)
                Layout.fillWidth: true
                Text { text: parent.label + "  " + parent.value; color: Theme.text; Layout.preferredWidth: 150; elide: Text.ElideRight }
                Slider { Layout.fillWidth: true; from: 0; to: 100; stepSize: 5; value: parent.value; onMoved: parent.moved(value); onPressedChanged: if (!pressed) audio.play("ui.confirm") }
            }
            Bus { label: qsTr("主音量"); value: audio.master; onMoved: (v) => audio.master = v }
            Bus { label: qsTr("音樂"); value: audio.music; onMoved: (v) => audio.music = v }
            Bus { label: qsTr("音效"); value: audio.sfx; onMoved: (v) => audio.sfx = v }
            Bus { label: qsTr("介面音效"); value: audio.ui; onMoved: (v) => audio.ui = v }
            Text {
                Layout.fillWidth: true; wrapMode: Text.Wrap; font.pixelSize: 12; color: Theme.textDim
                text: audio.manifestPath ? qsTr("音效資源：%1 項（缺少 %2 項）").arg(audio.loadedIds).arg(audio.missing.length) : qsTr("找不到音效資源（assets/audio/manifest.json），目前靜音")
            }
            Check { text: fx.hapticsAvailable ? qsTr("震動回饋") : qsTr("震動回饋（此裝置不支援）"); enabled: fx.hapticsAvailable; checked: fx.hapticsEnabled; onToggled: fx.hapticsEnabled = checked }

            Text { text: qsTr("外觀與操作"); color: Theme.accent; font.pixelSize: 18; Layout.topMargin: 8 }
            Text { text: qsTr("本機主題（未裝備商店主題時）"); color: Theme.text }
            NeonCombo {
                Layout.fillWidth: true
                model: [{ v: "neon", t: qsTr("霓虹玻璃") }, { v: "crystal", t: qsTr("水晶寶石") }, { v: "pastel", t: qsTr("霧面陶瓷") }, { v: "metal", t: qsTr("金屬") }]
                textRole: "t"; valueRole: "v"
                Component.onCompleted: currentIndex = Math.max(0, indexOfValue(prefs.theme))
                onActivated: prefs.theme = currentValue
            }
            Text { text: qsTr("無障礙"); color: Theme.accent; font.pixelSize: 18; Layout.topMargin: 8 }
            Check { text: qsTr("色盲友善配色（含形狀標記）"); checked: prefs.colorblind; onToggled: prefs.colorblind = checked }
            Check { text: qsTr("減少動態效果"); checked: prefs.reducedMotion; onToggled: prefs.reducedMotion = checked }
            Check { text: qsTr("低特效模式（保留威脅提示）"); checked: prefs.lowEffects; onToggled: prefs.lowEffects = checked }
            Check { text: qsTr("顯示觸控按鈕"); checked: prefs.forceTouch; onToggled: prefs.forceTouch = checked }
            // touch layout + hard-drop protection (persisted)
            RowLayout {
                Layout.fillWidth: true
                Text { text: qsTr("觸控大小 %1%").arg(Math.round(prefs.touchScale * 100)); color: Theme.text; Layout.preferredWidth: 150; wrapMode: Text.Wrap }
                Slider { Layout.fillWidth: true; from: 0.7; to: 1.3; stepSize: 0.05; value: prefs.touchScale; onMoved: prefs.touchScale = value }
            }
            RowLayout {
                Layout.fillWidth: true
                Text { text: qsTr("觸控高度 %1").arg(prefs.touchOffset); color: Theme.text; Layout.preferredWidth: 150; wrapMode: Text.Wrap }
                Slider { Layout.fillWidth: true; from: 0; to: 120; stepSize: 4; value: prefs.touchOffset; onMoved: prefs.touchOffset = value }
            }
            RowLayout {
                Layout.fillWidth: true
                Text { text: qsTr("觸控透明度 %1%").arg(Math.round(prefs.touchOpacity * 100)); color: Theme.text; Layout.preferredWidth: 150; wrapMode: Text.Wrap }
                Slider { Layout.fillWidth: true; from: 0.3; to: 1; stepSize: 0.05; value: prefs.touchOpacity; onMoved: prefs.touchOpacity = value }
            }
            RowLayout {
                Layout.fillWidth: true
                Text { text: qsTr("硬降防誤觸"); color: Theme.text; Layout.preferredWidth: 150; wrapMode: Text.Wrap }
                NeonCombo {
                    Layout.fillWidth: true
                    model: [qsTr("關閉"), qsTr("短按住才觸發"), qsTr("向下滑動觸發")]
                    currentIndex: prefs.hardDropGuard; onActivated: prefs.hardDropGuard = currentIndex
                }
            }
            RowLayout {
                Layout.fillWidth: true; visible: prefs.hardDropGuard === 1
                Text { text: qsTr("按住時間 %1 ms").arg(prefs.hardDropHoldMs); color: Theme.text; Layout.preferredWidth: 150; wrapMode: Text.Wrap }
                Slider { Layout.fillWidth: true; from: 60; to: 300; stepSize: 20; value: prefs.hardDropHoldMs; onMoved: prefs.hardDropHoldMs = value }
            }
            Item {
                Layout.fillWidth: true; Layout.preferredHeight: 170
                Rectangle { anchors.fill: parent; radius: 10; color: "#600a0f2a"; border.color: Theme.glassBorder }
                Text { x: 10; y: 6; text: qsTr("預覽"); color: Theme.textDim; font.pixelSize: 12 }
                TouchControls { id: touchPreview; preview: true; anchors.fill: parent; anchors.margins: 10; anchors.topMargin: 24 }
            }
            NeonButton { text: qsTr("新手教學"); Layout.fillWidth: true; onClicked: win.open("tutorial") }
            IconButton { iconName: "back"; fallback: "‹"; tip: qsTr("返回"); glow: Theme.textDim; Layout.fillWidth: true; implicitHeight: 50; onClicked: stack.pop() }
        }
    }
}
