.pragma library
// Colours shared by every screen (same family as the other E7 apps).
var bg = "#0d1214"
var surface = "#162024"
var surface2 = "#1f2c31"
var line = "#2a3a40"
var text = "#eef4f4"
var sub = "#8fa3a6"
var accent = "#2bbfa4"
var accent2 = "#118a7e"
var onAccent = "#06201c"
var danger = "#ef6a6a"
var warn = "#e5c06b"
var ok = "#5fd38d"
var mono = "Courier"

var quadrantKeys = ["Q", "W", "A", "S"]
var quadrantNames = ["Top left", "Top right", "Bottom left", "Bottom right"]

function statusColor(s) {
    if (s === "ready") return ok
    if (s === "closed") return danger
    return warn
}
// A stable colour per host name, for the host badges.
function hue(name) {
    var palette = ["#2bbfa4", "#5aa7e6", "#c58af0", "#e5c06b", "#ef8a6a", "#5fd38d", "#f07aa8"]
    var h = 0
    for (var i = 0; i < name.length; i++) h = (h * 31 + name.charCodeAt(i)) % 9973
    return palette[h % palette.length]
}
function initials(name) {
    var n = String(name || "?").replace(/^[^A-Za-z0-9]+/, "")
    return n.length ? n.charAt(0).toUpperCase() : "?"
}
