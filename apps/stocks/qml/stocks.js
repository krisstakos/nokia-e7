.pragma library
var GREEN = "#30d158"
var RED = "#ff453a"

var DEFAULT_LIST = [".INX", ".DJI", ".IXIC", "AAPL", "MSFT", "NVDA", "GOOGL", "AMZN", "TSLA"]

// Display names for the indexes (Tencent has them, but these read like the iPhone's).
var INDEX = { ".INX": ["S&P 500", "S&P 500 Index"], ".DJI": ["Dow Jones", "Dow Jones Industrial Average"],
              ".IXIC": ["Nasdaq", "NASDAQ Composite"] }

var MARKETS = {
    "^STOXX50E": ["Euro STOXX 50", "Euro STOXX 50 Index", "Europe"],
    "^STOXX": ["STOXX Europe 600", "STOXX Europe 600 Index", "Europe"],
    "^GDAXI": ["DAX", "DAX · Germany", "Europe"],
    "^FCHI": ["CAC 40", "CAC 40 · France", "Europe"],
    "^FTSE": ["FTSE 100", "FTSE 100 · United Kingdom", "Europe"],
    "VWCE.DE": ["VWCE", "Vanguard FTSE All-World UCITS ETF", "ETFs"],
    "EUNL.DE": ["EUNL", "iShares Core MSCI World UCITS ETF", "ETFs"],
    "SXR8.DE": ["SXR8", "iShares Core S&P 500 UCITS ETF", "ETFs"],
    "EXSA.DE": ["EXSA", "iShares STOXX Europe 600 UCITS ETF", "ETFs"],
    "CSPX.L": ["CSPX", "iShares Core S&P 500 UCITS ETF", "ETFs"],
    "SPY": ["SPY", "SPDR S&P 500 ETF Trust", "ETFs"],
    "VOO": ["VOO", "Vanguard S&P 500 ETF", "ETFs"],
    "QQQ": ["QQQ", "Invesco QQQ Trust", "ETFs"],
    "VTI": ["VTI", "Vanguard Total Stock Market ETF", "ETFs"],
    "BTC-USD": ["BTC", "Bitcoin", "Crypto"],
    "ETH-USD": ["ETH", "Ethereum", "Crypto"],
    "SOL-USD": ["SOL", "Solana", "Crypto"],
    "XRP-USD": ["XRP", "XRP", "Crypto"],
    "ADA-USD": ["ADA", "Cardano", "Crypto"],
    "DOGE-USD": ["DOGE", "Dogecoin", "Crypto"],
    "BNB-USD": ["BNB", "BNB", "Crypto"]
}

function market(sym) { return Object.prototype.hasOwnProperty.call(MARKETS, sym) ? MARKETS[sym] : null }
function isCrypto(sym) { var m = market(sym); return m && m[2] === "Crypto" }
function isIndex(sym) { return sym.charAt(0) === "." }
function display(sym) { var m = market(sym) || INDEX[sym]; return m ? m[0] : sym }
function marketName(sym) { var m = market(sym); return m ? m[1] : "" }
function searchMarkets(text) {
    var out = []
    var query = text.toLowerCase()
    var category = /^(europe|etfs|crypto)$/.test(query)
    for (var sym in MARKETS) {
        var m = MARKETS[sym]
        if (category ? m[2].toLowerCase() === query
                     : (sym + " " + m[0] + " " + m[1]).toLowerCase().indexOf(query) >= 0)
            out.push({ symbol: sym, name: m[1] })
    }
    return out
}
function tencentCode(sym) { return isIndex(sym) ? "us" + sym : "us" + sym.replace(".", "") }

function get(feed, url, ok, fail) {
    var request = feed.requestText(url)
    request.completed.connect(function(text, error) {
        if (error) fail(error)
        else ok(text)
    })
}

function num(s) { var v = parseFloat(s); return isNaN(v) ? 0 : v }

// v_usAAPL="200~苹果~AAPL.OQ~342.37~344.17~338.73~44703806~...";
function parseQuotes(text, symbols) {
    var byCode = {}
    for (var i = 0; i < symbols.length; i++) byCode[tencentCode(symbols[i])] = symbols[i]
    var out = {}
    var lines = text.split(";")
    for (i = 0; i < lines.length; i++) {
        var m = lines[i].match(/v_([^=]+)="([^"]*)"/)
        if (!m) continue
        var sym = byCode[m[1]]
        var f = m[2].split("~")
        if (!sym || f.length < 50 || !num(f[3])) continue
        var name = INDEX[sym] ? INDEX[sym][1] : f[46]
        out[sym] = {
            symbol: sym, name: name || sym,
            price: num(f[3]), prevClose: num(f[4]), open: num(f[5]),
            volume: num(f[6]), change: num(f[31]), changePct: num(f[32]),
            high: num(f[33]), low: num(f[34]), currency: f[35],
            pe: num(f[39]), marketCap: num(f[45]) * 1e8,
            high52: num(f[48]), low52: num(f[49]),
            time: f[30],                       // exchange time, "2026-11-06 16:00:01"
            date: f[30].substr(0, 10)
        }
    }
    return out
}

function quotes(feed, symbols, ok, fail) {
    if (!symbols.length) { ok({}); return }
    var codes = []
    for (var i = 0; i < symbols.length; i++) codes.push(tencentCode(symbols[i]))
    get(feed, "http://qt.gtimg.cn/q=" + codes.join(","), function(t) { ok(parseQuotes(t, symbols)) }, fail)
}

// Sina suggest: "name,41,aapl,aapl,cnname,...;..." -> symbols, then names from Tencent.
function search(feed, text, ok, fail) {
    get(feed, "http://suggest3.sinajs.cn/suggest/type=41&key=" + encodeURIComponent(text), function(t) {
        var m = t.match(/"([^"]*)"/)
        var syms = []
        if (m && m[1]) {
            var items = m[1].split(";")
            for (var i = 0; i < items.length && syms.length < 12; i++) {
                var f = items[i].split(",")
                if (f.length > 3 && f[3]) {
                    var s = f[3].toUpperCase()
                    if (syms.indexOf(s) < 0) syms.push(s)
                }
            }
        }
        if (!syms.length) { ok([]); return }
        quotes(feed, syms, function(q) {
            var out = []
            for (var j = 0; j < syms.length; j++)
                if (q[syms[j]]) out.push({ symbol: syms[j], name: q[syms[j]].name, price: q[syms[j]].price })
            ok(out)
        }, fail)
    }, fail)
}

// ---- formatting -------------------------------------------------------------------

function fixed(v, d) {
    var s = Math.abs(v).toFixed(d)
    var parts = s.split(".")
    parts[0] = parts[0].replace(/\B(?=(\d{3})+(?!\d))/g, ",")
    return (v < 0 ? "-" : "") + parts.join(".")
}
function price(v) {
    if (!(v > 0)) return "-"
    if (v >= 1000) return fixed(v, 2)
    if (v < 0.01) return v.toPrecision(3)
    return v.toFixed(2)
}
function signed(v, d) { return (v > 0 ? "+" : v < 0 ? "-" : "") + fixed(Math.abs(v), d) }
function pct(v) { return signed(v, 2) + "%" }

function big(v) {
    var a = Math.abs(v)
    if (a >= 1e12) return (v / 1e12).toFixed(2) + "T"
    if (a >= 1e9) return (v / 1e9).toFixed(2) + "B"
    if (a >= 1e6) return (v / 1e6).toFixed(2) + "M"
    if (a >= 1e3) return (v / 1e3).toFixed(1) + "K"
    return v ? "" + Math.round(v) : "-"
}

function quoteChange(q) {
    if (!q || typeof q.changePct !== "number") return "-"
    return pct(q.changePct)
}

var MONTHS = ["January", "February", "March", "April", "May", "June", "July", "August",
              "September", "October", "November", "December"]
var MON = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]

function today() { var d = new Date(); return d.getDate() + " " + MONTHS[d.getMonth()] }
function shortDate(iso) {   // "2026-11-06" -> "6 Nov 2026"
    if (!iso) return ""
    return parseInt(iso.substr(8, 2), 10) + " " + MON[parseInt(iso.substr(5, 2), 10) - 1] + " " + iso.substr(0, 4)
}

// Chart ranges: label and trading days (YTD is computed from the data).
var RANGES = [["1W", 6], ["1M", 23], ["3M", 64], ["6M", 127], ["YTD", -1], ["1Y", 253], ["5Y", 1261], ["10Y", 0]]

var CRYPTO_DAYS = [8, 31, 92, 183, -1, 366, 1827, 0]
function rangeDays(sym, range) { return isCrypto(sym) ? CRYPTO_DAYS[range] : RANGES[range][1] }
