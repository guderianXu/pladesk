import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PlaDesk

// The popup owns a named scrollable contentItem so the sheet can measure and
// constrain itself in portrait and landscape layouts.
// qmllint disable deferred-property-id

Popup {
    id: panel
    required property var controller
    property bool mobile: false
    property int openRequest: 0
    property int closeRequest: 0
    signal fileSelectionRequested()
    parent: Overlay.overlay
    modal: true
    width: Math.min(parent ? parent.width - (mobile ? 24 : 48) : 520, 520)
    height: Math.min(contentColumn.implicitHeight + 40,
                     parent ? parent.height - (mobile ? 24 : 48)
                            : contentColumn.implicitHeight + 40)
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? (mobile ? parent.height - height - 12
                         : Math.round((parent.height - height) / 2)) : 0
    padding: 20
    closePolicy: controller && controller.busy ? Popup.NoAutoClose
                                                : Popup.CloseOnEscape | Popup.CloseOnPressOutside
    onOpenRequestChanged: open()
    onCloseRequestChanged: close()

    function humanBytes(value) {
        const bytes = Number(value)
        if (bytes >= 1024 * 1024 * 1024)
            return (bytes / (1024 * 1024 * 1024)).toFixed(1) + " GiB"
        if (bytes >= 1024 * 1024)
            return (bytes / (1024 * 1024)).toFixed(1) + " MiB"
        if (bytes >= 1024)
            return (bytes / 1024).toFixed(1) + " KiB"
        return bytes + " B"
    }

    background: Rectangle {
        color: Theme.surface
        radius: 16
        border.width: 1
        border.color: Theme.border
    }

    contentItem: ScrollView {
        id: transferScroll
        clip: true
        contentWidth: availableWidth
        ScrollBar.horizontal.policy: ScrollBar.AlwaysOff
        ScrollBar.vertical.policy: ScrollBar.AsNeeded

        ColumnLayout {
            id: contentColumn
            width: transferScroll.availableWidth
            spacing: 14
            Accessible.role: Accessible.Pane
            Accessible.name: qsTr("文件传输")

        RowLayout {
            Layout.fillWidth: true
            Text {
                Layout.fillWidth: true
                text: qsTr("文件传输")
                color: Theme.text
                font.pixelSize: 18
                font.weight: Font.DemiBold
            }
            ToolButton {
                id: closePanelButton
                text: "×"
                enabled: !panel.controller.busy
                Accessible.name: qsTr("关闭文件传输面板")
                onClicked: panel.close()
                contentItem: Text {
                    text: closePanelButton.text
                    color: closePanelButton.enabled ? Theme.textMuted : Theme.border
                    font.pixelSize: 20
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Item {}
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.preferredHeight: panel.mobile ? 132 : 126
            visible: panel.controller.state === 0 || panel.controller.state === 7
                     || panel.controller.state === 8
            radius: 12
            color: fileDrop.containsDrag ? "#20345B" : Theme.field
            border.width: 1
            border.color: fileDrop.containsDrag ? Theme.accent : Theme.border

            Column {
                anchors.centerIn: parent
                width: parent.width - 32
                spacing: 6
                Text {
                    width: parent.width
                    text: panel.mobile ? qsTr("从手机存储中选择一个文件")
                                       : qsTr("把一个文件拖到这里发送，或使用下方按钮选择")
                    color: Theme.text
                    font.pixelSize: 14
                    font.weight: Font.Medium
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
                Text {
                    width: parent.width
                    text: panel.mobile ? qsTr("使用 Android 系统文件选择器授权读取")
                                       : qsTr("单个文件上限 2 GiB；对端确认后才开始传输")
                    color: Theme.textMuted
                    font.pixelSize: 11
                    horizontalAlignment: Text.AlignHCenter
                    wrapMode: Text.Wrap
                }
                AppButton {
                    visible: true
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("选择文件")
                    primary: true
                    touchFriendly: panel.mobile
                    enabled: panel.controller.available && !panel.controller.busy
                    onClicked: panel.fileSelectionRequested()
                }
            }

            DropArea {
                id: fileDrop
                anchors.fill: parent
                enabled: !panel.mobile && panel.controller.available && !panel.controller.busy
                onDropped: function(drop) {
                    if (drop.hasUrls && drop.urls.length === 1
                            && panel.controller.sendFile(drop.urls[0]))
                        drop.acceptProposedAction()
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: panel.controller.incomingPending
            spacing: 6
            Text {
                Layout.fillWidth: true
                text: qsTr("收到文件：") + panel.controller.fileName
                color: Theme.text
                font.pixelSize: 14
                font.weight: Font.DemiBold
                elide: Text.ElideMiddle
            }
            Text {
                Layout.fillWidth: true
                text: panel.humanBytes(panel.controller.totalBytes)
                      + " · 接受后保存到下载目录"
                color: Theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
            RowLayout {
                Layout.fillWidth: true
                AppButton {
                    Layout.fillWidth: true
                    text: qsTr("拒绝")
                    danger: true
                    touchFriendly: panel.mobile
                    onClicked: panel.controller.rejectIncoming()
                }
                AppButton {
                    Layout.fillWidth: true
                    text: qsTr("接受并保存")
                    primary: true
                    touchFriendly: panel.mobile
                    onClicked: panel.controller.acceptIncomingToDownloads()
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            visible: panel.controller.busy && !panel.controller.incomingPending
            spacing: 8
            Text {
                Layout.fillWidth: true
                text: panel.controller.fileName.length > 0 ? panel.controller.fileName
                                                           : "正在准备文件"
                color: Theme.text
                font.pixelSize: 14
                font.weight: Font.Medium
                elide: Text.ElideMiddle
            }
            ProgressBar {
                Layout.fillWidth: true
                from: 0
                to: 1
                value: panel.controller.progress
                indeterminate: panel.controller.state === 1 || panel.controller.state === 2
                               || panel.controller.state === 4
                Accessible.name: qsTr("文件传输进度")
                Accessible.description: panel.controller.status
            }
            Text {
                Layout.fillWidth: true
                text: panel.controller.status
                color: Theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
            AppButton {
                Layout.alignment: Qt.AlignRight
                text: qsTr("取消传输")
                danger: true
                touchFriendly: panel.mobile
                onClicked: panel.controller.cancel()
            }
        }

            Text {
                Layout.fillWidth: true
                visible: !panel.controller.busy && panel.controller.status.length > 0
                text: panel.controller.status
                color: panel.controller.state === 8 ? Theme.danger : Theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }
        }
    }

    Connections {
        target: panel.controller
        function onStateChanged() {
            if (panel.controller.incomingPending && !panel.opened)
                panel.open()
        }
    }
}
