import QtQuick 1.1
import "T.js" as T

// Keys the E7 keyboard lacks (Esc, Tab, Alt...) plus arrows and paste.
// Ctrl and Alt latch: they apply to the next key typed.
Rectangle {
    id: bar
    property variant session: null
    property bool has: session !== null && session !== undefined
    signal keyboard
    signal refocus
    height: 34
    color: T.surface

    function press(k) {
        if (!has) return
        if (k === "ctrl") session.ctrlLatched = !session.ctrlLatched
        else if (k === "alt") session.altLatched = !session.altLatched
        else if (k === "paste") session.paste()
        else if (k === "kbd") { bar.keyboard(); return }
        else session.sendKey(k)
        bar.refocus()
    }

    Flickable {
        anchors.fill: parent
        contentWidth: Math.max(width, row.width + 8)
        flickableDirection: Flickable.HorizontalFlick
        clip: true
        Row {
            id: row
            x: Math.max(4, (bar.width - width) / 2); anchors.verticalCenter: parent.verticalCenter
            spacing: 4
            Repeater {
                model: [["esc", "Esc", 44], ["tab", "Tab", 42], ["ctrl", "Ctrl", 44], ["alt", "Alt", 38],
                        ["left", "←", 32], ["down", "↓", 32], ["up", "↑", 32], ["right", "→", 32],
                        ["|", "|", 28], ["~", "~", 28], ["/", "/", 28], ["-", "-", 28],
                        ["pgup", "PgUp", 44], ["pgdn", "PgDn", 44], ["paste", "Paste", 48]]
                Rectangle {
                    property bool latched: bar.has && ((modelData[0] === "ctrl" && bar.session.ctrlLatched) ||
                                                       (modelData[0] === "alt" && bar.session.altLatched))
                    width: modelData[2]; height: 26; radius: 7
                    color: latched ? T.accent : (ma.pressed ? T.line : T.surface2)
                    Text { anchors.centerIn: parent; text: modelData[1]; font.pixelSize: 12; font.bold: true
                           color: parent.latched ? T.onAccent : T.text }
                    MouseArea { id: ma; anchors.fill: parent; anchors.margins: -2; onClicked: bar.press(modelData[0]) }
                }
            }
        }
    }
}
