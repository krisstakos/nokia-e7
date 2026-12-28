import QtQuick 1.1
import com.nokia.symbian 1.1

PageStackWindow {
    showStatusBar: true
    showToolBar: true

    initialPage: Page {
        tools: ToolBarLayout {
            ToolButton { iconSource: "toolbar-back"; onClicked: Qt.quit() }
        }
        Column {
            anchors.centerIn: parent
            spacing: 16
            Label { text: "Accelerometer"; font.bold: true }
            Label { text: "x " + sensors.x.toFixed(2) + "  y " + sensors.y.toFixed(2) + "  z " + sensors.z.toFixed(2) }
            Label { text: "GPS"; font.bold: true }
            Label { text: sensors.position }
        }
    }
}
