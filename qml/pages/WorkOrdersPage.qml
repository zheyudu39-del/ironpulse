import QtQuick 2.15
import QtQuick.Layouts 1.15
import QtQuick.Controls 2.15
import IronPulse.Theme 1.0
import IronPulse.Components 1.0
import IronPulse.Core 1.0

// 工单页：报警转工单 + SKIP LOCKED 抢单
//
// 演示重点（面试）：
//   开两个客户端，同时点「领取工单」——
//   两个人拿到的是**不同的工单**，不会阻塞、不会重复。
//   这就是 SELECT ... FOR UPDATE SKIP LOCKED 的价值。

Item {
    id: root

    readonly property var wo: AppServices.workOrderService

    property var openList: []
    property var mineList: []
    property string toastText: ""

    function refresh() {
        if (!wo) return
        openList = wo.listOpen(50)
        mineList = wo.listMine(50)
        wo.reloadCounts()
    }

    Component.onCompleted: refresh()

    Connections {
        target: root.wo
        function onClaimed(workOrderId, code) {
            root.toastText = qsTr("已领取 %1").arg(code)
            toast.open(); hideTimer.restart()
            root.refresh()
        }
        function onClaimFailed(reason) {
            root.toastText = reason
            toast.open(); hideTimer.restart()
        }
        function onTransitionFailed(reason) {
            root.toastText = reason
            toast.open(); hideTimer.restart()
        }
        function onCountsChanged() { }
    }

    // 订阅 NOTIFY：其他客户端改了工单，这边自动刷新
    Connections {
        target: AppServices
        function onExternalChange(channel, payload) {
            if (channel === "work_order_changed")
                root.refresh()
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spaceMd

        // ---- 统计 + 操作 ----
        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spaceSm

            MetricCard {
                Layout.fillWidth: true
                label: qsTr("待处理工单")
                value: root.wo ? root.wo.openCount : 0
                valueColor: root.wo && root.wo.openCount > 0 ? Theme.cWarn : Theme.cOk
                hint: qsTr("released + in_progress")
                accent: Theme.cWarn
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("我负责的")
                value: root.wo ? root.wo.myCount : 0
                hint: qsTr("当前用户：%1").arg(root.wo ? root.wo.currentUser : "")
                accent: Theme.cAccent
            }
            MetricCard {
                Layout.fillWidth: true
                label: qsTr("当前用户")
                value: root.wo ? root.wo.currentUser : "—"
                hint: qsTr("切换用户可演示并发抢单")
                accent: Theme.cInfo
            }

            ColumnLayout {
                spacing: Theme.spaceXs
                AppButton {
                    text: qsTr("领取工单")
                    variant: AppButton.Variant.Primary
                    enabled: root.wo && root.wo.openCount > 0
                    onClicked: root.wo.claimNext()
                }
                AppButton {
                    text: qsTr("刷新")
                    variant: AppButton.Variant.Ghost
                    onClicked: root.refresh()
                }
            }
        }

        // ---- 双列表 ----
        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.spaceMd

            // 待处理
            //
            // Layout.preferredWidth: 1 是 RowLayout 里"等分"的标准写法：
            // 只写 fillWidth 时，两栏的初始宽度仍由各自的 implicitWidth 决定，
            // 而 SectionPanel 里塞了 ListView —— Flickable 的 implicitWidth
            // 取自 contentWidth，会把第一栏撑到几乎占满，第二栏被挤成一条缝。
            // 把 preferredWidth 设成同一个极小值，两者从同一起点分配剩余空间。
            SectionPanel {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                title: qsTr("待处理")
                subtitle: qsTr("任何未分配且已发布的工单")

                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 4
                    model: root.openList
                    cacheBuffer: height * 2

                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                    // 行高 56：内边距 8*2 之后可用 40，
                    // 而「编号行 22 + 间距 2 + 标题行 22」= 46 > 40 —— 会被压扁到看不清。
                    // 行高必须大于内容隐式高度，否则 ColumnLayout 把每行挤成一条缝，
                    // 文字在截图里只剩几个像素（这个坑排查了很久）。
                    delegate: Rectangle {
                        required property var modelData
                        width: ListView.view.width
                        height: 64
                        radius: Theme.radiusSm
                        color: Theme.cSurfaceHi

                        ColumnLayout {
                            anchors.fill: parent
                            anchors.margins: Theme.spaceSm
                            spacing: 2

                            RowLayout {
                                Layout.fillWidth: true
                                Text {
                                    text: modelData.code
                                    color: Theme.cAccent
                                    font.pixelSize: Theme.fontXs
                                    font.family: "Consolas"
                                }
                                Item { Layout.fillWidth: true }
                                StatusPill {
                                    compact: true
                                    status: modelData.stateText === "released" ? "connecting"
                                          : modelData.stateText === "in_progress" ? "degraded"
                                                                                  : "online"
                                    label: modelData.stateText
                                }
                            }
                            Text {
                                text: modelData.title
                                color: Theme.cText
                                font.pixelSize: Theme.fontSm
                                elide: Text.ElideRight
                                Layout.fillWidth: true
                            }
                        }
                    }

                    EmptyState {
                        anchors.centerIn: parent
                        visible: root.openList.length === 0
                        icon: "☰"
                        title: qsTr("没有待处理工单")
                        description: qsTr("到「报警」页点某条报警的「转工单」")
                    }
                }
            }

            // 我负责的
            SectionPanel {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredWidth: 1
                title: qsTr("我负责的")
                subtitle: qsTr("可流转状态：进行中 → 完成 → 关闭")

                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    spacing: 4
                    model: root.mineList
                    cacheBuffer: height * 2

                    ScrollBar.vertical: ScrollBar { policy: ScrollBar.AsNeeded }

                    delegate: Rectangle {
                        required property var modelData
                        width: ListView.view.width
                        height: 64
                        radius: Theme.radiusSm
                        color: Theme.cSurfaceHi

                        RowLayout {
                            anchors.fill: parent
                            anchors.margins: Theme.spaceSm
                            spacing: Theme.spaceSm

                            ColumnLayout {
                                Layout.fillWidth: true
                                spacing: 2
                                Text {
                                    text: modelData.code + "  " + modelData.title
                                    color: Theme.cText
                                    font.pixelSize: Theme.fontSm
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: modelData.stateText
                                    color: Theme.cTextMuted
                                    font.pixelSize: Theme.fontXs
                                }
                            }

                            AppButton {
                                visible: modelData.stateText === "in_progress"
                                text: qsTr("完成")
                                implicitHeight: 26
                                implicitWidth: 56
                                onClicked: {
                                    if (root.wo.transition(modelData.id, 3))
                                        root.refresh()
                                }
                            }
                            AppButton {
                                visible: modelData.stateText === "done"
                                text: qsTr("关闭")
                                implicitHeight: 26
                                implicitWidth: 56
                                onClicked: {
                                    if (root.wo.transition(modelData.id, 4))
                                        root.refresh()
                                }
                            }
                        }
                    }

                    EmptyState {
                        anchors.centerIn: parent
                        visible: root.mineList.length === 0
                        icon: "◻"
                        title: qsTr("还没领过工单")
                        description: qsTr("点上方「领取工单」试试")
                    }
                }
            }
        }

        // ---- 说明 ----
        SectionPanel {
            Layout.fillWidth: true
            title: qsTr("这次领取做了什么")
            subtitle: qsTr("面试时可以照着讲")

            InfoRow {
                label: qsTr("SQL")
                value: qsTr("UPDATE ... WHERE id = (SELECT id ... FOR UPDATE SKIP LOCKED)")
            }
            InfoRow {
                label: qsTr("为什么不用普通 UPDATE")
                value: qsTr("两个客户端都读到 assignee IS NULL，都更新成功 → 工单被抢走")
            }
            InfoRow {
                label: qsTr("为什么不用 FOR UPDATE")
                value: qsTr("第二个人会阻塞等待，界面表现为「点了没反应」")
            }
            InfoRow {
                label: qsTr("多客户端同步")
                value: qsTr("数据库触发器 pg_notify → 其他客户端 200ms 内自动刷新")
            }
        }
    }

    // Toast
    Popup {
        id: toast
        x: (root.width - width) / 2
        y: root.height - height - 40
        width: Math.min(root.width - 80, toastLabel.implicitWidth + 48)
        height: 40
        modal: false
        focus: false
        background: Rectangle { radius: 20; color: Theme.cSurfaceHi; border.color: Theme.cBorder }
        contentItem: Text {
            id: toastLabel
            anchors.centerIn: parent
            color: Theme.cText
            font.pixelSize: Theme.fontSm
            text: root.toastText
        }
        Timer { id: hideTimer; interval: 2600; onTriggered: toast.close() }
    }
}
