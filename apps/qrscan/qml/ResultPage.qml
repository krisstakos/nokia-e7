import QtQuick 1.1

// What a code said: the text (selectable), its links as buttons, and actions.
Rectangle {
    id: page
    color: "#111214"
    property string text: ""
    property bool fromHistory: false
    signal scanAgain()
    signal back()

    property string kind: text != "" ? qr.kind(text) : ""
    property variant linkList: text != "" ? qr.links(text) : []
    property variant wifiInfo: kind == "Wi-Fi" ? qr.wifi(text) : ({})

    property string toast: ""
    function say(msg) { toast = msg; toastTimer.restart() }
    Timer { id: toastTimer; interval: 1600; onTriggered: page.toast = "" }

    // ---- left: the text ----
    Item {
        id: left
        anchors { left: parent.left; top: parent.top; bottom: parent.bottom; right: actions.left
                  margins: 14; rightMargin: 12 }

        Row {
            id: header
            spacing: 10
            Rectangle {
                height: 30; width: kindLabel.width + 24; radius: 15
                color: "#1f3a2c"
                Text { id: kindLabel; anchors.centerIn: parent; text: page.kind; color: "#3ddc84"; font.pixelSize: 17; font.bold: true }
            }
            Text {
                anchors.verticalCenter: parent.verticalCenter
                text: page.text.length + (page.text.length == 1 ? " character" : " characters")
                color: "#7d8288"; font.pixelSize: 15
            }
        }

        Rectangle {
            anchors { top: header.bottom; topMargin: 10; left: parent.left; right: parent.right; bottom: parent.bottom }
            color: "#1b1c1f"; radius: 10
            border.width: 1; border.color: "#2c2e33"
            Flickable {
                id: flick
                anchors.fill: parent; anchors.margins: 12
                clip: true
                contentWidth: width; contentHeight: body.paintedHeight + 4
                flickableDirection: Flickable.VerticalFlick
                Column {
                    width: flick.width
                    spacing: 8
                    // Wi-Fi codes: the network and password, readable.
                    Column {
                        visible: page.kind == "Wi-Fi"
                        spacing: 4
                        Text { color: "#a0a4aa"; font.pixelSize: 15; text: "Network" }
                        Text { color: "#e3e5e8"; font.pixelSize: 22; text: page.wifiInfo.ssid || "" }
                        Text { color: "#a0a4aa"; font.pixelSize: 15; text: "Password" + (page.wifiInfo.type ? " (" + page.wifiInfo.type + ")" : "") }
                        Text { color: "#e3e5e8"; font.pixelSize: 22; text: page.wifiInfo.password || "(none)" }
                        Item { width: 1; height: 8 }
                    }
                    TextEdit {
                        id: body
                        width: flick.width
                        readOnly: true
                        selectByMouse: true
                        wrapMode: TextEdit.Wrap
                        color: "#e3e5e8"; selectionColor: "#2f7a52"
                        font.pixelSize: 20
                        text: page.text
                    }
                }
            }
        }
    }

    // ---- right: actions ----
    Flickable {
        id: actions
        width: 196
        anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 10 }
        contentHeight: actionColumn.height
        clip: true
        Column {
            id: actionColumn
            width: parent.width
            spacing: 12
            Repeater {
                model: page.linkList
                PillButton {
                    width: actionColumn.width
                    primary: true
                    text: page.linkList.length == 1 ? "Open link" : "Open " + (index + 1)
                    subtitle: modelData.label
                    onClicked: {
                        if (!qr.open(modelData.url)) page.say("Couldn't open it")
                        else page.say("Opening…")
                    }
                }
            }
            PillButton {
                width: actionColumn.width
                visible: page.kind == "Wi-Fi" && !!page.wifiInfo.password
                text: "Copy password"
                onClicked: { qr.copy(page.wifiInfo.password); page.say("Password copied") }
            }
            PillButton {
                width: actionColumn.width
                text: "Copy text"
                onClicked: { qr.copy(page.text); page.say("Copied") }
            }
            PillButton {
                width: actionColumn.width
                visible: page.fromHistory
                text: "Back"
                onClicked: page.back()
            }
            PillButton {
                width: actionColumn.width
                text: "Scan again"
                onClicked: page.scanAgain()
            }
        }
    }

    // ---- toast ----
    Rectangle {
        visible: page.toast != ""
        anchors.horizontalCenter: left.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: 26
        width: toastText.width + 36; height: 42; radius: 21
        color: "#e6303338"
        Text { id: toastText; anchors.centerIn: parent; text: page.toast; color: "white"; font.pixelSize: 18 }
    }
}
