import QtQuick 1.1
import "T.js" as T

// Bottom sheet with every FM transmitter control.
Item {
    id: sheet
    property bool open
    property bool rds: true
    property bool fmOn: fm.on
    signal close()
    signal toggle()
    signal setRds(bool on)
    anchors.fill: parent
    visible: open || panel.y < height

    Rectangle {
        anchors.fill: parent; color: "black"
        opacity: sheet.open ? 0.6 : 0
        Behavior on opacity { NumberAnimation { duration: 220 } }
        MouseArea { anchors.fill: parent; onClicked: sheet.close() }
    }
    Rectangle {
        id: panel
        width: Math.min(parent.width, 480)
        anchors.horizontalCenter: parent.horizontalCenter
        height: Math.min(parent.height - 24, content.height + 40)
        y: sheet.open ? parent.height - height + 20 : parent.height
        Behavior on y { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        radius: 22
        color: T.surface
        MouseArea { anchors.fill: parent }
        Rectangle { anchors.horizontalCenter: parent.horizontalCenter; y: 8; width: 40; height: 4; radius: 2; color: "#40ffffff" }

        Flickable {
            anchors { fill: parent; topMargin: 20; bottomMargin: 20 }
            contentHeight: content.height
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            Column {
                id: content
                x: 20; width: panel.width - 40
                spacing: 14
                Item {
                    width: parent.width; height: 44
                    Rectangle {
                        id: dot
                        width: 44; height: 44; radius: 22
                        color: fmtx.enabled ? T.onAir : T.surface2
                        Behavior on color { ColorAnimation { duration: 200 } }
                        Image { anchors.centerIn: parent; source: "../icons/tx.svg"; width: 24; height: 24; sourceSize.width: 24; sourceSize.height: 24 }
                    }
                    Column {
                        anchors { left: dot.right; leftMargin: 12; right: sw.left; verticalCenter: parent.verticalCenter }
                        Text { text: "FM transmitter"; color: T.text; font.pixelSize: 18; font.bold: true }
                        Text { width: parent.width; elide: Text.ElideRight; font.pixelSize: 13
                               color: fmtx.error ? "#ff8a7a" : fmtx.enabled ? T.onAir : T.sub
                               text: fmtx.error || fmtx.status }
                    }
                    Toggle { id: sw; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                             checked: fmtx.enabled; onToggled: sheet.toggle() }
                }

                // Frequency.
                Item {
                    width: parent.width; height: 78
                    Round { icon: "minus"; size: 48; anchors.verticalCenter: parent.verticalCenter
                            onClicked: fmtx.setFrequency(fmtx.frequency - fmtx.step) }
                    Row {
                        anchors.centerIn: parent
                        Text { id: fq; text: T.mhz(txDial.dragging ? txDial.preview : fmtx.frequency); color: T.text
                               font.pixelSize: 58; font.weight: Font.Light; font.letterSpacing: -2 }
                        Text { text: " MHz"; color: T.sub; font.pixelSize: 16; anchors.baseline: fq.baseline }
                    }
                    Round { icon: "plus"; size: 48; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                            onClicked: fmtx.setFrequency(fmtx.frequency + fmtx.step) }
                }
                Dial {
                    id: txDial
                    width: parent.width
                    min: fmtx.minFrequency; max: fmtx.maxFrequency; step: fmtx.step
                    value: fmtx.frequency
                    needle: T.onAir
                    fade: T.surface
                    onPicked: fmtx.setFrequency(khz)
                }
                PrimaryButton {
                    width: parent.width
                    secondary: true
                    icon: "scan"
                    text: fmtx.busy ? "Searching…" : "Find a clear frequency"
                    enabled: fmtx.enabled && !fmtx.busy
                    onClicked: fmtx.findClear()
                }
                Item {
                    width: parent.width; height: 48
                    Column {
                        anchors { left: parent.left; right: rdsSw.left; rightMargin: 10; verticalCenter: parent.verticalCenter }
                        Text { text: "Show song names"; color: T.text; font.pixelSize: 15; font.bold: true }
                        Text { width: parent.width; wrapMode: Text.WordWrap; text: "Sends the title as RDS text to the car's display"
                               color: T.sub; font.pixelSize: 12 }
                    }
                    Toggle { id: rdsSw; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                             checked: sheet.rds; onToggled: sheet.setRds(!sheet.rds) }
                }
                Rectangle {
                    width: parent.width; height: tip.height + 24; radius: 14
                    color: T.surface2
                    Text {
                        id: tip
                        x: 14; y: 12; width: parent.width - 28
                        wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 13
                        text: sheet.fmOn
                              ? "The FM radio is playing. The phone can't receive and transmit at once: switching the transmitter on turns the radio off."
                              : "Tune the car radio to " + T.mhz(fmtx.frequency) + " FM. Music and internet radio are broadcast; " +
                                "unplug headphones first. Pick a frequency with only static on it."
                    }
                }
            }
        }
    }
}
