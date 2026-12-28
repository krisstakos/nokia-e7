import QtQuick 1.1
import "T.js" as T

Item {
    id: sp
    property bool running: visible
    width: 28; height: 28
    Repeater {
        model: 8
        Rectangle {
            x: sp.width / 2 - 2 + Math.cos(index / 8 * 2 * Math.PI) * sp.width * 0.38
            y: sp.height / 2 - 2 + Math.sin(index / 8 * 2 * Math.PI) * sp.height * 0.38
            width: 4; height: 4; radius: 2
            color: "white"
            opacity: 0.15 + 0.85 * index / 8
        }
    }
    // Stepped, like Eq: 8 frames a second instead of a full-rate animation, and
    // nothing at all while the app is in the background (connecting can take a minute).
    Timer {
        interval: 125; repeat: true
        running: sp.running && sp.visible && Qt.application.active
        onTriggered: sp.rotation = (sp.rotation + 45) % 360
    }
}
