import QtQuick 1.1
import "weather.js" as W

// One city: its sky, the big temperature and the scrolling cards.
// Portrait: everything in one column, the hero shrinks into a sticky header.
// Landscape: hero pinned on the left, cards scroll on the right.
Item {
    id: v
    property variant w          // digest() result, or undefined before the first load
    property string name
    property bool isLocation: false
    property bool fahrenheit: false
    property bool landscape: width > height
    property bool loading: false
    property string error
    property int bottomInset: 44   // room for the page-dots bar
    signal refresh

    function t(c) { return W.temp(c, fahrenheit) + "°" }

    Sky { anchors.fill: parent; code: v.w ? v.w.code : 2; isDay: v.w ? v.w.isDay : true }

    // ---- hero (shared by both layouts) -------------------------------------
    Component {
        id: heroComponent
        Column {
            property real fade: 1
            spacing: 0
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: v.isLocation
                text: "MY LOCATION"
                color: "white"; font.pixelSize: 12; font.weight: Font.DemiBold
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: v.name
                color: "white"; font.pixelSize: 30
                style: Text.Raised; styleColor: "#22000000"
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: v.w ? " " + v.t(v.w.temp) : "--"
                color: "white"; font.pixelSize: 88; font.weight: Font.Light
                opacity: parent.fade
                style: Text.Raised; styleColor: "#18000000"
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: v.w ? v.w.desc : (v.error ? v.error : "Loading…")
                color: "#e6ffffff"; font.pixelSize: 19
                opacity: parent.fade
            }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: v.w ? "H:" + v.t(v.w.hi) + "   L:" + v.t(v.w.lo) : ""
                color: "white"; font.pixelSize: 18
                opacity: parent.fade
            }
            Item { width: 1; height: 8 }
            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                spacing: 6
                opacity: parent.fade * 0.75
                Spinner { running: v.loading; width: 14; height: 14; anchors.verticalCenter: parent.verticalCenter }
                Text {
                    text: v.loading ? "Updating…"
                        : v.error && v.w ? v.error + " · tap to retry"
                        : v.w ? "Updated " + Qt.formatTime(new Date(v.w.updated), "hh:mm") : ""
                    color: "white"; font.pixelSize: 12
                    MouseArea { anchors.fill: parent; anchors.margins: -10; onClicked: v.refresh() }
                }
            }
        }
    }

    // ---- the scrolling cards (shared by both layouts) -------------------------
    Component {
        id: cardsComponent
        Column {
            spacing: 10
            HourlyCard { width: parent.width; w: v.w; fahrenheit: v.fahrenheit }
            DailyCard { width: parent.width; w: v.w; fahrenheit: v.fahrenheit }
            Tiles { width: parent.width; w: v.w; fahrenheit: v.fahrenheit }
            Text {
                width: parent.width
                horizontalAlignment: Text.AlignHCenter
                text: "Weather data by Open-Meteo.com"
                color: "#80ffffff"; font.pixelSize: 11
            }
        }
    }

    // ---- portrait ------------------------------------------------------------
    Flickable {
        id: pFlick
        visible: !v.landscape
        anchors.fill: parent
        anchors.bottomMargin: v.bottomInset
        contentWidth: width
        contentHeight: pCol.height + 16
        clip: true
        boundsBehavior: Flickable.DragOverBounds
        flickableDirection: Flickable.VerticalFlick
        // Pull down past the top to refresh.
        onMovementEnded: if (contentY < -70) v.refresh()

        Column {
            id: pCol
            width: parent.width
            Item {
                width: parent.width; height: 270
                Loader {
                    id: pHero
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: 36 + Math.max(0, pFlick.contentY) * 0.5
                    sourceComponent: v.landscape ? undefined : heroComponent
                    Binding { target: pHero.item; property: "fade"; value: Math.max(0, 1 - Math.max(0, pFlick.contentY) / 110) }
                }
            }
            Loader {
                x: 14; width: parent.width - 28
                sourceComponent: v.landscape ? undefined : cardsComponent
                onLoaded: item.width = width
            }
        }
    }
    // Sticky compact header once the hero has scrolled away (iPhone style).
    Item {
        visible: !v.landscape && opacity > 0
        width: parent.width; height: 78
        opacity: Math.max(0, Math.min(1, (pFlick.contentY - 120) / 40))
        Sky { anchors.fill: parent; code: v.w ? v.w.code : 2; isDay: v.w ? v.w.isDay : true
              colors: [W.sky(code, isDay)[0], W.sky(code, isDay)[0]] }
        Column {
            anchors.centerIn: parent
            Text { anchors.horizontalCenter: parent.horizontalCenter; text: v.name; color: "white"; font.pixelSize: 26 }
            Text {
                anchors.horizontalCenter: parent.horizontalCenter
                text: v.w ? v.t(v.w.temp) + " | " + v.w.desc : ""
                color: "#e6ffffff"; font.pixelSize: 15
            }
        }
        MouseArea { anchors.fill: parent; onClicked: pFlick.contentY = 0 }
    }

    // ---- landscape -------------------------------------------------------------
    Item {
        id: lHeroPane
        visible: v.landscape
        width: 236; height: parent.height - v.bottomInset
        Loader {
            anchors.centerIn: parent
            sourceComponent: v.landscape ? heroComponent : undefined
        }
    }
    Flickable {
        id: lFlick
        visible: v.landscape
        x: lHeroPane.width; y: 0
        width: parent.width - x - 10; height: parent.height - v.bottomInset
        contentWidth: width
        contentHeight: lCol.height + 22
        clip: true
        flickableDirection: Flickable.VerticalFlick
        onMovementEnded: if (contentY < -70) v.refresh()
        Loader {
            id: lCol
            y: 12; width: parent.width
            sourceComponent: v.landscape ? cardsComponent : undefined
            onLoaded: item.width = width
        }
    }
}
