import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PlaDesk

Rectangle {
    id: dock
    required property var controller
    required property var resolutions
    required property var scales
    required property int resolutionIndex
    required property int scaleIndex
    property bool resolutionPopupOpen: false

    signal resolutionRequested(var anchor)
    signal resolutionPopupCloseRequested
    signal returnDesktopRequested
    signal exitFullScreenRequested

    z: 20
    width: collapsed ? collapsedWidth : expandedWidth
    height: 44
    x: 0
    y: 72
    radius: height / 2
    color: "#E6141B29"
    border.width: 1
    border.color: dockHover.hovered ? Theme.borderFocus : "#536078"
    opacity: dockHover.hovered || dockDrag.active ? 0.98 : dimmed ? (collapsed ? 0.52 : 0.43) : 0.88

    property bool collapsed: false
    property bool dimmed: false
    property bool dockedLeft: false
    readonly property real collapsedWidth: 44
    readonly property real expandedWidth: 388

    function settleAtEdge() {
        // Width is animated. Compute the edge from the final width
        // selected by collapsed, otherwise expansion on the right
        // starts from the 44 px target and grows off-screen.
        const targetWidth = collapsed ? collapsedWidth : expandedWidth;
        const right = Math.max(8, dock.parent.width - targetWidth - 8);
        x = dockedLeft ? 8 : right;
        y = Math.max(8, Math.min(dock.parent.height - height - 8, y));
    }

    function snapToNearestEdge() {
        dockedLeft = x + width / 2 < dock.parent.width / 2;
        settleAtEdge();
    }

    function restartIdleTimers() {
        dimmed = false;
        if (dock.resolutionPopupOpen) {
            dockFadeTimer.stop();
            dockCollapseTimer.stop();
            return;
        }
        dockFadeTimer.restart();
        if (!collapsed)
            dockCollapseTimer.restart();
    }

    function prepareForFullScreen() {
        collapsed = false;
        dimmed = false;
        dockedLeft = false;
        y = Math.max(12, Math.round(dock.parent.height * 0.1));
        dockSettleTimer.restart();
        restartIdleTimers();
    }

    onVisibleChanged: {
        if (visible)
            prepareForFullScreen();
    }
    onCollapsedChanged: dockSettleTimer.restart()

    Behavior on x  {
        enabled: !dockDrag.active
        NumberAnimation {
            duration: 170
            easing.type: Easing.OutCubic
        }
    }
    Behavior on width  {
        NumberAnimation {
            duration: 150
            easing.type: Easing.OutCubic
        }
    }
    Behavior on opacity  {
        NumberAnimation {
            duration: 180
        }
    }

    HoverHandler {
        id: dockHover
        onHoveredChanged: {
            if (hovered) {
                dock.dimmed = false;
                dockFadeTimer.stop();
                dockCollapseTimer.stop();
            } else {
                dock.restartIdleTimers();
            }
        }
    }

    DragHandler {
        id: dockDrag
        target: dock
        xAxis.minimum: 8
        xAxis.maximum: Math.max(8, dock.parent.width - dock.width - 8)
        yAxis.minimum: 8
        yAxis.maximum: Math.max(8, dock.parent.height - dock.height - 8)
        onActiveChanged: {
            if (active) {
                dock.dimmed = false;
                dockFadeTimer.stop();
                dockCollapseTimer.stop();
            } else {
                dock.snapToNearestEdge();
                dock.restartIdleTimers();
            }
        }
    }

    Timer {
        id: dockSettleTimer
        interval: 0
        repeat: false
        onTriggered: dock.settleAtEdge()
    }
    Timer {
        id: dockFadeTimer
        interval: 2200
        repeat: false
        onTriggered: {
            if (!dockHover.hovered && !dockDrag.active && !dock.resolutionPopupOpen)
                dock.dimmed = true;
        }
    }
    Timer {
        id: dockCollapseTimer
        interval: 6000
        repeat: false
        onTriggered: {
            if (!dockHover.hovered && !dockDrag.active && !dock.resolutionPopupOpen) {
                dock.collapsed = true;
                dock.dimmed = true;
            }
        }
    }

    Connections {
        target: dock.parent
        function onWidthChanged() {
            dock.settleAtEdge();
        }
        function onHeightChanged() {
            dock.settleAtEdge();
        }
    }

    RowLayout {
        visible: !dock.collapsed
        anchors.fill: parent
        anchors.leftMargin: 7
        anchors.rightMargin: 5
        spacing: 2

        Text {
            Layout.preferredWidth: 17
            text: "⋮"
            color: Theme.textMuted
            font.pixelSize: 19
            horizontalAlignment: Text.AlignHCenter
            Accessible.name: qsTr("拖动悬浮工具")
        }
        Button {
            id: floatingResolutionButton
            Layout.preferredWidth: 130
            Layout.fillHeight: true
            enabled: dock.controller.active
            hoverEnabled: true
            text: dock.controller.resizePending ? qsTr("显示 · 调整中") : qsTr("显示 · ") + dock.resolutions[dock.resolutionIndex].compactLabel + " / " + dock.scales[dock.scaleIndex].compactLabel
            Accessible.name: qsTr("调整远端桌面分辨率与缩放")
            ToolTip.visible: hovered
            ToolTip.text: dock.controller.remoteWidth > 0 ? qsTr("当前远端画面：") + dock.controller.remoteWidth + " × " + dock.controller.remoteHeight : qsTr("在全屏中调整远端桌面分辨率与缩放")
            onClicked: dock.resolutionRequested(floatingResolutionButton)
            contentItem: Text {
                text: floatingResolutionButton.text
                color: floatingResolutionButton.enabled ? "white" : Theme.textMuted
                font.pixelSize: 12
                font.weight: Font.Medium
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
            }
            background: Rectangle {
                radius: 16
                color: floatingResolutionButton.down ? "#263754" : floatingResolutionButton.hovered ? Theme.surfaceRaised : "transparent"
            }
        }
        Button {
            id: returnDesktopButton
            objectName: "returnDesktopButton"
            Layout.preferredWidth: 86
            Layout.fillHeight: true
            hoverEnabled: true
            text: qsTr("返回桌面")
            Accessible.name: qsTr("最小化并返回本机桌面")
            ToolTip.visible: hovered
            ToolTip.text: qsTr("最小化到本机桌面，再次打开时保持全屏")
            onClicked: dock.returnDesktopRequested()
            contentItem: Text {
                text: returnDesktopButton.text
                color: "white"
                font.pixelSize: 13
                font.weight: Font.DemiBold
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: 16
                color: returnDesktopButton.down ? "#416FDB" : returnDesktopButton.hovered ? Theme.accent : "transparent"
            }
        }
        Button {
            id: exitFullScreenButton
            Layout.preferredWidth: 86
            Layout.fillHeight: true
            hoverEnabled: true
            text: qsTr("退出全屏")
            Accessible.name: qsTr("退出全屏并恢复窗口模式")
            ToolTip.visible: hovered
            ToolTip.text: qsTr("退出全屏，恢复到桌面窗口")
            onClicked: dock.exitFullScreenRequested()
            contentItem: Text {
                text: exitFullScreenButton.text
                color: "white"
                font.pixelSize: 12
                font.weight: Font.Medium
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: 16
                color: exitFullScreenButton.down ? "#3A465C" : exitFullScreenButton.hovered ? Theme.surfaceRaised : "transparent"
            }
        }
        Button {
            id: collapseDockButton
            Layout.preferredWidth: 34
            Layout.fillHeight: true
            hoverEnabled: true
            Accessible.name: qsTr("收起悬浮工具")
            onClicked: {
                dock.resolutionPopupCloseRequested();
                dock.collapsed = true;
                dock.dimmed = true;
            }
            contentItem: Text {
                text: dock.dockedLeft ? "‹" : "›"
                color: Theme.textMuted
                font.pixelSize: 20
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
            background: Rectangle {
                radius: 16
                color: collapseDockButton.hovered ? Theme.surfaceRaised : "transparent"
            }
        }
    }

    Button {
        id: expandDockButton
        visible: dock.collapsed
        anchors.fill: parent
        hoverEnabled: true
        Accessible.name: qsTr("展开全屏悬浮工具")
        ToolTip.visible: hovered
        ToolTip.text: qsTr("展开全屏工具（分辨率、远端桌面与退出全屏）")
        onClicked: {
            dock.collapsed = false;
            dock.restartIdleTimers();
        }
        contentItem: Text {
            text: dock.dockedLeft ? "›" : "‹"
            color: "white"
            font.pixelSize: 21
            font.weight: Font.Medium
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
        }
        background: Item {
        }
    }
}
