import QtQuick 2.15
import QtQuick.Layouts 1.15
import QtQuick.Controls 2.15
import IronPulse.Theme 1.0
import IronPulse.Components 1.0
import IronPulse.Core 1.0

// 可拖拽仪表盘 —— W4 的核心交付
//
// 网格系统（面试可讲）：
//   * 12 列自适应：列宽 = (宽度 - 间距) / 12，窗口缩放时自动重排
//   * 行高固定（110px），卡片高度 = rowSpan * (行高 + 间距)
//   * 拖动时实时预览位置，松手后吸附到最近的格子
//   * 布局存 JSONB（见 DashboardModel），带 version 乐观锁
//
// 为什么用网格而不是自由像素定位：
//   自由定位在窗口尺寸变化时会错位、重叠。网格是 Grafana / Tableau 的标准做法，
//   也是"可维护的布局"与"能拖但难用"的分界线。

Item {
    id: root

    readonly property int gridColumns: 12
    readonly property int rowHeight: 110
    readonly property int gap: Theme.spaceSm
    readonly property real colWidth: (width - gap * (gridColumns - 1)) / gridColumns

    // 拖动预览状态
    property int dragIndex: -1
    property real dragX: 0
    property real dragY: 0
    property real dragStartX: 0
    property real dragStartY: 0

    function cellX(col) { return col * (colWidth + gap) }
    function cellY(row) { return row * (rowHeight + gap) }
    function colAt(px) {
        const c = Math.round(px / (colWidth + gap))
        return Math.max(0, Math.min(gridColumns - 1, c))
    }
    function rowAt(py) {
        return Math.max(0, Math.round(py / (rowHeight + gap)))
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spaceSm

        // ---- 工具栏 ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceSm

            StatusPill {
                status: AppServices.dbStatus
                compact: true
            }

            Text {
                text: qsTr("%1 个卡片").arg(AppServices.dashboardModel
                                            ? AppServices.dashboardModel.count : 0)
                color: Theme.cTextDim
                font.pixelSize: Theme.fontSm
            }

            Text {
                visible: AppServices.dashboardModel && AppServices.dashboardModel.dirty
                text: qsTr("· 未保存")
                color: Theme.cWarn
                font.pixelSize: Theme.fontXs
            }

            Item { Layout.fillWidth: true }

            AppButton {
                text: qsTr("重置布局")
                variant: AppButton.Variant.Ghost
                onClicked: AppServices.dashboardModel.resetToDefault()
            }

            AppButton {
                text: AppServices.dashboardModel && AppServices.dashboardModel.dirty
                      ? qsTr("保存布局") : qsTr("已保存")
                variant: AppButton.Variant.Primary
                enabled: AppServices.dashboardModel && AppServices.dashboardModel.dirty
                onClicked: AppServices.dashboardModel.save()
            }
        }

        // ---- 网格画布 ----
        Item {
            id: canvas
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            // 背景网格（仅拖动时可见，提示可落位）
            Repeater {
                model: root.gridColumns
                delegate: Rectangle {
                    x: root.cellX(index)
                    y: 0
                    width: root.colWidth
                    height: canvas.height
                    color: root.dragIndex >= 0 ? Qt.rgba(0.18, 0.51, 0.97, 0.04)
                                               : "transparent"
                    border.color: root.dragIndex >= 0 ? Qt.rgba(0.18, 0.51, 0.97, 0.10)
                                                      : "transparent"
                    border.width: 1
                }
            }

            // 卡片
            Repeater {
                id: tileRepeater
                model: AppServices.dashboardModel

                delegate: DashboardTile {
                    id: tile

                    readonly property bool isDragging: root.dragIndex === index

                    // 位置：拖动中的卡片跟手，其余按模型坐标
                    x: isDragging ? root.dragX : root.cellX(model.col)
                    y: isDragging ? root.dragY : root.cellY(model.row)
                    width: model.colSpan * root.colWidth + (model.colSpan - 1) * root.gap
                    height: model.rowSpan * root.rowHeight + (model.rowSpan - 1) * root.gap

                    widgetId: model.widgetId
                    kind: model.kind
                    title: model.title
                    tagId: model.tagId
                    accent: ["#2f81f7", "#3fb950", "#d29922", "#a371f7",
                             "#f85149", "#58a6ff"][index % 6]

                    onDragStarted: {
                        root.dragIndex = index
                        root.dragStartX = tile.x
                        root.dragStartY = tile.y
                        root.dragX = tile.x
                        root.dragY = tile.y
                    }

                    onDragMoved: function(sceneX, sceneY) {
                        // 场景坐标 → 画布局部坐标，减去初始偏移得到跟手位置
                        const local = canvas.mapFromItem(null, sceneX, sceneY)
                        root.dragX = Math.max(0, Math.min(canvas.width - tile.width,
                                                          local.x - tile.width / 2))
                        root.dragY = Math.max(0, local.y - tile.height / 2)
                    }

                    onDragFinished: function(sceneX, sceneY) {
                        const local = canvas.mapFromItem(null, sceneX, sceneY)
                        const col = root.colAt(local.x - tile.width / 2)
                        const row = root.rowAt(local.y - tile.height / 2)
                        AppServices.dashboardModel.moveWidget(index, col, row,
                                                             model.colSpan, model.rowSpan)
                        root.dragIndex = -1
                    }

                    onRemoveRequested: AppServices.dashboardModel.removeWidget(index)
                }
            }

            // 空状态
            EmptyState {
                anchors.centerIn: parent
                visible: AppServices.dashboardModel
                         && AppServices.dashboardModel.count === 0
                icon: "▦"
                title: qsTr("看板为空")
                description: qsTr("点击下方「添加卡片」开始搭建")
            }
        }

        // ---- 底部操作 ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceXs

            AppButton {
                text: qsTr("+ 趋势图")
                onClicked: AppServices.dashboardModel.addWidget(1, qsTr("温度趋势"), 0)
            }
            AppButton {
                text: qsTr("+ 数值卡")
                onClicked: AppServices.dashboardModel.addWidget(4, qsTr("电流"), 2)
            }

            Item { Layout.fillWidth: true }

            Text {
                text: AppServices.dashboardModel
                      ? qsTr("v%1").arg(AppServices.dashboardModel.dashboardName) : ""
                color: Theme.cTextMuted
                font.pixelSize: Theme.fontXs
            }
        }
    }
}
