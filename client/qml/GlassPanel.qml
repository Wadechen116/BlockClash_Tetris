import QtQuick
import BlockClash

// Glassmorphism surface: translucent fill, top highlight, hairline border, soft drop shadow.
Item {
    id: g
    property color tint: Theme.glass
    property color borderColor: Theme.glassBorder
    property real radius: Theme.radius
    property int elevation: 1
    default property alias content: inner.data
    Rectangle {   // shadow
        anchors.fill: parent; anchors.topMargin: g.elevation * 3; anchors.leftMargin: -g.elevation; anchors.rightMargin: -g.elevation; anchors.bottomMargin: -g.elevation * 4
        radius: g.radius + 2; color: "#000000"; opacity: 0.18 + g.elevation * 0.06
        visible: g.elevation > 0
    }
    Rectangle {
        anchors.fill: parent; radius: g.radius
        gradient: Gradient {
            GradientStop { position: 0; color: Qt.lighter(g.tint, 1.35) }
            GradientStop { position: 1; color: g.tint }
        }
        border.color: g.borderColor; border.width: 1
        Rectangle {   // top highlight
            x: g.radius * 0.6; y: 1; width: parent.width - g.radius * 1.2; height: 1
            color: Theme.glassHighlight
        }
    }
    Item { id: inner; anchors.fill: parent }
}
