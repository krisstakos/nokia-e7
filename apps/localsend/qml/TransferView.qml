import QtQuick 1.1
import "T.js" as T

// Progress of the current send or receive, full screen.
Rectangle {
    id: tv
    property variant t: ls.transfer
    property bool sending: t.direction === "send"
    property bool active: t.active === true
    anchors.fill: parent
    color: T.bg
    z: 45
    visible: t.direction !== undefined

    function stateText() {
        var s = t.state
        if (s === undefined) return ""
        if (s === "waiting") return t.message
        if (s === "running") return (sending ? "Sending to " : "Receiving from ") + t.peer
        return t.message || s || ""
    }

    Column {
        id: head
        x: 20; y: 20; width: parent.width - 40
        spacing: 10
        Row {
            spacing: 12
            height: Math.max(48, details.height)
            Rectangle { width: 48; height: 48; radius: 24
                        color: tv.t.state === "finished" ? "#1f5a3c" : (tv.t.state === "running" || tv.t.state === "waiting") ? T.accent2 : "#5a2a2a"
                        Glyph { anchors.centerIn: parent; size: 24
                               name: tv.t.state === "finished" ? "check" : (tv.active ? (tv.sending ? "send" : "receive") : "close") } }
            Column {
                id: details
                width: head.width - 60
                Text { width: parent.width; elide: Text.ElideRight; color: T.text; font.pixelSize: 19; font.bold: true
                       text: tv.sending ? "To " + tv.t.peer : "From " + tv.t.peer }
                Text { width: parent.width; wrapMode: Text.Wrap; color: T.sub; font.pixelSize: 13; text: tv.stateText() }
            }
        }
        ProgressBar { width: parent.width; value: tv.t.progress || 0
                      barColor: tv.t.state === "failed" || tv.t.state === "cancelled" || tv.t.state === "declined" ? T.danger : T.accent }
        Text { color: T.sub; font.pixelSize: 12
               text: T.size(tv.t.done || 0) + " of " + T.size(tv.t.total || 0) + "  ·  " + Math.round((tv.t.progress || 0) * 100) + "%" }
    }

    ListView {
        id: list
        anchors { top: head.bottom; topMargin: 12; left: parent.left; right: parent.right; bottom: buttons.top; bottomMargin: 8 }
        clip: true
        model: tv.t.files
        delegate: Item {
            width: list.width; height: 58
            Rectangle { x: 20; anchors.verticalCenter: parent.verticalCenter; width: 36; height: 36; radius: 9; color: T.surface2
                        Glyph { anchors.centerIn: parent; size: 18
                               name: modelData.status === "done" ? "check" : modelData.status === "failed" ? "close"
                                     : modelData.isText ? "text" : "file" } }
            Column {
                x: 68; width: parent.width - 88; anchors.verticalCenter: parent.verticalCenter; spacing: 4
                Text { width: parent.width; elide: Text.ElideMiddle; text: modelData.name; color: T.text; font.pixelSize: 14 }
                ProgressBar { width: parent.width; height: 4; visible: modelData.status === "running"
                              value: modelData.size > 0 ? modelData.done / modelData.size : 0 }
                Text { visible: modelData.status !== "running"; color: modelData.status === "failed" ? T.danger : T.sub; font.pixelSize: 12
                       text: T.size(modelData.size) + "  ·  " + ({ pending: "Queued", done: "Done", failed: "Failed", skipped: "Skipped" })[modelData.status] }
            }
            MouseArea { anchors.fill: parent; enabled: !tv.sending && modelData.status === "done"
                        onClicked: ls.openFile(modelData.path) }
        }
    }

    Row {
        id: buttons
        anchors { bottom: parent.bottom; bottomMargin: 16; horizontalCenter: parent.horizontalCenter }
        spacing: 12
        PrimaryButton { visible: tv.active; danger: true; text: "Cancel"; onClicked: ls.cancelTransfer() }
        PrimaryButton { visible: !tv.active; text: "Done"; onClicked: ls.dismissTransfer() }
    }
}
