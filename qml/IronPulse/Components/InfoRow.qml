import QtQuick 2.15
import QtQuick.Layouts 1.15
import IronPulse.Theme 1.0

// 键值行：左标签右值，值可选中复制（排障时用户常要贴日志/连接串）
RowLayout {
    id: root

    property string label: ""
    property string value: ""
    property int    labelWidth: 110
    property color  valueColor: Theme.cText

    Layout.fillWidth: true
    spacing: Theme.spaceSm

    Text {
        text: root.label
        color: Theme.cTextDim
        font.pixelSize: Theme.fontSm
        Layout.preferredWidth: root.labelWidth
    }

    TextEdit {
        text: root.value
        color: root.valueColor
        font.pixelSize: Theme.fontSm
        readOnly: true
        selectByMouse: true
        wrapMode: TextEdit.Wrap
        Layout.fillWidth: true
    }
}
