import QtQuick 1.1
import "notes.js" as N

// Staggered grid of NoteCards (or a single column in list view).
Item {
    id: m
    property variant notes: []
    property int columns: 2
    property real gap: 8
    property string selectedId
    signal open(string id)

    property real colWidth: (width - gap * (columns - 1)) / columns
    property variant cols: N.columns(notes, columns, colWidth)
    height: row.height

    Row {
        id: row
        spacing: m.gap
        Repeater {
            model: m.columns
            delegate: Column {
                width: m.colWidth
                spacing: m.gap
                Repeater {
                    model: m.cols[index] || []
                    delegate: NoteCard {
                        width: m.colWidth
                        note: modelData
                        selected: m.selectedId === modelData.id
                        onClicked: m.open(modelData.id)
                    }
                }
            }
        }
    }
}
