import QtQuick 1.1

Item {
    id: b
    property string icon
    property real size: 22
    property bool active: false
    signal clicked
    width: 44; height: 44
    Rectangle { anchors.centerIn: parent; width: 38; height: 38; radius: 19
                color: "white"; opacity: ma.pressed ? 0.15 : b.active ? 0.12 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } } }
    Image { anchors.centerIn: parent; source: "../icons/" + b.icon + ".svg"
            width: b.size; height: b.size; sourceSize.width: b.size; sourceSize.height: b.size
            opacity: b.enabled ? 0.9 : 0.3 }
    MouseArea { id: ma; anchors.fill: parent; onClicked: b.clicked() }
}
