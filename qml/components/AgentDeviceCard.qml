pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PlaDesk

Rectangle {
    id: root
    property var account: null
    property var agentSession: null
    property var device: null
    property bool compact: false
    property bool mobile: false
    readonly property string deviceId: device && device.id !== undefined ? String(device.id) : ""
    readonly property string name: device && device.displayName !== undefined
                                   ? String(device.displayName) : "未命名设备"
    readonly property string platform: device && device.platform !== undefined
                                       ? String(device.platform) : "未知平台"
    readonly property bool online: device && !!device.online
    readonly property bool busy: device && !!device.busy
    readonly property bool localDevice: device && !!device.localDevice
    readonly property bool screenCapture: device && !!device.screenCapture
    readonly property bool nativeGamepad: device && !!device.nativeGamepad
    readonly property bool canConnect: device && !!device.canConnect
    readonly property string statusLabel: device && device.statusLabel !== undefined
                                          ? String(device.statusLabel)
                                          : online ? "在线" : "离线"
    readonly property string lastSeen: device && device.lastSeenLabel !== undefined
                                       ? String(device.lastSeenLabel) : ""
    readonly property string diagnostic: device && device.diagnosticReason !== undefined
                                        ? String(device.diagnosticReason) : ""
    readonly property bool connectable: online && screenCapture && !localDevice && !busy && canConnect
    property bool editingName: false

    Layout.fillWidth: true
    implicitHeight: body.implicitHeight + (compact ? 22 : 28)
    radius: Theme.radius
    color: Theme.surface
    border.width: 1
    border.color: editingName ? Theme.borderFocus : Theme.border

    ColumnLayout {
        id: body
        anchors.fill: parent
        anchors.margins: root.compact ? 11 : 14
        spacing: root.compact ? 8 : 10

        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Rectangle {
                Layout.preferredWidth: root.compact ? 30 : 36
                Layout.preferredHeight: width
                radius: Theme.radiusSmall
                color: Theme.field
                border.width: 1
                border.color: Theme.border
                Text {
                    anchors.centerIn: parent
                    text: root.platform.toLowerCase().indexOf("android") >= 0 ? "▣"
                          : root.platform.toLowerCase().indexOf("windows") >= 0 ? "⊞" : "▤"
                    color: Theme.accentHover
                    font.pixelSize: root.compact ? 16 : 18
                }
            }
            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    Layout.fillWidth: true
                    text: root.name
                    color: Theme.text
                    font.pixelSize: root.compact ? 14 : 15
                    font.weight: Font.DemiBold
                    elide: Text.ElideRight
                }
                Text {
                    Layout.fillWidth: true
                    text: root.platform
                          + (root.nativeGamepad ? " · 原生手柄" : "")
                          + (root.lastSeen.length > 0 ? " · " + root.lastSeen : "")
                    color: Theme.textMuted
                    font.pixelSize: 12
                    elide: Text.ElideRight
                }
            }
            StatusPill {
                compact: root.compact
                text: root.busy ? "使用中" : root.statusLabel
                dotColor: root.busy ? Theme.warning : root.online ? Theme.success : Theme.textMuted
            }
        }

        RowLayout {
            Layout.fillWidth: true
            visible: root.localDevice || root.diagnostic.length > 0
            spacing: 7
            Text {
                visible: root.localDevice
                text: qsTr("此设备")
                color: Theme.accentHover
                font.pixelSize: 12
                font.weight: Font.DemiBold
            }
            Text {
                Layout.fillWidth: true
                visible: root.diagnostic.length > 0
                text: root.diagnostic
                color: Theme.warning
                font.pixelSize: 12
                wrapMode: Text.Wrap
            }
        }

        LabeledField {
            id: renameField
            Layout.fillWidth: true
            visible: root.editingName
            dense: root.compact
            label: "设备名称"
            text: root.name
            field.selectByMouse: true
            field.onAccepted: root.saveRename()
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            AppButton {
                visible: root.editingName
                compact: root.compact
                implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                text: qsTr("保存名称")
                primary: true
                Accessible.name: qsTr("保存设备名称")
                onClicked: root.saveRename()
            }
            AppButton {
                visible: root.editingName
                compact: root.compact
                implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                text: qsTr("取消")
                onClicked: root.editingName = false
            }
            Item { Layout.fillWidth: true }
            AppButton {
                visible: !root.editingName
                compact: root.compact
                implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                text: qsTr("重命名")
                enabled: !!root.account && root.deviceId.length > 0
                Accessible.name: qsTr("重命名 ") + root.name
                onClicked: {
                    root.editingName = true
                    renameField.field.forceActiveFocus()
                    renameField.field.selectAll()
                }
            }
            AppButton {
                visible: !root.editingName && !root.localDevice
                compact: root.compact
                implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                text: qsTr("移除")
                danger: true
                enabled: !!root.account && root.deviceId.length > 0
                Accessible.name: qsTr("移除 ") + root.name
                onClicked: removeDialog.open()
            }
            AppButton {
                visible: !root.editingName
                compact: root.compact
                implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                primary: true
                text: root.busy ? "使用中" : root.online ? "远程连接" : "离线"
                enabled: !!root.agentSession && root.connectable
                Accessible.name: qsTr("连接 ") + root.name
                onClicked: root.agentSession.connectToDevice(root.deviceId)
            }
        }
    }

    function saveRename() {
        const proposed = renameField.text.trim()
        if (proposed.length === 0 || proposed.length > 80 || !root.account)
            return
        root.account.renameDevice(root.deviceId, proposed)
        root.editingName = false
    }

    Dialog {
        id: removeDialog
        parent: Overlay.overlay
        modal: true
        title: qsTr("移除此设备？")
        width: Math.min(root.width - 24, 360)
        standardButtons: Dialog.NoButton
        contentItem: ColumnLayout {
            spacing: 14
            Text {
                Layout.fillWidth: true
                text: qsTr("将从账户中移除“") + root.name + "”。此操作不会卸载该设备上的应用。"
                color: Theme.textMuted
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                Item { Layout.fillWidth: true }
                AppButton {
                    text: qsTr("取消")
                    implicitHeight: root.mobile ? 44 : 38
                    onClicked: removeDialog.close()
                }
                AppButton {
                    text: qsTr("确认移除")
                    danger: true
                    implicitHeight: root.mobile ? 44 : 38
                    onClicked: {
                        if (root.account)
                            root.account.revokeDevice(root.deviceId)
                        removeDialog.close()
                    }
                }
            }
        }
        background: Rectangle {
            radius: Theme.radius
            color: Theme.surfaceRaised
            border.width: 1
            border.color: Theme.border
        }
    }
}
