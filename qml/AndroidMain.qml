import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
// Qt 6.6 cross-build qmllint sees both the host and Android copies of this
// module and otherwise reports their identical types as ambiguous.
// qmllint disable import
import QtQuick.Dialogs
// qmllint enable import
import PlaDesk
import "components"

// sessionController and keyboardCapture are supplied by C++.
// qmllint disable unqualified
// qmllint disable deferred-property-id

ApplicationWindow {
    id: window
    width: 412
    height: 820
    visible: true
    title: sessionController.sessionVisible
           ? "PlaDesk — " + sessionController.activeHost
           : agentSessionVisible ? "PlaDesk — " + agentPeerName : "PlaDesk"
    color: Theme.background

    property var accountController: typeof agentAccountController === "undefined"
                                    ? null : agentAccountController
    property var deviceSessionController: typeof agentSessionController === "undefined"
                                          ? null : agentSessionController
    property var agentRuntime: typeof agentRemoteRuntime === "undefined" ? null : agentRemoteRuntime
    property var fileTransfer: typeof agentFileTransfer === "undefined" ? null : agentFileTransfer
    property var updater: typeof updateController === "undefined" ? null : updateController
    property int fileTransferPanelRequest: 0
    property int fileTransferPanelCloseRequest: 0
    property bool fileTransferPanelVisible: false
    readonly property string appVersion: typeof remoteAppVersion === "undefined"
                                         ? "" : String(remoteAppVersion)
    // Open on the account device center; RDP remains available from the mode switch.
    property int connectionMode: 1
    property bool agentSessionDismissed: false
    readonly property bool agentSessionVisible: !!deviceSessionController
                                              && !!agentRuntime
                                              && !!deviceSessionController.active
                                              && !!agentRuntime.ready
                                              && !!agentRuntime.receiving
    readonly property bool agentSessionPresented: agentSessionVisible && !agentSessionDismissed
    readonly property string agentPeerName: deviceSessionController
                                            && deviceSessionController.peerDeviceName !== undefined
                                            ? String(deviceSessionController.peerDeviceName)
                                            : "远程设备"

    property string selectedProfileId: ""
    property bool selectedProfileHasStoredPassword: false
    property bool loadingProfile: false
    property string certificateHost: ""
    property int certificatePort: 0
    property string certificateFingerprint: ""
    property bool certificateChanged: false
    property int selectedResolutionIndex: 1
    property int selectedScaleIndex: 0
    property bool sessionToolsVisible: true
    property bool keyboardPanelVisible: false
    property string pendingDisconnectKind: ""
    readonly property bool compactLandscape: width >= 700 && width > height

    readonly property var resolutionOptions: [
        { "label": "自适应屏幕", "width": 0, "height": 0 },
        { "label": "1280 × 720", "width": 1280, "height": 720 },
        { "label": "1600 × 900", "width": 1600, "height": 900 },
        { "label": "1920 × 1080", "width": 1920, "height": 1080 },
        { "label": "2560 × 1440（2K / QHD）", "width": 2560, "height": 1440 },
        { "label": "3840 × 2160（4K / UHD）", "width": 3840, "height": 2160 }
    ]
    readonly property var scaleOptions: [
        { "label": "100%（原始）", "value": 100 },
        { "label": "125%", "value": 125 },
        { "label": "150%（推荐 2K）", "value": 150 },
        { "label": "175%", "value": 175 },
        { "label": "200%（推荐 4K）", "value": 200 },
        { "label": "250%", "value": 250 },
        { "label": "300%", "value": 300 }
    ]

    function adaptiveRemoteSize() {
        const ratio = Math.max(1, Math.min(2, Screen.devicePixelRatio))
        const viewportWidth = remoteFrame.width > 0 ? remoteFrame.width : window.width
        const viewportHeight = remoteFrame.height > 0 ? remoteFrame.height : window.height
        const width = Math.max(640, Math.min(1920,
                            Math.floor(viewportWidth * ratio / 2) * 2))
        const height = Math.max(480, Math.min(1080,
                             Math.floor(viewportHeight * ratio)))
        return Qt.size(width, height)
    }

    function selectedRemoteSize() {
        const option = resolutionOptions[selectedResolutionIndex]
        if (option.width > 0)
            return Qt.size(option.width, option.height)
        return adaptiveRemoteSize()
    }

    function selectedRemoteScale() {
        return scaleOptions[selectedScaleIndex].value
    }

    // Do not infer desktop resolution from the video surface or its adaptive
    // stream scale; only a confirmed SessionState is presented to the user.
    function agentSessionStateText() {
        if (!agentRuntime || !agentRuntime.sessionStateConfirmed)
            return "桌面模式：等待远端确认"
        const mode = agentRuntime.actualDisplayMode === "physical-mirror"
                   ? "物理镜像" : agentRuntime.actualDisplayMode === "virtual-display"
                   ? "虚拟显示器" : "未知"
        const resolution = agentRuntime.actualDesktopWidth > 0
                         && agentRuntime.actualDesktopHeight > 0
                         ? agentRuntime.actualDesktopWidth + " × " + agentRuntime.actualDesktopHeight
                         : "未知"
        const desktop = agentRuntime.actualDesktopState === "interactive" ? "交互桌面"
                      : agentRuntime.actualDesktopState === "locked" ? "已锁定"
                      : agentRuntime.actualDesktopState === "secure-desktop" ? "安全桌面"
                      : agentRuntime.actualDesktopState === "disconnected" ? "已断开" : "未知"
        const stream = agentRuntime.actualStreamWidth > 0
                     ? " · 码流 " + agentRuntime.actualStreamWidth + " × "
                       + agentRuntime.actualStreamHeight : ""
        const error = agentRuntime.sessionErrorCode === "virtual-display-unavailable"
                    ? " · 虚拟显示器不可用"
                    : agentRuntime.sessionErrorCode === "display-mode-apply-failed"
                    ? " · 显示模式切换失败"
                    : agentRuntime.sessionErrorCode === "stream-scale-unavailable"
                    ? " · 码流缩放不可用"
                    : agentRuntime.sessionErrorCode.length > 0 ? " · 配置未获远端支持" : ""
        return "桌面模式：" + mode + " · 实际分辨率：" + resolution
             + " · 桌面状态：" + desktop + stream + error
    }

    function connectNow() {
        const size = selectedRemoteSize()
        sessionController.connectToHost(
            hostField.text, Number(portField.text), usernameField.text,
            passwordField.text, domainField.text, rememberCheck.checked,
            selectedProfileId, size.width, size.height, selectedRemoteScale())
    }

    function clearSelectedProfile() {
        if (loadingProfile)
            return
        selectedProfileId = ""
        selectedProfileHasStoredPassword = false
    }

    function certificateEndpointLabel() {
        const host = certificateHost.indexOf(":") >= 0
                   && certificateHost[0] !== "["
                   ? "[" + certificateHost + "]" : certificateHost
        return host + ":" + certificatePort
    }

    function requestDisconnect(kind) {
        pendingDisconnectKind = kind
        disconnectDialog.open()
    }

    onAgentSessionVisibleChanged: {
        if (!agentSessionVisible)
            agentSessionDismissed = false
    }

    Timer {
        id: orientationResizeTimer
        interval: 450
        repeat: false
        onTriggered: {
            if (sessionController.active && window.selectedResolutionIndex === 0) {
                const size = window.adaptiveRemoteSize()
                sessionController.requestRemoteDisplay(
                    size.width, size.height, window.selectedRemoteScale())
            }
        }
    }

    Connections {
        target: sessionController

        function onCertificateChallenge(host, port, fingerprint, changed) {
            window.certificateHost = host
            window.certificatePort = port
            window.certificateFingerprint = fingerprint
            window.certificateChanged = changed
            certificateDialog.open()
        }

        function onProfileSelected(id, host, port, username, domain, hasStoredPassword) {
            window.loadingProfile = true
            hostField.text = host
            portField.text = String(port)
            usernameField.text = username
            domainField.text = domain
            passwordField.text = ""
            rememberCheck.checked = true
            window.selectedProfileId = id
            window.selectedProfileHasStoredPassword = hasStoredPassword
            window.loadingProfile = false
            profilesPopup.close()
        }

        function onPasswordInputConsumed() { passwordField.text = "" }
        function onEndpointNormalized(host, port) {
            window.loadingProfile = true
            hostField.text = host
            portField.text = String(port)
            window.loadingProfile = false
        }
        function onProfileRemoved(id) {
            if (id === window.selectedProfileId)
                window.clearSelectedProfile()
        }
        function onProfileSaved(id, hasStoredPassword) {
            window.selectedProfileId = id
            window.selectedProfileHasStoredPassword = hasStoredPassword
        }
        function onProfileCredentialStateChanged(id, hasStoredPassword) {
            if (id === window.selectedProfileId)
                window.selectedProfileHasStoredPassword = hasStoredPassword
        }
        function onStateChanged() {
            if (!sessionController.sessionVisible) {
                window.keyboardPanelVisible = false
                window.sessionToolsVisible = true
            }
        }
    }

    onActiveChanged: {
        if (!active) {
            window.keyboardPanelVisible = false
        } else if (sessionController.sessionVisible) {
            remoteFrame.forceActiveFocus()
            orientationResizeTimer.restart()
        }
    }

    onClosing: function(close) {
        if (sessionResolutionPopup.opened) {
            close.accepted = false
            sessionResolutionPopup.close()
        } else if (profilesPopup.opened) {
            close.accepted = false
            profilesPopup.close()
        } else if (agentDetailsPopup.opened) {
            close.accepted = false
            agentDetailsPopup.close()
        } else if (fileTransferPanelVisible) {
            close.accepted = false
            ++fileTransferPanelCloseRequest
        } else if (keyboardPanelVisible) {
            close.accepted = false
            keyboardPanelVisible = false
            remoteFrame.forceActiveFocus()
        } else if (sessionController.sessionVisible) {
            close.accepted = false
            requestDisconnect("rdp")
        } else if (agentSessionPresented) {
            close.accepted = false
            agentSessionDismissed = true
        } else if (agentSessionVisible) {
            close.accepted = false
            requestDisconnect("agent")
        }
    }

    StackLayout {
        anchors.fill: parent
        currentIndex: sessionController.sessionVisible ? 2
                      : window.agentSessionPresented ? 3 : window.connectionMode

        Item {
            id: connectionPage

            Flickable {
                anchors.fill: parent
                contentWidth: width
                contentHeight: Math.max(height, connectionContent.implicitHeight
                                                + (window.compactLandscape ? 24 : 48))
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar {
                    id: connectionScrollBar
                    policy: ScrollBar.AsNeeded
                    width: 10
                    contentItem: Rectangle {
                        implicitWidth: 4
                        radius: 3
                        color: connectionScrollBar.pressed || connectionScrollBar.hovered
                               ? Theme.accent : Theme.border
                    }
                    background: Item {}
                }

                ColumnLayout {
                    id: connectionContent
                    width: Math.min(window.compactLandscape ? 680 : 520,
                                    parent.width - 32)
                    anchors.horizontalCenter: parent.horizontalCenter
                    y: window.compactLandscape ? 14 : 28
                    spacing: window.compactLandscape ? 12 : 18

                    RowLayout {
                        Layout.fillWidth: true
                        spacing: 12

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 3
                            Text {
                                text: "PlaDesk"
                                color: Theme.text
                                font.pixelSize: window.compactLandscape ? 24 : 28
                                font.weight: Font.DemiBold
                            }
                            Text {
                                text: qsTr("Android 远程桌面")
                                color: Theme.textMuted
                                font.pixelSize: 13
                            }
                        }

                        Button {
                            id: profilesButton
                            implicitWidth: 94
                            implicitHeight: window.compactLandscape ? 34 : 38
                            enabled: !sessionController.credentialBusy
                            text: qsTr("已保存 · ") + sessionController.profileCount
                            Accessible.name: qsTr("打开已保存连接")
                            onClicked: profilesPopup.open()
                            contentItem: Text {
                                text: profilesButton.text
                                color: profilesButton.enabled ? Theme.accentHover : Theme.textMuted
                                font.pixelSize: 12
                                font.weight: Font.Medium
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            background: Rectangle {
                                radius: Theme.radiusSmall
                                color: profilesButton.down ? "#263754" : Theme.surfaceRaised
                                border.width: 1
                                border.color: Theme.border
                            }
                        }
                    }

                    ConnectionModeSwitch {
                        Layout.alignment: Qt.AlignHCenter
                        currentMode: window.connectionMode
                        compact: window.compactLandscape
                        onModeRequested: function(mode) { window.connectionMode = mode }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: mobileForm.implicitHeight
                                        + (window.compactLandscape ? 24 : 36)
                        radius: Theme.radius
                        color: Theme.surface
                        border.width: 1
                        border.color: Theme.border

                        GridLayout {
                            id: mobileForm
                            anchors.fill: parent
                            anchors.margins: window.compactLandscape ? 12 : 18
                            columns: window.compactLandscape ? 2 : 1
                            columnSpacing: window.compactLandscape ? 12 : 0
                            rowSpacing: window.compactLandscape ? 10 : 14

                            LabeledField {
                                id: hostField
                                Layout.fillWidth: true
                                Layout.columnSpan: mobileForm.columns
                                dense: window.compactLandscape
                                label: "主机或 IP"
                                placeholderText: qsTr("192.168.1.10 或 host:端口")
                                field.onTextEdited: window.clearSelectedProfile()
                                field.onAccepted: usernameField.field.forceActiveFocus()
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                Layout.columnSpan: mobileForm.columns
                                spacing: 10
                                LabeledField {
                                    id: usernameField
                                    Layout.fillWidth: true
                                    dense: window.compactLandscape
                                    label: "用户名"
                                    placeholderText: qsTr("远端账户")
                                    field.onTextEdited: window.clearSelectedProfile()
                                    field.onAccepted: passwordField.field.forceActiveFocus()
                                }
                                LabeledField {
                                    id: portField
                                    Layout.preferredWidth: 92
                                    dense: window.compactLandscape
                                    label: "端口"
                                    text: "3389"
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    validator: IntValidator { bottom: 1; top: 65535 }
                                    field.onTextEdited: window.clearSelectedProfile()
                                }
                            }

                            LabeledField {
                                id: passwordField
                                Layout.fillWidth: true
                                dense: window.compactLandscape
                                label: "密码"
                                placeholderText: window.selectedProfileHasStoredPassword
                                                 ? "留空使用系统安全保存的密码"
                                                 : "输入远端账户密码"
                                echoMode: TextInput.Password
                                inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData
                                                  | Qt.ImhNoPredictiveText
                                field.onAccepted: window.connectNow()
                            }

                            LabeledField {
                                id: domainField
                                Layout.fillWidth: true
                                dense: window.compactLandscape
                                label: "域（可选）"
                                placeholderText: qsTr("例如 CORP")
                                field.onTextEdited: window.clearSelectedProfile()
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: window.compactLandscape ? 5 : 7
                                Text {
                                    text: qsTr("远端分辨率")
                                    color: Theme.textMuted
                                    font.pixelSize: window.compactLandscape ? 12 : 13
                                    font.weight: Font.Medium
                                }
                                ComboBox {
                                    id: resolutionCombo
                                    Layout.fillWidth: true
                                    implicitHeight: window.compactLandscape ? 38 : 44
                                    model: window.resolutionOptions
                                    currentIndex: window.selectedResolutionIndex
                                    displayText: window.resolutionOptions[currentIndex].label
                                    leftPadding: 13
                                    rightPadding: 40
                                    onActivated: window.selectedResolutionIndex = index
                                    contentItem: Text {
                                        leftPadding: resolutionCombo.leftPadding
                                        rightPadding: resolutionCombo.rightPadding
                                        text: resolutionCombo.displayText
                                        color: Theme.text
                                        font.pixelSize: 14
                                        verticalAlignment: Text.AlignVCenter
                                        elide: Text.ElideRight
                                    }
                                    indicator: Text {
                                        x: resolutionCombo.width - width - 15
                                        y: Math.round((resolutionCombo.height - height) / 2) - 1
                                        text: "⌄"
                                        color: Theme.textMuted
                                        font.pixelSize: 18
                                    }
                                    background: Rectangle {
                                        color: Theme.field
                                        radius: Theme.radiusSmall
                                        border.width: 1
                                        border.color: resolutionCombo.activeFocus
                                                      ? Theme.borderFocus : Theme.border
                                    }
                                    popup: Popup {
                                        y: resolutionCombo.height + 5
                                        width: resolutionCombo.width
                                        implicitHeight: resolutionList.implicitHeight + 10
                                        padding: 5
                                        closePolicy: Popup.CloseOnEscape
                                                     | Popup.CloseOnPressOutside
                                        contentItem: ListView {
                                            id: resolutionList
                                            clip: true
                                            implicitHeight: Math.min(contentHeight,
                                                                     window.compactLandscape
                                                                     ? 168 : 252)
                                            model: window.resolutionOptions.length
                                            currentIndex: resolutionCombo.highlightedIndex
                                            boundsBehavior: Flickable.StopAtBounds
                                            ScrollIndicator.vertical: ScrollIndicator {}
                                            delegate: ItemDelegate {
                                                id: resolutionDelegate
                                                required property int index
                                                width: resolutionList.width
                                                height: 42
                                                onClicked: {
                                                    resolutionCombo.currentIndex = index
                                                    window.selectedResolutionIndex = index
                                                    resolutionCombo.popup.close()
                                                }
                                                contentItem: Text {
                                                    text: window.resolutionOptions[
                                                              resolutionDelegate.index].label
                                                    color: Theme.text
                                                    font.pixelSize: 13
                                                    font.weight: resolutionDelegate.index
                                                                 === resolutionCombo.currentIndex
                                                                 ? Font.DemiBold : Font.Normal
                                                    verticalAlignment: Text.AlignVCenter
                                                }
                                                background: Rectangle {
                                                    radius: 6
                                                    color: resolutionDelegate.down
                                                           ? "#263754"
                                                           : resolutionDelegate.index
                                                             === resolutionCombo.currentIndex
                                                             ? Theme.surface : "transparent"
                                                }
                                            }
                                        }
                                        background: Rectangle {
                                            color: Theme.surfaceRaised
                                            radius: Theme.radiusSmall
                                            border.width: 1
                                            border.color: Theme.border
                                        }
                                    }
                                }
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: window.compactLandscape ? 5 : 7
                                Text {
                                    text: qsTr("界面大小（兼容放大）")
                                    color: Theme.textMuted
                                    font.pixelSize: window.compactLandscape ? 12 : 13
                                    font.weight: Font.Medium
                                }
                                ComboBox {
                                    id: scaleCombo
                                    Layout.fillWidth: true
                                    implicitHeight: window.compactLandscape ? 38 : 44
                                    model: window.scaleOptions
                                    currentIndex: window.selectedScaleIndex
                                    displayText: window.scaleOptions[currentIndex].label
                                    leftPadding: 13
                                    rightPadding: 40
                                    Accessible.name: qsTr("初始远端显示缩放")
                                    onActivated: window.selectedScaleIndex = index
                                    contentItem: Text {
                                        leftPadding: scaleCombo.leftPadding
                                        rightPadding: scaleCombo.rightPadding
                                        text: scaleCombo.displayText
                                        color: Theme.text
                                        font.pixelSize: 14
                                        verticalAlignment: Text.AlignVCenter
                                        elide: Text.ElideRight
                                    }
                                    indicator: Text {
                                        x: scaleCombo.width - width - 15
                                        y: Math.round((scaleCombo.height - height) / 2) - 1
                                        text: "⌄"
                                        color: Theme.textMuted
                                        font.pixelSize: 18
                                    }
                                    background: Rectangle {
                                        color: Theme.field
                                        radius: Theme.radiusSmall
                                        border.width: 1
                                        border.color: scaleCombo.activeFocus
                                                      ? Theme.borderFocus : Theme.border
                                    }
                                    popup: Popup {
                                        y: scaleCombo.height + 5
                                        width: scaleCombo.width
                                        implicitHeight: scaleList.implicitHeight + 10
                                        padding: 5
                                        closePolicy: Popup.CloseOnEscape
                                                     | Popup.CloseOnPressOutside
                                        contentItem: ListView {
                                            id: scaleList
                                            clip: true
                                            implicitHeight: Math.min(contentHeight,
                                                                     window.compactLandscape
                                                                     ? 168 : 252)
                                            model: window.scaleOptions.length
                                            currentIndex: scaleCombo.highlightedIndex
                                            boundsBehavior: Flickable.StopAtBounds
                                            ScrollIndicator.vertical: ScrollIndicator {}
                                            delegate: ItemDelegate {
                                                id: scaleDelegate
                                                required property int index
                                                width: scaleList.width
                                                height: 42
                                                onClicked: {
                                                    scaleCombo.currentIndex = index
                                                    window.selectedScaleIndex = index
                                                    scaleCombo.popup.close()
                                                }
                                                contentItem: Text {
                                                    text: window.scaleOptions[
                                                              scaleDelegate.index].label
                                                    color: Theme.text
                                                    font.pixelSize: 13
                                                    font.weight: scaleDelegate.index
                                                                 === scaleCombo.currentIndex
                                                                 ? Font.DemiBold : Font.Normal
                                                    verticalAlignment: Text.AlignVCenter
                                                }
                                                background: Rectangle {
                                                    radius: 6
                                                    color: scaleDelegate.down ? "#263754"
                                                           : scaleDelegate.index
                                                             === scaleCombo.currentIndex
                                                             ? Theme.surface : "transparent"
                                                }
                                            }
                                        }
                                        background: Rectangle {
                                            color: Theme.surfaceRaised
                                            radius: Theme.radiusSmall
                                            border.width: 1
                                            border.color: Theme.border
                                        }
                                    }
                                }
                            }

                            AppCheckBox {
                                id: rememberCheck
                                Layout.fillWidth: true
                                Layout.columnSpan: mobileForm.columns
                                dense: window.compactLandscape
                                checked: true
                                enabled: sessionController.credentialStoreAvailable
                                text: sessionController.credentialStoreAvailable
                                      ? "保存连接和密码" : "系统安全凭据库不可用"
                            }

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.columnSpan: mobileForm.columns
                                implicitHeight: errorText.implicitHeight + 20
                                visible: sessionController.errorMessage.length > 0
                                radius: Theme.radiusSmall
                                color: "#321820"
                                border.width: 1
                                border.color: Theme.danger
                                Text {
                                    id: errorText
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    text: sessionController.errorMessage
                                    color: "#FFB7C0"
                                    font.pixelSize: 12
                                    wrapMode: Text.Wrap
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                Layout.columnSpan: mobileForm.columns
                                spacing: 10
                                StatusPill {
                                    Layout.fillWidth: true
                                    compact: window.compactLandscape
                                    text: sessionController.stateLabel
                                    dotColor: sessionController.state === SessionController.Failed
                                              ? Theme.danger
                                              : sessionController.state === SessionController.Connected
                                                ? Theme.success : Theme.textMuted
                                }
                                AppButton {
                                    compact: window.compactLandscape
                                    touchFriendly: true
                                    visible: sessionController.state === SessionController.Connecting
                                             || sessionController.state === SessionController.CertificateReview
                                             || sessionController.state === SessionController.Disconnecting
                                    text: qsTr("取消")
                                    enabled: sessionController.state !== SessionController.Disconnecting
                                    onClicked: sessionController.disconnectFromHost()
                                }
                                AppButton {
                                    id: connectButton
                                    compact: window.compactLandscape
                                    touchFriendly: true
                                    visible: sessionController.state !== SessionController.Connecting
                                             && sessionController.state !== SessionController.CertificateReview
                                             && sessionController.state !== SessionController.Disconnecting
                                    Layout.preferredWidth: 112
                                    primary: true
                                    text: qsTr("连接")
                                    enabled: !sessionController.credentialBusy
                                    onClicked: window.connectNow()
                                }
                            }
                        }
                    }

                    Text {
                        Layout.fillWidth: true
                        visible: !window.compactLandscape
                        text: qsTr("单指点击和拖动 · 双指滚动 · 双指轻点右键")
                        color: Theme.textMuted
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                    }
                }
            }
        }

        AgentDashboard {
            account: window.accountController
            agentSession: window.deviceSessionController
            updater: window.updater
            appVersion: window.appVersion
            compact: window.compactLandscape
            mobile: true
            onRdpRequested: window.connectionMode = 0
            onResumeSessionRequested: window.agentSessionDismissed = false
        }

        Item {
            id: sessionPage

            RemoteFrame {
                id: remoteFrame
                anchors.fill: parent
                session: sessionController
                focus: true
                onWidthChanged: orientationResizeTimer.restart()
                onHeightChanged: orientationResizeTimer.restart()
            }

            Rectangle {
                visible: !remoteFrame.hasFrame
                anchors.centerIn: parent
                width: Math.min(parent.width - 40, loadingColumn.implicitWidth + 44)
                height: loadingColumn.implicitHeight + 36
                radius: Theme.radius
                color: "#E6121824"
                border.width: 1
                border.color: Theme.border
                Column {
                    id: loadingColumn
                    anchors.centerIn: parent
                    spacing: 8
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: sessionController.stateLabel
                        color: Theme.text
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: qsTr("正在等待远端画面")
                        color: Theme.textMuted
                        font.pixelSize: 12
                    }
                }
            }

            Rectangle {
                id: qualityNotice
                visible: sessionController.networkMessage.length > 0
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: 12
                width: Math.min(parent.width - 24, qualityText.implicitWidth + 28)
                height: qualityText.implicitHeight + 16
                radius: height / 2
                color: "#E62A2212"
                border.width: 1
                border.color: Theme.warning
                z: 8
                Text {
                    id: qualityText
                    anchors.centerIn: parent
                    width: Math.min(implicitWidth, sessionPage.width - 52)
                    text: sessionController.networkMessage
                    color: "#FFD58A"
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                }
            }

            Rectangle {
                id: inputPanel
                visible: window.keyboardPanelVisible
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: mobileToolbar.top
                height: 58
                color: "#F0121824"
                border.width: 1
                border.color: Theme.border
                z: 12

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 7

                    TextField {
                        id: remoteTextInput
                        Layout.fillWidth: true
                        implicitHeight: 42
                        placeholderText: qsTr("输入文字到远端")
                        color: Theme.text
                        inputMethodHints: Qt.ImhNoAutoUppercase
                        onTextEdited: {
                            if (text.length > 0) {
                                sessionController.sendText(text)
                                text = ""
                            }
                        }
                        Keys.onPressed: function(event) {
                            if (event.key === Qt.Key_Backspace || event.key === Qt.Key_Enter
                                    || event.key === Qt.Key_Return) {
                                sessionController.sendRemoteKey(event.key)
                                event.accepted = true
                            }
                        }
                        background: Rectangle {
                            color: Theme.field
                            radius: Theme.radiusSmall
                            border.width: 1
                            border.color: remoteTextInput.activeFocus
                                          ? Theme.borderFocus : Theme.border
                        }
                    }
                    AppButton {
                        implicitWidth: 48
                        text: "⌫"
                        Accessible.name: qsTr("发送退格键")
                        onClicked: sessionController.sendRemoteKey(Qt.Key_Backspace)
                    }
                    AppButton {
                        implicitWidth: 48
                        text: "↵"
                        Accessible.name: qsTr("发送回车键")
                        onClicked: sessionController.sendRemoteKey(Qt.Key_Return)
                    }
                }
            }

            Rectangle {
                id: mobileToolbar
                visible: window.sessionToolsVisible
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: window.compactLandscape ? 54 : 62
                color: "#F0121824"
                border.width: 1
                border.color: Theme.border
                z: 11

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 8
                    anchors.rightMargin: 8
                    spacing: 4

                    Repeater {
                        model: [
                            { "label": "键盘", "accessible": "显示远端输入键盘", "action": "keyboard" },
                            { "label": "安全键", "accessible": "向远端发送 Ctrl Alt Delete", "action": "cad" },
                            { "label": "画质", "accessible": "调整远端分辨率", "action": "resolution" },
                            { "label": "断开", "accessible": "断开远程会话", "action": "disconnect" },
                            { "label": "收起", "accessible": "收起远控工具栏", "action": "hide" }
                        ]
                        delegate: MobileToolButton {
                            id: sessionToolButton
                            required property var modelData
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            text: modelData.label
                            iconName: modelData.action === "keyboard" ? "keyboard"
                                      : modelData.action === "cad" ? "shield"
                                      : modelData.action === "resolution" ? "display"
                                      : modelData.action === "disconnect" ? "disconnect"
                                      : "collapse"
                            danger: modelData.action === "disconnect"
                            Accessible.name: modelData.accessible
                            onClicked: {
                                if (modelData.action === "keyboard") {
                                    window.keyboardPanelVisible = !window.keyboardPanelVisible
                                    if (window.keyboardPanelVisible) {
                                        remoteTextInput.forceActiveFocus()
                                    } else {
                                        remoteFrame.forceActiveFocus()
                                    }
                                } else if (modelData.action === "cad") {
                                    sessionController.sendCtrlAltDelete()
                                } else if (modelData.action === "resolution") {
                                    sessionResolutionPopup.open()
                                } else if (modelData.action === "disconnect") {
                                    window.requestDisconnect("rdp")
                                } else {
                                    window.keyboardPanelVisible = false
                                    window.sessionToolsVisible = false
                                    remoteFrame.forceActiveFocus()
                                }
                            }
                        }
                    }
                }
            }

            Button {
                visible: !window.sessionToolsVisible
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 12
                implicitWidth: 48
                implicitHeight: 48
                z: 12
                Accessible.name: qsTr("显示远控工具栏")
                onClicked: window.sessionToolsVisible = true
                contentItem: Text {
                    text: "•••"
                    color: Theme.text
                    font.pixelSize: 16
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
                background: Rectangle {
                    radius: 24
                    color: "#E6182131"
                    border.width: 1
                    border.color: Theme.border
                }
            }
        }

        Item {
            id: agentSessionPage
            visible: window.agentSessionPresented

            Rectangle {
                anchors.fill: parent
                color: "#05070B"
                RemoteFrame {
                    id: agentRemoteFrame
                    anchors.fill: parent
                    agentRuntime: window.agentRuntime
                    focus: window.agentSessionPresented
                    onVisibleChanged: if (visible) forceActiveFocus()
                }

                Rectangle {
                    visible: window.agentRuntime.actualDesktopState === "disconnected"
                             || ((window.agentRuntime.actualDesktopState === "locked"
                                  || window.agentRuntime.actualDesktopState === "secure-desktop")
                                 && !window.agentRuntime.secureDesktopAvailable)
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 36, 390)
                    height: mobileLockedLayout.implicitHeight + 28
                    radius: Theme.radius
                    color: "#F0121824"
                    border.width: 1
                    border.color: Theme.warning
                    z: 6
                    Column {
                        id: mobileLockedLayout
                        anchors.fill: parent
                        anchors.margins: 14
                        spacing: 6
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: parent.width
                            text: window.agentRuntime.actualDesktopState === "locked"
                                  ? "远端电脑已锁定"
                                  : window.agentRuntime.actualDesktopState === "secure-desktop"
                                    ? "远端处于安全桌面"
                                    : "远端桌面会话已断开"
                            color: Theme.text
                            font.pixelSize: 16
                            font.weight: Font.DemiBold
                            horizontalAlignment: Text.AlignHCenter
                        }
                        Text {
                            anchors.horizontalCenter: parent.horizontalCenter
                            width: parent.width
                            text: window.agentRuntime.actualDesktopState === "disconnected"
                                  ? "PlaDesk 正在等待被控端的交互会话恢复。"
                                  : "当前连接由前台兼容模式接管，未接入主机服务安全桌面；请在被控端安装或重启 PlaDesk Host 服务后重新连接。"
                            color: Theme.textMuted
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignHCenter
                        }
                    }
                }
            }

            Rectangle {
                visible: !agentRemoteFrame.hasFrame
                anchors.centerIn: parent
                width: Math.min(parent.width - 40, agentLoading.implicitWidth + 40)
                height: agentLoading.implicitHeight + 32
                radius: Theme.radius
                color: "#E6121824"
                border.width: 1
                border.color: Theme.border
                Column {
                    id: agentLoading
                    anchors.centerIn: parent
                    spacing: 7
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: window.deviceSessionController.reconnecting ? "正在重新连接"
                              : window.deviceSessionController.failed ? "连接失败"
                              : "正在准备远程画面"
                        color: Theme.text
                        font.pixelSize: 15
                        font.weight: Font.DemiBold
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        width: Math.min(implicitWidth, agentSessionPage.width - 72)
                        text: window.agentRuntime.diagnostic.length > 0
                              ? window.agentRuntime.diagnostic
                              : String(window.deviceSessionController.status)
                        color: window.deviceSessionController.failed ? Theme.danger : Theme.textMuted
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
            }

            Rectangle {
                id: agentStatusChip
                visible: agentRemoteFrame.hasFrame
                anchors.top: parent.top
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.topMargin: 12
                width: Math.min(parent.width - 24, agentStatusText.implicitWidth + 28)
                height: 36
                radius: height / 2
                color: "#E6182131"
                border.width: 1
                border.color: Theme.border
                z: 7

                Text {
                    id: agentStatusText
                    anchors.centerIn: parent
                    width: Math.min(implicitWidth, agentSessionPage.width - 52)
                    text: window.agentPeerName + " · "
                          + window.agentRuntime.actualVideoFps + " FPS · "
                          + (window.agentRuntime.estimatedLatencyMs >= 0
                             ? window.agentRuntime.estimatedLatencyMs + " ms" : "—")
                    color: Theme.text
                    font.pixelSize: 12
                    font.weight: Font.Medium
                    elide: Text.ElideMiddle
                    horizontalAlignment: Text.AlignHCenter
                }
            }

            Rectangle {
                id: agentMobileToolbar
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 62
                color: "#F0121824"
                border.width: 1
                border.color: Theme.border
                z: 5
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 8
                    spacing: 6
                    MobileToolButton {
                        visible: window.agentRuntime.virtualDisplayAvailable
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        iconName: "display"
                        text: window.agentRuntime.actualDisplayMode === "virtual-display"
                              ? "物理屏" : "虚拟屏"
                        Accessible.name: text === "虚拟屏"
                                         ? "切换到远端虚拟显示器"
                                         : "切换到远端物理显示器"
                        onClicked: {
                            const virtualMode = window.agentRuntime.actualDisplayMode
                                                !== "virtual-display"
                            const width = window.agentRuntime.frameWidth > 0
                                        ? window.agentRuntime.frameWidth : 1920
                            const height = window.agentRuntime.frameHeight > 0
                                         ? window.agentRuntime.frameHeight : 1080
                            window.agentRuntime.requestSessionConfiguration(
                                virtualMode ? "virtual-display" : "physical-mirror",
                                width, height, 100, 60)
                        }
                    }
                    MobileToolButton {
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        iconName: "file"
                        text: qsTr("文件")
                        enabled: window.fileTransfer && window.fileTransfer.available
                        Accessible.name: qsTr("打开 Agent 文件传输")
                        onClicked: ++window.fileTransferPanelRequest
                    }
                    MobileToolButton {
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        iconName: "back"
                        text: qsTr("返回")
                        Accessible.name: qsTr("返回设备面板")
                        Accessible.description: qsTr("保持远程连接并返回设备列表")
                        onClicked: window.agentSessionDismissed = true
                    }
                    MobileToolButton {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        iconName: "info"
                        text: qsTr("详情")
                        Accessible.name: qsTr("查看远程会话详情")
                        onClicked: agentDetailsPopup.open()
                    }
                    MobileToolButton {
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        iconName: "disconnect"
                        text: qsTr("断开")
                        danger: true
                        Accessible.name: qsTr("断开 Agent 远程会话")
                        onClicked: window.requestDisconnect("agent")
                    }
                }
            }
        }
    }

    Popup {
        id: agentDetailsPopup
        parent: Overlay.overlay
        modal: true
        width: Math.min(window.width - 24, 520)
        height: Math.min(window.height * 0.64, agentDetailsContent.implicitHeight + 32)
        x: Math.round((window.width - width) / 2)
        y: window.height - height
        padding: 16
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        enter: Transition { NumberAnimation { property: "y"; from: window.height; duration: 180 } }

        background: Rectangle {
            color: Theme.surface
            radius: 18
            border.width: 1
            border.color: Theme.border
        }

        contentItem: ColumnLayout {
            id: agentDetailsContent
            spacing: 10
            RowLayout {
                Layout.fillWidth: true
                Text {
                    Layout.fillWidth: true
                    text: qsTr("会话详情")
                    color: Theme.text
                    font.pixelSize: 18
                    font.weight: Font.DemiBold
                }
                AppButton {
                    text: qsTr("关闭")
                    touchFriendly: true
                    onClicked: agentDetailsPopup.close()
                }
            }
            Text {
                Layout.fillWidth: true
                text: window.agentPeerName
                color: Theme.text
                font.pixelSize: 15
                font.weight: Font.DemiBold
                elide: Text.ElideMiddle
            }
            Text {
                Layout.fillWidth: true
                text: window.agentRuntime
                      ? (window.agentRuntime.hardwareCodec
                         ? window.agentRuntime.codecLabel + " · 硬件编解码"
                         : window.agentRuntime.codecLabel + " · 软件回退") : ""
                color: window.agentRuntime && window.agentRuntime.hardwareCodec
                       ? Theme.success : Theme.warning
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                text: window.agentRuntime ? window.agentSessionStateText() : ""
                color: window.agentRuntime
                       && window.agentRuntime.sessionConfigurationStatus === "rejected"
                       ? Theme.warning : Theme.textMuted
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                text: window.agentRuntime
                      ? window.agentRuntime.videoRouteLabel + " · "
                        + window.agentRuntime.actualVideoFps + " FPS · 估算延迟 "
                        + (window.agentRuntime.estimatedLatencyMs >= 0
                           ? window.agentRuntime.estimatedLatencyMs + " ms" : "—") : ""
                color: Theme.textMuted
                wrapMode: Text.Wrap
            }
            Text {
                Layout.fillWidth: true
                text: window.agentRuntime && window.agentRuntime.nativeGamepadAvailable
                      ? "手柄：远端已启用" : "手柄：远端未启用"
                color: window.agentRuntime && window.agentRuntime.nativeGamepadAvailable
                       ? Theme.success : Theme.textMuted
            }
        }
    }

    Loader {
        id: fileTransferPanelLoader
        active: !!window.fileTransfer
        sourceComponent: Component {
            AgentFileTransferPanel {
                controller: window.fileTransfer
                mobile: true
                openRequest: window.fileTransferPanelRequest
                closeRequest: window.fileTransferPanelCloseRequest
                onOpened: window.fileTransferPanelVisible = true
                onClosed: window.fileTransferPanelVisible = false
                onFileSelectionRequested: agentSendFileDialog.open()
            }
        }
    }

    FileDialog {
        id: agentSendFileDialog
        title: qsTr("选择要发送的文件")
        fileMode: FileDialog.OpenFile
        onAccepted: window.fileTransfer.sendFile(selectedFile)
    }

    Popup {
        id: profilesPopup
        parent: Overlay.overlay
        modal: true
        width: window.width
        height: Math.min(window.height * 0.68, 520)
        x: 0
        y: window.height - height
        padding: 0
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        enter: Transition { NumberAnimation { property: "y"; from: window.height; duration: 180 } }

        background: Rectangle {
            color: Theme.surface
            radius: 18
            border.width: 1
            border.color: Theme.border
        }

        contentItem: ColumnLayout {
            spacing: 0
            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: 58
                Layout.leftMargin: 18
                Layout.rightMargin: 10
                Text {
                    Layout.fillWidth: true
                    text: qsTr("已保存连接")
                    color: Theme.text
                    font.pixelSize: 17
                    font.weight: Font.DemiBold
                }
                AppButton {
                    text: qsTr("关闭")
                    touchFriendly: true
                    onClicked: profilesPopup.close()
                }
            }
            Rectangle { Layout.fillWidth: true; implicitHeight: 1; color: Theme.border }
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: sessionController.profiles
                boundsBehavior: Flickable.StopAtBounds
                delegate: Item {
                    id: profileDelegate
                    required property string profileId
                    required property string displayName
                    required property string host
                    required property int port
                    required property string username
                    required property bool hasStoredPassword
                    width: ListView.view.width
                    height: 76

                    Button {
                        id: selectProfileButton
                        anchors.left: parent.left
                        anchors.right: removeProfileButton.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        onClicked: sessionController.selectProfile(profileDelegate.profileId)
                        contentItem: Column {
                            leftPadding: 18
                            spacing: 4
                            Text {
                                width: parent.width - 18
                                text: profileDelegate.displayName.length > 0
                                      ? profileDelegate.displayName : profileDelegate.host
                                color: Theme.text
                                font.pixelSize: 14
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width - 18
                                text: profileDelegate.host + ":" + profileDelegate.port
                                      + " · " + profileDelegate.username
                                color: Theme.textMuted
                                font.pixelSize: 11
                                elide: Text.ElideMiddle
                            }
                            Text {
                                visible: profileDelegate.hasStoredPassword
                                text: qsTr("密码已保存到系统安全存储")
                                color: Theme.success
                                font.pixelSize: 10
                            }
                        }
                        background: Rectangle {
                            color: selectProfileButton.down ? Theme.surfaceRaised : "transparent"
                        }
                    }
                    AppButton {
                        id: removeProfileButton
                        anchors.right: parent.right
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        implicitWidth: 58
                        text: qsTr("删除")
                        touchFriendly: true
                        danger: true
                        onClicked: sessionController.removeProfile(profileDelegate.profileId)
                    }
                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.margins: 16
                        height: 1
                        color: Theme.border
                    }
                }
            }
        }
    }

    MobileDisplayPopup {
        id: sessionResolutionPopup
        parent: Overlay.overlay
        viewportWidth: window.width
        viewportHeight: window.height
        scaleOptions: window.scaleOptions
        selectedScaleIndex: window.selectedScaleIndex
        resolutionOptions: window.resolutionOptions
        selectedResolutionIndex: window.selectedResolutionIndex
        compatibilityScaling: sessionController.compatibilityScaling
        onScaleRequested: function(index) {
            window.selectedScaleIndex = index
            const size = window.selectedRemoteSize()
            sessionController.requestRemoteDisplay(
                size.width, size.height, window.selectedRemoteScale())
        }
        onResolutionRequested: function(index) {
            window.selectedResolutionIndex = index
            const size = window.selectedRemoteSize()
            sessionController.requestRemoteDisplay(
                size.width, size.height, window.selectedRemoteScale())
        }
    }

    Dialog {
        id: disconnectDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(window.width - 40, 360)
        modal: true
        title: window.pendingDisconnectKind === "agent"
               ? qsTr("断开设备连接？") : qsTr("断开远程会话？")
        standardButtons: Dialog.NoButton
        background: Rectangle {
            color: Theme.surface
            radius: Theme.radius
            border.width: 1
            border.color: Theme.border
        }
        header: Text {
            text: disconnectDialog.title
            color: Theme.text
            font.pixelSize: 18
            font.weight: Font.DemiBold
            padding: 20
        }
        contentItem: Text {
            text: window.pendingDisconnectKind === "agent"
                  ? qsTr("将结束当前设备连接。返回设备列表不会断开连接。")
                  : qsTr("将结束当前连接，已保存的服务器信息不会被删除。")
            color: Theme.textMuted
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
        footer: DialogButtonBox {
            background: Item {}
            AppButton {
                text: qsTr("取消")
                touchFriendly: true
                onClicked: disconnectDialog.close()
            }
            AppButton {
                text: qsTr("断开")
                danger: true
                touchFriendly: true
                onClicked: {
                    disconnectDialog.close()
                    if (window.pendingDisconnectKind === "agent")
                        window.deviceSessionController.disconnect()
                    else
                        sessionController.disconnectFromHost()
                    window.pendingDisconnectKind = ""
                }
            }
        }
    }

    Dialog {
        id: certificateDialog
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(window.width - 32, 500)
        modal: true
        closePolicy: Popup.NoAutoClose
        title: window.certificateChanged ? "服务器证书已变化" : "首次连接此服务器"
        background: Rectangle {
            color: Theme.surface
            radius: Theme.radius
            border.width: 1
            border.color: window.certificateChanged ? Theme.danger : Theme.border
        }
        header: Text {
            text: certificateDialog.title
            color: window.certificateChanged ? Theme.danger : Theme.text
            font.pixelSize: 18
            font.weight: Font.DemiBold
            padding: 20
        }
        contentItem: ColumnLayout {
            spacing: 10
            Text {
                Layout.fillWidth: true
                text: window.certificateChanged
                      ? "指纹与已保存记录不同。请确认服务器证书确实已经更换。"
                      : "请通过可信渠道核对指纹。信任后，相同端点不会再次询问。"
                color: Theme.textMuted
                font.pixelSize: 13
                wrapMode: Text.Wrap
            }
            Text { text: qsTr("服务器端点"); color: Theme.textMuted; font.pixelSize: 11 }
            Text {
                Layout.fillWidth: true
                text: window.certificateEndpointLabel()
                color: Theme.text
                font.pixelSize: 13
                elide: Text.ElideMiddle
            }
            Text { text: qsTr("SHA-256 指纹"); color: Theme.textMuted; font.pixelSize: 11 }
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 76
                color: Theme.field
                radius: Theme.radiusSmall
                border.width: 1
                border.color: Theme.border
                Text {
                    anchors.fill: parent
                    anchors.margins: 10
                    text: window.certificateFingerprint
                    color: Theme.text
                    font.family: "monospace"
                    font.pixelSize: 11
                    wrapMode: Text.WrapAnywhere
                }
            }
        }
        footer: DialogButtonBox {
            background: Item {}
            AppButton {
                text: qsTr("拒绝")
                danger: true
                touchFriendly: true
                onClicked: {
                    certificateDialog.close()
                    sessionController.respondToCertificate(false)
                }
            }
            AppButton {
                text: window.certificateChanged ? "更新信任" : "信任并连接"
                primary: true
                touchFriendly: true
                onClicked: {
                    certificateDialog.close()
                    sessionController.respondToCertificate(true)
                }
            }
        }
    }
}
