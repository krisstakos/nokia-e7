import QtQuick 1.1
import "T.js" as T

// This phone's ed25519 key: copy it into ~/.ssh/authorized_keys on servers.
Sheet {
    id: ks
    cardHeight: col.height + 40
    onDismissed: open = false
    Column {
        id: col
        x: 16; y: 22; width: parent.width - 32
        spacing: 10
        Row {
            spacing: 10
            Glyph { name: "key"; size: 22; anchors.verticalCenter: parent.verticalCenter }
            Column {
                Text { text: "This phone's key"; color: T.text; font.pixelSize: 18; font.bold: true }
                Text { text: "ed25519 · " + ssh.keyFingerprint; color: T.sub; font.pixelSize: 11 }
            }
        }
        Rectangle {
            width: parent.width; height: pk.paintedHeight + 16; radius: 10; color: T.bg
            Text { id: pk; anchors.centerIn: parent; width: parent.width - 16; wrapMode: Text.WrapAnywhere
                   text: ssh.publicKey; color: T.accent; font.family: T.mono; font.pixelSize: 11 }
        }
        Text { width: parent.width; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 12
               text: "Add this line to ~/.ssh/authorized_keys on your servers to sign in without a password. To use a key you already have instead, copy an unencrypted id_ed25519 to the memory card and tap Import." }
        Flow {
            width: parent.width; spacing: 8
            SmallButton { text: "Copy"; onClicked: ssh.copyPublicKey() }
            SmallButton { secondary: true; text: "Save to card"; onClicked: ssh.exportPublicKey() }
            SmallButton { secondary: true; text: "Import"; onClicked: app.toast(ssh.importKey()) }
            SmallButton { secondary: true; text: "New key"; onClicked: { ssh.newKey(); app.toast("New key made: add it to your servers again") } }
        }
    }
}
