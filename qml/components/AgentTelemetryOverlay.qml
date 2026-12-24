pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import PlaDesk

Rectangle {
    id: root
    required property var runtime
    required property var bitrateFormatter
    required property var bufferedFormatter

    width: Math.min(parent ? parent.width - 24 : 410, 410)
    height: telemetryLayout.implicitHeight + 18
    radius: 8
    color: "#D9141B29"
    border.width: 1
    border.color: Theme.border

    ColumnLayout {
        id: telemetryLayout
        anchors.fill: parent
        anchors.margins: 9
        spacing: 2

        Text {
            Layout.fillWidth: true
            text: qsTr("网络 ") + root.runtime.pathLabel
                  + qsTr("  ·  视频 ") + root.runtime.videoRouteLabel
                  + "  ·  RTT " + (root.runtime.rttMs >= 0
                                     ? root.runtime.rttMs + " ms" : "—")
                  + qsTr("  ·  估算延迟 ") + (root.runtime.estimatedLatencyMs >= 0
                                     ? root.runtime.estimatedLatencyMs + " ms" : "—")
            color: Theme.text
            font.pixelSize: 11
            elide: Text.ElideRight
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("帧率 ") + root.runtime.actualVideoFps
                  + qsTr(" FPS  ·  采集 ") + (root.runtime.captureLatencyMs >= 0
                                     ? root.runtime.captureLatencyMs + " ms" : "—")
                  + qsTr("  ·  编码 ") + (root.runtime.encodeLatencyMs >= 0
                                     ? root.runtime.encodeLatencyMs + " ms" : "—")
                  + qsTr("  ·  解码 ") + (root.runtime.decodeLatencyMs >= 0
                                     ? root.runtime.decodeLatencyMs + " ms" : "—")
                  + qsTr("  ·  呈现 ") + (root.runtime.presentationLatencyMs >= 0
                                     ? root.runtime.presentationLatencyMs + " ms" : "—")
            color: Theme.textMuted
            font.pixelSize: 11
            elide: Text.ElideRight
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("发送 ") + root.bitrateFormatter(root.runtime.sendBitrateBitsPerSecond)
                  + qsTr("  ·  主动丢帧 ") + root.runtime.droppedVideoFrames
                  + qsTr("  ·  积压 ") + root.bufferedFormatter(root.runtime.videoBufferedBytes)
            color: Theme.textMuted
            font.pixelSize: 11
            elide: Text.ElideRight
        }
        Text {
            Layout.fillWidth: true
            text: qsTr("自适应：") + root.runtime.adaptiveFramesPerSecond
                  + " FPS  ·  质量 " + root.runtime.adaptiveJpegQuality
                  + "  ·  缩放 " + root.runtime.adaptiveScalePercent + "%"
            color: Theme.textMuted
            font.pixelSize: 11
            elide: Text.ElideRight
        }
        Text {
            Layout.fillWidth: true
            text: root.runtime.nativeGamepadAvailable
                  ? qsTr("手柄：已启用 · ") + root.runtime.nativeGamepadBackend
                  : qsTr("手柄：被控端未启用虚拟手柄组件")
            color: root.runtime.nativeGamepadAvailable ? Theme.success : Theme.textMuted
            font.pixelSize: 11
            elide: Text.ElideRight
        }
    }
}
