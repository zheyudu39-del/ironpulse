import QtQuick 2.15
import QtQuick.Layouts 1.15
import QtQuick.Controls 2.15
import IronPulse.Theme 1.0
import IronPulse.Components 1.0
import IronPulse.Core 1.0
// TrendChart / TrendChartFast 在 ip_quick 里注册（见 main.cpp 的 qmlRegisterType）
import IronPulse.Charts 1.0

// 设备详情页 —— 10 个点位实时值 + 选中点位曲线
//
// QML 技术点（面试可讲）：
//   * TagValueModel 是 QAbstractListModel，GridView 直接绑定
//   * delegate 用 required property 取 role，避免隐式作用域查找
//   * 曲线数据（selectedHistory）由 C++ 侧维护环形缓冲，
//     QML 只做展示 —— 不在 QML 里写 JS 数组 push/shift 的逻辑
//   * Sparkline 用 Canvas 画 60 点小趋势，与 TrendChartItem 的 C++ 渲染形成对比

Item {
    id: root

    readonly property var tvm: AppServices.tagValueModel

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spaceMd

        // ---- 设备选择 ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceXs

            Repeater {
                model: 6
                delegate: AppButton {
                    required property int index
                    text: qsTr("设备 %1").arg(index + 1)
                    variant: AppServices.selectedDevice === index
                             ? AppButton.Variant.Primary
                             : AppButton.Variant.Secondary
                    onClicked: {
                        AppServices.selectDevice(index)
                        root.rebuildTags(index)
                    }
                }
            }

            Item { Layout.fillWidth: true }

            Text {
                text: qsTr("%1 个点位").arg(root.tvm ? root.tvm.count : 0)
                color: Theme.cTextDim
                font.pixelSize: Theme.fontSm
            }
        }

        // ---- 点位网格 ----
        GridView {
            id: grid
            Layout.fillWidth: true
            Layout.preferredHeight: 200
            cellWidth: width / 5
            cellHeight: 96
            clip: true

            model: root.tvm

            delegate: Rectangle {
                required property int index
                required property var model

                width: grid.cellWidth - Theme.spaceXs
                height: grid.cellHeight - Theme.spaceXs

                readonly property bool selected: root.tvm
                                                 && root.tvm.selectedTagId === model.tagId
                readonly property var spark: root.tvm
                                             ? root.tvm.sparkHistory[String(model.tagId)] : []

                radius: Theme.radiusSm
                color: selected ? Theme.cSurfaceHi : Theme.cSurface
                border.color: selected ? Theme.cAccent : Theme.cBorder
                border.width: 1

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.spaceSm
                    spacing: 1

                    RowLayout {
                        Layout.fillWidth: true
                        Text {
                            text: model.name
                            color: Theme.cTextDim
                            font.pixelSize: Theme.fontXs
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }
                        Rectangle {
                            width: 5; height: 5; radius: 2.5
                            color: model.qualityText === "good" ? Theme.cOk
                                   : model.qualityText === "uncertain" ? Theme.cWarn
                                                                      : Theme.cBad
                        }
                    }

                    RowLayout {
                        spacing: 3
                        Text {
                            text: model.value.toFixed(1)
                            color: model.inRange ? Theme.cText : Theme.cWarn
                            font.pixelSize: Theme.fontLg
                            font.bold: true
                            font.family: "Consolas"
                        }
                        Text {
                            text: model.unit
                            color: Theme.cTextMuted
                            font.pixelSize: Theme.fontXs
                            Layout.alignment: Qt.AlignBottom
                            Layout.bottomMargin: 3
                        }
                        Item { Layout.fillWidth: true }
                    }

                    Sparkline {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        values: parent.parent.spark
                        lineColor: selected ? Theme.cAccent : Theme.cTextMuted
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: root.tvm.selectedTagId = model.tagId
                }
            }
        }

        // ---- 选中点位曲线 ----
        SectionPanel {
            Layout.fillWidth: true
            Layout.fillHeight: true
            title: qsTr("点位 #%1 实时曲线").arg(root.tvm ? root.tvm.selectedTagId : 0)
            subtitle: qsTr("最近 120 个采样点 · v1 渲染（QQuickPaintedItem + QPainter）")

            TrendChart {
                Layout.fillWidth: true
                Layout.fillHeight: true
                lineColor: Theme.cOk
                maxPoints: 120
                autoScale: true
                // 直接绑定 C++ 维护的历史序列，QML 不存数据
                values: root.tvm ? root.tvm.selectedHistory : []
            }
        }
    }

    // 根据设备索引重建点位列表
    function rebuildTags(deviceIndex) {
        if (!root.tvm)
            return

        const codes = ["temp", "pressure", "speed", "current", "voltage",
                       "vibration", "flow", "level", "power", "run"]
        const names = [qsTr("温度"), qsTr("压力"), qsTr("转速"), qsTr("电流"), qsTr("电压"),
                       qsTr("振动"), qsTr("流量"), qsTr("液位"), qsTr("功率"), qsTr("运行状态")]
        const units = ["°C", "kPa", "rpm", "A", "V", "mm/s", "L/min", "%", "kW", ""]
        const ranges = [[0, 120], [0, 500], [0, 3000], [0, 50], [0, 400],
                        [0, 20], [0, 200], [0, 100], [0, 100], [0, 1]]

        const tagIds = []
        for (let i = 0; i < 10; ++i)
            tagIds.push(deviceIndex * 100 + i + 1)

        root.tvm.configure(tagIds, codes, names, units, ranges)
        root.tvm.selectedTagId = tagIds[0]
    }

    Component.onCompleted: rebuildTags(AppServices.selectedDevice)
}
