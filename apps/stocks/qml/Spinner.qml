import QtQuick 1.1

// Small activity indicator: 8 fading ticks.
Item {
    id: sp
    property bool running: true
    width: 20; height: 20
    visible: running
    Repeater {
        model: 8
        Rectangle {
            x: sp.width / 2 - 1.5; y: 0
            width: 3; height: sp.height * 0.3; radius: 1.5
            color: "white"
            opacity: 0.25 + 0.75 * (((index + 8 - rot.step) % 8) / 7)
            transform: Rotation { origin.x: 1.5; origin.y: sp.height / 2; angle: index * 45 }
        }
    }
    Timer {
        id: rot
        property int step: 0
        interval: 90; repeat: true; running: sp.running && sp.visible
        onTriggered: step = (step + 1) % 8
    }
}
