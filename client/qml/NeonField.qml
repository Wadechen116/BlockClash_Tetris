import QtQuick
import QtQuick.Controls
import BlockClash

TextField {
    id: f
    implicitHeight: 44
    color: Theme.text
    placeholderTextColor: Theme.textDim
    selectionColor: Theme.neon
    selectedTextColor: Theme.bg
    font.pixelSize: 15
    leftPadding: 12
    background: Rectangle { radius: 8; color: Theme.card; border.color: f.activeFocus ? Theme.neon : Theme.cardBorder; border.width: 2 }
}
