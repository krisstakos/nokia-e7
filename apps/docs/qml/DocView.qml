import QtQuick 1.1
import Docs 1.0
import "T.js" as T

Rectangle {
    id: dv
    color: "#23262f"
    property bool editing: false
    property alias editor: editor
    property string findText
    property variant findHit: []
    property variant hitA: ({ x: 0, y: 0, height: 0 })
    property variant hitB: ({ x: 0, y: 0, height: 0 })
    signal back
    signal saved(string path)

    function open(path, find) {
        editing = false
        findBar.visible = false
        if (!editor.load(path)) return false
        flick.contentY = 0
        edit.cursorPosition = 0
        if (find) { findBar.visible = true; findInput.text = find; findNext(false) }
        return true
    }
    function startEditing() {
        editing = true
        edit.forceActiveFocus()
        edit.openSoftwareInputPanel()
    }
    function findNext(backwards) {
        findText = findInput.text
        var from = backwards ? edit.selectionStart : edit.selectionEnd
        findHit = editor.find(findText, from, backwards)
        if (findHit.length) {
            edit.select(findHit[0], findHit[1])
            var r = edit.positionToRectangle(findHit[0])
            hitA = r; hitB = edit.positionToRectangle(findHit[1])
            flick.contentY = Math.max(0, Math.min(flick.contentHeight - flick.height, paper.y + edit.y + r.y - flick.height / 3))
        }
    }

    DocEditor {
        id: editor
        target: edit
        baseSize: 18
        onSaved: dv.saved(path)
    }

    TopBar {
        id: bar
        z: 2
        title: editor.path ? editor.path.replace(/^.*\//, "").replace(/\.[^.]*$/, "") : ""
        subtitle: T.kind(editor.type).name + (editor.type === "txt" && editor.encoding ? " · " + editor.encoding : "")
                  + (editor.modified ? "  ·  Edited" : dv.editing ? "  ·  Saved" : "")
        onBack: dv.back()
        IconButton { icon: "search"; active: findBar.visible
                     onClicked: { findBar.visible = !findBar.visible; if (findBar.visible) findInput.forceActiveFocus() } }
        IconButton { icon: "convert"; onClicked: app.saveAsDialog() }
        IconButton { icon: "save"; visible: dv.editing; enabled: editor.modified
                     onClicked: if (editor.save()) app.toast(editor.path.replace(/^.*\//, "") + " saved"); else app.toast(editor.error) }
    }

    // ---- find bar -------------------------------------------------------------------
    Rectangle {
        id: findBar
        z: 2
        visible: false
        anchors.top: bar.bottom
        width: parent.width; height: visible ? 56 : 0
        color: T.surface
        Rectangle {
            anchors { left: parent.left; right: prevB.left; leftMargin: 10; rightMargin: 4; verticalCenter: parent.verticalCenter }
            height: 38; radius: 19; color: T.bg
            TextInput { id: findInput; anchors { fill: parent; leftMargin: 16; rightMargin: 12; topMargin: 9 }
                        color: T.text; font.pixelSize: 16; onAccepted: dv.findNext(false) }
            Text { visible: findInput.text === ""; x: 16; anchors.verticalCenter: parent.verticalCenter
                   text: "Find"; color: T.sub; font.pixelSize: 16 }
            Text { anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter
                   visible: dv.findText !== "" && dv.findText === findInput.text && dv.findHit.length === 0
                   text: "No match"; color: "#ff8a7a"; font.pixelSize: 13 }
        }
        IconButton { id: prevB; anchors.right: nextB.left; anchors.verticalCenter: parent.verticalCenter; icon: "up"; onClicked: dv.findNext(true) }
        IconButton { id: nextB; anchors.right: closeF.left; anchors.verticalCenter: parent.verticalCenter; icon: "down"; onClicked: dv.findNext(false) }
        IconButton { id: closeF; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; icon: "close"
                     onClicked: { findBar.visible = false; edit.deselect(); findInput.closeSoftwareInputPanel() } }
    }

    Notice {
        id: warn
        z: 1
        anchors { top: findBar.bottom; left: parent.left; right: parent.right; margins: 10 }
        visible: editor.warning !== "" && dv.editing
        icon: "info"; title: "Some parts stay as they are"; text: editor.warning
    }

    // ---- the page -------------------------------------------------------------------
    Flickable {
        id: flick
        anchors { top: warn.visible ? warn.bottom : findBar.bottom; topMargin: warn.visible ? 10 : 0
                  left: parent.left; right: parent.right; bottom: toolbar.top }
        clip: true
        contentWidth: width
        contentHeight: paper.height + 24 + (dv.editing ? 0 : 70)
        boundsBehavior: Flickable.StopAtBounds
        function ensureVisible(r) {
            var top = paper.y + edit.y + r.y, bottom = top + r.height
            if (top < contentY) contentY = Math.max(0, top - 20)
            else if (bottom > contentY + height) contentY = bottom - height + 20
        }
        Rectangle {
            id: paper
            x: dv.width > 500 ? (dv.width - width) / 2 : 10; y: 12
            width: dv.width > 500 ? Math.min(dv.width - 40, 700) : dv.width - 20
            height: Math.max(edit.paintedHeight + 64, flick.height - 24)
            color: T.paper
            radius: 3
            TextEdit {
                id: edit
                x: 22; y: 28; width: paper.width - 44
                wrapMode: TextEdit.Wrap
                textFormat: editor.rich ? TextEdit.RichText : TextEdit.PlainText
                font.pixelSize: editor.rich ? 18 : 16
                font.family: editor.rich ? "" : "monospace"
                color: T.ink
                selectionColor: "#a9c4ff"
                selectedTextColor: T.ink
                readOnly: !dv.editing
                persistentSelection: true
                activeFocusOnPress: dv.editing
                selectByMouse: dv.editing
                cursorVisible: dv.editing && activeFocus
                onCursorPositionChanged: editor.refresh()
                onSelectionEndChanged: editor.refresh()
                onCursorRectangleChanged: if (dv.editing) flick.ensureVisible(cursorRectangle)
            }
            // Find highlight (a read-only TextEdit doesn't paint its selection)
            Rectangle {
                visible: findBar.visible && dv.findHit.length > 0 && !dv.editing
                x: edit.x + dv.hitA.x - 1; y: edit.y + dv.hitA.y
                width: (dv.hitB.y === dv.hitA.y ? dv.hitB.x - dv.hitA.x : edit.width - dv.hitA.x) + 2; height: dv.hitA.height
                radius: 3; color: "#ffd54f"; opacity: 0.55
            }
            MouseArea {
                anchors.fill: parent
                enabled: !dv.editing
                onDoubleClicked: dv.startEditing()
            }
        }
    }

    // Edit button
    Rectangle {
        opacity: dv.editing ? 0 : editMa.pressed ? 0.8 : 1
        visible: opacity > 0
        scale: dv.editing ? 0.8 : editMa.pressed ? 0.94 : 1
        Behavior on opacity { NumberAnimation { duration: 150 } }
        Behavior on scale { NumberAnimation { duration: 150; easing.type: Easing.OutQuad } }
        anchors { right: parent.right; bottom: parent.bottom; margins: 20 }
        width: editRow.width + 40; height: 54; radius: 27
        gradient: Gradient { GradientStop { position: 0; color: T.accent } GradientStop { position: 1; color: T.accent2 } }
        Row {
            id: editRow; anchors.centerIn: parent; spacing: 8
            Image { source: "../icons/edit.svg"; width: 20; height: 20; sourceSize.width: 20; sourceSize.height: 20; anchors.verticalCenter: parent.verticalCenter }
            Text { text: "Edit"; color: "white"; font.pixelSize: 17; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
        }
        MouseArea { id: editMa; anchors.fill: parent; onClicked: dv.startEditing() }
    }

    // ---- formatting toolbar ----------------------------------------------------------
    Rectangle {
        id: toolbar
        anchors.bottom: parent.bottom
        width: parent.width
        height: dv.editing ? 52 : 0
        visible: dv.editing
        color: T.surface
        Rectangle { width: parent.width; height: 1; color: T.line }
        Flickable {
            anchors.fill: parent
            contentWidth: tools.width + 12
            flickableDirection: Flickable.HorizontalFlick
            clip: true
            Row {
                id: tools
                x: 6; y: 4
                // Paragraph style
                Rectangle {
                    visible: editor.rich
                    width: 92; height: 36; y: 4; radius: 10; color: styleMa.pressed ? T.line : T.surface2
                    Behavior on color { ColorAnimation { duration: 120 } }
                    Row {
                        anchors.centerIn: parent; spacing: 4
                        Text { color: T.text; font.pixelSize: 14; font.bold: editor.heading > 0; anchors.verticalCenter: parent.verticalCenter
                               text: ["Body", "Title", "Heading", "Subhead"][editor.heading] }
                        Image { source: "../icons/down.svg"; width: 14; height: 14; sourceSize.width: 14; sourceSize.height: 14; anchors.verticalCenter: parent.verticalCenter }
                    }
                    MouseArea { id: styleMa; anchors.fill: parent; onClicked: stylePop.visible = !stylePop.visible }
                }
                Item { width: 6; height: 1; visible: editor.rich }
                FmtButton { visible: editor.rich; label: "B"; bold: true; on: editor.bold; onClicked: editor.toggleBold() }
                FmtButton { visible: editor.rich; label: "I"; italic: true; on: editor.italic; onClicked: editor.toggleItalic() }
                FmtButton { visible: editor.rich; label: "U"; underline: true; on: editor.underline; onClicked: editor.toggleUnderline() }
                FmtButton { visible: editor.rich; label: "S"; strike: true; on: editor.strike; onClicked: editor.toggleStrike() }
                FmtButton { visible: editor.rich; icon: "bullets"; on: editor.list === 1; onClicked: editor.toggleList(1) }
                FmtButton { visible: editor.rich; icon: "numbers"; on: editor.list === 2; onClicked: editor.toggleList(2) }
                Rectangle { visible: editor.rich; width: 1; height: 28; y: 8; color: T.line }
                FmtButton { icon: "undo"; enabled: editor.canUndo; onClicked: editor.undo() }
                FmtButton { icon: "redo"; enabled: editor.canRedo; onClicked: editor.redo() }
                Text { visible: !editor.rich; y: 12; color: T.sub; font.pixelSize: 14
                       text: "   " + edit.text.length + " characters" }
            }
        }
    }
    Rectangle {
        id: stylePop
        visible: false
        transformOrigin: Item.BottomLeft
        onVisibleChanged: if (visible) popIn.restart()
        ParallelAnimation {
            id: popIn
            NumberAnimation { target: stylePop; property: "opacity"; from: 0; to: 1; duration: 150 }
            NumberAnimation { target: stylePop; property: "scale"; from: 0.92; to: 1; duration: 180; easing.type: Easing.OutCubic }
        }
        z: 5
        anchors { left: parent.left; leftMargin: 8; bottom: toolbar.top; bottomMargin: 6 }
        width: 200; height: styleCol.height + 12; radius: 14; color: T.surface2
        border.width: 1; border.color: T.line
        Column {
            id: styleCol; y: 6; width: parent.width
            Repeater {
                model: [["Title", 1, 24], ["Heading", 2, 20], ["Subhead", 3, 18], ["Body", 0, 16]]
                Item {
                    width: styleCol.width; height: 44
                    Rectangle { anchors.fill: parent; anchors.margins: 2; radius: 10; color: "white"
                                opacity: sm.pressed ? 0.1 : editor.heading === modelData[1] ? 0.06 : 0
                Behavior on opacity { NumberAnimation { duration: 120 } } }
                    Text { x: 16; anchors.verticalCenter: parent.verticalCenter; text: modelData[0]; color: T.text
                           font.pixelSize: modelData[2]; font.bold: modelData[1] > 0 }
                    MouseArea { id: sm; anchors.fill: parent; onClicked: { editor.setHeading(modelData[1]); stylePop.visible = false } }
                }
            }
        }
    }
}
