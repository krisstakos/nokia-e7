import QtQuick 1.1
import com.nokia.symbian 1.1

PageStackWindow {
    id: window
    showStatusBar: true
    showToolBar: true
    initialPage: mainPage
    Component.onCompleted: controller.start()

    // =====================================================================
    // Main page: the PC and its games
    // =====================================================================
    Page {
        id: mainPage
        orientationLock: PageOrientation.LockLandscape

        tools: ToolBarLayout {
            ToolButton { iconSource: "toolbar-back"; onClicked: Qt.quit() }
            ToolButton { iconSource: "toolbar-search"; onClicked: window.pageStack.push(hostsPage) }
            ToolButton { text: "Log"; onClicked: logSheet.open() }
            ToolButton { iconSource: "toolbar-settings"; onClicked: window.pageStack.push(settingsPage) }
            ToolButton { iconSource: "toolbar-refresh"; enabled: !controller.busy && controller.host != ""; onClicked: controller.connectHost() }
        }

        Label {
            id: pcName
            anchors { left: parent.left; right: busy.left; top: parent.top; margins: 8 }
            text: controller.serverName != "" ? controller.serverName
                                              : (controller.host != "" ? controller.host : "No PC selected")
            font.pixelSize: 26
            font.bold: true
            elide: Text.ElideRight
        }
        BusyIndicator {
            id: busy
            anchors { right: parent.right; verticalCenter: pcName.verticalCenter; rightMargin: 8 }
            width: 26; height: 26
            running: controller.busy
            visible: controller.busy
        }
        Label {
            id: statusLabel
            anchors { left: parent.left; right: parent.right; top: pcName.bottom; margins: 8; topMargin: 2 }
            elide: Text.ElideRight
            text: controller.status
            color: platformStyle.colorNormalMid
            font.pixelSize: 16
        }

        Item {
            id: body
            anchors { left: parent.left; right: parent.right; top: statusLabel.bottom; bottom: parent.bottom; topMargin: 8 }

            // No PC yet
            Column {
                visible: controller.host == "" && !controller.busy
                anchors.centerIn: parent
                spacing: 12
                Label {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "Find your gaming PC to start"
                    font.pixelSize: 20
                }
                Button {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "Find PC"
                    onClicked: window.pageStack.push(hostsPage)
                }
            }

            // Found but not paired
            Button {
                visible: controller.host != "" && controller.online && !controller.paired
                         && controller.pin == "" && !controller.busy
                anchors.centerIn: parent
                text: "Pair with " + controller.serverName
                onClicked: controller.pair()
            }

            // Pairing PIN
            Column {
                visible: controller.pin != ""
                anchors.centerIn: parent
                spacing: 4
                Label { anchors.horizontalCenter: parent.horizontalCenter; text: "Enter this PIN in Sunshine"; font.pixelSize: 18 }
                Label { anchors.horizontalCenter: parent.horizontalCenter; text: controller.pin; font.pixelSize: 72; font.bold: true }
            }

            // PC not answering: Moonlight-style offline card with Wake-on-LAN
            Rectangle {
                visible: !controller.online && controller.host != "" && !controller.busy && controller.pin == ""
                z: 3
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                height: 56
                radius: 8
                color: "#e02b2f34"
                Label {
                    anchors { left: parent.left; leftMargin: 12; verticalCenter: parent.verticalCenter; right: offlineButtons.left }
                    text: (controller.serverName != "" ? controller.serverName : controller.host) + " is offline"
                    font.pixelSize: 20
                    font.bold: true
                    elide: Text.ElideRight
                }
                Row {
                    id: offlineButtons
                    anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                    spacing: 8
                    Button { visible: controller.canWake; text: "Wake PC"; onClicked: controller.wake() }
                    Button { text: "Retry"; onClicked: controller.connectHost() }
                }
            }

            // Game tiles
            ListView {
                id: tiles
                visible: controller.paired
                opacity: controller.online ? 1.0 : 0.35
                anchors.fill: parent
                anchors.leftMargin: 8
                orientation: ListView.Horizontal
                spacing: 12
                model: controller.appModel
                focus: visible
                highlightFollowsCurrentItem: true
                Keys.onReturnPressed: controller.launch(currentIndex)
                Keys.onEnterPressed: controller.launch(currentIndex)
                Keys.onSelectPressed: controller.launch(currentIndex)

                delegate: Item {
                    id: tile
                    property bool selected: ListView.isCurrentItem && tiles.activeFocus
                    width: 132
                    height: tiles.height

                    Rectangle {
                        id: card
                        width: 132
                        height: 176
                        radius: 6
                        color: "#2b2f34"
                        border.width: tile.selected ? 3 : 0
                        border.color: "#4aa3ff"
                        clip: true
                        scale: mouse.pressed ? 0.95 : 1.0
                        Behavior on scale { NumberAnimation { duration: 80 } }

                        Image {
                            id: art
                            anchors.fill: parent
                            anchors.margins: card.border.width
                            source: modelData.art
                            sourceSize.width: 132
                            sourceSize.height: 176
                            fillMode: Image.PreserveAspectCrop
                            asynchronous: true
                            smooth: true
                        }
                        Text {
                            visible: art.status != Image.Ready
                            anchors.fill: parent
                            anchors.margins: 8
                            text: modelData.title
                            color: "white"
                            font.pixelSize: 18
                            font.bold: true
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        Rectangle {
                            visible: modelData.running
                            anchors { left: parent.left; top: parent.top; margins: 6 }
                            width: runText.width + 12; height: 22; radius: 4
                            color: "#2e9e44"
                            Text { id: runText; anchors.centerIn: parent; text: "Running"; color: "white"; font.pixelSize: 13; font.bold: true }
                        }
                    }
                    Label {
                        anchors { top: card.bottom; topMargin: 4; left: parent.left; right: parent.right }
                        text: modelData.title
                        elide: Text.ElideRight
                        horizontalAlignment: Text.AlignHCenter
                        font.pixelSize: 15
                    }
                    MouseArea {
                        id: mouse
                        anchors.fill: card
                        enabled: !controller.busy
                        onClicked: { tiles.currentIndex = index; controller.launch(index) }
                        onPressAndHold: {
                            tiles.currentIndex = index
                            tileMenu.appIndex = index
                            tileMenu.running = modelData.running
                            tileMenu.open()
                        }
                    }
                }
            }
        }
    }

    // =====================================================================
    // Find PC: network search + manual address
    // =====================================================================
    Page {
        id: hostsPage
        orientationLock: PageOrientation.LockLandscape
        onStatusChanged: if (status == PageStatus.Activating && !controller.busy && controller.discovered.length == 0) controller.discover()

        tools: ToolBarLayout {
            ToolButton { iconSource: "toolbar-back"; onClicked: window.pageStack.pop() }
            ToolButton { iconSource: "toolbar-refresh"; enabled: !controller.busy; onClicked: controller.discover() }
        }

        Flickable {
            anchors.fill: parent
            anchors.margins: 8
            contentHeight: hostsCol.height
            clip: true

            Column {
                id: hostsCol
                width: parent.width
                spacing: 8

                Row {
                    spacing: 10
                    Label { text: "PCs on this network"; font.pixelSize: 22; font.bold: true }
                    BusyIndicator { width: 24; height: 24; running: controller.searching; visible: controller.searching }
                }
                Label {
                    visible: !controller.searching && controller.discovered.length == 0
                    width: parent.width
                    wrapMode: Text.Wrap
                    text: "None found. Is Sunshine running on the PC, and is the phone on the same Wi-Fi?"
                    color: platformStyle.colorNormalMid
                    font.pixelSize: 16
                }
                Repeater {
                    model: controller.discovered
                    delegate: Button {
                        width: hostsCol.width
                        text: modelData
                        enabled: !controller.busy
                        onClicked: { controller.useDiscovered(index); window.pageStack.pop() }
                    }
                }

                Item { width: 1; height: 8 }
                Label { text: "Or enter its address"; font.pixelSize: 18; font.bold: true }
                Row {
                    width: parent.width
                    spacing: 8
                    TextField {
                        id: hostField
                        width: parent.width - connectBtn.width - 8
                        placeholderText: "e.g. 192.168.1.20"
                        text: controller.host
                        inputMethodHints: Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase
                    }
                    Button {
                        id: connectBtn
                        text: "Connect"
                        enabled: !controller.busy && hostField.text != ""
                        onClicked: {
                            controller.host = hostField.text
                            controller.connectHost()
                            window.pageStack.pop()
                        }
                    }
                }
            }
        }
    }

    // =====================================================================
    // Settings: stream and touch controls
    // =====================================================================
    Page {
        id: settingsPage
        orientationLock: PageOrientation.LockLandscape

        tools: ToolBarLayout {
            ToolButton { iconSource: "toolbar-back"; onClicked: window.pageStack.pop() }
        }

        Flickable {
            anchors.fill: parent
            anchors.margins: 8
            contentHeight: settingsCol.height
            clip: true

            Column {
                id: settingsCol
                width: parent.width
                spacing: 10

                Label { text: "Stream"; font.pixelSize: 22; font.bold: true }
                Grid {
                    columns: 2
                    spacing: 10
                    Label { width: 110; height: 44; verticalAlignment: Text.AlignVCenter; text: "Resolution"; font.pixelSize: 17 }
                    ButtonRow {
                        width: 300
                        Button { text: "640x360"; checked: controller.resolution == "640x360"; onClicked: controller.resolution = text }
                        Button { text: "1280x720"; checked: controller.resolution == "1280x720"; onClicked: controller.resolution = text }
                    }
                    Label { width: 110; height: 44; verticalAlignment: Text.AlignVCenter; text: "Frame rate"; font.pixelSize: 17 }
                    ButtonRow {
                        width: 300
                        Button { text: "30 fps"; checked: controller.fps == 30; onClicked: controller.fps = 30 }
                        Button { text: "60 fps"; checked: controller.fps == 60; onClicked: controller.fps = 60 }
                    }
                    Label { width: 110; height: 44; verticalAlignment: Text.AlignVCenter; text: "Bitrate"; font.pixelSize: 17 }
                    ButtonRow {
                        width: 300
                        Button { text: "2 Mbps"; checked: controller.bitrate == 2000; onClicked: controller.bitrate = 2000 }
                        Button { text: "4 Mbps"; checked: controller.bitrate == 4000; onClicked: controller.bitrate = 4000 }
                        Button { text: "8 Mbps"; checked: controller.bitrate == 8000; onClicked: controller.bitrate = 8000 }
                    }
                }

                Item { width: 1; height: 4 }
                Label { text: "Sound and vibration"; font.pixelSize: 22; font.bold: true }
                Grid {
                    columns: 2
                    spacing: 10
                    Label { width: 110; height: 44; verticalAlignment: Text.AlignVCenter; text: "Volume"; font.pixelSize: 17 }
                    Row {
                        spacing: 8
                        Button { text: "\u2212"; width: 56; onClicked: controller.volume = Math.max(0, controller.volume - 10) }
                        Label { anchors.verticalCenter: parent.verticalCenter; width: 56; horizontalAlignment: Text.AlignHCenter; text: controller.volume + "%"; font.pixelSize: 17 }
                        Button { text: "+"; width: 56; onClicked: controller.volume = Math.min(100, controller.volume + 10) }
                    }
                    Label { width: 110; height: 44; verticalAlignment: Text.AlignVCenter; text: "Vibration"; font.pixelSize: 17 }
                    ButtonRow {
                        width: 300
                        Button { text: "On"; checked: controller.rumbleEnabled; onClicked: controller.rumbleEnabled = true }
                        Button { text: "Off"; checked: !controller.rumbleEnabled; onClicked: controller.rumbleEnabled = false }
                    }
                }
                Label {
                    width: parent.width
                    wrapMode: Text.Wrap
                    text: "The phone's volume keys also work during a stream. Vibration follows the game's rumble."
                    color: platformStyle.colorNormalMid
                    font.pixelSize: 15
                }

                Item { width: 1; height: 4 }
                Label { text: "Touch controls"; font.pixelSize: 22; font.bold: true }
                Grid {
                    columns: 2
                    spacing: 10
                    Label { width: 110; height: 44; verticalAlignment: Text.AlignVCenter; text: "Touch"; font.pixelSize: 17 }
                    ButtonRow {
                        width: 300
                        Button { text: "Gamepad"; checked: controller.padEnabled; onClicked: controller.padEnabled = true }
                        Button { text: "Mouse"; checked: !controller.padEnabled; onClicked: controller.padEnabled = false }
                    }
                    Label { width: 110; height: 44; verticalAlignment: Text.AlignVCenter; text: "Opacity"; font.pixelSize: 17 }
                    Row {
                        spacing: 8
                        Button { text: "−"; width: 56; onClicked: controller.padOpacity = Math.max(10, controller.padOpacity - 10) }
                        Label { anchors.verticalCenter: parent.verticalCenter; width: 56; horizontalAlignment: Text.AlignHCenter; text: controller.padOpacity + "%"; font.pixelSize: 17 }
                        Button { text: "+"; width: 56; onClicked: controller.padOpacity = Math.min(100, controller.padOpacity + 10) }
                    }
                    Label { width: 110; height: 44; verticalAlignment: Text.AlignVCenter; text: "Layout"; font.pixelSize: 17 }
                    Button { width: 300; text: "Edit layout"; onClicked: controller.editControls() }
                }
            }
        }
    }

    // =====================================================================
    // Shared dialogs and overlays
    // =====================================================================
    ContextMenu {
        id: tileMenu
        property int appIndex: -1
        property bool running: false
        MenuLayout {
            MenuItem {
                text: tileMenu.running ? "Resume" : "Start"
                onClicked: controller.launch(tileMenu.appIndex)
            }
            MenuItem {
                visible: tileMenu.running
                text: "Quit game"
                onClicked: quitDialog.open()
            }
        }
    }

    QueryDialog {
        id: quitDialog
        titleText: "Quit " + controller.runningTitle() + "?"
        message: "It will be closed on " + controller.serverName + ". Unsaved progress will be lost."
        acceptButtonText: "Quit"
        rejectButtonText: "Cancel"
        onAccepted: controller.quitApp()
    }

    // Tapped a game while another one runs on the PC (same as Moonlight)
    QueryDialog {
        id: switchDialog
        property int appIndex: -1
        acceptButtonText: "Quit and start"
        rejectButtonText: "Cancel"
        onAccepted: controller.quitAndLaunch(appIndex)
    }

    QueryDialog {
        id: errorDialog
        acceptButtonText: "OK"
    }

    Connections {
        target: controller
        onConfirmQuitAndLaunch: {
            switchDialog.appIndex = index
            switchDialog.titleText = "Quit " + runningTitle + "?"
            switchDialog.message = runningTitle + " is running on " + controller.serverName
                    + ". Quit it and start " + newTitle + "? Unsaved progress will be lost."
            switchDialog.open()
        }
        onErrorDialog: {
            errorDialog.titleText = title
            errorDialog.message = text
            errorDialog.open()
        }
    }

    // Log overlay (toolbar "Log" toggles it)
    Rectangle {
        id: logSheet
        anchors.fill: parent
        color: "#e0000000"
        visible: false
        z: 10
        function open() { visible = !visible }
        MouseArea { anchors.fill: parent; onClicked: logSheet.visible = false }
        Flickable {
            anchors.fill: parent
            anchors.margins: 6
            contentHeight: logLabel.paintedHeight
            clip: true
            onContentHeightChanged: contentY = Math.max(0, contentHeight - height)
            Text {
                id: logLabel
                width: parent.width
                wrapMode: Text.WrapAnywhere
                font.pixelSize: 13
                color: "white"
                text: controller.logText
            }
        }
    }
}
