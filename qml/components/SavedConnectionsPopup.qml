pragma ComponentBehavior: Bound
// Controls intentionally keep ids inside deferred contentItem trees for styling.
// qmllint disable deferred-property-id

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PlaDesk

Popup {
    id: popup

    required property var controller
    required property Item anchorItem

    parent: Overlay.overlay
    width: Math.min(408, parent ? parent.width - 48 : 408)
    height: 59 + Math.min(264, Math.max(88, savedProfileList.contentHeight))
    x: parent && anchorItem
       ? Math.max(24, Math.min(parent.width - width - 24,
                               anchorItem.mapToItem(parent, 0, 0).x
                               + anchorItem.width - width)) : 0
    y: parent && anchorItem
       ? Math.max(24, Math.min(parent.height - height - 24,
                               anchorItem.mapToItem(parent, 0, anchorItem.height + 7).y)) : 0
    padding: 0
    closePolicy: Popup.CloseOnEscape | Popup.CloseOnPressOutside

    background: Rectangle {
        color: Theme.surface
        radius: Theme.radius
        border.width: 1
        border.color: Theme.border
    }

    contentItem: ColumnLayout {
        spacing: 0

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 58
            Layout.leftMargin: 18
            Layout.rightMargin: 18
            spacing: 8

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 2
                Text {
                    text: qsTr("已保存连接")
                    color: Theme.text
                    font.pixelSize: 15
                    font.weight: Font.DemiBold
                }
                Text {
                    text: qsTr("选择后只填充连接信息，密码不会显示")
                    color: Theme.textMuted
                    font.pixelSize: 11
                }
            }
            Rectangle {
                implicitWidth: profileCountText.implicitWidth + 14
                implicitHeight: 24
                radius: 12
                color: Theme.surfaceRaised
                border.width: 1
                border.color: Theme.border
                Text {
                    id: profileCountText
                    anchors.centerIn: parent
                    text: popup.controller.profileCount
                    color: Theme.textMuted
                    font.pixelSize: 11
                    font.weight: Font.Medium
                }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 1
            color: Theme.border
        }

        Item {
            Layout.fillWidth: true
            Layout.fillHeight: true

            ListView {
                id: savedProfileList
                anchors.fill: parent
                clip: true
                model: popup.controller.profiles
                boundsBehavior: Flickable.StopAtBounds
                currentIndex: -1

                ScrollBar.vertical: ScrollBar {
                    policy: ScrollBar.AsNeeded
                    width: 6
                    contentItem: Rectangle {
                        implicitWidth: 3
                        radius: 2
                        color: Theme.border
                    }
                    background: Item {}
                }

                delegate: Item {
                    id: profileDelegate
                    required property string profileId
                    required property string displayName
                    required property string host
                    required property int port
                    required property string username
                    required property string domain
                    required property bool hasStoredPassword

                    width: savedProfileList.width
                    height: 74

                    Button {
                        id: selectProfileButton
                        anchors.left: parent.left
                        anchors.right: deleteProfileButton.left
                        anchors.top: parent.top
                        anchors.bottom: parent.bottom
                        anchors.rightMargin: 5
                        leftPadding: 18
                        rightPadding: 8
                        hoverEnabled: true
                        Accessible.name: qsTr("连接 %1").arg(profileDelegate.displayName)
                        onClicked: popup.controller.selectProfile(profileDelegate.profileId)

                        contentItem: Column {
                            spacing: 4
                            Text {
                                width: parent.width
                                text: profileDelegate.displayName.length > 0
                                      ? profileDelegate.displayName : profileDelegate.host
                                color: Theme.text
                                font.pixelSize: 13
                                font.weight: Font.Medium
                                elide: Text.ElideRight
                            }
                            Text {
                                width: parent.width
                                text: profileDelegate.host + ":" + profileDelegate.port
                                      + "  ·  "
                                      + (profileDelegate.domain.length > 0
                                         ? profileDelegate.domain + "\\" : "")
                                      + profileDelegate.username
                                color: Theme.textMuted
                                font.pixelSize: 11
                                elide: Text.ElideMiddle
                            }
                            Text {
                                visible: profileDelegate.hasStoredPassword
                                text: qsTr("●  密码已存入系统凭据库")
                                color: Theme.success
                                font.pixelSize: 10
                            }
                        }
                        background: Rectangle {
                            color: selectProfileButton.down ? "#24304A"
                                 : selectProfileButton.hovered ? Theme.surfaceRaised
                                 : "transparent"
                        }
                    }

                    Button {
                        id: deleteProfileButton
                        anchors.right: parent.right
                        anchors.rightMargin: 12
                        anchors.verticalCenter: parent.verticalCenter
                        implicitWidth: 52
                        implicitHeight: 30
                        hoverEnabled: true
                        Accessible.name: qsTr("删除 %1").arg(profileDelegate.displayName)
                        onClicked: {
                            deleteProfileDialog.profileId = profileDelegate.profileId
                            deleteProfileDialog.profileName = profileDelegate.displayName.length > 0
                                                              ? profileDelegate.displayName
                                                              : profileDelegate.host
                            popup.close()
                            deleteProfileDialog.open()
                        }
                        contentItem: Text {
                            text: qsTr("删除")
                            color: deleteProfileButton.enabled ? Theme.danger : Theme.textMuted
                            font.pixelSize: 12
                            font.weight: Font.Medium
                            horizontalAlignment: Text.AlignHCenter
                            verticalAlignment: Text.AlignVCenter
                        }
                        background: Rectangle {
                            radius: 6
                            color: deleteProfileButton.down ? "#3B2029"
                                 : deleteProfileButton.hovered ? "#2A1B24" : "transparent"
                            border.width: 1
                            border.color: deleteProfileButton.hovered ? Theme.danger : "transparent"
                        }
                    }

                    Rectangle {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        anchors.leftMargin: 18
                        anchors.rightMargin: 18
                        height: 1
                        color: Theme.border
                    }
                }
            }

            Column {
                visible: popup.controller.profileCount === 0
                anchors.centerIn: parent
                spacing: 5
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("还没有已保存连接")
                    color: Theme.text
                    font.pixelSize: 13
                    font.weight: Font.Medium
                }
                Text {
                    anchors.horizontalCenter: parent.horizontalCenter
                    text: qsTr("连接前勾选“保存此连接和密码”")
                    color: Theme.textMuted
                    font.pixelSize: 11
                }
            }
        }
    }

    Dialog {
        id: deleteProfileDialog
        property string profileId: ""
        property string profileName: ""

        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(420, parent ? parent.width - 48 : 420)
        modal: true
        closePolicy: Popup.CloseOnEscape
        title: qsTr("删除已保存连接？")
        background: Rectangle {
            color: Theme.surface
            radius: Theme.radius
            border.width: 1
            border.color: Theme.border
        }
        header: Text {
            text: deleteProfileDialog.title
            color: Theme.text
            font.pixelSize: 18
            font.weight: Font.DemiBold
            padding: 22
        }
        contentItem: Text {
            text: qsTr("将删除“%1”的连接信息，并从系统凭据库移除对应密码。")
                  .arg(deleteProfileDialog.profileName)
            color: Theme.textMuted
            font.pixelSize: 13
            wrapMode: Text.Wrap
        }
        footer: DialogButtonBox {
            background: Item {}
            AppButton {
                text: qsTr("取消")
                onClicked: deleteProfileDialog.close()
            }
            AppButton {
                text: qsTr("删除")
                danger: true
                onClicked: {
                    popup.controller.removeProfile(deleteProfileDialog.profileId)
                    deleteProfileDialog.close()
                }
            }
        }
    }
}
