import QtQuick 1.1
import "weather.js" as W

Card {
    id: c
    property variant w
    property bool fahrenheit
    title: ""
    bodyHeight: summaryText.height + 14 + 98
    Text {
        id: summaryText
        y: 10
        width: parent.width
        text: c.w ? c.w.summary : ""
        color: "white"; font.pixelSize: 14
        wrapMode: Text.WordWrap
    }
    Rectangle { y: summaryText.y + summaryText.height + 9; width: parent.width; height: 1; color: "#26ffffff" }
    ListView {
        id: strip
        y: summaryText.y + summaryText.height + 12
        width: parent.width; height: 92
        orientation: ListView.Horizontal
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        model: c.w ? c.w.hourly : []
        delegate: Item {
            width: 50; height: 92
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 2
                text: modelData.label
                color: "white"; font.pixelSize: 13
                font.weight: index === 0 ? Font.Bold : Font.Normal
            }
            WeatherIcon {
                anchors.horizontalCenter: parent.horizontalCenter
                y: modelData.pop >= 30 ? 22 : 30
                name: modelData.icon; size: 26
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 50
                visible: modelData.pop >= 30
                text: modelData.pop + "%"
                color: "#7cc6ff"; font.pixelSize: 11; font.weight: Font.Bold
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 66
                text: modelData.temp === null ? modelData.text : W.temp(modelData.temp, c.fahrenheit) + "°"
                color: "white"
                font.pixelSize: modelData.temp === null ? 12 : 17
            }
        }
    }
}
