import QtQuick 1.1
import "T.js" as T

Item {
    id: page
    property variant presets              // ListModel {khz, name}
    property bool landscape
    property bool txOn: fmtx.enabled
    property bool scanning
    signal power()
    signal tuneTo(int khz)
    signal savePreset()
    signal removePreset(int index)
    signal scanFound(int khz, string name)

    property int shownFreq: dial.dragging ? dial.preview : fm.frequency
    property variant presetMarks: []
    Component.onCompleted: refreshMarks()
    function refreshMarks() {
        var a = []
        for (var i = 0; i < presets.count; i++) a.push(presets.get(i).khz)
        presetMarks = a
    }
    Connections { target: presets; onCountChanged: page.refreshMarks() }

    // ---- scan: seek up through the band, collecting stations ----------------------
    property int scanStart
    function startScan() {
        if (!fm.on) { page.power(); scanDelay.start(); return }
        scanning = true; scanStart = fm.frequency
        fm.tune(fm.minFrequency); scanTimer.start()
    }
    Timer { id: scanDelay; interval: 1500; onTriggered: if (fm.on) page.startScan() }
    property int lastFound: 0
    Timer {
        id: scanTimer
        interval: 700; repeat: true
        onTriggered: {
            if (!fm.on) { stop(); page.scanning = false; return }
            if (fm.seeking) return
            if (page.lastFound && fm.frequency <= page.lastFound) {    // wrapped: done
                stop(); page.scanning = false; page.lastFound = 0
                fm.tune(page.presets.count ? page.presets.get(0).khz : page.scanStart)
                return
            }
            if (page.lastFound) page.scanFound(fm.frequency, fm.stationName)
            page.lastFound = fm.frequency
            fm.seek(true)
        }
    }

    Flickable {
    id: scroller
    anchors.fill: parent
    contentHeight: page.landscape ? height : display.height + 12 + lowerCol.height + 16
    interactive: !page.landscape
    boundsBehavior: Flickable.StopAtBounds
    clip: true

    // ---- frequency display ------------------------------------------------------
    Item {
        id: display
        width: page.landscape ? page.width * 0.56 : page.width
        height: page.landscape ? page.height : controls.y + controls.height + 6

        Column {
            id: big
            anchors.horizontalCenter: parent.horizontalCenter
            y: page.landscape ? -4 : 14
            spacing: 2
            // Signal / stereo line.
            Row {
                visible: !page.landscape
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 10
                height: 18
                opacity: fm.on ? 1 : 0.35
                Row {
                    spacing: 2; anchors.bottom: parent.bottom; anchors.bottomMargin: 3
                    Repeater {
                        model: 5
                        Rectangle { width: 3; height: 4 + index * 2.5; radius: 1; anchors.bottom: parent.bottom
                                    color: fm.on && fm.signal > index / 5 ? T.text : "#40ffffff" }
                    }
                }
                Rectangle {
                    width: st.width + 10; height: 17; radius: 4
                    color: "transparent"; border.width: 1; border.color: fm.stereo && fm.on ? T.text : "#40ffffff"
                    Text { id: st; anchors.centerIn: parent; text: "STEREO"; font.pixelSize: 10; font.bold: true
                           color: fm.stereo && fm.on ? T.text : "#40ffffff" }
                }
                Text { text: fm.seeking ? "SEEKING…" : page.scanning ? "SCANNING…" : fm.on ? "LIVE" : "OFF"
                       color: fm.on ? T.accent : T.sub; font.pixelSize: 12; font.bold: true; font.letterSpacing: 1
                       anchors.verticalCenter: parent.verticalCenter }
            }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                Text {
                    text: T.mhz(page.shownFreq)
                    color: fm.on ? T.text : "#9aa0b4"
                    font.pixelSize: page.landscape ? 62 : 88
                    font.weight: Font.Light
                    font.letterSpacing: -3
                }
                Text { text: " MHz"; color: T.sub; font.pixelSize: 18; anchors.baseline: parent.children[0].baseline }
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: (fm.stationName || (fm.on ? " " : "FM radio")) + (page.landscape && fm.stereo && fm.on ? "  ·  STEREO" : "")
                color: T.accent; font.pixelSize: page.landscape ? 16 : 20; font.bold: true; font.letterSpacing: 2
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: !page.landscape
                width: display.width - 48; height: 36
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.WordWrap; maximumLineCount: 2; elide: Text.ElideRight
                text: fm.on ? fm.radioText : (fm.error || "Tap the power button to listen")
                color: T.sub; font.pixelSize: 14
            }
        }

        Dial {
            id: dial
            anchors.top: big.bottom; anchors.topMargin: page.landscape ? 0 : 6
            width: parent.width
            min: fm.minFrequency; max: fm.maxFrequency
            value: fm.frequency
            marks: page.presetMarks
            onPicked: page.tuneTo(khz)
        }

        // Seek - power - seek.
        Row {
            id: controls
            anchors.horizontalCenter: parent.horizontalCenter
            anchors.top: dial.bottom; anchors.topMargin: page.landscape ? -6 : 10
            spacing: page.landscape ? 20 : 26
            Round { icon: "seekdown"; size: page.landscape ? 46 : 56; enabled: fm.on; onClicked: fm.seek(false); anchors.verticalCenter: parent.verticalCenter }
            Round { icon: "power"; size: page.landscape ? 58 : 72; hot: fm.on || fm.starting; busy: fm.starting; onClicked: page.power() }
            Round { icon: "seekup"; size: page.landscape ? 46 : 56; enabled: fm.on; onClicked: fm.seek(true); anchors.verticalCenter: parent.verticalCenter }
        }
    }

    // ---- notices + presets -------------------------------------------------------
    Flickable {
        id: lower
        x: page.landscape ? display.width : 0
        y: page.landscape ? 0 : display.height + 12
        width: page.landscape ? page.width - display.width : page.width
        height: page.landscape ? page.height : lowerCol.height + 16
        contentHeight: lowerCol.height + 16
        interactive: page.landscape
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        Column {
            id: lowerCol
            x: 16; width: parent.width - 32
            spacing: 12
            Notice {
                width: parent.width
                visible: !fm.antenna
                icon: "headphones"
                title: "No headphones"
                text: "Playing through the loudspeaker. The headphone cable is the radio's antenna: plug it in for a much better signal."
            }
            // Where the sound goes, with headphones plugged in (they stay in as the antenna).
            Row {
                visible: fm.speakerAvailable && fm.antenna
                spacing: 8
                Chip { text: "Headphones"; icon: app.speaker ? "headphones" : ""; selected: !app.speaker; onClicked: app.speaker = false }
                Chip { text: "Loudspeaker"; icon: app.speaker ? "" : "volume"; selected: app.speaker; onClicked: app.speaker = true }
            }
            Notice {
                width: parent.width
                visible: page.txOn && fm.antenna
                icon: "tx"
                title: "FM transmitter is on"
                text: "The phone can't receive and transmit FM at once. Turning on the radio switches the transmitter off."
            }
            Item {
                width: parent.width; height: 34
                Text { text: page.landscape ? "Saved" : "Saved stations"; color: T.text; font.pixelSize: 17; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
                Row {
                    anchors.right: parent.right; spacing: 8
                    Chip { text: page.scanning ? "Stop" : "Scan"; icon: page.scanning ? "" : "scan"
                           onClicked: if (page.scanning) { scanTimer.stop(); page.scanning = false; page.lastFound = 0 } else page.startScan() }
                    Chip { text: "Save"; icon: "plus"; onClicked: page.savePreset() }
                }
            }
            Flow {
                id: presetFlow
                width: parent.width
                spacing: 8
                property int cols: page.landscape ? 2 : 3
                Repeater {
                    model: page.presets
                    Rectangle {
                        id: card
                        property bool current: model.khz === fm.frequency
                        width: Math.floor((lowerCol.width - 8 * (presetFlow.cols - 1)) / presetFlow.cols); height: 58
                        radius: 14
                        color: current ? T.surface2 : T.surface
                        border.width: current ? 1 : 0; border.color: T.accent
                        Column {
                            anchors.centerIn: parent
                            width: parent.width - 16
                            Text { width: parent.width; horizontalAlignment: Text.AlignHCenter; text: T.mhz(model.khz)
                                   color: card.current ? T.accent : T.text; font.pixelSize: 19; font.bold: true }
                            Text { width: parent.width; horizontalAlignment: Text.AlignHCenter; elide: Text.ElideRight
                                   text: model.name || "FM"; color: T.sub; font.pixelSize: 12 }
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: page.tuneTo(model.khz)
                            onPressAndHold: page.removePreset(index)
                        }
                    }
                }
            }
            Text {
                width: parent.width; wrapMode: Text.WordWrap; visible: page.presets.count === 0
                text: "Tap Scan to find the stations around you, or Save to keep the one you're on."
                color: T.sub; font.pixelSize: 14
            }
            Text {
                width: parent.width; wrapMode: Text.WordWrap; visible: page.presets.count > 0
                text: "Hold a station to remove it."
                color: "#5c6274"; font.pixelSize: 12
            }
        }
    }
    }
}
