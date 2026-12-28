import QtQuick 1.1

// The power symbol, drawn with plain rectangles (no SVG needed): an open ring
// with a bar through the gap.
Item {
    id: icon
    property color color: "white"
    property real size: 64
    property real stroke: Math.max(3, size * 0.11)
    width: size; height: size

    Rectangle {   // ring
        anchors.centerIn: parent
        width: icon.size * 0.86; height: width; radius: width / 2
        color: "transparent"
        border.color: icon.color; border.width: icon.stroke
    }
    Rectangle {   // gap at the top of the ring, in the button's colour
        id: gap
        anchors.horizontalCenter: parent.horizontalCenter
        y: 0
        width: icon.stroke * 3; height: icon.size * 0.36
        color: icon.gapColor
    }
    property color gapColor: "black"
    Rectangle {   // bar
        anchors.horizontalCenter: parent.horizontalCenter
        y: 0
        width: icon.stroke; height: icon.size * 0.5; radius: width / 2
        color: icon.color
    }
}
