import QtQuick 2.15
import QtQuick.Window 2.15
import QtQuick.Controls 2.15
import QtQuick.Layouts 1.15
import IronPulse.Theme 1.0
import IronPulse.Components 1.0
import IronPulse.Core 1.0

// 应用外壳：侧边导航 + 内容区
//
// 结构说明：
//   * 导航用 Loader + StackLayout 组合：首屏只加载 Overview，
//     其余页面在首次切换时才实例化（asynchronous: true），
//     这是"冷启动优化"的具体落点，不是空谈。
//   * 页面不持有数据，全部从 AppServices 单例读 —— 单向数据流。

ApplicationWindow {
    id: window
    width: 1180
    height: 760
    minimumWidth: 960
    minimumHeight: 600
    visible: true
    title: qsTr("IronPulse · 工业设备运维平台")
    color: Theme.cBg

    // ---- 导航项 ----
    readonly property var navItems: [
        { key: "overview",  label: qsTr("概览"),   glyph: "◈", source: "pages/OverviewPage.qml" },
        { key: "devices",   label: qsTr("设备"),   glyph: "▤", source: "pages/DevicesPage.qml" },
        { key: "detail",    label: qsTr("实时"),   glyph: "∿", source: "pages/DeviceDetailPage.qml" },
        { key: "history",   label: qsTr("历史"),   glyph: "◷", source: "pages/HistoryPage.qml" },
        { key: "dashboard", label: qsTr("看板"),   glyph: "▦", source: "pages/DashboardPage.qml" },
        { key: "alarms",    label: qsTr("报警"),   glyph: "⚑", source: "pages/AlarmsPage.qml" },
        { key: "workorders",label: qsTr("工单"),   glyph: "☰", source: "pages/WorkOrdersPage.qml" },
        { key: "settings",  label: qsTr("设置"),   glyph: "⚙", source: "pages/SettingsPage.qml" }
    ]

    // --page <key> 深链接：演示/截图/快捷启动用。
    // 用函数而不是 Component.onCompleted：初值直接由绑定求值得到，
    // 之后鼠标点击赋值会自然打断绑定，语义与普通可写属性一致。
    function resolveInitialPage(key) {
        if (key === "")
            return 0
        for (let i = 0; i < window.navItems.length; ++i) {
            if (window.navItems[i].key === key)
                return i
        }
        console.warn("unknown --page:", key)
        return 0
    }

    property int currentIndex: window.resolveInitialPage(AppServices.initialPage)

    RowLayout {
        anchors.fill: parent
        spacing: 0

        // ================= 侧边栏 =================
        Rectangle {
            Layout.preferredWidth: 200
            Layout.fillHeight: true
            color: Theme.cSurface
            border.color: Theme.cBorder
            border.width: 0

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spaceMd
                spacing: Theme.spaceXs

                // Logo 区
                RowLayout {
                    Layout.fillWidth: true
                    Layout.bottomMargin: Theme.spaceMd
                    spacing: Theme.spaceSm

                    Rectangle {
                        width: 30; height: 30; radius: Theme.radiusSm
                        color: Theme.cAccentDim
                        Text {
                            anchors.centerIn: parent
                            text: "IP"
                            color: "#ffffff"
                            font.pixelSize: Theme.fontSm
                            font.bold: true
                        }
                    }
                    ColumnLayout {
                        spacing: 0
                        Text {
                            text: "IronPulse"
                            color: Theme.cText
                            font.pixelSize: Theme.fontMd
                            font.bold: true
                        }
                        Text {
                            text: qsTr("设备运维平台")
                            color: Theme.cTextMuted
                            font.pixelSize: 10
                        }
                    }
                }

                // 导航按钮
                Repeater {
                    model: window.navItems

                    delegate: Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: 38
                        radius: Theme.radiusSm
                        color: index === window.currentIndex ? Theme.cSurfaceHi
                                                             : (navMouse.containsMouse ? Qt.rgba(1,1,1,0.03)
                                                                                       : "transparent")
                        border.color: index === window.currentIndex ? Theme.cBorderHi : "transparent"
                        border.width: 1

                        // 选中指示条
                        Rectangle {
                            visible: index === window.currentIndex
                            width: 3
                            height: parent.height - 12
                            anchors.left: parent.left
                            anchors.leftMargin: -1
                            anchors.verticalCenter: parent.verticalCenter
                            radius: 1.5
                            color: Theme.cAccent
                        }

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: Theme.spaceSm + 4
                            anchors.rightMargin: Theme.spaceSm
                            spacing: Theme.spaceSm

                            Text {
                                text: modelData.glyph
                                color: index === window.currentIndex ? Theme.cAccent : Theme.cTextDim
                                font.pixelSize: Theme.fontMd
                            }
                            Text {
                                text: modelData.label
                                color: index === window.currentIndex ? Theme.cText : Theme.cTextDim
                                font.pixelSize: Theme.fontSm
                                font.bold: index === window.currentIndex
                                Layout.fillWidth: true
                            }
                        }

                        MouseArea {
                            id: navMouse
                            anchors.fill: parent
                            hoverEnabled: true
                            cursorShape: Qt.PointingHandCursor
                            onClicked: window.currentIndex = index
                        }
                    }
                }

                Item { Layout.fillHeight: true }

                // 底部连接状态
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: 1
                    color: Theme.cBorder
                }

                StatusPill {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.spaceSm
                    status: AppServices.dbStatus
                    compact: true
                }

                Text {
                    text: "v" + AppServices.appVersion
                    color: Theme.cTextMuted
                    font.pixelSize: 10
                }
            }
        }

        // ================= 内容区 =================
        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 0

            // 顶栏
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 52
                color: Theme.cBg

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.spaceLg
                    anchors.rightMargin: Theme.spaceLg
                    spacing: Theme.spaceSm

                    ColumnLayout {
                        spacing: 0
                        Text {
                            text: window.navItems[window.currentIndex].label
                            color: Theme.cText
                            font.pixelSize: Theme.fontLg
                            font.bold: true
                        }
                    }

                    Item { Layout.fillWidth: true }

                    StatusPill {
                        status: AppServices.dbStatus
                        label: "PostgreSQL · " + Theme.statusLabel(AppServices.dbStatus)
                    }
                }
            }

            // 分隔线
            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 1
                color: Theme.cBorder
            }

            // 页面容器：用 StackLayout 保活，避免来回切换时重建
            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.margins: Theme.spaceLg
                currentIndex: window.currentIndex

                Repeater {
                    model: window.navItems

                    delegate: Loader {
                        // 只有当前页或已访问过的页才实例化
                        active: index === window.currentIndex || item !== null
                        asynchronous: index !== 0        // 首屏同步加载，其余异步
                        source: modelData.source

                        // 加载中的骨架屏
                        Rectangle {
                            anchors.fill: parent
                            color: "transparent"
                            visible: parent.status === Loader.Loading
                            Text {
                                anchors.centerIn: parent
                                text: qsTr("加载中…")
                                color: Theme.cTextMuted
                                font.pixelSize: Theme.fontSm
                            }
                        }
                    }
                }
            }
        }
    }
}
