import QtQuick 1.1
import "weather.js" as W

Card {
    id: c
    property variant w
    property bool fahrenheit
    title: "10-Day Forecast"
    icon: "list"
    bodyHeight: (c.w ? c.w.daily.length : 0) * 44
    Column {
        width: parent.width
        Repeater {
            model: c.w ? c.w.daily : []
            delegate: Item {
                width: parent.width; height: 44
                Rectangle { visible: index > 0; width: parent.width; height: 1; color: "#26ffffff" }
                Text {
                    x: 0; width: 56
                    anchors.verticalCenter: parent.verticalCenter
                    text: modelData.day
                    color: "white"; font.pixelSize: 17
                }
                Column {
                    x: 58; width: 34
                    anchors.verticalCenter: parent.verticalCenter
                    WeatherIcon { anchors.horizontalCenter: parent.horizontalCenter; name: modelData.icon; size: 24 }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: modelData.pop >= 30
                        text: modelData.pop + "%"
                        color: "#7cc6ff"; font.pixelSize: 10; font.weight: Font.Bold
                    }
                }
                Text {
                    id: lo
                    x: 96; width: 38
                    anchors.verticalCenter: parent.verticalCenter
                    horizontalAlignment: Text.AlignRight
                    text: W.temp(modelData.lo, c.fahrenheit) + "°"
                    color: "#99ffffff"; font.pixelSize: 17
                }
                // Range bar: where this day's low..high sits within the whole week.
                Item {
                    id: bar
                    x: 142; width: parent.width - 142 - 46; height: 5
                    anchors.verticalCenter: parent.verticalCenter
                    property real span: Math.max(1, c.w.weekHi - c.w.weekLo)
                    Rectangle { anchors.fill: parent; radius: 2.5; color: "#33000820" }
                    Item {
                        x: bar.width * (modelData.lo - c.w.weekLo) / bar.span
                        width: Math.max(5, bar.width * (modelData.hi - modelData.lo) / bar.span)
                        height: 5
                        clip: true
                        // QML 1 gradients are vertical: draw one rotated a quarter turn.
                        Rectangle {
                            width: parent.height; height: parent.width
                            x: (parent.width - width) / 2; y: (parent.height - height) / 2
                            rotation: -90
                            radius: 2.5
                            gradient: Gradient {
                                GradientStop { position: 0; color: W.tempColor(modelData.lo) }
                                GradientStop { position: 1; color: W.tempColor(modelData.hi) }
                            }
                        }
                    }
                    // Today: a dot at the current temperature.
                    Rectangle {
                        visible: index === 0
                        width: 9; height: 9; radius: 4.5
                        color: "white"; border.color: "#40000000"
                        anchors.verticalCenter: parent.verticalCenter
                        x: Math.max(0, Math.min(bar.width - 9,
                            bar.width * (c.w.temp - c.w.weekLo) / bar.span - 4.5))
                    }
                }
                Text {
                    anchors.right: parent.right
                    width: 40
                    anchors.verticalCenter: parent.verticalCenter
                    horizontalAlignment: Text.AlignRight
                    text: W.temp(modelData.hi, c.fahrenheit) + "°"
                    color: "white"; font.pixelSize: 17
                }
            }
        }
    }
}
