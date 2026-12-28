import QtQuick 1.1

// One half of the segmented Compass | Level switch.
Rectangle {
    id: t
    property alias text: label.text
    property bool selected: false
    signal clicked()
    width: 140; height: 36; radius: 18
    color: selected ? "#3a3a3c" : "transparent"
    Text {
        id: label
        anchors.centerIn: parent
        color: t.selected ? "white" : "#8e8e93"
        Behavior on color { ColorAnimation { duration: 180 } }
        font.pixelSize: 18; font.bold: t.selected
    }
    MouseArea { anchors.fill: parent; anchors.margins: -8; onClicked: t.clicked() }
}
