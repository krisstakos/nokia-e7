.pragma library
// Colours and small helpers shared by every screen.
var bg = "#0d0e13"
var surface = "#171920"
var surface2 = "#20232d"
var line = "#2a2e3b"
var text = "#f3f4f8"
var sub = "#8f95a8"
var accent = "#ff6a3d"
var accent2 = "#e2336e"
var onAir = "#33d69f"

function hash(s) {
    var h = 0
    for (var i = 0; i < s.length; i++) h = (h * 31 + s.charCodeAt(i)) & 0xffffff
    return h
}
// Two colours for a station/track tile, picked from its name.
function hue(s) { return (hash(s || "?") % 360) / 360 }
function tileTop(s) { return Qt.hsla(hue(s), 0.62, 0.55, 1) }
function tileBottom(s) { var h = hue(s) + 0.09; return Qt.hsla(h > 1 ? h - 1 : h, 0.7, 0.32, 1) }

function initials(s) {
    s = (s || "").replace(/[^A-Za-z0-9Ѐ-ӿ ]/g, " ").replace(/^\s+|\s+$/g, "")
    if (!s) return "♪"
    var w = s.split(/\s+/)
    if (w.length === 1) return w[0].substr(0, 2).toUpperCase()
    return (w[0].charAt(0) + w[1].charAt(0)).toUpperCase()
}
function mhz(khz) { return (khz / 1000).toFixed(1) }
function clock(ms) {
    var s = Math.max(0, Math.floor(ms / 1000))
    var m = Math.floor(s / 60); s = s % 60
    return m + ":" + (s < 10 ? "0" : "") + s
}
function tidyTags(t) {
    if (!t) return ""
    var parts = t.split(","), out = []
    for (var i = 0; i < parts.length && out.length < 3; i++) {
        var p = parts[i].replace(/^\s+|\s+$/g, "")
        if (p && p.length < 18) out.push(p.charAt(0).toUpperCase() + p.substr(1))
    }
    return out.join(" · ")
}
