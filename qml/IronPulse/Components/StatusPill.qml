import QtQuick 2.15
import QtQuick.Layouts 1.15
import IronPulse.Theme 1.0

// 状态胶囊：圆点 + 文字，用于连接状态、设备在线状态
//
// 组件化要点：
//   * 用 property 暴露语义（status / label），颜色映射交给 Theme 单例
//   * implicitWidth/Height 由内容决定，方便外层 Layout 自动排布
//   * 不写死字号/间距，全部来自 Theme

Item {
    id: root

    property string status: "offline"
    property string label: Theme.statusLabel(status)
    property bool showDot: true
    property bool compact: false

    readonly property color pillColor: Theme.statusColor(status)

    implicitWidth:  pillRow.implicitWidth + (compact ? 16 : 24)
    implicitHeight: compact ? 22 : 28

    Rectangle {
        anchors.fill: parent
        radius: height / 2
        color: Qt.rgba(root.pillColor.r, root.pillColor.g, root.pillColor.b, 0.14)
        border.color: Qt.rgba(root.pillColor.r, root.pillColor.g, root.pillColor.b, 0.55)
        border.width: 1

        RowLayout {
            id: pillRow
            anchors.centerIn: parent
            spacing: root.compact ? 5 : 7

            // 呼吸点：在线时常亮，离线时暗
            Rectangle {
                visible: root.showDot
                width: root.compact ? 6 : 7
                height: width
                radius: width / 2
                color: root.pillColor

                SequentialAnimation on opacity {
                    running: root.status === "online" || root.status === "connecting"
                             || root.status === "reconnecting"
                    loops: Animation.Infinite
                    NumberAnimation { to: 0.45; duration: 900; easing.type: Easing.InOutQuad }
                    NumberAnimation { to: 1.0;  duration: 900; easing.type: Easing.InOutQuad }
                }
            }

            Text {
                text: root.label
                color: root.pillColor
                font.pixelSize: root.compact ? Theme.fontXs : Theme.fontSm
                font.bold: root.status === "online"
            }
        }
    }
}
