import QtQuick 1.1
import "T.js" as T

// One text field (device name, IP address) or a multi-line message.
Sheet {
    id: s
    property string title
    property string action: "OK"
    property bool multiline: false
    property string hint
    property string text: multiline ? area.text : input.text
    property int inputHints: Qt.ImhNone
    signal accepted(string text)
    cardHeight: col.height + 44
    onDismissed: close()

    function show(t, initial) {
        title = t
        input.text = initial || ""
        area.text = initial || ""
        open = true
        if (multiline) area.forceActiveFocus(); else { input.forceActiveFocus(); input.selectAll() }
    }
    function close() {
        input.closeSoftwareInputPanel()
        area.closeSoftwareInputPanel()
        input.focus = false
        area.focus = false
        open = false
    }
    function submit() {
        var v = s.text
        close()
        accepted(v)
    }

    Column {
        id: col
        x: 20; y: 24; width: parent.width - 40
        spacing: 12
        Text { text: s.title; color: T.text; font.pixelSize: 19; font.bold: true }
        Rectangle {
            visible: !s.multiline
            width: parent.width; height: 48; radius: 12; color: T.bg
            border.width: 2; border.color: input.activeFocus ? T.accent : T.line
            TextInput { id: input; anchors.fill: parent; anchors.margins: 13; color: T.text; font.pixelSize: 17
                        selectByMouse: true; inputMethodHints: s.inputHints; onAccepted: s.submit() }
            Text { anchors.fill: input; visible: input.text === ""; text: s.hint; color: T.sub; font.pixelSize: 17 }
        }
        Rectangle {
            visible: s.multiline
            width: parent.width; height: 130; radius: 12; color: T.bg
            border.width: 2; border.color: area.activeFocus ? T.accent : T.line
            Flickable {
                id: af
                anchors.fill: parent; anchors.margins: 12
                contentHeight: area.paintedHeight; clip: true
                TextEdit { id: area; width: af.width; wrapMode: TextEdit.Wrap; color: T.text; font.pixelSize: 16; selectByMouse: true
                           onCursorRectangleChanged: if (cursorRectangle.y + cursorRectangle.height > af.contentY + af.height)
                                                         af.contentY = cursorRectangle.y + cursorRectangle.height - af.height }
            }
            Text { anchors { fill: parent; margins: 12 } visible: area.text === ""; text: s.hint; color: T.sub; font.pixelSize: 16 }
        }
        Row {
            anchors.right: parent.right
            spacing: 10
            PrimaryButton { secondary: true; text: "Cancel"; onClicked: s.close() }
            PrimaryButton { text: s.action; enabled: s.text.replace(/\s/g, "") !== ""; onClicked: s.submit() }
        }
    }
}
