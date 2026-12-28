import QtQuick 1.1

// Simulator-only stand-in for the Symbian^3 home screen (the real one only
// exists on the phone): wallpaper, status bar and the Torch widget at its real
// size. Tapping the widget toggles the light, as on the phone.
Rectangle {
    id: home
    signal widgetTapped
    signal back
    gradient: Gradient {
        GradientStop { position: 0; color: "#0d2a4a" }
        GradientStop { position: 0.55; color: "#1d5b7a" }
        GradientStop { position: 1; color: "#0a1a2c" }
    }
    MouseArea { anchors.fill: parent }   // swallow taps meant for the app below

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
        TorchWidget {
            on: torch.on
            MouseArea { anchors.fill: parent; onClicked: home.widgetTapped() }
        }
    }

    Text { anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: back.top; anchors.bottomMargin: 12
           text: "Home screen preview (Simulator) · tap the widget"; color: "#99ffffff"; font.pixelSize: 12 }
    PillButton {
        id: back
        anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom; anchors.bottomMargin: 12
        text: "Open app"; width: 160
        onClicked: home.back()
    }
}
