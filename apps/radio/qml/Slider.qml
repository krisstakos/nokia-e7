import QtQuick 1.1
import "T.js" as T

Item {
    id: s
    property real value: 0          // 0..1
    property bool pressed: ma.pressed
    property real dragValue: 0
    property bool showKnob: true
    signal moved(real value)
    height: 28
    property real shown: ma.pressed ? dragValue : value

    Rectangle {
        id: track
        anchors.verticalCenter: parent.verticalCenter
        width: parent.width; height: 4; radius: 2
        color: "#33ffffff"
        Rectangle {
            width: Math.max(0, Math.min(1, s.shown)) * parent.width
            height: parent.height; radius: 2
            color: "white"
        }
    }
    Rectangle {
        visible: s.showKnob
        width: ma.pressed ? 18 : 14; height: width; radius: width / 2
        Behavior on width { NumberAnimation { duration: 120; easing.type: Easing.OutQuad } }
        color: "white"
        anchors.verticalCenter: parent.verticalCenter
        x: Math.max(0, Math.min(1, s.shown)) * (s.width) - width / 2
    }
    MouseArea {
        id: ma
        anchors.fill: parent; anchors.margins: -10
        function at(mx) { return Math.max(0, Math.min(1, (mx - 10) / s.width)) }
        onPressed: s.dragValue = at(mouse.x)
        onPositionChanged: s.dragValue = at(mouse.x)
        onReleased: s.moved(s.dragValue)
    }
}
