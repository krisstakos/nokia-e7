import QtQuick 1.1
import com.nokia.symbian 1.1
import "notes.js" as N
import "db.js" as DB

// Notes (internally "jot"): notes and checklists in a staggered grid, with a home-screen widget.
Window {
    id: app

    Binding {
        target: screen
        property: "allowedOrientations"
        value: {
            if (forcedOrientation === "portrait") return Screen.Portrait
            if (forcedOrientation === "landscape" || (deviceInfo && deviceInfo.isKeyboardFlippedOpen))
                return Screen.Landscape
            return Screen.Portrait | Screen.Landscape
        }
    }

    property bool landscape: width > height
    property variant notes: []             // every note, newest first
    property string section: "notes"       // notes | archive
    property string query: ""
    property bool gridView: DB.get("grid", true)
    property string widgetId: DB.get("widgetId", "")
    property bool allNoteWidgets: DB.get("allNoteWidgets", false)
    property variant widgetChoices: DB.get("widgetChoices", ({}))
    property variant widgetSnapshots: ({})
    property bool drawerOpen: false
    property bool editorOpen: false
    property variant undoNote: null        // for the toast's Undo
    property string toastText: ""

    Rectangle { anchors.fill: parent; color: N.BG }

    // ---- data -----------------------------------------------------------------------------
    function load() {
        var all = DB.allNotes()
        if (!all.length && !DB.get("seeded", false)) {
            all = N.samples()
            for (var i = 0; i < all.length; i++) DB.putNote(all[i])
            DB.set("seeded", true)
        }
        all.sort(N.sortNotes)
        notes = all
    }
    function find(id) { for (var i = 0; i < notes.length; i++) if (notes[i].id === id) return notes[i]; return null }
    function put(n) {
        var a = [], found = false
        for (var i = 0; i < notes.length; i++) {
            if (notes[i].id === n.id) { a.push(n); found = true } else a.push(notes[i])
        }
        if (!found) a.unshift(n)
        a.sort(N.sortNotes)
        notes = a
        DB.putNote(n)
        updateWidget()
    }
    function drop(id) {
        var a = []
        for (var i = 0; i < notes.length; i++) if (notes[i].id !== id) a.push(notes[i])
        notes = a
        DB.deleteNote(id)
        updateWidget()
    }
    function filtered(pinned) {
        var out = []
        for (var i = 0; i < notes.length; i++) {
            var n = notes[i]
            if (section === "archive" ? !n.archived : n.archived) continue
            if (section === "notes" && !query && n.pinned !== pinned) continue
            if (N.matches(n, query)) out.push(n)
        }
        return out
    }
    property variant pinnedNotes: section === "notes" && !query ? filtered(true) : []
    property variant otherNotes: filtered(false)

    // ---- editing --------------------------------------------------------------------------
    function openNote(id) {
        var n = find(id)
        if (!n) return
        editor.load(n)
        editorOpen = true
    }
    function newNote(list) {
        var n = { id: N.newId(), title: "", text: "", list: list, items: list ? [{ t: "", c: false }] : [],
                  color: 0, pinned: false, archived: section === "archive", updated: 0 }
        editor.load(n)
        editorOpen = true
        editor.focusIndex = list ? 0 : -1
    }
    function toast(text, undo) { undoNote = undo || null; toastText = text; toastTimer.restart() }

    // ---- home-screen widget ----------------------------------------------------------------
    property variant widgetNotes: notes.filter(function(n) { return !n.archived && app.listAsWidget(n.id) })
    property variant widgetNote: pickWidget(notes, widgetId, widgetNotes)
    function listAsWidget(id) {
        return allNoteWidgets || widgetChoices[id] === true ||
               (id === widgetId && widgetChoices[id] !== false)
    }
    function pickWidget() {
        var n = find(widgetId)
        if (n && !n.archived) return n
        return widgetNotes.length ? widgetNotes[0] : null
    }
    function setWidgetNote(id) {
        widgetId = id
        DB.set("widgetId", id)
    }
    function openWidgetNote(id) {
        drawerOpen = false
        var note = find(id)
        if (!note || note.archived || (editorOpen && editor.noteId === id)) return
        if (editorOpen) editor.close()
        openNote(id)
    }
    function publishWidgetCatalog() {
        var catalog = {}
        var snapshots = {}
        for (var i = 0; i < widgetNotes.length; i++) {
            var note = widgetNotes[i]
            var signature = JSON.stringify(note)
            if (widgetSnapshots[note.id] !== signature) {
                widgetTile.note = note
                if (!notesTileFile.saveEntry(note.id, widgetTile)) continue
            }
            var name = note.title.replace(/\s+/g, " ").replace(/^\s+|\s+$/g, "")
            catalog[note.id] = (name || (note.list ? "Untitled checklist" : "Untitled note")).slice(0, 48)
            snapshots[note.id] = signature
        }
        notesTileFile.saveCatalog(catalog)
        widgetSnapshots = snapshots
    }
    function updateWidget() { publishTimer.restart() }
    Timer {
        id: publishTimer; interval: 900
        onTriggered: {
            if (!widgetTile) return
            if (symbianBuild) app.publishWidgetCatalog()
            widgetTile.note = app.widgetNote
            if (symbianBuild) notesTileFile.save(widgetTile)
            else homeWidget.publish(widgetTile)
        }
    }
    Connections {
        target: symbianBuild ? notesTileFile : null
        onRefreshRequested: app.openWidgetNote(app.widgetNote ? app.widgetNote.id : "")
        onEntrySelected: app.openWidgetNote(entry)
    }

    // ---- grid ---------------------------------------------------------------------------------
    Flickable {
        id: grid
        anchors { top: searchBar.bottom; left: parent.left; right: parent.right; bottom: bottomBar.top }
        contentHeight: gridCol.height + 16
        clip: true
        flickableDirection: Flickable.VerticalFlick
        onWidthChanged: gridBounds.restart()
        onHeightChanged: gridBounds.restart()
        Timer { id: gridBounds; interval: 0; onTriggered: grid.returnToBounds() }
        Column {
            id: gridCol
            x: 8; width: grid.width - 16
            spacing: 8
            Item { width: 1; height: 2 }
            Text { visible: app.section === "archive"; x: 6; text: "Archive"; color: "white"; font.pixelSize: 20; font.weight: Font.DemiBold }
            Text { visible: app.pinnedNotes.length > 0; x: 6; text: "PINNED"; color: "#a0a4aa"; font.pixelSize: 11; font.weight: Font.DemiBold }
            Masonry {
                visible: app.pinnedNotes.length > 0
                width: parent.width
                columns: app.gridView ? (app.landscape ? 3 : 2) : 1
                notes: app.pinnedNotes
                onOpen: app.openNote(id)
            }
            Text { visible: app.pinnedNotes.length > 0 && app.otherNotes.length > 0; x: 6; text: "OTHERS"
                   color: "#a0a4aa"; font.pixelSize: 11; font.weight: Font.DemiBold }
            Masonry {
                width: parent.width
                columns: app.gridView ? (app.landscape ? 3 : 2) : 1
                notes: app.otherNotes
                onOpen: app.openNote(id)
            }
        }
        Column {   // empty state
            visible: !app.pinnedNotes.length && !app.otherNotes.length
            anchors.centerIn: parent; spacing: 12
            Image { anchors.horizontalCenter: parent.horizontalCenter; source: "../icons/" + (app.query ? "search" : app.section === "archive" ? "archive" : "note") + ".svg"
                    width: 72; height: 72; sourceSize.width: 72; sourceSize.height: 72; opacity: 0.25 }
            Text { anchors.horizontalCenter: parent.horizontalCenter
                   text: app.query ? "No matching notes" : app.section === "archive" ? "Your archived notes appear here" : "Notes you add appear here"
                   color: "#a0a4aa"; font.pixelSize: 16 }
        }
    }

    // ---- search bar ----------------------------------------------------------------------------
    Item {
        id: searchBar
        width: parent.width; height: 58
        Rectangle {
            x: 8; y: 8; width: parent.width - 16; height: 44; radius: 22
            color: "#2b2d31"
            IconButton { x: 2; anchors.verticalCenter: parent.verticalCenter; icon: "menu"; onClicked: app.drawerOpen = true }
            TextInput {
                id: search
                x: 48; width: parent.width - 48 - 50; anchors.verticalCenter: parent.verticalCenter
                color: "white"; font.pixelSize: 16
                onTextChanged: app.query = text.replace(/^\s+|\s+$/g, "")
                Text { visible: !parent.text && !parent.activeFocus; color: "#a0a4aa"; font.pixelSize: 16
                       text: app.section === "archive" ? "Search archive" : "Search your notes" }
            }
            IconButton {
                anchors.right: parent.right; anchors.rightMargin: 2; anchors.verticalCenter: parent.verticalCenter
                icon: app.query ? "close" : app.gridView ? "rows" : "grid"; size: app.query ? 16 : 22
                onClicked: {
                    if (app.query) { search.text = ""; search.closeSoftwareInputPanel(); search.focus = false; return }
                    app.gridView = !app.gridView; DB.set("grid", app.gridView)
                }
            }
        }
    }

    // ---- bottom bar ----------------------------------------------------------------------------
    Rectangle {
        id: bottomBar
        anchors.bottom: parent.bottom
        width: parent.width; height: app.section === "notes" ? 52 : 0
        visible: height > 0
        color: "#26282c"
        Rectangle { width: parent.width; height: 1; color: "#3a3d42" }
        Text { x: 18; anchors.verticalCenter: parent.verticalCenter; text: "Take a note…"; color: "#b8bcc2"; font.pixelSize: 16 }
        MouseArea { anchors.fill: parent; onClicked: app.newNote(false) }
        IconButton { anchors.right: parent.right; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter
                     icon: "checklist"; onClicked: app.newNote(true) }
    }

    // ---- toast ---------------------------------------------------------------------------------
    Rectangle {
        id: toastBox
        z: 20
        anchors.horizontalCenter: parent.horizontalCenter
        y: app.toastText && toastTimer.running ? parent.height - bottomBar.height - height - 10 : parent.height + 10
        Behavior on y { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
        width: Math.min(parent.width - 16, 420); height: 46; radius: 6
        color: "#e8eaed"
        Text { x: 14; anchors.verticalCenter: parent.verticalCenter; text: app.toastText; color: "#202124"; font.pixelSize: 15 }
        Text {
            visible: !!app.undoNote
            anchors.right: parent.right; anchors.rightMargin: 14; anchors.verticalCenter: parent.verticalCenter
            text: "Undo"; color: "#1a5fb4"; font.pixelSize: 15; font.weight: Font.Bold
            MouseArea { anchors.fill: parent; anchors.margins: -12
                        onClicked: { app.put(app.undoNote); app.undoNote = null; toastTimer.stop() } }
        }
        Timer { id: toastTimer; interval: 4000 }
    }

    // ---- editor -------------------------------------------------------------------------------
    Editor {
        id: editor
        isWidget: app.allNoteWidgets ? app.widgetId === noteId : app.listAsWidget(noteId)
        z: 10
        anchors.fill: parent
        visible: app.editorOpen

        onDone: {
            app.editorOpen = false
            var old = app.find(note.id)
            if (N.isEmpty(note)) {
                if (old) app.drop(note.id)
                if (changed || old) app.toast("Empty note discarded")
                return
            }
            if (changed) { note.updated = new Date().getTime(); app.put(note) }
        }
        onDeleteNote: {
            app.editorOpen = false
            var old = app.find(id)
            if (old) { app.drop(id); app.toast("Note deleted", old) }
        }
        onArchiveNote: {
            app.editorOpen = false
            if (N.isEmpty(note)) return
            var old = app.find(note.id)
            note.updated = new Date().getTime()
            app.put(note)
            app.toast(note.archived ? "Note archived" : "Note unarchived", old)
        }
        onMakeWidget: {
            var n = editor.collect()
            if (N.isEmpty(n)) {
                app.toast("Add something to this note first")
                return
            }
            if (app.allNoteWidgets) {
                app.setWidgetNote(id)
                app.toast("Selected for the Notes widget")
            } else {
                var enable = !app.listAsWidget(id)
                var choices = {}
                for (var key in app.widgetChoices) choices[key] = app.widgetChoices[key]
                choices[id] = enable
                app.widgetChoices = choices
                DB.set("widgetChoices", choices)
                if (enable || app.widgetId === id) app.setWidgetNote(enable ? id : "")
                app.toast(enable ? "Listed in Add widget" : "Removed from Add widget")
            }
            if (editor.dirty || !app.find(id)) {
                n.updated = new Date().getTime()
                app.put(n)
            } else {
                app.updateWidget()
            }
        }
    }

    // ---- drawer --------------------------------------------------------------------------------
    Rectangle {
        z: 30
        anchors.fill: parent
        color: "black"
        opacity: app.drawerOpen ? 0.5 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        MouseArea { anchors.fill: parent; onClicked: app.drawerOpen = false }
    }
    Rectangle {
        id: drawer
        z: 31
        width: Math.min(parent.width - 40, 330); height: parent.height
        x: app.drawerOpen ? 0 : -width - 10
        Behavior on x { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
        color: "#26282c"
        Flickable {
            anchors.fill: parent
            contentHeight: dcol.height + 20
            clip: true
            Column {
                id: dcol
                width: drawer.width
                Item { width: parent.width; height: 64
                       Image { x: 18; anchors.verticalCenter: parent.verticalCenter; source: "../appicon.svg"
                               width: 32; height: 32; sourceSize.width: 32; sourceSize.height: 32 }
                       Text { x: 60; anchors.verticalCenter: parent.verticalCenter; text: "Notes"; color: "white"
                              font.pixelSize: 22; font.weight: Font.DemiBold } }
                Repeater {
                    model: [["notes", "note", "Notes"], ["archive", "archive", "Archive"]]
                    delegate: Rectangle {
                        width: parent.width - 10; height: 48
                        radius: 0
                        color: app.section === modelData[0] ? "#3d4a5c" : "transparent"
                        Behavior on color { ColorAnimation { duration: 150 } }
                        Image { x: 22; anchors.verticalCenter: parent.verticalCenter; source: "../icons/" + modelData[1] + ".svg"
                                width: 22; height: 22; sourceSize.width: 22; sourceSize.height: 22; opacity: 0.85 }
                        Text { x: 64; anchors.verticalCenter: parent.verticalCenter; text: modelData[2]; color: "white"; font.pixelSize: 16 }
                        MouseArea { anchors.fill: parent; onClicked: { app.section = modelData[0]; app.drawerOpen = false; grid.contentY = 0 } }
                    }
                }
                Item {   // fixed screen brightness while Notes is open; Auto: the light sensor decides
                    width: parent.width - 10; height: 48
                    Text { x: 64; anchors.verticalCenter: parent.verticalCenter; text: "Brightness"; color: "white"; font.pixelSize: 16 }
                    Rectangle {
                        anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                        width: 72; height: 32; radius: 16
                        color: bma.pressed ? "#4a5568" : "#3a3d42"
                        Text { anchors.centerIn: parent; text: brightness.name; color: "#8ab4f8"; font.pixelSize: 15 }
                    }
                    MouseArea { id: bma; anchors.fill: parent; onClicked: brightness.cycle() }
                }
                Item { width: 1; height: 14 }
                Rectangle { x: 16; width: parent.width - 32; height: 1; color: "#3a3d42" }
                Item { width: 1; height: 14 }
                Text { x: 18; text: "HOME SCREEN WIDGETS"; color: "#a0a4aa"; font.pixelSize: 11; font.weight: Font.DemiBold }
                Item { width: 1; height: 8 }
                NoteWidget {
                    x: (drawer.width - width * scale) / 2 - (width - width * scale) / 2
                    scale: Math.min(1, (drawer.width - 24) / width)
                    note: app.widgetNote
                    MouseArea { anchors.fill: parent; onClicked: app.openWidgetNote(app.widgetNote ? app.widgetNote.id : "") }
                }
                Item { width: 1; height: 6 }
                Text { x: 18; width: parent.width - 36; wrapMode: Text.WordWrap; color: "#80868e"; font.pixelSize: 12
                       text: app.allNoteWidgets ? "Tap a note’s widget icon to select it for the Notes tile."
                                                : "Tap a note’s widget icon to list it in Add widget." }
                Rectangle {
                    visible: symbianBuild
                    x: 18; width: parent.width - 36; height: 44; radius: 5
                    color: app.allNoteWidgets ? "#3d4a5c" : "#34373c"
                    Text {
                        anchors.centerIn: parent
                        color: "white"; font.pixelSize: 14
                        text: app.allNoteWidgets ? "List all notes  ✓" : "List all notes"
                    }
                    MouseArea {
                        anchors.fill: parent
                        onClicked: {
                            app.allNoteWidgets = !app.allNoteWidgets
                            DB.set("allNoteWidgets", app.allNoteWidgets)
                            app.updateWidget()
                        }
                    }
                }
                Item { width: 1; height: 18 }
                Row {
                    x: 18; spacing: 36
                    Text { text: "Hide"; color: "#8ab4f8"; font.pixelSize: 16
                           MouseArea { anchors.fill: parent; anchors.margins: -12; onClicked: { app.drawerOpen = false; homeWidget.toBackground() } } }
                    Text { text: "Exit"; color: "#8ab4f8"; font.pixelSize: 16
                           MouseArea { anchors.fill: parent; anchors.margins: -12; onClicked: Qt.quit() } }
                }
                Item { width: 1; height: 8 }
                Text { x: 18; width: parent.width - 36; wrapMode: Text.WordWrap; color: "#80868e"; font.pixelSize: 11
                       text: "Notes are stored only on this phone." }
            }
        }
    }

    Component.onCompleted: {
        load()
        updateWidget()
        if (startArgs.indexOf("--drawer") >= 0) drawerOpen = true
        var e = startArgs.indexOf("--edit")
        if (e >= 0) {
            var list = pinnedNotes.concat(otherNotes)
            var i = parseInt(startArgs[e + 1], 10) || 0
            if (list[i]) openNote(list[i].id)
        }
    }
}
