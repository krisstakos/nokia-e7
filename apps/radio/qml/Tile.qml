import QtQuick 1.1
import "T.js" as T

// Artwork for a station or song: a gradient picked from the name, with initials.
Rectangle {
    id: tile
    property string name
    property string label: T.initials(name)
    property real fontScale: 0.36
    width: 48; height: 48
    radius: Math.round(width * 0.22)
    gradient: Gradient {
        GradientStop { position: 0; color: T.tileTop(tile.name) }
        GradientStop { position: 1; color: T.tileBottom(tile.name) }
    }
    // A soft highlight across the top.
    Rectangle {
        anchors.fill: parent; radius: parent.radius
        gradient: Gradient {
            GradientStop { position: 0; color: "#2cffffff" }
            GradientStop { position: 0.55; color: "#00ffffff" }
        }
    }
    Text {
        anchors.centerIn: parent
        text: tile.label
        color: "white"
        font.pixelSize: Math.round(tile.height * tile.fontScale)
        font.bold: true
        font.letterSpacing: -0.5
    }
}
