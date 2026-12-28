import QtQuick 1.1
import "T.js" as T

Rectangle {
    id: chip
    property string text
    property string icon
    property bool selected
    signal clicked
    height: 34
    width: row.width + 28
    radius: 17
    color: selected ? T.text : ma.pressed ? T.line : T.surface2
    Behavior on color { ColorAnimation { duration: 150 } }
    Row {
        id: row
        anchors.centerIn: parent
        spacing: 6
        Image { visible: chip.icon !== ""; source: chip.icon ? "../icons/" + chip.icon + ".svg" : ""
                width: 15; height: 15; sourceSize.width: 15; sourceSize.height: 15
                anchors.verticalCenter: parent.verticalCenter }
        Text { text: chip.text; color: chip.selected ? T.bg : T.text; font.pixelSize: 15
               font.bold: chip.selected; anchors.verticalCenter: parent.verticalCenter }
    }
    MouseArea { id: ma; anchors.fill: parent; onClicked: chip.clicked() }
}
