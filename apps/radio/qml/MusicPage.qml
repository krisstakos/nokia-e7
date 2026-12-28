import QtQuick 1.1
import "T.js" as T

Item {
    id: page
    property variant tracks              // ListModel from main
    property string folder
    property bool recursive
    property int currentIndex: -1
    property bool playing
    property bool landscape
    signal chooseFolder()
    signal playTrack(int index)
    signal shuffleAll()
    signal openTransmitter()
    signal toggleTransmitter()

    function totalTime() {
        var s = 0
        for (var i = 0; i < tracks.count; i++) s += tracks.get(i).duration
        var h = Math.floor(s / 3600), m = Math.round((s % 3600) / 60)
        return h ? h + " h " + m + " min" : m + " min"
    }

    property real headerWidth: landscape ? Math.round(width * 0.5) : width
    Component {
        id: headerComp
        Column {
            width: page.headerWidth
            spacing: 12
            // Folder card.
            Rectangle {
                x: 16; width: parent.width - 32; height: 96; radius: 18
                gradient: Gradient {
                    GradientStop { position: 0; color: "#2b2f3d" }
                    GradientStop { position: 1; color: "#1b1d26" }
                }
                Rectangle {
                    id: fIcon
                    x: 16; anchors.verticalCenter: parent.verticalCenter
                    width: 56; height: 56; radius: 14
                    gradient: Gradient { GradientStop { position: 0; color: T.accent } GradientStop { position: 1; color: T.accent2 } }
                    Image { anchors.centerIn: parent; source: "../icons/folder.svg"; width: 28; height: 28; sourceSize.width: 28; sourceSize.height: 28 }
                }
                Column {
                    anchors { left: fIcon.right; leftMargin: 14; right: change.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                    spacing: 3
                    Text { width: parent.width; elide: Text.ElideRight; text: page.folder ? library.displayName(page.folder) : "No folder"
                           color: T.text; font.pixelSize: 19; font.bold: true }
                    Text { width: parent.width; elide: Text.ElideRight; color: T.sub; font.pixelSize: 13
                           text: page.tracks.count + (page.tracks.count === 1 ? " song" : " songs") + (page.tracks.count ? "  ·  " + page.totalTime() : "") }
                    Text { width: parent.width; elide: Text.ElideLeft; color: "#5f667a"; font.pixelSize: 11
                           text: page.folder.replace(/^.*\/E\//, "E:/") + (page.recursive ? "  + subfolders" : "") }
                }
                Chip { id: change; anchors.right: parent.right; anchors.rightMargin: 14; anchors.verticalCenter: parent.verticalCenter
                       text: "Change"; onClicked: page.chooseFolder() }
            }
            Row {
                x: 16; spacing: 10
                PrimaryButton { text: "Shuffle"; icon: "shuffle"; width: (page.headerWidth - 42) / 2; enabled: page.tracks.count > 0; onClicked: page.shuffleAll() }
                PrimaryButton { text: "Play"; icon: "play"; secondary: true; width: (page.headerWidth - 42) / 2; enabled: page.tracks.count > 0; onClicked: page.playTrack(0) }
            }
            // Transmitter strip.
            Rectangle {
                x: 16; width: parent.width - 32; height: 64; radius: 16
                color: fmtx.enabled ? "#12352b" : T.surface
                border.width: 1; border.color: fmtx.enabled ? "#2a7a5f" : T.line
                Behavior on color { ColorAnimation { duration: 200 } }
                Rectangle {
                    id: txIcon
                    x: 12; anchors.verticalCenter: parent.verticalCenter
                    width: 40; height: 40; radius: 20
                    color: fmtx.enabled ? T.onAir : T.surface2
                    Image { anchors.centerIn: parent; source: "../icons/tx.svg"; width: 22; height: 22; sourceSize.width: 22; sourceSize.height: 22 }
                }
                Column {
                    anchors { left: txIcon.right; leftMargin: 12; right: txSwitch.left; rightMargin: 8; verticalCenter: parent.verticalCenter }
                    spacing: 2
                    Text { width: parent.width; elide: Text.ElideRight; text: page.landscape ? "Car radio" : "Play through car radio"; color: T.text; font.pixelSize: 15; font.bold: true }
                    Text { width: parent.width; elide: Text.ElideRight; font.pixelSize: 13
                           color: fmtx.enabled ? T.onAir : T.sub
                           text: fmtx.enabled ? "On air · " + T.mhz(fmtx.frequency) + " MHz" : "FM transmitter · " + T.mhz(fmtx.frequency) + " MHz" }
                }
                MouseArea { anchors.fill: parent; onClicked: page.openTransmitter() }
                Toggle { id: txSwitch; anchors.right: parent.right; anchors.rightMargin: 14; anchors.verticalCenter: parent.verticalCenter
                         checked: fmtx.enabled; onToggled: page.toggleTransmitter() }
            }
            Item { width: 1; height: 2 }
        }
    }
    Flickable {
        visible: page.landscape
        width: page.headerWidth; height: parent.height
        contentHeight: side.height + 12
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        Loader { id: side; sourceComponent: page.landscape ? headerComp : undefined }
    }

    ListView {
        id: list
        anchors { fill: parent; leftMargin: page.landscape ? page.headerWidth - 6 : 0 }
        clip: true
        model: page.tracks
        cacheBuffer: 600
        header: page.landscape ? null : headerComp
        delegate: Item {
            id: row
            width: list.width; height: 60
            property bool current: index === page.currentIndex
            Rectangle { anchors.fill: parent; color: "white"; opacity: rowMa.pressed ? 0.06 : 0
                         Behavior on opacity { NumberAnimation { duration: 120 } } }
            MouseArea { id: rowMa; anchors.fill: parent; onClicked: page.playTrack(index) }
            Item {
                id: num
                x: 12; width: 32; height: parent.height
                Text { anchors.centerIn: parent; visible: !row.current; text: index + 1; color: T.sub; font.pixelSize: 14 }
                Eq { anchors.centerIn: parent; visible: row.current; running: page.playing; color: T.accent; barHeight: 14 }
            }
            Column {
                anchors { left: num.right; leftMargin: 8; right: dur.left; rightMargin: 10; verticalCenter: parent.verticalCenter }
                spacing: 3
                Text { width: parent.width; elide: Text.ElideRight; text: model.title
                       color: row.current ? T.accent : T.text; font.pixelSize: 16; font.bold: row.current }
                Text { width: parent.width; elide: Text.ElideRight; color: T.sub; font.pixelSize: 13
                       text: (model.artist || "Unknown artist") + (model.album ? "  ·  " + model.album : "") }
            }
            Text { id: dur; anchors.right: parent.right; anchors.rightMargin: 16; anchors.verticalCenter: parent.verticalCenter
                   text: model.duration ? T.clock(model.duration * 1000) : ""; color: T.sub; font.pixelSize: 13 }
        }
        footer: Column {
            width: list.width
            Item { width: 1; height: 12 }
            Text {
                visible: page.tracks.count === 0
                x: 32; width: parent.width - 64
                horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                color: T.sub; font.pixelSize: 15
                text: "No music in this folder. Tap Change to pick the folder with your songs."
            }
            Item { width: 1; height: 16 }
        }
    }
}
