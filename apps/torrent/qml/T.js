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
var warn = "#e8b04a"
var info = "#5aa9e6"

function size(b) {
    b = Number(b)
    if (b < 1024) return Math.round(b) + " B"
    if (b < 1024 * 1024) return (b / 1024).toFixed(b < 10240 ? 1 : 0) + " KB"
    if (b < 1024 * 1024 * 1024) return (b / 1048576).toFixed(1) + " MB"
    return (b / 1073741824).toFixed(2) + " GB"
}
function rate(b) {
    b = Number(b)
    if (b < 1) return "0 KB/s"
    if (b < 1024 * 1024) return (b / 1024).toFixed(b < 10240 ? 1 : 0) + " KB/s"
    return (b / 1048576).toFixed(1) + " MB/s"
}
function eta(s) {
    s = Number(s)
    if (s < 0) return "∞"
    if (s < 60) return s + "s"
    if (s < 3600) return Math.floor(s / 60) + "m " + (s % 60) + "s"
    if (s < 86400) return Math.floor(s / 3600) + "h " + Math.floor((s % 3600) / 60) + "m"
    return Math.floor(s / 86400) + "d " + Math.floor((s % 86400) / 3600) + "h"
}
function when(ms) {
    ms = Number(ms)
    if (!ms) return "—"
    var d = new Date(ms), now = new Date()
    var m = d.getMinutes(), hm = d.getHours() + ":" + (m < 10 ? "0" : "") + m
    if (d.toDateString() === now.toDateString()) return hm
    var months = ["Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"]
    return d.getDate() + " " + months[d.getMonth()] + " " + d.getFullYear() + ", " + hm
}
function stateColor(s, paused) {
    if (paused) return sub
    if (s === "downloading") return info
    if (s === "seeding") return ok
    if (s === "error") return danger
    if (s === "checking" || s === "metadata" || s === "queued") return warn
    return sub
}
function fileIcon(path) {
    var e = String(path).toLowerCase().replace(/.*\./, "")
    if (/^(jpg|jpeg|png|gif|bmp|webp)$/.test(e)) return "image"
    if (/^(mp4|mkv|avi|3gp|mov|wmv|webm|m4v)$/.test(e)) return "video"
    if (/^(mp3|aac|m4a|flac|ogg|wav|wma|opus)$/.test(e)) return "audio"
    if (/^(txt|pdf|doc|docx|nfo|srt|epub|md)$/.test(e)) return "doc"
    if (/^(sis|sisx|jar|apk|zip|rar|7z|iso)$/.test(e)) return "app"
    return "file"
}
