import QtQuick 1.1
import com.nokia.symbian 1.1
import "weather.js" as W

// "Weather" list: every saved city as a sky-coloured card, search to add,
// edit to delete / pick the widget city, °C/°F, and the widget preview.
Rectangle {
    id: page
    color: "black"
    property variant cities          // the ListModel from main.qml
    property bool fahrenheit
    property int widgetIndex
    property bool useLocation
    property bool landscape: width > height
    property bool editing: false
    property bool searching: false
    property variant results: []
    property bool searchBusy: false
    property string searchError
    property variant widgetW
    property string widgetName
    property bool widgetIsLocation
    signal openCity(int index)
    signal addCity(variant city)
    signal removeCity(int index)
    signal setWidgetCity(int index)
    signal toggleUnits
    signal toggleLocation
    signal hideApp
    signal quitApp

    function startSearch() { searching = true; editing = false; field.text = ""; results = []; field.forceActiveFocus(); field.openSoftwareInputPanel() }
    function stopSearch() { searching = false; field.text = ""; field.closeSoftwareInputPanel(); page.forceActiveFocus() }

    Timer {   // search as you type, debounced
        id: debounce; interval: 450
        onTriggered: {
            var q = field.text.replace(/^\s+|\s+$/g, "")
            if (q.length < 2) { page.results = []; return }
            page.searchBusy = true; page.searchError = ""
            W.search(q, function(r) { page.searchBusy = false; page.results = r
                                       if (!r.length) page.searchError = "No results" },
                        function(e) { page.searchBusy = false; page.searchError = e })
        }
    }

    // ---- header: title, search field --------------------------------------------
    Item {
        id: header
        width: parent.width
        height: page.searching ? 58 : (page.landscape ? 96 : 110)
        Behavior on height { NumberAnimation { duration: 200 } }
        Text {
            x: 16; y: page.landscape ? 4 : 12
            visible: !page.searching
            text: "Weather"
            color: "white"; font.pixelSize: 32; font.weight: Font.Bold
        }
        Row {
            anchors.right: parent.right; anchors.rightMargin: 6
            y: page.landscape ? 2 : 8
            visible: !page.searching
            spacing: 2
            Rectangle {   // °C | °F segmented toggle
                width: 76; height: 30; radius: 15; color: "#2c2c2e"
                anchors.verticalCenter: parent.verticalCenter
                Rectangle { x: page.fahrenheit ? 38 : 2; y: 2; width: 36; height: 26; radius: 13; color: "#636366"
                            Behavior on x { NumberAnimation { duration: 150 } } }
                Text { x: 2; width: 36; height: 30; text: "°C"; color: "white"; font.pixelSize: 14
                       horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                Text { x: 38; width: 36; height: 30; text: "°F"; color: "white"; font.pixelSize: 14
                       horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                MouseArea { anchors.fill: parent; onClicked: page.toggleUnits() }
            }
            Item {
                width: 64; height: 44
                Text { anchors.centerIn: parent; text: page.editing ? "Done" : "Edit"
                       color: "#5aa9ff"; font.pixelSize: 17; font.weight: page.editing ? Font.Bold : Font.Normal }
                MouseArea { anchors.fill: parent; onClicked: page.editing = !page.editing }
            }
        }
        // Search field: a fake one until tapped, then the native TextField (proper VKB).
        Rectangle {
            id: searchBox
            x: 14; width: parent.width - 28 - (page.searching ? 76 : 0)
            y: page.searching ? 10 : header.height - 48
            height: 38; radius: 10
            color: "#1c1c1e"
            Image { x: 10; anchors.verticalCenter: parent.verticalCenter; source: "../icons/search.svg"
                    width: 16; height: 16; sourceSize.width: 16; sourceSize.height: 16; opacity: 0.55 }
            Text {
                x: 34; anchors.verticalCenter: parent.verticalCenter
                visible: !page.searching
                text: "Search for a city"; color: "#8e8e93"; font.pixelSize: 16
            }
            TextField {
                id: field
                visible: page.searching
                x: 30; width: parent.width - 34
                anchors.verticalCenter: parent.verticalCenter
                placeholderText: "Search for a city"
                inputMethodHints: Qt.ImhNoPredictiveText
                onTextChanged: debounce.restart()
            }
            MouseArea { anchors.fill: parent; enabled: !page.searching; onClicked: page.startSearch() }
        }
        Item {
            visible: page.searching
            anchors.right: parent.right
            y: 10; width: 80; height: 38
            Text { anchors.centerIn: parent; text: "Cancel"; color: "#5aa9ff"; font.pixelSize: 17 }
            MouseArea { anchors.fill: parent; onClicked: page.stopSearch() }
        }
    }

    // ---- the saved cities ------------------------------------------------------
    Flickable {
        id: list
        visible: !page.searching
        anchors { top: header.bottom; topMargin: 6; left: parent.left; right: parent.right; bottom: parent.bottom }
        contentHeight: listCol.height + 20
        clip: true
        flickableDirection: Flickable.VerticalFlick
        Column {
            id: listCol
            x: 14; width: parent.width - 28
            spacing: 10

            // Landscape: two cards per row.
            Grid {
                id: grid
                width: parent.width
                columns: page.landscape ? 2 : 1
                spacing: 10
                Repeater {
                    model: page.cities
                    delegate: Item {
                        id: row
                        width: (grid.width - (grid.columns - 1) * grid.spacing) / grid.columns
                        height: 104
                        property variant w: model.json ? JSON.parse(model.json) : undefined
                        function t(c) { return W.temp(c, page.fahrenheit) + "°" }
                        Rectangle {
                            id: cardBg
                            x: page.editing ? 44 : 0
                            Behavior on x { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
                            width: parent.width - x; height: parent.height
                            radius: 16
                            property variant c: W.sky(row.w ? row.w.code : 2, row.w ? row.w.isDay : true)
                            gradient: Gradient {
                                GradientStop { position: 0; color: cardBg.c[0] }
                                GradientStop { position: 1; color: cardBg.c[1] }
                            }
                            Rectangle { anchors.fill: parent; radius: 16; color: "white"; opacity: ma.pressed ? 0.15 : 0
                                        Behavior on opacity { NumberAnimation { duration: 120 } } }
                            Column {
                                x: 14; y: 10
                                width: parent.width - 120
                                Text { text: model.isLocation ? "My Location" : model.name; color: "white"
                                       font.pixelSize: 22; font.weight: Font.Bold; width: parent.width; elide: Text.ElideRight }
                                Text { text: model.isLocation ? model.name : (row.w ? W.localTime(row.w.offset) : model.sub)
                                       color: "white"; font.pixelSize: 13; width: parent.width; elide: Text.ElideRight }
                            }
                            Text {
                                x: 14; anchors.bottom: parent.bottom; anchors.bottomMargin: 10
                                width: parent.width - 120; elide: Text.ElideRight
                                text: row.w ? row.w.desc : (model.loading ? "Loading…" : model.error)
                                color: "white"; font.pixelSize: 13
                            }
                            Text {
                                anchors.right: parent.right; anchors.rightMargin: 14; y: 0
                                text: row.w ? row.t(row.w.temp) : "--"
                                color: "white"; font.pixelSize: 46; font.weight: Font.Light
                            }
                            Text {
                                anchors.right: parent.right; anchors.rightMargin: 14
                                anchors.bottom: parent.bottom; anchors.bottomMargin: 10
                                text: row.w ? "H:" + row.t(row.w.hi) + "  L:" + row.t(row.w.lo) : ""
                                color: "white"; font.pixelSize: 13
                            }
                            // Widget city marker.
                            Rectangle {
                                visible: index === page.widgetIndex
                                anchors.right: parent.right; anchors.rightMargin: 96; y: 10
                                width: 22; height: 22; radius: 6; color: "#33ffffff"
                                Image { anchors.centerIn: parent; source: "../icons/widget.svg"
                                        width: 13; height: 13; sourceSize.width: 13; sourceSize.height: 13 }
                            }
                            MouseArea {
                                id: ma; anchors.fill: parent
                                onClicked: page.editing ? page.setWidgetCity(index) : page.openCity(index)
                            }
                        }
                        // Edit mode: red delete button (not for My Location: use the toggle).
                        Rectangle {
                            // Pops in with the cards sliding over.
                            visible: opacity > 0 && !model.isLocation
                            opacity: page.editing ? 1 : 0
                            scale: page.editing ? 1 : 0.5
                            Behavior on opacity { NumberAnimation { duration: 180 } }
                            Behavior on scale { NumberAnimation { duration: 180; easing.type: Easing.OutCubic } }
                            x: 4; anchors.verticalCenter: parent.verticalCenter
                            width: 30; height: 30; radius: 15; color: "#ff3b30"
                            Rectangle { anchors.centerIn: parent; width: 14; height: 3; radius: 1.5; color: "white" }
                            MouseArea { anchors.fill: parent; anchors.margins: -8; onClicked: page.removeCity(index) }
                        }
                    }
                }
            }

            Text {
                visible: page.editing
                width: parent.width
                text: "Tap a city to show it on the home screen widget."
                color: "#8e8e93"; font.pixelSize: 13; wrapMode: Text.WordWrap
            }

            // ---- widget preview --------------------------------------------------
            Item { width: 1; height: 6 }
            Text { text: "HOME SCREEN WIDGET"; color: "#8e8e93"; font.pixelSize: 12; font.weight: Font.DemiBold }
            Rectangle {
                width: parent.width; height: 110; radius: 14
                color: "#1c1c1e"
                // Mock home-screen wallpaper behind the tile.
                Rectangle {
                    anchors.fill: parent; anchors.margins: 1; radius: 13
                    gradient: Gradient { GradientStop { position: 0; color: "#2b3a55" } GradientStop { position: 1; color: "#141b29" } }
                }
                WidgetTile {
                    id: preview
                    anchors.centerIn: parent
                    w: page.widgetW
                    name: page.widgetName
                    isLocation: page.widgetIsLocation
                    fahrenheit: page.fahrenheit
                }
            }
            Text {
                width: parent.width
                text: !symbianBuild ? "Home-screen widget preview."
                    : "Add Weather Tile to your home screen. It shows the forecast saved by Weather."
                color: "#8e8e93"; font.pixelSize: 12; wrapMode: Text.WordWrap
            }

            // ---- settings rows ------------------------------------------------------
            Item { width: 1; height: 6 }
            Rectangle {
                width: parent.width; height: 48; radius: 12; color: "#1c1c1e"
                Image { x: 14; anchors.verticalCenter: parent.verticalCenter; source: "../icons/location.svg"
                        width: 16; height: 16; sourceSize.width: 16; sourceSize.height: 16 }
                Text { x: 42; anchors.verticalCenter: parent.verticalCenter; text: "Use My Location"; color: "white"; font.pixelSize: 16 }
                Rectangle {   // iOS switch
                    anchors.right: parent.right; anchors.rightMargin: 12; anchors.verticalCenter: parent.verticalCenter
                    width: 50; height: 30; radius: 15
                    color: page.useLocation ? "#34c759" : "#3a3a3c"
                    Rectangle { x: page.useLocation ? 22 : 2; y: 2; width: 26; height: 26; radius: 13; color: "white"
                                Behavior on x { NumberAnimation { duration: 150 } } }
                }
                MouseArea { anchors.fill: parent; onClicked: page.toggleLocation() }
            }
            Row {
                width: parent.width
                spacing: 10
                Rectangle {
                    width: (parent.width - 10) / 2; height: 44; radius: 12; color: hideMa.pressed ? "#2c2c2e" : "#1c1c1e"
                    Text { anchors.centerIn: parent; text: "Hide"; color: "#5aa9ff"; font.pixelSize: 16 }
                    MouseArea { id: hideMa; anchors.fill: parent; onClicked: page.hideApp() }
                }
                Rectangle {
                    width: (parent.width - 10) / 2; height: 44; radius: 12; color: exitMa.pressed ? "#2c2c2e" : "#1c1c1e"
                    Text { anchors.centerIn: parent; text: "Exit"; color: "#ff453a"; font.pixelSize: 16 }
                    MouseArea { id: exitMa; anchors.fill: parent; onClicked: page.quitApp() }
                }
            }
        }
    }

    // ---- search results ---------------------------------------------------------
    ListView {
        id: resultList
        visible: page.searching
        anchors { top: header.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        model: page.results
        delegate: Item {
            width: resultList.width; height: 48
            Rectangle { anchors.fill: parent; color: "#2c2c2e"; visible: rma.pressed }
            Text {
                x: 18; anchors.verticalCenter: parent.verticalCenter
                width: parent.width - 36; elide: Text.ElideRight
                text: modelData.name + "<font color='#8e8e93'>, " + modelData.sub + "</font>"
                textFormat: Text.RichText
                color: "white"; font.pixelSize: 17
            }
            Rectangle { x: 18; anchors.bottom: parent.bottom; width: parent.width - 18; height: 1; color: "#2c2c2e" }
            MouseArea { id: rma; anchors.fill: parent; onClicked: { page.addCity(modelData); page.stopSearch() } }
        }
        header: Item {
            width: resultList.width; height: (page.searchBusy || page.searchError) ? 44 : 0
            Row {
                x: 18; anchors.verticalCenter: parent.verticalCenter; spacing: 8
                visible: parent.height > 0
                Spinner { running: page.searchBusy; width: 16; height: 16 }
                Text { text: page.searchBusy ? "Searching…" : page.searchError; color: "#8e8e93"; font.pixelSize: 15 }
            }
        }
    }
}
