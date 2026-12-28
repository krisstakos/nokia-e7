import QtQuick 1.1
import "T.js" as T

// Bottom sheet with a title and a list of actions: items = [[key, icon, label], ...]
Sheet {
    id: ms
    property string title
    property variant items: []
    signal chosen(string key)
    cardHeight: mcol.height + 40
    onDismissed: open = false
    Column {
        id: mcol
        x: 12; y: 24; width: parent.width - 24
        Text { x: 8; width: parent.width - 16; elide: Text.ElideMiddle; text: ms.title; color: T.sub; font.pixelSize: 13; visible: ms.title !== "" }
        Item { width: 1; height: 6 }
        Repeater {
            model: ms.items
            Item {
                width: parent.width; height: 50
                Rectangle { anchors.fill: parent; radius: 10; color: "white"; opacity: mma.pressed ? 0.08 : 0 }
                Glyph { x: 10; anchors.verticalCenter: parent.verticalCenter; name: modelData[1]; size: 20 }
                Text { x: 44; anchors.verticalCenter: parent.verticalCenter; text: modelData[2]; font.pixelSize: 16
                       color: modelData[0].indexOf("delete") === 0 ? T.danger : T.text }
                MouseArea { id: mma; anchors.fill: parent; onClicked: { ms.open = false; ms.chosen(modelData[0]) } }
            }
        }
    }
}
