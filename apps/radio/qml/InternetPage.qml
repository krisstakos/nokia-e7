import QtQuick 1.1
import "T.js" as T
import "api.js" as Api
import "db.js" as Db

Item {
    id: page
    property variant favorites          // ListModel from main
    property string playingUrl
    property bool live                  // the playing station is actually playing
    property string category: favorites.count ? "fav" : "country"
    property string lastLoaded
    signal play(variant station, variant list)
    signal toggleFavorite(variant station)

    ListModel { id: results }
    property bool loading
    property string error

    function isFav(url) {
        for (var i = 0; i < favorites.count; i++) if (favorites.get(i).url === url) return true
        return false
    }
    // Station lists are cached in the database: shown at once, refreshed in the
    // background when older than CACHE_DAYS, the last CACHE_MAX lists kept.
    property int cacheDays: 3
    property int cacheMax: 15
    function cacheGet(key) { return Db.get("sc:" + key, null) }
    function cachePut(key, list) {
        Db.set("sc:" + key, { t: new Date().getTime(), list: list })
        var idx = Db.get("scIndex", []), out = [key]
        for (var i = 0; i < idx.length; i++) if (idx[i] !== key) out.push(idx[i])
        while (out.length > cacheMax) Db.remove("sc:" + out.pop())
        Db.set("scIndex", out)
    }
    function show(list) {
        results.clear()
        for (var i = 0; i < list.length; i++) results.append(list[i])
        error = list.length ? "" : "No stations found"
    }
    function load(kind, value) {
        var key = kind + ":" + value.toLowerCase()
        if (key === lastLoaded && results.count) return
        lastLoaded = key
        results.clear(); error = ""
        var cached = cacheGet(key)
        if (cached) {
            show(cached.list)
            if (new Date().getTime() - cached.t < cacheDays * 24 * 3600 * 1000) return
        }
        loading = !cached
        Api.get(Api.query(kind, value), function(list) {
            if (page.lastLoaded !== key) return
            loading = false
            if (list.length || !cached) show(list)
            if (list.length) cachePut(key, list)
        }, function(err) {
            if (page.lastLoaded !== key) return
            loading = false
            if (!cached) error = err             // with a cached list, stay quiet
        })
    }
    function pick(cat) {
        category = cat
        search.text = ""
        if (cat === "fav") return
        if (cat === "popular") load("popular", "")
        else if (cat === "country") load("country", "BG")
        else load("tag", cat)
    }
    function listAsArray(m) { var a = []; for (var i = 0; i < m.count; i++) a.push(m.get(i)); return a }
    Component.onCompleted: if (category !== "fav") pick(category)

    // ---- search + categories ---------------------------------------------------
    Column {
        id: top
        width: parent.width
        spacing: 12
        Rectangle {
            x: 16; width: parent.width - 32; height: 44; radius: 22
            color: T.surface2
            border.width: search.activeFocus ? 1 : 0; border.color: "#55ffffff"
            Image { x: 14; anchors.verticalCenter: parent.verticalCenter; source: "../icons/search.svg"
                    width: 18; height: 18; sourceSize.width: 18; sourceSize.height: 18; opacity: 0.6 }
            TextInput {
                id: search
                x: 42; width: parent.width - 56
                anchors.verticalCenter: parent.verticalCenter
                color: T.text; font.pixelSize: 16
                selectionColor: T.accent
                onAccepted: if (text.length > 1) { page.category = "search"; page.load("name", text); closeSoftwareInputPanel() }
            }
            Text { x: 42; anchors.verticalCenter: parent.verticalCenter; visible: !search.text && !search.activeFocus
                   text: "Search 30,000+ stations"; color: T.sub; font.pixelSize: 16 }
        }
        Flickable {
            width: parent.width; height: 34
            contentWidth: chips.width + 32
            flickableDirection: Flickable.HorizontalFlick
            boundsBehavior: Flickable.StopAtBounds
            clip: true
            Row {
                id: chips
                x: 16; spacing: 8
                Chip { text: "Favorites"; icon: page.category === "fav" ? "" : "heart"; selected: page.category === "fav"; onClicked: page.pick("fav") }
                Chip { text: "Bulgaria"; selected: page.category === "country"; onClicked: page.pick("country") }
                Chip { text: "Popular"; selected: page.category === "popular"; onClicked: page.pick("popular") }
                Repeater {
                    model: ["pop", "rock", "dance", "jazz", "news", "chillout", "classical", "80s"]
                    Chip { text: modelData.charAt(0).toUpperCase() + modelData.substr(1)
                           selected: page.category === modelData; onClicked: page.pick(modelData) }
                }
            }
        }
    }

    // ---- stations --------------------------------------------------------------
    ListView {
        id: list
        anchors { top: top.bottom; topMargin: 8; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        model: page.category === "fav" ? page.favorites : results
        cacheBuffer: 400
        delegate: Item {
            id: row
            width: list.width; height: 68
            property bool current: model.url === page.playingUrl
            Rectangle { anchors.fill: parent; color: "white"; opacity: rowMa.pressed ? 0.06 : 0
                         Behavior on opacity { NumberAnimation { duration: 120 } } }
            MouseArea { id: rowMa; anchors.fill: parent
                        onClicked: page.play({ name: model.name, url: model.url, tags: model.tags, bitrate: model.bitrate, country: model.country },
                                             page.listAsArray(list.model)) }
            Tile {
                id: tile
                x: 16; anchors.verticalCenter: parent.verticalCenter
                name: model.name
                Rectangle { anchors.fill: parent; radius: parent.radius; color: "#c0000000"; visible: row.current }
                Eq { anchors.centerIn: parent; visible: row.current; running: row.current && page.live; barHeight: 18 }
            }
            Column {
                anchors { left: tile.right; leftMargin: 14; right: heart.left; rightMargin: 4; verticalCenter: parent.verticalCenter }
                spacing: 3
                Text { width: parent.width; text: model.name; elide: Text.ElideRight
                       color: row.current ? T.accent : T.text; font.pixelSize: 16; font.bold: true }
                Text {
                    width: parent.width; elide: Text.ElideRight
                    color: T.sub; font.pixelSize: 13
                    text: {
                        var t = T.tidyTags(model.tags)
                        var b = model.bitrate ? model.bitrate + " kbps" : ""
                        return t && b ? t + "  ·  " + b : t || b || model.country
                    }
                }
            }
            IconButton {
                id: heart
                anchors { right: parent.right; rightMargin: 6; verticalCenter: parent.verticalCenter }
                property bool fav: page.favorites.count >= 0 && page.isFav(model.url)
                icon: fav ? "heart" : "heart-outline"
                size: 20
                opacity: fav ? 1 : 0.55
                onClicked: page.toggleFavorite({ name: model.name, url: model.url, tags: model.tags, bitrate: model.bitrate, country: model.country })
            }
        }
        footer: Item { width: list.width; height: 16 }
    }

    // ---- states ----------------------------------------------------------------
    Spinner { anchors.centerIn: list; visible: page.loading && page.category !== "fav" }
    Column {
        anchors.centerIn: list
        width: parent.width - 64
        spacing: 10
        visible: page.category === "fav" ? page.favorites.count === 0 : (!page.loading && page.error !== "")
        Image { anchors.horizontalCenter: parent.horizontalCenter; source: page.category === "fav" ? "../icons/heart-outline.svg" : "../icons/globe.svg"
                width: 44; height: 44; sourceSize.width: 44; sourceSize.height: 44; opacity: 0.35 }
        Text { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
               color: T.text; font.pixelSize: 17; font.bold: true
               text: page.category === "fav" ? "No favourites yet" : page.error }
        Text { width: parent.width; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.WordWrap
               color: T.sub; font.pixelSize: 14
               text: page.category === "fav" ? "Tap the heart next to a station to keep it here." : "Check the connection and try again." }
        Chip { anchors.horizontalCenter: parent.horizontalCenter; visible: page.category !== "fav"; text: "Try again"
               onClicked: { var c = page.category; page.lastLoaded = ""; if (c === "search") page.load("name", search.text); else page.pick(c) } }
    }
}
