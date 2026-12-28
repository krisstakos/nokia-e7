import QtQuick 1.1

// Translucent rounded panel with a small caps header, like the iPhone's
// "material" cards over the sky gradient.
Item {
    id: card
    property string title
    property string icon
    property int pad: 12
    default property alias content: body.children
    property alias bodyHeight: body.height
    height: header.height + body.height + pad

    Rectangle {
        anchors.fill: parent
        radius: 14
        color: "#26000830"
        border.color: "#1affffff"
    }
    Row {
        id: header
        x: card.pad; y: 0
        height: card.title ? 30 : card.pad
        spacing: 5
        visible: card.title !== ""
        Image {
            visible: card.icon !== ""
            source: card.icon ? "../icons/" + card.icon + ".svg" : ""
            width: 12; height: 12; sourceSize.width: 12; sourceSize.height: 12
            opacity: 0.6
            anchors.verticalCenter: parent.verticalCenter
        }
        Text {
            text: card.title.toUpperCase()
            color: "#99ffffff"
            font.pixelSize: 12; font.weight: Font.DemiBold
            anchors.verticalCenter: parent.verticalCenter
        }
    }
    Rectangle {  // hairline under the header
        visible: card.title !== ""
        x: card.pad; y: header.height - 1
        width: card.width - 2 * card.pad; height: 1
        color: "#26ffffff"
    }
    Item {
        id: body
        x: card.pad; y: header.height
        width: card.width - 2 * card.pad
    }
}
