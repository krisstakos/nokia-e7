import QtQuick 1.1
import "T.js" as T

// Pick the folder whose music to play (and transmit).
Rectangle {
    id: fp
    property bool open
    property string path               // "" = the drives
    property bool recursive: true
    signal picked(string path, bool recursive)
    signal close()
    color: T.bg
    y: open ? 0 : height
    visible: y < height
    Behavior on y { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
    MouseArea { anchors.fill: parent }

    ListModel { id: dirs }
    property int here: 0                // songs directly in this folder
    function go(p) {
        path = p
        dirs.clear()
        var list = p ? library.listDir(p) : library.roots
        for (var i = 0; i < list.length; i++)
            dirs.append({ song: false, name: list[i].name, path: list[i].path, tracks: list[i].tracks || 0, folders: list[i].folders || 0, artist: "" })
        var songs = p ? library.scan(p, false) : []
        here = songs.length
        for (var j = 0; j < songs.length; j++)
            dirs.append({ song: true, name: songs[j].title, path: songs[j].path, tracks: 0, folders: 0,
                          artist: (songs[j].artist || "Unknown artist") + "  ·  " + T.clock(songs[j].duration * 1000) })
    }
    function up() { go(library.parentOf(path)) }
    onOpenChanged: if (open) go(path)

    Item {
        id: header
        width: parent.width; height: 56
        IconButton { id: backBtn; x: 4; anchors.verticalCenter: parent.verticalCenter
                     icon: fp.path ? "back" : "close"; onClicked: fp.path ? fp.up() : fp.close() }
        Column {
            anchors { left: backBtn.right; leftMargin: 4; right: closeBtn.left; verticalCenter: parent.verticalCenter }
            Text { width: parent.width; elide: Text.ElideRight; color: T.text; font.pixelSize: 19; font.bold: true
                   text: fp.path ? library.displayName(fp.path) : "Choose a folder" }
            Text { width: parent.width; elide: Text.ElideLeft; color: T.sub; font.pixelSize: 12; visible: fp.path !== ""
                   text: fp.path.replace(/^.*\/E\//, "E:/").replace(/^.*\/E$/, "E:") }
        }
        IconButton { id: closeBtn; anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
                     visible: fp.path !== ""; icon: "close"; onClicked: fp.close() }
        Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: T.line }
    }

    ListView {
        id: list
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: footer.top }
        clip: true
        model: dirs
        delegate: Item {
            width: list.width; height: model.song ? 52 : 64
            Rectangle { anchors.fill: parent; color: "white"; opacity: ma.pressed ? 0.06 : 0
                         Behavior on opacity { NumberAnimation { duration: 120 } } }
            MouseArea { id: ma; anchors.fill: parent; enabled: !model.song; onClicked: fp.go(model.path) }
            // Songs: a quiet preview of what this folder holds.
            Item {
                visible: model.song
                anchors.fill: parent
                Image { x: 27; anchors.verticalCenter: parent.verticalCenter; source: "../icons/music.svg"
                        width: 18; height: 18; sourceSize.width: 18; sourceSize.height: 18; opacity: 0.35 }
                Column {
                    x: 72; width: parent.width - 88; anchors.verticalCenter: parent.verticalCenter
                    Text { width: parent.width; elide: Text.ElideRight; text: model.name; color: "#c4c8d4"; font.pixelSize: 15 }
                    Text { width: parent.width; elide: Text.ElideRight; text: model.artist; color: T.sub; font.pixelSize: 12 }
                }
            }
            Rectangle {
                id: ic
                visible: !model.song
                x: 16; anchors.verticalCenter: parent.verticalCenter
                width: 42; height: 42; radius: 12
                color: model.tracks > 0 ? "#3a2420" : T.surface2
                Image { anchors.centerIn: parent; source: fp.path ? "../icons/folder.svg" : "../icons/music.svg"
                        width: 22; height: 22; sourceSize.width: 22; sourceSize.height: 22; opacity: model.tracks > 0 ? 1 : 0.7 }
            }
            Column {
                visible: !model.song
                anchors { left: ic.right; leftMargin: 14; right: chev.left; verticalCenter: parent.verticalCenter }
                spacing: 2
                Text { width: parent.width; elide: Text.ElideRight; text: model.name; color: T.text; font.pixelSize: 16 }
                Text {
                    width: parent.width; elide: Text.ElideRight; color: model.tracks > 0 ? T.accent : T.sub; font.pixelSize: 12
                    visible: fp.path !== ""
                    text: {
                        var a = []
                        if (model.tracks) a.push(model.tracks + (model.tracks === 1 ? " song" : " songs"))
                        if (model.folders) a.push(model.folders + (model.folders === 1 ? " folder" : " folders"))
                        return a.length ? a.join("  ·  ") : "Empty"
                    }
                }
            }
            Image { id: chev; visible: !model.song; anchors.right: parent.right; anchors.rightMargin: 14; anchors.verticalCenter: parent.verticalCenter
                    source: "../icons/back.svg"; rotation: 180; width: 16; height: 16; sourceSize.width: 16; sourceSize.height: 16; opacity: 0.4 }
        }
    }

    Rectangle {
        id: footer
        anchors.bottom: parent.bottom
        width: parent.width; height: fp.path ? 124 : 0
        visible: fp.path !== ""
        color: T.surface
        Rectangle { width: parent.width; height: 1; color: T.line }
        Item {
            x: 16; y: 10; width: parent.width - 32; height: 44
            Column {
                anchors.verticalCenter: parent.verticalCenter
                Text { text: "Include subfolders"; color: T.text; font.pixelSize: 15 }
                Text { text: fp.here + (fp.here === 1 ? " song" : " songs") + " in this folder"; color: T.sub; font.pixelSize: 12 }
            }
            Toggle { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                     checked: fp.recursive; onToggled: fp.recursive = !fp.recursive }
        }
        PrimaryButton {
            x: 16; y: 64; width: parent.width - 32
            icon: "check"
            text: "Use “" + library.displayName(fp.path) + "”"
            onClicked: fp.picked(fp.path, fp.recursive)
        }
    }
}
