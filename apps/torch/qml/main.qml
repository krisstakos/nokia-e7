import QtQuick 1.1

Rectangle {
    id: app
    width: 640; height: 360
    color: torch.on ? "#241d07" : "#111214"
    Behavior on color { ColorAnimation { duration: 200 } }

    property bool screenLight: false
    property bool homePreview: startArgs.indexOf("--homescreen") >= 0

    Component.onCompleted: {
        if (startArgs.indexOf("--on") >= 0) torch.on = true
        updateWidget()
    }

    // ---- home-screen widget ----
    function updateWidget() { publishTimer.restart() }
    Timer {
        id: publishTimer; interval: 150
        onTriggered: {
            if (symbianBuild) torchTileFile.save(widgetSource)
            else homeWidget.publish(widgetSource)
        }
    }
    TorchWidget { id: widgetSource; x: -2000; on: torch.on }
    Connections {
        target: torch
        onOnChanged: app.updateWidget()
    }
    // ---- the button ----
    Rectangle {   // glow
        anchors.centerIn: button
        width: button.width + 60; height: width; radius: width / 2
        color: "#f5c542"
        opacity: torch.on ? 0.18 : 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
    }
    Rectangle {
        id: button
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.verticalCenter: parent.verticalCenter
        anchors.verticalCenterOffset: -36
        width: Math.min(app.width, app.height) * 0.5; height: width; radius: width / 2
        color: torch.on ? (mouse.pressed ? "#dbad33" : "#f5c542")
                        : (mouse.pressed ? "#34373c" : "#25272b")
        smooth: true
        border.width: torch.on ? 0 : 3
        border.color: "#4a4d52"
        PowerIcon {
            anchors.centerIn: parent
            size: button.width * 0.42
            color: torch.on ? "#3a2f0c" : "#c8ccd2"
            gapColor: button.color
        }
        MouseArea { id: mouse; anchors.fill: parent; onClicked: torch.toggle() }
    }
    Text {
        anchors.top: button.bottom; anchors.topMargin: 34
        anchors.horizontalCenter: parent.horizontalCenter
        width: parent.width - 32
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        text: torch.status
        color: torch.on ? "#f5d77a" : "#a0a4aa"
        Behavior on color { ColorAnimation { duration: 200 } }
        font.pixelSize: 18
    }

    // ---- bottom bar ----
    Row {
        anchors.bottom: parent.bottom; anchors.bottomMargin: 12
        anchors.horizontalCenter: parent.horizontalCenter
        spacing: 24
        PillButton { visible: symbianBuild; text: "Hide"; onClicked: homeWidget.toBackground() }
        PillButton { visible: torch.failed; text: "Screen light"; onClicked: app.screenLight = true }
        // Simulator: no real home screen, so show the widget on a mock one.
        PillButton { visible: !symbianBuild; text: "Home"; onClicked: app.homePreview = true }
        PillButton { text: "Exit"; onClicked: Qt.quit() }
    }
    Text {
        anchors.top: parent.top; anchors.topMargin: 10
        anchors.horizontalCenter: parent.horizontalCenter
        visible: symbianBuild
        text: "Add Torch from the home screen’s widget menu."
        color: "#6c7076"; font.pixelSize: 13
    }

    // ---- screen light ----
    Rectangle {
        anchors.fill: parent
        opacity: app.screenLight ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        color: "white"
        Text {
            anchors.bottom: parent.bottom; anchors.bottomMargin: 12
            anchors.horizontalCenter: parent.horizontalCenter
            text: "Tap to close"; color: "#bbbbbb"; font.pixelSize: 14
        }
        MouseArea { anchors.fill: parent; onClicked: app.screenLight = false }
    }

    // ---- Simulator: mock home screen with the widget ----
    HomePreview {
        anchors.fill: parent
        visible: app.homePreview
        onWidgetTapped: torch.toggle()
        onBack: app.homePreview = false
    }
}
