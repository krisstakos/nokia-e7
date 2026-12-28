import QtQuick 1.1
import "notes.js" as N

Rectangle {
    id: tile
    property variant note
    width: 312; height: 82
    radius: 12
    color: note ? N.bg(note.color) : N.BG
    border.width: note && note.color ? 0 : 1
    border.color: "#4a4d52"

    property string preview: N.widgetPreview(note)

    Text {
        id: title
        anchors { left: parent.left; right: progress.visible ? progress.left : parent.right; margins: 9 }
        y: 4
        visible: !!(tile.note && tile.note.title)
        text: visible ? tile.note.title.replace(/\s+/g, " ") : ""
        textFormat: Text.PlainText
        color: "white"; font.pixelSize: 14; font.weight: Font.Bold; elide: Text.ElideRight
    }
    Text {
        id: progress
        anchors.right: parent.right; anchors.rightMargin: 9; y: 5
        visible: !!(tile.note && tile.note.list)
        text: visible ? N.checkedCount(tile.note) + "/" + tile.note.items.length : ""
        color: "#c8ccd2"; font.pixelSize: 12
    }

    Item {
        id: body
        x: 9
        y: title.visible || progress.visible ? 22 : 5
        width: parent.width - 18
        height: parent.height - y - 4
        clip: true

        Text {
            anchors.fill: parent
            text: tile.preview
            textFormat: Text.PlainText
            wrapMode: Text.Wrap
            elide: Text.ElideRight
            color: "#e3e5e8"
            font.pixelSize: tile.preview.length > 110 ? 11 : 13
            maximumLineCount: title.visible || progress.visible ? 3 : 4
        }
    }
}
