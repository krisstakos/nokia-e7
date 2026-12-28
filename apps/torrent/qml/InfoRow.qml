import QtQuick 1.1
import "T.js" as T

// "Label .......... value" line in the details/info lists.
Item {
    property string label
    property string value
    property bool selectable: false
    width: parent ? parent.width : 300
    height: Math.max(30, v.paintedHeight + 10)
    Text { id: l; width: 120; y: 5; text: parent.label; color: T.sub; font.pixelSize: 13 }
    Text { id: v; x: 128; y: 5; width: parent.width - 128; text: parent.value; color: T.text; font.pixelSize: 13
           wrapMode: Text.WrapAnywhere; maximumLineCount: 4; elide: Text.ElideRight }
}
