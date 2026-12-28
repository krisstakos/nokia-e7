import QtQuick 1.1
import E7Stocks 1.0
import "stocks.js" as S

// One stock: price, range picker, chart (drag to read a day's close) and stats.
Rectangle {
    id: d
    color: "#1c1c1e"
    property string symbol
    property variant quote
    property int range: 1                 // index into S.RANGES, 1M by default
    property bool closable: true
    property bool landscape: false
    signal close

    Series {
        id: series
        symbol: d.symbol; quote: d.quote
        days: S.rangeDays(d.symbol, d.range)
        maxPoints: 200
    }
    property variant vals: series.values
    property real first: vals.length ? vals[0] : 0
    property real last: vals.length ? vals[vals.length - 1] : 0
    property bool up: last >= first
    property int scrub: -1

    onSymbolChanged: if (symbol) history.request(symbol, false, !!S.market(symbol))

    // ---- header --------------------------------------------------------------------
    Item {
        id: head
        width: parent.width; height: 58
        Text {
            id: symText
            x: 16; anchors.verticalCenter: parent.verticalCenter
            text: S.display(d.symbol); color: "white"; font.pixelSize: 26; font.weight: Font.Bold
        }
        Text {
            anchors.left: symText.right; anchors.leftMargin: 8; anchors.bottom: symText.bottom; anchors.bottomMargin: 4
            text: d.quote ? d.quote.name : S.marketName(d.symbol); color: "#8e8e93"; font.pixelSize: 15
            width: Math.max(40, d.width - 70 - x); elide: Text.ElideRight
        }
        Rectangle {
            visible: d.closable
            anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter
            width: 30; height: 30; radius: 15; color: "#3a3a3c"
            Image { anchors.centerIn: parent; source: "../icons/close.svg"; width: 12; height: 12
                    sourceSize.width: 12; sourceSize.height: 12; opacity: 0.8 }
            MouseArea { anchors.fill: parent; anchors.margins: -8; onClicked: d.close() }
        }
        Rectangle { x: 16; anchors.bottom: parent.bottom; width: parent.width - 32; height: 1; color: "#38383a" }
    }

    Flickable {
        anchors { top: head.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        contentHeight: body.height + 20
        clip: true
        interactive: d.scrub < 0
        flickableDirection: Flickable.VerticalFlick
        Column {
            id: body
            x: 16; width: parent.width - 32
            spacing: 10
            Item { width: 1; height: 2 }

            // Price line. While scrubbing: that day's close and its change vs the range start.
            Row {
                spacing: 10
                Text {
                    text: d.scrub >= 0 ? S.price(d.vals[d.scrub]) : d.quote ? S.price(d.quote.price) : "-"
                    color: "white"; font.pixelSize: 28; font.weight: Font.Bold
                }
                Text {
                    anchors.baseline: parent.children[0].baseline
                    property real changePct: d.scrub >= 0
                        ? (d.first ? 100 * (d.vals[d.scrub] - d.first) / d.first : 0)
                        : (d.quote ? d.quote.changePct || 0 : 0)
                    visible: d.scrub >= 0 || (d.quote && typeof d.quote.changePct === "number")
                    text: S.pct(changePct)
                    color: changePct >= 0 ? S.GREEN : S.RED; font.pixelSize: 17; font.weight: Font.DemiBold
                }
            }
            Text {
                text: d.scrub >= 0 ? S.shortDate(series.dates[d.scrub])
                    : d.quote ? S.shortDate(d.quote.date) + (d.quote.time ? " · " + d.quote.time.substr(11, 5) : "")
                        + (S.market(d.symbol) ? (d.quote.currency ? " · " + d.quote.currency : "") : " ET") : ""
                color: "#8e8e93"; font.pixelSize: 13
            }

            // Range picker.
            Row {
                width: parent.width
                Repeater {
                    model: S.RANGES.length
                    delegate: Item {
                        width: body.width / S.RANGES.length; height: 30
                        Rectangle {
                            anchors.centerIn: parent; width: parent.width - 4; height: 26; radius: 7
                            color: index === d.range ? "#48484a" : "transparent"
                        }
                        Text { anchors.centerIn: parent; text: S.RANGES[index][0]; color: "white"
                               font.pixelSize: 13; font.weight: Font.DemiBold }
                        MouseArea { anchors.fill: parent; onClicked: d.range = index }
                    }
                }
            }

            // Chart with high/low labels on the right.
            Item {
                width: parent.width
                height: d.landscape ? 150 : 190
                LineChart {
                    id: chart
                    anchors.fill: parent; anchors.rightMargin: 52
                    values: d.vals
                    color: d.up ? S.GREEN : S.RED
                    grid: true
                    marker: d.scrub
                }
                Text { anchors.right: parent.right; y: chart.yOf(chart.maxValue) - 8
                       text: chart.values.length ? S.price(chart.maxValue) : ""; color: "#8e8e93"; font.pixelSize: 11 }
                Text { anchors.right: parent.right; y: chart.yOf(chart.minValue) - 8
                       text: chart.values.length ? S.price(chart.minValue) : ""; color: "#8e8e93"; font.pixelSize: 11 }
                Row {
                    anchors.centerIn: chart; spacing: 8
                    visible: !series.loaded
                    Spinner { width: 16; height: 16; running: parent.visible && !history.failed(d.symbol) }
                    Text { text: history.revision >= 0 && history.failed(d.symbol) ? "Chart unavailable" : "Loading chart…"
                           color: "#8e8e93"; font.pixelSize: 13 }
                }
                MouseArea {
                    anchors.fill: chart
                    onPressed: d.scrub = chart.indexAt(mouse.x)
                    onPositionChanged: d.scrub = chart.indexAt(mouse.x)
                    onReleased: d.scrub = -1
                    onCanceled: d.scrub = -1
                }
            }
            Text {
                width: parent.width; horizontalAlignment: Text.AlignRight
                text: series.dates.length ? S.shortDate(series.dates[0]) + " – " + S.shortDate(series.dates[series.dates.length - 1]) : ""
                color: "#636366"; font.pixelSize: 11
            }

            // Stats.
            Grid {
                id: stats
                width: parent.width
                columns: d.landscape ? 2 : 2
                property real colW: width / columns
                property variant q: d.quote
                property variant items: !q ? [] : [
                    ["Open", S.price(q.open)], ["Prev Close", S.price(q.prevClose)],
                    ["High", S.price(q.high)], ["Low", S.price(q.low)],
                    ["Volume", S.big(q.volume)], ["Mkt Cap", q.marketCap ? S.big(q.marketCap) : "-"],
                    ["52W High", q.high52 ? S.price(q.high52) : "-"], ["52W Low", q.low52 ? S.price(q.low52) : "-"],
                    ["P/E", q.pe ? q.pe.toFixed(2) : "-"],
                    [S.RANGES[d.range][0] + " Change", d.first ? S.pct(100 * (d.last - d.first) / d.first) : "-"]]
                Repeater {
                    model: stats.items
                    delegate: Item {
                        width: stats.colW; height: 34
                        Rectangle { width: parent.width - (index % 2 ? 0 : 12); height: 1; color: "#38383a" }
                        Text { y: 9; text: modelData[0]; color: "#8e8e93"; font.pixelSize: 14 }
                        Text { y: 9; anchors.right: parent.right; anchors.rightMargin: index % 2 ? 0 : 12
                               text: modelData[1]; color: "white"; font.pixelSize: 14; font.weight: Font.DemiBold }
                    }
                }
            }
            Text {
                width: parent.width; wrapMode: Text.WordWrap
                text: "Quotes from Tencent, charts from Sina Finance. Data may be delayed."
                color: "#636366"; font.pixelSize: 11
            }
        }
    }
}
