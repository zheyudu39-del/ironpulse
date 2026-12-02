import QtQuick 2.15
import QtQuick.Layouts 1.15
import IronPulse.Theme 1.0
import IronPulse.Core 1.0
// TrendChart 由 ip_quick 注册（qmlRegisterType("IronPulse.Charts", ...)）。
// 少了这行，这个组件整体加载失败，卡片全空白。
import IronPulse.Charts 1.0

// 仪表盘上的一个卡片：可拖动、可删除
//
// 拖拽实现要点（面试可讲）：
//   * 用 DragHandler（Qt 5.15 新 API）而不是 MouseArea 手动算偏移
//   * 拖动时提升 z，松手时由父级 DashboardGrid 做网格吸附
//   * 不用 Drag/DropArea 的 MIME 机制 —— 那是跨组件传数据的场景，
//     这里只是"同一容器内改坐标"，直接改模型更直接
Rectangle {
    id: tile

    property int widgetId: 0
    property string kind: "trend"
    property string title: ""
    // QML 没有 qint64 这个类型，写 `property qint64 x` 会让整个组件加载失败。
    // tagId 的实际范围远小于 2^31，用 double 更稳妥（int 在 JS 里也是 double），
    // 传给 C++ 的 qint64 参数时 Qt 会自动转换。
    property double tagId: 0
    property color accent: Theme.cAccent
    property var historyValues: []

    signal dragStarted()//拖拽实现信号
    signal dragMoved(real sceneX, real sceneY)
    signal dragFinished(real sceneX, real sceneY)
    signal removeRequested()

    radius: Theme.radiusMd
    color: Theme.cSurface
    border.color: dragHandler.active ? Theme.cAccent : Theme.cBorder
    border.width: 1
    clip: true

    // 拖动时稍微放大 + 阴影感（用不透明度模拟，避免额外特效开销）
    scale: dragHandler.active ? 1.02 : 1.0
    opacity: dragHandler.active ? 0.92 : 1.0
    z: dragHandler.active ? 100 : 1

    Behavior on scale { NumberAnimation { duration: 120; easing.type: Easing.OutQuad } }

    DragHandler {
        id: dragHandler
        target: null          // 不直接移动 target，交给父级做网格吸附

        onActiveChanged: {
            if (active)
                tile.dragStarted()
            else
                tile.dragFinished(centroid.scenePosition.x, centroid.scenePosition.y)
        }
        onCentroidChanged: {
            if (active)
                tile.dragMoved(centroid.scenePosition.x, centroid.scenePosition.y)
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.spaceSm
        spacing: Theme.spaceXs

        // 标题栏
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceXs

            Rectangle {
                width: 3; height: 12; radius: 1.5
                color: tile.accent
            }
            Text {
                text: tile.title
                color: Theme.cText
                font.pixelSize: Theme.fontXs
                font.bold: true
                Layout.fillWidth: true
                elide: Text.ElideRight
            }
            Text {
                text: "⠿"
                color: Theme.cTextMuted
                font.pixelSize: Theme.fontMd
                visible: dragHandler.active || tileMouse.containsMouse
            }
            Text {
                text: "✕"
                color: tileMouse.containsMouse ? Theme.cBad : Theme.cTextMuted
                font.pixelSize: Theme.fontXs
                MouseArea {
                    anchors.fill: parent
                    anchors.margins: -4
                    cursorShape: Qt.PointingHandCursor
                    onClicked: tile.removeRequested()
                }
            }
        }

        // 内容：按 kind 切换
        Loader {
            Layout.fillWidth: true
            Layout.fillHeight: true
            sourceComponent: tile.kind === "trend" ? trendComp
                             : tile.kind === "gauge" ? gaugeComp
                                                     : valueComp
        }
    }

    MouseArea {
        id: tileMouse
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.NoButton     // 只用来感知 hover，不拦截点击
    }

    // ---- 趋势图 ----
    Component {
        id: trendComp
        Item {
            TrendChart {
                anchors.fill: parent
                lineColor: tile.accent
                maxPoints: 120
            }
        }
    }

    // ---- 仪表（环形进度）----
    Component {
        id: gaugeComp
        Item {
            property real pct: 0.0
            Canvas {
                id: gaugeCanvas
                anchors.centerIn: parent
                width: Math.min(parent.width, parent.height)
                height: width
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    const cx = width / 2, cy = height / 2
                    const r = Math.min(cx, cy) - 6
                    const start = Math.PI * 0.75
                    const span = Math.PI * 1.5

                    ctx.beginPath()
                    ctx.arc(cx, cy, r, start, start + span)
                    ctx.strokeStyle = "#30363d"
                    ctx.lineWidth = 6
                    ctx.lineCap = "round"
                    ctx.stroke()

                    ctx.beginPath()
                    ctx.arc(cx, cy, r, start, start + span * Math.max(0, Math.min(1, parent.pct)))
                    ctx.strokeStyle = tile.accent
                    ctx.stroke()
                }
            }
        }
    }

    // ---- 数值卡 ----
    Component {
        id: valueComp
        Item {
            Text {
                anchors.centerIn: parent
                text: "—"
                color: tile.accent
                font.pixelSize: Theme.fontLg
                font.bold: true
                font.family: "Consolas"
            }
        }
    }
}
