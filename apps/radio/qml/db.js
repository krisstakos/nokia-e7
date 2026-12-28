.pragma library
// Settings, favourites and presets in the QML offline-storage database (SQLite on the phone).
var db = null
function open() {
    if (db) return db
    db = openDatabaseSync("radio", "1.0", "Radio", 4000000)
    db.transaction(function(tx) {
        tx.executeSql("CREATE TABLE IF NOT EXISTS kv (k TEXT PRIMARY KEY, v TEXT)")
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
function remove(k) {
    open().transaction(function(tx) { tx.executeSql("DELETE FROM kv WHERE k = ?", [k]) })
}
function set(k, v) {
    open().transaction(function(tx) { tx.executeSql("INSERT OR REPLACE INTO kv (k, v) VALUES (?, ?)", [k, JSON.stringify(v)]) })
}
