import QtQuick 1.1
import "T.js" as T

// Labelled one-line text field.
Column {
    id: f
    property string label
    property alias text: input.text
    property string hint
    property bool secret
    property int hints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
    signal accepted
    function focusIt() { input.forceActiveFocus() }
    function done() { input.closeSoftwareInputPanel(); input.focus = false }
    spacing: 3
    Text { text: f.label; color: T.sub; font.pixelSize: 11; font.bold: true }
    Rectangle {
        width: f.width; height: 38; radius: 10; color: T.bg
        border.width: 2; border.color: input.activeFocus ? T.accent : T.line
        TextInput { id: input; anchors { fill: parent; leftMargin: 10; rightMargin: 10; topMargin: 9 }
                    color: T.text; font.pixelSize: 15; selectByMouse: true
                    echoMode: f.secret ? TextInput.Password : TextInput.Normal
                    inputMethodHints: f.hints | (f.secret ? Qt.ImhHiddenText : 0)
                    onAccepted: f.accepted() }
        Text { anchors.fill: input; visible: input.text === "" && !input.activeFocus; text: f.hint; color: T.sub; font.pixelSize: 15; opacity: 0.6 }
        MouseArea { anchors.fill: parent; onClicked: { input.forceActiveFocus(); input.openSoftwareInputPanel() } }
    }
}
