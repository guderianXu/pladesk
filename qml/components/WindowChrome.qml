import QtQuick
import QtQuick.Controls
import QtQuick.Window

// Delegates intentionally use their enclosing chrome's window and palette.
// qmllint disable unqualified

// Paint and hit-test chrome in the same Quick scene as the application. No
// native decoration margins are added to or removed from pointer coordinates.
Item {
    id: chrome
    required property Window targetWindow
    property color surfaceColor: "#121925"
    property color textColor: "#e9eef7"
    property color borderColor: "#29364b"
    property color dangerColor: "#ff6375"
    implicitHeight: 36
    readonly property bool maximized: targetWindow.visibility === Window.Maximized

    function toggleMaximized() {
        if (maximized)
            targetWindow.showNormal()
        else
            targetWindow.showMaximized()
    }

    Rectangle {
        anchors.fill: parent
        color: chrome.surfaceColor
        Rectangle {
            anchors.bottom: parent.bottom
            width: parent.width
            height: 1
            color: chrome.borderColor
        }
        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            onPressed: chrome.targetWindow.startSystemMove()
            onDoubleClicked: chrome.toggleMaximized()
        }
        Text {
            anchors.left: parent.left
            anchors.leftMargin: 14
            anchors.right: controls.left
            anchors.rightMargin: 12
            anchors.verticalCenter: parent.verticalCenter
            text: chrome.targetWindow.title
            color: chrome.textColor
            font.pixelSize: 13
            elide: Text.ElideRight
        }
        Row {
            id: controls
            anchors.right: parent.right
            height: parent.height
            Repeater {
                model: [
                    { name: "minimize", label: "—", tip: qsTr("最小化") },
                    { name: "maximize", label: chrome.maximized ? "❐" : "□", tip: chrome.maximized ? qsTr("还原") : qsTr("最大化") },
                    { name: "close", label: "×", tip: qsTr("关闭") }
                ]
                delegate: Button {
                    id: button
                    required property var modelData
                    objectName: "window-" + modelData.name
                    width: 44
                    height: chrome.height
                    focusPolicy: Qt.TabFocus
                    Accessible.name: modelData.tip
                    ToolTip.visible: hovered
                    ToolTip.text: modelData.tip
                    contentItem: Text {
                        text: button.modelData.label
                        color: button.hovered && button.modelData.name === "close" ? "white" : chrome.textColor
                        font.pixelSize: 18
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    background: Rectangle {
                        color: button.activeFocus ? "#263B62"
                               : button.hovered || button.down
                               ? (button.modelData.name === "close" ? chrome.dangerColor : chrome.borderColor)
                               : "transparent"
                        border.width: button.activeFocus ? 1 : 0
                        border.color: "#8AB4FF"
                    }
                    onClicked: {
                        if (modelData.name === "minimize")
                            chrome.targetWindow.showMinimized()
                        else if (modelData.name === "maximize")
                            chrome.toggleMaximized()
                        else
                            chrome.targetWindow.close()
                    }
                }
            }
        }
    }

    // Narrow edge-only hit targets never intercept the remote content area.
    Item {
        width: chrome.width
        height: chrome.targetWindow.height
        visible: !chrome.maximized
        Repeater {
            model: [
                { edge: Qt.TopEdge, horizontal: true, end: false, cursor: Qt.SizeVerCursor },
                { edge: Qt.BottomEdge, horizontal: true, end: true, cursor: Qt.SizeVerCursor },
                { edge: Qt.LeftEdge, horizontal: false, end: false, cursor: Qt.SizeHorCursor },
                { edge: Qt.RightEdge, horizontal: false, end: true, cursor: Qt.SizeHorCursor }
            ]
            delegate: MouseArea {
                required property var modelData
                objectName: "window-resize-" + modelData.edge
                hoverEnabled: true
                width: modelData.horizontal ? parent.width - 12 : 5
                height: modelData.horizontal ? 5 : parent.height - 12
                x: modelData.horizontal ? 6 : modelData.end ? parent.width - width : 0
                y: modelData.horizontal ? (modelData.end ? parent.height - height : 0) : 6
                cursorShape: modelData.cursor
                onPressed: chrome.targetWindow.startSystemResize(modelData.edge)
            }
        }
        Repeater {
            model: [Qt.TopEdge | Qt.LeftEdge, Qt.TopEdge | Qt.RightEdge,
                    Qt.BottomEdge | Qt.LeftEdge, Qt.BottomEdge | Qt.RightEdge]
            delegate: MouseArea {
                required property int modelData
                hoverEnabled: true
                width: 6
                height: 6
                x: modelData & Qt.RightEdge ? parent.width - width : 0
                y: modelData & Qt.BottomEdge ? parent.height - height : 0
                cursorShape: (modelData === (Qt.TopEdge | Qt.LeftEdge) || modelData === (Qt.BottomEdge | Qt.RightEdge))
                             ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
                onPressed: chrome.targetWindow.startSystemResize(modelData)
            }
        }
    }
}
