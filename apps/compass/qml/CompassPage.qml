import QtQuick 1.1

// Rotating compass card on the left, big heading on the right.
// Tap the card to lock a bearing; tap again to clear it.
Item {
    id: page

    property bool landscape: width > height
    property real heading: hub.heading
    // The card glides to each new reading (the sensor reports in steps) and
    // takes the short way round across north.
    property real cardHeading: heading
    Behavior on cardHeading { RotationAnimation { direction: RotationAnimation.Shortest; duration: 180 } }
    property real lockBearing: -1
    property int shown: Math.round(heading) % 360

    function dirName(h) {
        var n = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"]
        return n[Math.round(h / 45) % 8]
    }
    // Signed difference a - b in -180..180.
    function diff(a, b) {
        var d = (a - b) % 360
        if (d > 180) d -= 360
        if (d < -180) d += 360
        return d
    }

    // ---- the dial ----
    Item {
        id: dial
        property real d: Math.min(300, page.width - 24, page.landscape ? page.height - 16 : page.height * 0.60)
        width: d; height: d
        x: page.landscape ? 28 : (page.width - width) / 2
        y: page.landscape ? (page.height - height) / 2 : 12

        Image {
            anchors.fill: parent
            source: "image://dial/" + Math.round(dial.d)
            smooth: true
            rotation: -page.cardHeading
        }

        // Locked bearing: red tick on the ring.
        Item {
            anchors.fill: parent
            visible: page.lockBearing >= 0
            rotation: page.lockBearing - page.cardHeading
            Rectangle {
                x: dial.d / 2 - 3; y: dial.d * 0.10
                width: 6; height: dial.d * 0.065; radius: 2
                color: "#ff3b30"
            }
        }

        // N / E / S / W stay upright and travel round the card.
        Repeater {
            model: ["N", "E", "S", "W"]
            Text {
                property real a: (index * 90 - page.cardHeading) * Math.PI / 180
                property real r: dial.d * 0.285
                x: dial.d / 2 + r * Math.sin(a) - width / 2
                y: dial.d / 2 - r * Math.cos(a) - height / 2
                text: modelData
                color: "white"
                font.pixelSize: index === 0 ? dial.d * 0.11 : dial.d * 0.085
                font.bold: index === 0
            }
        }

        // Fixed heading marker at the top.
        Rectangle {
            x: dial.d / 2 - 2; y: dial.d * 0.093
            width: 4; height: dial.d * 0.095; radius: 2
            color: "white"
        }

        // Crosshair + tilt bubble (lie the phone flat and centre it).
        Rectangle { anchors.centerIn: parent; width: dial.d * 0.22; height: 1; color: "#8e8e93" }
        Rectangle { anchors.centerIn: parent; width: 1; height: dial.d * 0.22; color: "#8e8e93" }
        Rectangle {
            property real k: dial.d * 0.012          // px per degree of tilt
            property real tx: Math.max(-12, Math.min(12, Math.atan2(hub.gx, Math.abs(hub.gz)) * 180 / Math.PI))
            property real ty: Math.max(-12, Math.min(12, Math.atan2(hub.gy, Math.abs(hub.gz)) * 180 / Math.PI))
            width: dial.d * 0.075; height: width; radius: width / 2
            x: dial.d / 2 - width / 2 + tx * k
            y: dial.d / 2 - height / 2 - ty * k
            Behavior on x { SpringAnimation { spring: 4; damping: 0.45 } }
            Behavior on y { SpringAnimation { spring: 4; damping: 0.45 } }
            color: "transparent"
            border.width: 2
            border.color: Math.abs(tx) < 1 && Math.abs(ty) < 1 ? "#34c759" : "white"
        }

        MouseArea {
            anchors.fill: parent
            onClicked: page.lockBearing = page.lockBearing >= 0 ? -1 : page.heading
        }
    }

    // ---- readout ----
    Column {
        x: page.landscape ? dial.x + dial.width + 20 : 0
        width: page.width - x
        y: page.landscape ? (page.height - height) / 2 : dial.y + dial.height + 8
        spacing: 2
        Row {
            anchors.horizontalCenter: parent.horizontalCenter
            Text {
                text: page.shown
                color: "white"; font.pixelSize: 92; font.weight: Font.Light
            }
            Text { text: "°"; color: "white"; font.pixelSize: 92; font.weight: Font.Light }
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: page.dirName(page.heading)
            color: "white"; font.pixelSize: 40
        }
        Item { width: 1; height: 14 }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            visible: page.lockBearing >= 0
            property int d: Math.round(page.diff(page.lockBearing, page.heading))
            text: "Locked " + Math.round(page.lockBearing) % 360 + "°   " + (d > 0 ? "+" : "") + d + "°"
            color: "#ff453a"; font.pixelSize: 18
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: !hub.hasCompass ? "No compass sensor"
                : hub.calibration < 0.5 ? "Low accuracy: wave the phone in a figure 8"
                : "Magnetic north"
            color: hub.hasCompass && hub.calibration >= 0.5 ? "#8e8e93" : "#ff9f0a"
            font.pixelSize: 15
        }
    }
}
