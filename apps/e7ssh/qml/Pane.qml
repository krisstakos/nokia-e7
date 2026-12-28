import QtQuick 1.1
import E7Ssh 1.0
import "T.js" as T

// One quadrant (or the whole screen): header, terminal, sign-in prompts.
Rectangle {
    id: pane
    property int slot
    property variant session: null
    property bool focused
    property bool header
    property alias fontIndex: term.fontIndex
    property bool hasSession: session !== null && session !== undefined
    signal activated
    signal menu

    color: T.bg
    radius: header ? 6 : 0
    clip: true

    // ---- header (split view) ----------------------------------------------------------------------
    Rectangle {
        id: head
        visible: pane.header
        width: parent.width; height: visible ? 18 : 0
        color: pane.focused ? "#1b3a36" : T.surface
        Rectangle {   // the quadrant's key: Ctrl+Shift+<key> puts a connection here
            x: 3; anchors.verticalCenter: parent.verticalCenter
            width: 14; height: 14; radius: 4
            color: pane.focused ? T.accent : T.surface2
            Text { anchors.centerIn: parent; text: T.quadrantKeys[pane.slot]; font.pixelSize: 9; font.bold: true
                   color: pane.focused ? T.onAccent : T.sub }
        }
        Rectangle { visible: pane.hasSession; x: 22; anchors.verticalCenter: parent.verticalCenter
                    width: 6; height: 6; radius: 3; color: pane.hasSession ? T.statusColor(session.status) : T.sub }
        Text {
            x: pane.hasSession ? 32 : 22; anchors.verticalCenter: parent.verticalCenter
            width: parent.width - x - 60; elide: Text.ElideRight
            text: pane.hasSession ? session.label : T.quadrantNames[pane.slot]
            color: pane.focused ? T.text : T.sub; font.pixelSize: 11; font.bold: pane.focused
        }
        Text {
            anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter }
            visible: pane.hasSession
            text: pane.hasSession ? term.cols + "×" + term.rows : ""
            color: T.sub; font.pixelSize: 9
        }
        MouseArea { anchors.fill: parent; onClicked: pane.activated(); onPressAndHold: pane.menu() }
    }

    // ---- terminal -----------------------------------------------------------------------------------
    TerminalView {
        id: term
        anchors { top: head.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        visible: pane.hasSession
        session: pane.hasSession ? pane.session : null
        active: pane.focused && pane.hasSession && session.prompt === ""
        onTapped: pane.activated()
        onLongPressed: pane.menu()
    }

    // ---- empty quadrant -------------------------------------------------------------------------
    Item {
        anchors { top: head.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        visible: !pane.hasSession
        MouseArea { anchors.fill: parent; onClicked: { pane.activated(); app.newConnection() } }
        Column {
            anchors.centerIn: parent
            spacing: 6
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                width: 40; height: 40; radius: 20
                color: pane.focused ? T.accent : T.surface2
                Glyph { anchors.centerIn: parent; name: "plus"; size: 22 }
            }
            Text { anchors.horizontalCenter: parent.horizontalCenter; text: "New connection here"
                   color: pane.focused ? T.text : T.sub; font.pixelSize: 13; font.bold: true }
            Text { anchors.horizontalCenter: parent.horizontalCenter; horizontalAlignment: Text.AlignHCenter
                   visible: pane.height > 120
                   text: "Ctrl+Shift+N  connect\nCtrl+Shift+J / K  bring one here"
                   color: T.sub; font.pixelSize: 10; lineHeight: 1.2 }
        }
    }

    // ---- focus ring (split view) ----------------------------------------------------------------
    Rectangle {
        anchors.fill: parent
        visible: pane.header
        color: "transparent"; radius: pane.radius
        border.width: pane.focused ? 2 : 1
        border.color: pane.focused ? T.accent : T.line
    }

    // ---- prompts: host key, password, keyboard-interactive ---------------------------------
    PromptCard {
        anchors { top: head.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        session: pane.hasSession ? pane.session : null
        compact: pane.header
        visible: pane.hasSession && pane.session.prompt !== ""
    }
}
