import QtQuick 1.1

Item {
    id: b
    property string icon
    property real size: 22
    property bool busy: false
    signal clicked
    width: 44; height: 44
    Rectangle { anchors.centerIn: parent; width: 40; height: 40; radius: 20
                color: "white"; opacity: ma.pressed ? 0.15 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } } }
    Glyph { id: ic; anchors.centerIn: parent; name: b.icon; size: b.size; opacity: b.enabled ? 0.92 : 0.3
           NumberAnimation on rotation { running: b.busy; loops: Animation.Infinite; from: 0; to: 360; duration: 1200 } }
    onBusyChanged: if (!busy) ic.rotation = 0
    MouseArea { id: ma; anchors.fill: parent; onClicked: b.clicked() }
}
