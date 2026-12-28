import QtQuick 1.1
import "T.js" as T

// Saved hosts, quick connect and the connections that are open.
Item {
    id: page
    property int columns: width > 520 ? 2 : 1
    function focusQuick() { quick.forceActiveFocus() }
    function go() {
        if (!quick.text.replace(/\s/g, "")) return
        if (ssh.quickConnect(quick.text)) { quick.text = ""; quick.closeSoftwareInputPanel(); quick.focus = false }
        else app.toast("Use user@host or user@host:port")
    }

    // ---- header -------------------------------------------------------------------------------
    Item {
        id: header
        width: parent.width; height: 58
        Image { x: 16; anchors.verticalCenter: parent.verticalCenter; source: "../appicon.svg"
                width: 34; height: 34; sourceSize.width: 34; sourceSize.height: 34; smooth: true }
        Column {
            x: 60; anchors.verticalCenter: parent.verticalCenter
            Text { text: "E7 SSH"; color: T.text; font.pixelSize: 20; font.bold: true }
            Text { text: ssh.sessions.length ? ssh.sessions.length + (ssh.sessions.length === 1 ? " connection open" : " connections open")
                                             : "Secure shell, four at a time"
                   color: T.sub; font.pixelSize: 12 }
        }
        Row {
            anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
            spacing: 2
            IconButton { icon: "key"; onClicked: keySheet.open = true }
            IconButton { icon: "help"; onClicked: help.open = true }
            Rectangle {
                visible: ssh.sessions.length > 0
                anchors.verticalCenter: parent.verticalCenter
                width: backRow.width + 24; height: 36; radius: 18
                color: backMa.pressed ? T.accent2 : T.accent
                Behavior on color { ColorAnimation { duration: 120 } }
                Row { id: backRow; anchors.centerIn: parent; spacing: 6
                      Glyph { name: "terminal"; size: 18; anchors.verticalCenter: parent.verticalCenter }
                      Text { text: "Terminals"; color: T.onAccent; font.pixelSize: 14; font.bold: true; anchors.verticalCenter: parent.verticalCenter } }
                MouseArea { id: backMa; anchors.fill: parent; onClicked: ssh.page = "workspace" }
            }
        }
    }

    // ---- quick connect ------------------------------------------------------------------------
    Rectangle {
        id: quickBox
        anchors { top: header.bottom; left: parent.left; right: parent.right; leftMargin: 16; rightMargin: 16 }
        height: 46; radius: 23; color: T.surface
        border.width: 2; border.color: quick.activeFocus ? T.accent : T.surface
        Text { x: 18; anchors.verticalCenter: parent.verticalCenter; text: "ssh"; color: T.accent; font.pixelSize: 15; font.bold: true }
        TextInput {
            id: quick
            anchors { left: parent.left; leftMargin: 54; right: goBtn.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
            color: T.text; font.pixelSize: 16
            inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | Qt.ImhUrlCharactersOnly
            onAccepted: page.go()
        }
        Text { anchors.fill: quick; visible: quick.text === "" && !quick.activeFocus; text: "user@host:port"; color: T.sub; font.pixelSize: 16 }
        Rectangle {
            id: goBtn
            anchors { right: parent.right; rightMargin: 5; verticalCenter: parent.verticalCenter }
            width: 36; height: 36; radius: 18; color: goMa.pressed ? T.accent2 : T.accent
            Behavior on color { ColorAnimation { duration: 120 } }
            opacity: quick.text.length ? 1 : 0.45
            Glyph { anchors.centerIn: parent; name: "chevron"; size: 18 }
            MouseArea { id: goMa; anchors.fill: parent; onClicked: page.go() }
        }
        MouseArea { anchors { fill: parent; rightMargin: 46 } onClicked: quick.forceActiveFocus() ; z: -1 }
    }

    // ---- lists --------------------------------------------------------------------------------
    Flickable {
        id: flick
        anchors { top: quickBox.bottom; topMargin: 6; left: parent.left; right: parent.right; bottom: parent.bottom }
        contentHeight: col.height + 24
        clip: true
        Column {
            id: col
            x: 16; width: flick.width - 32
            spacing: 8

            // open connections
            Text { visible: ssh.sessions.length > 0; text: "OPEN"; color: T.sub; font.pixelSize: 11; font.bold: true; font.letterSpacing: 1.2 }
            Flow {
                visible: ssh.sessions.length > 0
                width: parent.width; spacing: 8
                Repeater {
                    model: ssh.sessions
                    Rectangle {
                        property variant s: modelData
                        property int slot: ssh.slotOf(s)
                        width: chipRow.width + 26; height: 34; radius: 17
                        color: chipMa.pressed ? T.line : T.surface2
                        Behavior on color { ColorAnimation { duration: 120 } }
                        Row {
                            id: chipRow
                            anchors.centerIn: parent; spacing: 7
                            Rectangle { width: 8; height: 8; radius: 4; color: T.statusColor(s.status); anchors.verticalCenter: parent.verticalCenter }
                            Text { text: s.user + "@" + s.name; color: T.text; font.pixelSize: 13; anchors.verticalCenter: parent.verticalCenter }
                            Rectangle {
                                visible: slot >= 0; anchors.verticalCenter: parent.verticalCenter
                                width: 18; height: 18; radius: 5; color: T.bg
                                Text { anchors.centerIn: parent; text: slot >= 0 ? T.quadrantKeys[slot] : ""; color: T.accent; font.pixelSize: 10; font.bold: true }
                            }
                        }
                        MouseArea { id: chipMa; anchors.fill: parent; onClicked: ssh.show(s) }
                    }
                }
            }

            Item { width: 1; height: 2; visible: ssh.sessions.length > 0 }
            Item {
                width: parent.width; height: 20
                Text { text: "HOSTS"; color: T.sub; font.pixelSize: 11; font.bold: true; font.letterSpacing: 1.2; anchors.bottom: parent.bottom }
            }

            Grid {
                id: hostGrid
                width: parent.width
                columns: page.columns
                spacing: 8
                property real cellW: (width - (columns - 1) * spacing) / columns
                Repeater {
                    model: ssh.hosts
                    Rectangle {
                        width: hostGrid.cellW; height: 62; radius: 14
                        color: hostMa.pressed ? T.surface2 : T.surface
                        Behavior on color { ColorAnimation { duration: 120 } }
                        Rectangle {
                            x: 12; anchors.verticalCenter: parent.verticalCenter
                            width: 38; height: 38; radius: 11; color: T.hue(modelData.name || modelData.host)
                            Text { anchors.centerIn: parent; text: T.initials(modelData.name || modelData.host); color: T.onAccent; font.pixelSize: 18; font.bold: true }
                        }
                        Column {
                            x: 62; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 62 - 48
                            Text { width: parent.width; elide: Text.ElideRight; text: modelData.name || modelData.host; color: T.text; font.pixelSize: 16; font.bold: true }
                            Text { width: parent.width; elide: Text.ElideMiddle; color: T.sub; font.pixelSize: 12
                                   text: (modelData.user ? modelData.user + "@" : "") + modelData.host + (modelData.port && modelData.port != 22 ? ":" + modelData.port : "") }
                        }
                        MouseArea { id: hostMa; anchors.fill: parent; onClicked: ssh.connectHost(index); onPressAndHold: app.editHost(index) }
                        IconButton { anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter }
                                     icon: "edit"; size: 18; onClicked: app.editHost(index) }
                    }
                }
                // add a host
                Rectangle {
                    width: hostGrid.cellW; height: 62; radius: 14
                    color: addMa.pressed ? T.surface : "transparent"
                    Behavior on color { ColorAnimation { duration: 120 } }
                    border.width: 2; border.color: T.line
                    Row {
                        anchors.centerIn: parent; spacing: 8
                        Glyph { name: "plus"; size: 20; anchors.verticalCenter: parent.verticalCenter; opacity: 0.8 }
                        Text { text: "Add host"; color: T.sub; font.pixelSize: 15; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                    }
                    MouseArea { id: addMa; anchors.fill: parent; onClicked: app.editHost(-1) }
                }
            }

            Text {
                width: parent.width;
                wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 12
                text: "Tip: with the keyboard open, Ctrl+Shift+Q / W / A / S puts a connection in that corner of the screen. Ctrl+Shift+? lists every shortcut."
            }
        }
    }
}
