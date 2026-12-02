import QtQuick 2.15
import QtQuick.Layouts 1.15
import IronPulse.Theme 1.0

// 指标卡：一个大数字 + 标签 + 可选单位/趋势
// 用于设备详情页的实时值面板（W4 起每个点位一张卡）

Rectangle {
    id: root

    property string label: ""
    property string value: "—"
    property string unit: ""
    property color  valueColor: Theme.cText
    property string hint: ""
    property color  accent: Theme.cAccent

    implicitWidth:  content.implicitWidth + Theme.spaceMd * 2
    implicitHeight: content.implicitHeight + Theme.spaceMd * 2
    radius: Theme.radiusMd
    color: Theme.cSurface
    border.color: Theme.cBorder
    border.width: 1

    // 左侧色条：一眼区分指标类别
    Rectangle {
        width: 3
        height: parent.height - Theme.spaceMd
        anchors.left: parent.left
        anchors.leftMargin: Theme.spaceSm
        anchors.verticalCenter: parent.verticalCenter
        radius: 1.5
        color: root.accent
    }

    ColumnLayout {
        id: content
        anchors.fill: parent
        anchors.margins: Theme.spaceMd
        anchors.leftMargin: Theme.spaceMd + 4
        spacing: Theme.spaceXs

        Text {
            text: root.label
            color: Theme.cTextDim
            font.pixelSize: Theme.fontXs
            Layout.fillWidth: true
            elide: Text.ElideRight
        }

        RowLayout {
            spacing: 4
            Text {
                text: root.value
                color: root.valueColor
                font.pixelSize: Theme.fontXl
                font.bold: true
                font.family: "Consolas"
            }
            Text {
                text: root.unit
                color: Theme.cTextMuted
                font.pixelSize: Theme.fontSm
                Layout.alignment: Qt.AlignBottom
                Layout.bottomMargin: 6
            }
            Item { Layout.fillWidth: true }
        }

        Text {
            visible: root.hint !== ""
            text: root.hint
            color: Theme.cTextMuted
            font.pixelSize: Theme.fontXs
            Layout.fillWidth: true
            elide: Text.ElideRight
        }
    }
}
