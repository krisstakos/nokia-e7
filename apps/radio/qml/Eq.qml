import QtQuick 1.1

// Little dancing bars for "this is playing". Stepped a few times a second
// rather than animated every frame: a full-rate animation kept the E7's GPU
// redrawing the whole list for as long as anything played. Still only while
// visible and the app is in front.
Row {
    id: eq
    property bool running: true
    property color color: "white"
    property real barHeight: 16
    property int tick: 0
    spacing: 2
    height: barHeight
    Timer {
        interval: 240; repeat: true
        running: eq.running && eq.visible && eq.opacity > 0 && Qt.application.active
        onTriggered: eq.tick = (eq.tick + 1) % 8
    }
    Repeater {
        model: 4
        Rectangle {
            width: 3; radius: 1
            color: eq.color
            anchors.bottom: parent.bottom
            // A fixed pseudo-random pattern per bar; flat while paused.
            height: eq.running ? eq.barHeight * (0.25 + 0.75 * (((eq.tick + index * 3) * 5 + index) % 8) / 7)
                               : eq.barHeight * 0.35
        }
    }
}
