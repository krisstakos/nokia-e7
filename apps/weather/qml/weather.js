.pragma library
// Open-Meteo client + everything that turns its JSON into what the pages show.
// Plain HTTP on purpose: the E7's TLS stack is too old for most modern servers,
// and Open-Meteo serves the same API on port 80 without a key.

var API = "http://api.open-meteo.com/v1/forecast"
var GEO = "http://geocoding-api.open-meteo.com/v1/search"

var DAYS = ["Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"]

function forecastUrl(lat, lon) {
    return API + "?latitude=" + lat.toFixed(4) + "&longitude=" + lon.toFixed(4)
        + "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,precipitation,"
        + "weather_code,pressure_msl,wind_speed_10m,wind_direction_10m,wind_gusts_10m,visibility,uv_index,dew_point_2m"
        + "&hourly=temperature_2m,weather_code,is_day,precipitation_probability"
        + "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,uv_index_max,"
        + "precipitation_probability_max,precipitation_sum"
        + "&forecast_days=10&forecast_hours=25&timezone=auto"
}

function get(url, ok, fail) {
    var x = new XMLHttpRequest()
    x.onreadystatechange = function() {
        if (x.readyState !== XMLHttpRequest.DONE) return
        if (x.status === 200) {
            var data
            try { data = JSON.parse(x.responseText) } catch (e) { fail("Bad response"); return }
            ok(data)
        } else {
            fail(x.status ? "HTTP " + x.status : "No connection")
        }
    }
    x.open("GET", url)
    x.send()
}

// ---- WMO weather codes ------------------------------------------------------

// kind: clear | partly | cloudy | fog | drizzle | rain | snow | sleet | storm
function kindOf(code) {
    if (code === 0) return "clear"
    if (code === 1 || code === 2) return "partly"
    if (code === 3) return "cloudy"
    if (code === 45 || code === 48) return "fog"
    if (code >= 51 && code <= 55) return "drizzle"
    if (code === 56 || code === 57 || code === 66 || code === 67) return "sleet"
    if ((code >= 61 && code <= 65) || (code >= 80 && code <= 82)) return "rain"
    if ((code >= 71 && code <= 77) || code === 85 || code === 86) return "snow"
    if (code >= 95) return "storm"
    return "cloudy"
}

function describe(code) {
    switch (code) {
    case 0: return "Clear"
    case 1: return "Mostly Clear"
    case 2: return "Partly Cloudy"
    case 3: return "Cloudy"
    case 45: case 48: return "Foggy"
    case 51: case 53: return "Drizzle"
    case 55: return "Heavy Drizzle"
    case 56: case 57: return "Freezing Drizzle"
    case 61: return "Light Rain"
    case 63: return "Rain"
    case 65: return "Heavy Rain"
    case 66: case 67: return "Freezing Rain"
    case 71: return "Light Snow"
    case 73: return "Snow"
    case 75: return "Heavy Snow"
    case 77: return "Snow Grains"
    case 80: return "Showers"
    case 81: return "Rain Showers"
    case 82: return "Heavy Showers"
    case 85: case 86: return "Snow Showers"
    case 95: return "Thunderstorms"
    case 96: case 99: return "Hailstorms"
    }
    return "—"
}

// File name (without extension) of the icon in icons/.
function icon(code, isDay) {
    var k = kindOf(code)
    if (k === "clear") return isDay ? "sun" : "moon"
    if (k === "partly") return isDay ? "partly-day" : "partly-night"
    return k
}

// Background gradient [top, bottom], as on the iPhone: the sky the city has now.
function sky(code, isDay) {
    var k = kindOf(code)
    if (!isDay) {
        if (k === "clear" || k === "partly") return ["#0b1230", "#2c3b6b"]
        if (k === "storm") return ["#14151f", "#3a3d52"]
        if (k === "snow") return ["#2a3346", "#5b6780"]
        return ["#1b2430", "#3c4a5a"]
    }
    switch (k) {
    case "clear":   return ["#1f6fd1", "#6aaeea"]
    case "partly":  return ["#3a78c2", "#88b3dd"]
    case "cloudy":  return ["#5a6f82", "#97a8b7"]
    case "fog":     return ["#7f8790", "#b6bbc1"]
    case "drizzle":
    case "rain":    return ["#3d4c5e", "#6f8193"]
    case "sleet":
    case "snow":    return ["#7189a5", "#bccbd9"]
    case "storm":   return ["#262a3c", "#585e78"]
    }
    return ["#3a78c2", "#88b3dd"]
}

// ---- units ------------------------------------------------------------------

function temp(c, fahrenheit) {
    if (c === undefined || c === null) return "--"
    return Math.round(fahrenheit ? c * 9 / 5 + 32 : c)
}

function wind(kmh, fahrenheit) {
    return fahrenheit ? Math.round(kmh / 1.609) + " mph" : Math.round(kmh) + " km/h"
}

function compass(deg) {
    var d = ["N", "NE", "E", "SE", "S", "SW", "W", "NW"]
    return d[Math.round(deg / 45) % 8]
}

// Colour of a temperature on the 10-day range bars.
function tempColor(c) {
    if (c < -5) return "#7ab8ff"
    if (c < 3) return "#5fd3f0"
    if (c < 10) return "#6ee0b5"
    if (c < 17) return "#b8e35a"
    if (c < 23) return "#f5d443"
    if (c < 29) return "#f7a33a"
    return "#f2603a"
}

function uvLabel(uv) {
    if (uv < 3) return "Low"
    if (uv < 6) return "Moderate"
    if (uv < 8) return "High"
    if (uv < 11) return "Very High"
    return "Extreme"
}

// "2026-11-08T14:00" -> minutes since local midnight / hour / date parts.
function hhmm(iso) { return iso.substr(11, 5) }
function hour(iso) { return parseInt(iso.substr(11, 2), 10) }
function weekday(iso) {
    var d = new Date(Date.UTC(parseInt(iso.substr(0, 4), 10), parseInt(iso.substr(5, 2), 10) - 1,
                              parseInt(iso.substr(8, 2), 10)))
    return DAYS[d.getUTCDay()]
}

// Local time at the city right now, from its UTC offset.
function localTime(offsetSec) {
    var now = new Date()
    var t = new Date(now.getTime() + now.getTimezoneOffset() * 60000 + offsetSec * 1000)
    var h = t.getHours(), m = t.getMinutes()
    return (h < 10 ? "0" : "") + h + ":" + (m < 10 ? "0" : "") + m
}

// ---- Open-Meteo JSON -> view model ----------------------------------------------

function digest(j) {
    var c = j.current, h = j.hourly, d = j.daily
    var w = {
        offset: j.utc_offset_seconds,
        temp: c.temperature_2m, code: c.weather_code, isDay: c.is_day === 1,
        feels: c.apparent_temperature, humidity: c.relative_humidity_2m, dew: c.dew_point_2m,
        wind: c.wind_speed_10m, gusts: c.wind_gusts_10m, windDir: c.wind_direction_10m,
        pressure: c.pressure_msl, visibility: c.visibility, uv: c.uv_index,
        precip: c.precipitation,
        hi: d.temperature_2m_max[0], lo: d.temperature_2m_min[0],
        sunrise: hhmm(d.sunrise[0]), sunset: hhmm(d.sunset[0]),
        rainToday: d.precipitation_sum[0],
        updated: new Date().getTime(),
        hourly: [], daily: []
    }
    w.desc = describe(w.code)

    // Hourly: "Now" first, with sunrise/sunset slotted in like the iPhone does.
    var sr = d.sunrise[0], ss = d.sunset[0], sr2 = d.sunrise[1], ss2 = d.sunset[1]
    for (var i = 0; i < h.time.length && i < 25; i++) {
        var t = h.time[i]
        w.hourly.push({ label: i === 0 ? "Now" : t.substr(11, 2),
                        icon: icon(h.weather_code[i], h.is_day[i] === 1),
                        temp: i === 0 ? c.temperature_2m : h.temperature_2m[i],
                        pop: h.precipitation_probability[i] || 0 })
        var next = h.time[i + 1]
        if (!next) break
        var marks = [[sr, "sunrise", "Sunrise"], [ss, "sunset", "Sunset"],
                     [sr2, "sunrise", "Sunrise"], [ss2, "sunset", "Sunset"]]
        for (var k = 0; k < marks.length; k++) {
            if (marks[k][0] && marks[k][0] > t && marks[k][0] < next)
                w.hourly.push({ label: hhmm(marks[k][0]), icon: marks[k][1], temp: null,
                                text: marks[k][2], pop: 0 })
        }
    }

    var wlo = 999, whi = -999
    for (i = 0; i < d.time.length; i++) {
        wlo = Math.min(wlo, d.temperature_2m_min[i])
        whi = Math.max(whi, d.temperature_2m_max[i])
        w.daily.push({ day: i === 0 ? "Today" : weekday(d.time[i]),
                       icon: icon(d.weather_code[i], true),
                       lo: d.temperature_2m_min[i], hi: d.temperature_2m_max[i],
                       pop: d.precipitation_probability_max[i] || 0 })
    }
    w.weekLo = wlo
    w.weekHi = whi
    w.uvMax = d.uv_index_max[0]
    w.summary = summary(w, j)
    return w
}

// The one-line forecast above the hourly strip.
function summary(w, j) {
    var h = j.hourly
    var now = kindOf(w.code)
    for (var i = 1; i < h.time.length && i < 13; i++) {
        var k = kindOf(h.weather_code[i])
        if (k !== now && (k === "rain" || k === "snow" || k === "storm" || k === "drizzle" || k === "clear")) {
            var what = k === "clear" ? (h.is_day[i] ? "Sunny" : "Clear") : describe(h.weather_code[i])
            return what + " conditions expected around " + h.time[i].substr(11, 5) + "."
        }
    }
    if (w.gusts > 40) return "Wind gusts are up to " + Math.round(w.gusts) + " km/h."
    return describe(w.code) + " conditions will continue for the rest of the day."
}

function search(text, ok, fail) {
    get(GEO + "?count=10&language=en&format=json&name=" + encodeURIComponent(text), function(j) {
        var out = []
        var r = j.results || []
        for (var i = 0; i < r.length; i++) {
            var sub = [r[i].admin1, r[i].country].filter(function(s) { return s }).join(", ")
            out.push({ name: r[i].name, sub: sub, lat: r[i].latitude, lon: r[i].longitude })
        }
        ok(out)
    }, fail)
}

// Town name for "My Location" (BigDataCloud's free client endpoint, plain HTTP).
function reverse(lat, lon, ok) {
    get("http://api.bigdatacloud.net/data/reverse-geocode-client?localityLanguage=en&latitude="
        + lat.toFixed(4) + "&longitude=" + lon.toFixed(4), function(j) {
        ok(j.city || j.locality || j.principalSubdivision || "My Location")
    }, function() {})
}
