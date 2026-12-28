.pragma library
// radio-browser.info: a free, open directory of ~50k stations. Plain HTTP so
// the phone doesn't need modern TLS. Only MP3 streams: that's what the
// phone's decoder takes.
// Mirrors come and go: try them in turn, starting with the last one that worked.
var HOSTS = ["de1.api.radio-browser.info", "de2.api.radio-browser.info", "all.api.radio-browser.info"]
var good = 0
var BASE = "/json/stations/search?codec=MP3&hidebroken=true&limit=80"

function query(kind, value) {
    if (kind === "popular") return BASE + "&order=clickcount&reverse=true"
    if (kind === "country") return BASE + "&countrycode=" + value + "&order=clickcount&reverse=true"
    if (kind === "tag") return BASE + "&tag=" + encodeURIComponent(value) + "&order=clickcount&reverse=true"
    return BASE + "&name=" + encodeURIComponent(value) + "&order=clickcount&reverse=true"
}

function get(path, ok, fail, attempt) {
    attempt = attempt || 0
    var host = (good + attempt) % HOSTS.length
    var x = new XMLHttpRequest()
    x.onreadystatechange = function() {
        if (x.readyState !== 4) return
        if (x.status !== 200) {
            if (attempt + 1 < HOSTS.length) { get(path, ok, fail, attempt + 1); return }
            fail(x.status ? "The station directory isn't answering" : "No internet connection")
            return
        }
        good = host
        try {
            var list = JSON.parse(x.responseText), out = [], seen = {}
            for (var i = 0; i < list.length; i++) {
                var s = list[i]
                var name = (s.name || "").replace(/^\s+|\s+$/g, "")
                var url = s.url_resolved || s.url
                if (!name || !url || seen[name.toLowerCase()]) continue
                seen[name.toLowerCase()] = true
                out.push({ uuid: s.stationuuid, name: name, url: url, tags: s.tags || "",
                           bitrate: s.bitrate || 0, country: s.countrycode || "" })
            }
            ok(out)
        } catch (e) { fail("Bad answer from the directory") }
    }
    x.open("GET", "http://" + HOSTS[host] + path)
    x.send()
}
