import QtQuick
import QtQuick.Layouts
import BlockClash

// In-game confirmation (keyboard: Enter confirms, Esc cancels). Blocks input underneath.
FocusScope {
    id: dlg
    property string title
    property string message
    property string confirmText: qsTr("確定")
    signal confirmed()
    signal cancelled()
    signal opened()
    anchors.fill: parent
    visible: false
    function open() { visible = true; forceActiveFocus(); opened() }
    function close() { visible = false }
    Keys.onEscapePressed: { close(); cancelled() }
    Keys.onReturnPressed: { close(); confirmed() }
    Rectangle { anchors.fill: parent; color: "#b0000010"; MouseArea { anchors.fill: parent } }
    GlassPanel {
        anchors.centerIn: parent; width: Math.min(parent.width - 32, 420); height: col.implicitHeight + 48; elevation: 3
        ColumnLayout {
            id: col; x: 24; y: 24; width: parent.width - 48; spacing: 16   // fixed offset (= centred: panel height is col.implicitHeight + 48). anchors.centerIn re-positions col whenever its own implicitHeight resizes the panel -> geometryChange -> rearrange loop (I-30)
            Text { text: dlg.title; color: Theme.text; font.pixelSize: 22; font.bold: true; wrapMode: Text.Wrap; Layout.fillWidth: true }
            Text { text: dlg.message; color: Theme.textDim; font.pixelSize: 15; wrapMode: Text.Wrap; Layout.fillWidth: true }
            RowLayout {
                Layout.fillWidth: true; spacing: 16
                // icons (cancel ✕ / confirm ✓); the translated words are the tooltip + accessible name
                IconButton { Layout.fillWidth: true; implicitHeight: 50; iconName: "cancel"; fallback: "✕"; showText: true; tip: qsTr("取消"); onClicked: { dlg.close(); dlg.cancelled() } }
                IconButton { Layout.fillWidth: true; implicitHeight: 50; iconName: "confirm"; fallback: "✓"; showText: true; tip: dlg.confirmText; glow: Theme.danger; onClicked: { dlg.close(); dlg.confirmed() } }
            }
        }
    }
}
