import QtQuick 1.1
import "T.js" as T

// Add or edit a saved host.
Sheet {
    id: hs
    property int index: -1
    property bool useKey: true
    property bool wide: width > 520
    cardHeight: col.height + 40
    onDismissed: close()

    function edit(i) {
        index = i
        var h = i >= 0 ? ssh.hosts[i] : ({})
        name.text = h.name || ""
        host.text = h.host || ""
        port.text = h.port ? String(h.port) : "22"
        user.text = h.user || ""
        pw.text = h.password || ""
        useKey = h.useKey === undefined ? true : h.useKey
        open = true
    }
    function close() {
        var all = [name, host, port, user, pw]
        for (var i = 0; i < all.length; i++) all[i].done()
        open = false
    }
    function save(connect) {
        if (!host.text.replace(/\s/g, "")) { host.focusIt(); return }
        var h = { name: name.text.trim(), host: host.text.trim(), port: parseInt(port.text) || 22,
                  user: user.text.trim(), password: pw.text, useKey: useKey }
        ssh.saveHost(index, h)
        var i = index >= 0 ? index : ssh.hosts.length - 1
        close()
        if (connect) ssh.connectHost(i)
    }

    Flickable {
        x: 16; y: 20; width: parent.width - 32; height: Math.min(col.height, hs.height - 40)
        contentHeight: col.height; clip: true
        Column {
            id: col
            width: parent.width
            spacing: 8
            Text { text: hs.index >= 0 ? "Edit host" : "New host"; color: T.text; font.pixelSize: 18; font.bold: true }
            Grid {
                columns: hs.wide ? 2 : 1
                spacing: 8
                property real cw: hs.wide ? (col.width - 8) / 2 : col.width
                Field { id: host; width: parent.cw; label: "HOST"; hint: "192.168.1.10 or example.com"; hints: Qt.ImhNoAutoUppercase | Qt.ImhUrlCharactersOnly | Qt.ImhNoPredictiveText }
                Row {
                    spacing: 8
                    Field { id: user; width: parent.parent.cw - 78; label: "USER"; hint: "root" }
                    Field { id: port; width: 70; label: "PORT"; hint: "22"; hints: Qt.ImhDigitsOnly }
                }
                Field { id: name; width: parent.cw; label: "NAME (OPTIONAL)"; hint: "home server" }
                Field { id: pw; width: parent.cw; label: "PASSWORD (OPTIONAL)"; hint: "ask when connecting"; secret: true }
            }
            Item {
                width: parent.width; height: 40
                Row {
                    anchors.verticalCenter: parent.verticalCenter; spacing: 8
                    Toggle { checked: hs.useKey; onToggled: hs.useKey = value; anchors.verticalCenter: parent.verticalCenter }
                    Text { text: "Sign in with this phone's key first"; color: T.sub; font.pixelSize: 13; anchors.verticalCenter: parent.verticalCenter }
                }
            }
            Row {
                anchors.right: parent.right
                spacing: 8
                SmallButton { visible: hs.index >= 0; danger: true; text: "Delete"; onClicked: { ssh.removeHost(hs.index); hs.close() } }
                SmallButton { secondary: true; text: "Save"; onClicked: hs.save(false) }
                SmallButton { text: "Connect"; onClicked: hs.save(true) }
            }
        }
    }
}
