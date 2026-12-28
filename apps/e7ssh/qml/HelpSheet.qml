import QtQuick 1.1
import "T.js" as T

// Keyboard shortcuts.
Sheet {
    id: hs
    cardHeight: 330
    onDismissed: open = false
    Flickable {
        x: 16; y: 22; width: parent.width - 32; height: Math.min(col.height, hs.height - 50)
        contentHeight: col.height; clip: true
        Column {
            id: col
            width: parent.width; spacing: 10
            Row {
                spacing: 14
                // the four quadrants and their keys, as they sit on the keyboard
                Grid {
                    columns: 2; spacing: 4
                    Repeater {
                        model: 4
                        Rectangle { width: 46; height: 30; radius: 7; color: index === 0 ? T.accent : T.surface2
                            Text { anchors.centerIn: parent; text: T.quadrantKeys[index]; font.pixelSize: 15; font.bold: true
                                   color: index === 0 ? T.onAccent : T.text } }
                    }
                }
                Column {
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 2
                    Text { text: "Split screen"; color: T.text; font.pixelSize: 18; font.bold: true }
                    Text { width: 300; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 12
                           text: "Hold Ctrl+Shift and press Q, W, A or S to put the connection you're using in that corner. Q W A S sit on the keyboard just like the four corners of the screen." }
                }
            }
            Column {
                spacing: 5
                Repeater {
                    model: [["Ctrl+Shift+Q W A S", "put this connection in a corner"],
                            ["Ctrl+Shift+arrows", "move between corners"],
                            ["Ctrl+Shift+Space", "full screen ↔ 2×2 split"],
                            ["Ctrl+Shift+J / K", "show previous / next connection here"],
                            ["Ctrl+Shift+N", "new connection"],
                            ["Ctrl+Shift+H", "home: saved hosts"],
                            ["Ctrl+Shift+X", "disconnect"],
                            ["Ctrl+Shift+V", "paste"],
                            ["Shift+PgUp / PgDn", "scroll back (or drag)"],
                            ["Ctrl+I", "Tab (also on the key bar)"]]
                    Text {
                        text: modelData[0]; color: T.accent; font.pixelSize: 12; font.bold: true
                        Text { x: 160; text: modelData[1]; color: T.text; font.pixelSize: 12 }
                        width: 330
                    }
                }
            }
        }
    }
}
