import QtQuick 1.1
import "T.js" as T

// "Add torrent": paste a link from the clipboard, type one, or open a .torrent file.
Sheet {
    id: addS
    property string clip: ""
    property bool clipUsable: /^magnet:\?/i.test(clip) || /^https?:\/\/\S+$/i.test(clip) || /^[0-9a-f]{40}$/i.test(clip) || /^[a-z2-7]{32}$/i.test(clip)
    signal typeLink
    signal browse
    cardHeight: col.height + 44
    onDismissed: open = false
    function show() { clip = app.clipboardText(); open = true }

    Column {
        id: col
        x: 16; y: 24; width: parent.width - 32; spacing: 6
        Text { x: 4; text: "Add torrent"; color: T.text; font.pixelSize: 19; font.bold: true }
        Item { width: 1; height: 4 }

        // Clipboard: shown first when it holds something that looks like a torrent link.
        Rectangle {
            visible: addS.clipUsable
            width: parent.width; height: 66; radius: 12; color: cma.pressed ? T.accent2 : "#1f4a44"
            Glyph { x: 14; anchors.verticalCenter: parent.verticalCenter; name: "paste"; size: 22 }
            Column {
                x: 48; width: parent.width - 60; anchors.verticalCenter: parent.verticalCenter
                Text { text: "Add from clipboard"; color: T.text; font.pixelSize: 15; font.bold: true }
                Text { width: parent.width; elide: Text.ElideMiddle; text: addS.clip; color: T.sub; font.pixelSize: 12 }
            }
            MouseArea { id: cma; anchors.fill: parent; onClicked: { addS.open = false; app.add(addS.clip) } }
        }
        Repeater {
            model: [["link", "magnet", "Magnet link or URL", "Type or paste magnet:, http(s)://…/x.torrent or an info-hash"],
                    ["file", "folder", "Open .torrent file", "From Downloads, mass memory or the memory card"]]
            Item {
                width: col.width; height: 62
                Rectangle { anchors.fill: parent; radius: 12; color: "white"; opacity: ima.pressed ? 0.08 : 0 }
                Rectangle { x: 6; anchors.verticalCenter: parent.verticalCenter; width: 38; height: 38; radius: 10; color: T.surface2
                            Glyph { anchors.centerIn: parent; name: modelData[1]; size: 20 } }
                Column {
                    x: 56; width: parent.width - 64; anchors.verticalCenter: parent.verticalCenter
                    Text { text: modelData[2]; color: T.text; font.pixelSize: 15 }
                    Text { width: parent.width; elide: Text.ElideRight; text: modelData[3]; color: T.sub; font.pixelSize: 12 }
                }
                MouseArea { id: ima; anchors.fill: parent
                            onClicked: { addS.open = false; if (modelData[0] === "link") addS.typeLink(); else addS.browse() } }
            }
        }
    }
}
