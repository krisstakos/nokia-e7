import QtQuick 1.1
import "notes.js" as N

// Full-screen editor for one note. Edits a copy; done() hands back the result.
Rectangle {
    id: ed
    property string noteId
    property bool isList: false
    property int colorIdx: 0
    property bool pinned: false
    property bool archived: false
    property real updated: 0
    property bool isWidget: false
    property bool showChecked: true
    property bool paletteOpen: false
    property int focusIndex: -1      // list item to focus once it exists
    property int rev: 0              // bumped on every list change (ListModel has no change signal)
    property bool dirty: false
    property variant cursorItem: null
    signal done(variant note, bool changed)
    signal deleteNote(string id)
    signal archiveNote(variant note)
    signal makeWidget(string id)

    color: N.bg(colorIdx)
    Behavior on color { ColorAnimation { duration: 150 } }

    ListModel { id: items }

    function load(n) {
        noteId = n.id; isList = n.list; colorIdx = n.color; pinned = n.pinned
        archived = n.archived; updated = n.updated
        titleEdit.text = n.title
        bodyEdit.text = n.text
        items.clear()
        for (var i = 0; i < n.items.length; i++) items.append({ t: n.items[i].t, c: n.items[i].c })
        paletteOpen = false; showChecked = true; dirty = false
        flick.contentY = 0
        rev++
    }
    function collect() {
        var a = []
        for (var i = 0; i < items.count; i++) a.push({ t: items.get(i).t, c: items.get(i).c })
        return { id: noteId, title: titleEdit.text, text: bodyEdit.text, list: isList, items: a,
                 color: colorIdx, pinned: pinned, archived: archived, updated: updated }
    }
    function close() {
        titleEdit.closeSoftwareInputPanel(); titleEdit.focus = false; bodyEdit.focus = false
        ed.forceActiveFocus()
        done(collect(), dirty)
    }
    function touch() { dirty = true; rev++ }
    function countChecked() { var c = 0; for (var i = 0; i < items.count; i++) if (items.get(i).c) c++; return c }
    property int checkedCount: rev >= 0 ? countChecked() : 0

    function addItem(at) {
        items.insert(at, { t: "", c: false })
        focusIndex = at
        touch()
    }
    function previousOpen(i) { for (var j = i - 1; j >= 0; j--) if (!items.get(j).c) return j; return -1 }

    // Text <-> checklist, the way Keep-style apps do it: one line per item.
    function toggleList() {
        if (isList) {
            var lines = []
            for (var i = 0; i < items.count; i++) if (!items.get(i).c) lines.push(items.get(i).t)
            for (i = 0; i < items.count; i++) if (items.get(i).c) lines.push(items.get(i).t)
            bodyEdit.text = lines.join("\n")
            items.clear()
            isList = false
        } else {
            items.clear()
            var parts = bodyEdit.text.split("\n")
            for (i = 0; i < parts.length; i++) if (parts[i].replace(/\s/g, "")) items.append({ t: parts[i], c: false })
            bodyEdit.text = ""
            isList = true
            if (!items.count) addItem(0)
        }
        touch()
    }

    // Keep the cursor visible while typing.
    function ensureVisible(item, r) {
        cursorItem = item
        var p = item.mapToItem(content, r.x, r.y)
        var y = flick.contentY
        if (p.y < y + 8) y = p.y - 8
        else if (p.y + r.height > y + flick.height - 8) y = p.y + r.height - flick.height + 8
        flick.contentY = Math.max(0, Math.min(Math.max(0, flick.contentHeight - flick.height), y))
    }
    function advanceTitle() {
        if (!isList) bodyEdit.forceActiveFocus()
        else if (items.count && !items.get(0).t) focusIndex = 0
        else addItem(0)
    }

    MouseArea { anchors.fill: parent }   // swallow taps meant for the grid below

    // ---- top bar ------------------------------------------------------------------------
    Item {
        id: top
        width: parent.width; height: 50
        IconButton { x: 4; anchors.verticalCenter: parent.verticalCenter; icon: "back"; onClicked: ed.close() }
        Row {
            anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
            IconButton { icon: ed.pinned ? "pinned" : "pin"; visible: !ed.archived
                         onClicked: { ed.pinned = !ed.pinned; ed.touch() } }
            IconButton { icon: "widget"; active: ed.isWidget; visible: !ed.archived
                         onClicked: ed.makeWidget(ed.noteId) }
            IconButton { icon: ed.archived ? "unarchive" : "archive"
                         onClicked: { ed.archived = !ed.archived; if (ed.archived) ed.pinned = false
                                      ed.touch(); ed.archiveNote(ed.collect()) } }
        }
    }

    // ---- content ----------------------------------------------------------------------------
    Flickable {
        id: flick
        anchors { top: top.bottom; left: parent.left; right: parent.right; bottom: bottom.top }
        contentHeight: content.height + 40
        clip: true
        flickableDirection: Flickable.VerticalFlick
        onHeightChanged: resizeFollow.restart()
        onWidthChanged: resizeFollow.restart()
        Timer {
            id: resizeFollow
            interval: 0
            onTriggered: {
                if (ed.cursorItem && ed.cursorItem.activeFocus)
                    ed.ensureVisible(ed.cursorItem, ed.cursorItem.cursorRectangle)
                else flick.returnToBounds()
            }
        }
        Column {
            id: content
            x: 18; width: flick.width - 36
            spacing: 10

            Item {
                width: parent.width; height: Math.max(34, titleEdit.paintedHeight + 6)
                TextEdit {
                    id: titleEdit
                    width: parent.width
                    color: "white"; font.pixelSize: 22; font.weight: Font.DemiBold
                    wrapMode: TextEdit.Wrap
                    onTextChanged: ed.dirty = true
                    onCursorRectangleChanged: if (activeFocus) ed.ensureVisible(titleEdit, cursorRectangle)
                    Keys.onReturnPressed: ed.advanceTitle()
                    Keys.onEnterPressed: ed.advanceTitle()
                }
                Text { visible: !titleEdit.text && !titleEdit.activeFocus; text: "Title"
                       color: "#8a8e94"; font: titleEdit.font }
            }

            // Plain text body.
            Item {
                visible: !ed.isList
                width: parent.width; height: Math.max(120, bodyEdit.paintedHeight + 10)
                TextEdit {
                    id: bodyEdit
                    width: parent.width
                    color: "#eceef1"; font.pixelSize: 17
                    wrapMode: TextEdit.Wrap
                    onTextChanged: ed.dirty = true
                    onCursorRectangleChanged: if (activeFocus) ed.ensureVisible(bodyEdit, cursorRectangle)
                }
                Text { visible: !bodyEdit.text && !bodyEdit.activeFocus; text: "Note"
                       color: "#8a8e94"; font: bodyEdit.font }
                MouseArea {   // tap below the text: cursor to the end
                    anchors.fill: parent; anchors.topMargin: bodyEdit.paintedHeight
                    onClicked: { bodyEdit.forceActiveFocus(); bodyEdit.cursorPosition = bodyEdit.text.length }
                }
            }

            // Checklist: open items, "+ List item", then the checked ones.
            Column {
                visible: ed.isList
                width: parent.width
                Repeater {
                    model: items
                    delegate: Item {
                        id: openItem
                        visible: !model.c
                        width: content.width; height: visible ? Math.max(38, te.paintedHeight + 14) : 0
                        function grab() {
                            if (ed.focusIndex !== index || model.c) return
                            ed.focusIndex = -1
                            te.forceActiveFocus(); te.cursorPosition = te.text.length
                        }
                        Component.onCompleted: { te.text = model.t; grab() }
                        Connections { target: ed; onFocusIndexChanged: openItem.grab() }

                        Rectangle {
                            x: 2; y: 10; width: 18; height: 18; radius: 3
                            color: "transparent"; border.color: "#b8bcc2"; border.width: 2
                            MouseArea { anchors.fill: parent; anchors.margins: -10
                                        onClicked: { items.setProperty(index, "c", true); ed.touch() } }
                        }
                        TextEdit {
                            id: te
                            x: 34; y: 8; width: parent.width - 34 - 34
                            color: "#eceef1"; font.pixelSize: 17
                            wrapMode: TextEdit.Wrap
                            onTextChanged: if (text !== model.t) { items.setProperty(index, "t", text); ed.dirty = true }
                            onCursorRectangleChanged: if (activeFocus) ed.ensureVisible(te, cursorRectangle)
                            function splitItem() {
                                var rest = text.substr(cursorPosition)
                                text = text.substr(0, cursorPosition)
                                items.insert(index + 1, { t: rest, c: false })
                                ed.focusIndex = index + 1
                                ed.touch()
                            }
                            Keys.onReturnPressed: splitItem()
                            Keys.onEnterPressed: splitItem()
                            Keys.onPressed: {
                                if (event.key === Qt.Key_Backspace && cursorPosition === 0 && selectedText === "") {
                                    var prev = ed.previousOpen(index)
                                    if (prev < 0 && text) return
                                    var keep = text
                                    if (prev >= 0) {
                                        var pt = items.get(prev).t
                                        items.setProperty(prev, "t", pt + keep)
                                    }
                                    items.remove(index)
                                    ed.touch()
                                    if (prev >= 0) ed.focusIndex = prev
                                    event.accepted = true
                                }
                            }
                        }
                        Image {
                            visible: te.activeFocus
                            anchors.right: parent.right; y: 10
                            source: "../icons/close.svg"; width: 16; height: 16; sourceSize.width: 16; sourceSize.height: 16
                            opacity: 0.7
                            MouseArea { anchors.fill: parent; anchors.margins: -12
                                        onClicked: { items.remove(index); ed.touch() } }
                        }
                    }
                }
                Item {   // + List item
                    width: parent.width; height: 40
                    Image { x: 3; anchors.verticalCenter: parent.verticalCenter; source: "../icons/plus.svg"
                            width: 16; height: 16; sourceSize.width: 16; sourceSize.height: 16; opacity: 0.7 }
                    Text { x: 34; anchors.verticalCenter: parent.verticalCenter; text: "List item"
                           color: "#a6aab0"; font.pixelSize: 17 }
                    MouseArea { anchors.fill: parent; onClicked: {
                        var last = -1
                        for (var i = 0; i < items.count; i++) if (!items.get(i).c) last = i
                        ed.addItem(last + 1) } }
                }
                Rectangle { visible: ed.checkedCount > 0; width: parent.width; height: 1; color: "#33ffffff" }
                Item {
                    visible: ed.checkedCount > 0
                    width: parent.width; height: 40
                    Image { x: 2; anchors.verticalCenter: parent.verticalCenter; source: "../icons/chevron.svg"
                            width: 16; height: 16; sourceSize.width: 16; sourceSize.height: 16; opacity: 0.7
                            rotation: ed.showChecked ? 90 : 0; Behavior on rotation { NumberAnimation { duration: 150 } } }
                    Text { x: 34; anchors.verticalCenter: parent.verticalCenter
                           text: ed.checkedCount + " checked item" + (ed.checkedCount > 1 ? "s" : "")
                           color: "#a6aab0"; font.pixelSize: 15 }
                    MouseArea { anchors.fill: parent; onClicked: ed.showChecked = !ed.showChecked }
                }
                Repeater {
                    model: items
                    delegate: Item {
                        visible: model.c && ed.showChecked
                        width: content.width; height: visible ? Math.max(36, done.paintedHeight + 14) : 0
                        Rectangle {
                            x: 2; y: 9; width: 18; height: 18; radius: 3; color: "#8a8e94"
                            Image { anchors.centerIn: parent; source: "../icons/check.svg"; width: 14; height: 14
                                    sourceSize.width: 14; sourceSize.height: 14 }
                            MouseArea { anchors.fill: parent; anchors.margins: -10
                                        onClicked: { items.setProperty(index, "c", false); ed.touch() } }
                        }
                        Text { id: done; x: 34; y: 8; width: parent.width - 34 - 34; text: model.t
                               color: "#8a8e94"; font.pixelSize: 17; font.strikeout: true; wrapMode: Text.Wrap }
                        Image {
                            anchors.right: parent.right; y: 10
                            source: "../icons/close.svg"; width: 14; height: 14; sourceSize.width: 14; sourceSize.height: 14
                            opacity: 0.5
                            MouseArea { anchors.fill: parent; anchors.margins: -12; onClicked: { items.remove(index); ed.touch() } }
                        }
                    }
                }
            }
        }
    }

    // ---- colour palette ---------------------------------------------------------------------
    Rectangle {
        // Slides up from the bottom bar and fades.
        opacity: ed.paletteOpen ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 160 } }
        anchors.bottom: bottom.top
        anchors.bottomMargin: ed.paletteOpen ? 0 : -12
        Behavior on anchors.bottomMargin { NumberAnimation { duration: 160; easing.type: Easing.OutCubic } }
        width: parent.width; height: pal.height + 20
        color: "#2b2d31"
        Rectangle { width: parent.width; height: 1; color: "#40ffffff" }
        Flow {
            id: pal
            x: 12; y: 10; width: parent.width - 24
            spacing: 8
            Repeater {
                model: N.COLORS.length
                delegate: Rectangle {
                    width: 40; height: 40; radius: 20
                    color: N.bg(index)
                    scale: swatch.pressed ? 0.9 : 1
                    Behavior on scale { NumberAnimation { duration: 100 } }
                    border.width: index === ed.colorIdx ? 3 : 1
                    border.color: index === ed.colorIdx ? "#8ab4f8" : "#5f6368"
                    Image { visible: index === ed.colorIdx; anchors.centerIn: parent; source: "../icons/check.svg"
                            width: 18; height: 18; sourceSize.width: 18; sourceSize.height: 18 }
                    MouseArea { id: swatch; anchors.fill: parent; onClicked: { ed.colorIdx = index; ed.touch() } }
                }
            }
        }
    }

    // ---- bottom bar --------------------------------------------------------------------------
    Item {
        id: bottom
        anchors.bottom: parent.bottom
        width: parent.width; height: 48
        Rectangle { anchors.fill: parent; color: "black"; opacity: 0.18 }
        Row {
            x: 4; anchors.verticalCenter: parent.verticalCenter
            IconButton { icon: "palette"; active: ed.paletteOpen; onClicked: ed.paletteOpen = !ed.paletteOpen }
            IconButton { icon: ed.isList ? "text" : "checklist"; onClicked: ed.toggleList() }
        }
        Text {
            anchors.centerIn: parent
            text: ed.dirty ? "Editing" : ed.updated ? N.edited(ed.updated) : ""
            color: "#c0c4ca"; font.pixelSize: 12
        }
        IconButton {
            anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
            icon: "trash"; onClicked: ed.deleteNote(ed.noteId)
        }
    }
}
