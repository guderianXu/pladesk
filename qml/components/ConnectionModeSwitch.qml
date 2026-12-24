pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PlaDesk

Rectangle {
    id: root
    property int currentMode: 0 // 0: RDP, 1: Agent devices
    property bool compact: false
    property bool touchFriendly: false
    signal modeRequested(int mode)

    implicitWidth: compact ? 220 : 250
    implicitHeight: touchFriendly ? 48 : compact ? 42 : 46
    radius: Theme.radiusSmall
    color: Theme.surfaceRaised
    border.width: 1
    border.color: Theme.border

    RowLayout {
        anchors.fill: parent
        anchors.margins: 3
        spacing: 3

        Repeater {
            model: ["RDP 直连", "我的设备"]
            delegate: Button {
                id: modeButton
                required property int index
                required property string modelData
                readonly property bool selected: root.currentMode === index
                Layout.fillWidth: true
                Layout.fillHeight: true
                hoverEnabled: true
                Accessible.name: modelData
                Accessible.description: selected ? "当前连接模式" : "切换连接模式"
                onClicked: root.modeRequested(index)
                contentItem: Text {
                    text: modeButton.modelData
                    color: modeButton.selected ? "white" : Theme.textMuted
                    font.pixelSize: root.compact ? 12 : 13
                    font.weight: modeButton.selected ? Font.DemiBold : Font.Medium
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
                background: Rectangle {
                    radius: 5
                    color: modeButton.selected ? Theme.accent
                         : modeButton.down ? "#202A3C"
                         : modeButton.hovered ? "#1C2638" : "transparent"
                }
            }
        }
    }
}
