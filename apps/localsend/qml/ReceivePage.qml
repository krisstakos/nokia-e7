import QtQuick 1.1
import "T.js" as T

// Receive tab: who we are on the network, Quick Save, and what came in.
Rectangle {
    id: page
    color: T.bg
    property bool landscape: app.landscape

    // ---- identity: pulsing logo, alias, address -------------------------------------------
    Item {
        id: hero
        x: 0; y: 0
        width: page.landscape ? page.width * 0.46 : page.width
        height: page.landscape ? page.height : 300

        Item {
            id: logo
            width: 150; height: 150
            anchors.horizontalCenter: parent.horizontalCenter
            y: page.landscape ? (parent.height - 290) / 2 : 22
            Repeater {
                model: 2
                Rectangle {
                    id: ring
                    anchors.centerIn: parent
                    width: 96; height: 96; radius: width / 2
                    color: "transparent"; border.width: 2; border.color: T.accent
                    opacity: 0
                    SequentialAnimation {
                        running: page.visible && ls.online && Qt.application.active
                        loops: Animation.Infinite
                        PauseAnimation { duration: index * 1300 }
                        ParallelAnimation {
                            NumberAnimation { target: ring; property: "width"; from: 96; to: 150; duration: 2600 }
                            NumberAnimation { target: ring; property: "height"; from: 96; to: 150; duration: 2600 }
                            NumberAnimation { target: ring; property: "opacity"; from: 0.7; to: 0; duration: 2600 }
                        }
                        PauseAnimation { duration: (1 - index) * 1300 }
                    }
                }
            }
            Image { anchors.centerIn: parent; source: "../icons/logo.svg"; width: 108; height: 108
                    sourceSize.width: 108; sourceSize.height: 108; smooth: true
                    opacity: ls.online ? 1 : 0.45 }
        }
        Text {
            id: aliasText
            anchors { top: logo.bottom; topMargin: 8; horizontalCenter: parent.horizontalCenter }
            width: parent.width - 32; horizontalAlignment: Text.AlignHCenter; elide: Text.ElideRight
            text: ls.alias; color: T.text; font.pixelSize: 26; font.bold: true
        }
        Text {
            id: addr
            anchors { top: aliasText.bottom; topMargin: 4; horizontalCenter: parent.horizontalCenter }
            width: parent.width - 32; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
            text: ls.online ? (ls.ip ? ls.ip + "  ·  " + ls.deviceModel : ls.deviceModel)
                            : (ls.networkError || "Offline")
            color: ls.online ? T.sub : T.danger; font.pixelSize: 14
        }
        PrimaryButton {
            visible: !ls.online
            anchors { top: addr.bottom; topMargin: 10; horizontalCenter: parent.horizontalCenter }
            secondary: true; icon: "wifi"; text: "Connect"
            onClicked: ls.refresh()
        }
        // Quick save
        Rectangle {
            visible: ls.online
            anchors { top: addr.bottom; topMargin: 16; horizontalCenter: parent.horizontalCenter }
            width: Math.min(parent.width - 32, 300); height: 52; radius: 14; color: T.surface
            Glyph { x: 14; anchors.verticalCenter: parent.verticalCenter; name: "bolt"; size: 20; opacity: ls.quickSave ? 1 : 0.5 }
            Column {
                x: 44; anchors.verticalCenter: parent.verticalCenter
                Text { text: "Quick save"; color: T.text; font.pixelSize: 15; font.bold: true }
                Text { text: ls.quickSave ? "Accepting everything" : "Ask before receiving"; color: T.sub; font.pixelSize: 12 }
            }
            Toggle { anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                     checked: ls.quickSave; onToggled: ls.quickSave = value }
        }
    }

    // ---- history ----------------------------------------------------------------------------
    Item {
        id: histBox
        x: page.landscape ? hero.width : 0
        y: page.landscape ? 0 : hero.height
        width: page.width - x
        height: page.height - y

        SectionTitle { id: histTitle; x: 18; y: 12; text: "Received" }
        Text { anchors { right: parent.right; rightMargin: 18; verticalCenter: histTitle.verticalCenter }
               visible: ls.history.length > 0; text: "Clear"; color: T.accent; font.pixelSize: 13; font.bold: true
               MouseArea { anchors.fill: parent; anchors.margins: -10; onClicked: ls.clearHistory() } }

        ListView {
            id: list
            anchors { top: histTitle.bottom; topMargin: 6; left: parent.left; right: parent.right; bottom: parent.bottom }
            clip: true
            model: ls.history
            delegate: Item {
                width: list.width; height: 60
                property bool isText: modelData.kind === "text"
                Rectangle { anchors.fill: parent; color: "white"; opacity: rowMa.pressed ? 0.06 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } } }
                Rectangle { x: 16; anchors.verticalCenter: parent.verticalCenter; width: 40; height: 40; radius: 10; color: T.surface2
                            Glyph { anchors.centerIn: parent; name: isText ? "text" : T.kindIcon(T.kindOfMime(modelData.mime)); size: 20 } }
                Column {
                    x: 68; width: parent.width - 84; anchors.verticalCenter: parent.verticalCenter
                    Text { width: parent.width; elide: Text.ElideRight; color: T.text; font.pixelSize: 15
                           text: isText ? modelData.text.replace(/\n/g, " ") : modelData.name; maximumLineCount: 1 }
                    Text { width: parent.width; elide: Text.ElideRight; color: T.sub; font.pixelSize: 12
                           text: (isText ? "Message" : T.size(modelData.size)) + "  ·  " + modelData.from + "  ·  " + T.when(modelData.time) }
                }
                MouseArea { id: rowMa; anchors.fill: parent
                            onClicked: isText ? app.showMessage(modelData.from, modelData.text) : ls.openFile(modelData.path)
                            onPressAndHold: app.historyMenu(index, modelData) }
            }
            Text {
                visible: ls.history.length === 0
                anchors { top: parent.top; topMargin: 20; horizontalCenter: parent.horizontalCenter }
                width: parent.width - 48; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                color: T.sub; font.pixelSize: 14
                text: "Open LocalSend on your phone or computer: this E7 shows up there as “" + ls.alias + "”."
            }
        }
    }
}
