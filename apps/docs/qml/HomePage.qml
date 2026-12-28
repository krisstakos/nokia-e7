import QtQuick 1.1
import "T.js" as T

Item {
    id: home
    property int tab: 0                  // 0 recent, 1 all, 2 folders
    property string filter: ""           // "", pdf, docx, odt, txt, xlsx
    property string folder: ""
    property variant recentList: []
    property variant files: []
    signal openFile(variant entry)
    signal fileMenu(variant entry)

    function refresh() {
        var src = tab === 0 ? recentList : docs.allFiles
        var out = []
        for (var i = 0; i < src.length; i++) if (!filter || src[i].type === filter) out.push(src[i])
        if (tab === 1) out.sort(function(a, b) { return b.modified - a.modified })
        files = out
    }
    onTabChanged: { refresh(); if (tab === 2 && !folder) folder = docs.documentsFolder; list.positionViewAtBeginning() }
    onFilterChanged: refresh()
    onRecentListChanged: refresh()
    Connections { target: docs; onScanned: home.refresh() }

    property variant folderItems: tab === 2 && folder ? docs.listDir(folder) : []
    function reloadFolder() { var f = folder; folder = ""; folder = f }

    // ---- header -------------------------------------------------------------------
    Item {
        id: header
        width: parent.width; height: 64
        Row {
            x: 20; anchors.verticalCenter: parent.verticalCenter
            spacing: 10
            Image { source: "../appicon.svg"; width: 32; height: 32; sourceSize.width: 32; sourceSize.height: 32; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "Docs"; color: T.text; font.pixelSize: 26; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
        }
        IconButton { anchors.right: parent.right; anchors.rightMargin: 8; anchors.verticalCenter: parent.verticalCenter
                     icon: "search"; onClicked: app.openSearch("") }
    }

    // Search field look-alike: tapping it opens search.
    Rectangle {
        id: fakeSearch
        anchors { top: header.bottom; left: parent.left; right: parent.right; margins: 16; topMargin: 0 }
        height: 44; radius: 22; color: T.surface2
        Row {
            x: 16; anchors.verticalCenter: parent.verticalCenter; spacing: 10
            Image { source: "../icons/search.svg"; width: 18; height: 18; sourceSize.width: 18; sourceSize.height: 18; opacity: 0.6; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "Search names and text inside files"; color: T.sub; font.pixelSize: 15; anchors.verticalCenter: parent.verticalCenter }
        }
        MouseArea { anchors.fill: parent; onClicked: app.openSearch("") }
    }

    // Segmented tabs
    Rectangle {
        id: tabs
        anchors { top: fakeSearch.bottom; topMargin: 14; left: parent.left; right: parent.right; leftMargin: 16; rightMargin: 16 }
        height: 40; radius: 20; color: T.surface
        Rectangle {
            width: (parent.width - 8) / 3; height: parent.height - 8; y: 4; radius: 16
            x: 4 + home.tab * width
            Behavior on x { NumberAnimation { duration: 200; easing.type: Easing.OutCubic } }
            gradient: Gradient { GradientStop { position: 0; color: "#2f3a55" } GradientStop { position: 1; color: "#283149" } }
        }
        Row {
            x: 4
            Repeater {
                model: ["Recent", "All files", "Folders"]
                Item {
                    width: (tabs.width - 8) / 3; height: tabs.height
                    Text { anchors.centerIn: parent; text: modelData; font.pixelSize: 15; font.bold: home.tab === index
                           color: home.tab === index ? T.text : T.sub }
                    MouseArea { anchors.fill: parent; onClicked: home.tab = index }
                }
            }
        }
    }

    // Type filter
    Flickable {
        id: chips
        anchors { top: tabs.bottom; topMargin: 12; left: parent.left; right: parent.right }
        height: home.tab === 2 ? 0 : 34; visible: home.tab !== 2
        contentWidth: chipRow.width + 32; clip: true
        flickableDirection: Flickable.HorizontalFlick
        Row {
            id: chipRow; x: 16; spacing: 8
            Repeater {
                model: [["", "All"], ["pdf", "PDF"], ["docx", "Word"], ["odt", "ODT"], ["txt", "Text"], ["xlsx", "Excel"]]
                Chip { text: modelData[1]; selected: home.filter === modelData[0]; onClicked: home.filter = modelData[0] }
            }
        }
    }

    // Breadcrumb for folders
    Item {
        id: crumb
        anchors { top: tabs.bottom; topMargin: 6; left: parent.left; right: parent.right }
        height: home.tab === 2 ? 44 : 0; visible: home.tab === 2
        IconButton { id: upBtn; x: 6; anchors.verticalCenter: parent.verticalCenter; icon: "back"
                     enabled: docs.parentOf(home.folder) !== ""
                     onClicked: home.folder = docs.parentOf(home.folder) }
        Text { anchors { left: upBtn.right; right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
               elide: Text.ElideLeft; color: T.text; font.pixelSize: 15
               text: home.folder.replace(/^.*\/E(\/|$)/, "E:/").replace(/\/$/, "").replace(/^E:$/, "E:/").split("/").join("  ›  ") }
    }

    ListView {
        id: list
        anchors { top: home.tab === 2 ? crumb.bottom : chips.bottom; topMargin: 8; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        model: home.tab === 2 ? home.folderItems : home.files
        delegate: FileRow {
            entry: modelData
            onClicked: modelData.isDir ? home.folder = modelData.path : home.openFile(modelData)
            onHeld: if (!modelData.isDir) home.fileMenu(modelData)
            extra: home.tab === 2 ? "" : modelData.folder
        }
        footer: Item { width: 1; height: 90 }
    }

    // Empty states
    Column {
        anchors.centerIn: list
        spacing: 10
        visible: list.count === 0
        Image { anchors.horizontalCenter: parent.horizontalCenter; source: "../icons/" + (home.tab === 0 ? "clock" : "page") + ".svg"
                width: 48; height: 48; sourceSize.width: 48; sourceSize.height: 48; opacity: 0.35 }
        Text { anchors.horizontalCenter: parent.horizontalCenter; color: T.sub; font.pixelSize: 15; horizontalAlignment: Text.AlignHCenter
               text: docs.scanning && home.tab === 1 ? "Looking for documents…"
                   : home.tab === 0 ? "Documents you open show up here" : home.tab === 1 ? "No documents found" : "Empty folder" }
        Spinner { anchors.horizontalCenter: parent.horizontalCenter; visible: docs.scanning && home.tab === 1 }
    }

    // New document
    Rectangle {
        anchors { right: parent.right; bottom: parent.bottom; margins: 20 }
        width: 58; height: 58; radius: 29
        gradient: Gradient { GradientStop { position: 0; color: T.accent } GradientStop { position: 1; color: T.accent2 } }
        Image { anchors.centerIn: parent; source: "../icons/plus.svg"; width: 26; height: 26; sourceSize.width: 26; sourceSize.height: 26 }
        opacity: fabMa.pressed ? 0.8 : 1
        scale: fabMa.pressed ? 0.94 : 1
        Behavior on opacity { NumberAnimation { duration: 120 } }
        Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutQuad } }
        MouseArea { id: fabMa; anchors.fill: parent; onClicked: app.newDocument() }
    }
}
