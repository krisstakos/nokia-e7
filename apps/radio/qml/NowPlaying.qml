import QtQuick 1.1
import "T.js" as T

// Full-screen player that slides up over everything.
Rectangle {
    id: np
    property bool open
    property bool landscape: width > height
    property string mode               // net | fm | music
    property string title
    property string subtitle
    property string art
    property string artLabel
    property bool playing
    property bool busy
    property bool favorite
    property bool speaker
    signal toggleSpeaker()
    property bool shuffle
    property bool repeat
    property string info                // small badge line (bitrate, RDS…)
    signal close()
    signal toggle()
    signal next()
    signal prev()
    signal toggleFavorite()
    signal toggleShuffle()
    signal toggleRepeat()
    signal openTransmitter()
    signal toggleTransmitter()
    signal txStep(int delta)

    color: T.bg
    y: open ? 0 : height
    visible: y < height
    Behavior on y { NumberAnimation { duration: 280; easing.type: Easing.OutCubic } }
    MouseArea { anchors.fill: parent }        // swallow taps

    // Colour wash from the artwork.
    Rectangle {
        width: parent.width; height: parent.height * 0.75
        gradient: Gradient {
            GradientStop { position: 0; color: Qt.darker(T.tileBottom(np.art), 1.3) }
            GradientStop { position: 1; color: T.bg }
        }
        opacity: 0.85
    }

    // ---- header ----
    Item {
        id: header
        width: parent.width; height: 52
        IconButton { x: 6; anchors.verticalCenter: parent.verticalCenter; icon: "down"; onClicked: np.close() }
        Column {
            anchors.centerIn: parent
            Text { anchors.horizontalCenter: parent.horizontalCenter; text: "NOW PLAYING"; color: "#b0ffffff"; font.pixelSize: 11; font.bold: true; font.letterSpacing: 1.5 }
            Text { anchors.horizontalCenter: parent.horizontalCenter; color: T.text; font.pixelSize: 13
                   text: np.mode === "fm" ? "FM radio" : np.mode === "net" ? "Internet radio" : "Music" }
        }
        Row {
            anchors.right: parent.right; anchors.rightMargin: 6; anchors.verticalCenter: parent.verticalCenter
            // Where the sound goes: the icon shows the current output.
            IconButton { icon: np.speaker ? "volume" : "headphones"; size: 22; active: np.speaker; onClicked: np.toggleSpeaker() }
            IconButton { visible: np.mode === "net"; icon: np.favorite ? "heart" : "heart-outline"; size: 22; onClicked: np.toggleFavorite() }
        }
    }

    // ---- artwork ----
    Tile {
        id: art
        property real side: np.landscape ? Math.min(np.height - header.height - 24, np.width * 0.4) : Math.min(np.width - 64, np.height * 0.4)
        width: side; height: side
        x: np.landscape ? 24 : (np.width - side) / 2
        y: header.height + (np.landscape ? 4 : 12)
        name: np.art
        label: np.artLabel || T.initials(np.art)
        fontScale: np.artLabel.length > 3 ? 0.24 : 0.32
        Rectangle {    // LIVE badge
            visible: np.mode !== "music"
            anchors { left: parent.left; top: parent.top; margins: 12 }
            width: liveText.width + 16; height: 22; radius: 11
            color: "#e8e5333c"
            Text { id: liveText; anchors.centerIn: parent; text: "● LIVE"; color: "white"; font.pixelSize: 11; font.bold: true }
        }
    }

    // ---- info + controls ----
    Column {
        id: controls
        x: np.landscape ? art.x + art.width + 24 : 28
        y: np.landscape ? header.height : art.y + art.height + 22
        width: np.landscape ? np.width - x - 24 : np.width - 56
        spacing: 10

        Column {
            width: parent.width
            spacing: 4
            Text { width: parent.width; elide: Text.ElideRight; text: np.title; color: T.text; font.pixelSize: 22; font.bold: true }
            Text { width: parent.width; elide: Text.ElideRight; text: np.subtitle; color: "#c8ccd8"; font.pixelSize: 15 }
            Text { width: parent.width; elide: Text.ElideRight; text: np.info; color: T.sub; font.pixelSize: 12; visible: text !== "" }
        }
        // Progress (music) / buffer (net).
        Column {
            width: parent.width
            visible: np.mode === "music"
            Slider {
                width: parent.width
                value: music.duration > 0 ? music.position / music.duration : 0
                onMoved: music.seek(value * music.duration)
            }
            Item {
                width: parent.width; height: 16
                Text { text: T.clock(music.position); color: T.sub; font.pixelSize: 12 }
                Text { anchors.right: parent.right; text: "-" + T.clock(music.duration - music.position); color: T.sub; font.pixelSize: 12 }
            }
        }
        // Transport.
        Item {
            width: parent.width; height: 76
            Row {
                anchors.centerIn: parent
                spacing: np.mode === "music" ? 14 : 30
                IconButton { visible: np.mode === "music"; icon: "shuffle"; size: 20; opacity: np.shuffle ? 1 : 0.4; active: np.shuffle
                             anchors.verticalCenter: parent.verticalCenter; onClicked: np.toggleShuffle() }
                IconButton { icon: np.mode === "fm" ? "seekdown" : "prev"; size: 26; anchors.verticalCenter: parent.verticalCenter; onClicked: np.prev() }
                Round { icon: np.playing ? "pause" : "play"; size: 72; hot: true; busy: np.busy; onClicked: np.toggle() }
                IconButton { icon: np.mode === "fm" ? "seekup" : "next"; size: 26; anchors.verticalCenter: parent.verticalCenter; onClicked: np.next() }
                IconButton { visible: np.mode === "music"; icon: "repeat"; size: 20; opacity: np.repeat ? 1 : 0.4; active: np.repeat
                             anchors.verticalCenter: parent.verticalCenter; onClicked: np.toggleRepeat() }
            }
        }
        // Transmitter card (not while listening to FM: the chip can't do both).
        Rectangle {
            width: parent.width; height: 72; radius: 18
            visible: np.mode !== "fm"
            color: fmtx.enabled ? "#cc12352b" : "#cc1a1c24"
            border.width: 1; border.color: fmtx.enabled ? "#2a7a5f" : "#33ffffff"
            MouseArea { anchors.fill: parent; onClicked: np.openTransmitter() }
            Rectangle {
                id: txDot
                x: 14; anchors.verticalCenter: parent.verticalCenter
                width: 40; height: 40; radius: 20
                color: fmtx.enabled ? T.onAir : "#2a2d38"
                Image { anchors.centerIn: parent; source: "../icons/tx.svg"; width: 22; height: 22; sourceSize.width: 22; sourceSize.height: 22 }
            }
            Column {
                anchors { left: txDot.right; leftMargin: 12; verticalCenter: parent.verticalCenter }
                Text { text: fmtx.enabled ? "ON AIR" : "FM TRANSMITTER"; color: fmtx.enabled ? T.onAir : T.sub
                       font.pixelSize: 11; font.bold: true; font.letterSpacing: 1 }
                Row {
                    Text { id: txf; text: T.mhz(fmtx.frequency); color: T.text; font.pixelSize: 20; font.bold: true }
                    Text { text: " MHz"; color: T.sub; font.pixelSize: 12; anchors.baseline: txf.baseline }
                }
            }
            Row {
                anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter
                spacing: 0
                IconButton { icon: "minus"; size: 18; width: 38; onClicked: np.txStep(-1) }
                IconButton { icon: "plus"; size: 18; width: 38; onClicked: np.txStep(1) }
                Item { width: 6; height: 1 }
                Toggle { anchors.verticalCenter: parent.verticalCenter; checked: fmtx.enabled; onToggled: np.toggleTransmitter() }
            }
        }
    }
}
