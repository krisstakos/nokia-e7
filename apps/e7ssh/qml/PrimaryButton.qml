import QtQuick 1.1
import "T.js" as T

Rectangle {
    id: btn
    property string text
    property string icon
    property bool secondary
    property bool danger
    signal clicked
    height: 44
    width: row.width + 36
    radius: 22
    color: secondary ? (ma.pressed ? T.line : T.surface2) : danger ? (ma.pressed ? "#a84848" : "#c25656") : (ma.pressed ? T.accent2 : T.accent)
    Behavior on color { ColorAnimation { duration: 120 } }
    opacity: enabled ? 1 : 0.4
    Row {
        id: row
        anchors.centerIn: parent
        spacing: 8
        Glyph { visible: btn.icon !== ""; name: btn.icon; size: 18; anchors.verticalCenter: parent.verticalCenter }
        Text { text: btn.text; color: btn.secondary ? T.text : "#06201c"; font.pixelSize: 15; font.bold: true
               anchors.verticalCenter: parent.verticalCenter }
    }
    MouseArea { id: ma; anchors.fill: parent; onClicked: btn.clicked() }
}
