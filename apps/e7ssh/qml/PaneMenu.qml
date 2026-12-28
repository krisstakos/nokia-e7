import QtQuick 1.1
import "T.js" as T

// Long-press menu for a pane: place it in a quadrant, font size, reconnect, close.
Sheet {
    id: m
    property int slot: 0
    property variant s: ssh.panes[slot]
    property bool has: s !== null && s !== undefined
    cardHeight: 284
    onDismissed: { open = false; workspace.takeFocus() }

    function done() { open = false; workspace.takeFocus() }

    Item {
        x: 16; y: 22; width: parent.width - 32; height: 252

        Column {
            id: left
            width: 128; spacing: 6
            Text { text: "PLACE IN"; color: T.sub; font.pixelSize: 11; font.bold: true; font.letterSpacing: 1.2 }
            Grid {
                columns: 2; spacing: 4
                Repeater {
                    model: 4
                    Rectangle {
                        width: 60; height: 40; radius: 8
                        color: m.slot === index ? T.accent : (qma.pressed ? T.line : T.surface2)
                        Behavior on color { ColorAnimation { duration: 120 } }
                        Text { anchors.centerIn: parent; text: T.quadrantKeys[index]; font.bold: true; font.pixelSize: 15
                               color: m.slot === index ? T.onAccent : T.text }
                        MouseArea { id: qma; anchors.fill: parent; onClicked: { ssh.focusSlot = m.slot; ssh.placeFocused(index); m.done() } }
                    }
                }
            }
            Text { text: "Ctrl+Shift+" + T.quadrantKeys.join(" ") ; color: T.sub; font.pixelSize: 10 }
        }

        Column {
            anchors { left: left.right; leftMargin: 18; right: parent.right }
            spacing: 6
            Text { width: parent.width; elide: Text.ElideRight; font.pixelSize: 15; font.bold: true; color: T.text
                   text: m.has ? m.s.user + "@" + m.s.host + (m.s.port != 22 ? ":" + m.s.port : "") : T.quadrantNames[m.slot] + " is empty" }
            Text { width: parent.width; elide: Text.ElideRight; font.pixelSize: 11; color: T.sub
                   text: m.has ? (m.s.status === "ready" ? m.s.cipher : m.s.statusText) : "Connect from the home page" }
            Text { width: parent.width; elide: Text.ElideRight; font.pixelSize: 11; color: T.sub
                   visible: m.has && m.s.status === "ready"; text: m.has ? m.s.stats : "" }
            Item { width: 1; height: 2 }
            Row {
                spacing: 6
                Text { text: "Text size"; color: T.sub; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter; width: 62 }
                Repeater {
                    model: ["S", "M", "L"]
                    Rectangle {
                        property int cur: ssh.grid ? ssh.fontGrid : ssh.fontSingle
                        width: 34; height: 28; radius: 8
                        color: cur === index ? T.accent : (fma.pressed ? T.line : T.surface2)
                        Behavior on color { ColorAnimation { duration: 120 } }
                        Text { anchors.centerIn: parent; text: modelData; font.bold: true; font.pixelSize: 12; color: parent.cur === index ? T.onAccent : T.text }
                        MouseArea { id: fma; anchors.fill: parent; onClicked: { if (ssh.grid) ssh.fontGrid = index; else ssh.fontSingle = index } }
                    }
                }
            }
            Row {
                spacing: 6
                Text { text: "Key bar"; color: T.sub; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter; width: 62 }
                Toggle { checked: ssh.toolbar; onToggled: ssh.toolbar = value; scale: 0.8 }
            }
            Row {
                // Auto: the phone's light sensor decides. Otherwise fixed while E7 SSH is open.
                spacing: 6
                property variant levels: [0, 30, 60, 100]
                property variant names: ["Auto", "Low", "Mid", "High"]
                property int at: Math.max(0, levels.indexOf(ssh.brightness))
                Text { text: "Brightness"; color: T.sub; font.pixelSize: 12; anchors.verticalCenter: parent.verticalCenter; width: 62 }
                SmallButton { compact: true; secondary: parent.at === 0; text: parent.names[parent.at]
                              onClicked: ssh.brightness = parent.levels[(parent.at + 1) % 4] }
            }
            Flow {
                width: parent.width; spacing: 6
                SmallButton { compact: true; secondary: true; text: ssh.grid ? "Full screen" : "Split 2×2"; onClicked: { ssh.grid = !ssh.grid; m.done() } }
                SmallButton { compact: true; secondary: true; visible: m.has; text: "Paste"; onClicked: { m.s.paste(); m.done() } }
                SmallButton { compact: true; secondary: true; visible: m.has && m.s.status === "closed"; text: "Reconnect"; onClicked: { m.s.reconnect(); m.done() } }
                SmallButton { compact: true; secondary: true; visible: m.has; text: "Hide"; onClicked: { ssh.clearSlot(m.slot); m.done() } }
                SmallButton { compact: true; danger: true; visible: m.has; text: "Disconnect"; onClicked: { ssh.closeSession(m.s); m.done() } }
            }
        }
    }
}
