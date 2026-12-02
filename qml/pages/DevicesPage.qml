import QtQuick 2.15
import QtQuick.Layouts 1.15
import QtQuick.Controls 2.15
import IronPulse.Theme 1.0
import IronPulse.Components 1.0
import IronPulse.Core 1.0

// 设备页：QAbstractListModel + ListView
//
// 性能要点（W2 就要做对，不留到 W8）：
//   * delegate 固定高度，不依赖内容自适应（避免每帧重新布局）
//   * cacheBuffer 给 2 屏高度，滚动时不闪白
//   * delegate 内不放 Loader
//   * clip 只开在最外层 ListView 上

Item {
    id: root

    // 模型由 Composition Root 创建并已绑定采集服务，这里只引用。
    // 不要在 QML 里 new DeviceListModel —— 会得到未绑定的空实例。
    readonly property var deviceModel: AppServices.deviceModel

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spaceMd

        // ---- 采集统计条 ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceSm

            MetricCard {
                Layout.fillWidth: true
                label: qsTr("在线设备")
                value: AppServices.onlineDeviceCount + " / " + AppServices.deviceCount
                valueColor: AppServices.onlineDeviceCount > 0 ? Theme.cOk : Theme.cBad
                hint: qsTr("Modbus TCP")
                accent: Theme.cOk
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("采样率")
                value: AppServices.sampleRate.toFixed(0)
                unit: qsTr("点/秒")
                hint: qsTr("目标 1200")
                accent: Theme.cInfo
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("累计样本")
                value: AppServices.samplesReceived.toLocaleString(Qt.locale("en_US"))
                hint: qsTr("环形缓冲积压 %1").arg(AppServices.bufferBacklog)
                accent: Theme.cAccent
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("丢弃")
                value: AppServices.samplesDropped.toString()
                valueColor: AppServices.samplesDropped > 0 ? Theme.cWarn : Theme.cText
                hint: AppServices.samplesDropped > 0 ? qsTr("缓冲已满，检查消费速度")
                                                     : qsTr("无丢失")
                accent: AppServices.samplesDropped > 0 ? Theme.cWarn : Theme.cTextMuted
            }
        }

        // ---- 落库统计 ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceSm

            MetricCard {
                Layout.fillWidth: true
                label: qsTr("落库速率")
                value: AppServices.writeRate.toFixed(0)
                unit: qsTr("行/秒")
                valueColor: AppServices.writerRunning ? Theme.cOk : Theme.cTextMuted
                hint: AppServices.writerRunning ? qsTr("COPY 批量写入")
                                                : qsTr("未启用")
                accent: Theme.cOk
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("已落库")
                value: AppServices.rowsWritten.toLocaleString(Qt.locale("en_US"))
                hint: qsTr("%1 批次").arg(AppServices.writerBatches)
                accent: Theme.cAccent
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("落库队列")
                value: AppServices.writerQueueDepth.toString()
                valueColor: AppServices.writerQueueDepth > 5000 ? Theme.cWarn : Theme.cText
                hint: AppServices.writerQueueDepth > 5000 ? qsTr("积压，检查数据库")
                                                          : qsTr("正常")
                accent: AppServices.writerQueueDepth > 5000 ? Theme.cWarn : Theme.cInfo
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("时序表")
                value: "16.0"
                unit: qsTr("M 行")
                hint: qsTr("单分区 919 MB")
                accent: Theme.cInfo
            }
        }

        // ---- 设备列表 ----
        SectionPanel {
            Layout.fillWidth: true
            Layout.fillHeight: true
            title: qsTr("设备列表")
            subtitle: qsTr("%1 台 · 10Hz 轮询 · 30Hz 快照聚合").arg(AppServices.deviceCount)

            headerExtra: RowLayout {
                spacing: Theme.spaceXs
                AppButton {
                    text: AppServices.acquisitionRunning ? qsTr("暂停") : qsTr("开始")
                    variant: AppServices.acquisitionRunning ? AppButton.Variant.Secondary
                                                           : AppButton.Variant.Primary
                    onClicked: AppServices.acquisitionRunning
                               ? AppServices.stopAcquisition()
                               : AppServices.startAcquisition()
                }
            }

            // 表头
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 32
                color: Theme.cSurfaceHi
                radius: Theme.radiusSm

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spaceSm
                    anchors.rightMargin: Theme.spaceSm
                    spacing: Theme.spaceSm

                    Text { text: qsTr("状态");   color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.preferredWidth: 90 }
                    Text { text: qsTr("编号");   color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.preferredWidth: 100 }
                    Text { text: qsTr("名称");   color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.fillWidth: true }
                    Text { text: qsTr("点位");   color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.preferredWidth: 60 }
                    Text { text: qsTr("最后更新"); color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.preferredWidth: 120 }
                }
            }

            ListView {
                id: list
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 2
                model: deviceModel

                // 2 屏高度的缓存，滚动时不重建 delegate
                cacheBuffer: height * 2

                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                delegate: Rectangle {
                    width: list.width
                    height: 44          // 固定高度，避免布局抖动
                    radius: Theme.radiusSm
                    color: rowMouse.containsMouse ? Theme.cSurfaceHi : "transparent"

                    readonly property color stateColor: Theme.statusColor(model.stateText)

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spaceSm
                        anchors.rightMargin: Theme.spaceSm
                        spacing: Theme.spaceSm

                        StatusPill {
                            Layout.preferredWidth: 90
                            status: model.stateText
                            compact: true
                        }

                        Text {
                            text: model.code
                            color: Theme.cText
                            font.pixelSize: Theme.fontSm
                            font.family: "Consolas"
                            Layout.preferredWidth: 100
                        }

                        Text {
                            text: model.name
                            color: Theme.cTextDim
                            font.pixelSize: Theme.fontSm
                            Layout.fillWidth: true
                            elide: Text.ElideRight
                        }

                        Text {
                            text: model.tagCount
                            color: Theme.cTextMuted
                            font.pixelSize: Theme.fontSm
                            Layout.preferredWidth: 60
                        }

                        Text {
                            text: model.lastUpdate
                                  ? Qt.formatTime(model.lastUpdate, "hh:mm:ss")
                                  : "—"
                            color: Theme.cTextMuted
                            font.pixelSize: Theme.fontXs
                            font.family: "Consolas"
                            Layout.preferredWidth: 120
                        }
                    }

                    MouseArea {
                        id: rowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                    }
                }

                // 空状态
                EmptyState {
                    anchors.centerIn: parent
                    visible: deviceModel.count === 0
                    icon: "▤"
                    title: qsTr("暂无设备")
                    description: qsTr("启动 ip_simulator 后点击「开始」")
                }
            }
        }
    }
}
