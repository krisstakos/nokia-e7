import QtQuick 1.1
import "T.js" as T

// Home-screen widget. Symbian^3 only has full-width 312x82 slots and reports a
// tap on the whole widget, so the app maps where the finger was to the three
// thirds: previous | play/pause | next. The buttons sit in those thirds.
Item {
    id: w
    property string title
    property string subtitle
    property string art
    property string mode            // net | fm | music | "" (nothing yet)
    property bool playing
    property bool busy
    width: 312; height: 82

    Rectangle {
        anchors.fill: parent
        radius: 16
        border.width: 1; border.color: "#33384a"
        gradient: Gradient {
            GradientStop { position: 0; color: "#232634" }
            GradientStop { position: 1; color: "#12131a" }
        }
    }
    // Thin accent line along the top while something plays.
    Rectangle {
        visible: w.playing
        x: 18; y: 1; width: parent.width - 36; height: 2
        gradient: Gradient { GradientStop { position: 0; color: T.accent } GradientStop { position: 1; color: T.accent2 } }
    }

    // ---- what's playing -------------------------------------------------------------
    Tile {
        id: tile
        x: 10; y: 8; width: 28; height: 28
        name: w.art || "Radio"
        label: w.mode === "fm" ? "FM" : T.initials(w.art || "Radio")
        fontScale: 0.38
    }
    Text {
        id: titleText
        x: 46; y: 6; width: modeIcon.x - x - 6
        elide: Text.ElideRight
        text: w.title || "Omni Radio"
        color: T.text; font.pixelSize: 14; font.bold: true
    }
    Text {
        x: 46; y: 23; width: modeIcon.x - x - 6
        elide: Text.ElideRight
        text: w.subtitle
        color: w.playing ? "#c9cede" : T.sub; font.pixelSize: 11
    }
    Image {
        id: modeIcon
        x: parent.width - 26; y: 10; width: 16; height: 16
        sourceSize.width: 16; sourceSize.height: 16
        opacity: 0.45; smooth: true
        source: "qrc:/icons/" + (w.mode === "fm" ? "radio" : w.mode === "music" ? "music" : "globe") + ".svg"
    }

    // ---- buttons, one per third -----------------------------------------------------
    Item {
        y: 40; width: parent.width; height: 38
        Image {
            x: Math.round(w.width / 6 - width / 2); anchors.verticalCenter: parent.verticalCenter
            width: 22; height: 22; sourceSize.width: 22; sourceSize.height: 22; smooth: true
            source: "qrc:/icons/prev.svg"; opacity: 0.85
        }
        Rectangle {
            x: Math.round(w.width / 2 - width / 2); anchors.verticalCenter: parent.verticalCenter
            width: 36; height: 36; radius: 18
            gradient: Gradient { GradientStop { position: 0; color: T.accent } GradientStop { position: 1; color: T.accent2 } }
            Image {
                visible: !w.busy
                anchors.centerIn: parent
                anchors.horizontalCenterOffset: w.playing ? 0 : 1
                width: 18; height: 18; sourceSize.width: 18; sourceSize.height: 18; smooth: true
                source: w.playing ? "qrc:/icons/pause.svg" : "qrc:/icons/play.svg"
            }
            Text {
                visible: w.busy
                anchors.centerIn: parent
                text: "•••"; color: "white"; font.pixelSize: 12; font.bold: true
            }
        }
        Image {
            x: Math.round(w.width * 5 / 6 - width / 2); anchors.verticalCenter: parent.verticalCenter
            width: 22; height: 22; sourceSize.width: 22; sourceSize.height: 22; smooth: true
            source: "qrc:/icons/next.svg"; opacity: 0.85
        }
    }
}
