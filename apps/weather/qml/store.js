.pragma library
// Saved cities, settings and the last forecast per city (so the app opens with
// data even offline), in the QML offline-storage SQLite database.

var db = null

function open() {
    if (db) return db
    db = openDatabaseSync("weather", "1.0", "Weather", 200000)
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

function set(k, v) {
    open().transaction(function(tx) {
        tx.executeSql("INSERT OR REPLACE INTO kv (k, v) VALUES (?, ?)", [k, JSON.stringify(v)])
    })
}

var DEFAULT_CITIES = [
    { name: "Sofia",    sub: "Bulgaria",       lat: 42.6975, lon: 23.3242 },
    { name: "London",   sub: "United Kingdom", lat: 51.5085, lon: -0.1257 },
    { name: "New York", sub: "United States",  lat: 40.7143, lon: -74.006 },
    { name: "Tokyo",    sub: "Japan",          lat: 35.6895, lon: 139.6917 }
]
