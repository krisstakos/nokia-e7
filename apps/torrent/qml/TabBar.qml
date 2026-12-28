import QtQuick 1.1
import "T.js" as T

// Segmented tabs: model = [[key, label], ...]
Rectangle {
    id: tb
    property variant tabs: []
    property string current
    signal picked(string key)
    height: 44; color: T.surface
    Row {
        anchors.fill: parent
        Repeater {
            model: tb.tabs
            Item {
                width: tb.width / tb.tabs.length; height: tb.height
                property bool on: tb.current === modelData[0]
                Text { anchors.centerIn: parent; text: modelData[1]; color: on ? T.text : T.sub; font.pixelSize: 14; font.bold: on }
                Rectangle { anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter
                            width: on ? parent.width - 24 : 0; height: 3; radius: 1.5; color: T.accent
                            Behavior on width { NumberAnimation { duration: 160 } } }
                MouseArea { anchors.fill: parent; onClicked: tb.picked(modelData[0]) }
            }
        }
    }
}
