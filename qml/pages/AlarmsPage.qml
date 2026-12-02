import QtQuick 2.15
import QtQuick.Layouts 1.15
import QtQuick.Controls 2.15
import IronPulse.Theme 1.0
import IronPulse.Components 1.0
import IronPulse.Core 1.0

// 报警中心
//
// 设计要点（面试可讲）：
//   * 状态用颜色 + 文字双重编码，不只靠颜色（色盲友好）
//   * Pending 显示为黄色：让操作员知道"快出事了"但不淹没在红色里
//   * 确认按钮只对 Active 可见（Acked 已确认，Cleared 已结束）
//   * 确认失败（已被别人确认）时给出明确提示，而不是静默失败

Item {
    id: root

    readonly property var alarmModel: AppServices.alarmModel

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spaceMd

        // ---- 统计条 ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceSm

            MetricCard {
                Layout.fillWidth: true
                label: qsTr("活跃报警")
                value: AppServices.activeAlarms.toString()
                valueColor: AppServices.activeAlarms > 0 ? Theme.cBad : Theme.cOk
                hint: AppServices.activeAlarms > 0 ? qsTr("需要处理") : qsTr("一切正常")
                accent: AppServices.activeAlarms > 0 ? Theme.cBad : Theme.cOk
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("待确认")
                value: AppServices.pendingAlarms.toString()
                valueColor: AppServices.pendingAlarms > 0 ? Theme.cWarn : Theme.cTextDim
                hint: qsTr("条件满足但未持续够时间")
                accent: Theme.cWarn
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("已确认")
                value: root.alarmModel ? root.alarmModel.ackedCount : 0
                hint: qsTr("等待条件恢复")
                accent: Theme.cInfo
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("规则数")
                value: AppServices.alarmEngine ? AppServices.alarmEngine.ruleCount : 0
                hint: qsTr("高限/低限/变化率/死区")
                accent: Theme.cAccent
            }
        }

        // ---- 报警列表 ----
        SectionPanel {
            Layout.fillWidth: true
            Layout.fillHeight: true
            title: qsTr("报警中心")
            subtitle: qsTr("五态状态机 · 回差去抖 · 确认走乐观锁")

            headerExtra: RowLayout {
                spacing: Theme.spaceXs
                AppButton {
                    text: qsTr("刷新")
                    variant: AppButton.Variant.Ghost
                    onClicked: if (root.alarmModel) root.alarmModel.reload()
                }
            }

            // 表头
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 30
                color: Theme.cSurfaceHi
                radius: Theme.radiusSm

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spaceSm
                    anchors.rightMargin: Theme.spaceSm
                    spacing: Theme.spaceSm

                    Text { text: qsTr("级别"); color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.preferredWidth: 70 }
                    Text { text: qsTr("规则"); color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.fillWidth: true }
                    Text { text: qsTr("状态"); color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.preferredWidth: 80 }
                    Text { text: qsTr("触发值"); color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.preferredWidth: 80 }
                    Text { text: qsTr("时间"); color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.preferredWidth: 60 }
                    Text { text: qsTr("操作"); color: Theme.cTextMuted; font.pixelSize: Theme.fontXs; Layout.preferredWidth: 150 }
                }
            }

            ListView {
                id: list
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 2
                model: root.alarmModel
                cacheBuffer: height * 2

                ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                delegate: Rectangle {
                    required property int index
                    required property var model

                    width: list.width
                    height: 40
                    radius: Theme.radiusSm
                    color: model.severity === 2 && model.state === 2
                           ? Qt.rgba(0.97, 0.32, 0.29, 0.08)
                           : (rowMouse.containsMouse ? Theme.cSurfaceHi : "transparent")

                    // 左侧级别色条
                    Rectangle {
                        width: 3
                        height: parent.height - 8
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        radius: 1.5
                        color: model.severity === 2 ? Theme.cBad
                             : model.severity === 1 ? Theme.cWarn
                                                    : Theme.cInfo
                    }

                    RowLayout {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.spaceSm + 4
                        anchors.rightMargin: Theme.spaceSm
                        spacing: Theme.spaceSm

                        // 级别
                        Text {
                            text: model.severityText === "critical" ? qsTr("严重")
                                : model.severityText === "warning" ? qsTr("警告")
                                                                   : qsTr("提示")
                            color: model.severity === 2 ? Theme.cBad
                                 : model.severity === 1 ? Theme.cWarn
                                                        : Theme.cInfo
                            font.pixelSize: Theme.fontXs
                            font.bold: model.severity === 2
                            Layout.preferredWidth: 70
                        }

                        // 规则名 + 点位
                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: 0
                            Text {
                                text: model.ruleName
                                color: Theme.cText
                                font.pixelSize: Theme.fontSm
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                            Text {
                                text: model.tagCode
                                color: Theme.cTextMuted
                                font.pixelSize: 9
                            }
                        }

                        // 状态（颜色 + 文字双重编码）
                        StatusPill {
                            Layout.preferredWidth: 80
                            compact: true
                            status: model.stateText === "active"  ? "fault"
                                  : model.stateText === "acked"   ? "degraded"
                                  : model.stateText === "pending" ? "reconnecting"
                                                                  : "offline"
                            label: model.stateText === "active"  ? qsTr("活跃")
                                 : model.stateText === "acked"   ? qsTr("已确认")
                                 : model.stateText === "pending" ? qsTr("待确认")
                                                                 : qsTr("已清除")
                        }

                        // 触发值
                        Text {
                            text: model.value.toFixed(1)
                            color: Theme.cText
                            font.pixelSize: Theme.fontSm
                            font.family: "Consolas"
                            Layout.preferredWidth: 80
                        }

                        // 时间
                        Text {
                            text: model.raisedAgo
                            color: Theme.cTextMuted
                            font.pixelSize: Theme.fontXs
                            Layout.preferredWidth: 60
                        }

                        // 操作区：确认 + 转工单
                        RowLayout {
                            Layout.preferredWidth: 150
                            spacing: Theme.spaceXs

                            AppButton {
                                visible: model.canAck
                                text: qsTr("确认")
                                variant: AppButton.Variant.Secondary
                                implicitHeight: 26
                                implicitWidth: 52
                                onClicked: {
                                    if (!root.alarmModel.acknowledge(index))
                                        toast.show(qsTr("确认失败：可能已被他人确认"))
                                }
                            }

                            AppButton {
                                // 已确认或已清除都可以转工单（清除的报警也需要复盘）
                                visible: model.stateText === "active"
                                         || model.stateText === "acked"
                                text: qsTr("转工单")
                                variant: AppButton.Variant.Primary
                                implicitHeight: 26
                                implicitWidth: 62
                                onClicked: {
                                    const title = model.ruleName + " @ " + model.tagCode
                                    if (AppServices.createWorkOrderFromAlarm(
                                            model.eventId, title)) {
                                        toast.show(qsTr("已创建工单，到「工单」页查看"))
                                    } else {
                                        toast.show(qsTr("创建工单失败"))
                                    }
                                }
                            }

                            Text {
                                visible: !model.canAck && model.ackedBy !== ""
                                text: model.ackedBy
                                color: Theme.cTextMuted
                                font.pixelSize: 9
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                    }

                    MouseArea {
                        id: rowMouse
                        anchors.fill: parent
                        hoverEnabled: true
                        acceptedButtons: Qt.NoButton
                    }
                }

                // 空状态
                EmptyState {
                    anchors.centerIn: parent
                    visible: !root.alarmModel || root.alarmModel.count === 0
                    icon: "⚑"
                    title: qsTr("暂无报警")
                    description: qsTr("启动模拟器并注入过热（--overheat 1），"
                                      + "温度越过 100°C 并持续 10 秒后会触发")
                }
            }
        }
    }

    // Toast
    Popup {
        id: toast
        x: (root.width - width) / 2
        y: root.height - height - 40
        width: Math.min(root.width - 80, label.implicitWidth + 48)
        height: 40
        modal: false
        focus: false
        background: Rectangle { radius: 20; color: Theme.cSurfaceHi; border.color: Theme.cBorder }
        contentItem: Text {
            id: label
            anchors.centerIn: parent
            color: Theme.cText
            font.pixelSize: Theme.fontSm
        }
        Timer { id: hideTimer; interval: 2600; onTriggered: toast.close() }
        function show(msg) { label.text = msg; open(); hideTimer.restart() }
    }
}
