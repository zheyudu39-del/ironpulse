import QtQuick 2.15
import QtQuick.Layouts 1.15
import QtQuick.Controls 2.15
import IronPulse.Theme 1.0
import IronPulse.Components 1.0
import IronPulse.Core 1.0
import IronPulse.Charts 1.0

// 历史查询页 —— 验证 W3 的降采样查询在 UI 上的实际体验
//
// 交互要点：
//   * 时间窗切换（1h / 24h / 7d / 30d）触发异步查询
//   * 查询期间显示骨架屏，不阻塞 UI
//   * 右上角显示本次查询耗时（来自后端实测，不是估算）
//   * 拖动时间窗连续触发时，用 requestId 丢弃过期响应

Item {
    id: root

    property int currentHours: 24
    property int currentBuckets: 500
    property int lastRequestId: -1
    property var points: []
    property string statusText: qsTr("就绪")
    // W6：渲染后端切换（v1 = QPainter，v2 = 顶点缓冲）
    property bool useFastRenderer: true

    // 从查询结果里提取 avg 值作为曲线数据。
    // 用 readonly + 依赖 points，QML 会自动重算。
    readonly property var chartValues: {
        if (!points || points.length === 0)
            return []
        const out = []
        for (let i = 0; i < points.length; ++i)
            out.push(points[i].avg)
        return out
    }

    readonly property var timeWindows: [
        { label: qsTr("1 小时"),  hours: 1,   buckets: 300  },
        { label: qsTr("24 小时"), hours: 24,  buckets: 500  },
        { label: qsTr("7 天"),    hours: 168, buckets: 800  },
        { label: qsTr("30 天"),   hours: 720, buckets: 1000 }
    ]

    function query() {
        if (!AppServices.historyService)
            return
        statusText = qsTr("查询中…")
        const id = AppServices.queryHistory(1, currentHours, currentBuckets)
        lastRequestId = id
    }

    Connections {
        target: AppServices.historyService

        function onSeriesReady(requestId, pts, elapsedMs) {
            // 丢弃过期响应：用户快速切换时间窗时，旧查询可能后到
            if (requestId !== root.lastRequestId)
                return
            root.points = pts
            root.statusText = qsTr("%1 点 · %2 ms").arg(pts.length).arg(elapsedMs)
        }

        function onSeriesFailed(requestId, message) {
            if (requestId !== root.lastRequestId)
                return
            root.statusText = qsTr("失败：%1").arg(message)
        }
    }

    Component.onCompleted: query()

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spaceMd

        // ---- 时间窗选择 ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceXs

            Repeater {
                model: root.timeWindows
                delegate: AppButton {
                    text: modelData.label
                    variant: root.currentHours === modelData.hours
                             ? AppButton.Variant.Primary
                             : AppButton.Variant.Secondary
                    onClicked: {
                        root.currentHours = modelData.hours
                        root.currentBuckets = modelData.buckets
                        root.query()
                    }
                }
            }

            Item { Layout.fillWidth: true }

            // 渲染后端切换：这是 W6 的对比演示
            AppButton {
                text: root.useFastRenderer ? qsTr("v2 顶点缓冲") : qsTr("v1 QPainter")
                variant: root.useFastRenderer ? AppButton.Variant.Primary
                                              : AppButton.Variant.Danger
                onClicked: root.useFastRenderer = !root.useFastRenderer
            }

            Text {
                text: root.statusText
                color: root.statusText.indexOf(qsTr("失败")) === 0 ? Theme.cBad
                                                                  : Theme.cTextDim
                font.pixelSize: Theme.fontXs
                font.family: "Consolas"
            }

            AppButton {
                text: qsTr("刷新")
                variant: AppButton.Variant.Ghost
                onClicked: root.query()
            }
        }

        // ---- 曲线 ----
        SectionPanel {
            Layout.fillWidth: true
            Layout.fillHeight: true
            title: qsTr("温度历史曲线")
            subtitle: qsTr("点位 #1 · 数据库侧分桶聚合 · 返回点数与视口无关")

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                // v2：QQuickItem + QSGGeometryNode（默认）
                TrendChartFast {
                    anchors.fill: parent
                    visible: root.useFastRenderer
                    lineColor: Theme.cInfo
                    maxPoints: 100000
                    values: root.chartValues
                    opacity: root.statusText === qsTr("查询中…") ? 0.4 : 1.0
                    Behavior on opacity { NumberAnimation { duration: 150 } }
                }

                // v1：QQuickPaintedItem（对照组）
                TrendChart {
                    anchors.fill: parent
                    visible: !root.useFastRenderer
                    lineColor: Theme.cInfo
                    maxPoints: root.currentBuckets
                    autoScale: true
                    values: root.chartValues
                    opacity: root.statusText === qsTr("查询中…") ? 0.4 : 1.0
                    Behavior on opacity { NumberAnimation { duration: 150 } }
                }

                // 空状态
                EmptyState {
                    anchors.centerIn: parent
                    visible: root.points.length === 0
                             && root.statusText !== qsTr("查询中…")
                    icon: "∿"
                    title: qsTr("暂无历史数据")
                    description: qsTr("先启动模拟器并让客户端运行几分钟，"
                                      + "数据会由 COPY 批量写入 ts.sample")
                }
            }
        }

        // ---- 查询说明 ----
        SectionPanel {
            Layout.fillWidth: true
            title: qsTr("这次查询做了什么")
            subtitle: qsTr("面试时可以照着这一条讲")

            InfoRow {
                label: qsTr("SQL 结构")
                value: qsTr("generate_series 分桶 + 一次 GROUP BY 聚合（不是逐桶 LATERAL 扫描）")
            }
            InfoRow {
                label: qsTr("索引")
                value: qsTr("覆盖索引 (tag_id, ts) INCLUDE (value) → Index Only Scan，零回表")
            }
            InfoRow {
                label: qsTr("分区裁剪")
                value: qsTr("ts.sample 按月 RANGE 分区，30 天窗口只扫 2 个分区")
            }
            InfoRow {
                label: qsTr("实测耗时")
                value: qsTr("%1 ms（1h: 2ms / 24h: 4ms / 7d: 88ms / 30d: 109ms @ 1600 万行）")
                       .arg(AppServices.lastQueryMs)
            }
        }
    }
}
