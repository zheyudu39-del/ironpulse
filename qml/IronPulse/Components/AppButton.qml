import QtQuick 2.15
import QtQuick.Controls 2.15
import IronPulse.Theme 1.0

// 统一样式的按钮
//
// Qt6 迁移注意：Controls 1 的 Style 机制在 Qt6 已移除，
// 正确做法就是重写 background / contentItem —— 本组件已是这个写法，迁移零成本。

Button {
    id: control

    enum Variant { Primary, Secondary, Danger, Ghost }
    property int variant: AppButton.Variant.Secondary

    implicitHeight: 32
    implicitWidth: Math.max(80, contentText.implicitWidth + Theme.spaceMd * 2)

    font.pixelSize: Theme.fontSm

    readonly property color _fg: {
        switch (variant) {
        case AppButton.Variant.Primary:   return "#80ffffff"
        case AppButton.Variant.Danger:    return "#80ffffff"
        case AppButton.Variant.Ghost:     return Theme.cTextDim
        default:                          return Theme.cText
        }
    }
    readonly property color _bg: {
        switch (variant) {//按悬停变色
        case AppButton.Variant.Primary:   return control.hovered ? Theme.cAccent : Theme.cAccentDim
        case AppButton.Variant.Danger:    return control.hovered ? "#da3633" : "#b62324"
        case AppButton.Variant.Ghost:     return control.hovered ? Theme.cSurfaceHi : "transparent"
        default:                          return control.hovered ? Theme.cSurfaceHi : Theme.cSurface
        }
    }

    background: Rectangle {
        radius: Theme.radiusSm
        color: control._bg
        border.color: control.variant === AppButton.Variant.Ghost ? "transparent" : Theme.cBorder
        border.width: 1
        opacity: control.enabled ? 1.0 : 0.45
    }

    contentItem: Text {
        id: contentText
        text: control.text
        color: control._fg
        font: control.font
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
