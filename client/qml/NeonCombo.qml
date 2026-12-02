import QtQuick
import QtQuick.Controls
import BlockClash

ComboBox {
    id: c
    implicitHeight: 42
    font.pixelSize: 15
    contentItem: Text {
        leftPadding: 12; rightPadding: c.indicator.width + 8
        text: c.displayText; font: c.font; color: Theme.text
        verticalAlignment: Text.AlignVCenter; fontSizeMode: Text.HorizontalFit; minimumPixelSize: 9
    }
    indicator: Text { x: c.width - width - 12; anchors.verticalCenter: parent.verticalCenter; text: "▾"; color: Theme.neon; font.pixelSize: 16 }
    background: Rectangle { radius: 8; color: Theme.card; border.color: c.activeFocus ? Theme.neon : Theme.cardBorder; border.width: 2 }
    popup.background: Rectangle { radius: 8; color: Theme.panel; border.color: Theme.neon }
    delegate: ItemDelegate {
        required property int index
        required property var modelData
        width: c.width
        highlighted: c.highlightedIndex === index
        contentItem: Text {
            text: c.textRole ? modelData[c.textRole] : modelData
            color: highlighted ? Theme.neon : Theme.text; font: c.font; verticalAlignment: Text.AlignVCenter
        }
        background: Rectangle { color: highlighted ? Theme.panelLight : "transparent" }
    }
}
