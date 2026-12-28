import QtQuick 1.1
import com.nokia.symbian 1.1
import QtMobility.location 1.1
import "weather.js" as W
import "store.js" as S

Window {
    id: app
    property bool landscape: width > height
    property bool fahrenheit: S.get("fahrenheit", false)
    property bool useLocation: S.get("useLocation", false)
    property string widgetKey: S.get("widgetKey", "")
    property int widgetIndex: 0
    property bool listOpen: false
    property variant pendingForecasts: []
    // Widget tile data: set from the model whenever the widget city changes.
    property variant widgetW
    property string widgetName
    property bool widgetIsLocation

    Rectangle { anchors.fill: parent; color: "black" }

    // ---- model -------------------------------------------------------------------
    // key: "lat,lon" (or "gps" for My Location); json: digest() as a JSON string.
    ListModel { id: cities }

    function keyOf(c) { return c.isLocation ? "gps" : c.lat.toFixed(3) + "," + c.lon.toFixed(3) }
    function indexOfKey(k) {
        for (var i = 0; i < cities.count; i++) if (cities.get(i).key === k) return i
        return -1
    }

    function load() {
        var saved = S.get("cities", S.DEFAULT_CITIES)
        if (useLocation) {
            var last = S.get("gpsPosition", { lat: 0, lon: 0 })
            addEntry({ name: S.get("gpsName", "My Location"), sub: "", lat: last.lat, lon: last.lon }, true)
        }
        for (var i = 0; i < saved.length; i++) addEntry(saved[i], false)
    }
    function addEntry(c, isLocation) {
        var e = { name: c.name, sub: c.sub || "", lat: c.lat, lon: c.lon, isLocation: isLocation,
                  json: "", loading: false, error: "" }
        e.key = keyOf(e)
        e.json = S.get("cache:" + e.key, "")
        if (isLocation) cities.insert(0, e); else cities.append(e)
    }
    function saveCities() {
        var out = []
        for (var i = 0; i < cities.count; i++) {
            var c = cities.get(i)
            if (!c.isLocation) out.push({ name: c.name, sub: c.sub, lat: c.lat, lon: c.lon })
        }
        S.set("cities", out)
    }

    function refresh(i, force) {
        var c = cities.get(i)
        if (!c || c.loading || (c.isLocation && c.lat === 0 && c.lon === 0)) return
        if (!force && c.json && new Date().getTime() - JSON.parse(c.json).updated < 10 * 60000) return
        var key = c.key
        cities.setProperty(i, "loading", true)
        W.get(W.forecastUrl(c.lat, c.lon), function(j) {
            app.pendingForecasts = app.pendingForecasts.concat([{ key: key, forecast: j }])
            if (!pager.moving && !settleTimer.running) app.applyForecasts()
        }, function(err) {
            var idx = indexOfKey(key)
            if (idx < 0) return
            cities.setProperty(idx, "loading", false)
            cities.setProperty(idx, "error", err)
        })
    }
    function applyForecasts() {
        var updates = pendingForecasts
        pendingForecasts = []
        for (var i = 0; i < updates.length; i++) {
            var update = updates[i]
            var idx = indexOfKey(update.key)
            if (idx < 0) continue
            var json
            try {
                json = JSON.stringify(W.digest(update.forecast))
            } catch (e) {
                cities.setProperty(idx, "loading", false)
                cities.setProperty(idx, "error", "Bad forecast response")
                continue
            }
            cities.setProperty(idx, "json", json)
            cities.setProperty(idx, "loading", false)
            cities.setProperty(idx, "error", "")
            S.set("cache:" + update.key, json)
            if (idx === widgetIndex) updateWidget()
        }
    }
    function refreshAll(force) { for (var i = 0; i < cities.count; i++) refresh(i, force) }

    // ---- home-screen widget -------------------------------------------------------
    function syncWidget() {
        var i = indexOfKey(widgetKey)
        widgetIndex = i >= 0 ? i : 0
        updateWidget()
    }
    function updateWidget() {
        var c = cities.count ? cities.get(Math.min(widgetIndex, cities.count - 1)) : null
        widgetName = c ? c.name : ""
        widgetIsLocation = c ? c.isLocation : false
        widgetW = c && c.json ? JSON.parse(c.json) : undefined
        if (c) publishTimer.restart()
    }
    // Give the tile a moment to lay out and load its icons before rendering it.
    Timer {
        id: publishTimer
        interval: 300
        onTriggered: {
            if (symbianBuild) weatherTileFile.save(widgetSource)
            else homeWidget.publish(widgetSource)
        }
    }
    onFahrenheitChanged: updateWidget()

    // Rendered off-screen for the Weather Tile widget.
    WidgetTile {
        id: widgetSource
        x: -2000; y: 0
        w: app.widgetW; name: app.widgetName; isLocation: app.widgetIsLocation
        fahrenheit: app.fahrenheit
    }
    Connections {
        target: homeWidget
        onActivated: { app.listOpen = false; pager.positionViewAtIndex(app.widgetIndex, ListView.Beginning) }
    }
    Connections {
        target: symbianBuild ? weatherTileFile : null
        onRefreshRequested: app.refresh(app.widgetIndex, true)
    }

    // ---- My Location ---------------------------------------------------------------
    PositionSource {
        id: gps
        active: app.useLocation && symbian.foreground
        updateInterval: 15 * 60000
        onPositionChanged: {
            var p = gps.position
            if (!p.latitudeValid || !p.longitudeValid) return
            var i = indexOfKey("gps")
            if (i < 0) return
            var c = cities.get(i)
            var moved = Math.abs(c.lat - p.coordinate.latitude) + Math.abs(c.lon - p.coordinate.longitude) > 0.02
            cities.setProperty(i, "lat", p.coordinate.latitude)
            cities.setProperty(i, "lon", p.coordinate.longitude)
            if (moved) {
                S.set("gpsPosition", { lat: p.coordinate.latitude, lon: p.coordinate.longitude })
                refresh(i, true)
                W.reverse(p.coordinate.latitude, p.coordinate.longitude, function(name) {
                    var j = indexOfKey("gps")
                    if (j >= 0) { cities.setProperty(j, "name", name); S.set("gpsName", name)
                                  if (j === widgetIndex) updateWidget() }
                })
            }
        }
    }

    // Refresh every 30 min, also in the background so the widget stays current.
    Timer { interval: 30 * 60000; repeat: true; running: true; onTriggered: refreshAll(true) }

    // ---- city pages -------------------------------------------------------------------
    // Applying a forecast rebuilds cards and writes to SQLite synchronously.
    // Wait until the horizontal flick and snap have both settled.
    Timer {
        id: settleTimer
        interval: 120
        onTriggered: {
            if (pager.moving) return
            app.applyForecasts()
            app.refresh(pager.currentIndex, false)
        }
    }
    ListView {
        id: pager
        anchors.fill: parent
        orientation: ListView.Horizontal
        snapMode: ListView.SnapOneItem
        highlightRangeMode: ListView.StrictlyEnforceRange
        boundsBehavior: Flickable.StopAtBounds
        highlightMoveDuration: 250
        model: cities
        // Keep neighbours alive so swiping doesn't rebuild pages.
        cacheBuffer: width * 2
        delegate: CityView {
            width: pager.width; height: pager.height
            w: model.json ? JSON.parse(model.json) : undefined
            name: model.name
            isLocation: model.isLocation
            loading: model.loading
            error: model.error
            fahrenheit: app.fahrenheit
            onRefresh: app.refresh(index, true)
        }
        onCurrentIndexChanged: settleTimer.restart()
        onMovementEnded: settleTimer.restart()
    }

    // Bottom bar: page dots (an arrow for My Location) and the list button.
    Rectangle {
        id: bar
        anchors.bottom: parent.bottom
        width: parent.width; height: 44
        color: "#33000814"
        Rectangle { width: parent.width; height: 1; color: "#26ffffff" }
        Row {
            anchors.centerIn: parent
            spacing: 7
            Repeater {
                model: cities
                delegate: Item {
                    width: 8; height: 8
                    opacity: index === pager.currentIndex ? 1 : 0.4
                    Behavior on opacity { NumberAnimation { duration: 200 } }
                    Rectangle { visible: !model.isLocation; anchors.fill: parent; radius: 4; color: "white" }
                    Image { visible: model.isLocation; anchors.centerIn: parent; source: "../icons/location.svg"
                            width: 10; height: 10; sourceSize.width: 10; sourceSize.height: 10 }
                }
            }
        }
        IconButton {
            anchors.right: parent.right; anchors.rightMargin: 4
            anchors.verticalCenter: parent.verticalCenter
            icon: "list"
            onClicked: app.listOpen = true
        }
    }

    // ---- city list (zooms in over the pages, like the iPhone) ---------------------------
    CityList {
        id: list
        anchors.fill: parent
        visible: opacity > 0
        opacity: app.listOpen ? 1 : 0
        scale: app.listOpen ? 1 : 1.08
        Behavior on opacity { NumberAnimation { duration: 220 } }
        Behavior on scale { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
        cities: cities
        fahrenheit: app.fahrenheit
        widgetIndex: app.widgetIndex
        useLocation: app.useLocation
        widgetW: app.widgetW
        widgetName: app.widgetName
        widgetIsLocation: app.widgetIsLocation

        onOpenCity: { pager.positionViewAtIndex(index, ListView.Beginning); pager.currentIndex = index; app.listOpen = false }
        onAddCity: {
            var key = city.lat.toFixed(3) + "," + city.lon.toFixed(3)
            var i = app.indexOfKey(key)
            if (i < 0) { app.addEntry(city, false); app.saveCities(); i = cities.count - 1; app.refresh(i, true) }
            onOpenCity(i)
        }
        onRemoveCity: {
            if (cities.count <= 1) return
            var wk = app.widgetKey
            cities.remove(index)
            app.saveCities()
            if (app.indexOfKey(wk) < 0) app.widgetKey = ""
            app.syncWidget()
        }
        onSetWidgetCity: { app.widgetKey = cities.get(index).key; S.set("widgetKey", app.widgetKey); app.syncWidget() }
        onToggleUnits: { app.fahrenheit = !app.fahrenheit; S.set("fahrenheit", app.fahrenheit) }
        onToggleLocation: {
            app.useLocation = !app.useLocation
            S.set("useLocation", app.useLocation)
            var i = app.indexOfKey("gps")
            if (app.useLocation && i < 0) app.addEntry({ name: S.get("gpsName", "My Location"), sub: "", lat: 0, lon: 0 }, true)
            if (!app.useLocation && i >= 0) cities.remove(i)
            app.syncWidget()
        }
        onHideApp: homeWidget.toBackground()
        onQuitApp: Qt.quit()
    }

    Component.onCompleted: {
        if (forcedOrientation == "landscape") screen.allowedOrientations = Screen.Landscape
        else if (forcedOrientation == "portrait") screen.allowedOrientations = Screen.Portrait
        load()
        syncWidget()
        refreshAll(false)
        if (startInList) listOpen = true
    }
}
