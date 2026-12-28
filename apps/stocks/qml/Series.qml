import QtQuick 1.1

// The values for one symbol and range: daily closes from History, plus today's
// live price when the quote is newer than the last daily bar.
QtObject {
    property string symbol
    property variant quote
    property int days: 23        // trading days, 0 = all, -1 = year to date
    property int maxPoints: 240
    property variant values: compute(history.revision, symbol, quote, days)
    property variant dates: computeDates(history.revision, symbol, quote, days)
    property bool loaded: history.revision >= 0 && history.has(symbol)

    function span() { return days === -1 ? history.daysThisYear(symbol) : days }
    function live() { return quote && quote.price > 0 && quote.date > history.lastDate(symbol) }
    function compute() {
        if (!symbol || !history.has(symbol)) return quote && quote.prevClose ? [quote.prevClose, quote.price] : []
        var v = history.closes(symbol, span(), maxPoints)
        if (live()) v.push(quote.price)
        return v
    }
    function computeDates() {
        if (!symbol || !history.has(symbol)) return []
        var d = history.dates(symbol, span(), maxPoints)
        if (live()) d.push(quote.date)
        return d
    }
}
