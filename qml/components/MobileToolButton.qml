import QtQuick
import QtQuick.Controls
import PlaDesk

// The named Canvas is intentionally nested in the deferred button content so
// color/name changes can request an immediate repaint.
// qmllint disable deferred-property-id

Button {
    id: control

    property string iconName: "info"
    property bool danger: false
    readonly property color iconColor: !enabled ? Theme.textMuted
                                               : danger ? Theme.danger : Theme.text

    implicitWidth: 58
    implicitHeight: 54
    hoverEnabled: false
    Accessible.name: text

    contentItem: Column {
        spacing: 2

        Item {
            width: parent.width
            height: 25

            Canvas {
                id: iconCanvas
                anchors.centerIn: parent
                width: 24
                height: 24

                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.strokeStyle = control.iconColor
                    ctx.fillStyle = control.iconColor
                    ctx.lineWidth = 1.8
                    ctx.lineCap = "round"
                    ctx.lineJoin = "round"

                    if (control.iconName === "keyboard") {
                        ctx.strokeRect(3, 5, 18, 14)
                        for (let row = 0; row < 2; ++row) {
                            for (let column = 0; column < 5; ++column) {
                                ctx.fillRect(5 + column * 3.1, 8 + row * 3.4, 1.5, 1.5)
                            }
                        }
                        ctx.beginPath(); ctx.moveTo(7, 16); ctx.lineTo(17, 16); ctx.stroke()
                    } else if (control.iconName === "shield") {
                        ctx.beginPath(); ctx.moveTo(12, 3); ctx.lineTo(20, 6)
                        ctx.lineTo(19, 13); ctx.quadraticCurveTo(18, 19, 12, 21)
                        ctx.quadraticCurveTo(6, 19, 5, 13); ctx.lineTo(4, 6)
                        ctx.closePath(); ctx.stroke()
                        ctx.beginPath(); ctx.moveTo(8, 12); ctx.lineTo(11, 15)
                        ctx.lineTo(16, 9); ctx.stroke()
                    } else if (control.iconName === "display") {
                        ctx.strokeRect(3, 4, 18, 13)
                        ctx.beginPath(); ctx.moveTo(9, 21); ctx.lineTo(15, 21)
                        ctx.moveTo(12, 17); ctx.lineTo(12, 21); ctx.stroke()
                    } else if (control.iconName === "file") {
                        ctx.beginPath(); ctx.moveTo(6, 3); ctx.lineTo(15, 3)
                        ctx.lineTo(20, 8); ctx.lineTo(20, 21); ctx.lineTo(6, 21)
                        ctx.closePath(); ctx.stroke()
                        ctx.beginPath(); ctx.moveTo(15, 3); ctx.lineTo(15, 8)
                        ctx.lineTo(20, 8); ctx.moveTo(9, 13); ctx.lineTo(17, 13)
                        ctx.moveTo(9, 17); ctx.lineTo(15, 17); ctx.stroke()
                    } else if (control.iconName === "back") {
                        ctx.beginPath(); ctx.moveTo(10, 5); ctx.lineTo(3, 12)
                        ctx.lineTo(10, 19); ctx.moveTo(4, 12); ctx.lineTo(20, 12)
                        ctx.stroke()
                    } else if (control.iconName === "collapse") {
                        ctx.beginPath(); ctx.moveTo(5, 9); ctx.lineTo(12, 16)
                        ctx.lineTo(19, 9); ctx.stroke()
                    } else if (control.iconName === "disconnect") {
                        ctx.beginPath(); ctx.arc(12, 13, 8, -0.7, 3.84)
                        ctx.stroke()
                        ctx.beginPath(); ctx.moveTo(12, 3); ctx.lineTo(12, 12); ctx.stroke()
                    } else {
                        ctx.beginPath(); ctx.arc(12, 12, 9, 0, Math.PI * 2); ctx.stroke()
                        ctx.beginPath(); ctx.moveTo(12, 10); ctx.lineTo(12, 17); ctx.stroke()
                        ctx.beginPath(); ctx.arc(12, 7, 0.9, 0, Math.PI * 2); ctx.fill()
                    }
                }

                Connections {
                    target: control
                    function onIconColorChanged() { iconCanvas.requestPaint() }
                    function onIconNameChanged() { iconCanvas.requestPaint() }
                }
            }
        }

        Text {
            width: parent.width
            text: control.text
            color: control.iconColor
            font.pixelSize: 11
            font.weight: Font.Medium
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }
    }

    background: Rectangle {
        radius: Theme.radiusSmall
        color: control.down ? Theme.surfaceRaised : "transparent"
        border.width: control.activeFocus ? 1 : 0
        border.color: Theme.borderFocus
    }
}
