.pragma library
// Colours and helpers shared by every screen.
var bg = "#0d1214"
var surface = "#162024"
var surface2 = "#1f2c31"
var line = "#2a3a40"
var text = "#eef4f4"
var sub = "#8fa3a6"
var accent = "#2bbfa4"
var accent2 = "#118a7e"
var danger = "#ef6a6a"
var ok = "#5fd38d"

function size(b) {
    b = Number(b)
    if (b < 1024) return Math.round(b) + " B"
    if (b < 1024 * 1024) return (b / 1024).toFixed(b < 10240 ? 1 : 0) + " KB"
    if (b < 1024 * 1024 * 1024) return (b / 1048576).toFixed(1) + " MB"
    return (b / 1073741824).toFixed(2) + " GB"
}
function when(sec) {
    var d = new Date(sec * 1000), now = new Date()
    var m = d.getMinutes(), hm = d.getHours() + ":" + (m < 10 ? "0" : "") + m
    if (d.toDateString() === now.toDateString()) return hm
    var months = ["Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"]
    return d.getDate() + " " + months[d.getMonth()] + ", " + hm
}
// icon for a LocalSend deviceType
function deviceIcon(t) {
    if (t === "mobile") return "mobile"
    if (t === "web") return "web"
    if (t === "server") return "server"
    if (t === "headless") return "headless"
    return "desktop"
}
function kindIcon(k) {
    if (k === "image" || k === "video" || k === "audio" || k === "doc" || k === "app" || k === "folder") return k
    return "file"
}
function kindOfMime(m) {
    m = m || ""
    if (m.indexOf("image/") === 0) return "image"
    if (m.indexOf("video/") === 0) return "video"
    if (m.indexOf("audio/") === 0) return "audio"
    if (m.indexOf("text/") === 0 || m.indexOf("pdf") >= 0 || m.indexOf("document") >= 0) return "doc"
    if (m.indexOf("android") >= 0 || m.indexOf("sis") >= 0 || m.indexOf("java") >= 0) return "app"
    return "file"
}
