import QtQuick 1.1
import "T.js" as T

// Name entry: new document, rename, save as / convert.
Sheet {
    id: s
    property string title
    property string action: "Create"
    property bool showTypes: true
    property bool allowEmpty: false
    property alias maxLength: input.maximumLength
    property string type: "docx"
    property alias text: input.text
    signal accepted(string text, string type)
    cardHeight: col.height + 40
    onOpenChanged: if (open) { input.forceActiveFocus(); input.selectAll() } else input.closeSoftwareInputPanel()
    onDismissed: open = false
    Column {
        id: col
        x: 20; y: 24; width: parent.width - 40
        spacing: 14
        Text { text: s.title; color: T.text; font.pixelSize: 20; font.bold: true }
        Rectangle {
            width: parent.width; height: 50; radius: 12; color: T.bg
            border.width: 2; border.color: input.activeFocus ? T.accent : T.line
            TextInput { id: input; anchors.fill: parent; anchors.margins: 14; color: T.text; font.pixelSize: 17
                        selectByMouse: true; onAccepted: if (s.allowEmpty || input.text.replace(/\s/g, "") !== "") s.accepted(input.text, s.type) }
        }
        Row {
            visible: s.showTypes
            spacing: 8
            Repeater {
                model: [["docx", "Word"], ["odt", "ODT"], ["txt", "Text"]]
                Chip { text: modelData[1]; selected: s.type === modelData[0]; onClicked: s.type = modelData[0] }
            }
        }
        Row {
            anchors.right: parent.right
            spacing: 10
            PrimaryButton { secondary: true; text: "Cancel"; onClicked: s.open = false }
            PrimaryButton { text: s.action; enabled: s.allowEmpty || input.text.replace(/\s/g, "") !== ""; onClicked: s.accepted(input.text, s.type) }
        }
    }
}
