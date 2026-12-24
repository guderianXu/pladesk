pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PlaDesk

Item {
    id: root
    property var account: null
    property var agentSession: null
    property var updater: null
    property string appVersion: ""
    property bool compact: false
    property bool mobile: false
    signal rdpRequested()
    signal resumeSessionRequested()

    readonly property bool signedIn: !!account && !!account.signedIn
    readonly property bool accountBusy: !!account && !!account.busy
    readonly property bool setupRequired: !!account && account.setupRequired !== undefined
                                          && !!account.setupRequired
    readonly property string sessionStatus: agentSession && agentSession.status !== undefined
                                         ? String(agentSession.status) : ""
    readonly property bool localEnrolled: !!account && !!account.localEnrolled
    readonly property string localDeviceId: account && account.localDeviceId !== undefined
                                            ? String(account.localDeviceId) : ""
    readonly property bool localScreenCaptureAvailable: !!account
                                                       && account.localScreenCaptureAvailable !== undefined
                                                       && !!account.localScreenCaptureAvailable
    readonly property bool incomingRequest: !!agentSession && !!agentSession.incomingRequest
    readonly property bool sessionProblem: !!agentSession
                                       && (!!agentSession.failed || !!agentSession.reconnecting)

    Component.onCompleted: {
        if (root.account && !root.signedIn && !root.accountBusy
                && String(root.account.endpoint).length > 0) {
            root.account.probe(String(root.account.endpoint))
        }
    }

    Flickable {
        id: scroll
        anchors.fill: parent
        contentWidth: width
        contentHeight: Math.max(height, content.implicitHeight + (root.compact ? 28 : 48))
        clip: true
        boundsBehavior: Flickable.StopAtBounds
        ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

        ColumnLayout {
            id: content
            width: Math.min(root.mobile ? parent.width - 24 : 880,
                            parent.width - (root.compact ? 28 : 56))
            anchors.horizontalCenter: parent.horizontalCenter
            y: root.compact ? 14 : 24
            spacing: root.compact ? 12 : 16

            ColumnLayout {
                Layout.fillWidth: true
                spacing: root.mobile ? 10 : 12

                RowLayout {
                    Layout.fillWidth: true
                    spacing: 10
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 3
                        Text {
                            text: qsTr("我的设备")
                            color: Theme.text
                            font.pixelSize: root.compact ? 23 : 27
                            font.weight: Font.DemiBold
                        }
                        Text {
                            Layout.fillWidth: true
                            text: root.signedIn ? "安全访问已加入账户的电脑" : "登录账户以管理和访问你的设备"
                            color: Theme.textMuted
                            font.pixelSize: root.compact ? 12 : 13
                            elide: Text.ElideRight
                        }
                    }
                    Rectangle {
                        visible: root.appVersion.length > 0
                        implicitWidth: versionText.implicitWidth + 16
                        implicitHeight: root.compact ? 28 : 30
                        radius: implicitHeight / 2
                        color: Theme.surfaceRaised
                        border.width: 1
                        border.color: Theme.border
                        Accessible.role: Accessible.StaticText
                        Accessible.name: qsTr("当前版本 ") + root.appVersion

                        Text {
                            id: versionText
                            anchors.centerIn: parent
                            text: "v" + root.appVersion
                            color: Theme.textMuted
                            font.pixelSize: 12
                            font.weight: Font.Medium
                        }
                    }
                    ConnectionModeSwitch {
                        visible: !root.mobile
                        currentMode: 1
                        compact: root.compact
                        onModeRequested: function(mode) {
                            if (mode === 0)
                                root.rdpRequested()
                        }
                    }
                }
                ConnectionModeSwitch {
                    visible: root.mobile
                    Layout.fillWidth: true
                    currentMode: 1
                    compact: root.compact
                    touchFriendly: true
                    onModeRequested: function(mode) {
                        if (mode === 0)
                            root.rdpRequested()
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: !!root.updater && !!root.updater.updateAvailable
                implicitHeight: updateContent.implicitHeight + (root.compact ? 22 : 28)
                radius: Theme.radius
                color: "#14233A"
                border.width: 1
                border.color: Theme.borderFocus

                ColumnLayout {
                    id: updateContent
                    anchors.fill: parent
                    anchors.margins: root.compact ? 11 : 14
                    spacing: 8

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        Rectangle {
                            implicitWidth: 32
                            implicitHeight: 32
                            radius: 9
                            color: "#203A63"
                            Text {
                                anchors.centerIn: parent
                                text: "↑"
                                color: Theme.accentHover
                                font.pixelSize: 19
                                font.weight: Font.DemiBold
                            }
                        }
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                Layout.fillWidth: true
                                text: "PlaDesk " + String(root.updater.availableVersion) + " 可用"
                                color: Theme.text
                                font.pixelSize: 14
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                text: String(root.updater.errorMessage).length > 0
                                      ? String(root.updater.errorMessage)
                                      : String(root.updater.statusText)
                                color: String(root.updater.errorMessage).length > 0
                                       ? Theme.danger : Theme.textMuted
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }
                        }
                    }

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Item { Layout.fillWidth: true }
                        AppButton {
                            text: qsTr("稍后")
                            compact: true
                            touchFriendly: root.mobile
                            enabled: !root.updater.downloading
                            Accessible.name: qsTr("暂不安装此更新")
                            onClicked: root.updater.dismiss()
                        }
                        AppButton {
                            Layout.fillWidth: root.mobile
                            text: root.updater.readyToInstall ? "安装并重启"
                                  : root.updater.downloading ? "下载中…"
                                  : root.updater.canDownload
                                    ? (String(root.updater.errorMessage).length > 0
                                       ? "重新下载" : "下载更新")
                                    : "需要完整安装包"
                            primary: true
                            compact: true
                            touchFriendly: root.mobile
                            enabled: !root.updater.downloading
                                     && (root.updater.readyToInstall
                                         || root.updater.canDownload)
                            Accessible.name: text
                            onClicked: {
                                if (root.updater.readyToInstall)
                                    root.updater.installAndRestart()
                                else
                                    root.updater.downloadUpdate()
                            }
                        }
                    }

                    ProgressBar {
                        Layout.fillWidth: true
                        visible: root.updater.downloading || root.updater.readyToInstall
                        from: 0
                        to: 1
                        value: root.updater.progress
                        Accessible.name: qsTr("更新下载进度")
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: String(root.updater.releaseNotes).length > 0
                        text: String(root.updater.releaseNotes)
                        color: Theme.textMuted
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        maximumLineCount: 3
                        elide: Text.ElideRight
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: !root.account
                implicitHeight: unavailable.implicitHeight + 28
                radius: Theme.radius
                color: Theme.surface
                border.width: 1
                border.color: Theme.border
                Text {
                    id: unavailable
                    anchors.fill: parent
                    anchors.margins: 14
                    text: qsTr("账户功能正在准备中。RDP 直连仍可正常使用。")
                    color: Theme.textMuted
                    wrapMode: Text.Wrap
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: !!root.account && !root.signedIn
                implicitHeight: signInForm.implicitHeight + (root.compact ? 26 : 36)
                radius: Theme.radius
                color: Theme.surface
                border.width: 1
                border.color: Theme.border

                ColumnLayout {
                    id: signInForm
                    anchors.fill: parent
                    anchors.margins: root.compact ? 13 : 18
                    spacing: root.compact ? 10 : 13
                    Text {
                        text: qsTr("登录账户")
                        color: Theme.text
                        font.pixelSize: 16
                        font.weight: Font.DemiBold
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: root.setupRequired
                        text: qsTr("账户服务尚未初始化，请联系服务器管理员完成部署。")
                        color: Theme.textMuted
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                    LabeledField {
                        id: usernameField
                        Layout.fillWidth: true
                        dense: root.compact
                        label: "账户"
                        placeholderText: qsTr("账户名")
                        text: root.account && root.account.username !== undefined
                              ? String(root.account.username) : ""
                        Accessible.name: qsTr("账户名称")
                    }
                    LabeledField {
                        id: passwordField
                        Layout.fillWidth: true
                        dense: root.compact
                        label: "密码"
                        placeholderText: qsTr("仅用于本次登录")
                        echoMode: TextInput.Password
                        inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData
                                          | Qt.ImhNoPredictiveText
                        Accessible.name: qsTr("账户密码")
                        field.onAccepted: signInButton.clicked()
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: root.account && root.account.errorMessage.length > 0
                        text: root.account ? root.account.errorMessage : ""
                        color: Theme.danger
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 9
                        StatusPill {
                            Layout.fillWidth: true
                            compact: root.compact
                            text: root.accountBusy ? "正在连接账户服务"
                                  : root.setupRequired ? "服务尚未初始化"
                                  : root.account && String(root.account.serverId).length > 0
                                    ? "账户服务已就绪" : "账户服务不可用"
                            dotColor: root.accountBusy ? Theme.warning
                                      : root.setupRequired ? Theme.danger
                                      : root.account && String(root.account.serverId).length > 0
                                        ? Theme.success : Theme.textMuted
                        }
                        AppButton {
                            id: signInButton
                            text: qsTr("登录")
                            primary: true
                            compact: root.compact
                            implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                            enabled: !root.accountBusy && root.account
                                     && root.account.serverId !== undefined
                                     && String(root.account.serverId).length > 0
                                     && !root.setupRequired
                                     && usernameField.text.trim().length > 0
                                     && passwordField.text.length > 0
                            Accessible.name: qsTr("登录账户")
                            onClicked: root.account.signIn(usernameField.text.trim(),
                                                           passwordField.text)
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: root.signedIn
                implicitHeight: signedHeader.implicitHeight + (root.compact ? 20 : 26)
                radius: Theme.radius
                color: Theme.surfaceRaised
                border.width: 1
                border.color: Theme.border
                ColumnLayout {
                    id: signedHeader
                    anchors.fill: parent
                    anchors.margins: root.compact ? 10 : 13
                    spacing: 8
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 10
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 2
                            Text {
                                Layout.fillWidth: true
                                text: root.account && root.account.username !== undefined
                                      ? String(root.account.username) : "已登录"
                                color: Theme.text
                                font.pixelSize: 14
                                font.weight: Font.DemiBold
                                elide: Text.ElideRight
                            }
                            Text {
                                Layout.fillWidth: true
                                text: root.account && root.account.serverId !== undefined
                                      ? String(root.account.serverId)
                                      : root.account && root.account.endpoint !== undefined
                                        ? String(root.account.endpoint) : "账户已连接"
                                color: Theme.textMuted
                                font.pixelSize: 12
                                elide: Text.ElideRight
                            }
                        }
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 8
                        Item { Layout.fillWidth: true }
                        AppButton {
                            text: qsTr("刷新")
                            compact: root.compact
                            touchFriendly: root.mobile
                            enabled: root.account && !!root.account.canRefresh && !root.accountBusy
                            Accessible.name: qsTr("刷新设备列表")
                            onClicked: root.account.refresh()
                        }
                        AppButton {
                            text: qsTr("退出登录")
                            compact: root.compact
                            touchFriendly: root.mobile
                            Accessible.name: qsTr("退出账户")
                            onClicked: root.account.signOut()
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: root.signedIn
                implicitHeight: localContent.implicitHeight + (root.compact ? 22 : 28)
                radius: Theme.radius
                color: Theme.surface
                border.width: 1
                border.color: Theme.borderFocus
                ColumnLayout {
                    id: localContent
                    anchors.fill: parent
                    anchors.margins: root.compact ? 11 : 14
                    spacing: root.compact ? 8 : 10
                    Text {
                        text: qsTr("当前电脑")
                        color: Theme.accentHover
                        font.pixelSize: 13
                        font.weight: Font.DemiBold
                    }
                    AgentDeviceCard {
                        Layout.fillWidth: true
                        visible: root.localEnrolled
                        account: root.account
                        agentSession: root.agentSession
                        device: ({ id: root.localDeviceId, displayName: "当前电脑", platform: "本机",
                                   online: false, busy: false, localDevice: true,
                                   statusLabel: root.sessionStatus.length > 0
                                                ? root.sessionStatus : "已添加到此账户",
                                   lastSeenLabel: "", screenCapture: root.localScreenCaptureAvailable,
                                   canConnect: false,
                                   diagnosticReason: root.localScreenCaptureAvailable
                                                     ? ""
                                                     : "当前平台不支持主机屏幕捕获" })
                        compact: root.compact
                        mobile: root.mobile
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        visible: !root.localEnrolled
                        spacing: 9
                        Text {
                            text: qsTr("这台电脑还未加入账户")
                            color: Theme.text
                            font.pixelSize: 14
                            font.weight: Font.Medium
                        }
                        LabeledField {
                            id: localNameField
                            Layout.fillWidth: true
                            dense: root.compact
                            label: "设备名称"
                            placeholderText: qsTr("例如 办公室电脑")
                            text: root.mobile ? "我的 Android 设备" : "这台电脑"
                            Accessible.name: qsTr("当前电脑名称")
                        }
                        AppButton {
                            text: qsTr("添加当前电脑")
                            primary: true
                            compact: root.compact
                            implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                            enabled: root.account && !!root.account.canAddThisComputer
                                     && !root.accountBusy && localNameField.text.trim().length > 0
                            Accessible.name: qsTr("添加当前电脑到此账户")
                            onClicked: root.account.addThisComputer(localNameField.text.trim())
                        }
                    }
                    Switch {
                        id: allowRemoteSwitch
                        Layout.fillWidth: true
                        visible: root.localEnrolled && !!root.agentSession
                        text: qsTr("自动允许远程访问")
                        checked: root.agentSession ? !!root.agentSession.allowRemoteAccess : false
                        enabled: root.agentSession && !root.accountBusy
                        implicitHeight: root.mobile ? 46 : 40
                        Accessible.name: qsTr("自动允许账户内设备远程访问")
                        onToggled: {
                            if (root.agentSession)
                                root.agentSession.allowRemoteAccess = checked
                        }
                        contentItem: Text {
                            text: allowRemoteSwitch.text
                            color: allowRemoteSwitch.enabled ? Theme.text : Theme.textMuted
                            font.pixelSize: 13
                            font.weight: Font.Medium
                            verticalAlignment: Text.AlignVCenter
                            leftPadding: allowRemoteSwitch.indicator.width + allowRemoteSwitch.spacing
                        }
                        indicator: Rectangle {
                            implicitWidth: 40
                            implicitHeight: 24
                            x: allowRemoteSwitch.leftPadding
                            y: Math.round((allowRemoteSwitch.height - height) / 2)
                            radius: height / 2
                            color: allowRemoteSwitch.checked ? Theme.accent : Theme.field
                            border.width: 1
                            border.color: allowRemoteSwitch.activeFocus ? Theme.borderFocus : Theme.border
                            Rectangle {
                                width: 18
                                height: 18
                                radius: width / 2
                                anchors.verticalCenter: parent.verticalCenter
                                x: allowRemoteSwitch.checked ? parent.width - width - 3 : 3
                                color: "white"
                                Behavior on x { NumberAnimation { duration: 120 } }
                            }
                        }
                    }
                    Text {
                        Layout.fillWidth: true
                        visible: root.localEnrolled
                        text: root.agentSession && root.agentSession.allowRemoteAccess
                              ? "添加到账户后默认开启；PlaDesk 运行时，账户内其他电脑可直接连接。"
                              : "自动允许已关闭；连接本机前需要在这里手动接受请求。"
                        color: root.agentSession && root.agentSession.allowRemoteAccess
                               ? Theme.textMuted : Theme.warning
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                visible: root.signedIn && (root.incomingRequest || root.agentSession && root.agentSession.active
                                            || root.sessionProblem)
                implicitHeight: sessionContent.implicitHeight + 24
                radius: Theme.radius
                color: root.sessionProblem ? "#2B1B21" : Theme.surface
                border.width: 1
                border.color: root.sessionProblem ? Theme.danger : Theme.border
                ColumnLayout {
                    id: sessionContent
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 8
                    Text {
                        Layout.fillWidth: true
                        text: root.incomingRequest ? "收到远程访问请求" : "设备连接"
                        color: Theme.text
                        font.pixelSize: 14
                        font.weight: Font.DemiBold
                    }
                    Text {
                        Layout.fillWidth: true
                        text: root.agentSession && root.agentSession.peerDeviceName !== undefined
                              ? String(root.agentSession.peerDeviceName) + " · " + root.sessionStatus
                              : root.sessionStatus
                        color: root.sessionProblem ? "#FFB7C0" : Theme.textMuted
                        wrapMode: Text.Wrap
                    }
                    RowLayout {
                        Layout.fillWidth: true
                        visible: !!root.agentSession
                        Item { Layout.fillWidth: true }
                        AppButton {
                            visible: root.incomingRequest && !root.agentSession.allowRemoteAccess
                            text: qsTr("拒绝")
                            danger: true
                            compact: root.compact
                            implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                            onClicked: root.agentSession.rejectIncoming()
                        }
                        AppButton {
                            visible: root.incomingRequest && !root.agentSession.allowRemoteAccess
                            text: qsTr("接受")
                            primary: true
                            compact: root.compact
                            implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                            onClicked: root.agentSession.acceptIncoming()
                        }
                        AppButton {
                            visible: root.agentSession.failed
                                     && root.agentSession.role === AgentSessionController.Controller
                                     && String(root.agentSession.peerDeviceId).length > 0
                            text: qsTr("重试连接")
                            primary: true
                            compact: root.compact
                            implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                            onClicked: root.agentSession.connectToDevice(root.agentSession.peerDeviceId)
                        }
                        AppButton {
                            visible: root.agentSession.failed
                            text: qsTr("关闭提示")
                            compact: root.compact
                            implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                            onClicked: root.agentSession.disconnect()
                        }
                        AppButton {
                            visible: !root.incomingRequest && !!root.agentSession.active
                            text: qsTr("返回会话")
                            primary: true
                            compact: root.compact
                            touchFriendly: root.mobile
                            Accessible.name: qsTr("返回正在进行的远程会话")
                            onClicked: root.resumeSessionRequested()
                        }
                        AppButton {
                            visible: !root.incomingRequest && !!root.agentSession.active
                            text: qsTr("断开")
                            danger: true
                            compact: root.compact
                            implicitHeight: root.mobile ? 44 : (root.compact ? 34 : 38)
                            onClicked: root.agentSession.disconnect()
                        }
                    }
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                visible: root.signedIn
                spacing: 9
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: qsTr("已加入的电脑")
                        color: Theme.text
                        font.pixelSize: 16
                        font.weight: Font.DemiBold
                    }
                    Item { Layout.fillWidth: true }
                    Text {
                        visible: root.accountBusy
                        text: qsTr("正在刷新…")
                        color: Theme.textMuted
                        font.pixelSize: 12
                    }
                    Text {
                        visible: !root.accountBusy && root.account && !root.account.canRefresh
                        text: qsTr("显示缓存")
                        color: Theme.warning
                        font.pixelSize: 12
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: root.account && root.account.devices.remoteCount > 0
                    text: qsTr("选择一台在线电脑并点击“远程连接”。已添加到账户的电脑默认自动允许，被控端只需保持 PlaDesk 运行。")
                    color: Theme.textMuted
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
                Text {
                    Layout.fillWidth: true
                    visible: !root.accountBusy && root.account
                             && root.account.devices.remoteCount === 0
                    text: qsTr("还没有其他电脑。添加当前电脑后，它会显示在这里。")
                    color: Theme.textMuted
                    wrapMode: Text.Wrap
                }
                Repeater {
                    id: deviceRepeater
                    model: root.account ? root.account.devices : null
                    delegate: AgentDeviceCard {
                        required property var model
                        width: content.width
                        visible: !model.isLocalDevice
                        account: root.account
                        agentSession: root.agentSession
                        device: ({ id: model.id !== undefined ? model.id : model.deviceId,
                                   displayName: model.displayName, platform: model.platform,
                                   online: model.online, busy: model.busy,
                                   localDevice: model.isLocalDevice, statusLabel: model.statusLabel,
                                   lastSeenLabel: model.lastSeenLabel,
                                   screenCapture: model.screenCapture, canConnect: model.canConnect,
                                   diagnosticReason: model.diagnosticReason })
                        compact: root.compact
                        mobile: root.mobile
                    }
                }
                Text {
                    Layout.fillWidth: true
                    visible: root.account && root.account.errorMessage.length > 0
                    text: root.account ? root.account.errorMessage : ""
                    color: Theme.danger
                    font.pixelSize: 12
                    wrapMode: Text.Wrap
                }
            }
        }
    }

    Connections {
        target: root.account
        function onPasswordInputConsumed() { passwordField.text = "" }
    }
}
