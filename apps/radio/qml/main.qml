import QtQuick 1.1
import com.nokia.symbian 1.1
import "T.js" as T
import "db.js" as Db

Window {
    id: app
    property bool landscape: width > height
    function arg(name) { for (var i = 0; i < startArgs.length; i++) if (startArgs[i] === name) return i; return -1 }
    function argValue(name, dflt) { var i = arg(name); return i >= 0 && i + 1 < startArgs.length ? startArgs[i + 1] : dflt }

    Rectangle { anchors.fill: parent; color: T.bg }

    // ---- state ---------------------------------------------------------------------
    property int tab: Db.get("tab", 0)
    property string mode: ""                       // what's playing: net | fm | music
    property variant station: ({ name: "", url: "", tags: "", bitrate: 0 })
    property variant stationList: []
    property int trackIndex: -1
    property variant order: []                     // play order (indexes into tracks)
    property bool shuffle: Db.get("shuffle", false)
    property bool repeat: Db.get("repeat", false)
    property string folder: Db.get("folder", "")
    property bool recursive: Db.get("recursive", true)
    property bool txRds: Db.get("txRds", true)
    property bool nowOpen
    // One volume for internet radio, FM and music; the phone's volume keys change it.
    property int volume: Db.get("volume", 70)
    onVolumeChanged: applyVolume()
    function applyVolume() { stream.volume = volume; fm.volume = volume; music.volume = volume }
    // Loudspeaker instead of the headphones, for everything that plays.
    property bool speaker: Db.get("speaker", false)
    onSpeakerChanged: { applySpeaker(); Db.set("speaker", speaker) }
    function applySpeaker() { stream.speaker = speaker; fm.speaker = speaker; music.speaker = speaker }
    property bool txOpen
    property bool foldersOpen

    ListModel { id: favorites }
    ListModel { id: presets }
    ListModel { id: tracks }

    function saveList(key, model) { var a = []; for (var i = 0; i < model.count; i++) a.push(model.get(i)); Db.set(key, a) }
    function loadList(key, model) { var a = Db.get(key, []); model.clear(); for (var i = 0; i < a.length; i++) model.append(a[i]) }

    // ---- what's playing, for the mini player and Now Playing --------------------------
    property variant track: trackIndex >= 0 && trackIndex < tracks.count ? tracks.get(trackIndex) : null
    property string nowTitle: mode === "net" ? station.name
                            : mode === "fm" ? (fm.stationName || T.mhz(fm.frequency) + " FM")
                            : mode === "music" && track ? track.title : ""
    property string nowSub: mode === "net" ? (stream.state === 4 ? stream.error
                                              : stream.reconnecting ? "Reconnecting…"
                                              : stream.state === 1 ? (stream.waitingNetwork ? "Waiting for the network…" : "Connecting…")
                                              : stream.state === 2 ? "Buffering " + stream.buffer + "%"
                                              : stream.nowPlaying || T.tidyTags(station.tags) || "Live")
                          : mode === "fm" ? (fm.error || fm.radioText || "FM radio")
                          : mode === "music" && track ? (track.artist || "Unknown artist") : ""
    property string nowArt: mode === "net" ? station.name
                          : mode === "fm" ? (fm.stationName || "FM " + T.mhz(fm.frequency))
                          : track ? (track.album || track.title) : ""
    property bool nowPlaying: mode === "net" ? stream.state === 3
                            : mode === "fm" ? fm.on
                            : music.playing && !music.paused
    property bool nowBusy: mode === "net" ? (stream.state === 1 || stream.state === 2) : mode === "fm" ? fm.starting : false
    // What the car radio shows (RDS radiotext) while transmitting.
    property string rdsText: mode === "music" && track ? (track.artist ? track.artist + " - " : "") + track.title
                           : mode === "net" ? (stream.nowPlaying || station.name) : ""
    onRdsTextChanged: fmtx.setRadioText(txRds ? rdsText : "")
    onTxRdsChanged: fmtx.setRadioText(txRds ? rdsText : "")

    // ---- actions ---------------------------------------------------------------------
    function stopAll(except) {
        if (except !== "net" && stream.state !== 0) stream.stop()
        if (except !== "fm" && (fm.on || fm.starting)) fm.stop()
        if (except !== "music" && music.playing) music.stop()
    }
    function playStation(st, list) {
        stopAll("net")
        station = st
        if (list) {
            stationList = list
            // Kept for next time, so previous/next (and the widget) work after a restart.
            var keep = []
            for (var i = 0; i < list.length && i < 60; i++)
                keep.push({ name: list[i].name, url: list[i].url, tags: list[i].tags || "", bitrate: list[i].bitrate || 0, country: list[i].country || "" })
            Db.set("lastList", keep)
        }
        mode = "net"
        stream.play(st.url)
        Db.set("lastStation", st)
        Db.set("lastMode", "net")
    }
    function startFm() {
        if (fmtx.enabled) { fmtx.disable(); toast.show("Transmitter switched off: the phone can't receive and transmit FM at once") }
        stopAll("fm")
        mode = "fm"
        fm.start(Db.get("fmFreq", 98800))
        Db.set("lastMode", "fm")
    }
    function toggleFm() { if (fm.on || fm.starting) fm.stop(); else startFm() }
    function tuneFm(khz) { fm.tune(khz); Db.set("fmFreq", khz); if (!fm.on && !fm.starting) startFm() }

    function makeOrder(startAt) {
        var o = []
        for (var i = 0; i < tracks.count; i++) o.push(i)
        if (shuffle) {
            for (var j = o.length - 1; j > 0; j--) { var k = Math.floor(Math.random() * (j + 1)); var t = o[j]; o[j] = o[k]; o[k] = t }
            if (startAt >= 0) { var p = o.indexOf(startAt); o.splice(p, 1); o.unshift(startAt) }
        }
        order = o
    }
    function playTrack(i) {
        if (i < 0 || i >= tracks.count) return
        stopAll("music")
        if (order.length !== tracks.count) makeOrder(i)
        trackIndex = i
        mode = "music"
        music.play(tracks.get(i).path, tracks.get(i).duration)
        Db.set("lastMode", "music"); Db.set("lastTrack", i)
    }
    function step(delta) {
        if (mode === "music") {
            if (!order.length) makeOrder(trackIndex)
            var pos = order.indexOf(trackIndex) + delta
            if (pos >= order.length) { if (!repeat && delta > 0 && music.playing === false) return; pos = 0 }
            if (pos < 0) pos = order.length - 1
            if (delta < 0 && music.position > 4000) { music.seek(0); return }
            playTrack(order[pos])
        } else if (mode === "net") {
            // The list the station came from; failing that, the favourites.
            var list = stationList, at = -1
            for (var i = 0; i < list.length; i++) if (list[i].url === station.url) at = i
            if (at < 0) {
                list = []
                for (var f = 0; f < favorites.count; f++) {
                    var s = favorites.get(f)
                    list.push({ name: s.name, url: s.url, tags: s.tags, bitrate: s.bitrate, country: s.country })
                    if (s.url === station.url) at = f
                }
            }
            if (!list.length) { toast.show("Add favourites to switch stations"); return }
            if (at < 0) at = delta > 0 ? -1 : 0
            playStation(list[(at + delta + list.length) % list.length], list)
        } else if (mode === "fm") fm.seek(delta > 0)
    }
    function togglePlay() {
        if (mode === "net") { if (stream.state === 0 || stream.state === 4) stream.play(station.url); else stream.stop() }
        else if (mode === "fm") toggleFm()
        else if (mode === "music") {
            if (music.playing && !music.paused) music.pause()
            else if (music.paused) music.resume()
            else playTrack(trackIndex >= 0 ? trackIndex : 0)
        }
    }
    function shuffleAll() { shuffle = true; Db.set("shuffle", true); makeOrder(-1); playTrack(order[0]) }
    Connections {
        target: music
        onFinished: {
            var pos = app.order.indexOf(app.trackIndex)
            if (pos + 1 < app.order.length) app.playTrack(app.order[pos + 1])
            else if (app.repeat && app.order.length) app.playTrack(app.order[0])
        }
    }

    function loadFolder(path, rec) {
        folder = path; recursive = rec
        Db.set("folder", path); Db.set("recursive", rec)
        var wasPlaying = mode === "music"
        if (wasPlaying) music.stop()
        tracks.clear()
        var list = library.scan(path, rec)
        for (var i = 0; i < list.length; i++) tracks.append(list[i])
        trackIndex = -1; order = []
        if (wasPlaying) mode = ""
    }

    function toggleFavorite(st) {
        for (var i = 0; i < favorites.count; i++)
            if (favorites.get(i).url === st.url) { favorites.remove(i); saveList("favorites", favorites); toast.show("Removed from favourites"); return }
        favorites.append({ name: st.name, url: st.url, tags: st.tags || "", bitrate: st.bitrate || 0, country: st.country || "" })
        saveList("favorites", favorites)
        toast.show("Added to favourites")
    }
    function isFavorite(url) { for (var i = 0; i < favorites.count; i++) if (favorites.get(i).url === url) return true; return false }

    function savePreset(khz, name) {
        for (var i = 0; i < presets.count; i++)
            if (presets.get(i).khz === khz) { if (name) presets.setProperty(i, "name", name); saveList("presets", presets); return false }
        var at = presets.count
        for (var j = 0; j < presets.count; j++) if (presets.get(j).khz > khz) { at = j; break }
        presets.insert(at, { khz: khz, name: name || "" })
        saveList("presets", presets)
        return true
    }

    function toggleTx() {
        if (fmtx.enabled) { fmtx.disable(); return }
        if (fm.on || fm.starting) {
            fm.stop()
            if (mode === "fm") mode = ""
            toast.show("FM radio switched off: the phone can't receive and transmit FM at once")
        }
        fmtx.enable(Db.get("txFreq", 88100))
    }
    Connections { target: fmtx; onChanged: if (fmtx.enabled) Db.set("txFreq", fmtx.frequency) }

    // ---- header ----------------------------------------------------------------------
    Item {
        id: header
        width: parent.width; height: app.landscape ? 52 : 108
        Text {
            x: 18; y: app.landscape ? 10 : 12
            text: "Radio"; color: T.text; font.pixelSize: 28; font.bold: true; font.letterSpacing: -0.5
        }
        // Transmitter chip.
        Rectangle {
            id: txChip
            anchors.right: parent.right; anchors.rightMargin: 14
            y: app.landscape ? 10 : 14
            height: 32; radius: 16
            width: txRow.width + 22
            color: fmtx.enabled ? "#1c4a3a" : T.surface2
            border.width: 1; border.color: fmtx.enabled ? T.onAir : "transparent"
            Row {
                id: txRow
                anchors.centerIn: parent; spacing: 6
                Rectangle { width: 8; height: 8; radius: 4; anchors.verticalCenter: parent.verticalCenter
                            color: fmtx.enabled ? T.onAir : "#5c6274"
                            SequentialAnimation on opacity { running: fmtx.enabled && Qt.application.active; loops: Animation.Infinite
                                NumberAnimation { to: 0.3; duration: 700 } NumberAnimation { to: 1; duration: 700 } } }
                Text { text: fmtx.enabled ? "TX " + T.mhz(fmtx.frequency) : "TX off"; color: fmtx.enabled ? T.onAir : T.sub
                       font.pixelSize: 13; font.bold: true; anchors.verticalCenter: parent.verticalCenter }
            }
            MouseArea { anchors.fill: parent; anchors.margins: -6; onClicked: app.txOpen = true }
        }
        // Tabs.
        Rectangle {
            id: tabs
            property variant names: ["Internet", "FM", "Music"]
            property variant icons: ["globe", "radio", "music"]
            width: app.landscape ? 330 : parent.width - 32
            height: 40; radius: 20
            x: app.landscape ? (parent.width - width) / 2 : 16
            y: app.landscape ? 6 : 58
            color: T.surface
            Rectangle {
                width: parent.width / 3 - 4; height: parent.height - 6; radius: height / 2
                y: 3; x: 2 + app.tab * parent.width / 3
                Behavior on x { NumberAnimation { duration: 220; easing.type: Easing.OutCubic } }
                gradient: Gradient { GradientStop { position: 0; color: T.accent } GradientStop { position: 1; color: T.accent2 } }
            }
            Row {
                anchors.fill: parent
                Repeater {
                    model: 3
                    Item {
                        width: tabs.width / 3; height: tabs.height
                        Row {
                            anchors.centerIn: parent; spacing: 6
                            Image { source: "../icons/" + tabs.icons[index] + ".svg"; width: 16; height: 16; sourceSize.width: 16; sourceSize.height: 16
                                    anchors.verticalCenter: parent.verticalCenter; opacity: app.tab === index ? 1 : 0.6 }
                            Text { text: tabs.names[index]; color: app.tab === index ? "white" : T.sub; font.pixelSize: 14; font.bold: true
                                   anchors.verticalCenter: parent.verticalCenter }
                        }
                        MouseArea { anchors.fill: parent; onClicked: app.tab = index }
                    }
                }
            }
        }
    }
    onTabChanged: { pager.currentIndex = tab; Db.set("tab", tab); stream.setNetworkAllowed(tab !== 1) }

    // ---- pages -----------------------------------------------------------------------
    ListView {
        id: pager
        anchors { top: header.bottom; topMargin: app.landscape ? 4 : 10; left: parent.left; right: parent.right
                  bottom: app.mode !== "" ? mini.top : parent.bottom }
        orientation: ListView.Horizontal
        snapMode: ListView.SnapOneItem
        highlightRangeMode: ListView.StrictlyEnforceRange
        boundsBehavior: Flickable.StopAtBounds
        highlightMoveDuration: 250
        interactive: false            // the FM dial and chip rows scroll sideways
        clip: true
        currentIndex: app.tab
        model: VisualItemModel {
            InternetPage {
                width: pager.width; height: pager.height
                favorites: favorites
                playingUrl: app.mode === "net" ? app.station.url : ""
                live: stream.state === 3
                onPlay: app.playStation(station, list)
                onToggleFavorite: app.toggleFavorite(station)
            }
            FmPage {
                id: fmPage
                width: pager.width; height: pager.height
                presets: presets
                landscape: app.landscape
                onPower: app.toggleFm()
                onTuneTo: app.tuneFm(khz)
                onSavePreset: {
                    if (app.savePreset(fm.frequency, fm.stationName)) toast.show("Saved " + T.mhz(fm.frequency) + (fm.stationName ? " " + fm.stationName : ""))
                }
                onRemovePreset: { var p = presets.get(index); presets.remove(index); app.saveList("presets", presets); toast.show("Removed " + T.mhz(p.khz)) }
                onScanFound: app.savePreset(khz, name)
            }
            MusicPage {
                width: pager.width; height: pager.height
                tracks: tracks
                folder: app.folder
                recursive: app.recursive
                landscape: app.landscape
                currentIndex: app.mode === "music" ? app.trackIndex : -1
                playing: music.playing && !music.paused
                onChooseFolder: app.foldersOpen = true
                onPlayTrack: { app.order = []; app.playTrack(index) }
                onShuffleAll: app.shuffleAll()
                onOpenTransmitter: app.txOpen = true
                onToggleTransmitter: app.toggleTx()
            }
        }
    }

    MiniPlayer {
        id: mini
        anchors.bottom: parent.bottom
        width: parent.width
        opacity: app.mode !== "" ? 1 : 0
        visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        title: app.nowTitle; subtitle: app.nowSub
        art: app.nowArt
        artLabel: app.mode === "fm" ? T.mhz(fm.frequency) : ""
        playing: app.nowPlaying; busy: app.nowBusy
        progress: app.mode === "music" && music.duration > 0 ? music.position / music.duration : -1
        canNext: app.mode !== "fm"
        onOpen: app.nowOpen = true
        onToggle: app.togglePlay()
        onNext: app.step(1)
    }

    NowPlaying {
        width: parent.width; height: parent.height
        open: app.nowOpen && app.mode !== ""
        mode: app.mode
        title: app.nowTitle; subtitle: app.nowSub
        art: app.nowArt
        artLabel: app.mode === "fm" ? T.mhz(fm.frequency) : ""
        playing: app.nowPlaying; busy: app.nowBusy
        favorite: app.mode === "net" && favorites.count >= 0 && app.isFavorite(app.station.url)
        shuffle: app.shuffle; repeat: app.repeat
        info: app.mode === "net" ? [stream.bitrate ? stream.bitrate + " kbps MP3" : "", stream.serverName].filter(function(s) { return s }).join("  ·  ")
            : app.mode === "fm" ? (fm.stationName ? T.mhz(fm.frequency) + " MHz" : "") + (fm.stereo ? "  ·  Stereo" : "")
            : app.track && app.track.album ? app.track.album : ""
        onClose: app.nowOpen = false
        onToggle: app.togglePlay()
        onNext: app.step(1)
        onPrev: app.step(-1)
        onToggleFavorite: app.toggleFavorite(app.station)
        speaker: app.speaker
        onToggleSpeaker: { app.speaker = !app.speaker; toast.show(app.speaker ? "Playing through the loudspeaker" : "Playing through the headphones") }
        onToggleShuffle: { app.shuffle = !app.shuffle; Db.set("shuffle", app.shuffle); app.makeOrder(app.trackIndex) }
        onToggleRepeat: { app.repeat = !app.repeat; Db.set("repeat", app.repeat) }
        onOpenTransmitter: app.txOpen = true
        onToggleTransmitter: app.toggleTx()
        onTxStep: { fmtx.setFrequency(fmtx.frequency + delta * fmtx.step); Db.set("txFreq", fmtx.frequency) }
    }

    FolderPicker {
        width: parent.width; height: parent.height
        open: app.foldersOpen
        path: app.folder
        recursive: app.recursive
        onClose: app.foldersOpen = false
        onPicked: { app.loadFolder(path, recursive); app.foldersOpen = false; app.tab = 2
                    toast.show(tracks.count + (tracks.count === 1 ? " song" : " songs") + " from " + library.displayName(path)) }
    }

    TxSheet {
        open: app.txOpen
        rds: app.txRds
        onClose: app.txOpen = false
        onToggle: app.toggleTx()
        onSetRds: { app.txRds = on; Db.set("txRds", on) }
    }

    // ---- volume keys -----------------------------------------------------------------
    Connections {
        target: volumeKeys
        onStep: { app.volume = Math.max(0, Math.min(100, app.volume + delta * 5)); volumeHud.show() }
    }
    // Next to the volume keys: the upper right edge in portrait; with the phone
    // turned to landscape that edge is on top, at the right.
    Rectangle {
        id: volumeHud
        function show() { opacity = 1; volumeHudTimer.restart() }
        property bool across: app.landscape
        anchors.right: parent.right; anchors.rightMargin: across ? 70 : 6
        y: across ? 6 : 70
        width: across ? 236 : 44; height: across ? 44 : 236
        radius: 22; color: "#f02a2d38"
        opacity: 0; visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        Text { id: volNum; text: app.volume; color: T.text; font.pixelSize: 14; font.bold: true
               x: volumeHud.across ? parent.width - width - 14 : (parent.width - width) / 2
               y: volumeHud.across ? (parent.height - height) / 2 : 10 }
        Image { id: volIcon; source: "../icons/volume.svg"; width: 18; height: 18; sourceSize.width: 18; sourceSize.height: 18
                x: volumeHud.across ? 14 : (parent.width - width) / 2
                y: volumeHud.across ? (parent.height - height) / 2 : parent.height - height - 12
                opacity: app.volume > 0 ? 1 : 0.4 }
        // Track: fills bottom-up in portrait, left-to-right in landscape.
        Rectangle {
            id: volTrack
            radius: 3; color: "#40ffffff"
            x: volumeHud.across ? 44 : (parent.width - 6) / 2
            y: volumeHud.across ? (parent.height - 6) / 2 : 36
            width: volumeHud.across ? parent.width - 44 - 50 : 6
            height: volumeHud.across ? 6 : parent.height - 36 - 42
            Rectangle {
                radius: 3; color: T.accent
                x: 0
                width: volumeHud.across ? parent.width * app.volume / 100 : parent.width
                height: volumeHud.across ? parent.height : parent.height * app.volume / 100
                y: volumeHud.across ? 0 : parent.height - height
            }
        }
        Timer { id: volumeHudTimer; interval: 1500; onTriggered: { volumeHud.opacity = 0; Db.set("volume", app.volume) } }
    }

    // ---- toast -----------------------------------------------------------------------
    Rectangle {
        id: toast
        function show(msg) { toastText.text = msg; opacity = 1; toastTimer.restart() }
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: app.mode !== "" ? 80 : 20
        width: Math.min(parent.width - 32, toastText.paintedWidth + 32); height: toastText.paintedHeight + 20
        radius: 14; color: "#f02a2d38"
        opacity: 0; visible: opacity > 0
        Behavior on opacity { NumberAnimation { duration: 200 } }
        Text { id: toastText; anchors.centerIn: parent; width: Math.min(app.width - 64, implicitWidth)
               wrapMode: Text.WordWrap; color: T.text; font.pixelSize: 14; horizontalAlignment: Text.AlignHCenter }
        Timer { id: toastTimer; interval: 2800; onTriggered: toast.opacity = 0 }
    }

    // ---- start ---------------------------------------------------------------------
    // ---- home-screen widget ----------------------------------------------------------
    // Nothing chosen yet this session: the widget offers what played last.
    property string lastMode: Db.get("lastMode", "")
    property bool widgetOff                       // the app is closing: show "stopped"
    property bool widgetIdle: mode === "" || widgetOff
    RadioWidget {
        id: widgetSource
        x: -2000
        mode: app.widgetIdle ? app.lastMode : app.mode
        playing: app.nowPlaying && !app.widgetOff
        busy: app.nowBusy && !app.widgetOff
        title: app.widgetIdle ? (app.lastMode === "fm" ? T.mhz(Db.get("fmFreq", 98800)) + " FM"
                                 : app.lastMode === "music" ? "Music" : (app.station.name || "Radio"))
                              : app.nowTitle
        subtitle: app.widgetIdle ? "Tap ▶ to play"
                : app.nowBusy ? (app.mode === "fm" ? "Starting…" : "Connecting…")
                : app.nowPlaying ? app.nowSub
                : (app.mode === "net" && stream.state === 4 ? stream.error : "Paused")
        art: app.widgetIdle ? (app.lastMode === "net" ? app.station.name : "") : app.nowArt
    }
    // Screenshot helper (--widget): the widget in its states on a mock wallpaper.
    Loader {
        z: 100; anchors.fill: parent
        sourceComponent: app.arg("--widget") >= 0 ? widgetPreview : undefined
    }
    Component {
        id: widgetPreview
        Rectangle {
            gradient: Gradient { GradientStop { position: 0; color: "#3d6a8c" } GradientStop { position: 1; color: "#1d2a3a" } }
            MouseArea { anchors.fill: parent }
            Column {
                anchors.centerIn: parent; spacing: 14
                RadioWidget { mode: "net"; playing: true; title: "BG Radio"; subtitle: "Ed Sheeran - Perfect"; art: "BG Radio" }
                RadioWidget { mode: "fm"; busy: true; title: "98.8 FM"; subtitle: "Starting…" }
                RadioWidget { mode: "music"; title: "Bohemian Rhapsody"; subtitle: "Paused"; art: "A Night at the Opera" }
                RadioWidget { mode: "net"; title: "Radio NRJ Bulgaria"; subtitle: "Tap ▶ to play"; art: "Radio NRJ Bulgaria" }
            }
        }
    }
    // Play state changes reach the widget quickly. Text (RDS radio text changes every
    // few seconds) at most every 15 s: each update renders a PNG and the home screen reloads it.
    property string widgetKey: [widgetSource.mode, widgetSource.playing, widgetSource.busy].join("|")
    property string widgetText: [widgetSource.title, widgetSource.subtitle, widgetSource.art].join("|")
    onWidgetKeyChanged: widgetTimer.restart()
    onWidgetTextChanged: if (!widgetTimer.running && !widgetTextTimer.running) widgetTextTimer.start()
    Timer {
        id: widgetTimer; interval: 700
        onTriggered: { widgetTextTimer.stop(); if (symbianBuild) radioTileFile.save(widgetSource) }
    }
    Timer {
        id: widgetTextTimer; interval: 15000
        onTriggered: if (symbianBuild) radioTileFile.save(widgetSource)
    }
    // Called from C++ as the app exits.
    function saveStoppedWidget() { widgetOff = true; if (symbianBuild) radioTileFile.save(widgetSource) }

    // Which third of the widget was tapped: 0 previous, 1 play/pause, 2 next.
    function widgetZone() {
        var t = radioTileFile.lastTap()            // [x, y, screen width, screen height]
        console.log("widget tap " + t.join(","))
        if (t.length < 4 || t[2] <= 0 || (t[0] === 0 && t[1] === 0)) return 1
        var tileW = 312, x = t[0], w = t[2]
        if (w > t[3]) { w = w / 2; x = x % w }      // landscape: widgets in two columns
        var f = (x - (w - tileW) / 2) / tileW
        return f < 1 / 3 ? 0 : f > 2 / 3 ? 2 : 1
    }
    function widgetPlay() {
        if (mode) { togglePlay(); return }
        if (lastMode === "fm") startFm()
        else if (lastMode === "music" && tracks.count) playTrack(Math.min(Db.get("lastTrack", 0), tracks.count - 1))
        else if (station.url) playStation(station)
    }
    Connections {
        target: symbianBuild ? radioTileFile : null
        onRefreshRequested: {
            var z = app.widgetZone()
            console.log("widget zone " + z)
            if (z === 1 || !app.mode) app.widgetPlay()
            else app.step(z === 0 ? -1 : 1)
        }
    }

    Component.onCompleted: {
        console.log("qml: starting")
        if (forcedOrientation == "landscape") screen.allowedOrientations = Screen.Landscape
        else if (forcedOrientation == "portrait") screen.allowedOrientations = Screen.Portrait
        applyVolume()
        applySpeaker()
        loadList("favorites", favorites)
        loadList("presets", presets)
        fm.tune(Db.get("fmFreq", 98800))          // shown while off; used when switched on
        if (!folder || !library.exists(folder)) folder = library.defaultFolder
        loadFolder(folder, recursive)
        var last = Db.get("lastStation", null)
        if (last) station = last
        stationList = Db.get("lastList", [])
        if (fmtx.enabled) fmtx.setRadioText(txRds ? rdsText : "")

        // Screenshot helpers.
        var t = argValue("--tab", "")
        if (t) tab = t === "fm" ? 1 : t === "music" ? 2 : 0
        pager.positionViewAtIndex(tab, ListView.Beginning)
        if (arg("--seed") >= 0) {
            var seed = [[88100, "CITY 88"], [89500, "JAZZ FM"], [94900, "METRO"], [98800, "CLASSIC"], [101700, "ROCKS"], [106300, "RETRO"]]
            for (var i = 0; i < seed.length; i++) savePreset(seed[i][0], seed[i][1])
            var favs = [{ name: "BG Radio", url: "http://play.global.audio/bgradio128", tags: "pop,bulgarian", bitrate: 128, country: "BG" },
                        { name: "Radio NRJ Bulgaria", url: "http://play.global.audio/nrj128", tags: "dance,hits", bitrate: 128, country: "BG" }]
            for (var f = 0; f < favs.length; f++) if (!isFavorite(favs[f].url)) favorites.append(favs[f])
        }
        if (arg("--fm-on") >= 0) { Db.set("fmFreq", 98800); startFm() }
        if (arg("--play-music") >= 0) playTrack(Math.min(2, tracks.count - 1))
        if (arg("--tx-on") >= 0) fmtx.enable(88100)
        if (arg("--nowplaying") >= 0) nowOpen = true
        if (arg("--tx") >= 0) txOpen = true
        if (arg("--folders") >= 0) foldersOpen = true
        console.log("qml: ready")
        if (tab === 1) stream.setNetworkAllowed(false)
        widgetTimer.restart()
    }
}
