import QtQuick 1.1
import "T.js" as T

// One row of the torrent list (delegate of the "torrents" model).
Item {
    id: card
    signal open
    signal toggle
    signal menu
    width: ListView.view ? ListView.view.width : 300
    height: 96
    property color stColor: T.stateColor(model.state, model.paused)
    property bool active: !model.paused && model.state !== "error" && model.state !== "queued"

    Rectangle {
        anchors { fill: parent; leftMargin: 10; rightMargin: 10; topMargin: 4; bottomMargin: 4 }
        radius: 14; color: ma.pressed ? T.surface2 : T.surface
        Behavior on color { ColorAnimation { duration: 120 } }

        Rectangle { x: 0; width: 4; height: parent.height - 24; y: 12; radius: 2; color: card.stColor }

        Column {
            x: 16; y: 10; width: parent.width - 16 - 56; spacing: 5
            Text { width: parent.width; elide: Text.ElideMiddle; text: model.name; color: T.text; font.pixelSize: 15; font.bold: true }
            Row {
                spacing: 8
                Text { text: model.stateText; color: card.stColor; font.pixelSize: 12; font.bold: true }
                Text { color: T.sub; font.pixelSize: 12
                       text: !model.hasMeta ? Math.round(model.metaProgress * 100) + "% metadata"
                             : model.state === "seeding" || model.progress >= 1 ? T.size(model.size) + (model.ratio > 0 ? "  ·  ratio " + model.ratio.toFixed(2) : "")
                             : T.size(model.done) + " / " + T.size(model.size) }
            }
            ProgressBar { width: parent.width; value: model.hasMeta ? model.progress : model.metaProgress; barColor: card.stColor }
            Row {
                spacing: 12
                visible: card.active
                Row { spacing: 3; Glyph { name: "download"; size: 13; opacity: 0.7; anchors.verticalCenter: parent.verticalCenter }
                      Text { text: T.rate(model.downRate); color: T.sub; font.pixelSize: 12 } }
                Row { spacing: 3; Glyph { name: "upload"; size: 13; opacity: 0.7; anchors.verticalCenter: parent.verticalCenter }
                      Text { text: T.rate(model.upRate); color: T.sub; font.pixelSize: 12 } }
                Row { spacing: 3; Glyph { name: "peers"; size: 13; opacity: 0.7; anchors.verticalCenter: parent.verticalCenter }
                      Text { text: model.peers + (model.seeds > 0 ? " (" + model.seeds + " seeds)" : ""); color: T.sub; font.pixelSize: 12 } }
                Text { visible: model.state === "downloading" && model.eta >= 0; text: T.eta(model.eta); color: T.sub; font.pixelSize: 12 }
            }
            Text { visible: !card.active; width: parent.width; elide: Text.ElideRight; color: model.state === "error" ? T.danger : T.sub; font.pixelSize: 12
                   text: model.state === "error" ? model.error : model.queued ? "Waiting for a free download slot" : "Tap ▶ to resume" }
        }
        MouseArea { id: ma; anchors.fill: parent; onClicked: card.open(); onPressAndHold: card.menu() }
        IconButton {
            anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter }
            icon: model.paused || model.queued || model.state === "error" ? "play" : "pause"
            onClicked: card.toggle()
        }
    }
}
