import QtQuick 2.15
import IronPulse.Theme 1.0

// 轻量火花线：纯 QML Canvas，用于数值卡里的小趋势
// 与 TrendChartItem（C++ 自绘）刻意区分：
//   Sparkline 点数少（60 个），Canvas 足够，且能直接嵌在任意组件里
//   TrendChartItem 要处理 10 万点 + 30Hz 刷新，必须走 C++ 渲染
Item {
    id: root

    property var values: []
    property color lineColor: Theme.cAccent
    property int maxPoints: 60

    implicitHeight: 32

    Canvas {
        id: canvas
        anchors.fill: parent
        antialiasing: true

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            ctx.clearRect(0, 0, width, height)

            const vals = root.values
            if (!vals || vals.length < 2)
                return

            let lo = Infinity, hi = -Infinity
            for (let i = 0; i < vals.length; ++i) {
                const v = vals[i]
                if (v < lo) lo = v
                if (v > hi) hi = v
            }
            if (hi - lo < 1e-9) { lo -= 1; hi += 1 }

            const n = Math.min(vals.length, root.maxPoints)
            const stepX = width / (root.maxPoints - 1)
            const x0 = width - (n - 1) * stepX

            ctx.beginPath()
            for (let i = 0; i < n; ++i) {
                const v = vals[vals.length - n + i]
                const t = (v - lo) / (hi - lo)
                const x = x0 + i * stepX
                const y = height - 2 - t * (height - 4)
                if (i === 0) ctx.moveTo(x, y)
                else ctx.lineTo(x, y)
            }
            ctx.strokeStyle = root.lineColor
            ctx.lineWidth = 1.4
            ctx.lineJoin = "round"
            ctx.stroke()
        }

        Connections {
            target: root
            function onValuesChanged() { canvas.requestPaint() }
            function onLineColorChanged() { canvas.requestPaint() }
        }
    }
}
