import QtQuick 1.1
import QtMultimediaKit 1.1

Rectangle {
    id: root
    width: 640; height: 360
    color: "#0f1218"

    property bool playerPage: false
    property bool showInfo: true
    property bool showLog: false
    property string playerError: ""
    property bool kick: false           // briefly unset the source to make the player reconnect
    Timer { id: unkick; interval: 400; onTriggered: root.kick = false }

    function statusName(s) {
        if (s == Video.NoMedia) return "no media"
        if (s == Video.Loading) return "loading"
        if (s == Video.Loaded) return "loaded"
        if (s == Video.Buffering) return "buffering"
        if (s == Video.Stalled) return "STALLED"
        if (s == Video.Buffered) return "playing (buffered)"
        if (s == Video.EndOfMedia) return "end of media"
        if (s == Video.InvalidMedia) return "INVALID MEDIA"
        return "unknown"
    }

    Connections {
        target: engine
        onAutoPlay: { engine.playVariant(0); root.playerPage = true }
    }

    // ---------------- setup page ----------------
    Item {
        anchors.fill: parent
        visible: !root.playerPage

        Column {
            id: top
            anchors { left: parent.left; right: parent.right; top: parent.top; margins: 10 }
            spacing: 8

            Text { text: "HLS hardware playback test"; color: "white"; font.pixelSize: 20; font.bold: true }

            Rectangle {
                width: parent.width; height: 40; radius: 6
                color: "#1b2029"; border.color: urlInput.activeFocus ? "#3b82f6" : "#3d4452"
                TextInput {
                    id: urlInput
                    anchors { fill: parent; leftMargin: 8; rightMargin: 8; topMargin: 9 }
                    color: "white"; font.pixelSize: 16
                    text: "http://test-streams.mux.dev/x36xhzz/x36xhzz.m3u8"
                    autoScroll: true
                    inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoPredictiveText
                    onAccepted: engine.load(text)
                }
                MouseArea {
                    anchors.fill: parent
                    onClicked: { urlInput.forceActiveFocus(); urlInput.openSoftwareInputPanel() }
                }
            }

            Row {
                spacing: 6
                Btn { text: "Mux 240–1080p"; onClicked: urlInput.text = "http://test-streams.mux.dev/x36xhzz/x36xhzz.m3u8" }
                Btn { text: "Vodobox 144–720p"; onClicked: urlInput.text = "http://sample.vodobox.net/skate_phantom_flex_4k/skate_phantom_flex_4k.m3u8" }
                Btn { text: "Apple bipbop"; onClicked: urlInput.text = "http://devimages.apple.com/iphone/samples/bipbop/bipbopall.m3u8" }
                Btn { text: "Load"; on: true; onClicked: engine.load(urlInput.text) }
            }

            Row {
                spacing: 6
                Text { text: "AAC as:"; color: "#9aa4b2"; font.pixelSize: 15; anchors.verticalCenter: parent.verticalCenter }
                Btn { text: "LATM"; on: engine.latm; onClicked: engine.latm = true }
                Btn { text: "generic"; on: !engine.latm; onClicked: engine.latm = false }
                Text { text: "  Burst:"; color: "#9aa4b2"; font.pixelSize: 15; anchors.verticalCenter: parent.verticalCenter }
                Btn { text: "1 s"; on: engine.burstMs == 1000; onClicked: engine.burstMs = 1000 }
                Btn { text: "3 s"; on: engine.burstMs == 3000; onClicked: engine.burstMs = 3000 }
                Btn { text: "6 s"; on: engine.burstMs == 6000; onClicked: engine.burstMs = 6000 }
            }

            Text { text: engine.status; color: "#fbbf24"; font.pixelSize: 15; width: parent.width; elide: Text.ElideRight }
        }

        ListView {
            anchors { left: parent.left; right: parent.right; top: top.bottom; bottom: parent.bottom; margins: 10 }
            clip: true
            spacing: 4
            model: engine.variants
            delegate: Rectangle {
                width: ListView.view.width; height: 40; radius: 6
                color: vm.pressed ? "#3b82f6" : "#1b2029"
                Text { anchors { left: parent.left; leftMargin: 10; verticalCenter: parent.verticalCenter }
                       text: modelData; color: "white"; font.pixelSize: 16 }
                MouseArea { id: vm; anchors.fill: parent
                            onClicked: { engine.playVariant(index); root.playerPage = true } }
            }
        }
    }

    // ---------------- player page ----------------
    Rectangle {
        anchors.fill: parent
        color: "black"
        visible: root.playerPage

        Video {
            id: video
            anchors.fill: parent
            fillMode: Video.PreserveAspectFit
            source: root.playerPage && !root.kick ? engine.playerUrl : ""
            onError: root.playerError = errorString
            // Mobility 1.1's Video has no autoPlay
            onSourceChanged: { root.playerError = ""; if (source != "") play(); else stop() }
        }

        MouseArea { anchors.fill: parent; onClicked: root.showInfo = !root.showInfo }

        Rectangle {
            visible: root.showInfo
            anchors { left: parent.left; right: parent.right; top: parent.top }
            height: info.height + 16
            color: "#c0000000"
            Column {
                id: info
                x: 8; y: 8; width: parent.width - 16
                spacing: 2
                Text { width: parent.width; color: "#fbbf24"; font.pixelSize: 14; elide: Text.ElideRight; text: engine.status }
                Text { width: parent.width; color: "white"; font.pixelSize: 14; elide: Text.ElideRight; text: engine.videoInfo }
                Text { width: parent.width; color: "white"; font.pixelSize: 14; elide: Text.ElideRight; text: engine.audioInfo }
                Text { width: parent.width; color: "#9aa4b2"; font.pixelSize: 13; wrapMode: Text.WordWrap; text: engine.netInfo }
                Text { width: parent.width; color: "#93c5fd"; font.pixelSize: 14; elide: Text.ElideRight
                       text: "RTSP: " + engine.rtspState + "   ·   player: " + root.statusName(video.status) +
                             (video.bufferProgress > 0 && video.bufferProgress < 1 ? " " + Math.round(video.bufferProgress * 100) + "%" : "") +
                             (video.hasVideo ? " · video" : "") + (video.hasAudio ? " · audio" : "") }
                Text { width: parent.width; color: "#f87171"; font.pixelSize: 14; wrapMode: Text.WordWrap
                       visible: root.playerError != ""; text: "Player error: " + root.playerError }
            }
        }

        Text {
            visible: root.showLog
            anchors { left: parent.left; right: parent.right; bottom: buttons.top; margins: 6 }
            height: 170
            clip: true
            color: "#d1d5db"; font.pixelSize: 11; wrapMode: Text.WrapAnywhere
            verticalAlignment: Text.AlignBottom
            text: appLog.text
            Rectangle { anchors.fill: parent; color: "#c0000000"; z: -1 }
        }

        Row {
            id: buttons
            visible: root.showInfo
            anchors { bottom: parent.bottom; horizontalCenter: parent.horizontalCenter; bottomMargin: 8 }
            spacing: 6
            Btn { text: "Back"; onClicked: { root.playerPage = false; engine.stop() } }
            Btn { text: "Retry player"; onClicked: { root.kick = true; unkick.restart() } }
            Btn { text: "RealPlayer"; onClicked: Qt.openUrlExternally(engine.rtspUrl) }
            Btn { text: "Save segment"; onClicked: engine.saveSegment() }
            Btn { text: "Log"; on: root.showLog; onClicked: root.showLog = !root.showLog }
        }
    }
}
