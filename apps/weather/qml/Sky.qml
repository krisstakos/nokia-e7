import QtQuick 1.1
import "weather.js" as W

// Background gradient for a weather code; cross-fades when the sky changes.
Item {
    id: sky
    property int code: 0
    property bool isDay: true
    property variant colors: W.sky(code, isDay)
    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0; color: sky.colors[0]; Behavior on color { ColorAnimation { duration: 400 } } }
            GradientStop { position: 1; color: sky.colors[1]; Behavior on color { ColorAnimation { duration: 400 } } }
        }
    }
}
