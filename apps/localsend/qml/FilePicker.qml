import QtQuick 1.1
import "T.js" as T

// Full-screen multi-select file browser. Folders open on tap; files toggle.
Rectangle {
    id: fp
    property bool open: false
    property string path: ""             // "" = the list of places
    property variant entries: []
    property variant picked: ({})        // path -> {path, name, size, kind}
    property int pickedCount: 0
    signal done(variant items)
    color: T.bg
    anchors.fill: parent
    z: 40
    opacity: open ? 1 : 0
    visible: opacity > 0
    Behavior on opacity { NumberAnimation { duration: 180 } }

    function start(where) {
        picked = {}
        pickedCount = 0
        go(where || "")
        open = true
    }
    function go(p) {
        path = p
        entries = p === "" ? files.roots() : files.list(p)
        list.positionViewAtBeginning()
    }
    function up() {
        if (path === "") { open = false; return }
        var roots = files.roots()
        for (var i = 0; i < roots.length; i++) if (roots[i].path === path) { go(""); return }
        if (files.isRoot(path)) { go(""); return }
        go(files.parentOf(path))
    }
    function toggle(e) {
        var m = {}, k
        for (k in picked) m[k] = picked[k]
        if (m[e.path]) delete m[e.path]
        else m[e.path] = { path: e.path, name: e.name, size: e.size, kind: e.kind }
        picked = m
        var n = 0
        for (k in m) n++
        pickedCount = n
    }
    function finish() {
        var out = []
        for (var k in picked) out.push(picked[k])
        open = false
        done(out)
    }
    function title() {
        if (path === "") return "Choose files"
        var p = path.replace(/\/$/, "")
        var i = p.lastIndexOf("/")
        return i >= 0 && i < p.length - 1 ? p.substring(i + 1) : files.nativePath(path)
    }

    Rectangle {
        id: bar
        width: parent.width; height: 56; color: T.surface
        IconButton { x: 4; anchors.verticalCenter: parent.verticalCenter; icon: "back"; onClicked: fp.up() }
        Column {
            x: 52; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 180
            Text { width: parent.width; elide: Text.ElideMiddle; text: fp.title(); color: T.text; font.pixelSize: 18; font.bold: true }
            Text { visible: fp.path !== ""; width: parent.width; elide: Text.ElideMiddle; text: files.nativePath(fp.path); color: T.sub; font.pixelSize: 11 }
        }
        PrimaryButton {
            anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
            height: 38; enabled: fp.pickedCount > 0
            text: fp.pickedCount > 0 ? "Add " + fp.pickedCount : "Add"
            onClicked: fp.finish()
        }
    }

    ListView {
        id: list
        anchors { top: bar.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        model: fp.entries
        delegate: Item {
            width: list.width; height: 56
            property bool isPlace: fp.path === ""
            property bool isDir: isPlace || modelData.dir
            property bool sel: !isDir && fp.picked[modelData.path] !== undefined
            Rectangle { anchors.fill: parent; color: sel ? T.accent2 : "white"; opacity: sel ? 0.25 : (ma.pressed ? 0.06 : 0)
                Behavior on opacity { NumberAnimation { duration: 120 } } }
            Rectangle { x: 14; anchors.verticalCenter: parent.verticalCenter; width: 38; height: 38; radius: 10
                        color: isDir ? "#24403c" : T.surface2
                        Glyph { anchors.centerIn: parent; size: 20
                               name: isPlace ? modelData.icon : T.kindIcon(modelData.kind) } }
            Column {
                x: 64; width: parent.width - 120; anchors.verticalCenter: parent.verticalCenter
                Text { width: parent.width; elide: Text.ElideMiddle; text: modelData.name; color: T.text; font.pixelSize: 15 }
                Text { visible: !isDir; text: T.size(modelData.size); color: T.sub; font.pixelSize: 12 }
            }
            Glyph { visible: isDir; anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                   name: "chevron"; size: 18; opacity: 0.5 }
            Rectangle { visible: !isDir; anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                        width: 24; height: 24; radius: 6; color: sel ? T.accent : "transparent"; border.width: 2; border.color: sel ? T.accent : T.sub
                        Glyph { anchors.centerIn: parent; name: "check"; size: 16; visible: sel } }
            MouseArea { id: ma; anchors.fill: parent; onClicked: isDir ? fp.go(modelData.path) : fp.toggle(modelData) }
        }
        Text {
            visible: fp.entries.length === 0
            anchors.centerIn: parent; text: "Empty folder"; color: T.sub; font.pixelSize: 14
        }
    }
}
