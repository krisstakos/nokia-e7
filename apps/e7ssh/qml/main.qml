import QtQuick 1.1
import com.nokia.symbian 1.1
import "T.js" as T

// E7 SSH: saved hosts (home) and the terminal workspace with up to four
// connections side by side. See src/manager.h for the keyboard combos.
Window {
    id: app
    property bool landscape: width > height

    function toast(t) { toastText.text = t; toastBox.opacity = 1; toastTimer.restart() }
    function newConnection() { ssh.page = "home"; home.focusQuick() }
    function editHost(i) { hostSheet.edit(i) }

    Connections {
        target: ssh
        onShortcut: {
            if (name === "new") app.newConnection()
            else if (name === "help") help.open = true
            else if (name.indexOf("toast:") === 0) app.toast(name.substring(6))
        }
    }

    Rectangle { anchors.fill: parent; color: T.bg }

    Workspace { id: workspace; anchors.fill: parent; visible: ssh.page === "workspace"; opacity: visible ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: 150 } } }
    HomePage { id: home; anchors.fill: parent; visible: ssh.page === "home"; opacity: visible ? 1 : 0
               Behavior on opacity { NumberAnimation { duration: 150 } } }

    HostSheet { id: hostSheet }
    KeySheet { id: keySheet }
    HelpSheet { id: help }

    Rectangle {
        id: toastBox
        z: 100
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 48 }
        width: Math.min(parent.width - 32, toastText.paintedWidth + 32); height: toastText.paintedHeight + 18
        radius: 14; color: "#f02a3a3e"
        opacity: 0; visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        Text { id: toastText; anchors.centerIn: parent; width: Math.min(app.width - 64, implicitWidth)
               wrapMode: Text.WordWrap; color: T.text; font.pixelSize: 14; horizontalAlignment: Text.AlignHCenter }
        Timer { id: toastTimer; interval: 2400; onTriggered: toastBox.opacity = 0 }
    }

    Component.onCompleted: {
        if (forcedOrientation == "landscape") screen.allowedOrientations = Screen.Landscape
        else if (forcedOrientation == "portrait") screen.allowedOrientations = Screen.Portrait
    }
}
