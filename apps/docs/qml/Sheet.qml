import QtQuick 1.1
import "T.js" as T

// Dimmed backdrop and a card that slides up from the bottom.
Item {
    id: sh
    property bool open
    default property alias content: card.children
    property real cardHeight: 200
    signal dismissed
    anchors.fill: parent
    visible: open || dim.opacity > 0
    z: 50
    Rectangle { id: dim; anchors.fill: parent; color: "black"; opacity: sh.open ? 0.55 : 0
                Behavior on opacity { NumberAnimation { duration: 200 } } }
    MouseArea { anchors.fill: parent; onClicked: sh.dismissed() }
    Rectangle {
        id: card
        width: Math.min(parent.width, 480); anchors.horizontalCenter: parent.horizontalCenter
        height: sh.cardHeight + 20
        y: sh.open ? parent.height - sh.cardHeight : parent.height
        Behavior on y { NumberAnimation { duration: 240; easing.type: Easing.OutCubic } }
        radius: 20; color: T.surface
        MouseArea { anchors.fill: parent }
        Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 8; width: 36; height: 4; radius: 2; color: T.line }
    }
}
