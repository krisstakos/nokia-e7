import QtQuick 1.1

// A finger-sized text button.
Rectangle {
    id: b
    property alias text: label.text
    signal clicked()
    width: 132; height: 52; radius: 26
    color: mouse.pressed ? "#3a3d42" : "#25272b"
    Behavior on color { ColorAnimation { duration: 100 } }
    border.width: 1; border.color: "#4a4d52"
    Text {
        id: label
        anchors.centerIn: parent
        color: "#e3e5e8"; font.pixelSize: 20
    }
    MouseArea { id: mouse; anchors.fill: parent; anchors.margins: -6; onClicked: b.clicked() }
}
