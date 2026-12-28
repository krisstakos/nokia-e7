import QtQuick 1.1
import "T.js" as T

Rectangle {
    id: n
    property string icon
    property string title
    property string text
    height: col.height + 24
    radius: 14
    color: "#2a1d1a"
    border.width: 1; border.color: "#553a2a"
    Image { x: 14; y: 14; source: "../icons/" + n.icon + ".svg"; width: 22; height: 22; sourceSize.width: 22; sourceSize.height: 22 }
    Column {
        id: col
        x: 48; y: 12; width: parent.width - 60
        spacing: 2
        Text { textFormat: Text.PlainText; text: n.title; color: "#ffb08a"; font.pixelSize: 15; font.bold: true }
        Text { width: parent.width; textFormat: Text.PlainText; text: n.text; color: "#d9c3b8"; font.pixelSize: 13; wrapMode: Text.WordWrap }
    }
}
