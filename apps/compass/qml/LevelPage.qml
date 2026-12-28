import QtQuick 1.1

// Spirit level in degrees.
//  - phone lying flat: round bullseye vial, tilt on both axes
//  - phone standing on an edge: tube vial, angle from level (turns with the phone)
// Zero: take the current position as level (e.g. to cancel a bumpy case).
// Tap the big number to hold the reading.
Item {
    id: page
    clip: true
    property bool landscape: width > height

    property real rad: 180 / Math.PI
    property real g: Math.sqrt(hub.gx * hub.gx + hub.gy * hub.gy + hub.gz * hub.gz) || 1
    // Hysteresis so it doesn't flicker between modes around 45 degrees.
    property bool flat: true
    property real flatness: Math.abs(hub.gz) / g
    onFlatnessChanged: if (flat && flatness < 0.62) flat = false; else if (!flat && flatness > 0.78) flat = true

    property string zeroKey: "levelZero/" + hub.screenRotation + "/" + hub.axisRotation + "/"
    property real rollZero: 0
    property real pitchZero: 0
    property real edgeZero: 0
    onZeroKeyChanged: loadZero()
    Component.onCompleted: loadZero()

    function loadZero() {
        rollZero = hub.setting(zeroKey + "roll", 0)
        pitchZero = hub.setting(zeroKey + "pitch", 0)
        edgeZero = hub.setting(zeroKey + "edge", 0)
        held = false
    }

    // Flat: tilt about each screen axis (positive = right / top side high).
    property real roll: Math.atan2(hub.gx, Math.abs(hub.gz)) * rad - rollZero
    property real pitch: Math.atan2(hub.gy, Math.abs(hub.gz)) * rad - pitchZero
    property real tilt: Math.sqrt(roll * roll + pitch * pitch)
    // Edge: angle of "up" in the screen plane, measured from the nearest side.
    property real upAngle: Math.atan2(hub.gx, hub.gy) * rad
    property int quarter: Math.round(upAngle / 90)
    property real edge: upAngle - quarter * 90 - edgeZero

    property bool held: false
    property real heldValue: 0
    property real value: flat ? tilt : Math.abs(edge)
    property real shownValue: held ? heldValue : value
    property bool isLevel: shownValue < 0.3

    function setZero() {
        if (flat) {
            rollZero += roll; pitchZero += pitch
            hub.setSetting(zeroKey + "roll", rollZero); hub.setSetting(zeroKey + "pitch", pitchZero)
        } else {
            edgeZero += edge
            hub.setSetting(zeroKey + "edge", edgeZero)
        }
        held = false
    }
    function resetZero() {
        rollZero = 0; pitchZero = 0; edgeZero = 0
        hub.setSetting(zeroKey + "roll", 0); hub.setSetting(zeroKey + "pitch", 0); hub.setSetting(zeroKey + "edge", 0)
    }
    function fmt(v) { return Math.abs(v).toFixed(1) }
    function clamp(v, m) { return Math.max(-m, Math.min(m, v)) }

    // ================= flat: bullseye vial =================
    Item {
        anchors.fill: parent
        opacity: page.flat ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }

        Rectangle {   // bezel
            id: vial
            property real d: Math.min(280, page.width - 24, page.landscape ? page.height - 20 : page.height * 0.55)
            width: d; height: d; radius: d / 2
            x: page.landscape ? 40 : (page.width - width) / 2
            y: page.landscape ? (page.height - height) / 2 : 12
            color: "#2c2c2e"; border.color: "#48484a"; border.width: 2

            Rectangle {   // liquid
                id: liquid
                anchors.centerIn: parent
                width: vial.d - 22; height: width; radius: width / 2
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "#e4f58a" }
                    GradientStop { position: 1.0; color: "#8dbf2e" }
                }
                property real bub: width * 0.24                   // bubble diameter
                property real k: (width / 2 - bub / 2 - 4) / 10    // px per degree, 10 degrees = rim

                Rectangle { anchors.centerIn: parent; width: parent.width; height: 1; color: "#40000000" }
                Rectangle { anchors.centerIn: parent; width: 1; height: parent.height; color: "#40000000" }
                Rectangle {   // 1 degree ring: bubble inside = within 1 degree
                    anchors.centerIn: parent
                    width: liquid.bub + 2 * liquid.k + 4; height: width; radius: width / 2
                    color: "transparent"; border.width: 2; border.color: page.isLevel ? "#1f7a1f" : "#99000000"
                }
                Rectangle {   // 5 degrees
                    anchors.centerIn: parent
                    width: liquid.bub + 10 * liquid.k; height: width; radius: width / 2
                    color: "transparent"; border.width: 1; border.color: "#66000000"
                }
                Rectangle {   // the bubble
                    property real r: Math.sqrt(page.roll * page.roll + page.pitch * page.pitch)
                    property real s: r > 10 ? 10 / r : 1          // keep it inside the rim
                    width: liquid.bub; height: width; radius: width / 2
                    x: liquid.width / 2 - width / 2 + page.roll * s * liquid.k
                    y: liquid.height / 2 - height / 2 - page.pitch * s * liquid.k
                    // Floats like a real bubble instead of jumping per reading.
                    Behavior on x { SpringAnimation { spring: 4; damping: 0.45 } }
                    Behavior on y { SpringAnimation { spring: 4; damping: 0.45 } }
                    border.width: 1; border.color: "#55ffffff"
                    gradient: Gradient {
                        GradientStop { position: 0.0; color: "#fdfff0" }
                        GradientStop { position: 0.6; color: "#e8f7b0" }
                        GradientStop { position: 1.0; color: "#c9e070" }
                    }
                    Rectangle {   // glint
                        x: parent.width * 0.22; y: parent.height * 0.14
                        width: parent.width * 0.32; height: width * 0.6; radius: height / 2
                        color: "#ccffffff"
                    }
                }
            }
        }

        Column {
            x: page.landscape ? vial.x + vial.width : 0
            width: page.width - x
            y: page.landscape ? (page.height - height) / 2 + 62 : vial.y + vial.height + 98
            spacing: 6
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 34
                Column {
                    Text { anchors.horizontalCenter: parent.horizontalCenter; text: "↔ X"; color: "#8e8e93"; font.pixelSize: 15 }
                    Text { anchors.horizontalCenter: parent.horizontalCenter; text: page.fmt(page.roll) + "°"; color: "white"; font.pixelSize: 26 }
                }
                Column {
                    Text { anchors.horizontalCenter: parent.horizontalCenter; text: "↕ Y"; color: "#8e8e93"; font.pixelSize: 15 }
                    Text { anchors.horizontalCenter: parent.horizontalCenter; text: page.fmt(page.pitch) + "°"; color: "white"; font.pixelSize: 26 }
                }
            }
        }
    }

    // ================= edge: tube vial, turns with the phone =================
    Item {
        id: edgeBox
        opacity: page.flat ? 0 : 1
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        property bool sideways: page.quarter % 2 !== 0
        width: sideways ? page.height : page.width
        height: sideways ? page.width : page.height
        anchors.centerIn: parent
        rotation: page.quarter * 90
        Behavior on rotation { RotationAnimation { direction: RotationAnimation.Shortest; duration: 250; easing.type: Easing.OutCubic } }

        Rectangle {   // true horizon
            anchors.centerIn: parent
            width: Math.max(page.width, page.height) * 1.5; height: 2
            color: page.isLevel ? "#34c759" : "#3a3a3c"
            rotation: page.edge
        }

        Rectangle {   // tube
            id: tube
            width: Math.min(edgeBox.width - 40, 500); height: 74; radius: 37
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.verticalCenter: parent.verticalCenter
            anchors.verticalCenterOffset: -edgeBox.height * 0.14
            color: "#2c2c2e"; border.color: "#48484a"; border.width: 2
            Rectangle {
                id: tubeLiquid
                anchors { fill: parent; margins: 9 }
                radius: height / 2
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "#e4f58a" }
                    GradientStop { position: 1.0; color: "#8dbf2e" }
                }
                property real bw: 96
                property real k: (width / 2 - bw / 2 - 4) / 10
                Repeater {   // 1 degree marks either side of the middle
                    model: [-1, 1]
                    Rectangle {
                        x: tubeLiquid.width / 2 + modelData * (tubeLiquid.bw / 2 + tubeLiquid.k + 2) - 1
                        width: 3; height: tubeLiquid.height
                        color: page.isLevel ? "#1f7a1f" : "#99000000"
                    }
                }
                Rectangle {
                    width: tubeLiquid.bw; height: tubeLiquid.height - 10; radius: height / 2
                    anchors.verticalCenter: parent.verticalCenter
                    x: tubeLiquid.width / 2 - width / 2 + page.clamp(page.edge, 10) * tubeLiquid.k
                    Behavior on x { SpringAnimation { spring: 4; damping: 0.45 } }
                    border.width: 1; border.color: "#55ffffff"
                    gradient: Gradient {
                        GradientStop { position: 0.0; color: "#fdfff0" }
                        GradientStop { position: 0.6; color: "#e8f7b0" }
                        GradientStop { position: 1.0; color: "#c9e070" }
                    }
                    Rectangle {
                        x: parent.width * 0.18; y: parent.height * 0.14
                        width: parent.width * 0.4; height: parent.height * 0.28; radius: height / 2
                        color: "#ccffffff"
                    }
                }
            }
        }

        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: tube.bottom; anchors.topMargin: 8
            text: page.fmt(page.held ? page.heldValue : page.edge) + "°"
            color: page.isLevel ? "#34c759" : "white"
            font.pixelSize: edgeBox.sideways ? 78 : 92; font.weight: Font.Light
            MouseArea { anchors.fill: parent; onClicked: page.toggleHold() }
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 4
            text: page.held ? "HOLD" : ""
            color: "#ff9f0a"; font.pixelSize: 16; font.bold: true
        }
    }

    function toggleHold() {
        if (held) held = false
        else { heldValue = value; held = true }
    }

    // ================= flat-mode big readout + buttons =================
    Column {
        opacity: page.flat ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        x: page.landscape ? vial.x + vial.width + 16 : 0
        width: page.width - x
        y: page.landscape ? (page.height - height) / 2 - 52 : vial.y + vial.height + 4
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: page.fmt(page.shownValue) + "°"
            color: page.isLevel ? "#34c759" : "white"
            font.pixelSize: page.landscape ? 92 : 72; font.weight: Font.Light
            MouseArea { anchors.fill: parent; onClicked: page.toggleHold() }
        }
        Text {
            anchors.horizontalCenter: parent.horizontalCenter
            text: page.held ? "HOLD" : ""
            color: "#ff9f0a"; font.pixelSize: 16; font.bold: true
        }
    }

    PillButton {
        anchors { right: parent.right; rightMargin: 14; bottom: parent.bottom; bottomMargin: 4 }
        width: 96; height: 44
        text: "Zero"
        onClicked: page.setZero()
    }
    Text {
        anchors { left: parent.left; leftMargin: 14; top: parent.top; topMargin: 8 }
        visible: !hub.hasAccel
        text: "No accelerometer"; color: "#ff9f0a"; font.pixelSize: 15
    }
}
