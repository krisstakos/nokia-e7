import QtQuick 1.1
import "T.js" as T

Rectangle {
    id: workbook
    color: T.bg
    property string name
    property string path
    property bool editing: false
    property bool modified: false
    property variant pending: ({})
    property variant sheets: []
    property variant sheetData: ({})
    property int selected: 0
    property int cellWidth: 134
    property int rowHeight: 44
    property variant sheetRows: sheetData.rows || []
    signal back
    signal saved(string path)

    function open(path, title) {
        sheets = docs.openWorkbook(path)
        if (!sheets.length) return false
        name = title
        workbook.path = path
        editing = false
        pending = ({})
        modified = false
        selectSheet(0)
        return true
    }
    function selectSheet(index) {
        selected = index
        sheetData = docs.worksheet(index)
        rows.contentX = 0
        rows.contentY = 0
    }
    function close() {
        sheetData = ({})
        sheets = []
        pending = ({})
        modified = false
        editing = false
        docs.closeWorkbook()
    }
    function cellValue(cell) {
        var changes = pending[String(selected)]
        return changes && changes[cell.ref] !== undefined ? changes[cell.ref] : cell.text
    }
    function editCell(cell) {
        cellEditor.ref = cell.ref
        cellEditor.title = "Edit " + cell.ref
        cellEditor.text = cellValue(cell)
        cellEditor.open = true
    }
    function applyEdit(ref, value) {
        var updated = {}, sheet = {}, key = String(selected)
        for (var k in pending) updated[k] = pending[k]
        if (pending[key]) for (var cell in pending[key]) sheet[cell] = pending[key][cell]
        sheet[ref] = value
        updated[key] = sheet
        pending = updated
        modified = true
    }
    function saveCopy() {
        var target = docs.saveWorkbookCopy(path, pending)
        if (!target) { app.toast("Could not save an edited copy"); return false }
        var previousSheet = selected
        var entry = docs.info(target)
        if (open(target, entry.name)) selectSheet(previousSheet)
        else { pending = ({}); modified = false; editing = false }
        saved(target)
        app.toast(entry.file + " saved")
        return true
    }
    function goBack() {
        if (modified) confirmEdits.open = true
        else back()
    }
    function columnName(index) {
        var label = ""
        for (var n = index + 1; n > 0; n = Math.floor((n - 1) / 26))
            label = String.fromCharCode(65 + (n - 1) % 26) + label
        return label
    }

    TopBar {
        id: bar
        title: workbook.name
        subtitle: workbook.modified ? "XLSX  ·  Unsaved edits" : workbook.editing ? "XLSX  ·  Tap a cell to edit" : "XLSX"
        onBack: workbook.goBack()
        IconButton { icon: "edit"; active: workbook.editing; onClicked: workbook.editing = !workbook.editing }
        IconButton { icon: "save"; enabled: workbook.modified; onClicked: workbook.saveCopy() }
    }

    ListView {
        id: tabs
        anchors { top: bar.bottom; left: parent.left; right: parent.right }
        height: 44
        orientation: ListView.Horizontal
        model: workbook.sheets
        clip: true
        spacing: 6
        delegate: Chip {
            height: 38
            text: modelData
            selected: index === workbook.selected
            onClicked: workbook.selectSheet(index)
        }
    }

    Text {
        id: status
        anchors { top: tabs.bottom; left: parent.left; right: parent.right; margins: 8 }
        visible: text !== ""
        height: visible ? paintedHeight : 0
        color: T.sub
        wrapMode: Text.WordWrap
        text: workbook.sheetData.error || (workbook.sheetData.limited ? "Showing a partial sheet" :
              workbook.sheetData.rows && !workbook.sheetData.rows.length ? "Empty sheet" : "")
    }

    Rectangle {
        id: headings
        anchors { top: status.bottom; left: parent.left; right: parent.right }
        height: workbook.sheetData.columns ? 28 : 0
        color: T.surface2
        clip: true
        property int firstColumn: Math.max(0, Math.floor((rows.contentX - 56) / workbook.cellWidth))
        Repeater {
            model: headings.height ? Math.ceil(headings.width / workbook.cellWidth) + 1 : 0
            Text {
                property int column: headings.firstColumn + index
                visible: column < workbook.sheetData.columns
                x: 56 + column * workbook.cellWidth - rows.contentX
                width: workbook.cellWidth; height: headings.height
                horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                color: T.sub; font.pixelSize: 13; text: workbook.columnName(column)
            }
        }
    }

    Flickable {
        id: rows
        anchors { top: headings.bottom; left: parent.left; right: parent.right; bottom: parent.bottom }
        clip: true
        property int firstRow: Math.floor(contentY / workbook.rowHeight)
        property int slots: Math.min(workbook.sheetRows.length, Math.ceil(height / workbook.rowHeight) + 1)
        contentHeight: workbook.sheetRows.length * workbook.rowHeight
        contentWidth: Math.max(width, 56 + (workbook.sheetData.columns || 0) * workbook.cellWidth)
        flickableDirection: Flickable.HorizontalAndVerticalFlick
        boundsBehavior: Flickable.StopAtBounds
        Repeater {
            model: rows.slots
            Rectangle {
                id: row
                property int number: rows.firstRow + (index - rows.firstRow % rows.slots + rows.slots) % rows.slots
                property variant rowData: workbook.sheetRows[number] || ({})
                visible: number < workbook.sheetRows.length
                y: number * workbook.rowHeight
                width: rows.contentWidth; height: workbook.rowHeight
                color: number % 2 ? T.surface : T.bg
                property variant cells: rowData.cells || []
                Text {
                    width: 52; height: parent.height
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                    color: T.sub; font.pixelSize: 13; text: row.rowData.number || ""
                }
                Repeater {
                    model: row.cells
                    Rectangle {
                        x: 56 + modelData.col * workbook.cellWidth
                        width: workbook.cellWidth; height: row.height
                        color: "transparent"; border.color: T.line
                        Text {
                            anchors { fill: parent; margins: 7 }
                            verticalAlignment: Text.AlignVCenter
                            color: T.text; font.pixelSize: 15
                            elide: Text.ElideRight; textFormat: Text.PlainText
                            text: workbook.cellValue(modelData)
                        }
                        MouseArea {
                            anchors.fill: parent
                            onClicked: {
                                if (workbook.editing && modelData.editable) workbook.editCell(modelData)
                                else {
                                    cellSheet.value = workbook.cellValue(modelData)
                                    cellSheet.open = true
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    InputSheet {
        id: cellEditor
        property string ref
        showTypes: false
        allowEmpty: true
        maxLength: 4096
        action: "Apply"
        onAccepted: {
            workbook.applyEdit(ref, text)
            open = false
        }
    }

    AskDialog {
        id: confirmEdits
        title: "Save workbook edits?"
        message: "Edits are saved to a new workbook copy."
        buttons: ["Save copy", "Discard", "Cancel"]
        onChosen: {
            if (index === 0 && workbook.saveCopy()) workbook.back()
            if (index === 1) workbook.back()
        }
    }

    Sheet {
        id: cellSheet
        property string value
        onDismissed: open = false
        cardHeight: Math.min(workbook.height - 30, valueText.paintedHeight + 72)
        Flickable {
            anchors { fill: parent; margins: 20; bottomMargin: 76 }
            contentHeight: valueText.paintedHeight
            clip: true
            Text {
                id: valueText
                width: parent.width
                text: cellSheet.value; textFormat: Text.PlainText
                color: T.text; font.pixelSize: 16; wrapMode: Text.Wrap
            }
        }
        PrimaryButton {
            anchors { bottom: parent.bottom; bottomMargin: 28; horizontalCenter: parent.horizontalCenter }
            text: "Close"; onClicked: cellSheet.open = false
        }
    }
}
