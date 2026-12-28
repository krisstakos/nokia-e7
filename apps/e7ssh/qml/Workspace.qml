import QtQuick 1.1
import "T.js" as T

// The terminals: one full screen, or four quadrants (ssh.grid).
Item {
    id: ws
    property variant cur: ssh.current

    property bool commandMode: !!(cur && cur.commandMode)
    property bool inputAvailable: !!(cur && cur.prompt === "")

    function takeFocus() {
        if (inputAvailable && commandInput && termInput) {
            if (commandMode) commandInput.forceActiveFocus()
            else termInput.forceActiveFocus()
        }
    }
    function softKeyboard() {
        takeFocus()
        if (commandInput.activeFocus) commandInput.openSoftwareInputPanel()
        else if (termInput.activeFocus) termInput.openSoftwareInputPanel()
    }
    function syncDraft() {
        var draft = cur ? cur.commandDraft : ""
        if (commandInput && commandInput.text !== draft) {
            commandInput.text = draft
            commandInput.cursorPosition = draft.length
        }
    }
    function submit() {
        if (!inputAvailable || commandInput.inputMethodComposing) return
        if (cur.status === "closed") cur.reconnect()
        else if (cur.status === "ready" && !cur.submitCommand())
            app.toast("Command kept. Send again when the connection is ready.")
    }
    function paneMenu(i) { ssh.focusSlot = i; menu.slot = i; menu.open = true }

    onCurChanged: { syncDraft(); if (visible) takeFocus() }
    onCommandModeChanged: if (visible) takeFocus()
    onInputAvailableChanged: if (visible) takeFocus()
    onVisibleChanged: if (visible) takeFocus()
    Connections {
        target: ws.cur ? ws.cur : null
        onCommandDraftChanged: ws.syncDraft()
    }

    // ---- top bar ------------------------------------------------------------------------------
    Rectangle {
        id: bar
        width: parent.width; height: 32; color: T.surface; z: 2
        IconButton { id: homeBtn; x: 2; anchors.verticalCenter: parent.verticalCenter; width: 36; height: 32; icon: "home"; size: 18
                     onClicked: ssh.page = "home" }
        Flickable {
            id: tabs
            anchors { left: homeBtn.right; right: tools.left; top: parent.top; bottom: parent.bottom }
            contentWidth: tabRow.width; clip: true
            flickableDirection: Flickable.HorizontalFlick
            Row {
                id: tabRow
                height: parent.height; spacing: 4
                Repeater {
                    model: ssh.sessions
                    Item {
                        property variant s: modelData
                        property int slot: ssh.slotOf(s)
                        property bool on: s === ws.cur
                        width: Math.min(tabInner.width + 22, 190); height: 32
                        Rectangle { anchors { fill: parent; topMargin: 4; bottomMargin: 4 } radius: 12
                                    color: on ? T.surface2 : (tabMa.pressed ? T.line : "transparent")
                                    Behavior on color { ColorAnimation { duration: 150 } } }
                        Rectangle { visible: on; anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter }
                                    width: parent.width - 20; height: 2; radius: 1; color: T.accent }
                        Row {
                            id: tabInner
                            anchors.centerIn: parent; spacing: 6
                            Rectangle { width: 7; height: 7; radius: 4; anchors.verticalCenter: parent.verticalCenter
                                        color: s.activity ? T.accent : T.statusColor(s.status) }
                            Text { id: measure; visible: false; text: s.label; font.pixelSize: 12; font.bold: true }
                            Text { text: s.label; color: on ? T.text : T.sub; font.pixelSize: 12; font.bold: on
                                   width: Math.min(measure.paintedWidth + 1, ssh.grid ? 96 : 150); elide: Text.ElideRight
                                   anchors.verticalCenter: parent.verticalCenter }
                            Text { visible: ssh.grid && slot >= 0; text: slot >= 0 ? T.quadrantKeys[slot] : ""
                                   color: T.accent; font.pixelSize: 10; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                        }
                        MouseArea { id: tabMa; anchors.fill: parent; onClicked: { ssh.show(s); ws.takeFocus() } }
                    }
                }
            }
        }
        Row {
            id: tools
            anchors { right: parent.right; rightMargin: 2; verticalCenter: parent.verticalCenter }
            IconButton { width: 36; height: 32; size: 18; icon: ssh.grid ? "single" : "grid"; onClicked: { ssh.grid = !ssh.grid; ws.takeFocus() } }
            SmallButton {
                anchors.verticalCenter: parent.verticalCenter
                visible: ws.inputAvailable
                compact: true; secondary: true
                // Portrait has 360 px for home, tabs and four tools: keep it short.
                text: ws.width < 480 ? (ws.commandMode ? "Keys" : "Cmd")
                                     : (ws.commandMode ? "Live keys" : "Command mode")
                onClicked: ws.cur.commandMode = !ws.commandMode
            }
            IconButton { width: 36; height: 32; size: 18; icon: "keyboard"; onClicked: ws.softKeyboard() }
            IconButton { width: 36; height: 32; size: 18; icon: "more"; onClicked: ws.paneMenu(ssh.focusSlot) }
        }
    }

    // ---- panes --------------------------------------------------------------------------------
    Item {
        id: area
        anchors { top: bar.bottom; left: parent.left; right: parent.right; bottom: inputBar.top }
        property int gap: 3
        property real hw: Math.floor((width - gap) / 2)
        property real hh: Math.floor((height - gap) / 2)
        Repeater {
            model: 4
            Pane {
                slot: index
                property bool shown: ssh.grid || ssh.focusSlot === index
                visible: shown
                session: shown ? ssh.panes[index] : null
                focused: ssh.focusSlot === index
                header: ssh.grid
                fontIndex: ssh.grid ? ssh.fontGrid : ssh.fontSingle
                x: ssh.grid ? (index % 2) * (area.hw + area.gap) : 0
                y: ssh.grid ? Math.floor(index / 2) * (area.hh + area.gap) : 0
                width: ssh.grid ? area.hw : area.width
                height: ssh.grid ? area.hh : area.height
                onActivated: { ssh.focusSlot = index; ws.takeFocus() }
                onMenu: ws.paneMenu(index)
            }
        }
    }

    Column {
        id: inputBar
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }

        Rectangle {
            visible: ws.inputAvailable && ws.cur.status !== "ready"
            width: parent.width; height: visible ? 22 : 0
            color: T.surface2
            Text {
                anchors { left: parent.left; right: parent.right; margins: 8; verticalCenter: parent.verticalCenter }
                color: T.warn; font.pixelSize: 12; elide: Text.ElideRight
                text: !ws.cur ? "" : ws.cur.status === "stalled"
                    ? "Connection slow · waiting for SSH" : ws.cur.statusText
            }
        }

        Rectangle {
            visible: ws.inputAvailable && ws.commandMode
            width: parent.width; height: visible ? 40 : 0
            color: T.surface
            Text {
                id: prompt
                text: ">"; font.bold: true; font.pixelSize: 16; color: T.accent
                anchors { left: parent.left; leftMargin: 8; verticalCenter: parent.verticalCenter }
            }
            Flickable {
                id: commandScroll
                anchors { left: prompt.right; right: sendButton.left; top: parent.top; bottom: parent.bottom
                          leftMargin: 8; rightMargin: 8; topMargin: 8; bottomMargin: 5 }
                // Sized from a separate measurement: binding to the editor's own
                // painted size made a binding loop (the box jittered while typing).
                contentWidth: Math.max(width, commandMeasure.paintedWidth + 8)
                contentHeight: height
                clip: true
                Text { id: commandMeasure; visible: false; text: commandInput.text; font: commandInput.font }
                Text {
                    visible: commandInput.text === "" && !commandInput.inputMethodComposing
                    text: "Type a command"; color: T.sub; font.pixelSize: 16
                }
                TextEdit {
                    id: commandInput
                    objectName: "commandInput"
                    width: commandScroll.contentWidth
                    height: commandScroll.height
                    color: T.text; font.pixelSize: 16
                    textFormat: TextEdit.PlainText
                    wrapMode: TextEdit.NoWrap
                    inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                    onTextChanged: {
                        if (ws.cur && ws.cur.commandDraft !== text)
                            ws.cur.commandDraft = text
                    }
                    onCursorRectangleChanged: {
                        if (cursorRectangle.x < commandScroll.contentX)
                            commandScroll.contentX = cursorRectangle.x
                        else if (cursorRectangle.x + 4 > commandScroll.contentX + commandScroll.width)
                            commandScroll.contentX = Math.max(0, cursorRectangle.x + 4 - commandScroll.width)
                    }
                    Keys.onPressed: {
                        if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter)
                            && !inputMethodComposing) {
                            if (!event.isAutoRepeat) ws.submit()
                            event.accepted = true
                        }
                    }
                    Component.onCompleted: ws.syncDraft()
                }
            }
            SmallButton {
                id: sendButton
                anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                compact: true
                text: ws.cur && ws.cur.status === "closed" ? "Retry" : "Send"
                enabled: !!(ws.cur && (ws.cur.status === "ready" || ws.cur.status === "closed"))
                opacity: enabled ? 1 : 0.5
                onClicked: { ws.submit(); ws.takeFocus() }
            }
        }

        ExtraKeys {
            width: parent.width
            visible: ws.inputAvailable && !ws.commandMode && ssh.toolbar
            session: ws.cur
            onKeyboard: ws.softKeyboard()
            onRefocus: ws.takeFocus()
        }
    }

    // Use the same native text editing path as Notes for layout and composition.
    // Keep a space before the caret so an input-method deletion can send Backspace.
    TextEdit {
        id: termInput
        objectName: "termInput"
        x: -100; width: 10; height: 10; opacity: 0
        textFormat: TextEdit.PlainText
        text: " "
        onActiveFocusChanged: if (activeFocus) cursorPosition = text.length
        inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
        property string sentText: " "
        onTextChanged: {
            var previous = sentText
            sentText = text
            if (!activeFocus || !ws.inputAvailable || ws.commandMode) return
            // The input method can replace the last committed character.
            var common = 0
            while (common < previous.length && common < text.length
                   && previous.charAt(common) === text.charAt(common)) ++common
            for (var i = previous.length; i > common; --i) ws.cur.sendKey("bksp")
            if (common < text.length) ws.cur.sendText(text.substring(common))
            clearInput.restart()
        }

        Timer {
            id: clearInput
            interval: 180
            onTriggered: {
                if (termInput.inputMethodComposing) {
                    restart()
                    return
                }
                // Reset after Qt has finished processing the originating edit.
                termInput.sentText = " "
                termInput.text = " "
                termInput.cursorPosition = 1
            }
        }
    }

    PaneMenu { id: menu }
}
