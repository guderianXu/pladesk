import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Dialogs
import PlaDesk
import "components"

// sessionController is supplied as a C++ context property at startup.
// qmllint disable unqualified
// Controls intentionally keep ids inside deferred contentItem trees for styling.
// qmllint disable deferred-property-id

ApplicationWindow {
    id: window
    width: 1120
    height: 720
    minimumWidth: 820
    minimumHeight: 560
    visible: true
    title: sessionController.sessionVisible
           ? "PlaDesk — " + sessionController.activeHost
           : agentSessionVisible ? "PlaDesk — " + agentPeerName : "PlaDesk"
    color: Theme.background
    readonly property bool clientWindowChrome: typeof remoteClientWindowChrome !== "undefined"
                                               && !!remoteClientWindowChrome
    readonly property bool deferDesktopMinimize:
        typeof remoteDeferDesktopMinimize !== "undefined"
        && !!remoteDeferDesktopMinimize
    readonly property bool borderlessFullScreenEnabled:
        typeof remoteBorderlessFullScreen !== "undefined"
        && !!remoteBorderlessFullScreen
    readonly property var presentationController:
        typeof windowPresentationController === "undefined"
        ? null : windowPresentationController
    // XWayland compatibility fullscreen stays out of native EWMH fullscreen
    // to avoid Mutter/NVIDIA secondary-output stalls. C++ temporarily changes
    // this managed window to a DOCK type without a strut, allowing it to cover
    // the complete selected output without the mixed-DPI coordinate errors of
    // an override-redirect window.
    flags: clientWindowChrome ? Qt.Window | Qt.FramelessWindowHint : Qt.Window
    header: WindowChrome {
        targetWindow: window
        visible: window.clientWindowChrome && !window.isFullScreen
        height: visible ? implicitHeight : 0
        z: 100
        surfaceColor: Theme.surface
        textColor: Theme.text
        borderColor: Theme.border
        dangerColor: Theme.danger
    }

    // Agent controllers are supplied later; keep the established RDP path usable meanwhile.
    property var accountController: typeof agentAccountController === "undefined"
                                    ? null : agentAccountController
    property var deviceSessionController: typeof agentSessionController === "undefined"
                                          ? null : agentSessionController
    property var agentRuntime: typeof agentRemoteRuntime === "undefined" ? null : agentRemoteRuntime
    property var fileTransfer: typeof agentFileTransfer === "undefined" ? null : agentFileTransfer
    property int fileTransferPanelRequest: 0
    property var updater: typeof updateController === "undefined" ? null : updateController
    readonly property string appVersion: typeof remoteAppVersion === "undefined"
                                         ? "" : String(remoteAppVersion)
    readonly property bool agentAvailable: !!accountController && !!deviceSessionController && !!agentRuntime
    property int connectionMode: agentAvailable ? 1 : 0
    readonly property bool agentSessionVisible: !!deviceSessionController
                                              && !!agentRuntime
                                              && !!deviceSessionController.active
                                              && !!agentRuntime.ready
                                              && !!agentRuntime.receiving
    readonly property string agentPeerName: deviceSessionController
                                            && deviceSessionController.peerDeviceName !== undefined
                                            ? String(deviceSessionController.peerDeviceName)
                                            : "远程设备"

    property string certificateHost: ""
    property int certificatePort: 0
    property string certificateFingerprint: ""
    property bool certificateChanged: false
    property string selectedProfileId: ""
    property bool selectedProfileHasStoredPassword: false
    property bool loadingProfile: false
    property int selectedResolutionIndex: 0
    property int selectedScaleIndex: 0
    property Item resolutionPopupAnchor: null
    property int lastRequestedRemoteWidth: 0
    property int lastRequestedRemoteHeight: 0
    property int lastRequestedRemoteScale: 100
    property bool forceNextRemoteResize: false
    property int visibilityBeforeFullScreen: Window.Windowed
    property bool restoreFullScreenAfterMinimize: false
    property int agentVisibilityBeforeFullScreen: Window.Windowed
    property bool restoreAgentFullScreenAfterMinimize: false
    property bool desktopReturnInProgress: false
    property bool desktopReturnMinimized: false
    property double desktopReturnMinimizedAt: 0
    property bool desktopRestoreObserved: false
    property bool recaptureKeyboardAfterDesktopReturn: false
    // Only the session that entered fullscreen may restore/leave it. Agent
    // background polling must never cancel an active RDP fullscreen window.
    property int fullScreenOwner: 0 // 0: none, 1: RDP, 2: Agent
    property bool fullscreenGeometryRecovery: false
    property bool borderlessFullScreen: false
    property rect geometryBeforeBorderlessFullScreen: Qt.rect(0, 0, 1120, 720)
    property rect pendingBorderlessGeometry: Qt.rect(0, 0, 1120, 720)
    property bool suspendAdaptiveRemoteResize: false
    property bool preservingRemoteDisplayAfterFullScreen: false
    readonly property bool isFullScreen: borderlessFullScreen
                                         || visibility === Window.FullScreen
    readonly property bool compactConnectionLayout: height < 650
    readonly property int adaptiveResizeHysteresis: 32
    readonly property var resolutionOptions: [
        { "label": "适应窗口", "compactLabel": "自适应",
          "remoteWidth": 0, "remoteHeight": 0 },
        { "label": "1280 × 720", "compactLabel": "720p",
          "remoteWidth": 1280, "remoteHeight": 720 },
        { "label": "1600 × 900", "compactLabel": "900p",
          "remoteWidth": 1600, "remoteHeight": 900 },
        { "label": "1920 × 1080", "compactLabel": "1080p",
          "remoteWidth": 1920, "remoteHeight": 1080 },
        { "label": "2560 × 1440（2K / QHD）", "compactLabel": "2K",
          "remoteWidth": 2560, "remoteHeight": 1440 },
        { "label": "3840 × 2160（4K / UHD）", "compactLabel": "4K",
          "remoteWidth": 3840, "remoteHeight": 2160 }
    ]
    readonly property var scaleOptions: [
        { "label": "100%（原始）", "compactLabel": "100%", "value": 100 },
        { "label": "125%", "compactLabel": "125%", "value": 125 },
        { "label": "150%（推荐 2K）", "compactLabel": "150%", "value": 150 },
        { "label": "175%", "compactLabel": "175%", "value": 175 },
        { "label": "200%（推荐 4K）", "compactLabel": "200%", "value": 200 },
        { "label": "250%", "compactLabel": "250%", "value": 250 },
        { "label": "300%", "compactLabel": "300%", "value": 300 }
    ]

    Timer {
        id: remoteResizeDebounce
        interval: 500
        repeat: false
        onTriggered: window.requestSelectedRemoteResolution()
    }

    Timer {
        id: borderlessGeometryApply
        interval: 0
        repeat: false
        onTriggered: {
            window.x = window.pendingBorderlessGeometry.x
            window.y = window.pendingBorderlessGeometry.y
            window.width = window.pendingBorderlessGeometry.width
            window.height = window.pendingBorderlessGeometry.height
        }
    }

    Timer {
        id: remoteFocusRestore
        interval: 0
        repeat: false
        onTriggered: remoteFrame.forceActiveFocus()
    }

    // Minimize after the button's pointer release has completed. XWayland can
    // report a transient Windowed state while leaving FullScreen; the normal
    // restore handler must not immediately reopen PlaDesk during that step.
    Timer {
        id: localDesktopMinimizeDeferred
        interval: 0
        repeat: false
        onTriggered: {
            if (!window.desktopReturnInProgress)
                return
            keyboardCapture.release()
            window.showMinimized()
        }
    }

    Timer {
        id: keyboardRecaptureDeferred
        interval: 100
        repeat: false
        onTriggered: {
            if (!window.recaptureKeyboardAfterDesktopReturn
                    || !window.isFullScreen
                    || window.desktopReturnInProgress)
                return
            if (sessionController.active)
                sessionController.setKeyboardCaptured(true)
            window.recaptureKeyboardAfterDesktopReturn = false
        }
    }

    Timer {
        id: desktopReturnSettleDeferred
        interval: 180
        repeat: false
        onTriggered: {
            if (!window.desktopReturnMinimized
                    || (!window.restoreFullScreenAfterMinimize
                        && !window.restoreAgentFullScreenAfterMinimize))
                return
            if (!window.desktopRestoreObserved) {
                if (window.visibility === Window.Minimized
                        || window.visibility === Window.Hidden)
                    return
                window.desktopRestoreObserved = true
            }
            if (window.visibility === Window.Minimized
                    || window.visibility === Window.Hidden) {
                window.showNormal()
                interval = 80
                restart()
                return
            }
            fullscreenRestoreDeferred.restart()
        }
    }

    Timer {
        id: restoreResizeStabilizer
        interval: 450
        repeat: false
        onTriggered: {
            window.suspendAdaptiveRemoteResize = false
            if (window.forceNextRemoteResize)
                remoteResizeDebounce.restart()
            else
                window.scheduleAdaptiveRemoteResize()
        }
    }

    Timer {
        id: fullscreenExitResizeRelease
        interval: 450
        repeat: false
        onTriggered: {
            window.preservingRemoteDisplayAfterFullScreen = false
            window.suspendAdaptiveRemoteResize = false
        }
    }

    function adaptiveRemoteSize() {
        const availableWidth = (remoteViewport.width > 0
                                ? remoteViewport.width : window.width)
        const availableHeight = (remoteViewport.height > 0
                                 ? remoteViewport.height
                                 : Math.max(480, window.height - 52))
        // Quantize adaptive dimensions so tiny compositor/DPI geometry changes
        // cannot repeatedly rebuild the remote desktop.
        const width = Math.max(640, Math.min(8192, Math.floor(availableWidth / 16) * 16))
        const height = Math.max(480, Math.min(8192, Math.floor(availableHeight / 16) * 16))
        return Qt.size(width, height)
    }

    function agentBitrateText(bitsPerSecond) {
        if (bitsPerSecond >= 1000000)
            return (bitsPerSecond / 1000000).toFixed(bitsPerSecond >= 10000000 ? 0 : 1) + " Mbps"
        return Math.round(bitsPerSecond / 1000) + " kbps"
    }

    function agentBufferedText(bytes) {
        if (bytes >= 1048576)
            return (bytes / 1048576).toFixed(bytes >= 10485760 ? 0 : 1) + " MiB"
        return Math.round(bytes / 1024) + " KiB"
    }

    // This reflects SessionState only.  Adaptive stream scaling is deliberately
    // labelled as a stream property, never as a desktop resolution change.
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

    function selectedRemoteSize() {
        const option = resolutionOptions[selectedResolutionIndex]
        if (option.remoteWidth > 0 && option.remoteHeight > 0)
            return Qt.size(option.remoteWidth, option.remoteHeight)
        return adaptiveRemoteSize()
    }

    function selectedRemoteScale() {
        return scaleOptions[selectedScaleIndex].value
    }

    function certificateEndpointLabel() {
        const displayHost = certificateHost.indexOf(":") >= 0
                          && certificateHost[0] !== "["
                          ? "[" + certificateHost + "]" : certificateHost
        return displayHost + ":" + certificatePort
    }

    function selectRemoteResolution(index, applyNow) {
        if (index < 0 || index >= resolutionOptions.length)
            return
        selectedResolutionIndex = index
        if (applyNow && sessionController.active) {
            forceNextRemoteResize = true
            remoteResizeDebounce.restart()
        }
    }

    function selectRemoteScale(index, applyNow) {
        if (index < 0 || index >= scaleOptions.length)
            return
        selectedScaleIndex = index
        if (applyNow && sessionController.active) {
            forceNextRemoteResize = true
            remoteResizeDebounce.restart()
        }
    }

    function requestSelectedRemoteResolution() {
        if (!sessionController.active || suspendAdaptiveRemoteResize)
            return
        const size = selectedRemoteSize()
        const scale = selectedRemoteScale()
        const forced = forceNextRemoteResize
        forceNextRemoteResize = false
        if (!forced && selectedResolutionIndex === 0
                    && scale === lastRequestedRemoteScale
                    && lastRequestedRemoteWidth > 0
                    && Math.abs(size.width - lastRequestedRemoteWidth)
                       < adaptiveResizeHysteresis
                    && Math.abs(size.height - lastRequestedRemoteHeight)
                       < adaptiveResizeHysteresis)
            return
        if (!forced && size.width === lastRequestedRemoteWidth
                    && size.height === lastRequestedRemoteHeight
                    && scale === lastRequestedRemoteScale)
            return
        lastRequestedRemoteWidth = size.width
        lastRequestedRemoteHeight = size.height
        lastRequestedRemoteScale = scale
        sessionController.requestRemoteDisplay(size.width, size.height, scale)
    }

    function rememberInitialRemoteResolution(size, scale) {
        remoteResizeDebounce.stop()
        forceNextRemoteResize = false
        lastRequestedRemoteWidth = size.width
        lastRequestedRemoteHeight = size.height
        lastRequestedRemoteScale = scale
    }

    function openResolutionPopup(anchor) {
        resolutionPopupAnchor = anchor
        resolutionPopup.open()
    }

    function scheduleAdaptiveRemoteResize() {
        if (!suspendAdaptiveRemoteResize && sessionController.active
                && selectedResolutionIndex === 0)
            remoteResizeDebounce.restart()
    }

    // Mutter/NVIDIA can wedge an entire secondary stage view when an XWayland
    // window repeatedly enters native EWMH fullscreen. In that exact
    // compatibility mode, occupy the selected output with a frameless normal
    // window instead. The Quick scene, GPU context, keyboard grab and dock stay
    // unchanged, while Mutter never creates the fragile fullscreen scan-out
    // transition.
    function requestFullScreenPresentation() {
        if (!borderlessFullScreenEnabled) {
            showFullScreen()
            return
        }
        pendingBorderlessGeometry = Qt.rect(Screen.virtualX, Screen.virtualY,
                                            Screen.width, Screen.height)
        if (window.presentationController)
            window.presentationController.setDockPresentation(true)
        borderlessFullScreen = true
        if (visibility !== Window.Windowed)
            showNormal()
        borderlessGeometryApply.restart()
        raise()
        requestActivate()
    }

    function restoreWindowedPresentation(previousVisibility) {
        const restoreGeometry = geometryBeforeBorderlessFullScreen
        borderlessFullScreen = false
        if (window.presentationController)
            window.presentationController.setDockPresentation(false)
        if (previousVisibility === Window.Maximized) {
            showMaximized()
            return
        }
        showNormal()
        pendingBorderlessGeometry = restoreGeometry
        borderlessGeometryApply.restart()
    }

    function enterFullScreen() {
        if (isFullScreen) {
            if (fullScreenOwner === 0)
                fullScreenOwner = 1
            return
        }
        visibilityBeforeFullScreen = visibility === Window.Maximized
                                     ? Window.Maximized : Window.Windowed
        if (borderlessFullScreenEnabled)
            geometryBeforeBorderlessFullScreen = Qt.rect(x, y, width, height)
        fullScreenOwner = 1
        resolutionPopup.close()
        requestFullScreenPresentation()
        remoteFocusRestore.restart()
    }

    function leaveFullScreen() {
        if (fullScreenOwner !== 1)
            return
        fullScreenOwner = 0
        restoreFullScreenAfterMinimize = false
        localDesktopMinimizeDeferred.stop()
        desktopReturnSettleDeferred.stop()
        keyboardRecaptureDeferred.stop()
        desktopReturnInProgress = false
        desktopReturnMinimized = false
        desktopReturnMinimizedAt = 0
        desktopRestoreObserved = false
        recaptureKeyboardAfterDesktopReturn = false
        remoteResizeDebounce.stop()
        preservingRemoteDisplayAfterFullScreen = selectedResolutionIndex === 0
                                                   && sessionController.active
        suspendAdaptiveRemoteResize = preservingRemoteDisplayAfterFullScreen
        fullscreenExitResizeRelease.stop()
        restoreResizeStabilizer.stop()
        resolutionPopup.close()
        restoreWindowedPresentation(visibilityBeforeFullScreen)
        if (preservingRemoteDisplayAfterFullScreen)
            fullscreenExitResizeRelease.restart()
        else
            scheduleAdaptiveRemoteResize()
        if (sessionController.active)
            remoteFocusRestore.restart()
    }

    function returnToLocalDesktop() {
        resolutionPopup.close()
        remoteResizeDebounce.stop()
        fullscreenRestoreDeferred.stop()
        keyboardRecaptureDeferred.stop()
        desktopReturnSettleDeferred.stop()
        suspendAdaptiveRemoteResize = true
        recaptureKeyboardAfterDesktopReturn = sessionController.keyboardCaptured
        if (recaptureKeyboardAfterDesktopReturn)
            sessionController.setKeyboardCaptured(false)
        keyboardCapture.release()
        restoreFullScreenAfterMinimize = true
        desktopReturnInProgress = true
        desktopReturnMinimized = false
        desktopReturnMinimizedAt = 0
        desktopRestoreObserved = false
        // Restore the ordinary type before minimizing. Full-screen ownership
        // remains set and reapplies the managed DOCK presentation when the
        // user reopens PlaDesk.
        if (borderlessFullScreenEnabled && borderlessFullScreen) {
            borderlessFullScreen = false
            if (window.presentationController)
                window.presentationController.setDockPresentation(false)
        }
        if (deferDesktopMinimize) {
            // XWayland window managers can race a direct FullScreen ->
            // Minimized transition with a stale FullScreen state. Leave the
            // native fullscreen state first, then minimize the settled window.
            showNormal()
            localDesktopMinimizeDeferred.interval = 80
            localDesktopMinimizeDeferred.restart()
        } else {
            showMinimized()
        }
    }

    function enterAgentFullScreen() {
        if (!agentSessionVisible)
            return
        if (isFullScreen) {
            if (fullScreenOwner === 0)
                fullScreenOwner = 2
            return
        }
        agentVisibilityBeforeFullScreen = visibility === Window.Maximized
                                          ? Window.Maximized : Window.Windowed
        if (borderlessFullScreenEnabled)
            geometryBeforeBorderlessFullScreen = Qt.rect(x, y, width, height)
        fullScreenOwner = 2
        requestFullScreenPresentation()
    }

    function leaveAgentFullScreen() {
        if (fullScreenOwner !== 2)
            return
        fullScreenOwner = 0
        restoreAgentFullScreenAfterMinimize = false
        localDesktopMinimizeDeferred.stop()
        desktopReturnSettleDeferred.stop()
        keyboardRecaptureDeferred.stop()
        desktopReturnInProgress = false
        desktopReturnMinimized = false
        desktopReturnMinimizedAt = 0
        desktopRestoreObserved = false
        recaptureKeyboardAfterDesktopReturn = false
        restoreWindowedPresentation(agentVisibilityBeforeFullScreen)
    }

    function returnAgentToLocalDesktop() {
        if (!agentSessionVisible)
            return
        fullscreenRestoreDeferred.stop()
        keyboardRecaptureDeferred.stop()
        desktopReturnSettleDeferred.stop()
        agentRuntime.sendReleaseAll()
        keyboardCapture.release()
        restoreAgentFullScreenAfterMinimize = true
        desktopReturnInProgress = true
        desktopReturnMinimized = false
        desktopReturnMinimizedAt = 0
        desktopRestoreObserved = false
        if (borderlessFullScreenEnabled && borderlessFullScreen) {
            borderlessFullScreen = false
            if (window.presentationController)
                window.presentationController.setDockPresentation(false)
        }
        if (deferDesktopMinimize) {
            showNormal()
            localDesktopMinimizeDeferred.interval = 80
            localDesktopMinimizeDeferred.restart()
        } else {
            showMinimized()
        }
    }

    function reconcileAgentFullScreen() {
        if (fullScreenOwner === 2
                && (!deviceSessionController.active || !agentRuntime.ready))
            leaveAgentFullScreen()
    }

    function restorePendingFullScreen() {
        if (window.visibility === Window.Minimized || window.visibility === Window.Hidden)
            return
        if (fullScreenOwner === 1) {
            if (restoreFullScreenAfterMinimize) {
                if (!desktopReturnMinimized || desktopReturnMinimizedAt <= 0)
                    return
                const remaining = 180 - (Date.now() - desktopReturnMinimizedAt)
                if (remaining > 0) {
                    desktopReturnSettleDeferred.interval = remaining
                    desktopReturnSettleDeferred.restart()
                    return
                }
            }
            const restoring = restoreFullScreenAfterMinimize && desktopReturnMinimized
            if (restoring) {
                restoreFullScreenAfterMinimize = false
                desktopReturnMinimized = false
                desktopReturnMinimizedAt = 0
                desktopRestoreObserved = false
            }
            if (!window.isFullScreen || window.borderlessFullScreenEnabled) {
                requestFullScreenPresentation()
                remoteFocusRestore.restart()
            }
            if (restoring)
                restoreResizeStabilizer.restart()
            if (recaptureKeyboardAfterDesktopReturn)
                keyboardRecaptureDeferred.restart()
        }
        if (fullScreenOwner === 2) {
            if (restoreAgentFullScreenAfterMinimize) {
                if (!desktopReturnMinimized || desktopReturnMinimizedAt <= 0)
                    return
                const remaining = 180 - (Date.now() - desktopReturnMinimizedAt)
                if (remaining > 0) {
                    desktopReturnSettleDeferred.interval = remaining
                    desktopReturnSettleDeferred.restart()
                    return
                }
            }
            if (restoreAgentFullScreenAfterMinimize) {
                restoreAgentFullScreenAfterMinimize = false
                desktopReturnMinimized = false
                desktopReturnMinimizedAt = 0
                desktopRestoreObserved = false
            }
            if (!window.isFullScreen || window.borderlessFullScreenEnabled)
                requestFullScreenPresentation()
        }
    }

    onVisibilityChanged: {
        // WindowPresentationGuard performs one bounded native state round-trip
        // when QtWayland reports FullScreen with stale windowed geometry. Do
        // not race that repair with the normal minimize/restore path.
        if (window["fullscreenGeometryRecovery"])
            return
        // showMinimized() may report Windowed before Minimized on XWayland.
        // This transition belongs to returning to the local desktop and must
        // never be interpreted as a request to restore fullscreen.
        if (desktopReturnInProgress) {
            if (window.visibility === Window.Minimized
                    || window.visibility === Window.Hidden) {
                desktopReturnMinimized = true
                desktopReturnMinimizedAt = Date.now()
                desktopReturnInProgress = false
            }
            return
        }
        if ((window.visibility === Window.Minimized
                || window.visibility === Window.Hidden)
                && (restoreFullScreenAfterMinimize
                    || restoreAgentFullScreenAfterMinimize)) {
            if (!desktopReturnMinimized) {
                desktopReturnMinimized = true
                desktopReturnMinimizedAt = Date.now()
            }
            if (desktopRestoreObserved) {
                desktopReturnSettleDeferred.interval = 80
                desktopReturnSettleDeferred.restart()
            }
            return
        }
        if (desktopReturnMinimized
                && (restoreFullScreenAfterMinimize
                    || restoreAgentFullScreenAfterMinimize)) {
            const remaining = 180 - (Date.now() - desktopReturnMinimizedAt)
            if (remaining > 0) {
                desktopReturnSettleDeferred.interval = remaining
                desktopReturnSettleDeferred.restart()
                return
            }
            desktopRestoreObserved = true
        }
        // showNormal() is still changing native window states when this signal
        // arrives. Re-entering fullscreen inside it can be overwritten by the
        // outer call (especially with Wayland's asynchronous configure).
        // A stale windowed configure may also arrive after a new fullscreen
        // request. Ownership records the desired state until an explicit exit.
        if (fullScreenOwner !== 0 || restoreFullScreenAfterMinimize
                || restoreAgentFullScreenAfterMinimize)
            fullscreenRestoreDeferred.restart()
    }

    Timer {
        id: fullscreenRestoreDeferred
        interval: 0
        repeat: false
        onTriggered: window.restorePendingFullScreen()
    }

    function toggleFullScreen() {
        if (isFullScreen)
            leaveFullScreen()
        else
            enterFullScreen()
    }

    function clearSelectedProfile() {
        if (loadingProfile)
            return
        selectedProfileId = ""
        selectedProfileHasStoredPassword = false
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
            savedConnectionsPopup.close()
            passwordField.field.forceActiveFocus()
        }
        function onPasswordInputConsumed() {
            passwordField.text = ""
        }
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
        function onPasswordSaveFailed() {
            passwordWarning.restart()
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
            if (sessionController.active) {
                window.scheduleAdaptiveRemoteResize()
                remoteFocusRestore.restart()
            } else if (!sessionController.sessionVisible && !window.agentSessionVisible
                       && window.fullScreenOwner === 1) {
                window.restoreFullScreenAfterMinimize = false
                window.suspendAdaptiveRemoteResize = false
                restoreResizeStabilizer.stop()
                remoteResizeDebounce.stop()
                window.leaveFullScreen()
            } else if (!sessionController.sessionVisible) {
                window.restoreFullScreenAfterMinimize = false
                window.suspendAdaptiveRemoteResize = false
                restoreResizeStabilizer.stop()
                remoteResizeDebounce.stop()
            }
        }
    }

    Connections {
        target: window.deviceSessionController
        function onStateChanged() {
            window.reconcileAgentFullScreen()
        }
    }

    Connections {
        target: window.agentRuntime
        function onReadyChanged() {
            window.reconcileAgentFullScreen()
        }
    }

    StackLayout {
        anchors.fill: parent
        currentIndex: sessionController.sessionVisible ? 2
                      : window.agentSessionVisible ? 3 : window.connectionMode

        Item {
            Flickable {
                id: connectionPage
                anchors.fill: parent
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                contentWidth: width
                contentHeight: Math.max(height, connectionContent.implicitHeight
                                               + (window.compactConnectionLayout ? 28 : 48))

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
                    x: Math.round((connectionPage.width - width) / 2)
                    y: window.compactConnectionLayout
                       ? 14 : Math.max(24, Math.round((connectionPage.height - implicitHeight) / 2))
                    width: Math.min(448, connectionPage.width
                                         - (window.compactConnectionLayout ? 40 : 64))
                    spacing: window.compactConnectionLayout ? 12 : 20

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 5
                        Text {
                            text: "PlaDesk"
                            color: Theme.text
                            font.pixelSize: window.compactConnectionLayout ? 24 : 28
                            font.weight: Font.DemiBold
                        }
                        Text {
                            text: qsTr("连接 Windows 或 Ubuntu 远程桌面")
                            color: Theme.textMuted
                            font.pixelSize: window.compactConnectionLayout ? 13 : 14
                        }
                    }

                    ConnectionModeSwitch {
                        visible: window.agentAvailable
                        Layout.alignment: Qt.AlignHCenter
                        currentMode: window.connectionMode
                        compact: window.compactConnectionLayout
                        onModeRequested: function(mode) { window.connectionMode = mode }
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: form.implicitHeight
                                        + (window.compactConnectionLayout ? 36 : 48)
                        color: Theme.surface
                        radius: Theme.radius
                        border.width: 1
                        border.color: Theme.border

                        ColumnLayout {
                            id: form
                            anchors.fill: parent
                            anchors.margins: window.compactConnectionLayout ? 18 : 24
                            spacing: window.compactConnectionLayout ? 10 : 15

                            Item {
                                Layout.fillWidth: true
                                implicitHeight: hostField.implicitHeight

                                LabeledField {
                                    id: hostField
                                    anchors.fill: parent
                                    dense: window.compactConnectionLayout
                                    label: "主机"
                                    placeholderText: qsTr("192.168.1.10 或 desktop.example.com:3390")
                                    field.onAccepted: usernameField.field.forceActiveFocus()
                                    field.onTextEdited: window.clearSelectedProfile()
                                }

                                Button {
                                    id: savedConnectionsButton
                                    anchors.right: parent.right
                                    anchors.top: parent.top
                                    anchors.topMargin: window.compactConnectionLayout ? -2 : -4
                                    implicitHeight: 25
                                    implicitWidth: savedButtonText.implicitWidth + 20
                                    hoverEnabled: true
                                    enabled: !sessionController.credentialBusy
                                    Accessible.name: qsTr("打开已保存连接")
                                    onClicked: savedConnectionsPopup.open()

                                    contentItem: Text {
                                        id: savedButtonText
                                        text: qsTr("已保存 · ") + sessionController.profileCount
                                        color: savedConnectionsButton.enabled
                                               ? Theme.accentHover : Theme.textMuted
                                        font.pixelSize: 12
                                        font.weight: Font.Medium
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    background: Rectangle {
                                        radius: 6
                                        color: savedConnectionsButton.down ? "#263754"
                                             : savedConnectionsButton.hovered ? "#202D44"
                                             : Theme.surfaceRaised
                                        border.width: 1
                                        border.color: savedConnectionsButton.hovered
                                                      ? Theme.borderFocus : Theme.border
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: window.compactConnectionLayout ? 10 : 12
                                LabeledField {
                                    id: usernameField
                                    Layout.fillWidth: true
                                    dense: window.compactConnectionLayout
                                    label: "用户名"
                                    placeholderText: qsTr("用户名")
                                    field.onAccepted: passwordField.field.forceActiveFocus()
                                    field.onTextEdited: window.clearSelectedProfile()
                                }
                                LabeledField {
                                    id: portField
                                    dense: window.compactConnectionLayout
                                    Layout.preferredWidth: 104
                                    Layout.minimumWidth: 104
                                    Layout.maximumWidth: 104
                                    label: "端口"
                                    text: "3389"
                                    inputMethodHints: Qt.ImhDigitsOnly
                                    validator: IntValidator { bottom: 1; top: 65535 }
                                    field.onTextEdited: window.clearSelectedProfile()
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 8
                                LabeledField {
                                    id: passwordField
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 90
                                    dense: window.compactConnectionLayout
                                    label: "密码"
                                    placeholderText: window.selectedProfileHasStoredPassword && sessionController.credentialStoreAvailable
                                                     ? "已安全保存；留空将使用已保存密码"
                                                     : window.selectedProfileHasStoredPassword && sessionController.nativeKeychain
                                                       ? "解锁后可使用已保存密码" : "输入远端账户密码"
                                    echoMode: TextInput.Password
                                    inputMethodHints: Qt.ImhHiddenText | Qt.ImhSensitiveData
                                                      | Qt.ImhNoPredictiveText
                                    field.onAccepted: connectButton.clicked()
                                }
                                AppButton {
                                    visible: sessionController.nativeKeychain && !sessionController.credentialStoreAvailable
                                             && (rememberCheck.checked || window.selectedProfileHasStoredPassword
                                                 || sessionController.storageMessage.length > 0)
                                    text: qsTr("恢复密码访问")
                                    Layout.alignment: Qt.AlignBottom
                                    compact: true
                                    onClicked: sessionController.openKeychain()
                                }
                            }

                            LabeledField {
                                id: domainField
                                Layout.fillWidth: true
                                dense: window.compactConnectionLayout
                                label: "域（可选）"
                                placeholderText: qsTr("例如 CORP")
                                field.onTextEdited: window.clearSelectedProfile()
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: window.compactConnectionLayout ? 5 : 7

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: 8
                                    Text {
                                        text: qsTr("远端分辨率")
                                        color: Theme.textMuted
                                        font.pixelSize: window.compactConnectionLayout ? 12 : 13
                                        font.weight: Font.Medium
                                    }
                                    Item { Layout.fillWidth: true }
                                    Text {
                                        text: qsTr("连接后仍可调整")
                                        color: "#66738A"
                                        font.pixelSize: 11
                                    }
                                }

                                ComboBox {
                                    id: initialResolutionCombo
                                    Layout.fillWidth: true
                                    implicitHeight: window.compactConnectionLayout ? 38 : 42
                                    model: window.resolutionOptions
                                    currentIndex: window.selectedResolutionIndex
                                    displayText: window.resolutionOptions[currentIndex].label
                                    leftPadding: 13
                                    rightPadding: 42
                                    hoverEnabled: true
                                    Accessible.name: qsTr("初始远端分辨率")
                                    onActivated: window.selectRemoteResolution(index, false)

                                    contentItem: Text {
                                        leftPadding: initialResolutionCombo.leftPadding
                                        rightPadding: initialResolutionCombo.rightPadding
                                        text: initialResolutionCombo.displayText
                                        color: Theme.text
                                        font.pixelSize: 14
                                        verticalAlignment: Text.AlignVCenter
                                        elide: Text.ElideRight
                                    }
                                    indicator: Text {
                                        x: initialResolutionCombo.width - width - 15
                                        y: Math.round((initialResolutionCombo.height - height) / 2) - 1
                                        text: "⌄"
                                        color: initialResolutionCombo.enabled
                                               ? Theme.textMuted : "#66738A"
                                        font.pixelSize: 18
                                    }
                                    background: Rectangle {
                                        color: Theme.field
                                        radius: Theme.radiusSmall
                                        border.width: 1
                                        border.color: initialResolutionCombo.activeFocus
                                                      ? Theme.borderFocus
                                                      : initialResolutionCombo.hovered
                                                        ? "#36445B" : Theme.border
                                    }
                                    popup: Popup {
                                        y: initialResolutionCombo.height + 5
                                        width: initialResolutionCombo.width
                                        implicitHeight: resolutionChoices.implicitHeight + 10
                                        padding: 5
                                        closePolicy: Popup.CloseOnEscape
                                                     | Popup.CloseOnPressOutside

                                        contentItem: ListView {
                                            id: resolutionChoices
                                            clip: true
                                            implicitHeight: Math.min(contentHeight,
                                                                     window.compactConnectionLayout
                                                                     ? 190 : 228)
                                            model: window.resolutionOptions.length
                                            currentIndex: window.selectedResolutionIndex
                                            boundsBehavior: Flickable.StopAtBounds
                                            ScrollIndicator.vertical: ScrollIndicator {}

                                            delegate: ItemDelegate {
                                                id: initialResolutionDelegate
                                                required property int index
                                                width: resolutionChoices.width
                                                height: 38
                                                highlighted: hovered || index
                                                             === window.selectedResolutionIndex
                                                onClicked: {
                                                    window.selectRemoteResolution(index, false)
                                                    initialResolutionCombo.popup.close()
                                                }
                                                contentItem: Text {
                                                    text: window.resolutionOptions[
                                                              initialResolutionDelegate.index].label
                                                    color: initialResolutionDelegate.highlighted
                                                           ? Theme.text : Theme.textMuted
                                                    font.pixelSize: 13
                                                    font.weight: initialResolutionDelegate.index
                                                                 === window.selectedResolutionIndex
                                                                 ? Font.Medium : Font.Normal
                                                    verticalAlignment: Text.AlignVCenter
                                                    leftPadding: 10
                                                }
                                                background: Rectangle {
                                                    radius: 5
                                                    color: initialResolutionDelegate.down
                                                           ? "#263754"
                                                           : initialResolutionDelegate.highlighted
                                                             ? Theme.surfaceRaised : "transparent"
                                                }
                                            }
                                        }
                                        background: Rectangle {
                                            color: Theme.surface
                                            radius: Theme.radiusSmall
                                            border.width: 1
                                            border.color: Theme.border
                                        }
                                    }
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10

                                ComboBox {
                                    id: initialScaleCombo
                                    Layout.preferredWidth: window.compactConnectionLayout
                                                           ? 158 : 176
                                    implicitHeight: window.compactConnectionLayout ? 36 : 40
                                    model: window.scaleOptions
                                    currentIndex: window.selectedScaleIndex
                                    displayText: "界面 "
                                                 + window.scaleOptions[currentIndex].compactLabel
                                    leftPadding: 11
                                    rightPadding: 34
                                    hoverEnabled: true
                                    Accessible.name: qsTr("初始远端显示缩放")
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 500
                                    ToolTip.text: sessionController.compatibilityScaling
                                                  ? "兼容放大：调整实际远端工作区后由 GPU 铺满窗口，不依赖远端 DPI"
                                                  : "实验性远端 DPI：是否生效取决于服务器"
                                    onActivated: window.selectRemoteScale(index, false)
                                    contentItem: Text {
                                        leftPadding: initialScaleCombo.leftPadding
                                        rightPadding: initialScaleCombo.rightPadding
                                        text: initialScaleCombo.displayText
                                        color: Theme.text
                                        font.pixelSize: 13
                                        verticalAlignment: Text.AlignVCenter
                                        elide: Text.ElideRight
                                    }
                                    indicator: Text {
                                        x: initialScaleCombo.width - width - 12
                                        y: Math.round((initialScaleCombo.height - height) / 2) - 1
                                        text: "⌄"
                                        color: Theme.textMuted
                                        font.pixelSize: 17
                                    }
                                    background: Rectangle {
                                        color: Theme.field
                                        radius: Theme.radiusSmall
                                        border.width: 1
                                        border.color: initialScaleCombo.activeFocus
                                                      ? Theme.borderFocus
                                                      : initialScaleCombo.hovered
                                                        ? "#36445B" : Theme.border
                                    }
                                    popup: Popup {
                                        y: initialScaleCombo.height + 5
                                        width: Math.max(initialScaleCombo.width, 190)
                                        implicitHeight: initialScaleChoices.implicitHeight + 10
                                        padding: 5
                                        closePolicy: Popup.CloseOnEscape
                                                     | Popup.CloseOnPressOutside
                                        contentItem: ListView {
                                            id: initialScaleChoices
                                            clip: true
                                            implicitHeight: Math.min(contentHeight, 252)
                                            model: window.scaleOptions.length
                                            currentIndex: window.selectedScaleIndex
                                            boundsBehavior: Flickable.StopAtBounds
                                            ScrollIndicator.vertical: ScrollIndicator {}
                                            delegate: ItemDelegate {
                                                id: initialScaleDelegate
                                                required property int index
                                                width: initialScaleChoices.width
                                                height: 36
                                                highlighted: hovered || index
                                                             === window.selectedScaleIndex
                                                onClicked: {
                                                    window.selectRemoteScale(index, false)
                                                    initialScaleCombo.popup.close()
                                                }
                                                contentItem: Text {
                                                    text: window.scaleOptions[
                                                              initialScaleDelegate.index].label
                                                    color: initialScaleDelegate.highlighted
                                                           ? Theme.text : Theme.textMuted
                                                    font.pixelSize: 13
                                                    verticalAlignment: Text.AlignVCenter
                                                    leftPadding: 9
                                                }
                                                background: Rectangle {
                                                    radius: 5
                                                    color: initialScaleDelegate.down ? "#263754"
                                                           : initialScaleDelegate.highlighted
                                                             ? Theme.surfaceRaised : "transparent"
                                                }
                                            }
                                        }
                                        background: Rectangle {
                                            color: Theme.surface
                                            radius: Theme.radiusSmall
                                            border.width: 1
                                            border.color: Theme.border
                                        }
                                    }
                                }

                                AppCheckBox {
                                    id: rememberCheck
                                    Layout.fillWidth: true
                                    dense: window.compactConnectionLayout
                                    text: sessionController.credentialStoreAvailable
                                          || (sessionController.nativeKeychain && !checked)
                                          ? qsTr("记住密码")
                                          : sessionController.nativeKeychain ? qsTr("仅保存连接（需验证）")
                                                                             : qsTr("仅保存连接（凭据库不可用）")
                                    enabled: !sessionController.credentialBusy
                                }
                            }

                            Text {
                                visible: sessionController.storageMessage.length > 0
                                Layout.fillWidth: true
                                text: sessionController.storageMessage
                                color: Theme.warning
                                font.pixelSize: 12
                                wrapMode: Text.Wrap
                            }

                            Rectangle {
                                visible: sessionController.errorMessage.length > 0
                                Layout.fillWidth: true
                                implicitHeight: errorText.implicitHeight + 20
                                radius: Theme.radiusSmall
                                color: "#2A1820"
                                border.width: 1
                                border.color: "#63313B"
                                Text {
                                    id: errorText
                                    anchors.fill: parent
                                    anchors.margins: 10
                                    text: sessionController.errorMessage
                                    color: "#FFABB4"
                                    font.pixelSize: 13
                                    wrapMode: Text.Wrap
                                }
                            }

                            RowLayout {
                                Layout.fillWidth: true
                                spacing: 10
                                StatusPill {
                                    compact: window.compactConnectionLayout
                                    text: sessionController.credentialBusy
                                          ? "正在访问系统凭据库" : sessionController.stateLabel
                                    dotColor: sessionController.state === SessionController.Failed
                                              ? Theme.danger
                                              : sessionController.credentialBusy
                                                ? Theme.warning : Theme.textMuted
                                }
                                Item { Layout.fillWidth: true }
                                AppButton {
                                    compact: window.compactConnectionLayout
                                    visible: sessionController.state === SessionController.Connecting
                                             || sessionController.state === SessionController.CertificateReview
                                    text: qsTr("取消")
                                    onClicked: sessionController.disconnectFromHost()
                                }
                                AppButton {
                                    id: connectButton
                                    primary: true
                                    compact: window.compactConnectionLayout
                                    text: sessionController.credentialBusy ? "读取密码…"
                                          : sessionController.state === SessionController.Connecting
                                            ? "连接中…" : "连接"
                                    enabled: !sessionController.credentialBusy
                                             && (sessionController.state === SessionController.Idle
                                                 || sessionController.state === SessionController.Failed)
                                    onClicked: {
                                        const size = window.selectedRemoteSize()
                                        const scale = window.selectedRemoteScale()
                                        window.rememberInitialRemoteResolution(size, scale)
                                        sessionController.connectToHost(
                                            hostField.text, Number(portField.text), usernameField.text,
                                            passwordField.text, domainField.text, rememberCheck.checked,
                                            window.selectedProfileId, size.width, size.height, scale)
                                    }
                                }
                            }
                        }
                    }

                    Text {
                        Layout.alignment: Qt.AlignHCenter
                        visible: !window.compactConnectionLayout
                        text: qsTr("默认验证服务器证书 · 勾选后密码仅存入系统凭据库")
                        color: "#66738A"
                        font.pixelSize: 12
                    }
                }
            }
        }

        Loader {
            active: window.agentAvailable
            sourceComponent: AgentDashboard {
                account: window.accountController
                agentSession: window.deviceSessionController
                updater: window.updater
                appVersion: window.appVersion
                compact: window.compactConnectionLayout
                mobile: false
                onRdpRequested: window.connectionMode = 0
            }
        }

        Item {
            id: sessionPage

            Rectangle {
                id: toolbar
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: window.isFullScreen ? 0 : 52
                visible: !window.isFullScreen
                color: Theme.surface
                border.width: 1
                border.color: Theme.border
                z: 2

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 12
                    anchors.rightMargin: 12
                    spacing: 6
                    StatusPill {
                        visible: toolbar.width >= 1050
                        text: sessionController.stateLabel
                        dotColor: sessionController.state === SessionController.Reconnecting
                                  ? Theme.warning : Theme.success
                    }
                    Text {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 72
                        Layout.maximumWidth: 220
                        text: sessionController.activeHost
                        color: Theme.text
                        font.pixelSize: 13
                        font.weight: Font.Medium
                        elide: Text.ElideMiddle
                    }
                    StatusPill {
                        visible: toolbar.width >= 1320
                        text: sessionController.state === SessionController.Reconnecting
                              ? "键盘已暂停"
                              : keyboardCapture.active ? "键盘 → 远端"
                              : sessionController.keyboardCaptured ? "正在接管键盘" : "键盘已释放"
                        dotColor: sessionController.active && keyboardCapture.active
                                  ? Theme.success : Theme.warning
                    }
                    AppButton {
                        id: resolutionButton
                        implicitWidth: 146
                        enabled: sessionController.active
                        text: sessionController.resizePending ? "显示 · 调整中"
                              : "显示 · " + window.resolutionOptions[
                                    window.selectedResolutionIndex].compactLabel
                                + " / " + window.scaleOptions[
                                    window.selectedScaleIndex].compactLabel
                        ToolTip.visible: hovered
                        ToolTip.text: sessionController.remoteWidth > 0
                                      ? "当前远端画面：" + sessionController.remoteWidth
                                        + " × " + sessionController.remoteHeight
                                      : "调整远端桌面分辨率与缩放"
                        onClicked: window.openResolutionPopup(resolutionButton)
                    }
                    AppButton {
                        implicitWidth: 104
                        enabled: sessionController.active
                        text: sessionController.keyboardCaptured ? "释放键盘" : "捕获键盘"
                        ToolTip.visible: hovered
                        ToolTip.text: keyboardCapture.error.length > 0
                                      ? keyboardCapture.error
                                      : sessionController.keyboardCaptured
                                        ? "释放后快捷键由本机处理" : "让键盘输入发往远端"
                        onClicked: {
                            const capture = !sessionController.keyboardCaptured
                            sessionController.setKeyboardCaptured(capture)
                            if (capture)
                                remoteFrame.forceActiveFocus()
                        }
                    }
                    AppButton {
                        implicitWidth: 110
                        visible: toolbar.width >= 1000
                        enabled: sessionController.active
                        text: qsTr("发送 Win+D")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("在远端显示桌面，不最小化本机窗口")
                        onClicked: {
                            sessionController.sendWinD()
                            remoteFrame.forceActiveFocus()
                        }
                    }
                    AppButton {
                        implicitWidth: 116
                        enabled: sessionController.active
                        text: "Ctrl+Alt+Del"
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("向远端发送安全注意序列")
                        onClicked: {
                            sessionController.sendCtrlAltDelete()
                            remoteFrame.forceActiveFocus()
                        }
                    }
                    AppButton {
                        implicitWidth: 76
                        Layout.minimumWidth: 76
                        Layout.maximumWidth: 76
                        text: qsTr("全屏")
                        Accessible.name: qsTr("进入 RDP 远程会话全屏")
                        ToolTip.visible: hovered
                        ToolTip.text: qsTr("进入全屏；可通过悬浮按钮返回")
                        onClicked: window.toggleFullScreen()
                    }
                    AppButton {
                        implicitWidth: 72
                        Layout.minimumWidth: 72
                        Layout.maximumWidth: 72
                        text: qsTr("断开")
                        danger: true
                        onClicked: sessionController.disconnectFromHost()
                    }
                }
            }

            Rectangle {
                id: remoteViewport
                anchors.top: toolbar.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                color: "#05070B"
                onWidthChanged: {
                    if (window.preservingRemoteDisplayAfterFullScreen)
                        fullscreenExitResizeRelease.restart()
                    else
                        window.scheduleAdaptiveRemoteResize()
                }
                onHeightChanged: {
                    if (window.preservingRemoteDisplayAfterFullScreen)
                        fullscreenExitResizeRelease.restart()
                    else
                        window.scheduleAdaptiveRemoteResize()
                }

                RemoteFrame {
                    id: remoteFrame
                    anchors.fill: parent
                    session: sessionController
                    focus: true
                }

                Column {
                    visible: !remoteFrame.hasFrame
                    anchors.centerIn: parent
                    spacing: 10
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: sessionController.state === SessionController.Reconnecting
                              ? sessionController.stateLabel : "正在准备远程画面"
                        color: Theme.text
                        font.pixelSize: 16
                        font.weight: Font.Medium
                    }
                    Text {
                        anchors.horizontalCenter: parent.horizontalCenter
                        text: sessionController.state === SessionController.Reconnecting
                              ? "网络恢复后会自动返回远程桌面"
                              : "GPU 渲染后端：" + remoteFrame.rendererName
                        color: Theme.textMuted
                        font.pixelSize: 12
                    }
                    AppButton {
                        anchors.horizontalCenter: parent.horizontalCenter
                        visible: sessionController.state === SessionController.Reconnecting
                        implicitWidth: 104
                        text: qsTr("取消重连")
                        danger: true
                        onClicked: sessionController.disconnectFromHost()
                    }
                }

                Rectangle {
                    id: networkNotice
                    Timer {
                        id: passwordWarning
                        interval: 6000
                    }
                    visible: networkNoticeText.text.length > 0
                    anchors.top: parent.top
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.topMargin: 14
                    z: 6
                    width: Math.min(parent.width - 28, networkNoticeText.implicitWidth + 32)
                    height: networkNoticeText.implicitHeight + 16
                    radius: height / 2
                    color: "#E62A2212"
                    border.width: 1
                    border.color: Theme.warning
                    Text {
                        id: networkNoticeText
                        anchors.centerIn: parent
                        width: Math.min(implicitWidth, remoteViewport.width - 60)
                        text: [passwordWarning.running ? sessionController.storageMessage : "",
                               sessionController.networkMessage].filter(Boolean).join("\n")
                        color: "#FFD58A"
                        font.pixelSize: 12
                        font.weight: Font.Medium
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                    }
                }

                Rectangle {
                    visible: sessionController.resizeMessage.length > 0
                    anchors.top: parent.top
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.topMargin: networkNotice.visible ? networkNotice.height + 22 : 14
                    z: 5
                    width: Math.min(parent.width - 28, resizeNotice.implicitWidth + 28)
                    height: resizeNotice.implicitHeight + 16
                    radius: height / 2
                    color: "#E62A1820"
                    border.width: 1
                    border.color: "#84505A"
                    Text {
                        id: resizeNotice
                        anchors.centerIn: parent
                        width: Math.min(implicitWidth, remoteViewport.width - 56)
                        text: sessionController.resizeMessage
                        color: "#FFB5BD"
                        font.pixelSize: 11
                        horizontalAlignment: Text.AlignHCenter
                        wrapMode: Text.Wrap
                    }
                }

                Rectangle {
                    visible: !window.isFullScreen && sessionController.active
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.margins: 14
                    width: hint.implicitWidth + 20
                    height: 28
                    radius: 6
                    color: "#B3121824"
                    border.width: 1
                    border.color: Theme.border
                    Text {
                        id: hint
                        anchors.centerIn: parent
                        text: keyboardCapture.active
                              ? "Ctrl + Alt + Shift 释放键盘"
                              : sessionController.keyboardCaptured
                                ? "正在请求 Wayland 接管键盘"
                                : "单击远端画面重新捕获键盘"
                        color: Theme.textMuted
                        font.pixelSize: 11
                    }
                }
            }

            RdpFullscreenDock {
                id: floatingExitDock
                visible: window.isFullScreen && sessionController.sessionVisible
                controller: sessionController
                resolutions: window.resolutionOptions
                scales: window.scaleOptions
                resolutionIndex: window.selectedResolutionIndex
                scaleIndex: window.selectedScaleIndex
                resolutionPopupOpen: resolutionPopup.opened
                onResolutionRequested: anchor => window.openResolutionPopup(anchor)
                onResolutionPopupCloseRequested: resolutionPopup.close()
                onReturnDesktopRequested: window.returnToLocalDesktop()
                onExitFullScreenRequested: window.leaveFullScreen()
            }
        }

        Loader {
            active: window.agentAvailable
            sourceComponent: agentPage
        }
    }

    Component {
        id: agentPage
        Item {
            id: agentSessionPage
            visible: window.agentSessionVisible

            Rectangle {
                id: agentToolbar
                visible: !window.isFullScreen
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 68
                color: Theme.surface
                border.width: 1
                border.color: Theme.border
                z: 3

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 12
                    spacing: 8
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Text {
                            Layout.fillWidth: true
                            text: window.agentPeerName
                            color: Theme.text
                            font.pixelSize: 14
                            font.weight: Font.DemiBold
                            elide: Text.ElideMiddle
                        }
                        Text {
                            Layout.fillWidth: true
                            text: window.deviceSessionController.reconnecting ? "正在重新连接"
                                  : window.deviceSessionController.failed ? "连接失败"
                                  : String(window.deviceSessionController.status)
                            color: window.deviceSessionController.failed ? Theme.danger
                                  : window.deviceSessionController.reconnecting ? Theme.warning
                                  : Theme.textMuted
                            font.pixelSize: 11
                            elide: Text.ElideRight
                        }
                        Text {
                            Layout.fillWidth: true
                            text: window.agentSessionStateText()
                            color: window.agentRuntime.sessionConfigurationStatus === "rejected"
                                   ? Theme.warning : Theme.textMuted
                            font.pixelSize: 10
                            elide: Text.ElideRight
                        }
                    }
                    StatusPill {
                        text: window.agentRuntime.hardwareCodec
                              ? window.agentRuntime.codecLabel + " · 硬件"
                              : window.agentRuntime.codecLabel + " · 回退"
                        dotColor: window.agentRuntime.hardwareCodec ? Theme.success : Theme.warning
                    }
                    AppButton {
                        visible: window.agentRuntime.virtualDisplayAvailable
                        text: window.agentRuntime.actualDisplayMode === "virtual-display"
                              ? "物理屏幕" : "虚拟屏幕"
                        implicitWidth: 88
                        Accessible.name: text === "虚拟屏幕"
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
                    AppButton {
                        text: qsTr("文件")
                        implicitWidth: 72
                        enabled: window.fileTransfer && window.fileTransfer.available
                        Accessible.name: qsTr("打开 Agent 文件传输")
                        onClicked: ++window.fileTransferPanelRequest
                    }
                    AppButton {
                        text: qsTr("诊断")
                        implicitWidth: 72
                        Accessible.name: qsTr("导出当前 Agent 会话诊断")
                        onClicked: agentDiagnosticSaveDialog.open()
                    }
                    AppButton {
                        text: qsTr("全屏")
                        implicitWidth: 76
                        Accessible.name: qsTr("进入 Agent 远程会话全屏")
                        onClicked: window.enterAgentFullScreen()
                    }
                    AppButton {
                        text: qsTr("断开")
                        danger: true
                        implicitWidth: 72
                        Accessible.name: qsTr("断开 Agent 远程会话")
                        onClicked: window.deviceSessionController.disconnect()
                    }
                }
            }

            Rectangle {
                id: agentViewport
                anchors.top: agentToolbar.visible ? agentToolbar.bottom : parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                color: "#05070B"

                RemoteFrame {
                    id: agentRemoteFrame
                    anchors.fill: parent
                    agentRuntime: window.agentRuntime
                    focus: window.agentSessionVisible
                    onVisibleChanged: if (visible) forceActiveFocus()
                }

                Rectangle {
                    visible: window.agentRuntime.actualDesktopState === "disconnected"
                             || ((window.agentRuntime.actualDesktopState === "locked"
                                  || window.agentRuntime.actualDesktopState === "secure-desktop")
                                 && !window.agentRuntime.secureDesktopAvailable)
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 48, 460)
                    height: lockedDesktopLayout.implicitHeight + 34
                    radius: 12
                    color: "#F0121824"
                    border.width: 1
                    border.color: Theme.warning
                    z: 7
                    ColumnLayout {
                        id: lockedDesktopLayout
                        anchors.fill: parent
                        anchors.margins: 17
                        spacing: 7
                        Text {
                            Layout.fillWidth: true
                            text: window.agentRuntime.actualDesktopState === "locked"
                                  ? "远端电脑已锁定"
                                  : window.agentRuntime.actualDesktopState === "secure-desktop"
                                    ? "远端处于 Windows 安全桌面"
                                    : "远端桌面会话已断开"
                            color: Theme.text
                            font.pixelSize: 17
                            font.weight: Font.DemiBold
                            horizontalAlignment: Text.AlignHCenter
                        }
                        Text {
                            Layout.fillWidth: true
                            text: window.agentRuntime.actualDesktopState === "locked"
                                  ? "当前连接由前台兼容模式接管，未接入主机服务安全桌面；请在被控端安装或重启 PlaDesk Host 服务后重新连接。"
                                  : window.agentRuntime.actualDesktopState === "secure-desktop"
                                    ? "当前连接未接入主机服务安全桌面，已阻止向不可见界面发送输入；请在被控端安装或重启 PlaDesk Host 服务后重新连接。"
                                    : "PlaDesk 正在等待被控端的交互会话恢复。"
                            color: Theme.textMuted
                            font.pixelSize: 12
                            wrapMode: Text.Wrap
                            horizontalAlignment: Text.AlignHCenter
                        }
                    }
                }

                AgentTelemetryOverlay {
                    id: agentTelemetryOverlay
                    visible: !window.isFullScreen && window.agentRuntime.ready
                    anchors.left: parent.left
                    anchors.bottom: parent.bottom
                    anchors.leftMargin: 12
                    anchors.bottomMargin: 12
                    z: 4
                    runtime: window.agentRuntime
                    bitrateFormatter: window.agentBitrateText
                    bufferedFormatter: window.agentBufferedText
                }

                ColumnLayout {
                    anchors.centerIn: parent
                    width: Math.min(parent.width - 48, 440)
                    spacing: 9
                    visible: !agentRemoteFrame.hasFrame
                    Text {
                        Layout.fillWidth: true
                        text: window.deviceSessionController.reconnecting ? "正在恢复远程画面"
                              : window.deviceSessionController.failed ? "远程会话失败"
                              : "正在准备远程画面"
                        color: Theme.text
                        font.pixelSize: 17
                        font.weight: Font.DemiBold
                        horizontalAlignment: Text.AlignHCenter
                    }
                    Text {
                        Layout.fillWidth: true
                        text: window.agentRuntime.diagnostic.length > 0
                              ? window.agentRuntime.diagnostic
                              : String(window.deviceSessionController.status)
                        color: window.deviceSessionController.failed ? Theme.danger : Theme.textMuted
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                    }
                    AppButton {
                        Layout.alignment: Qt.AlignHCenter
                        text: qsTr("断开")
                        danger: true
                        visible: window.deviceSessionController.failed
                                 || window.deviceSessionController.reconnecting
                        onClicked: window.deviceSessionController.disconnect()
                    }
                }

                Rectangle {
                    visible: agentRemoteFrame.hasFrame && window.agentRuntime.diagnostic.length > 0
                    anchors.top: parent.top
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.topMargin: 14
                    width: Math.min(parent.width - 36, agentDiagnostic.implicitWidth + 28)
                    height: agentDiagnostic.implicitHeight + 16
                    radius: height / 2
                    color: "#E62A2212"
                    border.width: 1
                    border.color: Theme.warning
                    Text {
                        id: agentDiagnostic
                        anchors.centerIn: parent
                        width: Math.min(implicitWidth, agentViewport.width - 56)
                        text: window.agentRuntime.diagnostic
                        color: "#FFD58A"
                        font.pixelSize: 12
                        wrapMode: Text.Wrap
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
            }

            Rectangle {
                id: agentFloatingDock
                visible: window.isFullScreen && window.agentSessionVisible
                z: 20
                width: 302
                height: 44
                x: Math.max(8, agentSessionPage.width - width - 12)
                y: 72
                radius: height / 2
                color: "#E6141B29"
                border.width: 1
                border.color: Theme.border

                DragHandler {
                    target: agentFloatingDock
                    xAxis.minimum: 8
                    xAxis.maximum: Math.max(8, agentSessionPage.width - agentFloatingDock.width - 8)
                    yAxis.minimum: 8
                    yAxis.maximum: Math.max(8, agentSessionPage.height - agentFloatingDock.height - 8)
                }
                RowLayout {
                    anchors.fill: parent
                    anchors.margins: 4
                    spacing: 3
                    Button {
                        id: agentReturnDesktopButton
                        Layout.fillHeight: true
                        Layout.fillWidth: true
                        text: qsTr("返回本机桌面")
                        Accessible.name: qsTr("最小化窗口并返回本机桌面")
                        onClicked: window.returnAgentToLocalDesktop()
                        contentItem: Text { text: agentReturnDesktopButton.text; color: "white"; font.pixelSize: 12; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                        background: Rectangle { radius: 17; color: agentReturnDesktopButton.down ? "#416FDB" : agentReturnDesktopButton.hovered ? Theme.accent : "transparent" }
                    }
                    Button {
                        id: agentExitFullScreenButton
                        Layout.fillHeight: true
                        Layout.preferredWidth: 90
                        text: qsTr("退出全屏")
                        Accessible.name: qsTr("退出 Agent 远程会话全屏")
                        onClicked: window.leaveAgentFullScreen()
                        contentItem: Text { text: agentExitFullScreenButton.text; color: Theme.text; font.pixelSize: 12; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                        background: Rectangle { radius: 17; color: agentExitFullScreenButton.down ? "#3A465C" : agentExitFullScreenButton.hovered ? Theme.surfaceRaised : "transparent" }
                    }
                }
            }
        }
    }

    Loader {
        id: fileTransferPanelLoader
        active: !!window.fileTransfer
        sourceComponent: Component {
            AgentFileTransferPanel {
                controller: window.fileTransfer
                mobile: false
                openRequest: window.fileTransferPanelRequest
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

    FileDialog {
        id: agentDiagnosticSaveDialog
        title: qsTr("保存 Agent 会话诊断")
        fileMode: FileDialog.SaveFile
        nameFilters: [qsTr("文本文件 (*.txt)")]
        onAccepted: window.agentRuntime.exportDiagnosticSummary(selectedFile)
    }

    Popup {
        id: resolutionPopup
        parent: Overlay.overlay
        width: 276
        height: resolutionPopupContent.implicitHeight + 20
        readonly property point anchorPosition: window.resolutionPopupAnchor
                                                ? window.resolutionPopupAnchor.mapToItem(
                                                      Overlay.overlay, 0, 0)
                                                : Qt.point(12, 12)
        readonly property real anchorWidth: window.resolutionPopupAnchor
                                             ? window.resolutionPopupAnchor.width : 0
        readonly property real anchorHeight: window.resolutionPopupAnchor
                                              ? window.resolutionPopupAnchor.height : 0
        x: Math.max(12, Math.min(window.width - width - 12,
                                 anchorPosition.x + anchorWidth - width))
        y: {
            const below = anchorPosition.y + anchorHeight + 7
            if (below + height <= window.height - 12)
                return Math.max(12, below)
            return Math.max(12, anchorPosition.y - height - 7)
        }
        padding: 10
        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
        onOpened: {
            if (window.isFullScreen) {
                floatingExitDock.collapsed = false
                floatingExitDock.dimmed = false
                dockFadeTimer.stop()
                dockCollapseTimer.stop()
            }
        }
        onClosed: {
            window.resolutionPopupAnchor = null
            if (window.isFullScreen && floatingExitDock.visible)
                floatingExitDock.restartIdleTimers()
        }

        background: Rectangle {
            color: Theme.surface
            radius: Theme.radius
            border.width: 1
            border.color: Theme.border
        }

        contentItem: ColumnLayout {
            id: resolutionPopupContent
            spacing: 4

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 9
                Layout.rightMargin: 9
                Layout.topMargin: 3
                Layout.bottomMargin: 5
                spacing: 8
                Text {
                    Layout.fillWidth: true
                    text: qsTr("远端显示设置")
                    color: Theme.textMuted
                    font.pixelSize: 11
                    font.weight: Font.Medium
                }
                Text {
                    visible: sessionController.remoteWidth > 0
                    text: sessionController.remoteWidth + " × "
                          + sessionController.remoteHeight + " / "
                          + sessionController.remoteScaleFactor + "%"
                    color: sessionController.resizePending
                           ? Theme.warning : Theme.success
                    font.pixelSize: 10
                }
            }

            Text {
                visible: sessionController.resizePending
                         || sessionController.resizeMessage.length > 0
                Layout.fillWidth: true
                Layout.leftMargin: 9
                Layout.rightMargin: 9
                Layout.bottomMargin: 4
                text: sessionController.resizePending
                      ? "正在等待远端应用新显示设置…"
                      : sessionController.resizeMessage
                color: sessionController.resizePending
                       ? Theme.warning : Theme.danger
                font.pixelSize: 10
                wrapMode: Text.Wrap
            }

            Repeater {
                model: window.resolutionOptions.length
                delegate: Button {
                    id: resolutionOptionButton
                    required property int index
                    Layout.fillWidth: true
                    implicitHeight: 38
                    hoverEnabled: true
                    Accessible.name: qsTr("切换远端分辨率为 ")
                                     + window.resolutionOptions[index].label
                    onClicked: {
                        window.selectRemoteResolution(index, true)
                        resolutionPopup.close()
                        remoteFrame.forceActiveFocus()
                    }

                    contentItem: RowLayout {
                        spacing: 8
                        Rectangle {
                            Layout.preferredWidth: 16
                            Layout.preferredHeight: 16
                            radius: 8
                            color: resolutionOptionButton.index
                                   === window.selectedResolutionIndex
                                   ? Theme.accent : "transparent"
                            border.width: resolutionOptionButton.index
                                          === window.selectedResolutionIndex ? 0 : 1
                            border.color: Theme.border
                            Rectangle {
                                visible: resolutionOptionButton.index
                                         === window.selectedResolutionIndex
                                anchors.centerIn: parent
                                width: 6
                                height: 6
                                radius: 3
                                color: "white"
                            }
                        }
                        Text {
                            Layout.fillWidth: true
                            text: window.resolutionOptions[resolutionOptionButton.index].label
                            color: Theme.text
                            font.pixelSize: 13
                            font.weight: resolutionOptionButton.index
                                         === window.selectedResolutionIndex
                                         ? Font.Medium : Font.Normal
                        }
                        Text {
                            visible: window.resolutionOptions[
                                         resolutionOptionButton.index].remoteWidth === 0
                            text: qsTr("动态")
                            color: Theme.success
                            font.pixelSize: 10
                        }
                    }
                    background: Rectangle {
                        radius: 6
                        color: resolutionOptionButton.down ? "#263754"
                             : resolutionOptionButton.hovered ? Theme.surfaceRaised
                             : "transparent"
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.leftMargin: 8
                Layout.rightMargin: 8
                Layout.topMargin: 3
                implicitHeight: 1
                color: Theme.border
            }

            RowLayout {
                Layout.fillWidth: true
                Layout.leftMargin: 8
                Layout.rightMargin: 8
                Layout.topMargin: 5
                spacing: 8
                Text {
                    text: qsTr("界面大小")
                    color: Theme.textMuted
                    font.pixelSize: 11
                    font.weight: Font.Medium
                }
                Item { Layout.fillWidth: true }
                ComboBox {
                    id: sessionScaleCombo
                    Layout.preferredWidth: 126
                    implicitHeight: 34
                    model: window.scaleOptions
                    currentIndex: window.selectedScaleIndex
                    displayText: window.scaleOptions[currentIndex].label
                    leftPadding: 10
                    rightPadding: 30
                    Accessible.name: qsTr("调整远端内容缩放")
                    onActivated: window.selectRemoteScale(index, true)
                    contentItem: Text {
                        leftPadding: sessionScaleCombo.leftPadding
                        rightPadding: sessionScaleCombo.rightPadding
                        text: sessionScaleCombo.displayText
                        color: Theme.text
                        font.pixelSize: 12
                        verticalAlignment: Text.AlignVCenter
                        elide: Text.ElideRight
                    }
                    indicator: Text {
                        x: sessionScaleCombo.width - width - 10
                        y: Math.round((sessionScaleCombo.height - height) / 2) - 1
                        text: "⌄"
                        color: Theme.textMuted
                        font.pixelSize: 16
                    }
                    background: Rectangle {
                        color: Theme.field
                        radius: 6
                        border.width: 1
                        border.color: sessionScaleCombo.activeFocus
                                      ? Theme.borderFocus : Theme.border
                    }
                    popup: Popup {
                        y: sessionScaleCombo.height + 4
                        width: 190
                        implicitHeight: sessionScaleList.implicitHeight + 8
                        padding: 4
                        closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                        contentItem: ListView {
                            id: sessionScaleList
                            clip: true
                            implicitHeight: Math.min(contentHeight, 216)
                            model: window.scaleOptions.length
                            currentIndex: window.selectedScaleIndex
                            boundsBehavior: Flickable.StopAtBounds
                            ScrollIndicator.vertical: ScrollIndicator {}
                            delegate: ItemDelegate {
                                id: sessionScaleDelegate
                                required property int index
                                width: sessionScaleList.width
                                height: 36
                                highlighted: hovered || index === window.selectedScaleIndex
                                onClicked: {
                                    window.selectRemoteScale(index, true)
                                    sessionScaleCombo.popup.close()
                                }
                                contentItem: Text {
                                    text: window.scaleOptions[sessionScaleDelegate.index].label
                                    color: sessionScaleDelegate.highlighted
                                           ? Theme.text : Theme.textMuted
                                    font.pixelSize: 12
                                    verticalAlignment: Text.AlignVCenter
                                    leftPadding: 8
                                }
                                background: Rectangle {
                                    radius: 5
                                    color: sessionScaleDelegate.down ? "#263754"
                                           : sessionScaleDelegate.highlighted
                                             ? Theme.surfaceRaised : "transparent"
                                }
                            }
                        }
                        background: Rectangle {
                            color: Theme.surface
                            radius: Theme.radiusSmall
                            border.width: 1
                            border.color: Theme.border
                        }
                    }
                }
            }

            Text {
                Layout.fillWidth: true
                Layout.leftMargin: 8
                Layout.rightMargin: 8
                Layout.topMargin: 2
                text: sessionController.compatibilityScaling
                      ? "兼容放大会缩小远端工作区，再由 GPU 铺满当前窗口；服务端完成切换后效果可见。"
                      : "实验性远端 DPI；服务器可能忽略此设置。"
                color: Theme.textMuted
                font.pixelSize: 10
                wrapMode: Text.Wrap
            }
        }
    }

    SavedConnectionsPopup {
        id: savedConnectionsPopup
        controller: sessionController
        anchorItem: savedConnectionsButton
    }

    CertificateTrustDialog {
        id: certificateDialog
        certificateChanged: window.certificateChanged
        endpoint: window.certificateEndpointLabel()
        fingerprint: window.certificateFingerprint
        onResponseRequested: function(accepted) {
            sessionController.respondToCertificate(accepted)
        }
    }
}
