import QtQuick
import QtQuick.Layouts
import PlaDesk

Rectangle {
    id: root
    property string text: ""
    property color dotColor: Theme.textMuted
    property bool compact: false
    implicitWidth: Math.min(190, statusText.implicitWidth + 34)
    implicitHeight: compact ? 26 : 28
    radius: height / 2
    color: Theme.surfaceRaised
    border.width: 1
    border.color: Theme.border
    clip: true

    RowLayout {
        id: content
        anchors.fill: parent
        anchors.leftMargin: 10
        anchors.rightMargin: 10
        spacing: 7
        Rectangle {
            Layout.preferredWidth: 7
            Layout.preferredHeight: 7
            Layout.alignment: Qt.AlignVCenter
            radius: 4
            color: root.dotColor
        }
        Text {
            id: statusText
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            text: root.text
            color: Theme.textMuted
            font.pixelSize: 12
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
        }
    }
}
