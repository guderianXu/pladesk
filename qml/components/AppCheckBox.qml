import QtQuick
import QtQuick.Controls
import PlaDesk

CheckBox {
    id: control
    Accessible.name: text
    property bool dense: false
    implicitHeight: dense ? 24 : 28
    implicitWidth: contentItem.implicitWidth
    spacing: 9
    hoverEnabled: true

    indicator: Rectangle {
        x: control.leftPadding
        y: Math.round((control.height - height) / 2)
        implicitWidth: control.dense ? 18 : 19
        implicitHeight: control.dense ? 18 : 19
        radius: 5
        color: !control.enabled ? Theme.surfaceRaised
             : control.checked ? Theme.accent
             : control.hovered ? "#19243A" : Theme.field
        border.width: control.checked ? 0 : 1
        border.color: control.activeFocus ? Theme.borderFocus : Theme.border

        Text {
            anchors.centerIn: parent
            text: "✓"
            visible: control.checked
            color: "white"
            font.pixelSize: control.dense ? 13 : 14
            font.weight: Font.Bold
        }
    }

    contentItem: Text {
        text: control.text
        color: control.enabled ? Theme.text : Theme.textMuted
        font.pixelSize: control.dense ? 12 : 13
        font.weight: Font.Medium
        verticalAlignment: Text.AlignVCenter
        leftPadding: control.indicator.width + control.spacing
    }

    background: Rectangle {
        color: "transparent"
        radius: Theme.radiusSmall
        border.width: control.activeFocus ? 1 : 0
        border.color: Theme.borderFocus
    }
}
