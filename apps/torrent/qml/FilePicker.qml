import QtQuick 1.1
import "T.js" as T

// Full-screen browser. mode "torrent": tap a .torrent file to pick it.
// mode "folder": browse, then "Use this folder".
Rectangle {
    id: fp
    property bool open: false
    property string mode: "torrent"
    property string path: ""             // "" = the list of places
    property variant entries: []
    signal picked(string path)
    color: T.bg
    anchors.fill: parent
    z: 40
    opacity: open ? 1 : 0
    visible: opacity > 0
    Behavior on opacity { NumberAnimation { duration: 180 } }

    function start(m, where) {
        mode = m
        go(where || "")
        open = true
    }
    function go(p) {
        path = p
        entries = p === "" ? files.roots() : files.list(p, mode === "folder" ? "dirs" : "torrent")
        list.positionViewAtBeginning()
    }
    function up() {
        if (path === "") { open = false; return }
        var roots = files.roots()
        for (var i = 0; i < roots.length; i++) if (roots[i].path === path) { go(""); return }
        if (files.isRoot(path)) { go(""); return }
        go(files.parentOf(path))
    }
    function title() {
        if (path === "") return mode === "folder" ? "Download folder" : "Open .torrent"
        var p = path.replace(/\/$/, "")
        var i = p.lastIndexOf("/")
        return i >= 0 && i < p.length - 1 ? p.substring(i + 1) : files.nativePath(path)
    }

    Rectangle {
        id: bar
        width: parent.width; height: 56; color: T.surface
        IconButton { x: 4; anchors.verticalCenter: parent.verticalCenter; icon: "back"; onClicked: fp.up() }
        Column {
            x: 52; anchors.verticalCenter: parent.verticalCenter; width: parent.width - (useBtn.visible ? 200 : 64)
            Text { width: parent.width; elide: Text.ElideMiddle; text: fp.title(); color: T.text; font.pixelSize: 18; font.bold: true }
            Text { visible: fp.path !== ""; width: parent.width; elide: Text.ElideMiddle; text: files.nativePath(fp.path); color: T.sub; font.pixelSize: 11 }
        }
        PrimaryButton {
            id: useBtn
            visible: fp.mode === "folder" && fp.path !== ""
            anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
            height: 38; text: "Use folder"
            onClicked: { fp.open = false; fp.picked(fp.path) }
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
            Rectangle { anchors.fill: parent; color: "white"; opacity: ma.pressed ? 0.06 : 0 }
            Rectangle { x: 14; anchors.verticalCenter: parent.verticalCenter; width: 38; height: 38; radius: 10
                        color: isDir ? "#24403c" : T.surface2
                        Glyph { anchors.centerIn: parent; size: 20; name: isPlace ? modelData.icon : isDir ? "folder" : "torrent" } }
            Column {
                x: 64; width: parent.width - 120; anchors.verticalCenter: parent.verticalCenter
                Text { width: parent.width; elide: Text.ElideMiddle; text: modelData.name; color: T.text; font.pixelSize: 15 }
                Text { visible: !isDir; text: T.size(modelData.size); color: T.sub; font.pixelSize: 12 }
            }
            Glyph { visible: isDir; anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
                   name: "chevron"; size: 18; opacity: 0.5 }
            MouseArea { id: ma; anchors.fill: parent
                        onClicked: if (isDir) fp.go(modelData.path); else { fp.open = false; fp.picked(modelData.path) } }
        }
        Text {
            visible: fp.entries.length === 0
            anchors.centerIn: parent; color: T.sub; font.pixelSize: 14
            text: fp.mode === "folder" ? "No subfolders" : "No .torrent files here"
        }
    }
}
