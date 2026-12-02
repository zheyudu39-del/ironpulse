import QtQuick 2.15
import QtQuick.Layouts 1.15
import QtQuick.Controls 2.15
import IronPulse.Theme 1.0
import IronPulse.Components 1.0
import IronPulse.Core 1.0

// 概览页：连接状态 + 运行环境 + W1 验收清单
ScrollView {
    id: root
    clip: true

    ColumnLayout {
        width: root.availableWidth
        spacing: Theme.spaceMd

        // ---- 指标行 ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceSm

            MetricCard {
                Layout.fillWidth: true
                label: qsTr("数据库")
                value: AppServices.dbStatus === "online" ? qsTr("在线") : qsTr("离线")
                valueColor: Theme.statusColor(AppServices.dbStatus)
                hint: AppServices.dbDetail === "" ? qsTr("—") : AppServices.dbDetail
                accent: Theme.statusColor(AppServices.dbStatus)
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("Schema 版本")
                value: "v" + AppServices.schemaVersion
                hint: qsTr("迁移框架就绪")
                accent: Theme.cInfo
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("连接池")
                value: AppServices.poolStats.length > 0
                       ? AppServices.poolStats[0].available + "/" + AppServices.poolStats[0].capacity
                       : "—"
                hint: qsTr("空闲 / 容量")
                accent: Theme.cWarn
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("设备")
                value: "1"
                unit: qsTr("台")
                hint: qsTr("W2 接入 12 台模拟设备")
                accent: Theme.cOk
            }
        }

        // ---- 运行环境 ----
        SectionPanel {
            Layout.fillWidth: true
            title: qsTr("运行环境")
            subtitle: qsTr("全部信息可选中复制，便于排障时贴给同事")

            InfoRow { label: qsTr("Qt 版本");     value: AppServices.qtVersion }
            InfoRow { label: qsTr("应用版本");    value: AppServices.appVersion }
            InfoRow { label: qsTr("数据库目标");  value: AppServices.dbTarget }
            InfoRow { label: qsTr("数据库详情");  value: AppServices.dbDetail }
        }

        // ---- W1 验收清单 ----
        SectionPanel {
            Layout.fillWidth: true
            title: qsTr("W1 验收清单")
            subtitle: qsTr("工程骨架 · 数据层 · 迁移 · 测试")

            Repeater {
                model: [
                    { t: qsTr("CMake target 划分（core / data / app / tools / tests）"), ok: true },
                    { t: qsTr("libpq RAII 封装（PgConnection / PgResult / Transaction）"), ok: true },
                    { t: qsTr("连接池（Lease 租约 + 健康检查 + 线程归属断言）"), ok: true },
                    { t: qsTr("迁移框架（advisory lock + 幂等 + 顺序）"), ok: true },
                    { t: qsTr("schema v1：ref / ts / app / audit"), ok: true },
                    { t: qsTr("ts.sample 按月分区 + BRIN 索引"), ok: true },
                    { t: qsTr("QML_SINGLETON 类型化注入 + 组件库"), ok: true },
                    { t: qsTr("W2：Modbus 模拟器 + 采集线程"), ok: false },
                    { t: qsTr("W4：曲线 v1 + 可拖拽仪表盘"), ok: false }
                ]
                delegate: RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spaceSm
                    Text {
                        text: modelData.ok ? "✓" : "○"
                        color: modelData.ok ? Theme.cOk : Theme.cTextMuted
                        font.pixelSize: Theme.fontSm
                        font.bold: modelData.ok
                    }
                    Text {
                        text: modelData.t
                        color: modelData.ok ? Theme.cText : Theme.cTextDim
                        font.pixelSize: Theme.fontSm
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }
                }
            }
        }
    }
}
