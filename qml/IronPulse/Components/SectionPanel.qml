import QtQuick 2.15
import QtQuick.Layouts 1.15
import IronPulse.Theme 1.0

// 分区面板：标题 + 可选副标题/操作区 + 内容插槽
// 统一所有页面的卡片外观，避免每页重复写 Rectangle + border

Rectangle {
    id: root

    property string title: ""
    property string subtitle: ""
    default property alias content: body.data
    property alias  headerExtra: extraSlot.data
    property int    contentPadding: Theme.spaceMd

    implicitHeight: layout.implicitHeight
    radius: Theme.radiusMd
    color: Theme.cSurface
    border.color: Theme.cBorder
    border.width: 1

    ColumnLayout {
        id: layout
        anchors.fill: parent
        anchors.margins: root.contentPadding
        spacing: Theme.spaceSm

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceSm
            visible: root.title !== "" || root.subtitle !== ""

            ColumnLayout {
                spacing: 1
                Text {
                    visible: root.title !== ""
                    text: root.title
                    color: Theme.cText
                    font.pixelSize: Theme.fontMd
                    font.bold: true
                }
                Text {
                    visible: root.subtitle !== ""
                    text: root.subtitle
                    color: Theme.cTextMuted
                    font.pixelSize: Theme.fontXs
                }
            }

            Item { Layout.fillWidth: true }
            RowLayout { id: extraSlot; spacing: Theme.spaceXs }
        }

        ColumnLayout {
            id: body
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spaceSm
        }
    }
}
