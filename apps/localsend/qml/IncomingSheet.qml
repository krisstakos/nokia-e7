import QtQuick 1.1
import "T.js" as T

// Someone wants to send files (accept / decline), or sent a text message.
Sheet {
    id: s
    property variant req: ls.incoming
    property bool isText: req.kind === "text"
    open: req.kind !== undefined
    modal: !isText
    cardHeight: col.height + 44
    onDismissed: ls.dismissMessage()

    Column {
        id: col
        x: 20; y: 26; width: parent.width - 40
        spacing: 12
        Row {
            spacing: 12
            Rectangle { width: 46; height: 46; radius: 23; color: T.accent2
                        Glyph { anchors.centerIn: parent; size: 22; name: s.isText ? "text" : T.deviceIcon(s.req.deviceType) } }
            Column {
                anchors.verticalCenter: parent.verticalCenter
                width: col.width - 60
                Text { width: parent.width; elide: Text.ElideRight; text: s.req.from || ""; color: T.text; font.pixelSize: 19; font.bold: true }
                Text { width: parent.width; elide: Text.ElideRight; color: T.sub; font.pixelSize: 13
                       text: s.isText ? "sent you a message"
                                      : "wants to send " + s.req.count + (s.req.count === 1 ? " file" : " files") + " (" + T.size(s.req.total || 0) + ")" }
            }
        }
        // message text
        Rectangle {
            visible: s.isText
            width: col.width; height: Math.min(msg.paintedHeight + 24, 240); radius: 12; color: T.bg
            Flickable {
                anchors.fill: parent; anchors.margins: 12
                contentHeight: msg.paintedHeight; clip: true
                TextEdit { id: msg; width: parent.width; readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap
                           text: s.isText ? s.req.text : ""; color: T.text; font.pixelSize: 15 }
            }
        }
        // file list (first few)
        Column {
            visible: !s.isText
            width: col.width; spacing: 4
            Repeater {
                model: s.isText || !s.req.files ? [] : s.req.files.slice(0, 5)
                Item {
                    width: col.width; height: 30
                    Glyph { anchors.verticalCenter: parent.verticalCenter; name: T.kindIcon(T.kindOfMime(modelData.mime)); size: 18 }
                    Text { x: 28; width: parent.width - 110; anchors.verticalCenter: parent.verticalCenter; elide: Text.ElideMiddle
                           text: modelData.name; color: T.text; font.pixelSize: 14 }
                    Text { anchors { right: parent.right; verticalCenter: parent.verticalCenter }
                           text: T.size(modelData.size); color: T.sub; font.pixelSize: 12 }
                }
            }
            Text { visible: s.req.count > 5; text: "and " + (s.req.count - 5) + " more"; color: T.sub; font.pixelSize: 13 }
        }
        Row {
            anchors.right: parent.right
            spacing: 10
            PrimaryButton { visible: s.isText; secondary: true; icon: "copy"; text: "Copy"
                            onClicked: { ls.copyText(s.req.text); ls.dismissMessage() } }
            PrimaryButton { visible: s.isText; text: "Close"; onClicked: ls.dismissMessage() }
            PrimaryButton { visible: !s.isText; secondary: true; text: "Decline"; onClicked: ls.decline() }
            PrimaryButton { visible: !s.isText; icon: "check"; text: "Accept"; onClicked: ls.accept() }
        }
    }
}
