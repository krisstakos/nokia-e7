import QtQuick 1.1
import com.nokia.symbian 1.1
import "T.js" as T

// E7 Torrent: torrent list, add sheet, details, settings.
Window {
    id: win
    property bool landscape: width > height
    property string menuHash: ""
    property string menuName: ""
    property string inputKind: ""
    property string numberKey: ""

    function toast(t) { toastText.text = t; toastBox.opacity = 1; toastTimer.restart() }
    function torrentMenu(hash, name) {
        menuHash = hash; menuName = name
        var d = app.details(hash)
        menu.title = name
        menu.items = [[d.paused || d.error ? "resume" : "pause", d.paused || d.error ? "play" : "pause", d.paused || d.error ? "Resume" : "Pause"],
                      ["recheck", "recheck", "Verify local data"],
                      ["announce", "refresh", "Ask trackers for peers"],
                      ["magnet", "copy", "Copy magnet link"],
                      ["remove", "close", "Remove from list"],
                      ["delete", "trash", "Remove and delete files"]]
        menu.open = true
    }
    function askLink() {
        inputKind = "link"; input.hint = "magnet:?xt=urn:btih:…"; input.action = "Add"
        input.inputHints = Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase | Qt.ImhUrlCharactersOnly
        input.show("Magnet link or URL", "")
    }
    function askNumber(key, title, hint) {
        inputKind = "number"; numberKey = key; input.hint = hint; input.action = "Save"
        input.inputHints = key === "seedRatio" ? Qt.ImhFormattedNumbersOnly : Qt.ImhDigitsOnly
        input.show(title, String(app.settings[key]))
    }

    Connections {
        target: app
        onToast: win.toast(text)
        onTorrentAdded: win.toast("Added")
    }

    Rectangle { anchors.fill: parent; color: T.bg }

    // ---- header ----------------------------------------------------------------------------
    Rectangle {
        id: header
        width: parent.width; height: 64; color: T.surface; z: 2
        Column {
            x: 16; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 130; spacing: 2
            Text { text: "Torrents"; color: T.text; font.pixelSize: 20; font.bold: true }
            Row {
                spacing: 10
                Row { spacing: 3; Glyph { name: "download"; size: 13; anchors.verticalCenter: parent.verticalCenter }
                      Text { text: T.rate(app.downRate); color: T.sub; font.pixelSize: 12 } }
                Row { spacing: 3; Glyph { name: "upload"; size: 13; anchors.verticalCenter: parent.verticalCenter }
                      Text { text: T.rate(app.upRate); color: T.sub; font.pixelSize: 12 } }
                Row { spacing: 3; Glyph { name: "wifi"; size: 13; anchors.verticalCenter: parent.verticalCenter; opacity: app.online ? 1 : 0.35 }
                      Text { text: app.networkName; color: app.online ? T.sub : T.warn; font.pixelSize: 12
                             MouseArea { anchors.fill: parent; anchors.margins: -10; enabled: !app.online; onClicked: app.connectNetwork() } } }
            }
        }
        IconButton { anchors { right: setBtn.left; verticalCenter: parent.verticalCenter } icon: "more"
                     onClicked: { menu.title = ""; win.menuHash = ""
                                  menu.items = [["resumeAll", "play", "Resume all"], ["pauseAll", "pause", "Pause all"]]
                                  menu.open = true } }
        IconButton { id: setBtn; anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter }
                     icon: "settings"; onClicked: settingsPage.open = true }
    }

    // ---- list --------------------------------------------------------------------------------
    ListView {
        id: list
        anchors { top: header.bottom; topMargin: 6; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        model: torrents
        delegate: TorrentCard {
            onOpen: details.show(model.hash)
            onToggle: (model.paused || model.queued || model.state === "error") ? app.resume(model.hash) : app.pause(model.hash)
            onMenu: win.torrentMenu(model.hash, model.name)
        }
        footer: Item { width: 1; height: 90 }
    }

    Column {
        visible: torrents.count === 0
        anchors.centerIn: list
        width: Math.min(parent.width - 48, 320); spacing: 14
        Glyph { anchors.horizontalCenter: parent.horizontalCenter; name: "torrent"; size: 64; opacity: 0.35 }
        Text { width: parent.width; horizontalAlignment: Text.AlignHCenter; text: "No torrents yet"; color: T.text; font.pixelSize: 18; font.bold: true }
        Text { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 14
               text: "Tap + to add a magnet link, a .torrent URL or a .torrent file from the phone." }
    }

    // floating add button
    Rectangle {
        id: fab
        z: 3
        width: 60; height: 60; radius: 30
        anchors { right: parent.right; bottom: parent.bottom; margins: 18 }
        color: fma.pressed ? T.accent2 : T.accent
        Glyph { anchors.centerIn: parent; name: "plus"; size: 28 }
        MouseArea { id: fma; anchors.fill: parent; onClicked: addSheet.show() }
    }

    // ---- pages and sheets --------------------------------------------------------------------
    DetailsPage {
        id: details
        onMenu: win.torrentMenu(details.hash, details.d.name)
        onAddTracker: { win.inputKind = "tracker"; input.hint = "udp://… or https://…/announce"; input.action = "Add"
                        input.inputHints = Qt.ImhNoPredictiveText | Qt.ImhNoAutoUppercase | Qt.ImhUrlCharactersOnly
                        input.show("Add tracker", "") }
    }
    SettingsPage {
        id: settingsPage
        onPickFolder: picker.start("folder", app.settings.downloadDir)
        onEditNumber: win.askNumber(key, title, hint)
    }
    FilePicker {
        id: picker
        onPicked: { if (picker.mode === "folder") { app.saveSettings({ downloadDir: path }); win.toast("New torrents go to " + files.nativePath(path)) }
                    else app.add(path) }
    }
    AddSheet { id: addSheet; onTypeLink: win.askLink(); onBrowse: picker.start("torrent", "") }

    MenuSheet {
        id: menu
        onChosen: {
            var h = win.menuHash
            if (key === "resumeAll") app.resumeAll()
            else if (key === "pauseAll") app.pauseAll()
            else if (key === "resume") app.resume(h)
            else if (key === "pause") app.pause(h)
            else if (key === "recheck") app.recheck(h)
            else if (key === "announce") app.announce(h)
            else if (key === "magnet") app.copyText(app.details(h).magnet)
            else if (key === "remove" || key === "delete") { confirm.deleteFiles = key === "delete"; confirm.open = true }
        }
    }

    Sheet {
        id: confirm
        property bool deleteFiles
        cardHeight: ccol.height + 44
        onDismissed: open = false
        Column {
            id: ccol
            x: 20; y: 26; width: parent.width - 40; spacing: 12
            Text { width: parent.width; wrapMode: Text.WordWrap; color: T.text; font.pixelSize: 18; font.bold: true
                   text: confirm.deleteFiles ? "Delete the downloaded files too?" : "Remove from the list?" }
            Text { width: parent.width; elide: Text.ElideMiddle; text: win.menuName; color: T.sub; font.pixelSize: 14 }
            Text { width: parent.width; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 13
                   text: confirm.deleteFiles ? "This can't be undone." : "Downloaded files stay where they are." }
            Row {
                anchors.right: parent.right; spacing: 10
                PrimaryButton { secondary: true; text: "Cancel"; onClicked: confirm.open = false }
                PrimaryButton { danger: confirm.deleteFiles; text: confirm.deleteFiles ? "Delete" : "Remove"
                                onClicked: { confirm.open = false; details.open = false; app.remove(win.menuHash, confirm.deleteFiles) } }
            }
        }
    }

    InputSheet {
        id: input
        onAccepted: {
            if (win.inputKind === "link") app.add(text)
            else if (win.inputKind === "tracker") { app.addTracker(details.hash, text); details.refresh() }
            else if (win.inputKind === "number") {
                var m = {}
                m[win.numberKey] = win.numberKey === "seedRatio" ? parseFloat(text.replace(",", ".")) : parseInt(text, 10)
                if (isNaN(m[win.numberKey])) { win.toast("Not a number"); return }
                app.saveSettings(m)
                if (win.numberKey === "port") win.toast("New port is used after restart")
            }
        }
    }

    Rectangle {
        id: toastBox
        z: 100
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 90 }
        width: Math.min(parent.width - 32, toastText.paintedWidth + 32); height: toastText.paintedHeight + 20
        radius: 14; color: "#f02a3a3e"
        opacity: 0; visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        Text { id: toastText; anchors.centerIn: parent; width: Math.min(win.width - 64, implicitWidth)
               wrapMode: Text.WordWrap; color: T.text; font.pixelSize: 14; horizontalAlignment: Text.AlignHCenter }
        Timer { id: toastTimer; interval: 2800; onTriggered: toastBox.opacity = 0 }
    }

    Component.onCompleted: {
        if (forcedOrientation == "landscape") screen.allowedOrientations = Screen.Landscape
        else if (forcedOrientation == "portrait") screen.allowedOrientations = Screen.Portrait
    }

    // Back key / Esc closes the top layer.
    focus: true
    Keys.onPressed: {
        if (event.key !== Qt.Key_Escape && event.key !== Qt.Key_Back && event.key !== Qt.Key_Backspace) return
        if (input.open) input.close()
        else if (picker.open) picker.up()
        else if (confirm.open) confirm.open = false
        else if (menu.open) menu.open = false
        else if (addSheet.open) addSheet.open = false
        else if (details.open) details.open = false
        else if (settingsPage.open) settingsPage.open = false
        else return
        event.accepted = true
    }
}
