import QtQuick
import QtQuick.Layouts

Item {
    id: empty
    property string heading: "尚無資料"
    property string detail: "連線後，服務資料將顯示於此。"
    ColumnLayout {
        anchors.centerIn: parent
        width: Math.min(420, parent.width - 60)
        spacing: 14
        Row {
            Layout.alignment: Qt.AlignHCenter
            spacing: 5
            Repeater {
                model: ["#69c5fa", "#457eb5", "#294863"]
                Rectangle { required property color modelData; width: 17; height: 17; radius: 4; color: modelData }
            }
        }
        Text { text: empty.heading; textFormat: Text.PlainText; color: "#d8e5f8"; font.pixelSize: 18; font.bold: true; Layout.alignment: Qt.AlignHCenter }
        Text { text: empty.detail; textFormat: Text.PlainText; color: "#8b9db5"; font.pixelSize: 13; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignHCenter; Layout.fillWidth: true }
    }
}
