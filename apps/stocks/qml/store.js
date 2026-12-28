.pragma library
// Watchlist and settings in the QML offline-storage database.
var db = null
function open() {
    if (db) return db
    db = openDatabaseSync("stocks", "1.0", "Stocks", 100000)
    db.transaction(function(tx) { tx.executeSql("CREATE TABLE IF NOT EXISTS kv (k TEXT PRIMARY KEY, v TEXT)") })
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
