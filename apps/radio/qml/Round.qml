import QtQuick 1.1
import "T.js" as T

// Round icon button; `hot` fills it with the accent gradient.
Item {
    id: r
    property string icon
    property real size: 56
    property bool hot
    property bool busy
    signal clicked
    width: size; height: size
    opacity: enabled ? 1 : 0.35
    Rectangle {
        anchors.fill: parent; radius: width / 2
        color: ma.pressed ? T.line : T.surface2
        Behavior on color { ColorAnimation { duration: 120 } }
        visible: !r.hot
    }
    Rectangle {
        anchors.fill: parent; radius: width / 2
        visible: r.hot
        gradient: Gradient { GradientStop { position: 0; color: T.accent } GradientStop { position: 1; color: T.accent2 } }
        opacity: ma.pressed ? 0.8 : 1
        Behavior on opacity { NumberAnimation { duration: 120 } }
    }
    Image {
        anchors.centerIn: parent; visible: !r.busy
        source: "../icons/" + r.icon + ".svg"
        width: r.size * 0.42; height: width; sourceSize.width: width; sourceSize.height: width
    }
    Spinner { anchors.centerIn: parent; visible: r.busy; width: r.size * 0.4; height: width }
    MouseArea { id: ma; anchors.fill: parent; onClicked: r.clicked() }
}
