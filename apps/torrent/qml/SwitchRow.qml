import QtQuick 1.1
import "T.js" as T

Item {
    id: r
    property string title
    property string detail
    property bool checked
    signal toggled(bool value)
    width: parent ? parent.width : 300; height: Math.max(58, c.height + 18)
    Column {
        id: c
        x: 50; width: parent.width - 130; anchors.verticalCenter: parent.verticalCenter; spacing: 2
        Text { text: r.title; color: T.text; font.pixelSize: 15 }
        Text { width: parent.width; wrapMode: Text.WordWrap; text: r.detail; color: T.sub; font.pixelSize: 12; visible: r.detail !== "" }
    }
    Toggle { anchors { right: parent.right; rightMargin: 16; verticalCenter: parent.verticalCenter }
             checked: r.checked; onToggled: r.toggled(value) }
}
