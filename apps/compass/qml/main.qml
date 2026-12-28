import QtQuick 1.1

// Compass and bubble level.
Rectangle {
    id: app
    width: 640; height: 360
    color: "#000000"

    property bool landscape: width > height
    property int page: hub.setting("page", 0)
    onPageChanged: hub.setSetting("page", page)
    property bool settingsOpen: false

    // Pages cross-fade.
    CompassPage {
        anchors { left: parent.left; right: parent.right; top: parent.top; bottom: bar.top }
        opacity: app.page === 0 ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
    }
    LevelPage {
        id: level
        anchors { left: parent.left; right: parent.right; top: parent.top; bottom: bar.top }
        opacity: app.page === 1 ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
    }

    // ---- bottom bar ----
    Item {
        id: bar
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        height: app.landscape ? 60 : 94
        Rectangle {
            anchors.horizontalCenter: parent.horizontalCenter
            y: 8
            width: 290; height: 44; radius: 22
            color: "#1c1c1e"
            Rectangle {   // selection pill, slides between the tabs
                x: 5 + app.page * 140; y: 4
                width: 140; height: 36; radius: 18
                color: "#3a3a3c"
                Behavior on x { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
            }
            Row {
                anchors.centerIn: parent
                Tab { text: "Compass"; color: "transparent"; selected: app.page === 0; onClicked: app.page = 0 }
                Tab { text: "Level"; color: "transparent"; selected: app.page === 1; onClicked: app.page = 1 }
            }
        }
        Text {   // gear
            anchors { right: parent.right; rightMargin: 20 }
            y: app.landscape ? (parent.height - height) / 2 : 61
            text: "Settings"; color: gearMouse.pressed ? "#ffffff" : "#8e8e93"; font.pixelSize: 20
            MouseArea { id: gearMouse; anchors.fill: parent; anchors.margins: -14; onClicked: app.settingsOpen = true }
        }
        Text {
            anchors { left: parent.left; leftMargin: 20 }
            y: app.landscape ? (parent.height - height) / 2 : 61
            text: "Exit"; color: exitMouse.pressed ? "#ffffff" : "#8e8e93"; font.pixelSize: 20
            MouseArea { id: exitMouse; anchors.fill: parent; anchors.margins: -14; onClicked: Qt.quit() }
        }
    }

    // ---- settings sheet ----
    Rectangle {
        anchors.fill: parent
        opacity: app.settingsOpen ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        color: "#cc000000"
        MouseArea { anchors.fill: parent; onClicked: app.settingsOpen = false }
        Rectangle {
            anchors.centerIn: parent
            width: Math.min(460, parent.width - 24); height: 336; radius: 16
            color: "#1c1c1e"; border.color: "#3a3a3c"
            scale: app.settingsOpen ? 1 : 0.92
            Behavior on scale { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
            MouseArea { anchors.fill: parent }   // swallow taps
            Column {
                anchors { fill: parent; margins: 22 }
                spacing: 14
                Text { text: "Settings"; color: "white"; font.pixelSize: 24; font.bold: true }
                Item {
                    width: parent.width; height: 52
                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 110
                        Text { text: "Sensor correction"; color: "white"; font.pixelSize: 18 }
                        Text { width: parent.width; wrapMode: Text.WordWrap; text: "Adjust if readings point the wrong way"; color: "#8e8e93"; font.pixelSize: 13 }
                    }
                    PillButton {
                        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        width: 100
                        text: (hub.axisRotation * 90) + "°"
                        onClicked: hub.axisRotation = (hub.axisRotation + 1) % 4
                    }
                }
                Item {
                    width: parent.width; height: 52
                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 110
                        Text { text: "Level zero"; color: "white"; font.pixelSize: 18 }
                        Text { width: parent.width; wrapMode: Text.WordWrap; text: "Reset the level for this orientation"; color: "#8e8e93"; font.pixelSize: 13 }
                    }
                    PillButton {
                        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        width: 100; text: "Reset"
                        onClicked: level.resetZero()
                    }
                }
                Item {
                    width: parent.width; height: 52
                    Column {
                        anchors.verticalCenter: parent.verticalCenter
                        width: parent.width - 110
                        Text { text: "Brightness"; color: "white"; font.pixelSize: 18 }
                        Text { width: parent.width; wrapMode: Text.WordWrap; text: "Auto lets the light sensor decide"; color: "#8e8e93"; font.pixelSize: 13 }
                    }
                    PillButton {
                        anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                        width: 100; text: brightness.name
                        onClicked: brightness.cycle()
                    }
                }
                Item {
                    width: parent.width; height: 52
                    PillButton {
                        anchors.horizontalCenter: parent.horizontalCenter
                        anchors.verticalCenter: parent.verticalCenter
                        text: "Done"; onClicked: app.settingsOpen = false
                    }
                }
            }
        }
    }
}
