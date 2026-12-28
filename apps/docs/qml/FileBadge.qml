import QtQuick 1.1
import "T.js" as T

// The coloured paper icon of a file type.
Item {
    id: b
    property string type
    property bool folder
    width: 40; height: 48
    Rectangle {
        anchors.fill: parent; radius: 8
        color: b.folder ? "#2a3247" : T.kind(b.type).color
        Rectangle { visible: !b.folder; anchors.right: parent.right; anchors.top: parent.top
                    width: 12; height: 12; radius: 3; color: "white"; opacity: 0.35 }
        Image { visible: b.folder; anchors.centerIn: parent; source: "../icons/folder.svg"
                width: 24; height: 24; sourceSize.width: 24; sourceSize.height: 24; opacity: 0.85 }
        Text { visible: !b.folder; anchors.bottom: parent.bottom; anchors.bottomMargin: 6; anchors.horizontalCenter: parent.horizontalCenter
               text: T.kind(b.type).label; color: "white"; font.pixelSize: 11; font.bold: true; font.letterSpacing: 0.5 }
        Column {
            visible: !b.folder
            x: 8; y: 10; spacing: 3
            Repeater { model: 3; Rectangle { width: index == 2 ? 14 : 22; height: 2; radius: 1; color: "white"; opacity: 0.55 } }
        }
    }
}
