.pragma library
// Colours and helpers shared by every screen.
var bg = "#0e1015"
var surface = "#171a22"
var surface2 = "#212531"
var line = "#2b3040"
var text = "#f2f4f8"
var sub = "#8e95a8"
var accent = "#4f8bff"
var accent2 = "#7b5cff"
var paper = "#fbfaf7"
var ink = "#1b1d22"

var kinds = {
    pdf:  { label: "PDF",  color: "#ef4b4b", name: "PDF" },
    docx: { label: "DOC",  color: "#3d7bff", name: "Word" },
    odt:  { label: "ODT",  color: "#16b3a0", name: "OpenDocument" },
    xlsx: { label: "XLSX", color: "#218455", name: "Excel" },
    txt:  { label: "TXT",  color: "#8c93a6", name: "Text" }
}
function kind(t) { return kinds[t] || kinds.txt }

function size(b) {
    if (b < 1024) return b + " B"
    if (b < 1024 * 1024) return Math.round(b / 1024) + " KB"
    return (b / 1024 / 1024).toFixed(1) + " MB"
}
function when(ms) {
    var d = new Date(ms), now = new Date()
    var days = Math.floor((now.getTime() - ms) / 86400000)
    var months = ["Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"]
    if (d.toDateString() === now.toDateString()) {
        var m = d.getMinutes()
        return "Today " + d.getHours() + ":" + (m < 10 ? "0" : "") + m
    }
    if (days < 2) return "Yesterday"
    if (days < 7) return days + " days ago"
    return d.getDate() + " " + months[d.getMonth()] + (d.getFullYear() !== now.getFullYear() ? " " + d.getFullYear() : "")
}
