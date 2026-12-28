import QtQuick 1.1
import "T.js" as T

// A horizontal tuning ruler: drag or flick it under the needle.
// Values in kHz; one tick per `step`.
Item {
    id: dial
    property int min: 87500
    property int max: 108000
    property int step: 100
    property int value: 98800
    property real spacing: 9
    property variant marks: []            // kHz values to dot (saved stations)
    property color needle: T.accent
    property color fade: T.bg
    property bool dragging: flick.moving
    property int preview: value           // follows the ruler while it moves
    signal picked(int khz)
    height: 84
    clip: true

    function xFor(khz) { return (khz - min) / step * spacing }
    function snap(x) { return Math.max(min, Math.min(max, min + Math.round(x / spacing) * step)) }

    onValueChanged: if (!flick.moving) { flick.contentX = xFor(value); preview = value }
    Component.onCompleted: { flick.contentX = xFor(value); preview = value }

    Flickable {
        id: flick
        anchors.fill: parent
        contentWidth: dial.xFor(dial.max) + width
        contentHeight: height
        flickableDirection: Flickable.HorizontalFlick
        boundsBehavior: Flickable.StopAtBounds
        maximumFlickVelocity: 1600
        flickDeceleration: 2600
        onContentXChanged: if (moving) dial.preview = dial.snap(contentX)
        onMovementEnded: {
            var v = dial.snap(contentX)
            snapAnim.to = dial.xFor(v); snapAnim.restart()
            dial.preview = v
            dial.picked(v)
        }
        NumberAnimation { id: snapAnim; target: flick; property: "contentX"; duration: 160; easing.type: Easing.OutCubic }

        Item {
            width: flick.contentWidth; height: flick.height
            Repeater {
                model: Math.floor((dial.max - dial.min) / dial.step) + 1
                Item {
                    property int khz: dial.min + index * dial.step
                    property bool major: khz % 1000 === 0
                    property bool half: khz % 500 === 0
                    x: flick.width / 2 + index * dial.spacing
                    y: 0; width: 1; height: dial.height
                    Rectangle {
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: 28 + (parent.major ? 0 : parent.half ? 7 : 12)
                        width: parent.major ? 2 : 1
                        height: parent.major ? 30 : parent.half ? 20 : 12
                        color: parent.major ? "#d0d4e0" : "#5a6070"
                    }
                    Text {
                        visible: parent.major && (khz / 1000) % 2 === 0
                        anchors.horizontalCenter: parent.horizontalCenter
                        y: 62
                        text: khz / 1000
                        color: T.sub
                        font.pixelSize: 12
                    }
                }
            }
            Repeater {
                model: dial.marks
                Rectangle {
                    x: flick.width / 2 + dial.xFor(modelData) - 3; y: 16
                    width: 6; height: 6; radius: 3
                    color: T.accent
                }
            }
        }
    }
    // Fade the ends: stepped strips (QtQuick 1 gradients are vertical only).
    Repeater {
        model: 16
        Rectangle {
            property int i: index % 8
            width: 7; height: dial.height
            x: index < 8 ? i * 7 : dial.width - (i + 1) * 7
            color: dial.fade
            opacity: 1 - i / 8
        }
    }
    // The needle.
    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 10; width: 3; height: 56; radius: 1.5
        color: dial.needle
    }
    Rectangle {
        anchors.horizontalCenter: parent.horizontalCenter
        y: 4; width: 11; height: 11; radius: 5.5
        color: dial.needle
    }
}
