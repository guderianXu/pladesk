import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PlaDesk

ColumnLayout {
    id: root
    property alias label: labelText.text
    property alias text: field.text
    property alias placeholderText: field.placeholderText
    property alias echoMode: field.echoMode
    property alias inputMethodHints: field.inputMethodHints
    property alias validator: field.validator
    property alias field: field
    property bool dense: false
    spacing: dense ? 5 : 7

    Text {
        id: labelText
        color: Theme.textMuted
        font.pixelSize: root.dense ? 12 : 13
        font.weight: Font.Medium
    }

    TextField {
        id: field
        Accessible.name: labelText.text
        Layout.fillWidth: true
        implicitHeight: root.dense ? 38 : 42
        leftPadding: root.dense ? 12 : 13
        rightPadding: root.dense ? 12 : 13
        color: Theme.text
        placeholderTextColor: "#66738A"
        selectionColor: Theme.accent
        selectedTextColor: "white"
        font.pixelSize: 14
        background: Rectangle {
            color: Theme.field
            radius: Theme.radiusSmall
            border.width: 1
            border.color: field.activeFocus ? Theme.borderFocus : Theme.border
        }
    }
}
