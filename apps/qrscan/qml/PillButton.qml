import QtQuick 1.1

// A finger-sized text button, with an optional second line.
Rectangle {
    id: b
    property alias text: label.text
    property string subtitle: ""
    property bool primary: false
    signal clicked()
    width: 152; height: subtitle != "" ? 64 : 52; radius: 26
    color: primary ? (mouse.pressed ? "#2a9d5f" : "#2f7a52")
                   : (mouse.pressed ? "#3a3d42" : "#25272b")
    Behavior on color { ColorAnimation { duration: 100 } }
    border.width: 1; border.color: primary ? "#3ddc84" : "#4a4d52"
    Column {
        anchors.centerIn: parent
        width: parent.width - 24
        Text {
            id: label
            width: parent.width; horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            color: "#e3e5e8"; font.pixelSize: 20
        }
        Text {
            visible: b.subtitle != ""
            width: parent.width; horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideMiddle
            text: b.subtitle.replace(/^https?:\/\//, "")
            color: "#b9e8cc"; font.pixelSize: 13
        }
    }
    MouseArea { id: mouse; anchors.fill: parent; anchors.margins: -6; onClicked: b.clicked() }
}
