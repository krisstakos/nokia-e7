import QtQuick 1.1

// One square-ish detail tile ("FEELS LIKE", "HUMIDITY", ...).
Card {
    id: tile
    property string value
    property string note
    property int valueSize: 30
    bodyHeight: 96
    Text {
        y: 2
        width: parent.width
        text: tile.value
        color: "white"
        font.pixelSize: tile.valueSize; font.weight: Font.Light
        elide: Text.ElideRight
    }
    Text {
        anchors.bottom: parent.bottom
        width: parent.width
        text: tile.note
        color: "white"
        font.pixelSize: 12
        wrapMode: Text.WordWrap
        maximumLineCount: 3
    }
}
