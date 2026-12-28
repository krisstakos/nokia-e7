import QtQuick 1.1
import "T.js" as T

// Search names and the text inside every document.
Rectangle {
    id: sp
    property bool open
    property alias query: input.text
    property variant nameHits: []
    signal openFile(variant entry, int page, string find)
    color: T.bg
    y: open ? 0 : height
    visible: y < height
    Behavior on y { NumberAnimation { duration: 240; easing.type: Easing.OutCubic } }
    MouseArea { anchors.fill: parent }
    z: 40

    function run() {
        var q = input.text.replace(/^\s+|\s+$/g, "").toLowerCase()
        var out = []
        if (q) {
            var all = docs.allFiles
            for (var i = 0; i < all.length; i++) if (all[i].name.toLowerCase().indexOf(q) >= 0) out.push(all[i])
        }
        nameHits = out
        docs.searchContent(q)
    }
    function highlight(s, q) {
        s = s.replace(/&/g, "&amp;").replace(/</g, "&lt;")      // snippets are document text, never markup
        if (!q) return s
        var i = s.toLowerCase().indexOf(q.toLowerCase())
        if (i < 0) return s
        return s.substr(0, i) + "<font color='#8fb4ff'><b>" + s.substr(i, q.length) + "</b></font>" + s.substr(i + q.length)
    }
    onOpenChanged: if (open) { input.forceActiveFocus(); run() } else input.closeSoftwareInputPanel()
    Timer { id: debounce; interval: 350; onTriggered: sp.run() }

    Item {
        id: header
        width: parent.width; height: 64
        IconButton { id: backB; x: 4; anchors.verticalCenter: parent.verticalCenter; icon: "back"; onClicked: sp.open = false }
        Rectangle {
            anchors { left: backB.right; right: parent.right; rightMargin: 14; verticalCenter: parent.verticalCenter }
            height: 44; radius: 22; color: T.surface2
            border.width: 2; border.color: input.activeFocus ? T.accent : "transparent"
            TextInput { id: input; anchors { fill: parent; leftMargin: 18; rightMargin: 40; topMargin: 12 }
                        color: T.text; font.pixelSize: 16; onTextChanged: debounce.restart(); onAccepted: sp.run() }
            Text { visible: input.text === ""; x: 18; anchors.verticalCenter: parent.verticalCenter
                   text: "Search names and text"; color: T.sub; font.pixelSize: 16 }
            IconButton { anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; visible: input.text !== ""
                         icon: "close"; size: 16; onClicked: input.text = "" }
        }
    }

    Flickable {
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        contentHeight: col.height + 40
        clip: true
        Column {
            id: col
            width: parent.width
            Text { x: 20; height: 36; verticalAlignment: Text.AlignBottom; visible: sp.nameHits.length > 0
                   text: "FILE NAMES"; color: T.sub; font.pixelSize: 12; font.bold: true; font.letterSpacing: 1 }
            Repeater {
                model: sp.nameHits
                FileRow { entry: modelData; extra: modelData.folder; onClicked: sp.openFile(modelData, 0, "") }
            }
            Item {
                width: parent.width; height: 40; visible: input.text.length >= 2
                Text { x: 20; anchors.bottom: parent.bottom; anchors.bottomMargin: 4
                       text: "INSIDE DOCUMENTS"; color: T.sub; font.pixelSize: 12; font.bold: true; font.letterSpacing: 1 }
                Spinner { anchors.right: parent.right; anchors.rightMargin: 20; anchors.bottom: parent.bottom; width: 18; height: 18; visible: docs.searching }
            }
            Repeater {
                model: input.text.length >= 2 ? docs.searchResults : []
                FileRow {
                    entry: modelData
                    extra: modelData.count + (modelData.count === 1 ? " match" : " matches") + (modelData.type === "pdf" ? " · p. " + (modelData.page + 1) : "")
                    snippet: sp.highlight(modelData.snippet, input.text.replace(/^\s+|\s+$/g, ""))
                    onClicked: sp.openFile(modelData, modelData.page, input.text.replace(/^\s+|\s+$/g, ""))
                }
            }
            Text {
                x: 20; width: parent.width - 40
                visible: input.text.length >= 2 && !docs.searching && docs.searchResults.length === 0
                height: 50; verticalAlignment: Text.AlignVCenter
                textFormat: Text.PlainText
                text: "No document contains “" + input.text + "”"; color: T.sub; font.pixelSize: 14; wrapMode: Text.WordWrap
            }
            Text {
                x: 20; width: parent.width - 40; height: 80; verticalAlignment: Text.AlignVCenter
                visible: input.text.length < 2
                text: "Finds words in PDFs, Word, ODT and text files on the phone."; color: T.sub; font.pixelSize: 14; wrapMode: Text.WordWrap
            }
        }
    }
}
