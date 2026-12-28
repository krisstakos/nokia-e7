import QtQuick 1.1
import "T.js" as T

Rectangle {
    id: mini
    property string title
    property string subtitle
    property string art
    property string artLabel
    property bool playing
    property bool busy
    property real progress: -1            // <0: live, no bar
    property bool canNext
    signal open()
    signal toggle()
    signal next()
    height: 68
    color: "#1c1e27"
    Rectangle { width: parent.width; height: 1; color: T.line }
    Rectangle {
        visible: mini.progress >= 0
        width: parent.width * Math.max(0, Math.min(1, mini.progress)); height: 2
        gradient: Gradient { GradientStop { position: 0; color: T.accent } GradientStop { position: 1; color: T.accent2 } }
        // vertical gradient on a 2px bar is fine: it reads as the accent
    }
    MouseArea { anchors.fill: parent; onClicked: mini.open() }
    Tile {
        id: tile
        x: 12; anchors.verticalCenter: parent.verticalCenter
        width: 46; height: 46
        name: mini.art
        label: mini.artLabel || T.initials(mini.art)
        fontScale: mini.artLabel.length > 3 ? 0.3 : 0.36
    }
    Column {
        anchors { left: tile.right; leftMargin: 12; right: buttons.left; rightMargin: 4; verticalCenter: parent.verticalCenter }
        spacing: 2
        Text { width: parent.width; elide: Text.ElideRight; text: mini.title; color: T.text; font.pixelSize: 15; font.bold: true }
        Text { width: parent.width; elide: Text.ElideRight; text: mini.subtitle; color: T.sub; font.pixelSize: 13 }
    }
    Row {
        id: buttons
        anchors.right: parent.right; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter
        Item {
            width: 48; height: 48
            Spinner { anchors.centerIn: parent; visible: mini.busy; width: 22; height: 22 }
            IconButton { anchors.centerIn: parent; visible: !mini.busy; icon: mini.playing ? "pause" : "play"; size: 22; onClicked: mini.toggle() }
        }
        IconButton { visible: mini.canNext; icon: "next"; size: 20; onClicked: mini.next() }
    }
}
