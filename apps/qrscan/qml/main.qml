import QtQuick 1.1
import QrScan 1.0

Rectangle {
    id: app
    width: 640; height: 360
    color: "#000000"

    // "scan", "result" or "history"
    property string page: "scan"
    property string resultText: ""
    property bool resultFromHistory: false
    property string toast: ""
    property bool showInfo: true

    function showResult(text, fromHistory) {
        resultText = text
        resultFromHistory = fromHistory
        page = "result"
    }
    function scanAgain() { page = "scan" }
    function say(msg) { toast = msg; toastTimer.restart() }
    Timer { id: toastTimer; interval: 2500; onTriggered: app.toast = "" }

    // ---- scanner ----
    QrScanner {
        id: scanner
        anchors.fill: parent
        // Camera on only while scanning and in the foreground.
        active: app.page == "scan" && Qt.application.active
        onDecoded: {
            qr.buzz()
            qr.remember(text)
            app.showResult(text, false)
        }
        onSnapMissed: app.say("No code in the photo. Try a little further away.")
    }

    // Tap the picture: take a still photo. On the E7 a photo is sharper up
    // close than the live picture (its fixed-focus camera sharpens stills).
    MouseArea {
        anchors.fill: parent
        enabled: app.page == "scan" && scanner.running && !scanner.snapping
        onClicked: { shutterFlash.restart(); scanner.snap() }
    }
    Rectangle {
        id: flash
        anchors.fill: parent
        color: "white"; opacity: 0
        SequentialAnimation {
            id: shutterFlash
            NumberAnimation { target: flash; property: "opacity"; to: 0.6; duration: 60 }
            NumberAnimation { target: flash; property: "opacity"; to: 0; duration: 250 }
        }
    }

    // Aiming square. Kept light: everything drawn over the preview is drawn
    // again with every camera frame, so no dimming panels or animation.
    Item {
        id: aim
        visible: app.page == "scan"
        anchors.fill: parent
        property int side: Math.min(parent.height - 60, 280)
        property int cx: (parent.width - sideBar.width) / 2
        Item {
            id: box
            x: aim.cx - aim.side / 2; y: (parent.height - aim.side) / 2
            width: aim.side; height: aim.side
            // corner marks
            Repeater {
                model: 4
                Item {
                    id: mark
                    property bool atRight: index % 2 == 1
                    property bool atBottom: index >= 2
                    x: atRight ? box.width - 34 : 0; y: atBottom ? box.height - 34 : 0
                    width: 34; height: 34
                    Rectangle { color: "#3ddc84"; width: 34; height: 5; y: mark.atBottom ? 29 : 0 }
                    Rectangle { color: "#3ddc84"; width: 5; height: 34; x: mark.atRight ? 29 : 0 }
                }
            }
        }
        Text {
            anchors.horizontalCenter: box.horizontalCenter
            anchors.bottom: parent.bottom; anchors.bottomMargin: 6
            color: "#e3e5e8"; font.pixelSize: 16
            text: scanner.error != "" ? "" : !scanner.running ? "Starting camera…"
                  : scanner.snapping ? "Taking a photo… hold still"
                  : "Hold 25–40 cm away · tap for a sharp photo"
        }
        // What the camera delivers (sizes, formats, decode time), small.
        Text {
            x: 8; y: 4
            width: aim.cx + aim.side / 2 - 8
            wrapMode: Text.WordWrap
            visible: app.showInfo
            color: "#b0ffffff"; font.pixelSize: 12
            text: scanner.info
        }
    }

    Rectangle {
        visible: app.toast != "" && app.page == "scan"
        x: Math.max(8, aim.cx - width / 2)
        anchors.bottom: parent.bottom; anchors.bottomMargin: 34
        width: toastText.width + 36; height: 40; radius: 20
        color: "#e6303338"
        Text { id: toastText; anchors.centerIn: parent; text: app.toast; color: "white"; font.pixelSize: 17 }
    }

    // Camera problem
    Column {
        visible: app.page == "scan" && scanner.error != ""
        anchors.centerIn: parent
        anchors.horizontalCenterOffset: -sideBar.width / 2
        spacing: 16
        Text {
            width: 360; wrapMode: Text.WordWrap; horizontalAlignment: Text.AlignHCenter
            color: "#ffb4a8"; font.pixelSize: 20
            text: scanner.error
        }
        PillButton {
            anchors.horizontalCenter: parent.horizontalCenter
            text: "Retry"
            onClicked: { app.page = "history"; app.page = "scan" }
        }
    }

    // Right-hand buttons on the scan screen
    Column {
        id: sideBar
        visible: app.page == "scan"
        width: 152
        anchors.right: parent.right; anchors.rightMargin: 10
        anchors.verticalCenter: parent.verticalCenter
        spacing: 12
        PillButton {
            visible: scanner.hasLight
            primary: scanner.light
            text: scanner.light ? "Light on" : "Light"
            onClicked: scanner.light = !scanner.light
        }
        PillButton {
            text: "History"
            onClicked: app.page = "history"
        }
        PillButton {
            visible: scanner.zoomLevels > 1
            text: "Zoom " + ["1×", "2×", "Max"][scanner.zoom]
            onClicked: scanner.zoom = (scanner.zoom + 1) % scanner.zoomLevels
        }
        PillButton { text: "Exit"; onClicked: Qt.quit() }
    }

    ResultPage {
        anchors.fill: parent
        visible: app.page == "result"
        text: app.resultText
        fromHistory: app.resultFromHistory
        onScanAgain: app.scanAgain()
        onBack: app.page = app.resultFromHistory ? "history" : "scan"
    }

    HistoryPage {
        id: historyPage
        anchors.fill: parent
        visible: app.page == "history"
        onVisibleChanged: if (visible) reload()
        onPicked: app.showResult(text, true)
        onBack: app.page = "scan"
    }
}
