import QtQuick 1.1
import "T.js" as T

// One torrent: header with live numbers, then Info / Files / Trackers / Peers.
Rectangle {
    id: dp
    property string hash: ""
    property bool open: false
    property string tab: "info"
    property variant d: ({})
    ListModel { id: fileList }
    property variant trackerList: []
    property variant peerList: []
    signal menu
    color: T.bg
    anchors.fill: parent
    z: 20
    opacity: open ? 1 : 0
    visible: opacity > 0
    Behavior on opacity { NumberAnimation { duration: 180 } }

    function show(h) { if (hash !== h) fileList.clear(); hash = h; tab = "info"; refresh(); open = true }
    function refresh() {
        if (!hash) return
        d = app.details(hash)
        if (!d.hash) { open = false; return }       // removed meanwhile
        if (tab === "files") refreshFiles()
        else if (tab === "trackers") trackerList = app.trackers(hash)
        else if (tab === "peers") peerList = app.peers(hash)
    }
    function refreshFiles() {
        var files = app.files(hash)
        if (fileList.count !== files.length) {
            fileList.clear()
            for (var i = 0; i < files.length; ++i) {
                var file = files[i]
                fileList.append({ fileIndex: file.index, path: file.path, size: file.size,
                                  done: file.done, wanted: file.wanted, fullPath: file.fullPath })
            }
        } else {
            for (var j = 0; j < files.length; ++j) {
                var old = fileList.get(j)
                if (old.done !== files[j].done) fileList.setProperty(j, "done", files[j].done)
                if (old.wanted !== files[j].wanted) fileList.setProperty(j, "wanted", files[j].wanted)
            }
        }
    }
    onTabChanged: refresh()
    Connections { target: app; onTicked: if (dp.open) dp.refresh() }

    Rectangle {
        id: bar
        width: parent.width; height: 56; color: T.surface; z: 2
        IconButton { x: 4; anchors.verticalCenter: parent.verticalCenter; icon: "back"; onClicked: dp.open = false }
        Column {
            x: 52; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 52 - 100
            Text { width: parent.width; elide: Text.ElideMiddle; text: dp.d.name || ""; color: T.text; font.pixelSize: 17; font.bold: true }
            Text { width: parent.width; elide: Text.ElideRight; color: dp.d.error ? T.danger : T.sub; font.pixelSize: 12
                   text: dp.d.error ? dp.d.error : (dp.d.stateText || "") }
        }
        IconButton { anchors { right: moreBtn.left; verticalCenter: parent.verticalCenter }
                     icon: dp.d.paused || dp.d.error ? "play" : "pause"
                     onClicked: { if (icon === "play") app.resume(dp.hash); else app.pause(dp.hash); dp.refresh() } }
        IconButton { id: moreBtn; anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter }
                     icon: "more"; onClicked: dp.menu() }
    }

    // summary strip
    Rectangle {
        id: summary
        anchors.top: bar.bottom; width: parent.width; height: 40; color: T.surface
        Column {
            x: 16; width: parent.width - 32; spacing: 6
            ProgressBar { width: parent.width; value: dp.d.hasMeta ? (dp.d.wanted > 0 ? dp.d.done / dp.d.wanted : 0) : 0 }
            Row {
                spacing: 14
                Text { color: T.text; font.pixelSize: 13; font.bold: true
                       text: dp.d.hasMeta ? (dp.d.wanted > 0 ? (100 * dp.d.done / dp.d.wanted).toFixed(1) : "0") + "%" : "Metadata…" }
                Text { color: T.sub; font.pixelSize: 13; text: dp.d.hasMeta ? T.size(dp.d.done) + " of " + T.size(dp.d.wanted) : "" }
                Text { color: T.sub; font.pixelSize: 13; text: "ratio " + (dp.d.ratio !== undefined ? Number(dp.d.ratio).toFixed(2) : "0") }
            }
        }
    }

    TabBar {
        id: tabs
        anchors.top: summary.bottom; width: parent.width
        tabs: [["info", "Info"], ["files", "Files"], ["trackers", "Trackers"], ["peers", "Peers"]]
        current: dp.tab
        onPicked: dp.tab = key
    }

    Item {
        anchors { top: tabs.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }

        // ---- info ----
        Flickable {
            anchors.fill: parent; visible: dp.tab === "info"; clip: true
            contentHeight: icol.height + 24
            Column {
                id: icol
                x: 16; y: 12; width: parent.width - 32; spacing: 2
                SectionTitle { text: "Transfer" }
                InfoRow { label: "Downloaded"; value: T.size(dp.d.downloaded || 0) }
                InfoRow { label: "Uploaded"; value: T.size(dp.d.uploaded || 0) }
                InfoRow { label: "Swarm"; value: (dp.d.swarmSeeds >= 0 ? dp.d.swarmSeeds + " seeds, " + dp.d.swarmLeechers + " leechers" : "unknown")
                                                  + " · " + (dp.d.known || 0) + " known peers" }
                InfoRow { label: "Added"; value: T.when(dp.d.added) }
                InfoRow { label: "Completed"; value: T.when(dp.d.completed) }
                Item { width: 1; height: 10 }
                SectionTitle { text: "Torrent" }
                InfoRow { label: "Total size"; value: dp.d.hasMeta ? T.size(dp.d.size) + " in " + dp.d.files + (dp.d.files === 1 ? " file" : " files") : "—" }
                InfoRow { label: "Pieces"; value: dp.d.hasMeta ? dp.d.pieces + " × " + T.size(dp.d.pieceLength) : "—" }
                InfoRow { label: "Save to"; value: dp.d.saveDir || "" }
                InfoRow { label: "Info-hash"; value: dp.d.hash || "" }
                InfoRow { visible: !!dp.d.comment; label: "Comment"; value: dp.d.comment || "" }
                InfoRow { visible: !!dp.d.createdBy; label: "Created by"; value: dp.d.createdBy || "" }
                InfoRow { visible: dp.d.created > 0; label: "Created"; value: T.when(dp.d.created * 1000) }
                InfoRow { visible: !!dp.d.isPrivate; label: "Private"; value: "Yes: trackers only (no DHT / PEX)" }
                Item { width: 1; height: 10 }
                Row {
                    spacing: 10
                    PrimaryButton { secondary: true; icon: "copy"; text: "Copy magnet"; onClicked: app.copyText(dp.d.magnet) }
                    PrimaryButton { secondary: true; icon: "seq"; text: dp.d.sequential ? "Sequential: on" : "Sequential: off"
                                    onClicked: { app.setSequential(dp.hash, !dp.d.sequential); dp.refresh() } }
                }
            }
        }

        // ---- files ----
        Item {
            anchors.fill: parent; visible: dp.tab === "files"
            Rectangle {
                id: fbar; width: parent.width; height: 44; color: T.bg
                Text { x: 16; anchors.verticalCenter: parent.verticalCenter; color: T.sub; font.pixelSize: 13
                       text: fileList.count + (fileList.count === 1 ? " file" : " files") }
                Row {
                    anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                    spacing: 6
                    PrimaryButton { secondary: true; height: 34; text: "All"; onClicked: { app.setAllFilesWanted(dp.hash, true); dp.refresh() } }
                    PrimaryButton { secondary: true; height: 34; text: "None"; onClicked: { app.setAllFilesWanted(dp.hash, false); dp.refresh() } }
                }
            }
            ListView {
                anchors { top: fbar.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
                clip: true
                model: fileList
                delegate: Item {
                    width: parent ? parent.width : 300; height: 62
                    property bool full: model.size > 0 && model.done >= model.size
                    Rectangle { anchors.fill: parent; color: "white"; opacity: fma.pressed ? 0.06 : 0 }
                    Glyph { x: 16; anchors.verticalCenter: parent.verticalCenter; name: T.fileIcon(model.path); size: 22
                           opacity: model.wanted ? 0.9 : 0.35 }
                    Column {
                        x: 50; width: parent.width - 120; anchors.verticalCenter: parent.verticalCenter; spacing: 4
                        Text { width: parent.width; elide: Text.ElideMiddle; text: model.path; font.pixelSize: 14
                               color: model.wanted ? T.text : T.sub }
                        ProgressBar { width: parent.width; height: 4; value: model.size > 0 ? model.done / model.size : 1
                                      barColor: full ? T.ok : T.info }
                        Text { color: T.sub; font.pixelSize: 11
                               text: (full ? T.size(model.size) + " · tap to open" : T.size(model.done) + " / " + T.size(model.size))
                                     + (model.wanted ? "" : " · skipped") }
                    }
                    MouseArea { id: fma; anchors.fill: parent; onClicked: if (full) app.openPath(model.fullPath) }
                    Toggle { anchors { right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
                             checked: model.wanted
                             onToggled: { app.setFileWanted(dp.hash, model.fileIndex, value); dp.refresh() } }
                }
                Text { visible: !dp.d.hasMeta; anchors.centerIn: parent; color: T.sub; font.pixelSize: 14
                       text: "The file list arrives with the metadata" }
            }
        }

        // ---- trackers ----
        ListView {
            anchors.fill: parent; visible: dp.tab === "trackers"; clip: true
            model: dp.trackerList
            header: Item { width: parent ? parent.width : 300; height: 54
                PrimaryButton { x: 12; anchors.verticalCenter: parent.verticalCenter; secondary: true; height: 36; icon: "refresh"; text: "Announce now"
                                onClicked: { app.announce(dp.hash); dp.refresh() } }
                PrimaryButton { anchors { right: parent.right; rightMargin: 12; verticalCenter: parent.verticalCenter }
                                secondary: true; height: 36; icon: "plus"; text: "Add"; onClicked: dp.addTracker() } }
            delegate: Item {
                width: parent ? parent.width : 300; height: 62
                property color sc: modelData.status === "ok" ? T.ok : modelData.status === "error" ? T.danger
                                   : modelData.status === "off" || modelData.status === "idle" ? T.sub : T.warn
                Rectangle { x: 16; anchors.verticalCenter: parent.verticalCenter; width: 10; height: 10; radius: 5; color: sc }
                Column {
                    x: 36; width: parent.width - 52; anchors.verticalCenter: parent.verticalCenter; spacing: 3
                    Text { width: parent.width; elide: Text.ElideMiddle; text: modelData.url; color: T.text; font.pixelSize: 14 }
                    Text { width: parent.width; elide: Text.ElideRight; color: T.sub; font.pixelSize: 12
                           text: (modelData.message || modelData.status)
                                 + (modelData.seeds >= 0 && modelData.seeds !== undefined ? " · " + modelData.seeds + " seeds, " + modelData.leechers + " leechers" : "")
                                 + (modelData.next > 0 ? " · next in " + T.eta(modelData.next) : "") }
                }
            }
        }

        // ---- peers ----
        ListView {
            anchors.fill: parent; visible: dp.tab === "peers"; clip: true
            model: dp.peerList
            delegate: Item {
                width: parent ? parent.width : 300; height: 56
                Column {
                    x: 16; width: parent.width - 32; anchors.verticalCenter: parent.verticalCenter; spacing: 3
                    Item {
                        width: parent.width; height: 18
                        Text { text: modelData.addr; color: T.text; font.pixelSize: 14 }
                        Text { anchors.right: parent.right; text: Math.round(modelData.progress * 100) + "%"; color: T.sub; font.pixelSize: 13 }
                    }
                    Text { width: parent.width; elide: Text.ElideRight; color: T.sub; font.pixelSize: 12
                           text: (modelData.client || "unknown client") + " · ↓ " + T.rate(modelData.down) + " · ↑ " + T.rate(modelData.up)
                                 + (modelData.flags ? " · " + modelData.flags : "") }
                }
                Rectangle { anchors.bottom: parent.bottom; x: 16; width: parent.width - 32; height: 1; color: T.line }
            }
            Text { visible: dp.peerList.length === 0; anchors.centerIn: parent; color: T.sub; font.pixelSize: 14; text: "No connected peers" }
        }
    }

    signal addTracker
}
