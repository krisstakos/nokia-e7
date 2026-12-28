import QtQuick 1.1
import E7Stocks 1.0
import "stocks.js" as S

// One watchlist line: symbol + name, a one-month sparkline, price and change pill.
Item {
    id: row
    property string symbol
    property variant quote
    property bool selected: false
    property bool editing: false
    property bool compact: false     // narrow (landscape list): no sparkline
    signal clicked
    signal removeClicked
    signal moveUpClicked
    height: 66

    property bool up: !quote || quote.changePct >= 0

    Series { id: spark; symbol: row.symbol; quote: row.quote; days: S.rangeDays(symbol, 1); maxPoints: 60 }

    Rectangle { anchors.fill: parent; color: row.selected ? "#2c2c2e" : ma.pressed ? "#1c1c1e" : "black"
                Behavior on color { ColorAnimation { duration: 120 } } }
    MouseArea { id: ma; anchors.fill: parent; onClicked: row.clicked() }

    Rectangle {   // delete (edit mode): pops in as the text slides over
        opacity: row.editing ? 1 : 0
        visible: opacity > 0
        scale: row.editing ? 1 : 0.5
        Behavior on opacity { NumberAnimation { duration: 180 } }
        Behavior on scale { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
        x: 12; anchors.verticalCenter: parent.verticalCenter
        width: 24; height: 24; radius: 12; color: "#ff3b30"
        Rectangle { anchors.centerIn: parent; width: 12; height: 3; radius: 1.5; color: "white" }
        MouseArea { anchors.fill: parent; anchors.margins: -10; onClicked: row.removeClicked() }
    }
    Column {
        x: row.editing ? 48 : 16
        Behavior on x { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
        anchors.verticalCenter: parent.verticalCenter
        width: (row.compact ? row.width - 140 : 118) - (row.editing ? 32 : 0)
        Text {
            text: S.display(row.symbol); color: "white"
            font.pixelSize: 18; font.weight: Font.Bold
            width: parent.width; elide: Text.ElideRight
        }
        Text {
            text: row.quote ? row.quote.name : S.marketName(row.symbol); color: "#8e8e93"
            font.pixelSize: 13; width: parent.width; elide: Text.ElideRight
        }
    }
    LineChart {
        opacity: row.editing ? 0 : 1
        visible: !row.compact && opacity > 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        x: 142; width: row.width - 142 - 118; height: 30
        anchors.verticalCenter: parent.verticalCenter
        values: spark.values
        color: row.up ? S.GREEN : S.RED
        lineWidth: 1.6
        baseline: row.quote ? row.quote.prevClose || 0 : 0
    }
    Column {
        opacity: row.editing ? 0 : 1
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        anchors.right: parent.right; anchors.rightMargin: 14
        anchors.verticalCenter: parent.verticalCenter
        spacing: 4
        Text {
            anchors.right: parent.right
            text: row.quote ? S.price(row.quote.price) : "-"
            color: "white"; font.pixelSize: 17; font.weight: Font.DemiBold
        }
        Rectangle {
            anchors.right: parent.right
            width: 84; height: 26; radius: 6
            color: !row.quote ? "#3a3a3c" : row.up ? S.GREEN : S.RED
            Behavior on color { ColorAnimation { duration: 250 } }
            Text {
                anchors.right: parent.right; anchors.rightMargin: 7
                anchors.verticalCenter: parent.verticalCenter
                text: S.quoteChange(row.quote)
                color: "white"; font.pixelSize: 15; font.weight: Font.DemiBold
            }
        }
    }
    Item {   // move to top (edit mode): the widget shows the first three
        opacity: row.editing ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 180 } }
        anchors.right: parent.right; width: 56; height: parent.height
        Image { anchors.centerIn: parent; source: "../icons/top.svg"; width: 22; height: 22
                sourceSize.width: 22; sourceSize.height: 22; opacity: 0.8 }
        MouseArea { anchors.fill: parent; onClicked: row.moveUpClicked() }
    }
    Rectangle { x: 16; anchors.bottom: parent.bottom; width: parent.width - 16; height: 1; color: "#26262a" }
}
