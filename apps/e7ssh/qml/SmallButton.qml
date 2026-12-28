import QtQuick 1.1
import "T.js" as T

// PrimaryButton that also comes in a compact size, for prompts in a quadrant.
Rectangle {
    id: btn
    property string text
    property bool secondary
    property bool danger
    property bool compact
    signal clicked
    height: compact ? 26 : 40
    width: label.paintedWidth + (compact ? 20 : 32)
    radius: height / 2
    color: secondary ? (ma.pressed ? T.line : T.surface2) : danger ? (ma.pressed ? "#a84848" : "#c25656") : (ma.pressed ? T.accent2 : T.accent)
    Behavior on color { ColorAnimation { duration: 120 } }
    Text { id: label; anchors.centerIn: parent; text: btn.text; font.bold: true; font.pixelSize: btn.compact ? 12 : 15
           color: btn.secondary || btn.danger ? T.text : T.onAccent }
    MouseArea { id: ma; anchors.fill: parent; anchors.margins: -4; onClicked: btn.clicked() }
}
