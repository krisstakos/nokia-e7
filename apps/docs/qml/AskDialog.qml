import QtQuick 1.1
import "T.js" as T

// Small question with up to three answers.
Item {
    id: d
    property bool open
    property string title
    property string message
    property variant buttons: ["OK"]
    signal chosen(int index)
    anchors.fill: parent
    z: 60
    opacity: open ? 1 : 0
    visible: opacity > 0
    Behavior on opacity { NumberAnimation { duration: 180 } }
    Rectangle { anchors.fill: parent; color: "black"; opacity: 0.6 }
    MouseArea { anchors.fill: parent; onClicked: d.open = false }
    Rectangle {
        anchors.centerIn: parent
        width: Math.min(parent.width - 48, 360); height: col.height + 40
        radius: 18; color: T.surface
        scale: d.open ? 1 : 0.92
        Behavior on scale { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
        MouseArea { anchors.fill: parent }
        Column {
            id: col
            x: 20; y: 20; width: parent.width - 40
            spacing: 10
            Text { width: parent.width; textFormat: Text.PlainText; text: d.title; color: T.text; font.pixelSize: 19; font.bold: true; wrapMode: Text.WordWrap }
            Text { width: parent.width; textFormat: Text.PlainText; text: d.message; color: T.sub; font.pixelSize: 15; wrapMode: Text.WordWrap; visible: text !== "" }
            Item { width: 1; height: 6 }
            Flow {
                width: parent.width
                spacing: 8
                layoutDirection: Qt.RightToLeft
                Repeater {
                    model: d.buttons
                    PrimaryButton { text: modelData; secondary: index > 0; height: 40
                                    onClicked: { d.open = false; d.chosen(index) } }
                }
            }
        }
    }
}
