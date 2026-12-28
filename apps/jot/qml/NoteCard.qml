import QtQuick 1.1
import "notes.js" as N

// A note in the grid: title, then the text or the open list items.
Rectangle {
    id: card
    property variant note
    property bool selected: false
    signal clicked
    radius: 8
    color: N.bg(note.color)
    border.width: note.color ? 0 : 1
    border.color: "#4a4d52"
    height: col.height + 22
    // No clip: the card's height follows its text, so nothing spills out, and
    // unclipped cards are cheaper to draw while the grid scrolls.

    property variant open: note.list ? N.unchecked(note) : []
    property int done: note.list ? N.checkedCount(note) : 0

    Column {
        id: col
        x: 12; y: 11; width: parent.width - 24
        spacing: 6
        Text {
            visible: !!card.note.title
            width: parent.width; text: card.note.title
            color: "white"; font.pixelSize: 16; font.weight: Font.DemiBold
            wrapMode: Text.Wrap; maximumLineCount: 3; elide: Text.ElideRight
        }
        Text {
            visible: !card.note.list && !!card.note.text
            width: parent.width; text: card.note.text
            color: "#e3e5e8"; font.pixelSize: 14; lineHeight: 1.1
            wrapMode: Text.Wrap; maximumLineCount: 10; elide: Text.ElideRight
        }
        Column {
            visible: card.note.list
            width: parent.width; spacing: 3
            Repeater {
                model: Math.min(8, card.open.length)
                delegate: Item {
                    width: parent.width; height: Math.max(18, itemText.paintedHeight)
                    Rectangle { y: 3; width: 12; height: 12; radius: 2; color: "transparent"
                                border.color: "#b8bcc2"; border.width: 1 }
                    Text { id: itemText; x: 19; width: parent.width - 19; text: card.open[index]
                           color: "#e3e5e8"; font.pixelSize: 14
                           wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight }
                }
            }
            Text {
                visible: card.open.length > 8 || card.done > 0
                text: (card.open.length > 8 ? "… " : "")
                      + (card.done ? "+ " + card.done + " checked item" + (card.done > 1 ? "s" : "") : "")
                color: "#a0a4aa"; font.pixelSize: 12
            }
        }
        Text {
            visible: !card.note.title && (card.note.list ? !card.open.length && !card.done : !card.note.text)
            text: "Empty note"; color: "#a0a4aa"; font.pixelSize: 14; font.italic: true
        }
    }
    Rectangle {   // pressed / selected highlight
        anchors.fill: parent; radius: parent.radius
        color: "white"; opacity: ma.pressed ? 0.08 : 0
        Behavior on opacity { NumberAnimation { duration: 120 } }
        border.width: card.selected ? 2 : 0; border.color: "#e8eaed"
    }
    MouseArea { id: ma; anchors.fill: parent; onClicked: card.clicked() }
}
