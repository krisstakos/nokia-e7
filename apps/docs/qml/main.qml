import QtQuick 1.1
import com.nokia.symbian 1.1
import "T.js" as T
import "db.js" as Db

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
    property string view: "home"           // home | pdf | doc | xlsx
    property variant current: null
    property string shown: "doc"            // which viewer is on the sliding layer
    function arg(name) { for (var i = 0; i < startArgs.length; i++) if (startArgs[i] === name) return i; return -1 }
    function argValue(name, dflt) { var i = arg(name); return i >= 0 && i + 1 < startArgs.length ? startArgs[i + 1] : dflt }

    Rectangle { anchors.fill: parent; color: T.bg }

    // ---- recent files ------------------------------------------------------------------
    function loadRecent() {
        var paths = Db.get("recent", []), out = []
        for (var i = 0; i < paths.length; i++) if (docs.exists(paths[i])) out.push(docs.info(paths[i]))
        home.recentList = out
    }
    function addRecent(path) {
        var paths = Db.get("recent", []), out = [path]
        for (var i = 0; i < paths.length && out.length < 30; i++) if (paths[i] !== path) out.push(paths[i])
        Db.set("recent", out)
        loadRecent()
    }
    function forgetRecent(path) {
        var paths = Db.get("recent", []), out = []
        for (var i = 0; i < paths.length; i++) if (paths[i] !== path) out.push(paths[i])
        Db.set("recent", out)
        loadRecent()
    }

    // ---- actions -----------------------------------------------------------------------
    function openFile(entry, page, find) {
        current = entry
        searchPage.open = false
        shown = entry.type === "pdf" || entry.type === "xlsx" ? entry.type : "doc"
        if (entry.type === "pdf") {
            if (!pdfView.open(entry.path, entry.name, page || 0, find || "")) { toast(docs.pdfError()); return }
            view = "pdf"
        } else if (entry.type === "xlsx") {
            if (!workbookView.open(entry.path, entry.name)) { toast("Could not open this workbook"); return }
            view = "xlsx"
        } else {
            if (!docView.open(entry.path, find || "")) { toast(docView.editor.error); return }
            view = "doc"
        }
        addRecent(entry.path)
    }
    function closeViewer() {
        if (view === "doc" && docView.editor.modified) { unsaved.open = true; return }
        if (view === "pdf") pdfView.close()
        if (view === "xlsx") workbookView.close()
        view = "home"
        loadRecent()
        home.reloadFolder()
    }
    function openSearch(q) { searchPage.query = q; searchPage.open = true }
    function newDocument() {
        input.mode = "new"; input.title = "New document"; input.action = "Create"; input.showTypes = true
        input.type = Db.get("newType", "docx"); input.text = "Untitled"; input.open = true
    }
    function saveAsDialog() {
        input.mode = "saveas"; input.title = "Save a copy as"; input.action = "Save"; input.showTypes = true
        input.type = docView.editor.type; input.text = docView.editor.path.replace(/^.*\//, "").replace(/\.[^.]*$/, ""); input.open = true
    }
    function toast(msg) { toastText.text = msg; toastBox.opacity = 1; toastTimer.restart() }

    // ---- screens -----------------------------------------------------------------------
    HomePage {
        id: home
        anchors.fill: parent
        onOpenFile: app.openFile(entry)
        onFileMenu: { menu.entry = entry; menu.open = true }
    }

    Item {
        id: viewer
        width: parent.width; height: parent.height
        x: app.view === "home" ? width : 0
        visible: x < width
        Behavior on x { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        PdfView { id: pdfView; anchors.fill: parent; visible: app.shown === "pdf"; onBack: app.closeViewer() }
        WorkbookView { id: workbookView; anchors.fill: parent; visible: app.shown === "xlsx"; onBack: app.closeViewer(); onSaved: app.addRecent(path) }
        DocView { id: docView; anchors.fill: parent; visible: app.shown === "doc"; onBack: app.closeViewer(); onSaved: app.addRecent(path) }
    }

    SearchPage { id: searchPage; width: parent.width; height: parent.height; onOpenFile: app.openFile(entry, page, find) }

    // New / save as / rename
    InputSheet {
        id: input
        property string mode
        onAccepted: {
            open = false
            if (mode === "new") {
                Db.set("newType", type)
                var p = docView.editor.create(docs.documentsFolder, text, type)
                if (!p) { app.toast(docView.editor.error); return }
                app.current = docs.info(p); app.shown = "doc"; app.view = "doc"; app.addRecent(p); docs.scan()
                docView.startEditing()
            } else if (mode === "saveas") {
                var dir = docView.editor.path.replace(/\/[^\/]*$/, "")
                var s = docView.editor.saveAs(dir, text, type)
                if (s) { app.toast("Saved as " + s.replace(/^.*\//, "")); app.addRecent(s); docs.scan() } else app.toast(docView.editor.error)
            } else if (mode === "rename") {
                var r = docs.rename(menu.entry.path, text)
                if (r) { app.forgetRecent(menu.entry.path); app.toast("Renamed"); docs.scan(); app.loadRecent(); home.reloadFolder() }
                else app.toast("Couldn't rename: the name is taken or not allowed")
            }
        }
    }

    // Long-press menu
    Sheet {
        id: menu
        property variant entry
        cardHeight: 210
        onDismissed: open = false
        Column {
            y: 22; width: parent.width
            Text { x: 20; width: parent.width - 40; elide: Text.ElideRight; color: T.text; font.pixelSize: 18; font.bold: true
                   text: menu.entry ? menu.entry.file : "" }
            Item { width: 1; height: 8 }
            Repeater {
                model: [["rename", "Rename"], ["trash", "Delete"]]
                Item {
                    width: parent.width; height: 52
                    Rectangle { anchors.fill: parent; color: "white"; opacity: mma.pressed ? 0.06 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } } }
                    Image { x: 20; anchors.verticalCenter: parent.verticalCenter; source: "../icons/" + modelData[0] + ".svg"
                            width: 22; height: 22; sourceSize.width: 22; sourceSize.height: 22 }
                    Text { x: 58; anchors.verticalCenter: parent.verticalCenter; text: modelData[1]; font.pixelSize: 16
                           color: index === 1 ? "#ff7a6b" : T.text }
                    MouseArea { id: mma; anchors.fill: parent; onClicked: {
                        menu.open = false
                        if (index === 0) { input.mode = "rename"; input.title = "Rename"; input.action = "Rename"; input.showTypes = false
                                           input.text = menu.entry.name; input.open = true }
                        else { confirmDelete.message = menu.entry.file + " will be deleted from the phone."; confirmDelete.open = true }
                    } }
                }
            }
        }
    }
    AskDialog {
        id: confirmDelete
        title: "Delete this document?"
        buttons: ["Delete", "Cancel"]
        onChosen: if (index === 0) {
            if (docs.remove(menu.entry.path)) { app.forgetRecent(menu.entry.path); home.reloadFolder(); app.toast("Deleted") }
            else app.toast("Couldn't delete it")
        }
    }
    AskDialog {
        id: unsaved
        title: "Save your changes?"
        message: "This document has edits that aren't saved yet."
        buttons: ["Save", "Discard", "Cancel"]
        onChosen: {
            if (index === 0) { if (!docView.editor.save()) { app.toast(docView.editor.error); return } }
            if (index === 2) return
            docView.editor.markSaved()
            app.closeViewer()
        }
    }

    // ---- toast -----------------------------------------------------------------------
    Rectangle {
        id: toastBox
        z: 100
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: 90
        width: Math.min(parent.width - 32, toastText.paintedWidth + 32); height: toastText.paintedHeight + 20
        radius: 14; color: "#f02a2d38"
        opacity: 0; visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        Text { id: toastMeasure; visible: false; textFormat: Text.PlainText; text: toastText.text; font.pixelSize: 14 }
        Text { id: toastText; textFormat: Text.PlainText; anchors.centerIn: parent; width: Math.min(app.width - 64, toastMeasure.paintedWidth + 1)
               wrapMode: Text.WordWrap; color: T.text; font.pixelSize: 14; horizontalAlignment: Text.AlignHCenter }
        Timer { id: toastTimer; interval: 2800; onTriggered: toastBox.opacity = 0 }
    }

    // ---- start -----------------------------------------------------------------------
    Component.onCompleted: {
        loadRecent()
        docs.scan()
        // Screenshot helpers
        var t = argValue("--tab", "")
        if (t) home.tab = t === "all" ? 1 : t === "folders" ? 2 : 0
        var o = argValue("--open", "")
        if (o) {
            if (o.charAt(0) !== "/") o = docs.documentsFolder + "/" + o
            openFile(docs.info(o), parseInt(argValue("--page", "0")), argValue("--find", ""))
            if (arg("--edit") >= 0) docView.startEditing()
            if (arg("--reading") >= 0) pdfView.reading = true
            if (arg("--zoom") >= 0) { pdfView.zoom = 2; pdfView.queueSharpen() }
        }
        var q = argValue("--search", "")
        if (q) openSearch(q)
        if (arg("--new") >= 0) newDocument()
        if (arg("--menu") >= 0 && home.recentList.length) { menu.entry = home.recentList[0]; menu.open = true }
    }
}
