import QtQuick 1.1

// Simulator-only stand-in for the Symbian^3 home screen (the real one only
// exists on the phone): wallpaper, status bar and the widgets at their real
// size. The Stocks tile is live; the weather tile is the weather app's last PNG.
Item {
    id: home
    property alias stocksTile: tileSlot.children
    property string weatherImage
    signal openApp

    Rectangle {
        anchors.fill: parent
        gradient: Gradient {
            GradientStop { position: 0; color: "#0d2a4a" }
            GradientStop { position: 0.55; color: "#1d5b7a" }
            GradientStop { position: 1; color: "#0a1a2c" }
        }
    }
    Rectangle { x: -80; y: parent.height * 0.35; width: parent.width * 1.3; height: width; radius: width / 2
                color: "#1affffff"; rotation: 20 }

    // Status bar.
    Rectangle {
        width: parent.width; height: 26; color: "#66000000"
        Row {
            x: 8; anchors.verticalCenter: parent.verticalCenter; spacing: 2
            Repeater { model: 5; Rectangle { width: 3; height: 4 + index * 3; color: "white"; anchors.bottom: parent.bottom } }
            Text { text: "  3G"; color: "white"; font.pixelSize: 12; font.weight: Font.Bold }
        }
        Text { anchors.centerIn: parent; text: Qt.formatTime(new Date(), "hh:mm"); color: "white"; font.pixelSize: 14; font.weight: Font.Bold }
        Rectangle { anchors.right: parent.right; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter
                    width: 22; height: 11; radius: 2; color: "transparent"; border.color: "white"
                    Rectangle { x: 2; y: 2; width: 15; height: 7; color: "white" } }
    }

    Column {
        y: 40; anchors.horizontalCenter: parent.horizontalCenter
        spacing: 10
        Text { text: Qt.formatDate(new Date(), "dddd d MMMM"); color: "white"; font.pixelSize: 15
               anchors.horizontalCenter: parent.horizontalCenter }
        Item {
            id: tileSlot
            width: 312; height: 82
            MouseArea { anchors.fill: parent; z: 10; onClicked: home.openApp() }
        }
        Image { visible: home.weatherImage !== ""; source: home.weatherImage; width: 312; height: 82 }
    }

    // Shortcut bar, like the E7's.
    Row {
        anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: 18
        spacing: 22
        Repeater {
            model: ["#3a8ee6", "#34c759", "#ff9f0a", "#af52de"]
            Rectangle { width: 52; height: 52; radius: 12; color: modelData; opacity: 0.9
                        Rectangle { anchors.centerIn: parent; width: 22; height: 22; radius: 5; color: "#ccffffff" } }
        }
    }
    Text { anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: 80
           text: "Home screen preview (Simulator) · tap the Stocks widget"; color: "#99ffffff"; font.pixelSize: 11 }
}
