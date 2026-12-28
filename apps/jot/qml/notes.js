.pragma library
// Note helpers. A note: { id, title, text, list (bool), items: [{t, c}], color (index),
//                         pinned, archived, updated (ms) }

var BG = "#1d1e21"          // app background and notes without a colour
// Dark card colours, picked to keep white text readable.
var COLORS = ["", "#6e2c2c", "#70461b", "#665b16", "#2d5a35", "#1b5752", "#22506a",
              "#2e3d6e", "#4c2f68", "#6a2e55", "#4d3f31", "#3b3e44"]
var COLOR_NAMES = ["Default", "Red", "Orange", "Yellow", "Green", "Teal", "Blue",
                   "Navy", "Purple", "Pink", "Brown", "Gray"]

function bg(i) { return COLORS[i] || BG }

function newId() { return new Date().getTime().toString(36) + Math.floor(Math.random() * 1e6).toString(36) }

function isEmpty(n) {
    if (n.title.replace(/\s/g, "")) return false
    if (!n.list) return !n.text.replace(/\s/g, "")
    for (var i = 0; i < n.items.length; i++) if (n.items[i].t.replace(/\s/g, "")) return false
    return true
}

function matches(n, q) {
    if (!q) return true
    q = q.toLowerCase()
    if (n.title.toLowerCase().indexOf(q) >= 0) return true
    if (!n.list) return n.text.toLowerCase().indexOf(q) >= 0
    for (var i = 0; i < n.items.length; i++) if (n.items[i].t.toLowerCase().indexOf(q) >= 0) return true
    return false
}

function unchecked(n) { var a = []; for (var i = 0; i < n.items.length; i++) if (!n.items[i].c) a.push(n.items[i].t); return a }
function checkedCount(n) { var c = 0; for (var i = 0; i < n.items.length; i++) if (n.items[i].c) c++; return c }

function widgetPreview(note) {
    if (!note) return "No notes yet";
    if (!note.list) return note.text.replace(/^\s+|\s+$/g, "");
    var pending = unchecked(note);
    return pending.length ? "□ " + pending.join("\n□ ") : "All done";
}

// Rough card height, only used to balance the masonry columns.
function estimate(n, width) {
    var perLine = Math.max(8, Math.floor((width - 24) / 7.6))
    var h = 26
    if (n.title) h += 24 * Math.min(3, Math.ceil(n.title.length / (perLine * 0.85)))
    if (n.list) {
        var u = unchecked(n)
        for (var i = 0; i < Math.min(8, u.length); i++) h += 21 * Math.min(2, Math.ceil((u[i].length + 3) / perLine))
        if (u.length > 8 || checkedCount(n)) h += 20
    } else {
        var lines = 0, parts = n.text.split("\n")
        for (i = 0; i < parts.length; i++) lines += Math.max(1, Math.ceil(parts[i].length / perLine))
        h += 19 * Math.min(10, lines)
    }
    return h
}

// Greedy masonry: each note goes into the currently shortest column.
function columns(notes, count, colWidth) {
    var cols = [], heights = []
    for (var c = 0; c < count; c++) { cols.push([]); heights.push(0) }
    for (var i = 0; i < notes.length; i++) {
        var best = 0
        for (c = 1; c < count; c++) if (heights[c] < heights[best] - 1) best = c
        cols[best].push(notes[i])
        heights[best] += estimate(notes[i], colWidth) + 8
    }
    return cols
}

function sortNotes(a, b) { return b.updated - a.updated }

var MON = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]
function two(v) { return (v < 10 ? "0" : "") + v }
function edited(ms) {
    var d = new Date(ms), now = new Date()
    if (d.toDateString() === now.toDateString()) return "Edited " + two(d.getHours()) + ":" + two(d.getMinutes())
    return "Edited " + d.getDate() + " " + MON[d.getMonth()]
}

function samples() {
    var t = new Date().getTime()
    return [
        { id: newId() + "a", title: "Groceries", text: "", list: true, color: 3, pinned: true, archived: false, updated: t,
          items: [{ t: "Milk", c: false }, { t: "Rye bread", c: false }, { t: "Eggs (10)", c: false },
                  { t: "Coffee beans", c: false }, { t: "Tomatoes", c: true }, { t: "Olive oil", c: true }] },
        { id: newId() + "b", title: "Welcome to Notes", list: false, color: 6, pinned: true, archived: false, updated: t - 1000,
          text: "Tap a note to edit it.\nThe check box at the bottom starts a list.\nPin, colour or archive a note from inside it.\nThe home icon puts a note on your home screen.", items: [] },
        { id: newId() + "c", title: "Weekend trip", text: "", list: true, color: 4, pinned: false, archived: false, updated: t - 2000,
          items: [{ t: "Phone charger", c: false }, { t: "Camera", c: false }, { t: "Rain jacket", c: false },
                  { t: "Train tickets", c: true }] },
        { id: newId() + "d", title: "", list: false, color: 0, pinned: false, archived: false, updated: t - 3000, items: [],
          text: "Wi-Fi at the office: guest / ask reception for the code" },
        { id: newId() + "e", title: "Books to read", list: false, color: 8, pinned: false, archived: false, updated: t - 4000, items: [],
          text: "The Left Hand of Darkness\nPiranesi\nThe Dispossessed\nKlara and the Sun" },
        { id: newId() + "f", title: "Ideas", list: false, color: 0, pinned: false, archived: false, updated: t - 5000, items: [],
          text: "Notes app for the E7 (done!)\nHTTPS helper server\nOffline maps with GPS" }
    ]
}
