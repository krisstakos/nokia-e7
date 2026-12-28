import QtQuick 1.1
import "T.js" as T

Item {
    id: r
    property string title
    property string value
    property string icon
    signal clicked
    width: parent ? parent.width : 300; height: 58
    Rectangle { anchors.fill: parent; color: "white"; opacity: ma.pressed ? 0.06 : 0 }
    Glyph { x: 16; anchors.verticalCenter: parent.verticalCenter; name: r.icon; size: 20; opacity: 0.8 }
    Column {
        x: 50; width: parent.width - 90; anchors.verticalCenter: parent.verticalCenter; spacing: 2
        Text { text: r.title; color: T.text; font.pixelSize: 15 }
        Text { width: parent.width; elide: Text.ElideMiddle; text: r.value; color: T.accent; font.pixelSize: 13 }
    }
    Glyph { anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter } name: "chevron"; size: 16; opacity: 0.4 }
    MouseArea { id: ma; anchors.fill: parent; onClicked: r.clicked() }
}
