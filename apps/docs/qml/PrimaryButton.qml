import QtQuick 1.1
import "T.js" as T

Rectangle {
    id: btn
    property string text
    property string icon
    property bool secondary
    signal clicked
    height: 46
    width: row.width + 40
    radius: 23
    color: secondary ? (ma.pressed ? T.line : T.surface2) : "transparent"
    gradient: secondary ? null : grad
    opacity: enabled ? (ma.pressed && !secondary ? 0.8 : 1) : 0.4
    Behavior on opacity { NumberAnimation { duration: 120 } }
    Behavior on color { ColorAnimation { duration: 120 } }
    Gradient {
        id: grad
        GradientStop { position: 0; color: T.accent }
        GradientStop { position: 1; color: T.accent2 }
    }
    Row {
        id: row
        anchors.centerIn: parent
        spacing: 8
        Image { visible: btn.icon !== ""; source: btn.icon ? "../icons/" + btn.icon + ".svg" : ""
                width: 18; height: 18; sourceSize.width: 18; sourceSize.height: 18
                anchors.verticalCenter: parent.verticalCenter }
        Text { text: btn.text; color: "white"; font.pixelSize: 16; font.bold: true
               anchors.verticalCenter: parent.verticalCenter }
    }
    MouseArea { id: ma; anchors.fill: parent; onClicked: btn.clicked() }
}
