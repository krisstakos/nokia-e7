import QtQuick 1.1
import "weather.js" as W

// The grid of detail tiles under the forecasts.
Grid {
    id: g
    property variant w
    property bool fahrenheit
    property int tileWidth: (width - spacing * (columns - 1)) / columns
    columns: 2
    spacing: 10

    Tile {
        width: g.tileWidth; title: "Feels Like"; icon: "thermo"
        value: g.w ? W.temp(g.w.feels, g.fahrenheit) + "°" : ""
        note: !g.w ? "" : Math.abs(g.w.feels - g.w.temp) < 1.5 ? "Similar to the actual temperature."
              : g.w.feels < g.w.temp ? "Wind is making it feel colder." : "Humidity is making it feel warmer."
    }
    Tile {
        width: g.tileWidth; title: "UV Index"; icon: "uv"
        value: g.w ? Math.round(g.w.uv) + "" : ""
        note: g.w ? W.uvLabel(g.w.uv) + (g.w.uvMax > g.w.uv + 0.5 ? ". Max " + Math.round(g.w.uvMax) + " today." : ".") : ""
        // Green-to-violet scale with a dot at today's value.
        Item {
            y: 40; width: parent.width; height: 5
            Rectangle {
                width: parent.height; height: parent.width
                x: (parent.width - width) / 2; y: (parent.height - height) / 2
                rotation: -90; radius: 2.5
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "#7ad35a" }
                    GradientStop { position: 0.3; color: "#f5d443" }
                    GradientStop { position: 0.55; color: "#f7963a" }
                    GradientStop { position: 0.8; color: "#ee4c4c" }
                    GradientStop { position: 1.0; color: "#a259d9" }
                }
            }
            Rectangle {
                width: 9; height: 9; radius: 4.5; color: "white"; border.color: "#40000000"
                anchors.verticalCenter: parent.verticalCenter
                x: g.w ? Math.min(parent.width - 9, parent.width * Math.min(g.w.uv, 11) / 11) : 0
            }
        }
    }
    Tile {
        width: g.tileWidth; title: "Wind"; icon: "wind"
        value: g.w ? W.wind(g.w.wind, g.fahrenheit) : ""
        valueSize: 24
        note: g.w ? "From the " + W.compass(g.w.windDir) + ". Gusts " + W.wind(g.w.gusts, g.fahrenheit) + "." : ""
        // Compass needle.
        Item {
            y: 40; width: 34; height: 34
            Rectangle { anchors.fill: parent; radius: 17; color: "transparent"; border.color: "#66ffffff"; border.width: 2 }
            Text { anchors.horizontalCenter: parent.horizontalCenter; y: 1; text: "N"; color: "#99ffffff"; font.pixelSize: 8 }
            Rectangle {
                anchors.centerIn: parent
                width: 3; height: 24; radius: 1.5; color: "white"
                rotation: g.w ? g.w.windDir + 180 : 0
                Rectangle { width: 7; height: 7; radius: 3.5; color: "white"; anchors.horizontalCenter: parent.horizontalCenter; y: -2 }
            }
        }
    }
    Tile {
        width: g.tileWidth
        property bool beforeSunrise: !!g.w && W.localTime(g.w.offset) < g.w.sunrise
        property bool afterSunset: !!g.w && W.localTime(g.w.offset) > g.w.sunset
        title: (!g.w || (!beforeSunrise && !afterSunset)) ? "Sunset" : "Sunrise"
        icon: title === "Sunset" ? "sunset" : "sunrise"
        value: !g.w ? "" : title === "Sunset" ? g.w.sunset : g.w.sunrise
        note: !g.w ? "" : title === "Sunset" ? "Sunrise: " + g.w.sunrise : "Sunset: " + g.w.sunset
    }
    Tile {
        width: g.tileWidth; title: "Precipitation"; icon: "umbrella"
        value: g.w ? (g.fahrenheit ? (g.w.rainToday / 25.4).toFixed(2) + "\"" : Math.round(g.w.rainToday * 10) / 10 + " mm") : ""
        valueSize: 26
        note: "Today. " + (g.w && g.w.daily.length > 1 ? "Chance tomorrow: " + g.w.daily[1].pop + "%." : "")
    }
    Tile {
        width: g.tileWidth; title: "Humidity"; icon: "drop"
        value: g.w ? g.w.humidity + "%" : ""
        note: g.w ? "The dew point is " + W.temp(g.w.dew, g.fahrenheit) + "° right now." : ""
    }
    Tile {
        width: g.tileWidth; title: "Visibility"; icon: "eye"
        value: g.w ? (g.fahrenheit ? Math.round(g.w.visibility / 1609) + " mi" : Math.round(g.w.visibility / 1000) + " km") : ""
        note: !g.w ? "" : g.w.visibility >= 10000 ? "Perfectly clear view." : g.w.visibility >= 4000 ? "Haze is affecting visibility." : "Fog is limiting visibility."
    }
    Tile {
        width: g.tileWidth; title: "Pressure"; icon: "gauge"
        value: g.w ? (g.fahrenheit ? (g.w.pressure / 33.864).toFixed(2) + " inHg" : Math.round(g.w.pressure) + " hPa") : ""
        valueSize: 24
        note: !g.w ? "" : g.w.pressure > 1020 ? "High pressure: settled weather." : g.w.pressure < 1005 ? "Low pressure: unsettled weather." : "Normal pressure."
    }
}
