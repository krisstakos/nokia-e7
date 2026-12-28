import QtQuick 1.1
import "T.js" as T

// A formatting toolbar button: an icon or a styled letter.
Item {
    id: b
    property string icon
    property string label
    property bool on
    property bool bold
    property bool italic
    property bool underline
    property bool strike
    signal clicked
    width: 44; height: 44
    Rectangle { anchors.centerIn: parent; width: 38; height: 38; radius: 10
                color: b.on ? T.accent : "white"; opacity: b.on ? 1 : ma.pressed ? 0.15 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } } }
    Image { visible: b.icon !== ""; anchors.centerIn: parent; source: b.icon ? "../icons/" + b.icon + ".svg" : ""
            width: 20; height: 20; sourceSize.width: 20; sourceSize.height: 20; opacity: b.enabled ? 0.95 : 0.3 }
    Text { visible: b.label !== ""; anchors.centerIn: parent; text: b.label; color: T.text; font.pixelSize: 19
           font.bold: b.bold; font.italic: b.italic; font.underline: b.underline; font.strikeout: b.strike
           font.family: "serif"; opacity: b.enabled ? 1 : 0.3 }
    MouseArea { id: ma; anchors.fill: parent; onClicked: b.clicked() }
}
