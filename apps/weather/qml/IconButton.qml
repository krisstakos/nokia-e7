import QtQuick 1.1

// Round touch target with an icon; 44 px like iOS, generous for fingers.
Item {
    id: b
    property string icon
    property int iconSize: 20
    signal clicked
    width: 44; height: 44
    Rectangle {
        anchors.centerIn: parent
        width: 38; height: 38; radius: 19
        color: "#33ffffff"
        opacity: ma.pressed ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }
    Image {
        anchors.centerIn: parent
        source: "../icons/" + b.icon + ".svg"
        width: b.iconSize; height: b.iconSize
        sourceSize.width: b.iconSize; sourceSize.height: b.iconSize
        smooth: true
    }
    MouseArea { id: ma; anchors.fill: parent; onClicked: b.clicked() }
}
