import QtQuick 1.1
import "T.js" as T

Item {
    id: sw
    property bool checked
    property color onColor: T.onAir
    signal toggled
    width: 52; height: 32
    Rectangle {
        anchors.fill: parent; radius: 16
        color: sw.checked ? sw.onColor : T.line
        Behavior on color { ColorAnimation { duration: 180 } }
    }
    Rectangle {
        width: 26; height: 26; radius: 13
        y: 3; x: sw.checked ? sw.width - width - 3 : 3
        color: "white"
        Behavior on x { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
    }
    MouseArea { anchors.fill: parent; anchors.margins: -8; onClicked: sw.toggled() }
}
