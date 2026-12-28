import QtQuick 1.1
import "weather.js" as W

// The home-screen widget, 312x82 like a Symbian^3 wide widget. Weather saves
// this item as a PNG for the widget and shows it in the city list as a preview.
Item {
    id: tile
    property variant w
    property string name
    property bool isLocation: false
    property bool fahrenheit: false
    width: 312; height: 82

    function t(c) { return W.temp(c, fahrenheit) + "°" }

    Rectangle {
        id: bg
        anchors.fill: parent
        radius: 12
        property variant c: W.sky(tile.w ? tile.w.code : 2, tile.w ? tile.w.isDay : true)
        gradient: Gradient {
            GradientStop { position: 0; color: bg.c[0] }
            GradientStop { position: 1; color: bg.c[1] }
        }
        border.color: "#30ffffff"
    }
    Column {
        x: 12; y: 6
        width: 118
        Row {
            spacing: 3
            Image {
                visible: tile.isLocation
                source: "../icons/location.svg"
                width: 9; height: 9; sourceSize.width: 9; sourceSize.height: 9
                anchors.verticalCenter: parent.verticalCenter
            }
            Text {
                text: tile.name; color: "white"
                font.pixelSize: 14; font.weight: Font.DemiBold
                width: 112 - (tile.isLocation ? 12 : 0); elide: Text.ElideRight
            }
        }
        Text {
            text: tile.w ? tile.t(tile.w.temp) : "--"
            color: "white"; font.pixelSize: 34; font.weight: Font.Light
            height: 38
        }
        Text {
            text: tile.w ? tile.w.desc + "  H:" + tile.t(tile.w.hi) + " L:" + tile.t(tile.w.lo) : "Open Weather to update"
            color: "#e6ffffff"; font.pixelSize: 10
            width: 118; elide: Text.ElideRight
        }
    }
    Row {
        x: 132; y: 9
        Repeater {
            // The next five hours (skipping the sunrise/sunset markers).
            model: {
                var out = []
                var h = tile.w ? tile.w.hourly : []
                for (var i = 0; i < h.length && out.length < 5; i++)
                    if (h[i].temp !== null) out.push(h[i])
                return out
            }
            delegate: Column {
                width: 34
                spacing: 2
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: modelData.label; color: "#ccffffff"; font.pixelSize: 11
                }
                WeatherIcon { anchors.horizontalCenter: parent.horizontalCenter; name: modelData.icon; size: 24 }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: tile.t(modelData.temp); color: "white"; font.pixelSize: 13
                }
            }
        }
    }
}
