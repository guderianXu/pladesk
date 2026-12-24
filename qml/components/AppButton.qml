import QtQuick
import QtQuick.Controls
import PlaDesk

Button {
    id: control
    Accessible.name: text
    Accessible.description: ToolTip.text
    property bool primary: false
    property bool danger: false
    property bool compact: false
    property bool touchFriendly: false
    implicitHeight: touchFriendly ? 48 : compact ? 34 : 38
    implicitWidth: Math.max(touchFriendly ? 72 : compact ? 82 : 96,
                            contentItem.implicitWidth + (touchFriendly ? 20 : compact ? 24 : 32))
    leftPadding: touchFriendly ? 10 : compact ? 12 : 16
    rightPadding: touchFriendly ? 10 : compact ? 12 : 16

    contentItem: Text {
        text: control.text
        color: !control.enabled ? Theme.textMuted
              : control.primary ? "white"
              : control.danger ? Theme.danger : Theme.text
        font.pixelSize: control.compact ? 13 : 14
        font.weight: control.primary ? Font.DemiBold : Font.Medium
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    background: Rectangle {
        radius: Theme.radiusSmall
        color: !control.enabled ? Theme.surfaceRaised
             : control.down ? (control.primary ? "#416FDB" : "#222D40")
             : control.hovered ? (control.primary ? Theme.accentHover : "#202A3C")
             : control.primary ? Theme.accent : "transparent"
        border.width: control.primary && !control.activeFocus ? 0 : 1
        border.color: control.activeFocus ? Theme.borderFocus
                      : control.danger ? Theme.danger : Theme.border
    }
}
