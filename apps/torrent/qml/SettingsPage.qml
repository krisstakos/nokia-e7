import QtQuick 1.1
import "T.js" as T

// Settings: download folder, limits, connections (DHT/PEX/UPnP), encryption, TLS.
Rectangle {
    id: sp
    property bool open: false
    property variant s: app.settings
    signal pickFolder
    signal editNumber(string key, string title, string hint)
    color: T.bg
    anchors.fill: parent
    z: 20
    opacity: open ? 1 : 0
    visible: opacity > 0
    Behavior on opacity { NumberAnimation { duration: 180 } }

    function set(key, value) { var m = {}; m[key] = value; app.saveSettings(m) }
    function limitText(v) { return v > 0 ? v + " KB/s" : "Unlimited" }

    Rectangle {
        id: bar
        width: parent.width; height: 56; color: T.surface; z: 2
        IconButton { x: 4; anchors.verticalCenter: parent.verticalCenter; icon: "back"; onClicked: sp.open = false }
        Text { x: 52; anchors.verticalCenter: parent.verticalCenter; text: "Settings"; color: T.text; font.pixelSize: 18; font.bold: true }
    }

    Flickable {
        anchors { top: bar.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        contentHeight: col.height + 30
        Column {
            id: col
            x: 0; y: 10; width: parent.width

            SectionTitle { x: 16; text: "Storage"; height: 28 }
            SettingRow { title: "Download folder"; value: files.nativePath(sp.s.downloadDir || ""); icon: "folder"; onClicked: sp.pickFolder() }

            SectionTitle { x: 16; text: "Speed"; height: 36; verticalAlignment: Text.AlignBottom }
            SettingRow { title: "Download limit"; value: sp.limitText(sp.s.dlLimit); icon: "download"
                         onClicked: sp.editNumber("dlLimit", "Download limit (KB/s)", "0 = unlimited") }
            SettingRow { title: "Upload limit"; value: sp.limitText(sp.s.ulLimit); icon: "upload"
                         onClicked: sp.editNumber("ulLimit", "Upload limit (KB/s)", "0 = unlimited") }
            SettingRow { title: "Stop seeding at ratio"; value: sp.s.seedRatio > 0 ? Number(sp.s.seedRatio).toFixed(1) : "Never"; icon: "upload"
                         onClicked: sp.editNumber("seedRatio", "Stop seeding at ratio", "e.g. 1.0, 0 = keep seeding") }

            SectionTitle { x: 16; text: "Connections"; height: 36; verticalAlignment: Text.AlignBottom }
            SettingRow { title: "Peers per torrent"; value: String(sp.s.maxPeers); icon: "peers"
                         onClicked: sp.editNumber("maxPeers", "Peers per torrent", "5–200 (40 is good on the E7)") }
            SettingRow { title: "Active downloads"; value: sp.s.maxActive > 0 ? String(sp.s.maxActive) : "No limit"; icon: "list"
                         onClicked: sp.editNumber("maxActive", "Active downloads", "Others wait in the queue; 0 = no limit") }
            SettingRow { title: "Upload slots"; value: String(sp.s.uploadSlots); icon: "upload"
                         onClicked: sp.editNumber("uploadSlots", "Upload slots per torrent", "1–20") }
            SettingRow { title: "Listening port"; value: String(sp.s.port); icon: "server"
                         onClicked: sp.editNumber("port", "Listening port (TCP + UDP)", "1024–65535") }
            SwitchRow { title: "DHT"; detail: "Find peers without trackers (needed for most magnets)"; checked: sp.s.dht; onToggled: sp.set("dht", value) }
            SwitchRow { title: "Peer exchange"; detail: "Learn peers from connected peers"; checked: sp.s.pex; onToggled: sp.set("pex", value) }
            SwitchRow { title: "Open port on router (UPnP)"; detail: sp.s.upnp ? app.upnpStatus : "Lets peers connect to you over Wi-Fi"
                        checked: sp.s.upnp; onToggled: sp.set("upnp", value) }

            SectionTitle { x: 16; text: "Security"; height: 36; verticalAlignment: Text.AlignBottom }
            Item {
                id: encRow
                width: parent.width; height: encTitle.height + encDetail.paintedHeight + seg.height + 30
                Glyph { x: 16; y: 12; name: "lock"; size: 18; opacity: 0.7 }
                Text { id: encTitle; x: 50; y: 10; text: "Protocol encryption"; color: T.text; font.pixelSize: 16 }
                Text { id: encDetail; x: 50; anchors.top: encTitle.bottom; anchors.topMargin: 2; width: parent.width - 66
                       wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 12
                       text: ["Plain connections only.",
                              "Encrypts peer traffic when the peer supports it (most do). Helps against ISP throttling.",
                              "Only encrypted peers. Fewer peers, nothing readable on the wire."][sp.s.encryption === undefined ? 1 : sp.s.encryption] }
                Rectangle {
                    id: seg
                    x: 50; anchors.top: encDetail.bottom; anchors.topMargin: 10
                    width: parent.width - 66; height: 38; radius: 10; color: T.surface
                    Row {
                        anchors.fill: parent; anchors.margins: 3
                        Repeater {
                            model: ["Off", "Prefer", "Require"]
                            Rectangle {
                                width: (seg.width - 6) / 3; height: seg.height - 6; radius: 8
                                property bool on: (sp.s.encryption === undefined ? 1 : sp.s.encryption) === index
                                color: on ? T.accent : "transparent"
                                Text { anchors.centerIn: parent; text: modelData; font.pixelSize: 14; font.bold: parent.on
                                       color: parent.on ? T.bg : T.text }
                                MouseArea { anchors.fill: parent; onClicked: sp.set("encryption", index) }
                            }
                        }
                    }
                }
            }
            SwitchRow { title: "Verify HTTPS certificates"; detail: "Recommended. Off only for trackers with broken certificates"
                        checked: sp.s.verifyTls; onToggled: sp.set("verifyTls", value) }
            Item {
                width: parent.width; height: tlsText.paintedHeight + 20
                Glyph { x: 16; y: 10; name: "lock"; size: 18; opacity: 0.7 }
                Text { id: tlsText; x: 48; y: 10; width: parent.width - 64; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 12
                       text: app.tlsInfo() + ". Built into the app, so HTTPS trackers work with TLS 1.3 even though Symbian's own SSL stops at TLS 1.0." }
            }

            SectionTitle { x: 16; text: "About"; height: 36; verticalAlignment: Text.AlignBottom }
            Text { x: 16; width: parent.width - 32; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: 12
                   text: "E7 Torrent 0.2: BitTorrent v1 with magnet links, DHT, PEX, UDP/HTTP/HTTPS trackers, protocol encryption, UPnP, " +
                         "fast resume and per-file selection. Files over 4 GB can't be stored on the phone's FAT32 drives." }
        }
    }
}
