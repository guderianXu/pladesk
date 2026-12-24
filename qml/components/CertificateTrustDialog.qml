import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import PlaDesk

Dialog {
    id: dialog

    property bool certificateChanged: false
    property string endpoint: ""
    property string fingerprint: ""
    signal responseRequested(bool accepted)

    parent: Overlay.overlay
    anchors.centerIn: parent
    modal: true
    closePolicy: Popup.NoAutoClose
    width: Math.min(520, parent ? parent.width - 48 : 520)
    title: certificateChanged ? qsTr("服务器证书已变化") : qsTr("首次连接此服务器")

    background: Rectangle {
        color: Theme.surface
        radius: Theme.radius
        border.width: 1
        border.color: dialog.certificateChanged ? Theme.danger : Theme.border
    }
    header: Text {
        text: dialog.title
        color: dialog.certificateChanged ? Theme.danger : Theme.text
        font.pixelSize: 18
        font.weight: Font.DemiBold
        padding: 22
    }
    contentItem: ColumnLayout {
        spacing: 12
        Text {
            Layout.fillWidth: true
            text: dialog.certificateChanged
                  ? qsTr("证书指纹与已保存记录不同。除非你确认服务器证书刚刚更换，否则请拒绝连接。")
                  : qsTr("请通过可信渠道核对服务器证书指纹。信任后，相同端点和指纹不会再次询问。")
            color: Theme.textMuted
            wrapMode: Text.Wrap
            font.pixelSize: 13
        }
        Text { text: qsTr("服务器端点"); color: Theme.textMuted; font.pixelSize: 12 }
        Text {
            Layout.fillWidth: true
            text: dialog.endpoint
            color: Theme.text
            font.pixelSize: 14
            elide: Text.ElideMiddle
        }
        Text { text: qsTr("SHA-256 指纹"); color: Theme.textMuted; font.pixelSize: 12 }
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 66
            color: Theme.field
            radius: Theme.radiusSmall
            border.width: 1
            border.color: Theme.border
            Text {
                anchors.fill: parent
                anchors.margins: 11
                text: dialog.fingerprint
                color: Theme.text
                font.family: "monospace"
                font.pixelSize: 12
                wrapMode: Text.WrapAnywhere
            }
        }
    }
    footer: DialogButtonBox {
        background: Item {}
        AppButton {
            text: qsTr("拒绝")
            danger: true
            onClicked: {
                dialog.close()
                dialog.responseRequested(false)
            }
        }
        AppButton {
            text: dialog.certificateChanged ? qsTr("更新信任并连接") : qsTr("信任并连接")
            primary: true
            onClicked: {
                dialog.close()
                dialog.responseRequested(true)
            }
        }
    }
}
