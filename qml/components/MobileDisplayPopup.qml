pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PlaDesk

// Controls exposes contentItem/popup as deferred properties, but this component
// deliberately assigns ids so delegates can address their owning list/popup.
// qmllint disable deferred-property-id

Popup {
    id: root

    required property real viewportWidth
    required property real viewportHeight
    required property var scaleOptions
    required property int selectedScaleIndex
    required property var resolutionOptions
    required property int selectedResolutionIndex
    required property bool compatibilityScaling

    signal scaleRequested(int index)
    signal resolutionRequested(int index)

    modal: true
    width: Math.min(viewportWidth - 24, 420)
    height: Math.max(240, Math.min(viewportHeight - 24,
                                  displayLayout.implicitHeight + topPadding + bottomPadding))
    x: parent ? Math.round((parent.width - width) / 2) : 0
    y: parent ? parent.height - height - 12 : 0
    padding: 16
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
    enter: Transition { NumberAnimation { property: "y"; from: root.viewportHeight; duration: 180 } }

    background: Rectangle {
        color: Theme.surface
        radius: Theme.radius
        border.width: 1
        border.color: Theme.border
    }

    contentItem: Flickable {
        id: displayScroll
        clip: true
        contentWidth: width
        contentHeight: displayLayout.implicitHeight
        boundsBehavior: Flickable.StopAtBounds
        ScrollIndicator.vertical: ScrollIndicator {}

        ColumnLayout {
            id: displayLayout
            width: displayScroll.width
            spacing: 10

            Text {
                Layout.fillWidth: true
                text: qsTr("调整远端显示")
                color: Theme.text
                font.pixelSize: 17
                font.weight: Font.DemiBold
            }

            RowLayout {
                Layout.fillWidth: true
                spacing: 10

                Text {
                    text: qsTr("界面大小")
                    color: Theme.textMuted
                    font.pixelSize: 12
                }

                ComboBox {
                id: scaleCombo
                Layout.fillWidth: true
                implicitHeight: 40
                model: root.scaleOptions
                currentIndex: root.selectedScaleIndex
                displayText: root.scaleOptions[currentIndex].label
                leftPadding: 12
                rightPadding: 36
                Accessible.name: qsTr("调整远端内容缩放")
                Accessible.description: qsTr("选择被控桌面的显示缩放比例")
                onActivated: function(index) { root.scaleRequested(index) }

                contentItem: Text {
                    leftPadding: scaleCombo.leftPadding
                    rightPadding: scaleCombo.rightPadding
                    text: scaleCombo.displayText
                    color: Theme.text
                    font.pixelSize: 13
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                }
                indicator: Text {
                    x: scaleCombo.width - width - 12
                    y: Math.round((scaleCombo.height - height) / 2) - 1
                    text: "⌄"
                    color: Theme.textMuted
                    font.pixelSize: 17
                }
                background: Rectangle {
                    color: Theme.field
                    radius: Theme.radiusSmall
                    border.width: 1
                    border.color: scaleCombo.activeFocus ? Theme.borderFocus : Theme.border
                }
                popup: Popup {
                    y: scaleCombo.height + 4
                    width: scaleCombo.width
                    implicitHeight: scaleList.implicitHeight + 8
                    padding: 4
                    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside
                    contentItem: ListView {
                        id: scaleList
                        clip: true
                        implicitHeight: Math.min(contentHeight, 210)
                        model: root.scaleOptions.length
                        currentIndex: root.selectedScaleIndex
                        boundsBehavior: Flickable.StopAtBounds
                        ScrollIndicator.vertical: ScrollIndicator {}
                        delegate: ItemDelegate {
                            id: scaleDelegate
                            required property int index
                            width: scaleList.width
                            height: 42
                            Accessible.name: root.scaleOptions[index].label
                            onClicked: {
                                root.scaleRequested(index)
                                scaleCombo.popup.close()
                            }
                            contentItem: Text {
                                text: root.scaleOptions[scaleDelegate.index].label
                                color: Theme.text
                                font.pixelSize: 13
                                font.weight: scaleDelegate.index === root.selectedScaleIndex
                                             ? Font.DemiBold : Font.Normal
                                verticalAlignment: Text.AlignVCenter
                                leftPadding: 8
                            }
                            background: Rectangle {
                                radius: 6
                                color: scaleDelegate.down ? "#263754"
                                       : scaleDelegate.index === root.selectedScaleIndex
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
                text: root.compatibilityScaling
                      ? qsTr("兼容放大会缩小远端工作区，再由 GPU 铺满屏幕；服务端完成切换后效果可见。")
                      : qsTr("实验性远端 DPI；服务器可能忽略此设置。")
                color: Theme.textMuted
                font.pixelSize: 11
                wrapMode: Text.Wrap
            }

            Repeater {
                model: root.resolutionOptions
                delegate: AppButton {
                    required property var modelData
                    required property int index
                    Layout.fillWidth: true
                    touchFriendly: true
                    primary: index === root.selectedResolutionIndex
                    text: modelData.label
                    Accessible.description: qsTr("切换被控桌面分辨率")
                    onClicked: {
                        root.resolutionRequested(index)
                        root.close()
                    }
                }
            }
        }
    }
}
