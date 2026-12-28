import QtQuick 1.1
import "T.js" as T

// Send tab: pick what to send, then tap a nearby device.
Flickable {
    id: page
    property bool landscape: width > height
    contentHeight: col.height + 24
    clip: true
    flickableDirection: Flickable.VerticalFlick

    Column {
        id: col
        x: 14; width: page.width - 28
        spacing: 12
        Item { width: 1; height: 2 }

        SectionTitle { text: "Selection" }
        Row {
            id: pickRow
            spacing: 10
            property real w: (col.width - 2 * spacing) / 3
            Repeater {
                model: [["file", "File", "file"], ["image", "Photo", "photo"], ["text", "Text", "text"]]
                Rectangle {
                    width: pickRow.w; height: page.landscape ? 64 : 78; radius: 14
                    color: ma.pressed ? T.surface2 : T.surface
                    Behavior on color { ColorAnimation { duration: 120 } }
                    Column {
                        anchors.centerIn: parent; spacing: 6
                        Glyph { anchors.horizontalCenter: parent.horizontalCenter; name: modelData[0]; size: 24 }
                        Text { anchors.horizontalCenter: parent.horizontalCenter; text: modelData[1]; color: T.text; font.pixelSize: 14 }
                    }
                    MouseArea { id: ma; anchors.fill: parent; onClicked: app.pick(modelData[2]) }
                }
            }
        }

        // what's selected
        Rectangle {
            visible: app.selCount > 0
            width: col.width; height: selCol.height + 20; radius: 14; color: T.surface
            Column {
                id: selCol
                x: 14; y: 10; width: parent.width - 28
                spacing: 8
                Item {
                    width: parent.width; height: 22
                    Text { anchors.verticalCenter: parent.verticalCenter; color: T.text; font.pixelSize: 15; font.bold: true
                           text: app.selCount + (app.selCount === 1 ? " item" : " items") + "  ·  " + T.size(app.selSize) }
                    Text { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                           text: "Clear"; color: T.accent; font.pixelSize: 13; font.bold: true
                           MouseArea { anchors.fill: parent; anchors.margins: -10; onClicked: app.clearSelection() } }
                }
                Flow {
                    width: parent.width; spacing: 6
                    Repeater {
                        model: app.selection
                        Rectangle {
                            height: 30; radius: 15; color: T.surface2
                            width: Math.min(selCol.width, chipMeasure.paintedWidth + 62)
                            Text { id: chipMeasure; visible: false; text: modelData.name; font.pixelSize: 13 }
                            Glyph { x: 8; anchors.verticalCenter: parent.verticalCenter; name: T.kindIcon(modelData.kind); size: 16 }
                            Text { id: chipText; x: 30; anchors.verticalCenter: parent.verticalCenter
                                   width: parent.width - 58; elide: Text.ElideMiddle
                                   text: modelData.name; color: T.text; font.pixelSize: 13 }
                            Glyph { anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                                   name: "close"; size: 14; opacity: 0.7 }
                            MouseArea { anchors { right: parent.right; top: parent.top; bottom: parent.bottom }
                                        width: 34; onClicked: app.unselect(index) }
                        }
                    }
                    Rectangle {
                        visible: app.selText !== ""
                        height: 30; radius: 15; color: T.surface2
                        width: Math.min(selCol.width, msgMeasure.paintedWidth + 62)
                        Text { id: msgMeasure; visible: false; text: app.selText.replace(/\n/g, " "); font.pixelSize: 13 }
                        Glyph { x: 8; anchors.verticalCenter: parent.verticalCenter; name: "text"; size: 16 }
                        Text { id: msgText; x: 30; anchors.verticalCenter: parent.verticalCenter
                               width: parent.width - 58; elide: Text.ElideRight
                               text: app.selText.replace(/\n/g, " "); color: T.text; font.pixelSize: 13 }
                        Glyph { anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                               name: "close"; size: 14; opacity: 0.7 }
                        MouseArea { anchors.fill: parent; onClicked: app.selText = "" }
                    }
                }
            }
        }

        // nearby devices
        Item {
            width: col.width; height: 40
            SectionTitle { anchors.verticalCenter: parent.verticalCenter; text: "Nearby devices" }
            Row {
                anchors { right: parent.right; rightMargin: -8; verticalCenter: parent.verticalCenter }
                IconButton { icon: "plus"; onClicked: app.askAddress() }
                IconButton { icon: "radar"; busy: ls.scanning; onClicked: ls.scan() }
                IconButton { icon: "refresh"; onClicked: ls.refresh() }
            }
        }
        Column {
            visible: ls.scanning
            width: col.width; spacing: 4
            ProgressBar { width: parent.width; value: ls.scanProgress / 100 }
            Text { text: "Scanning the network... " + ls.scanProgress + "%"; color: T.sub; font.pixelSize: 12 }
        }
        Repeater {
            model: ls.devices
            Rectangle {
                width: col.width; height: 72; radius: 14
                color: devMa.pressed ? T.surface2 : T.surface
                Behavior on color { ColorAnimation { duration: 120 } }
                Rectangle { x: 12; anchors.verticalCenter: parent.verticalCenter; width: 48; height: 48; radius: 24; color: T.accent2
                            Glyph { anchors.centerIn: parent; name: T.deviceIcon(modelData.deviceType); size: 24 } }
                Column {
                    x: 72; width: parent.width - 120; anchors.verticalCenter: parent.verticalCenter; spacing: 2
                    Text { width: parent.width; elide: Text.ElideRight; text: modelData.alias; color: T.text; font.pixelSize: 17; font.bold: true }
                    Row {
                        spacing: 6
                        Rectangle { height: 20; width: modelTag.paintedWidth + 14; radius: 6; color: T.surface2
                                    visible: modelData.deviceModel !== ""
                                    Text { id: modelTag; anchors.centerIn: parent; text: modelData.deviceModel; color: T.sub; font.pixelSize: 11 } }
                        Rectangle { height: 20; width: ipTag.paintedWidth + 14; radius: 6; color: T.surface2
                                    Text { id: ipTag; anchors.centerIn: parent; text: "#" + modelData.ip.split(".")[3]; color: T.sub; font.pixelSize: 11 } }
                    }
                }
                Glyph { anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                       name: "send"; size: 22; opacity: app.selCount > 0 ? 1 : 0.25 }
                MouseArea { id: devMa; anchors.fill: parent; onClicked: app.sendTo(modelData) }
            }
        }
        Column {
            visible: ls.devices.length === 0
            width: col.width; spacing: 12
            Text {
                width: parent.width; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 14
                text: !ls.online ? "Not connected to Wi-Fi."
                      : ls.scanning ? "Looking for LocalSend devices..."
                      : "No devices found yet. Open LocalSend on the other device and keep it on the same Wi-Fi, or scan the network."
            }
            PrimaryButton {
                visible: ls.online && !ls.scanning
                secondary: true; icon: "radar"; text: "Scan network"
                onClicked: ls.scan()
            }
        }
    }
}
