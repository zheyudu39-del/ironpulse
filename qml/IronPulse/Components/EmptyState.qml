import QtQuick 2.15
import QtQuick.Layouts 1.15
import IronPulse.Theme 1.0

// 空状态占位：图标 + 标题 + 说明 + 可选操作
ColumnLayout {
    id: root

    property string icon: "○"
    property string title: ""
    property string description: ""
    property alias  action: actionSlot.data

    spacing: Theme.spaceSm

    Text {
        text: root.icon
        color: Theme.cTextMuted
        font.pixelSize: 40
        Layout.alignment: Qt.AlignHCenter
    }
    Text {
        text: root.title
        color: Theme.cTextDim
        font.pixelSize: Theme.fontMd
        Layout.alignment: Qt.AlignHCenter
    }
    Text {
        visible: root.description !== ""
        text: root.description
        color: Theme.cTextMuted
        font.pixelSize: Theme.fontXs
        Layout.alignment: Qt.AlignHCenter
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.WordWrap
        Layout.maximumWidth: 320
    }
    RowLayout {
        id: actionSlot
        Layout.alignment: Qt.AlignHCenter
        Layout.topMargin: Theme.spaceXs
    }
}
