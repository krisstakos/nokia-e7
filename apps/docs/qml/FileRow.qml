import QtQuick 1.1
import "T.js" as T

Item {
    id: row
    property variant entry
    property string snippet
    property string extra
    signal clicked
    signal held
    width: parent ? parent.width : 360
    height: snippet ? 84 : 68
    Rectangle { anchors.fill: parent; color: "white"; opacity: ma.pressed ? 0.06 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } } }
    FileBadge { id: badge; x: 16; anchors.verticalCenter: parent.verticalCenter
                type: row.entry ? row.entry.type : ""; folder: row.entry ? row.entry.isDir : false }
    Column {
        anchors { left: badge.right; leftMargin: 14; right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
        spacing: 3
        Text { width: parent.width; elide: Text.ElideRight; color: T.text; font.pixelSize: 16; font.bold: true
               textFormat: Text.PlainText; text: row.entry ? row.entry.name : "" }
        Text { width: parent.width; elide: Text.ElideRight; color: T.sub; font.pixelSize: 13
               text: !row.entry ? "" : row.entry.isDir ? (row.entry.count + (row.entry.count === 1 ? " item" : " items"))
                     : T.when(row.entry.modified) + "  ·  " + T.size(row.entry.size) + (row.extra ? "  ·  " + row.extra : "") }
        Text { visible: row.snippet !== ""; width: parent.width; elide: Text.ElideRight; color: "#b7bdcc"; font.pixelSize: 13
               textFormat: Text.StyledText; text: row.snippet }
    }
    Rectangle { anchors.bottom: parent.bottom; x: 70; width: parent.width - 70; height: 1; color: T.line; opacity: 0.6 }
    MouseArea { id: ma; anchors.fill: parent; onClicked: row.clicked(); onPressAndHold: row.held() }
}
