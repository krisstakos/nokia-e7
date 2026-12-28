import QtQuick 1.1
import "T.js" as T

Flickable {
    id: page
    contentHeight: col.height + 24
    clip: true
    flickableDirection: Flickable.VerticalFlick

    function saveTargets() {
        var out = [], r = files.roots()
        for (var i = 0; i < r.length; i++) {
            if (r[i].icon !== "drive" || r[i].path === "/") continue
            var base = r[i].path
            out.push({ name: r[i].name, path: (base.charAt(base.length - 1) === "/" ? base : base + "/") + "LocalSend" })
        }
        return out
    }

    Column {
        id: col
        x: 14; width: page.width - 28
        spacing: 10
        Item { width: 1; height: 4 }

        SectionTitle { text: "This device" }
        Rectangle {
            width: col.width; height: 64; radius: 14; color: T.surface
            Column {
                x: 14; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 120
                Text { text: "Device name"; color: T.sub; font.pixelSize: 12 }
                Text { width: parent.width; elide: Text.ElideRight; text: ls.alias; color: T.text; font.pixelSize: 17; font.bold: true }
            }
            Row {
                anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter }
                IconButton { icon: "refresh"; onClicked: ls.alias = ls.randomAlias() }
                IconButton { icon: "edit"; onClicked: app.askAlias() }
            }
        }

        SectionTitle { text: "Receive" }
        Rectangle {
            width: col.width; height: 60; radius: 14; color: T.surface
            Column {
                x: 14; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 90
                Text { text: "Quick save"; color: T.text; font.pixelSize: 15 }
                Text { width: parent.width; wrapMode: Text.WordWrap; text: "Accept files without asking"; color: T.sub; font.pixelSize: 12 }
            }
            Toggle { anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
                     checked: ls.quickSave; onToggled: ls.quickSave = value }
        }
        Rectangle {
            width: col.width; height: saveCol.height + 20; radius: 14; color: T.surface
            Column {
                id: saveCol
                x: 14; y: 10; width: parent.width - 28; spacing: 2
                Text { text: "Save to"; color: T.text; font.pixelSize: 15 }
                Text { width: parent.width; elide: Text.ElideMiddle; text: files.nativePath(ls.saveDir); color: T.sub; font.pixelSize: 12 }
                Item { width: 1; height: 6 }
                Repeater {
                    model: page.saveTargets()
                    Item {
                        width: saveCol.width; height: 40
                        Rectangle { width: 20; height: 20; radius: 10; anchors.verticalCenter: parent.verticalCenter
                                    color: "transparent"; border.width: 2; border.color: ls.saveDir === modelData.path ? T.accent : T.sub
                                    Rectangle { anchors.centerIn: parent; width: 10; height: 10; radius: 5; color: T.accent
                                                visible: ls.saveDir === modelData.path } }
                        Text { x: 32; anchors.verticalCenter: parent.verticalCenter; text: modelData.name; color: T.text; font.pixelSize: 14 }
                        MouseArea { anchors.fill: parent; onClicked: ls.saveDir = modelData.path }
                    }
                }
            }
        }

        SectionTitle { text: "Network" }
        Rectangle {
            width: col.width; height: Math.max(60, httpLabel.height + 24); radius: 14; color: T.surface
            Column {
                id: httpLabel
                x: 14; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 90
                Text { text: "HTTP-only sending"; color: T.text; font.pixelSize: 15 }
                Text {
                    width: parent.width; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 12
                    text: "Sends without encryption. Turn off Encryption on the receiving device too."
                }
            }
            Toggle { anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
                     checked: ls.httpOnly; onToggled: ls.httpOnly = value }
        }
        Rectangle {
            width: col.width; height: netCol.height + 20; radius: 14; color: T.surface
            Column {
                id: netCol
                x: 14; y: 10; width: parent.width - 28; spacing: 6
                Repeater {
                    model: [["Status", ls.online ? "Online" : (ls.networkError || "Offline")],
                            ["IP address", ls.ip || "-"], ["Port", "" + ls.port], ["Protocol", ls.httpOnly ? "HTTP" : "HTTP (receiving), HTTP/HTTPS (sending)"],
                            ["Discovery", "Multicast announce + subnet scan"]]
                    Item {
                        width: netCol.width; height: Math.max(20, v.paintedHeight)
                        Text { text: modelData[0]; color: T.sub; font.pixelSize: 13 }
                        Text { id: v; anchors.right: parent.right; width: parent.width - 110; horizontalAlignment: Text.AlignRight
                               wrapMode: Text.WordWrap; text: modelData[1]; color: T.text; font.pixelSize: 13 }
                    }
                }
                Item { width: 1; height: 4 }
                PrimaryButton { secondary: true; icon: "wifi"; text: "Reconnect"; onClicked: ls.refresh() }
            }
        }

        SectionTitle { text: "About" }
        Text {
            width: col.width; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 13
            text: "Speaks the LocalSend v2 protocol, so it works with the official LocalSend apps on Android, iOS, Windows, macOS and Linux. No internet or account needed: everything stays on your Wi-Fi."
        }
    }
}
