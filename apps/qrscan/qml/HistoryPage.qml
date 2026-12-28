import QtQuick 1.1

// Earlier scans, newest first.
Rectangle {
    id: page
    color: "#111214"
    signal picked(string text)
    signal back()

    property bool confirmClear: false
    function reload() { list.model = qr.history(); confirmClear = false }

    Text {
        id: title
        x: 16; y: 12
        text: "History"; color: "#e3e5e8"; font.pixelSize: 24; font.bold: true
    }
    Text {
        anchors.centerIn: list
        visible: list.count == 0
        text: "Nothing scanned yet"; color: "#7d8288"; font.pixelSize: 20
    }

    ListView {
        id: list
        anchors { left: parent.left; right: buttons.left; top: title.bottom; bottom: parent.bottom
                  leftMargin: 10; rightMargin: 10; topMargin: 8 }
        clip: true
        spacing: 6
        delegate: Rectangle {
            width: list.width; height: 62; radius: 10
            color: rowMouse.pressed ? "#2a2c31" : "#1b1c1f"
            Text {
                id: kindText
                x: 12; y: 8
                text: modelData.kind; color: "#3ddc84"; font.pixelSize: 14; font.bold: true
            }
            Text {
                anchors.right: parent.right; anchors.rightMargin: 12; y: 8
                text: modelData.when; color: "#7d8288"; font.pixelSize: 14
            }
            Text {
                x: 12; y: 30; width: parent.width - 24
                elide: Text.ElideRight
                text: modelData.text.replace(/\s+/g, " ")
                color: "#e3e5e8"; font.pixelSize: 18
            }
            MouseArea {
                id: rowMouse
                anchors.fill: parent
                onClicked: page.picked(modelData.text)
                onPressAndHold: { qr.forget(index); page.reload() }
            }
        }
    }

    Column {
        id: buttons
        width: 160
        anchors { right: parent.right; rightMargin: 10; verticalCenter: parent.verticalCenter }
        spacing: 18
        PillButton { width: parent.width; text: "Scan"; primary: true; onClicked: page.back() }
        PillButton {
            width: parent.width
            visible: list.count > 0
            text: page.confirmClear ? "Really clear?" : "Clear all"
            onClicked: {
                if (page.confirmClear) { qr.clearHistory(); page.reload() }
                else page.confirmClear = true
            }
        }
        Text {
            width: parent.width; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignHCenter
            visible: list.count > 0
            text: "Hold an entry to delete it"; color: "#7d8288"; font.pixelSize: 13
        }
    }
}
