import QtQuick 1.1

Rectangle {
    id: b
    property alias text: label.text
    property bool on: false
    signal clicked
    width: Math.max(70, label.paintedWidth + 24)
    height: 40
    radius: 6
    color: mouse.pressed ? "#3b82f6" : (on ? "#1d4ed8" : "#2a2f3a")
    border.color: on ? "#93c5fd" : "#3d4452"
    Text {
        id: label
        anchors.centerIn: parent
        color: "white"
        font.pixelSize: 16
    }
    MouseArea { id: mouse; anchors.fill: parent; onClicked: b.clicked() }
}
