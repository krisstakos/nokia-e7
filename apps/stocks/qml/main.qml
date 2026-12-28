import QtQuick 1.1
import com.nokia.symbian 1.1
import E7Stocks 1.0
import "stocks.js" as S
import "store.js" as Store

// iPhone-style Stocks. Portrait: the watchlist, a stock's chart slides up as a
// sheet. Landscape: watchlist on the left, the selected stock on the right.
Window {
    id: app
    property bool landscape: width > height
    property variant quotes: ({})
    property bool editing: false
    property string selected: ""          // symbol in the detail view
    property bool sheetOpen: false        // portrait detail sheet
    property int quoteRequests: 0
    property bool loading: quoteRequests > 0
    property bool refreshPending: false
    property string error: ""
    property string updated: ""
    property string searchText: ""
    property bool searching: false
    property variant results: []

    Rectangle { anchors.fill: parent; color: "black" }

    // ---- model ---------------------------------------------------------------------
    ListModel { id: watch }
    function symbols() { var a = []; for (var i = 0; i < watch.count; i++) a.push(watch.get(i).sym); return a }
    function indexOf(sym) { for (var i = 0; i < watch.count; i++) if (watch.get(i).sym === sym) return i; return -1 }
    function save() { Store.set("watchlist", symbols()) }
    function load() {
        var list = Store.get("watchlist", S.DEFAULT_LIST)
        for (var i = 0; i < list.length; i++) watch.append({ sym: list[i] })
        quotes = Store.get("quotes", {})
    }

    function receiveQuotes(fresh, failure) {
        var merged = {}
        var changed = false
        for (var k in quotes) merged[k] = quotes[k]
        for (k in fresh) {
            if (S.market(k)) {
                var quote = {}
                for (var field in fresh[k]) quote[field] = fresh[k][field]
                quote.name = S.marketName(k)
                merged[k] = quote
            } else {
                merged[k] = fresh[k]
            }
            changed = true
        }
        if (changed) {
            quotes = merged
            Store.set("quotes", merged)
            updated = Qt.formatTime(new Date(), "hh:mm")
            publishTimer.restart()
        }
        if (failure && !error) error = failure
        quoteRequests--
        if (!loading && refreshPending) {
            refreshPending = false
            refresh()
        }
    }

    function refresh() {
        if (loading) return
        var syms = symbols()
        var tencent = [], markets = []
        for (var i = 0; i < syms.length; i++) {
            var global = !!S.market(syms[i])
            if (global) markets.push(syms[i])
            else tencent.push(syms[i])
            history.request(syms[i], false, global)
        }
        error = ""
        quoteRequests = (tencent.length > 0 ? 1 : 0) + (markets.length > 0 ? 1 : 0)
        if (tencent.length) S.quotes(marketData, tencent,
            function(q) { app.receiveQuotes(q, Object.keys(q).length ? "" : "Stock quotes unavailable") },
            function(err) { app.receiveQuotes({}, err) })
        if (markets.length) marketData.requestQuotes(markets)
    }
    Timer {
        // In the background the widget asks for a refresh whenever the home screen
        // shows it (at most every 10 min); this is only a safety net.
        interval: symbian.foreground ? 60000 : 60 * 60000
        repeat: true; running: true
        onTriggered: app.refresh()
    }

    function open(sym) {
        selected = sym
        if (!landscape) sheetOpen = true
        history.request(sym, false, !!S.market(sym))
    }
    function add(sym) {
        if (indexOf(sym) < 0) {
            watch.append({ sym: sym })
            save()
            syncWidgetSymbols()
            if (loading) refreshPending = true
            else refresh()
        }
        searchField.text = ""
        searchField.closeSoftwareInputPanel()
        open(sym)
    }

    // ---- search (debounced) --------------------------------------------------------------
    Timer {
        id: searchTimer; interval: 400
        onTriggered: {
            var t = app.searchText
            if (!t) { app.results = []; return }
            var local = S.searchMarkets(t)
            app.results = local
            if (/^(Europe|ETFs|Crypto)$/i.test(t)) return
            app.searching = !local.length
            S.search(marketData, t, function(r) {
                if (t !== app.searchText) return
                app.results = local.concat(r.filter(function(item) { return !S.market(item.symbol) }))
                app.searching = false
            },
                        function() { if (t === app.searchText) app.searching = false })
        }
    }

    // ---- home-screen widget ------------------------------------------------------------
    property variant widgetSymbols: watch.count >= 0 ? symbols().slice(0, 3) : []
    function syncWidgetSymbols() { widgetSymbols = symbols().slice(0, 3); publishTimer.restart() }
    Timer {
        id: publishTimer
        interval: 300
        onTriggered: {
            if (symbianBuild) stockTileFile.save(widgetSource)
            else homeWidget.publish(widgetSource)
        }
    }
    Connections { target: marketData; onQuotesReady: app.receiveQuotes(freshQuotes, failure) }
    Connections { target: history; onLoaded: publishTimer.restart() }
    Connections {
        target: homeWidget
        onActivated: { app.sheetOpen = false; app.editing = false; searchField.text = "" }
    }
    Connections {
        target: symbianBuild ? stockTileFile : null
        onRefreshRequested: app.refresh()
    }
    StocksWidget {
        id: widgetSource
        x: -2000
        symbols: app.widgetSymbols; quotes: app.quotes
    }

    // ---- watchlist pane -------------------------------------------------------------------
    Item {
        id: listPane
        width: app.landscape ? 300 : parent.width
        height: parent.height

        Column {
            id: header
            width: parent.width
            Item {
                width: parent.width; height: 54
                Column {
                    x: 16; anchors.verticalCenter: parent.verticalCenter
                    Text { text: "Stocks"; color: "white"; font.pixelSize: 28; font.weight: Font.Bold }
                    Text { text: S.today(); color: "#8e8e93"; font.pixelSize: 15; font.weight: Font.Bold }
                }
                Text {
                    anchors.right: parent.right; anchors.rightMargin: 16; anchors.verticalCenter: parent.verticalCenter
                    text: app.editing ? "Done" : "Edit"; color: "#0a84ff"; font.pixelSize: 17
                    font.weight: app.editing ? Font.Bold : Font.Normal
                    MouseArea { anchors.fill: parent; anchors.margins: -12; onClicked: app.editing = !app.editing }
                }
            }
            Item {
                width: parent.width; height: 46
                Rectangle {
                    x: 12; width: parent.width - 24 - (searchField.text ? 70 : 0); height: 36
                    anchors.verticalCenter: parent.verticalCenter
                    radius: 10; color: "#1c1c1e"
                    Image { x: 9; anchors.verticalCenter: parent.verticalCenter; source: "../icons/search.svg"
                            width: 16; height: 16; sourceSize.width: 16; sourceSize.height: 16; opacity: 0.6 }
                    TextInput {
                        id: searchField
                        x: 32; width: parent.width - 40; anchors.verticalCenter: parent.verticalCenter
                        color: "white"; font.pixelSize: 17
                        inputMethodHints: Qt.ImhNoPredictiveText
                        onTextChanged: { app.searchText = text.trim(); app.results = []; app.searching = false; searchTimer.restart() }
                        Text { visible: !parent.text && !parent.activeFocus; text: "Search"; color: "#8e8e93"; font.pixelSize: 17 }
                    }
                }
                Text {
                    visible: searchField.text
                    anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter
                    text: "Cancel"; color: "#0a84ff"; font.pixelSize: 16
                    MouseArea { anchors.fill: parent; anchors.margins: -10
                                onClicked: { searchField.text = ""; searchField.closeSoftwareInputPanel(); searchField.focus = false } }
                }
            }
            Row {
                id: categories
                x: 12; width: parent.width - 24; height: 34; spacing: 6
                Repeater {
                    model: ["Europe", "ETFs", "Crypto"]
                    delegate: Rectangle {
                        width: (categories.width - 2 * categories.spacing) / 3
                        height: 27; radius: 7
                        color: app.searchText === modelData ? "#2c2c2e" : "#1c1c1e"
                        Text { anchors.centerIn: parent; text: modelData; color: "#0a84ff"; font.pixelSize: 14 }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                searchField.text = modelData
                                searchField.closeSoftwareInputPanel()
                                searchField.focus = false
                            }
                        }
                    }
                }
            }
        }

        ListView {
            id: list
            visible: !app.searchText
            anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
            clip: true
            model: watch
            delegate: StockRow {
                width: list.width
                symbol: model.sym
                quote: app.quotes[model.sym]
                compact: app.landscape
                editing: app.editing
                selected: app.landscape && app.selected === model.sym
                onClicked: if (!app.editing) app.open(model.sym)
                onRemoveClicked: { watch.remove(index); app.save(); app.syncWidgetSymbols() }
                onMoveUpClicked: { watch.move(index, 0, 1); app.save(); app.syncWidgetSymbols() }
            }
            onMovementEnded: if (contentY < -70) app.refresh()
            footer: Column {
                width: list.width
                spacing: 10
                Item { width: 1; height: 6 }
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter; spacing: 6
                    Spinner { width: 14; height: 14; running: app.loading; visible: app.loading }
                    Text {
                        text: app.loading ? "Updating…" : app.error ? app.error + " · tap to retry"
                            : app.updated ? "Updated " + app.updated : ""
                        color: "#8e8e93"; font.pixelSize: 12
                        MouseArea { anchors.fill: parent; anchors.margins: -10; onClicked: app.refresh() }
                    }
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "HOME SCREEN WIDGET"; color: "#8e8e93"; font.pixelSize: 11; font.weight: Font.DemiBold
                }
                StocksWidget {
                    anchors.horizontalCenter: parent.horizontalCenter
                    scale: Math.min(1, (list.width - 16) / width)
                    symbols: app.widgetSymbols; quotes: app.quotes
                }
                Text {
                    width: parent.width - 32; anchors.horizontalCenter: parent.horizontalCenter
                    horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
                    text: "Shows the first three stocks. Use Edit to move one to the top."
                    color: "#636366"; font.pixelSize: 11
                }
                Row {
                    anchors.horizontalCenter: parent.horizontalCenter; spacing: 30
                    Text { text: "Hide"; color: "#0a84ff"; font.pixelSize: 15
                           MouseArea { anchors.fill: parent; anchors.margins: -10; onClicked: homeWidget.toBackground() } }
                    Text { text: "Exit"; color: "#0a84ff"; font.pixelSize: 15
                           MouseArea { anchors.fill: parent; anchors.margins: -10; onClicked: Qt.quit() } }
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: "Tencent · Sina · Yahoo Finance · data may be delayed"; color: "#48484a"; font.pixelSize: 10
                }
                Item { width: 1; height: 10 }
            }
        }

        // Search results.
        ListView {
            id: resultList
            visible: !!app.searchText
            anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
            clip: true
            model: app.results
            header: Item {
                width: resultList.width; height: app.searching || !app.results.length ? 50 : 0
                Row {
                    anchors.centerIn: parent; spacing: 8
                    visible: parent.height > 0
                    Spinner { width: 16; height: 16; running: app.searching; visible: app.searching }
                    Text { text: app.searching ? "Searching…" : "No results"; color: "#8e8e93"; font.pixelSize: 15 }
                }
            }
            delegate: Item {
                width: resultList.width; height: 56
                property bool have: app.indexOf(modelData.symbol) >= 0
                Rectangle { anchors.fill: parent; color: rma.pressed ? "#1c1c1e" : "black" }
                MouseArea { id: rma; anchors.fill: parent; onClicked: app.add(modelData.symbol) }
                Column {
                    x: 16; anchors.verticalCenter: parent.verticalCenter; width: parent.width - 80
                    Text { text: modelData.symbol; color: "white"; font.pixelSize: 17; font.weight: Font.Bold }
                    Text { text: modelData.name; color: "#8e8e93"; font.pixelSize: 13; width: parent.width; elide: Text.ElideRight }
                }
                Image {
                    anchors.right: parent.right; anchors.rightMargin: 18; anchors.verticalCenter: parent.verticalCenter
                    source: "../icons/plus.svg"; width: 20; height: 20; sourceSize.width: 20; sourceSize.height: 20
                    opacity: parent.have ? 0.25 : 0.9
                }
                Rectangle { x: 16; anchors.bottom: parent.bottom; width: parent.width - 16; height: 1; color: "#26262a" }
            }
        }
    }

    // ---- detail: right pane in landscape, a sheet in portrait ---------------------------------
    Rectangle {
        visible: app.landscape
        x: listPane.width; width: 1; height: parent.height; color: "#38383a"
    }
    StockDetail {
        id: detail
        landscape: app.landscape
        closable: !app.landscape
        symbol: app.selected
        quote: app.quotes[app.selected]
        x: app.landscape ? listPane.width + 1 : 0
        width: app.landscape ? app.width - listPane.width - 1 : app.width
        height: app.landscape ? app.height : app.height - 24
        y: app.landscape ? 0 : app.sheetOpen ? 24 : app.height
        visible: app.landscape || y < app.height
        radius: app.landscape ? 0 : 12
        Behavior on y { enabled: !app.landscape; NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        onClose: app.sheetOpen = false
    }

    // --homescreen: Simulator preview of the widget on a mock home screen.
    property bool homeOpen: startHome
    HomePreview {
        id: homePreview
        anchors.fill: parent
        visible: app.homeOpen
        z: 100
        weatherImage: weatherWidgetImage
        stocksTile: StocksWidget { symbols: app.widgetSymbols; quotes: app.quotes }
        onOpenApp: { app.homeOpen = false; homeWidget.activated() }
    }

    Component.onCompleted: {
        if (forcedOrientation == "landscape") screen.allowedOrientations = Screen.Landscape
        else if (forcedOrientation == "portrait") screen.allowedOrientations = Screen.Portrait
        load()
        syncWidgetSymbols()
        selected = startDetail ? startDetail : watch.count ? watch.get(0).sym : ""
        if (startDetail) open(startDetail)
        refresh()
    }
}
