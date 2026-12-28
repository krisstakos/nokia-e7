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
    NumberAnimation on rotation { from: 0; to: 360; duration: 1000; loops: Animation.Infinite; running: sp.running }
}
