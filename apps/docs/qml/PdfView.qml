import QtQuick 1.1
import "T.js" as T

Rectangle {
    id: pv
    color: "#23262f"
    property int docId: 0
    property string path
    property string name
    property int pages: 0
    property real zoom: 1
    property variant pageOffsets: [0]
    property real minAspect: 1
    property variant sharp: ({ page: -1, width: 0 })
    property bool reading: false
    property int readingSize: 17
    property int current: pages ? (reading ? Math.max(0, textList.indexAt(10, textList.contentY + 60)) : pageAt(pan.contentY + Math.min(60, pan.height / 2))) + 1 : 0
    property string query
    property variant hits: []
    signal back

    function open(p, entryName, page, find) {
        close()
        path = p; name = entryName
        docId = docs.openPdf(p)
        if (!docId) return false
        var aspects = docs.pdfAspects(docId), offsets = [0], shortest = 1
        for (var i = 0; i < aspects.length; ++i) {
            offsets.push(offsets[i] + aspects[i])
            shortest = Math.min(shortest, aspects[i])
        }
        minAspect = shortest
        pageOffsets = offsets
        pages = aspects.length
        zoom = 1; reading = false
        query = ""; hits = []; searchBar.visible = false
        pan.contentX = 0
        goPage(page)
        if (find) { searchBar.visible = true; searchInput.text = find; runSearch() }
        return true
    }
    function close() {
        sharpen.stop()
        sharp = ({ page: -1, width: 0 })
        pages = 0
        if (docId) docs.closePdf(docId)
        docId = 0
        pageOffsets = [0]
    }
    function pageTop(index) { return 10 + pageOffsets[index] * pan.pageWidth + index * 10 }
    function pageAt(y) {
        var low = 0, high = pages
        while (low + 1 < high) {
            var middle = Math.floor((low + high) / 2)
            if (pageTop(middle) <= y) low = middle
            else high = middle
        }
        return low
    }
    function goPage(p) {
        var index = Math.max(0, Math.min(pages - 1, p))
        if (reading) textList.positionViewAtIndex(index, ListView.Beginning)
        else pan.contentY = Math.max(0, Math.min(pan.contentHeight - pan.height, pageTop(index) - 10))
    }
    function zoomAt(z, x, y) {
        if (!pages) return
        var page = pageAt(pan.contentY + y)
        var scale = z / zoom
        var pageY = pan.contentY + y - pageTop(page)
        var pageX = pan.contentX + x - 10
        zoom = z
        pan.contentX = Math.max(0, Math.min(pan.contentWidth - pan.width, 10 + pageX * scale - x))
        pan.contentY = Math.max(0, Math.min(pan.contentHeight - pan.height, pageTop(page) + pageY * scale - y))
    }
    function queueSharpen() {
        if (docId && !reading && zoom > 1 && !pan.moving && !pagePinch.pinching) sharpen.restart()
        else sharpen.stop()
    }
    onCurrentChanged: queueSharpen()
    Timer {
        id: sharpen
        interval: 260
        onTriggered: {
            pv.sharp = { page: pv.current - 1, width: Math.min(960, Math.round(pan.pageWidth)) }
        }
    }
    function runSearch() {
        query = searchInput.text
        hits = docs.pdfSearch(docId, query)
        if (hits.length) goPage(hits[0].page)
    }

    TopBar {
        id: bar
        z: 2
        title: pv.name
        subtitle: pv.pages + (pv.pages === 1 ? " page" : " pages") + "  ·  PDF"
        onBack: pv.back()
        IconButton { icon: "search"; active: searchBar.visible
                     onClicked: { searchBar.visible = !searchBar.visible; if (searchBar.visible) searchInput.forceActiveFocus() } }
        IconButton { icon: "reading"; active: pv.reading
                     onClicked: { var p = pv.current - 1; pv.reading = !pv.reading; pv.goPage(p) } }
    }

    // ---- search ------------------------------------------------------------------
    Rectangle {
        id: searchBar
        z: 2
        visible: false
        anchors.top: bar.bottom
        width: parent.width; height: visible ? 56 : 0
        color: T.surface
        Rectangle {
            anchors { left: parent.left; right: count.left; margins: 10; verticalCenter: parent.verticalCenter }
            height: 38; radius: 19; color: T.bg
            TextInput { id: searchInput; anchors { fill: parent; leftMargin: 16; rightMargin: 12; topMargin: 9 }
                        color: T.text; font.pixelSize: 16; onAccepted: pv.runSearch() }
            Text { visible: searchInput.text === ""; x: 16; anchors.verticalCenter: parent.verticalCenter
                   text: "Find in document"; color: T.sub; font.pixelSize: 16 }
        }
        Text { id: count; anchors { right: closeS.left; verticalCenter: parent.verticalCenter }
               color: T.sub; font.pixelSize: 13
               text: pv.query === "" ? "" : pv.hits.length ? pv.hits.length + (pv.hits.length === 1 ? " page" : " pages") : "No match" }
        IconButton { id: closeS; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter; icon: "close"
                     onClicked: { searchBar.visible = false; pv.query = ""; pv.hits = []; searchInput.closeSoftwareInputPanel() } }
    }
    // Pages with matches
    Flickable {
        id: hitStrip
        z: 2
        anchors.top: searchBar.bottom
        width: parent.width; height: visible ? 44 : 0
        visible: searchBar.visible && pv.hits.length > 0
        contentWidth: hitRow.width + 20; clip: true
        flickableDirection: Flickable.HorizontalFlick
        Rectangle { width: Math.max(pv.width, hitStrip.contentWidth); height: parent.height; color: T.surface }
        Row {
            id: hitRow; x: 10; y: 4; spacing: 6
            Repeater {
                model: pv.hits
                Chip { height: 34; text: "p. " + (modelData.page + 1) + (modelData.count > 1 ? "  ×" + modelData.count : "")
                       selected: pv.current - 1 === modelData.page; onClicked: pv.goPage(modelData.page) }
            }
        }
    }

    // ---- pages -------------------------------------------------------------------
    PinchArea {
        id: pagePinch
        visible: !pv.reading
        anchors { top: hitStrip.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        property real startZoom
        property bool pinching: false
        onPinchStarted: {
            pinching = true
            startZoom = pv.zoom
            sharpen.stop()
        }
        onPinchUpdated: pv.zoomAt(Math.max(1, Math.min(4, startZoom * pinch.scale)), pinch.center.x, pinch.center.y)
        onPinchFinished: {
            pinching = false
            pan.returnToBounds()
            pv.queueSharpen()
        }

        Flickable {
            id: pan
            anchors.fill: parent
            clip: true
            interactive: !pagePinch.pinching
            property real pageWidth: Math.max(1, width - 20) * pv.zoom
            property int previewWidth: Math.max(16, Math.round(width - 20))
            property int firstPage: pv.pageAt(contentY)
            property int slots: Math.min(pv.pages, Math.ceil(height / (previewWidth * pv.minAspect + 10)) + 2)
            contentWidth: pageWidth + 20
            contentHeight: pv.pageTop(pv.pages)
            flickableDirection: Flickable.HorizontalAndVerticalFlick
            boundsBehavior: Flickable.StopAtBounds
            onMovingChanged: pv.queueSharpen()
            onWidthChanged: pv.queueSharpen()

            Repeater {
                model: pan.slots
                Item {
                    id: pageItem
                    property int page: pan.firstPage + (index - pan.firstPage % pan.slots + pan.slots) % pan.slots
                    property bool validPage: page < pv.pages
                    visible: validPage && y + height > pan.contentY && y < pan.contentY + pan.height
                    x: 10
                    y: validPage ? pv.pageTop(page) : 0
                    width: pan.pageWidth
                    height: validPage ? pv.pageTop(page + 1) - y - 10 : 0
                    Rectangle { anchors.fill: parent; color: "white" }
                    Image {
                        id: preview
                        anchors.fill: parent
                        asynchronous: pdfAsync
                        cache: false
                        smooth: true
                        source: pv.docId && !pv.reading && pageItem.visible ?
                                    "image://pdf/" + pv.docId + "/" + pageItem.page + "/" + pan.previewWidth : ""
                    }
                    Image {
                        anchors.fill: parent
                        asynchronous: pdfAsync
                        cache: false
                        smooth: true
                        visible: status === Image.Ready
                        source: pv.docId && !pv.reading && pv.zoom > 1 && pageItem.visible &&
                                pv.sharp.page === pageItem.page && pv.sharp.width > pan.previewWidth ?
                                    "image://pdf/" + pv.docId + "/" + pageItem.page + "/" + pv.sharp.width : ""
                    }
                    Spinner { anchors.centerIn: parent; visible: preview.status === Image.Loading; opacity: 0.5 }
                }
            }

            MouseArea {
                width: pan.contentWidth
                height: pan.contentHeight
                onDoubleClicked: {
                    pv.zoomAt(pv.zoom > 1.2 ? 1 : 2, mouse.x - pan.contentX, mouse.y - pan.contentY)
                    pv.queueSharpen()
                }
            }
        }
    }

    // ---- reading mode: reflowed text -----------------------------------------------
    ListView {
        id: textList
        visible: pv.reading
        anchors { top: hitStrip.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        model: pv.reading ? pv.pages : 0
        delegate: Rectangle {
            width: textList.width; height: txt.height + 56
            color: T.paper
            Text { x: 22; y: 10; text: "Page " + (index + 1); color: "#9a9ca3"; font.pixelSize: 12 }
            Text {
                id: txt
                x: 22; y: 32; width: parent.width - 44
                wrapMode: Text.WordWrap
                textFormat: Text.RichText
                color: T.ink
                font.pixelSize: pv.readingSize
                text: { var h = docs.pdfHtml(pv.docId, index); return h ? h : "<p style='color:#999'><i>No text on this page</i></p>" }
            }
            Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: "#e2e0da" }
        }
    }
    Row {
        visible: pv.reading
        anchors { right: parent.right; bottom: parent.bottom; margins: 16 }
        spacing: 8
        Repeater {
            model: [["A−", -2], ["A+", 2]]
            Rectangle {
                width: 46; height: 46; radius: 23; color: "#e6303542"
                Text { anchors.centerIn: parent; text: modelData[0]; color: T.text; font.pixelSize: 17; font.bold: true }
                MouseArea { anchors.fill: parent; onClicked: pv.readingSize = Math.max(13, Math.min(28, pv.readingSize + modelData[1])) }
            }
        }
    }

    // Page pill
    Rectangle {
        anchors { horizontalCenter: parent.horizontalCenter; bottom: parent.bottom; bottomMargin: 18 }
        width: pill.paintedWidth + 28; height: 32; radius: 16; color: "#e6181b22"
        opacity: pan.moving || textList.moving || hideTimer.running ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 300 } }
        Text { id: pill; anchors.centerIn: parent; color: T.text; font.pixelSize: 14
               text: pv.current + " / " + pv.pages + (pv.zoom > 1.05 && !pv.reading ? "   ·   " + Math.round(pv.zoom * 100) + "%" : "") }
        Timer { id: hideTimer; interval: 1500 }
        Connections { target: pv; onCurrentChanged: hideTimer.restart(); onZoomChanged: hideTimer.restart() }
    }
}
