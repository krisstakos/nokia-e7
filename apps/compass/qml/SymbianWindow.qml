import QtQuick 1.1
import com.nokia.symbian 1.1

Window {
    id: window
    Binding {
        target: screen
        property: "allowedOrientations"
        value: Screen.Portrait | Screen.Landscape
    }

    Loader {
        anchors.fill: parent
        source: "main.qml"
    }

    Binding {
        target: hub
        property: "screenRotation"
        // The E7's earpiece sits on the left in its normal landscape mode.
        value: window.width > window.height ? 3 : 0
    }
}
