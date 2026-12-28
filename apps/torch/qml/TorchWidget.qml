import QtQuick 1.1

// Home-screen widget. The Symbian^3 publishing API only has full-width slots
// (312x82), so the tile is an 82x82 square in the middle and the rest stays
// transparent: the wallpaper shows through. Tapping toggles the light.
Item {
    id: w
    property bool on: false
    width: 312; height: 82

    Rectangle {
        anchors.centerIn: parent
        width: 82; height: 82
        radius: 16
        color: w.on ? "#f5c542" : "#25272b"
        border.width: w.on ? 0 : 1
        border.color: "#4a4d52"
        Image {
            anchors.centerIn: parent
            width: 56; height: 56
            sourceSize.width: 56; sourceSize.height: 56
            smooth: true
            source: w.on ? "qrc:/icons/flashlight-on.svg" : "qrc:/icons/flashlight-off.svg"
        }
    }
}
