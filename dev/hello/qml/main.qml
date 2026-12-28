import QtQuick 1.1
import com.nokia.symbian 1.1

PageStackWindow {
    id: window
    showStatusBar: true
    showToolBar: true

    initialPage: Page {
        tools: ToolBarLayout {
            ToolButton { iconSource: "toolbar-back"; onClicked: Qt.quit() }
        }
        Column {
            anchors.centerIn: parent
            spacing: 20
            Label { text: "Hello, Nokia E7!"; font.pixelSize: 32 }
            Button {
                text: "Tap me"
                property int taps: 0
                onClicked: { taps++; text = "Tapped " + taps + "x" }
            }
        }
    }
}
