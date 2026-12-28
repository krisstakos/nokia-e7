import QtQuick 1.1

Image {
    property string name
    property real size: 22
    source: name ? "../icons/" + name + ".svg" : ""
    width: size; height: size
    sourceSize.width: size; sourceSize.height: size
    smooth: true
}
