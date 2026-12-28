import QtQuick 1.1
import "T.js" as T

// A switch: tap anywhere on it.
Item {
    id: t
    property bool checked
    signal toggled(bool value)
    width: 50; height: 30
    Rectangle { anchors.fill: parent; radius: 15; color: t.checked ? T.accent : T.line
                Behavior on color { ColorAnimation { duration: 150 } } }
    Rectangle { width: 24; height: 24; radius: 12; y: 3; x: t.checked ? t.width - 27 : 3; color: "white"
                Behavior on x { NumberAnimation { duration: 150 } } }
    MouseArea { anchors.fill: parent; anchors.margins: -8; onClicked: t.toggled(!t.checked) }
}
