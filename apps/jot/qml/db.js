.pragma library
// Notes and settings in the QML offline-storage database (SQLite on the phone).
var db = null
function open() {
    if (db) return db
    db = openDatabaseSync("jot", "1.0", "Jot notes", 4000000)
    db.transaction(function(tx) {
        tx.executeSql("CREATE TABLE IF NOT EXISTS kv (k TEXT PRIMARY KEY, v TEXT)")
        tx.executeSql("CREATE TABLE IF NOT EXISTS notes (id TEXT PRIMARY KEY, data TEXT)")
    })
    return db
}
function get(k, dflt) {
    var v = dflt
    open().readTransaction(function(tx) {
        var r = tx.executeSql("SELECT v FROM kv WHERE k = ?", [k])
        if (r.rows.length) v = JSON.parse(r.rows.item(0).v)
    })
    return v
}
function set(k, v) {
    open().transaction(function(tx) { tx.executeSql("INSERT OR REPLACE INTO kv (k, v) VALUES (?, ?)", [k, JSON.stringify(v)]) })
}
function allNotes() {
    var out = []
    open().readTransaction(function(tx) {
        var r = tx.executeSql("SELECT data FROM notes")
        for (var i = 0; i < r.rows.length; i++) {
            try { out.push(JSON.parse(r.rows.item(i).data)) } catch (e) {}
        }
    })
    return out
}
function putNote(n) {
    open().transaction(function(tx) { tx.executeSql("INSERT OR REPLACE INTO notes (id, data) VALUES (?, ?)", [n.id, JSON.stringify(n)]) })
}
function deleteNote(id) {
    open().transaction(function(tx) { tx.executeSql("DELETE FROM notes WHERE id = ?", [id]) })
}
