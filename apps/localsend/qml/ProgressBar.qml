import QtQuick 1.1
import "T.js" as T

Rectangle {
    property real value: 0      // 0..1
    property color barColor: T.accent
    height: 6; radius: 3; color: T.line
    Rectangle { height: parent.height; radius: parent.radius; color: parent.barColor
                width: Math.max(parent.height, parent.width * Math.max(0, Math.min(1, parent.value)))
                visible: parent.value > 0
                Behavior on width { NumberAnimation { duration: 250 } } }
}
