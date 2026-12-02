import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import BlockClash

Item {
    id: root
    objectName: "tutorial"
    property int page: 0
    readonly property var pages: [
        { title: qsTr("歡迎來到 BlockClash"), body: qsTr("方塊會從上方落下。把一整排填滿就能消除，消除越多分數越高。方塊堆到頂端就輸了。") },
        { title: qsTr("基本操作"), body: qsTr("左右移動方塊，向下鍵加速落下，空白鍵直接落到底（硬降）。畫面上的半透明方塊是落點預覽。") },
        { title: qsTr("旋轉與暫存"), body: qsTr("可以順時針、逆時針或 180° 旋轉。暫存可以把目前的方塊收起來晚點再用，每顆方塊只能暫存一次。右側顯示接下來的 5 顆方塊。") },
        { title: qsTr("對戰與垃圾行"), body: qsTr("對戰時一次消除多排、連擊或特殊旋轉消除，會送出垃圾行給對手。左邊的黃色量條是即將進入你場地的垃圾行；先消行可以抵銷。") },
        { title: qsTr("模式"), body: qsTr("單人練習、對戰電腦（四種難度）、線上 1v1、團隊 2v2–5v5，以及區網點對點直連。按鍵、DAS/ARR、音效、色盲配色都可以在設定中調整。") }
    ]
    function finish() { prefs.tutorialSeen = true; stack.pop() }

    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(parent.width - 40, 560)
        spacing: 16
        Text { text: qsTr("新手教學 %1/%2").arg(root.page + 1).arg(root.pages.length); color: Theme.textDim; font.pixelSize: 15 }
        Text { text: root.pages[root.page].title; color: Theme.neon; font.pixelSize: 28; font.bold: true; wrapMode: Text.Wrap; Layout.fillWidth: true }
        Text { text: root.pages[root.page].body; color: Theme.text; font.pixelSize: 18; wrapMode: Text.Wrap; Layout.fillWidth: true; lineHeight: 1.3 }
        Rectangle {
            visible: root.page === 1 || root.page === 2
            Layout.fillWidth: true; implicitHeight: keyText.implicitHeight + 20; radius: Theme.radius; color: Theme.panel
            Text {
                id: keyText; anchors.fill: parent; anchors.margins: 10; wrapMode: Text.Wrap; color: Theme.textDim; font.pixelSize: 15
                text: { keys.bindingsRevision; return qsTr("目前按鍵：移動 %1 %2・軟降 %3・硬降 %4・旋轉 %5 / %6 / %7・暫存 %8")
                    .arg(keys.bindingText("left", 0)).arg(keys.bindingText("right", 0)).arg(keys.bindingText("softDrop", 0))
                    .arg(keys.bindingText("hardDrop", 0)).arg(keys.bindingText("rotateCW", 0)).arg(keys.bindingText("rotateCCW", 0))
                    .arg(keys.bindingText("rotate180", 0)).arg(keys.bindingText("hold", 0)) }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            IconButton { iconName: "back"; fallback: "‹"; tip: qsTr("上一頁"); enabled: root.page > 0; Layout.fillWidth: true; implicitHeight: 50; onClicked: root.page-- }
            NeonButton {
                Layout.fillWidth: true
                text: root.page < root.pages.length - 1 ? qsTr("下一頁") : qsTr("開始練習")
                glow: Theme.accent
                onClicked: { if (root.page < root.pages.length - 1) root.page++; else { prefs.tutorialSeen = true; game.startSolo() } }
            }
        }
        NeonButton { text: qsTr("略過"); glow: Theme.textDim; Layout.fillWidth: true; onClicked: root.finish() }
    }
}
