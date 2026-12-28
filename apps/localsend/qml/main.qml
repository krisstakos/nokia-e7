import QtQuick 1.1
import com.nokia.symbian 1.1
import "T.js" as T

// LocalSend for the Nokia E7: Receive / Send / Settings, like the Android app.
Window {
    id: app
    property bool landscape: width > height
    property string tab: "receive"

    // ---- selection to send --------------------------------------------------------------
    property variant selection: []       // [{path, name, size, kind}]
    property string selText: ""
    property int selCount: selection.length + (selText !== "" ? 1 : 0)
    property real selSize: sizeOf(selection, selText)
    function sizeOf(sel, txt) {
        var n = 0
        for (var i = 0; i < sel.length; i++) n += Number(sel[i].size)
        return n + txt.length
    }
    function addItems(items) {
        var out = [], seen = {}, i
        for (i = 0; i < selection.length; i++) { out.push(selection[i]); seen[selection[i].path] = true }
        for (i = 0; i < items.length; i++) if (!seen[items[i].path]) out.push(items[i])
        selection = out
    }
    function unselect(index) {
        var out = []
        for (var i = 0; i < selection.length; i++) if (i !== index) out.push(selection[i])
        selection = out
    }
    function clearSelection() { selection = []; selText = "" }
    function pick(mode) {
        if (mode === "text") { textSheet.show("Message", selText); return }
        var start = ""
        if (mode === "photo") {
            var r = files.roots()
            for (var i = 0; i < r.length; i++) if (r[i].icon === "image") { start = r[i].path; break }
        }
        picker.start(start)
    }
    function sendTo(dev) {
        if (selCount === 0) { toast("Pick files or a message first"); return }
        var paths = []
        for (var i = 0; i < selection.length; i++) paths.push(selection[i].path)
        ls.sendTo(dev.fingerprint, paths, selText)
    }

    // ---- dialogs ----------------------------------------------------------------------------
    function askAddress() { inputKind = "ip"; input.hint = "192.168.1.20 or just 20"; input.action = "Add"
                            input.inputHints = Qt.ImhPreferNumbers; input.show("Add device by IP", "") }
    function askAlias() { inputKind = "alias"; input.hint = "Device name"; input.action = "Save"
                          input.inputHints = Qt.ImhNoPredictiveText; input.show("Device name", ls.alias) }
    property string inputKind
    function showMessage(from, text) { msgSheet.from = from; msgSheet.text = text; msgSheet.open = true }
    property int menuIndex: -1
    property variant menuEntry: ({})
    function historyMenu(i, e) { menuIndex = i; menuEntry = e; menuSheet.open = true }
    function toast(t) { toastText.text = t; toastBox.opacity = 1; toastTimer.restart() }

    Connections {
        target: ls
        onToast: app.toast(text)
        onTransferChanged: {
            var t = ls.transfer
            // Sent: the selection has done its job.
            if (t.direction === "send" && t.state === "finished") app.clearSelection()
        }
    }

    Rectangle { anchors.fill: parent; color: T.bg }

    // ---- navigation: bottom bar (portrait) or side rail (landscape) --------------------------
    Rectangle {
        id: nav
        color: T.surface
        width: app.landscape ? 76 : app.width
        height: app.landscape ? app.height : 58
        y: app.landscape ? 0 : app.height - height
        z: 5
        Grid {
            anchors.centerIn: parent
            columns: app.landscape ? 1 : 3
            spacing: app.landscape ? 6 : 0
            Repeater {
                model: [["receive", "Receive"], ["send", "Send"], ["settings", "Settings"]]
                Item {
                    width: app.landscape ? 76 : app.width / 3; height: app.landscape ? 68 : 58
                    property bool on: app.tab === modelData[0]
                    Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 6; width: 56; height: 30; radius: 15
                                color: on ? "#1f4a44" : "#001f4a44"
                                Behavior on color { ColorAnimation { duration: 180 } } }
                    Glyph { anchors.horizontalCenter: parent.horizontalCenter; y: 10; name: modelData[0]; size: 22; opacity: on ? 1 : 0.6
                            Behavior on opacity { NumberAnimation { duration: 180 } } }
                    Text { anchors.horizontalCenter: parent.horizontalCenter; y: 39; text: modelData[1]
                           color: on ? T.text : T.sub; font.pixelSize: 12; font.bold: on }
                    // badge: things picked, waiting to be sent
                    Rectangle { visible: modelData[0] === "send" && app.selCount > 0
                                x: parent.width / 2 + 8; y: 2; width: 18; height: 18; radius: 9; color: T.accent
                                Text { anchors.centerIn: parent; text: app.selCount; color: "#06201c"; font.pixelSize: 11; font.bold: true } }
                    MouseArea {
                        anchors.fill: parent
                        enabled: !transferView.active
                        onClicked: {
                            if (transferView.visible) ls.dismissTransfer()
                            app.tab = modelData[0]
                        }
                    }
                }
            }
        }
    }

    Rectangle {
        id: content
        anchors.fill: parent
        anchors.leftMargin: app.landscape ? nav.width : 0
        anchors.bottomMargin: app.landscape ? 0 : nav.height
        color: T.bg
        clip: true
        ReceivePage { anchors.fill: parent; visible: app.tab === "receive" }
        SendPage { anchors.fill: parent; visible: app.tab === "send" }
        SettingsPage { anchors.fill: parent; visible: app.tab === "settings" }
        TransferView { id: transferView }
    }

    // ---- overlays ---------------------------------------------------------------------------
    FilePicker { id: picker; onDone: { app.addItems(items); app.tab = "send" } }
    IncomingSheet { }

    InputSheet {
        id: textSheet
        multiline: true
        action: "Add"
        hint: "Type a message"
        onAccepted: { app.selText = text; app.tab = "send" }
    }
    InputSheet {
        id: input
        onAccepted: {
            if (app.inputKind === "alias") ls.alias = text
            else { ls.addByAddress(text); app.toast("Looking for LocalSend at " + text + "...") }
        }
    }

    Sheet {
        id: msgSheet
        property string from
        property string text
        cardHeight: mcol.height + 44
        onDismissed: open = false
        Column {
            id: mcol
            x: 20; y: 26; width: parent.width - 40; spacing: 12
            Text { text: "From " + msgSheet.from; color: T.text; font.pixelSize: 18; font.bold: true }
            Rectangle {
                width: parent.width; height: Math.min(mt.paintedHeight + 24, 240); radius: 12; color: T.bg
                Flickable { anchors.fill: parent; anchors.margins: 12; contentHeight: mt.paintedHeight; clip: true
                            TextEdit { id: mt; width: parent.width; readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap
                                       text: msgSheet.text; color: T.text; font.pixelSize: 15 } }
            }
            Row {
                anchors.right: parent.right; spacing: 10
                PrimaryButton { secondary: true; icon: "copy"; text: "Copy"; onClicked: { ls.copyText(msgSheet.text); msgSheet.open = false } }
                PrimaryButton { text: "Close"; onClicked: msgSheet.open = false }
            }
        }
    }

    Sheet {
        id: menuSheet
        cardHeight: 190
        onDismissed: open = false
        Column {
            x: 12; y: 24; width: parent.width - 24
            Text { x: 8; width: parent.width - 16; elide: Text.ElideMiddle; color: T.sub; font.pixelSize: 13
                   text: app.menuEntry.kind === "text" ? "Message from " + app.menuEntry.from : (app.menuEntry.path ? files.nativePath(app.menuEntry.path) : "") }
            Item { width: 1; height: 8 }
            Repeater {
                model: app.menuEntry.kind === "text" ? [["copy", "Copy text"], ["trash", "Remove from list"]]
                                                     : [["open", "Open"], ["trash", "Remove from list"]]
                Item {
                    width: parent.width; height: 50
                    Rectangle { anchors.fill: parent; radius: 10; color: "white"; opacity: mma.pressed ? 0.08 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } } }
                    Glyph { x: 10; anchors.verticalCenter: parent.verticalCenter; name: modelData[0]; size: 20 }
                    Text { x: 44; anchors.verticalCenter: parent.verticalCenter; text: modelData[1]; color: T.text; font.pixelSize: 16 }
                    MouseArea { id: mma; anchors.fill: parent; onClicked: {
                        menuSheet.open = false
                        if (modelData[0] === "copy") ls.copyText(app.menuEntry.text)
                        else if (modelData[0] === "open") ls.openFile(app.menuEntry.path)
                        else ls.removeHistory(app.menuIndex)
                    } }
                }
            }
        }
    }

    Rectangle {
        id: toastBox
        z: 100
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: app.landscape ? 20 : 74 }
        width: Math.min(parent.width - 32, toastText.paintedWidth + 32); height: toastText.paintedHeight + 20
        radius: 14; color: "#f02a3a3e"
        opacity: 0; visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        Text { id: toastText; anchors.centerIn: parent; width: Math.min(app.width - 64, implicitWidth)
               wrapMode: Text.WordWrap; color: T.text; font.pixelSize: 14; horizontalAlignment: Text.AlignHCenter }
        Timer { id: toastTimer; interval: 2800; onTriggered: toastBox.opacity = 0 }
    }

    Component.onCompleted: {
        if (forcedOrientation == "landscape") screen.allowedOrientations = Screen.Landscape
        else if (forcedOrientation == "portrait") screen.allowedOrientations = Screen.Portrait
        if (startTab) app.tab = startTab
    }
}
