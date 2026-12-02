pragma Singleton
import QtQuick 2.15

// 主题 token 单例
//
// 为什么用 pragma Singleton 而不是 context property：
//   * 有类型（Theme.cAccent 拼错会在加载时报错，不是静默 undefined）
//   * 全局唯一，换主题只改一处
//   * Qt6 的 qmldir 里同样支持，迁移零成本
//
// 设计取向：深色工业风（HMI 现场常见），高对比度便于远距离读数。

QtObject {
    // ---- 背景层次 ----
    readonly property color cBg:        "#E8D8FF"
    readonly property color cSurface:   "#C8A2C8"
    readonly property color cSurfaceHi: "#9370DB"
    readonly property color cBorder:    "#7B2CBF"
    readonly property color cBorderHi:  "#4A148C"

    // ---- 文字 ----
    readonly property color cText:      "#000000"
    readonly property color cTextDim:   "#000000"
    readonly property color cTextMuted: "#000000"

    // ---- 语义色 ----
    readonly property color cAccent:    "#2f81f7"
    readonly property color cAccentDim: "#1f6feb"
    readonly property color cOk:        "#3fb950"
    readonly property color cWarn:      "#d29922"
    readonly property color cBad:       "#f85149"
    readonly property color cInfo:      "#58a6ff"

    // ---- 尺寸 ----
    readonly property int radiusSm:     6
    readonly property int radiusMd:     6
    readonly property int radiusLg:     12
    readonly property int spaceXs:      4
    readonly property int spaceSm:      8
    readonly property int spaceMd:      16
    readonly property int spaceLg:      24
    readonly property int spaceXl:      32

    // ---- 字号 ----
    readonly property int fontXs:       15
    readonly property int fontSm:       16
    readonly property int fontMd:       17
    readonly property int fontLg:       18
    readonly property int fontXl:       24
    readonly property int fontDisplay:  32

    // ---- 状态 → 颜色 的映射（集中在这里，避免各处散落三元表达式）----
    function statusColor(status) {
        switch (status) {
        case "online":       return cOk
        case "degraded":     return cWarn
        case "connecting":   return cInfo
        case "reconnecting": return cWarn
        case "offline":      return cBad
        case "fault":        return cBad
        default:             return cTextMuted
        }
    }

    function statusLabel(status) {
        switch (status) {
        case "online":       return qsTr("已连接")
        case "degraded":     return qsTr("降级")
        case "connecting":   return qsTr("连接中")
        case "reconnecting": return qsTr("重连中")
        case "offline":      return qsTr("离线")
        case "fault":        return qsTr("故障")
        default:             return qsTr("未知")
        }
    }

    function severityColor(severity) {
        switch (severity) {
        case 2:  return cBad      // Critical
        case 1:  return cWarn     // Warning
        default: return cInfo     // Info
        }
    }
}
