import QtQuick 1.1
import "T.js" as T

// Questions a connection asks before it is ready, shown on its own pane:
// trust the host key, or type a password / answer keyboard-interactive prompts.
Item {
    id: pc
    property variant session: null
    property bool compact: false
    property bool has: session !== null && session !== undefined
    property string kind: has ? session.prompt : ""
    property variant info: has ? session.promptInfo : ({})
    property bool secret: kind === "password" || (kind === "prompts" && info.echo && info.echo.length && !info.echo[0])
    property int fs: compact ? 12 : 15

    onKindChanged: if (kind === "password" || kind === "prompts") { field.text = ""; focusTimer.restart() }
    onVisibleChanged: if (visible && (kind === "password" || kind === "prompts")) focusTimer.restart()
    Timer { id: focusTimer; interval: 50; onTriggered: if (pc.visible && pc.session === ssh.current) field.forceActiveFocus() }

    function submit() {
        if (!has) return
        var v = field.text
        field.text = ""
        field.closeSoftwareInputPanel()
        if (kind === "password") session.answerPassword(v, remember.checked)
        else session.answerPrompts([v])
        workspace.takeFocus()
    }

    Rectangle { anchors.fill: parent; color: "black"; opacity: 0.55 }
    MouseArea { anchors.fill: parent }

    Rectangle {
        id: card
        anchors.centerIn: parent
        width: Math.min(parent.width - (pc.compact ? 10 : 32), 440)
        height: Math.min(parent.height - 8, col.height + (pc.compact ? 16 : 32))
        radius: pc.compact ? 10 : 16
        color: T.surface
        border.width: 1; border.color: pc.kind === "hostkey" && pc.info.changed ? T.danger : T.line
        clip: true

        Column {
            id: col
            x: pc.compact ? 8 : 16; y: pc.compact ? 8 : 16
            width: parent.width - 2 * x
            spacing: pc.compact ? 5 : 10

            // -- host key
            Row {
                visible: pc.kind === "hostkey"
                spacing: 8
                Glyph { name: "key"; size: pc.compact ? 14 : 20; anchors.verticalCenter: parent.verticalCenter }
                Text { text: pc.info.changed ? "Host key changed!" : "New host — trust it?"; font.bold: true; font.pixelSize: pc.fs + 2
                       color: pc.info.changed ? T.danger : T.text; anchors.verticalCenter: parent.verticalCenter }
            }
            Text {
                visible: pc.kind === "hostkey"
                width: parent.width; wrapMode: Text.WrapAnywhere
                font.pixelSize: pc.compact ? 10 : 12; color: T.sub
                text: pc.info.changed
                      ? "The key of " + pc.info.host + " is not the one saved before. Someone may be listening in. Only trust it if you know why."
                      : pc.info.host + " · " + pc.info.type
            }
            Rectangle {
                visible: pc.kind === "hostkey"
                width: parent.width; height: fp.paintedHeight + (pc.compact ? 6 : 12); radius: 8; color: T.bg
                Text { id: fp; anchors.centerIn: parent; width: parent.width - 12; wrapMode: Text.WrapAnywhere
                       horizontalAlignment: Text.AlignHCenter
                       text: pc.info.fingerprint || ""; color: T.accent; font.family: T.mono; font.pixelSize: pc.compact ? 10 : 13 }
            }

            // -- password / prompts
            Text {
                visible: pc.kind === "prompts" && (pc.info.instruction || "") !== ""
                width: parent.width; wrapMode: Text.WordWrap; color: T.sub; font.pixelSize: pc.fs - 2
                text: pc.info.instruction || ""
            }
            Text {
                visible: pc.kind === "password" || pc.kind === "prompts"
                width: parent.width; elide: Text.ElideMiddle
                text: (pc.kind === "password" && pc.info.retry ? "Wrong password. " : "") + (pc.info.text || "")
                color: pc.info.retry ? T.warn : T.text; font.pixelSize: pc.fs; font.bold: true
            }
            Rectangle {
                visible: pc.kind === "password" || pc.kind === "prompts"
                width: parent.width; height: pc.compact ? 28 : 44; radius: pc.compact ? 8 : 12; color: T.bg
                border.width: 2; border.color: field.activeFocus ? T.accent : T.line
                TextInput {
                    id: field
                    anchors { fill: parent; leftMargin: 10; rightMargin: 10; topMargin: pc.compact ? 6 : 12 }
                    color: T.text; font.pixelSize: pc.fs + 1
                    echoMode: pc.secret ? TextInput.Password : TextInput.Normal
                    inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText | (pc.secret ? Qt.ImhHiddenText : 0)
                    onAccepted: pc.submit()
                }
                MouseArea { anchors.fill: parent; onClicked: { field.forceActiveFocus(); field.openSoftwareInputPanel() } }
            }

            // -- buttons
            Item {
                width: parent.width; height: pc.compact ? 26 : 44
                Row {
                    visible: pc.kind === "password"
                    anchors.verticalCenter: parent.verticalCenter
                    spacing: 6
                    Toggle { id: remember; checked: false; onToggled: checked = value; scale: pc.compact ? 0.7 : 1
                             anchors.verticalCenter: parent.verticalCenter }
                    Text { text: "Remember"; color: T.sub; font.pixelSize: pc.fs - 2; anchors.verticalCenter: parent.verticalCenter }
                }
                Row {
                    anchors.right: parent.right
                    spacing: 6
                    SmallButton { compact: pc.compact; text: pc.kind === "hostkey" ? "Reject" : "Cancel"; secondary: true
                                  onClicked: { if (pc.kind === "hostkey") pc.session.acceptHostKey(false); else pc.session.cancelPrompt() } }
                    SmallButton { compact: pc.compact; danger: !!(pc.kind === "hostkey" && pc.info.changed)
                                  text: pc.kind === "hostkey" ? "Trust" : "Sign in"
                                  onClicked: { if (pc.kind === "hostkey") { pc.session.acceptHostKey(true); workspace.takeFocus() } else pc.submit() } }
                }
            }
        }
    }
}
