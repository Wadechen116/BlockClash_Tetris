import QtQuick
import QtQuick.Controls

Button {
    id: control
    property bool primary: false
    property bool destructive: false
    property bool compact: false
    implicitHeight: compact ? 34 : 42
    implicitWidth: Math.max(92, contentItem.implicitWidth + 32)
    leftPadding: 16; rightPadding: 16
    hoverEnabled: true
    font.family: "Microsoft JhengHei UI"
    font.pixelSize: 13
    contentItem: Text {
        text: control.text
        font: control.font
        color: !control.enabled ? "#65758c" : control.primary ? "#061321" : control.destructive ? "#ff98a8" : "#dce7f6"
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        textFormat: Text.PlainText
    }
    background: Rectangle {
        radius: 7
        color: !control.enabled ? "#142235" : control.primary ? (control.down ? "#48a5d8" : control.hovered ? "#a8e1ff" : "#7ccaff")
            : control.down ? "#253e5c" : control.hovered ? "#20334c" : "#17283d"
        border.color: control.activeFocus ? "#aadfff" : control.primary ? "transparent" : "#2b425f"
        border.width: control.activeFocus ? 2 : 1
        Behavior on color { ColorAnimation { duration: 100 } }
    }
    Accessible.name: text
}
