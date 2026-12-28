import QtQuick 1.1
import E7Stocks 1.0
import "stocks.js" as S

// Home-screen widget, 312x82: the first three symbols of the watchlist.
// Rendered to a PNG for the Symbian home screen; also shown as a preview.
Rectangle {
    id: w
    property variant symbols: []
    property variant quotes: ({})
    width: 312; height: 82
    radius: 12
    color: "#1c1c1e"
    border.color: "#3a3a3c"

    Column {
        x: 10; y: 5
        Repeater {
            model: Math.min(3, w.symbols.length)
            delegate: Item {
                width: 292; height: 24
                property string sym: w.symbols[index]
                property variant q: w.quotes[sym]
                property bool up: !q || q.changePct >= 0
                Series { id: s; symbol: sym; quote: q; days: S.rangeDays(sym, 1); maxPoints: 40 }
                Text { x: 0; anchors.verticalCenter: parent.verticalCenter; width: 82; elide: Text.ElideRight
                       text: S.display(sym); color: "white"; font.pixelSize: 13; font.weight: Font.Bold }
                LineChart { x: 86; width: 70; height: 16; anchors.verticalCenter: parent.verticalCenter
                            values: s.values; color: parent.up ? S.GREEN : S.RED; lineWidth: 1.3; fill: false
                            baseline: q ? q.prevClose || 0 : 0 }
                Text { x: 160; width: 70; horizontalAlignment: Text.AlignRight; anchors.verticalCenter: parent.verticalCenter
                       text: q ? S.price(q.price) : "-"; color: "white"; font.pixelSize: 13 }
                Rectangle {
                    x: 236; width: 56; height: 18; radius: 4; anchors.verticalCenter: parent.verticalCenter
                    color: !q ? "#3a3a3c" : parent.up ? S.GREEN : S.RED
                    Text { anchors.right: parent.right; anchors.rightMargin: 4; anchors.verticalCenter: parent.verticalCenter
                           text: S.quoteChange(q); color: "white"; font.pixelSize: 11; font.weight: Font.DemiBold }
                }
            }
        }
    }
}
