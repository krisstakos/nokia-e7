import QtQuick 1.1
import "T.js" as T

Rectangle {
    id: bar
    property string title
    property string subtitle
    default property alias actions: actionRow.children
    signal back
    width: parent.width; height: 56
    color: T.bg
    IconButton { id: backBtn; x: 4; anchors.verticalCenter: parent.verticalCenter; icon: "back"; onClicked: bar.back() }
    Column {
        anchors { left: backBtn.right; leftMargin: 2; right: actionRow.left; rightMargin: 4; verticalCenter: parent.verticalCenter }
        Text { width: parent.width; elide: Text.ElideRight; color: T.text; font.pixelSize: 17; font.bold: true; textFormat: Text.PlainText; text: bar.title }
        Text { width: parent.width; elide: Text.ElideRight; color: T.sub; font.pixelSize: 12; textFormat: Text.PlainText; text: bar.subtitle; visible: text !== "" }
    }
    Row { id: actionRow; anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter }
    Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: T.line }
}
